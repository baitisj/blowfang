/* SPDX-License-Identifier: MIT
 * LINK PROBE ONLY, never flashed. Supplies every symbol the cable-update path of JieLi's
 * update.a needs so that the link closes, and records which are real and which are still
 * placeholders. The flash routines here REFUSE (return errors): the real ones (internal flash
 * on SPI0, code run from RAM, windows limited to the app area) are the next step and get their
 * own tests in the simulator. */
#include "jl_shim.h"
#include "../platform/platform.h"

/* real: CRC16-CCITT, polynomial 0x1021, initial value 0 (XMODEM), the checksum every field of
 * the Mini's .ufw container uses */
uint16_t CRC16(const void *p, uint32_t len)
{
    const uint8_t *b = p;
    uint16_t crc = 0;
    while (len--) {
        crc ^= (uint16_t)(*b++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

void *memcpy(void *d, const void *s, size_t n)
{
    uint8_t *dp = d;
    const uint8_t *sp = s;
    while (n--)
        *dp++ = *sp++;
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const uint8_t *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

/* real: the watchdog (platform/p33.c) under both of JieLi's names */
void clr_wdt(void) { wdt_clear(); }

/* real: the cable UART runs from 48 MHz on this board (stock sets it so) */
int clk_get(const char *name) { (void)name; return 48000000; }

/* real enough: logging and asserts go nowhere; an assert stops with the watchdog fed so the
 * radio can't transmit or write, and the cable update chord still works after a power cycle */
const int config_asser = 0;
const uint8_t log_tag_const_i_UPDATE = 0;
const uint8_t log_tag_const_e_UPDATE = 0;
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int printf(const char *fmt, ...) { (void)fmt; return 0; }
void cpu_assert_debug() { for (;;) wdt_clear(); }

/* PLACEHOLDERS (next step) */
int gpio_set_pull_down(uint32_t gpio, int on) { (void)gpio; (void)on; return 0; }
int gpio_set_pull_up(uint32_t gpio, int on) { (void)gpio; (void)on; return 0; }
void os_time_dly(int ticks) { for (volatile int i = 0; i < ticks * 1000; i++) wdt_clear(); }
int boot_info_get_sfc_base_addr(void) { return -1; }
int norflash_origin_read(void *buf, uint32_t addr, uint32_t len) { (void)buf; (void)addr; (void)len; return -1; }
uint8_t sfc_erase(int cmd, uint32_t addr) { (void)cmd; (void)addr; return 1; }
void p33_soft_reset(void) { for (;;) wdt_clear(); }

/* real: no dual bank, no external-flash update, no TWS, no JieLi settings store to keep */
const int support_dual_bank_update_en = 0;
const int support_norflash_update_en = 0;
const int support_ota_tws_same_time_new = 0;
const int support_vm_data_keep = 0;
void vm_backup_for_update(int a) { (void)a; }
int vm_defrag_for_update(void) { return 0; }
void vm_update_recover(uint8_t a) { (void)a; }

void *memset(void *d, int c, size_t n)
{
    uint8_t *p = d;
    while (n--)
        *p++ = (uint8_t)c;
    return d;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

uint16_t CRC16_with_initval(const void *p, uint32_t len, uint16_t init)
{
    const uint8_t *b = p;
    uint16_t crc = init;
    while (len--) {
        crc ^= (uint16_t)(*b++) << 8;
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
    }
    return crc;
}

int puts(const char *s) { (void)s; return 0; }
void printf_buf(const void *b, int n) { (void)b; (void)n; }

/* real: a bump heap in .bss for the update stage only (it never returns to the radio app:
 * it ends in the hand-over or a power cycle), so free() is a no-op */
static uint8_t heap[8192];
static uint32_t heap_used;
void *malloc(uint32_t n)
{
    n = (n + 3u) & ~3u;
    if (n > sizeof(heap) - heap_used)
        return (void *)0;
    void *p = &heap[heap_used];
    heap_used += n;
    return p;
}
void *zalloc(uint32_t n)
{
    void *p = malloc(n);
    if (p)
        memset(p, 0, n);
    return p;
}
void free(void *p) { (void)p; }

/* PLACEHOLDERS (next step): JieLi's cipher, chip id, pins, interrupts, task layer, and the
 * internal flash. Each flash routine REFUSES until the real driver and its tests exist. */
void doe(uint16_t key, void *buf, uint32_t len, uint32_t addr) { (void)key; (void)buf; (void)len; (void)addr; }
uint16_t get_chip_id(void) { return 0; }
int gpio_output_channle(uint32_t gpio, int ch) { (void)gpio; (void)ch; return 0; }
int gpio_set_die(uint32_t gpio, int on) { (void)gpio; (void)on; return 0; }
int gpio_set_direction(uint32_t gpio, int in) { (void)gpio; (void)in; return 0; }
int gpio_set_hd(uint32_t gpio, int on) { (void)gpio; (void)on; return 0; }
int gpio_set_output_value(uint32_t gpio, int v) { (void)gpio; (void)v; return 0; }
int gpio_uart_rx_input(uint32_t gpio, int uart, int ch) { (void)gpio; (void)uart; (void)ch; return 0; }
void request_irq(uint8_t irq, uint8_t prio, void (*h)(void), uint8_t cpu) { (void)irq; (void)prio; (void)h; (void)cpu; }
int os_sem_create(void *sem, int n) { (void)sem; (void)n; return 0; }
int os_sem_pend(void *sem, int timeout) { (void)sem; (void)timeout; return 0; }
int os_sem_post(void *sem) { (void)sem; return 0; }
int task_create(void (*f)(void *), void *arg, const char *name) { (void)f; (void)arg; (void)name; return -1; }
int task_kill(const char *name) { (void)name; return 0; }
int norflash_ioctl(void *dev, int cmd, uint32_t arg) { (void)dev; (void)cmd; (void)arg; return -1; }
int norflash_loader_start(int a) { (void)a; return -1; }
int norflash_read(void *dev, void *buf, uint32_t len, uint32_t addr) { (void)dev; (void)buf; (void)len; (void)addr; return -1; }
int norflash_write(void *dev, const void *buf, uint32_t len, uint32_t addr) { (void)dev; (void)buf; (void)len; (void)addr; return -1; }
void norflash_update_close(void) {}
int norflash_update_verify(int a, int b) { (void)a; (void)b; return -1; }
int sfc_read(void *buf, uint32_t addr, uint32_t len) { (void)buf; (void)addr; (void)len; return -1; }
int sfc_write(const void *buf, uint32_t addr, uint32_t len) { (void)buf; (void)addr; (void)len; return -1; }

/* the two library entry points the cable update uses */
typedef struct {
    int type;
    void (*state_cbk)(int type, uint32_t state, void *priv);
    const void *p_op_api;
    uint8_t task_en;
} update_mode_info_t;
void app_active_update_task_init(update_mode_info_t *info);
void uart_hw_init(void *cfg, void (*cb)(void *, uint32_t));

int main(void)
{
    if (update_keys_held()) {
        app_active_update_task_init((update_mode_info_t *)0);
        uart_hw_init((void *)0, (void (*)(void *, uint32_t))0);
    }
    for (;;)
        wdt_clear();
}
