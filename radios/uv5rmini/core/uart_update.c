/* SPDX-License-Identifier: Apache-2.0
 * The cable-update protocol of the Mini update core, up to the hand-over to the loader.
 *
 * Adapted from JieLi's fw-AC63_BT_SDK (Apache-2.0), commit
 * fdc018de81629e21e594d677cf05f87d288be0f0: apps/common/update/uart_update.c (the protocol) and
 * apps/common/update/update.c (the state callback and update_mode_api_v2, which builds the
 * hand-over record). Copyright of the originals: Zhuhai Jieli Technology Co., Ltd.
 *
 * Changes for the core (2026-12, blowfang):
 *  - no tasks: the messages JieLi posts to its "uart_update" task are flags here, handled by
 *    core_update_poll() from the main loop; the download runs in that loop (task_en = 0);
 *  - no low-power, Bluetooth, TWS, LED or tone hooks;
 *  - a START frame without a baud rate and a READ reply without data are ignored (they are
 *    what our own frames look like if the cable echoes them);
 *  - the hand-over record is the one the stock Mini firmware writes: no extension arguments
 *    after the 80-byte UPDATA_PARM (the SDK's newer update.c appends a jump flag there). */
#include "jl.h"
#include "../platform/platform.h"

#define PROTOCAL_SIZE 528
#define SYNC_SIZE     6
#define SYNC_MARK0    0xAA
#define SYNC_MARK1    0x55

typedef union {
    u8 raw_data[PROTOCAL_SIZE + SYNC_SIZE];
    struct {
        u8 mark0;
        u8 mark1;
        u16 length;
        u8 data[PROTOCAL_SIZE + 2];          /* the CRC16 comes last */
    } data;
} protocal_frame_t;

struct file_info {
    u8 cmd;
    u32 addr;
    u32 len;
} __attribute__((packed));

enum {
    CMD_UART_UPDATE_START = 0x1,
    CMD_UART_UPDATE_READ,
    CMD_UART_UPDATE_END,
    CMD_UART_UPDATE_UPDATE_LEN,
    CMD_UART_KEEP_ALIVE,
    CMD_UART_UPDATE_READY,
};

#define MSG_READY     0x01u
#define MSG_START_RSP 0x02u
#define MSG_ALIVE_RSP 0x04u

#define RETRY_TIME 4

enum { SEEK_SET = 0, SEEK_CUR = 1, SEEK_END = 2 };

static protocal_frame_t protocal_frame __attribute__((aligned(4)));
static volatile u16 rx_cnt;
static volatile u32 uart_file_offset;
static volatile u8 msg_pending;
static u32 update_baudrate = 9600;
static uart_update_cfg update_cfg;
static void (*uart_update_resume_hdl)(void *priv);
static int (*uart_update_sleep_hdl)(void *priv);
static succ_report_t succ_report;

volatile u32 core_update_state;          /* for the screen and the tests: see jl.h users */
volatile u32 core_update_result;

static void uart_update_hdl_register(void (*resume_hdl)(void *priv), int (*sleep_hdl)(void *priv))
{
    uart_update_resume_hdl = resume_hdl;
    uart_update_sleep_hdl = sleep_hdl;
}

/* ---------------------------------------------------------------- hand-over (update.c) */

static void update_param_content_fill(int type, UPDATA_PARM *p)
{
    UPDATA_UART uart_param = {
        .control_io_tx = update_cfg.tx,
        .control_io_rx = update_cfg.rx,
        .control_baud = update_baudrate,
        .control_timeout = 0,
    };

    memset(p, 0, sizeof(UPDATA_PARM));
    p->parm_type = (u16)type;
    p->parm_result = (u16)UPDATA_READY;
    p->magic = UPDATE_PARAM_MAGIC;
    p->ota_addr = succ_report.loader_saddr;
    memcpy(p->parm_priv, &uart_param, sizeof(uart_param));
    p->parm_crc = CRC16((u8 *)p + 2, sizeof(UPDATA_PARM) - 2);
}

#define UPDATE_PRIV_PARAM_LEN 32

/* update_mode_api_v2: build the record, let the library store it beside the loader (the
 * bootloader resumes from that copy if the power fails during the update), put it at
 * UPDATA_BEG + 8 and reset; the bootloader then runs the loader at ota_addr. Without a stored
 * loader there is nothing to hand over to, and nothing is written. */
static void update_mode_handover(int type)
{
    static u8 rec[sizeof(UPDATA_PARM) + UPDATE_PRIV_PARAM_LEN] __attribute__((aligned(4)));
    UPDATA_PARM *p = (UPDATA_PARM *)rec;

    if (!succ_report.loader_saddr)
        return;
    memset(rec, 0, sizeof(rec));
    update_param_content_fill(type, p);
    if (succ_report.update_param_write_hdl)
        succ_report.update_param_write_hdl(succ_report.priv_param, rec, sizeof(rec));
    memcpy(UPDATA_FLAG_ADDR, rec, sizeof(rec));
    core_update_state = 0x600D;
    p33_soft_reset();                       /* JieLi: cpu_reset() */
}

/* update.c update_common_state_cbk + uart_update.c uart_update_state_cbk */
static void update_state_cbk(update_mode_info_t *info, u32 state, void *priv)
{
    update_ret_code_t *ret_code = priv;

    switch (state) {
    case UPDATE_CH_INIT:
        memset(&succ_report, 0, sizeof(succ_report));
        core_update_state = 2;
        break;
    case UPDATE_CH_SUCESS_REPORT:
        memcpy(&succ_report, priv, sizeof(succ_report));
        core_update_state = 3;
        break;
    case UPDATE_CH_EXIT:
        core_update_result = ((u32)ret_code->stu << 8) | ret_code->err_code;
        if (ret_code->stu == 0 && ret_code->err_code == 0)
            update_mode_handover(info->type);
        /* not handed over: back to waiting at 9600 */
        core_update_state = 4;
        uart_file_offset = 0;
        update_baudrate = 9600;
        uart_update_set_baud(update_baudrate);
        break;
    default:
        break;
    }
}

/* ---------------------------------------------------------------- frames (uart_update.c) */

static void uart_data_decode(void *p, u32 len)
{
    const u8 *buf = p;
    u16 crc, crc0, i, ch;

    for (i = 0; i < len; i++) {
        ch = buf[i];
__recheck:
        if (rx_cnt == 0) {
            if (ch == SYNC_MARK0)
                protocal_frame.raw_data[rx_cnt++] = (u8)ch;
        } else if (rx_cnt == 1) {
            protocal_frame.raw_data[rx_cnt++] = (u8)ch;
            if (ch != SYNC_MARK1) {
                rx_cnt = 0;
                goto __recheck;
            }
        } else if (rx_cnt < 4) {
            protocal_frame.raw_data[rx_cnt++] = (u8)ch;
            if (rx_cnt == 4 && (protocal_frame.data.length == 0 || protocal_frame.data.length > PROTOCAL_SIZE))
                rx_cnt = 0;                  /* ours: a length the frame buffer cannot hold */
        } else {
            protocal_frame.raw_data[rx_cnt++] = (u8)ch;
            if (rx_cnt == (protocal_frame.data.length + SYNC_SIZE)) {
                u16 n = protocal_frame.data.length;
                rx_cnt = 0;
                crc = CRC16(protocal_frame.raw_data, n + SYNC_SIZE - 2u);
                memcpy(&crc0, &protocal_frame.raw_data[n + SYNC_SIZE - 2], 2);
                if (crc0 != crc)
                    continue;
                switch (protocal_frame.data.data[0]) {
                case CMD_UART_UPDATE_START:
                    if (n >= 5)              /* ours: only with a baud rate */
                        msg_pending |= MSG_START_RSP;
                    break;
                case CMD_UART_UPDATE_READ:
                    if (n > sizeof(struct file_info) && uart_update_resume_hdl)   /* ours: only with data */
                        uart_update_resume_hdl(0);
                    break;
                case CMD_UART_KEEP_ALIVE:
                    msg_pending |= MSG_ALIVE_RSP;
                    break;
                case CMD_UART_UPDATE_READY:
                    msg_pending |= MSG_READY;
                    break;
                default:
                    break;
                }
            }
        }
    }
}

static void uart_send_packet(const void *buf, u16 length)
{
    u16 crc;
    u8 *buffer = (u8 *)&protocal_frame;

    protocal_frame.data.mark0 = SYNC_MARK0;
    protocal_frame.data.mark1 = SYNC_MARK1;
    protocal_frame.data.length = length;
    if ((const u8 *)buf != &buffer[4])
        memcpy(&buffer[4], buf, length);
    crc = CRC16(buffer, length + SYNC_SIZE - 2u);
    memcpy(buffer + 4 + length, &crc, 2);
    uart_set_dir(0);
    uart_update_write((u8 *)&protocal_frame, length + SYNC_SIZE);
    uart_set_dir(1);
}

static u32 uart_dev_receive_data(void *buf, u32 relen, u32 addr)
{
    struct file_info file_cmd;

    for (u8 i = 0; i < RETRY_TIME; i++) {
        u32 got;
        file_cmd.cmd = CMD_UART_UPDATE_READ;
        file_cmd.addr = addr;
        file_cmd.len = relen;
        uart_send_packet(&file_cmd, sizeof(file_cmd));
        if (uart_update_sleep_hdl && uart_update_sleep_hdl(0) == OS_TIMEOUT)
            continue;
        memcpy(&file_cmd, protocal_frame.data.data, sizeof(file_cmd));
        if (file_cmd.cmd != CMD_UART_UPDATE_READ || file_cmd.addr != addr || file_cmd.len != relen)
            continue;
        got = protocal_frame.data.length - sizeof(file_cmd);
        if (got > relen)
            got = relen;                     /* ours: never past the caller's buffer */
        memcpy(buf, &protocal_frame.data.data[sizeof(file_cmd)], got);
        return got;
    }
    return (u32)-1;
}

static void uart_update_cmd(u8 cmd, const void *buf, u32 len)
{
    u8 *pbuf = protocal_frame.data.data;

    pbuf[0] = cmd;
    if (buf)
        memcpy(pbuf + 1, buf, len);
    uart_send_packet(pbuf, (u16)(len + 1));
}

static u16 uart_f_open(void) { return 1; }

static u16 uart_f_read(void *handle, u8 *buf, u16 relen)
{
    u32 len = uart_dev_receive_data(buf, relen, uart_file_offset);

    (void)handle;
    if (len == (u32)-1)
        return (u16)-1;
    uart_file_offset += len;
    return (u16)len;
}

static int uart_f_seek(void *fp, u8 type, u32 offset)
{
    (void)fp;
    if (type == SEEK_SET)
        uart_file_offset = offset;
    else if (type == SEEK_CUR)
        uart_file_offset += offset;
    return 0;
}

static u16 uart_f_stop(u8 err)
{
    uart_update_cmd(CMD_UART_UPDATE_END, &err, 1);
    update_baudrate = 9600;
    return 0;
}

static const update_op_api_t uart_ch_update_op = {
    .ch_init = uart_update_hdl_register,
    .f_open = uart_f_open,
    .f_read = uart_f_read,
    .f_seek = uart_f_seek,
    .f_stop = uart_f_stop,
};

static void uart_update_recv(u8 cmd, const u8 *buf)
{
    u32 baudrate = 9600;

    if (cmd != CMD_UART_UPDATE_START)
        return;
    memcpy(&baudrate, buf, 4);
    if (baudrate < 1200u || baudrate > 1000000u)
        return;                              /* ours: not a rate the UART divider can make */
    if (update_baudrate != baudrate) {
        update_baudrate = baudrate;
        uart_update_set_baud(baudrate);
        uart_update_cmd(CMD_UART_UPDATE_START, &update_baudrate, 4);
    } else {
        update_mode_info_t info = {
            .type = UART_UPDATA,
            .state_cbk = 0,
            .p_op_api = &uart_ch_update_op,
            .task_en = 0,
        };
        core_update_state = 1;
        core_power_hold();                   /* the knob must not end what starts here */
        app_active_update_task_init(&info);   /* runs the whole download; resets on success */
    }
}

/* The work of JieLi's update_loader_download_task for whatever the decoder flagged.
 * Returns non-zero when a frame was handled. */
int core_update_poll(void)
{
    u8 msg;

    uart_poll();
    msg = msg_pending;
    if (!msg)
        return 0;
    if (msg & MSG_READY) {
        msg_pending &= (u8)~MSG_READY;
        uart_update_cmd(CMD_UART_UPDATE_START, 0, 0);
    } else if (msg & MSG_START_RSP) {
        msg_pending &= (u8)~MSG_START_RSP;
        uart_update_recv(protocal_frame.data.data[0], &protocal_frame.data.data[1]);
    } else {
        msg_pending &= (u8)~MSG_ALIVE_RSP;
        uart_update_cmd(CMD_UART_KEEP_ALIVE, 0, 0);
    }
    return 1;
}

/* The Mini's cable: K-plug on the USB pins, DM receive and DP transmit through input channel 0
 * and output channel CH1_UT1_TX (the stock firmware's own table, as the GPL Mini firmware's
 * board file gives it). */
#define IO_PORT_DP 61
#define IO_PORT_DM 62
#define INPUT_CH0  0
#define CH1_UT1_TX 0x11

void core_update_mode(void)
{
    static const uart_update_cfg mini_cfg = { IO_PORT_DM, IO_PORT_DP, INPUT_CH0, CH1_UT1_TX };

    update_cfg = mini_cfg;
    update_module_init(update_state_cbk);
    uart_hw_init(&update_cfg, uart_data_decode);
}
