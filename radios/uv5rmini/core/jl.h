/* SPDX-License-Identifier: MIT
 * What the Mini update core shares with JieLi's BR23 libraries (fw-AC63_BT_SDK, Apache-2.0,
 * commit fdc018de81629e21e594d677cf05f87d288be0f0): update.a (the download loop that stores the
 * loader) and vm.c / encryption.c from cpu.a (the internal-flash driver and the ENC cipher).
 * Those archives are LLVM bitcode; the prototypes below are their own `declare`/`define` lines
 * (clang --target=pi32v2 -S -emit-llvm -x ir), and the structures follow the SDK's public
 * headers (include_lib/update/update.h, update_loader_download.h, uart_update.h). */
#ifndef MINI_CORE_JL_H
#define MINI_CORE_JL_H
#include <stdint.h>
#include <stddef.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t s32;

/* ---- uboot's hand-off (r0 at entry) and the record the libraries read (system.a init.c) ---- */
struct jl_flash_head {          /* the flash image's 32-byte header, as uboot keeps it */
    u16 crc;
    u16 size;
    u8  res[4];
    u32 flash_size;             /* field 3 */
    u8  fs_ver;
    u8  align;                  /* field 5 */
    u8  res2[2];
    u8  name[16];
};
struct jl_boot_arg {            /* what uboot passes in r0 */
    const struct jl_flash_head *fs_info;
    u32 sfc_base;               /* flash offset of the app area */
    u32 sfc_cpu;                /* CPU address it is mapped at */
    u16 chip_id;
    u16 trim;
    u8  bt_mac[8];
};
struct jl_boot_info {           /* JieLi's `boot_info`, 40 bytes */
    struct { u8 align; u32 vm_saddr; u32 res; u32 vm_size; } vm;
    struct { u32 base; u32 cpu; } sfc;
    u32 flash_size;
    u16 chip_id;
    u16 trim;
    u8  bt_mac[8];
};
extern struct jl_boot_info boot_info;

/* the 32-byte file entry of the flash file system (sdfile_file_head / jlfs_file_head) */
struct jl_file_head {
    u16 head_crc;
    u16 data_crc;
    u32 addr;
    u32 len;
    u8  attr;
    u8  res;
    u16 index;
    char name[16];
};

/* ---- cpu.a vm.c: the internal flash ---- */
int norflash_open(const char *name, void **device, void *arg);
int norflash_ioctl(void *device, u32 cmd, u32 arg);
int norflash_origin_read(void *buf, u32 offset, u32 len);
#define IOCTL_GET_CAPACITY 103u
#define IOCTL_SET_VM_INFO  0x40045601u

/* ---- update.a ---- */
typedef struct {
    void (*ch_init)(void (*resume_hdl)(void *priv), int (*sleep_hdl)(void *priv));
    u16 (*f_open)(void);
    u16 (*f_read)(void *fp, u8 *buff, u16 len);
    int (*f_seek)(void *fp, u8 type, u32 offset);
    u16 (*f_stop)(u8 err);
    int (*notify_update_content_size)(void *priv, u32 size);
    void (*ch_exit)(void *priv);
} update_op_api_t;

typedef struct {
    s32 type;
    void (*state_cbk)(int type, u32 status, void *priv);
    const update_op_api_t *p_op_api;
    u8 task_en;
} update_mode_info_t;

typedef struct { int stu; u8 err_code; } update_ret_code_t;

typedef struct {
    u32 loader_saddr;
    u32 priv_param;
    u32 (*update_param_write_hdl)(u32 priv, u8 *buf, u16 len);
} succ_report_t;

enum { UPDATE_TASK_INIT, UPDATE_CH_INIT, UPDATE_CH_SUCESS_REPORT, UPDATE_CH_EXIT };

void update_module_init(void (*cbk)(update_mode_info_t *info, u32 state, void *priv));
int  app_active_update_task_init(update_mode_info_t *info);

/* the hand-over record at UPDATA_BEG + 8 (update.h, the USE_SDFILE_NEW layout) */
typedef struct {
    u16 parm_crc;
    u16 parm_type;
    u16 parm_result;
    u16 magic;
    u8  file_path[32];
    u8  parm_priv[32];
    u32 ota_addr;
    u16 ext_arg_len;
    u16 ext_arg_crc;
} UPDATA_PARM;
typedef struct { u32 control_io_tx; u32 control_io_rx; u32 control_baud; u32 control_timeout; } UPDATA_UART;
#define UPDATA_NON         0x5A00u
#define UPDATA_READY       0x5A01u
#define UPDATA_SUCC        0x5A02u
#define UART_UPDATA        0x5A04u
/* ours, in the record's result field: a running system image asks for update mode. It writes the
 * record as the loader does (type 0, this result, UART_UPDATA as the kind, the CRC16) and
 * restarts the chip. No JieLi code gives this value a meaning. */
#define UPDATA_REQUEST     0x5AB1u
/* ours, the same way: a system image leaves this before it runs something that may hang (a RAM
 * module), with the watchdog set, and takes it away afterwards. A restart that finds it starts
 * the system image again, once; the record, checksum zeroed, is left for the system to read
 * what it had been doing (parm_priv is the system's). */
#define UPDATA_AGAIN       0x5AB2u
/* ours (image 10 on): the trial core leaves this, with its checksum, when it starts the system
 * image at power-on (a trial image whose stamp has TRIAL_BOOT_SYSTEM); the system image takes it
 * away once it has run a few seconds. A restart that finds it was one during the system image's
 * start, so the trial's entry starts the other firmware instead, once: a system image that
 * cannot start leaves the radio in a firmware that takes a cable update. */
#define UPDATA_BOOTING     0x5AB3u
/* ours, where the kind of update was, once the trial's entry check has acted on a record (the
 * checksum is zeroed with it, so the record cannot act twice): why the core was entered */
#define TRIAL_WHY_UPDATED  0xBF01u
#define TRIAL_WHY_REQUEST  0xBF02u
#define TRIAL_WHY_AGAIN    0xBF03u
#define TRIAL_WHY_BOOT     0xBF04u
/* a trial stamp with this bit starts the system image at power-on, not the other firmware
 * (EXIT held at power-on still gives the other firmware) */
#define TRIAL_BOOT_SYSTEM  4u   /* (not 2: trial image 2 has stamp 2) */
#define UPDATE_PARAM_MAGIC 0x5441u
extern u32 UPDATA_BEG;                       /* linker symbol: 0x2FF80 */
#define UPDATA_FLAG_ADDR ((UPDATA_PARM *)((u32)&UPDATA_BEG + 8u))

/* ---- what the core supplies to the libraries ---- */
u16  CRC16(const void *p, u32 len);
u16  CRC16_with_initval(const void *p, u32 len, u16 init);
void *malloc(u32 n);
void *zalloc(u32 n);
void free(void *p);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int  memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
void p33_soft_reset(void);
void os_time_dly(int ticks);
#define OS_TIMEOUT 11                        /* os_error.h: what os_sem_pend returns when nothing came */

/* ---- the cable UART (uart_poll.c), with the names of update.a's own driver ---- */
typedef struct { u16 rx; u16 tx; u8 input_channel; u8 output_channel; } uart_update_cfg;
void uart_hw_init(const uart_update_cfg *cfg, void (*cb)(void *buf, u32 len));
void uart_update_set_baud(u32 baud);
void uart_update_write(const u8 *data, u32 len);
void uart_set_dir(u8 mode);
void uart_poll(void);
int uart_tx_start(const u8 *data, u32 len);    /* system image only (UART_TX_START) */
int uart_tx_idle(void);

/* ---- core ---- */
void boot_info_init(const struct jl_boot_arg *arg);
int  core_flash_init(void);
void core_update_mode(void);
void core_power_hold(void);                  /* core_main.c: PB10 high again, before an update */
int  core_update_poll(void);
extern volatile u32 core_fault;

#endif
