/* bt/bt_rt.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). The C library pieces, silent logs, the controller's build choices and entry points, the way out (esc_run/esc_out).
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
/* ---- the C library pieces the controller calls (no libc in a module); kept through the
 * link-time optimisation, which may emit calls to them late ---- */
#define KEEP __attribute__((used))
#ifndef BLE_HOST
KEEP void *memcpy(void *d, const void *s, unsigned n) {
  u8 *a = d;
  const u8 *b = s;
  while (n--) *a++ = *b++;
  return d;
}
KEEP void *memset(void *d, int c, unsigned n) {
  u8 *a = d;
  while (n--) *a++ = (u8)c;
  return d;
}
KEEP int memcmp(const void *x, const void *y, unsigned n) {
  const u8 *a = x, *b = y;
  for (; n; n--, a++, b++)
    if (*a != *b) return *a - *b;
  return 0;
}
KEEP unsigned strlen(const char *s) {
  unsigned n = 0;
  while (s[n]) n++;
  return n;
}
KEEP char *strcpy(char *d, const char *s) {
  char *r = d;
  while ((*d++ = *s++)) {}
  return r;
}
#endif
/* CRC-16/CCITT as JieLi's CRC16 (init 0); the controller checks its saved trims with it */
u16 CRC16(const void *p, u32 len) {
  const u8 *b = p;
  u16 crc = 0;
  while (len--) {
    crc ^= (u16)(*b++ << 8);
    for (int i = 0; i < 8; i++) crc = (u16)(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
  }
  return crc;
}

/* ---- logs: all off (a tag at 0 keeps the library from formatting anything) ---- */
#define TAG(n) const char log_tag_const_##n = 0;
TAG(d_Analog) TAG(e_Analog) TAG(i_Analog) TAG(d_LE_BB) TAG(e_LE_BB) TAG(i_LE_BB) TAG(d_LL)
TAG(e_LL) TAG(i_LL) TAG(e_HCI_STD) TAG(i_HCI_STD) TAG(e_LL_ADV) TAG(e_LL_INIT) TAG(e_LL_M)
TAG(i_LL_M) TAG(e_LL_SCAN) TAG(i_LL_SCAN) TAG(i_HCI_LL) TAG(i_HCI_LL5) TAG(i_HCI_LMP) TAG(i_LMP)
TAG(i_LL_E) TAG(d_LL_E) TAG(i_LL_ADV) TAG(i_LL_PHY) TAG(i_LL_S) TAG(i_RF) TAG(i_Thread)
#ifdef BT_KBD
TAG(i_LL_INIT)                                     /* the central's connection set-up */
#ifdef BT_KBD_AFH
TAG(e_LL_AFH) TAG(i_LL_AFH)
#endif
#endif
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
#ifndef BLE_HOST
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
#endif
void printf_buf(const void *b, int n) { (void)b; (void)n; }

/* ---- the controller's build choices (JieLi's apps/spp_and_le lib_btctrler_config.c, for one
 * LE link as advertiser and slave, no encryption, 1M PHY, 27-byte packets) ---- */
#ifdef BT_IMAGE
/* The image's controller (image 8, level 5): classic and LE together, for the headset's HFP
 * gateway (inquiry, paging as master, eSCO, SSP) beside the LE service and keyboard; values as
 * JieLi's apps/spp_and_le lib_btctrler_config.c gives them with EDR on, the emitter's choices
 * (inquiry, master) where the headset needs them. */
const int config_btctler_modules = 1 | 2;          /* BT_MODULE_CLASSIC | BT_MODULE_LE */
const int config_btctler_mode = 1;                 /* BT_NORMAL */
const int config_btctler_hci_standard = 0;
const unsigned long long config_btctler_le_features = 1;   /* LE encryption */
const int config_btctler_le_roles = 1 | 2 | 4 | 8 | 16;
const int config_btctler_le_hw_nums = 2;
const int config_btctler_le_rx_nums = 7;
const int config_btctler_le_acl_packet_length = 27;
const int config_btctler_le_acl_total_nums = 7;
const int config_btctler_le_master_multilink = 0;
const int config_btctler_le_slave_multilink = 0;
const int config_btctler_le_afh_en = 0;
const int config_btctler_le_slave_conn_update_winden = 500;
const int config_btctler_single_carrier_en = 0;    /* (1 is for LE alone) */
const int config_force_bt_pwr_tab_using_normal_level = 0;
const int config_bt_temperature_pll_trim = 0;
const int CONFIG_WIFI_DETECT_ENABLE = 0;
const int CONFIG_TEST_DUT_CODE = 0, CONFIG_TEST_FCC_CODE = 0, CONFIG_TEST_DUT_ONLY_BOX_CODE = 0;
const int CONFIG_BREDR_INQUIRY = 1;                /* the gateway finds the headset */
const int ble_disable_wait_enable = 1;
const int config_asser = 0;
u32 config_vendor_le_bb = 0;
const int config_btctler_bredr_master = 1;         /* the gateway pages the headset */
const int CONFIG_LMP_MASTER_ESCO_ENABLE = 1;
const int CONFIG_LMP_NAME_REQ_ENABLE = 1;
const int CONFIG_LMP_PASSKEY_ENABLE = 1;
const int CONFIG_BTCTLER_TWS_ENABLE = 0;
const int CONFIG_BTCTLER_FAST_CONNECT_ENABLE = 0;
const int CONFIG_ESCO_MUX_RX_BULK_ENABLE = 0;
const int CONFIG_INQUIRY_PAGE_OFFSET_ADJUST = 0;
const int ESCO_FORWARD_ENABLE = 0;
const int config_btctler_dual_a2dp = 0;
const int config_bredr_afh_user = 0;
const int config_bt_function = 0;
const int config_bt_security_vulnerability = 0;
const int config_btctler_eir_version_info_len = 0;
const int config_update_mode = 0;
const u8 rx_fre_offset_adjust_enable = 1;
#else
const int config_btctler_modules = 2;              /* BT_MODULE_LE */
/* BT_NORMAL; -D BT_CTLR_MODE=5 adds the LE direct test mode (bit 2: the HCI LE test commands
 * and the test's hardware, dut_le_hw_open at the controller's start; mod/bttx.c) */
#ifndef BT_CTLR_MODE
#define BT_CTLR_MODE 1
#endif
const int config_btctler_mode = BT_CTLR_MODE;
const int config_btctler_hci_standard = 0;
#ifdef BT_KBD
/* with the keyboard host: also LE_MASTER | LE_SCAN | LE_INIT (1, 8, 16), and LE encryption
 * (feature bit 0) for the keyboard's link; a second link record when the BLE-KISS service
 * advertises beside it */
#ifdef BT_DLE
/* -D BT_DLE: LE Data Length Extension (feature bit 5) and 251-byte packets, as JieLi's
 * CONFIG_BLE_HIGH_SPEED: a peer may then send a frame longer than 27 bytes in one packet (the
 * stand-in keyboard's 65-byte SC public key: hamlet held its later pieces, 2026-12-08) */
const unsigned long long config_btctler_le_features = 1 | 1u << 5;
#else
const unsigned long long config_btctler_le_features = 1;
#endif
#ifdef BT_SERIAL
const int config_btctler_le_roles = 1 | 2 | 4 | 8 | 16;
const int config_btctler_le_hw_nums = 2;
#else
const int config_btctler_le_roles = 1 | 8 | 16;
const int config_btctler_le_hw_nums = 1;
#endif
#else
const unsigned long long config_btctler_le_features = 0;
#ifndef BT_LE_ROLES
#define BT_LE_ROLES (2 | 4)                        /* LE_SLAVE | LE_ADV; mod/btrx.c adds LE_SCAN (8) */
#endif
const int config_btctler_le_roles = BT_LE_ROLES;
const int config_btctler_le_hw_nums = 1;
#endif
const int config_btctler_le_rx_nums = 7;
#ifdef BT_DLE
const int config_btctler_le_acl_packet_length = 251;
#else
const int config_btctler_le_acl_packet_length = 27;
#endif
const int config_btctler_le_acl_total_nums = 7;
const int config_btctler_le_master_multilink = 0;
const int config_btctler_le_slave_multilink = 0;
#if defined(BT_KBD) && defined(BT_KBD_AFH)
const int config_btctler_le_afh_en = 1;            /* (JieLi's apps turn it on with any client role) */
#else
const int config_btctler_le_afh_en = 0;
#endif
const int config_btctler_le_slave_conn_update_winden = 500;
const int config_btctler_single_carrier_en = 1;    /* LE only */
const int config_force_bt_pwr_tab_using_normal_level = 0;
const int config_bt_temperature_pll_trim = 0;
const int CONFIG_WIFI_DETECT_ENABLE = 0;
const int CONFIG_TEST_DUT_CODE = 0, CONFIG_TEST_FCC_CODE = 0, CONFIG_TEST_DUT_ONLY_BOX_CODE = 0;
const int CONFIG_BREDR_INQUIRY = 0;
const int ble_disable_wait_enable = 1;
const int config_asser = 0;
u32 config_vendor_le_bb = 0;
#endif

/* ---- the controller's own entry points (hci_ll.h, btcontroller) ---- */
typedef struct {
  const char *name;
  void (*init)(const void *config);
  int (*open)(void);
  int (*close)(void);
  void (*register_packet_handler)(void (*handler)(int type, const u8 *packet, int size));
  int (*can_send_packet_now)(u8 type);
  int (*send_packet)(int type, const u8 *packet, int size);
  int (*set_baudrate)(u32 baud);
  void (*reset_link)(void);
  void (*set_sco_config)(u16 voice, int n);
} hci_transport_t;
int btctrler_task_init(const hci_transport_t *t, const void *config);
void bt_pll_para(u32 osc, u32 sys, u8 low_power, u8 xosc);
void bt_max_pwr_set(u8 pwr, u8 pg_pwr, u8 iq_pwr, u8 ble_pwr);   /* the power steps, the last one LE's (0 to 9) */
int le_controller_set_mac(void *addr);
void ll_hci_init(void);
void ll_hci_adv_set_params(u16 min, u16 max, u8 type, u8 direct_type, u8 *direct, u8 map, u8 filter);
void ll_hci_adv_set_data(u8 len, u8 *data);
void ll_hci_adv_scan_response_set_data(u8 len, u8 *data);
int ll_hci_adv_enable(int enable);
int ll_hci_disconnect(u16 handle, u8 reason);   /* HCI Disconnect, posted to the controller's task */
void ll_hci_set_event_mask(const u8 *mask);        /* which LE events it reports */
void dev_hci_set_event_mask(const u8 *mask);       /* and which events at all */
#ifdef BT_KBD                                      /* the central's calls (bt_kbd.c) */
void ll_hci_scan_set_params(u8 type, u16 interval, u16 window);
int ll_hci_scan_enable(u8 enable, u8 filter_duplicates);
int ll_hci_create_conn_ext(const u8 *param);       /* HCI LE Create Connection's 25 bytes */
int ll_hci_create_conn_cancel(void);
int ll_hci_start_encryption(u16 handle, u32 rand_lo, u32 rand_hi, u16 ediv, const u8 *ltk);
int ll_hci_get_le_rand(void);                      /* answered by a command complete (0x2018) */
void ll_hci_set_data_length(u16 handle, u16 tx_octets, u16 tx_time);
int ll_hci_connection_update(u16 handle, u16 int_min, u16 int_max, u16 latency, u16 timeout,
                             u16 ce_min, u16 ce_max);
#endif

/* ---- leaving: esc_run calls f(arg) with the registers it needs to come back saved on the
 * stack; esc_out(rc), from anywhere below, unwinds to there and makes esc_run return rc ---- */
KEEP u32 esc_sp;
int esc_run(void (*f)(void *), void *arg);
void esc_out(int rc) __attribute__((noreturn));
#ifndef BLE_HOST
__asm__(
  "	.section .text.esc_run,\"ax\"\n"
  "	.globl esc_run\n"
  "esc_run:\n"
  "	[--sp] = {rets, r14-r4}\n"
  "	r2 = esc_sp\n"
  "	r3 = sp\n"
  "	[r2+0] = r3\n"
  "	r3 = r0\n"
  "	r0 = r1\n"
  "	call r3\n"
  "	{pc, r14-r4} = [sp++]\n"
  "	.section .text.esc_out,\"ax\"\n"
  "	.globl esc_out\n"
  "esc_out:\n"
  "	r2 = esc_sp\n"
  "	r3 = [r2+0]\n"
  "	sp = r3\n"
  "	{pc, r14-r4} = [sp++]\n");
#endif

