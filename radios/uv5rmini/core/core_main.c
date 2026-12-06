/* SPDX-License-Identifier: MIT
 * The Mini update core: the small first part of app.bin that never changes. It holds the radio
 * on, and then either starts the system image that follows it or, with PTT-A and "=" held at
 * power-on (the stock chord), runs the cable update: JieLi's own update library stores the
 * loader from the .ufw and hands over to the bootloader, as the stock firmware does.
 *
 * A system image is started only if its header and checksum are right, so a half-written or
 * missing system leaves the radio in update mode instead of in a crash. */
#include "jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

void core_jump(u32 entry, void *info);

/* where the system image starts: fixed, right after the core's 48 KB of app.bin */
#define SYSTEM_BASE  0x01E0C000u
#define SYSTEM_MAGIC 0x59534642u             /* "BFSY" */
struct system_head {
    u32 magic;
    u32 entry;                               /* absolute, inside the image */
    u32 size;                                /* bytes from the header's start */
    u16 crc;                                 /* CRC16 of everything after this header */
    u16 head_crc;                            /* CRC16 of the 14 bytes before it */
};
#define SYSTEM_MAX (0x7C000u - 0x4000u - 0xC000u)

/* What the screen says in update mode: who is there, which build, and how it stands. */
#define CORE_BUILD '1'
#ifdef CORE_TRIAL
extern const u32 trial_stamp;                /* trial.S: set by tools/mini_image.py trial */
#endif

static void update_screen(const char *status)
{
#ifdef CORE_TRIAL
    static char build[] = "TRIAL 0";
    u32 n = trial_stamp & 15u;

    build[6] = (char)(n < 10 ? '0' + n : 'A' + n - 10);
#else
    static const char build[] = {'C', 'O', 'R', 'E', ' ', CORE_BUILD, 0};
#endif
    const char *lines[4] = {"BLOWFANG", "UPDATE", build, status};

    lcd_text(lines, 4);
}

volatile u32 core_state;                     /* 1 started, 2 system, 3 update mode, 4 flash fault */
volatile u32 core_last_result;               /* what the loader left in the hand-over record */
volatile int core_flash_status;

/* JieLi's update_result_get: read what the bootloader or loader left, then wipe the record so
 * it cannot act twice. */
static u16 update_result_take(void)
{
    UPDATA_PARM *p = UPDATA_FLAG_ADDR;
    u16 ret = UPDATA_NON;
    u16 crc = CRC16((u8 *)p + 2, sizeof(UPDATA_PARM) - 2);

    if (crc && crc == p->parm_crc)
        ret = p->parm_result;
    memset(p, 0, sizeof(UPDATA_PARM));
    return ret;
}

/* The power switch. The knob feeds the radio, PB10 keeps it fed after the knob is turned off,
 * and PB11 reads high while the knob is off (the stock table, as the GPL Mini firmware uses it).
 * The core holds PB10 so that an update cannot lose its power to a bumped knob, and lets go
 * when the knob has been off for a while with no update running: without this the knob could
 * not switch the radio off in update mode. Letting go is all it does. If the reading is wrong
 * and the knob is on, the power stays and the core goes on serving; the hold comes back when
 * the reading does, and before every update (core_power_hold, from uart_update.c). */
#define KNOB_OFF_POLLS 64u                   /* consecutive readings, one every 256 turns of the loop */
static u32 knob_off_polls;
static u8 knob_released;

void core_power_hold(void)
{
    knob_off_polls = 0;
    knob_released = 0;
    pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
}

static void power_switch_poll(void)
{
    if (!pin_get(PORTB_BASE, PIN_PWROFF)) {
        if (knob_released || knob_off_polls)
            core_power_hold();
        return;
    }
    if (knob_released || ++knob_off_polls < KNOB_OFF_POLLS)
        return;
    knob_released = 1;
    pin_out(PORTB_BASE, PIN_PWRHOLD, 0);
}

static const struct system_head *system_valid(void)
{
    const struct system_head *h = (const struct system_head *)SYSTEM_BASE;

    if (h->magic != SYSTEM_MAGIC || CRC16(h, 14) != h->head_crc)
        return 0;
    if (h->size <= sizeof(*h) || h->size > SYSTEM_MAX)
        return 0;
    if (h->entry < SYSTEM_BASE + sizeof(*h) || h->entry >= SYSTEM_BASE + h->size || (h->entry & 1u))
        return 0;
    if (CRC16(h + 1, h->size - sizeof(*h)) != h->crc)
        return 0;
    return h;
}

int main(void)
{
    const struct system_head *sys;

    core_state = 1;
    wdt_clear();
    pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
    core_last_result = update_result_take();

#ifndef CORE_TRIAL
    if (!update_keys_held()) {
        wdt_clear();
        sys = system_valid();
        if (sys) {
            core_state = 2;
            wdt_clear();
            core_jump(sys->entry, &boot_info);
        }
    }
#else
    /* The trial build (trial.S) is entered from another firmware's entry with the chord held:
     * it only ever runs the update, and what follows it in app.bin is not a system image. */
    (void)sys;
    (void)system_valid;
#endif

    /* update mode: the chord, or no system worth starting */
    core_state = 3;
    pin_in_pullup(PORTB_BASE, PIN_PWROFF);
    update_screen("READY");
    pin_out(PORTB_BASE, PIN_BL, 1);
    core_flash_status = core_flash_init();
    if (core_flash_status) {
        /* The flash is not laid out as expected: storing a loader would be a guess. Stay here,
         * lit, until the power is cycled. */
        core_state = 4;
        update_screen("FLASH ERR");
        for (u32 i = 0;; i++) {
            if ((i & 0xFFu) == 0) {
                wdt_clear();
                power_switch_poll();
            }
        }
    }
    core_update_mode();
    for (u32 i = 0;; i++) {
        core_update_poll();
        if ((i & 0xFFu) == 0) {
            wdt_clear();
            power_switch_poll();
        }
    }
}
