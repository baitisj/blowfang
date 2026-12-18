/* SPDX-License-Identifier: MIT
 * Time for the system image. Timer 2 counts the 24 MHz crystal divided by 512 (46,875 Hz, a
 * tick of 21.3 us, round the 16 bits in 1.4 s) and is read by polling: the image runs with
 * interrupts off, as the core does. The crystal is taken because its rate does not depend on
 * what the bootloader did to the PLL.
 *
 * Facts used, no code, from JieLi's fw-AC63_BT_SDK (Apache-2.0): the timer's registers
 * (include_lib/driver/cpu/br23/asm/br23.h JL_TIMER_TypeDef: CON, CNT, PRD) and the meaning of
 * CON's bits (cpu/br23/mcpwm.c timer_pwm_init and cpu/br23/irflt.c: bits 1:0 = 01 counts, bits
 * 3:2 = 10 take the crystal, bits 7:4 the divider, 1100 for 512; the period register has 16
 * bits). Whether the crystal on this board is 24 MHz is checked from the PC: the report gives
 * the image's milliseconds, and two reports a known time apart give the rate. */
#include "sys.h"
#include "tick.h"
#include "../../../c/common/wdog.h"

#define T2_CON REG32(0x1E0600u)
#define T2_CNT REG32(0x1E0604u)
#define T2_PRD REG32(0x1E0608u)
#define T_COUNT     0x0001u
#define T_SRC_OSC   0x0008u
#define T_DIV_512   0x00C0u

uint8_t tick_fault;
static u32 total, ms, rem, soft, t100, rem100;
static u16 last;

/* ---- the permanent watchdog (image 13, docs/watchdog.md): the P33 watchdog runs all the time
 * at 2^12 ms (4.1 s, as the radio's JieLi start leaves it: the net for a CPU that runs nothing
 * or reads no clock), and only the supervisor feeds it, every 128 ms at a clock read,
 * from the clock read, while the context running now checks in: the main loop, or a running
 * module through the module API (arena.c). Late: a line, then a restart at once (a module's
 * record makes the next boot say "mod hung"). ---- */
#define DOG_HW   0x1Cu                    /* on, 2^12 ms */
#define DOG_EVERY 128u                    /* ms between the supervisor's looks */
static wdog_t dog;
static u32 dog_t, dog_found;

void dog_set(u32 con)
{
    p33_and(P3_WDT_CON, 0xEFu);
    p33_write(P3_WDT_CON, 0);
    p33_write(P3_WDT_CON, con & 0x2Fu);
    if (con & 0x10u)
        p33_or(P3_WDT_CON, 0x10u);
    wdt_clear();
}

void dog_start(void)
{
    dog_found = p33_read(P3_WDT_CON) & 0x3Fu;
    dog_set(DOG_HW);
    wdog_init(&dog, ms, 0, 0);
}

void dog_back(void) { dog_set(dog_found); }    /* as found, for the update core */

void dog_seen(void) { wdog_seen(&dog); }

void dog_who(u32 who) { wdog_who(&dog, ms, who); }

static void dog_look(void)
{
    u32 late;

    dog_t = ms;
    late = wdog_service(&dog, ms);
    if (late == WDOG_FEED) {
        wdt_clear();
        return;
    }
    dog_late(late, dog.late_ms);                  /* main.c: the line, then the restart */
}

uint32_t tick_count(void)
{
    u16 now = (u16)T2_CNT;
    u16 d = (u16)(now - last);

    last = now;
    total += d;
    rem += (u32)d * 8u;                      /* 46.875 ticks a millisecond: 375 eighths */
    ms += rem / 375u;
    rem %= 375u;
    rem100 += (u32)d * 16u;                  /* 0.46875 ticks a 100 us: 75 sixteenths a tick... */
    t100 += rem100 / 75u;                    /* ...so 16 hundred-microseconds every 75 ticks */
    rem100 %= 75u;
    if (ms - dog_t >= DOG_EVERY)
        dog_look();
    return total;
}

uint32_t tick_ms(void)
{
    if (tick_fault) {
        if (++soft >= 256u) {
            soft = 0;
            ms++;
            if (ms - dog_t >= DOG_EVERY)
                dog_look();
        }
        return ms;
    }
    tick_count();
    return ms;
}

uint32_t tick_100us(void)
{
    if (tick_fault)
        return tick_ms() * 10u;
    tick_count();
    return t100;
}

void tick_init(void)
{
    u32 first;

    T2_CON = 0;
    T2_PRD = 0xFFFFu;
    T2_CNT = 0;
    T2_CON = T_SRC_OSC | T_DIV_512;
    T2_CON |= T_COUNT;
    total = ms = rem = soft = t100 = rem100 = 0;
    last = (u16)T2_CNT;
    /* it must move: a tick is a few thousand instructions at most */
    first = T2_CNT;
    tick_fault = 1;
    for (u32 i = 0; i < 400000u; i++) {
        if (T2_CNT != first) {
            tick_fault = 0;
            break;
        }
    }
}

/* A wait by the timer, with a bound in loop passes far beyond what the wait can take, so a
 * timer that stops cannot hang the image; then, and with a timer that never counted, the rest
 * of the wait is loop passes (about right for a 48 MHz clock, long on a faster one). */
void tick_delay_us(uint32_t us)
{
    u32 ticks = (us >> 6) * 3u + (((us & 63u) * 3u) >> 6) + 1u;       /* us * 3 / 64, and one */
    u32 start, guard = 0, limit = us * 64u + 400000u;

    if (!tick_fault) {
        start = tick_count();
        while (tick_count() - start < ticks) {
            if (++guard > limit) {
                tick_fault = 1;
                break;
            }
        }
        if (!tick_fault)
            return;
    }
    while (us) {
        u32 n = us > 1000u ? 1000u : us;

        sys_wait(n * 6u);
        tick_ms();
        us -= n;
    }
}
