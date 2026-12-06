/* SPDX-License-Identifier: MIT
 * What JieLi's update library and flash driver need around them, for a core that runs one thing
 * at a time with interrupts off: C library pieces, a heap, the checksum, silent logging, a
 * task layer reduced to "wait while polling the cable", and the guard that keeps every flash
 * write and erase inside JieLi's settings area (where the update library stores the loader). */
#include "jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

volatile u32 core_fault;                 /* non-zero: something that must never happen did */
#define FAULT_NO_TASKS   0x54410001u
#define FAULT_EXT_FLASH  0x54410002u
#define FAULT_ASSERT     0x54410003u

/* ---- C library ---- */
void *memcpy(void *d, const void *s, size_t n)
{
    u8 *dp = d;
    const u8 *sp = s;
    while (n--)
        *dp++ = *sp++;
    return d;
}

void *memset(void *d, int c, size_t n)
{
    u8 *p = d;
    while (n--)
        *p++ = (u8)c;
    return d;
}

int memcmp(const void *a, const void *b, size_t n)
{
    const u8 *x = a, *y = b;
    for (; n; n--, x++, y++)
        if (*x != *y)
            return *x - *y;
    return 0;
}

size_t strlen(const char *s)
{
    size_t n = 0;
    while (s[n])
        n++;
    return n;
}

int strcmp(const char *a, const char *b)
{
    while (*a && *a == *b)
        a++, b++;
    return (u8)*a - (u8)*b;
}

/* ---- CRC16-CCITT, polynomial 0x1021, initial value 0: every checksum of the .ufw container,
 * the flash file system and the hand-over record. (JieLi's CRC16 uses the chip's CRC unit under
 * a mutex; this one is plain C, so it needs neither.) ---- */
u16 CRC16_with_initval(const void *p, u32 len, u16 crc)
{
    const u8 *b = p;
    while (len--) {
        crc ^= (u16)(*b++ << 8);
        for (int i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (u16)((crc << 1) ^ 0x1021u) : (u16)(crc << 1);
    }
    return crc;
}

u16 CRC16(const void *p, u32 len) { return CRC16_with_initval(p, len, 0); }

/* ---- heap: first fit with merging, for the library's few buffers. An update that fails and is
 * tried again must find the memory free again, so free() is real. ---- */
#define HEAP_SIZE 0x8000u
struct blk { u32 size; u32 used; };              /* size counts the header */
static u32 heap[HEAP_SIZE / 4];
static u8 heap_ready;

static struct blk *blk_next(struct blk *b) { return (struct blk *)((u8 *)b + b->size); }
static int blk_end(struct blk *b) { return (u8 *)b >= (u8 *)heap + HEAP_SIZE; }

void *malloc(u32 n)
{
    struct blk *b = (struct blk *)heap;
    if (!heap_ready) {
        b->size = HEAP_SIZE;
        b->used = 0;
        heap_ready = 1;
    }
    n = ((n + 3u) & ~3u) + sizeof(struct blk);
    for (; !blk_end(b); b = blk_next(b)) {
        if (b->used)
            continue;
        while (!blk_end(blk_next(b)) && !blk_next(b)->used)
            b->size += blk_next(b)->size;        /* merge the free blocks after it */
        if (b->size < n)
            continue;
        if (b->size - n >= sizeof(struct blk) + 16u) {
            struct blk *rest = (struct blk *)((u8 *)b + n);
            rest->size = b->size - n;
            rest->used = 0;
            b->size = n;
        }
        b->used = 1;
        return b + 1;
    }
    return 0;
}

void *zalloc(u32 n)
{
    void *p = malloc(n);
    if (p)
        memset(p, 0, n);
    return p;
}

void free(void *p)
{
    if (p)
        ((struct blk *)p - 1)->used = 0;
}

/* ---- logging and asserts: silent. With config_asser 0 the libraries reset the chip on a failed
 * assert (p33_soft_reset) instead of calling cpu_assert_debug. ---- */
const int config_asser = 0;
const u8 log_tag_const_i_UPDATE = 0;
const u8 log_tag_const_e_UPDATE = 0;
const u8 log_tag_const_i_VM = 0;
const u8 log_tag_const_e_VM = 0;
void log_print(int level, const char *tag, const char *fmt, ...) { (void)level; (void)tag; (void)fmt; }
int printf(const char *fmt, ...) { (void)fmt; return 0; }
int puts(const char *s) { (void)s; return 0; }
int putchar(int c) { return c; }
void put_buf(const void *b, int n) { (void)b; (void)n; }
void printf_buf(const void *b, int n) { (void)b; (void)n; }
void cpu_assert_debug(void)
{
    core_fault = FAULT_ASSERT;
    p33_soft_reset();
}

/* ---- clocks, watchdog, reset ---- */
/* "sys" and "lsb" scale delays and the receive time-out, "uart" sets the baud rate. The cable
 * UART runs from 48 MHz with no clock set-up after the bootloader (the stock app's 9600 baud on
 * the wire is BAUD = 48 MHz / 9600 / 4 - 1); the others are taken as 48 MHz too. A slower real
 * system clock only stretches the delays. */
int clk_get(const char *name) { (void)name; return 48000000; }
void clr_wdt(void) { wdt_clear(); }

/* power_hw.c p33_soft_reset: P33_CON_SET(0xA0, 4, 1, 1), bit 4 of P3_PR_PWR; the boot ROM's own
 * soft reset writes the same register. RAM survives it: that is how the hand-over record at
 * UPDATA_BEG reaches the bootloader. */
void p33_soft_reset(void)
{
    p33_or(0xA0u, 0x10u);
    for (;;)
        ;
}

/* The flash driver brackets its RAM routines with these; the core never enables interrupts. */
void local_irq_disable(void) {}
void local_irq_enable(void) {}

/* vm.c spi_get_port (power_port.c): which pin is the flash's chip select. In RAM like the
 * original: the driver calls it between suspending the flash controller and using SPI0. */
__attribute__((section(".volatile_ram_code"), noinline))
int spi_get_port(void) { return (int)((REG32(0x1E511Cu) >> 5) & 1u); }

/* ---- the task layer, reduced. One thread: a semaphore is a counter, and waiting for it polls
 * the cable UART, whose receive callback is what posts it. ---- */
int os_mutex_create(void *m) { (void)m; return 0; }
int os_mutex_pend(void *m, int timeout) { (void)m; (void)timeout; return 0; }
int os_mutex_post(void *m) { (void)m; return 0; }

int os_sem_create(void *sem, int n) { *(volatile u32 *)sem = (u32)n; return 0; }
int os_sem_post(void *sem) { ++*(volatile u32 *)sem; return 0; }

/* One tick is 10 ms on JieLi's system; here it is a counted loop sized for a 48 MHz core, so a
 * faster core only shortens it (2.5 times at 120 MHz, the fastest this chip ran in anyone's
 * measurements: the library's 500-tick wait for a reply is then still 2 s, and a full 512-byte
 * reply takes 0.55 s at 9600 baud). */
#define POLLS_PER_TICK 3000u

int os_sem_pend(void *sem, int timeout)
{
    volatile u32 *count = sem;
    u32 polls = (u32)timeout * POLLS_PER_TICK;

    for (u32 i = 0;; i++) {
        if (*count) {
            --*count;
            return 0;
        }
        if (timeout >= 0 && i >= polls)
            return OS_TIMEOUT;
        uart_poll();
        if ((i & 0xFFu) == 0)
            wdt_clear();
    }
}

void os_time_dly(int ticks)
{
    for (u32 i = 0; i < (u32)ticks * POLLS_PER_TICK; i++) {
        uart_poll();
        if ((i & 0xFFu) == 0)
            wdt_clear();
    }
}

/* Never reached: the core starts the update with task_en 0, and the settings store's own
 * timers and messages belong to code the linker keeps but nothing calls. */
u32 jiffies;
u8 jiffies_unit = 10;
int task_create(void (*f)(void *), void *arg, const char *name) { (void)f; (void)arg; (void)name; core_fault = FAULT_NO_TASKS; return -1; }
int task_kill(const char *name) { (void)name; return 0; }
int os_taskq_post_type(const char *name, int type, int argc, int *argv) { (void)name; (void)type; (void)argc; (void)argv; core_fault = FAULT_NO_TASKS; return -1; }
u16 usr_timer_add(void *priv, void (*f)(void *), u32 msec, u8 prio) { (void)priv; (void)f; (void)msec; (void)prio; core_fault = FAULT_NO_TASKS; return 0; }

/* ---- update options: one bank, the loader in the internal flash, nothing kept of JieLi's
 * settings store (the Mini keeps its settings in the external flash) ---- */
const int support_dual_bank_update_en = 0;
const int support_norflash_update_en = 0;
const int support_ota_tws_same_time_new = 0;
const int support_vm_data_keep = 0;
const int vm_max_size_config = 0;
int norflash_loader_start(int a) { (void)a; core_fault = FAULT_EXT_FLASH; return -1; }
void norflash_update_close(void) { core_fault = FAULT_EXT_FLASH; }
int norflash_update_verify(int a, int b) { (void)a; (void)b; core_fault = FAULT_EXT_FLASH; return -1; }

/* ---- the write guard. JieLi's flash driver asks this before every program and erase
 * (sdfile_check_write_protect; non-zero refuses). The core answers for one area only: JieLi's
 * settings ("VM") area, as the image's own file table gives it. The bootloader, the app, the
 * voice prompts and the keys at the end of the flash can therefore not be written by the core,
 * whatever the update library or a damaged .ufw asks for. ---- */
u32 core_guard_refused;

int sdfile_check_write_protect(u32 addr, u32 size)
{
    u32 lo = boot_info.vm.vm_saddr, len = boot_info.vm.vm_size;

    if (len && size <= len && addr >= lo && addr - lo <= len - size)
        return 0;
    core_guard_refused++;
    return 1;
}

u32 sdfile_get_disk_capacity(void)
{
    u32 cap = 0;
    norflash_ioctl(0, IOCTL_GET_CAPACITY, (u32)&cap);
    return cap;
}
