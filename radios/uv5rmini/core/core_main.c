/* SPDX-License-Identifier: MIT
 * The Mini update core: the small first part of app.bin that never changes. It holds the radio
 * on, and then either starts the system image that follows it or, with PTT-A and "=" held at
 * power-on (the stock chord), runs the cable update: JieLi's own update library stores the
 * loader from the .ufw and hands over to the bootloader, as the stock firmware does.
 *
 * A system image is started only if its header and checksum are right, so a half-written or
 * missing system leaves the radio in update mode instead of in a crash. A running system image
 * gets back to update mode without the keys by leaving a request in the hand-over record and
 * restarting the chip (UPDATA_REQUEST, jl.h).
 *
 * The trial build (trial.S) sits behind another firmware and is entered from that firmware's
 * entry: with the chord held it runs the update; entered by itself at the first start after an
 * update (trial_auto.c) it starts the system image that follows it, if there is one, so a
 * system image under test runs once for each flash and the other firmware is back at the next
 * power-on. */
#include "jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

void core_jump(u32 entry, void *info);

/* where the system image starts: fixed, right after the core's 48 KB of app.bin */
#ifdef CORE_TRIAL
#define SYSTEM_BASE  (TRIAL_BASE + 0xC000u)
#else
#define SYSTEM_BASE  0x01E0C000u
#endif
#define SYSTEM_MAGIC 0x59534642u             /* "BFSY" */
struct system_head {
    u32 magic;
    u32 entry;                               /* absolute, inside the image */
    u32 size;                                /* bytes from the header's start */
    u16 crc;                                 /* CRC16 of everything after this header */
    u16 head_crc;                            /* CRC16 of the 14 bytes before it */
};
#define SYSTEM_MAX (0x78000u - (SYSTEM_BASE - 0x01E00000u))    /* to the end of the app area */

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
volatile u32 core_entry_reason;              /* entry_reason() */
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

/* Why the core runs: 0 = the keys, or nothing to say; 1 = a trial image entered by itself after
 * an update (trial_auto.c left 0xBF01 where the kind of update was); 2 = the system image asked
 * for update mode; 3 = the system image was running something that could hang and a restart
 * came (UPDATA_AGAIN): it is started again. The record is read once and wiped, but for reason
 * 3: then it is left with its checksum zeroed and TRIAL_WHY_AGAIN in it, for the system image
 * to read and wipe; 4 = power-on, a trial stamp with TRIAL_BOOT_SYSTEM (trial_auto.c). */
static u32 entry_reason(void)
{
    UPDATA_PARM *p = UPDATA_FLAG_ADDR;
    u32 why = 0;

#ifdef CORE_TRIAL
    if (p->parm_crc == 0 && p->parm_type == 0) {
        if (p->magic == TRIAL_WHY_UPDATED && p->parm_result == UPDATA_SUCC)
            why = 1;
        else if (p->magic == TRIAL_WHY_REQUEST && p->parm_result == UPDATA_REQUEST)
            why = 2;
        else if (p->magic == TRIAL_WHY_AGAIN && p->parm_result == UPDATA_AGAIN)
            return 3;
        else if (p->magic == TRIAL_WHY_BOOT && p->parm_result == UPDATA_BOOTING)
            why = 4;
    }
#else
    /* at the entry nothing has looked at the record yet */
    if (p->parm_type == 0 && p->parm_result == UPDATA_AGAIN && p->magic == UART_UPDATA && p->parm_crc
        && CRC16((u8 *)p + 2, sizeof(UPDATA_PARM) - 2) == p->parm_crc) {
        p->parm_crc = 0;
        p->magic = TRIAL_WHY_AGAIN;
        return 3;
    }
#endif
    core_last_result = update_result_take();
    if (core_last_result == UPDATA_REQUEST)
        why = 2;
    return why;
}

#ifdef CORE_TRIAL
/* power-on (reason 4): UPDATA_BOOTING with its checksum, as a loader writes its result, for
 * the trial's entry to find if a restart comes before the system image takes it away */
static void booting_record(void)
{
    UPDATA_PARM *p = UPDATA_FLAG_ADDR;

    memset(p, 0, sizeof(UPDATA_PARM));
    p->parm_result = UPDATA_BOOTING;
    p->magic = UART_UPDATA;
    p->parm_crc = CRC16((u8 *)p + 2, sizeof(UPDATA_PARM) - 2);
}
#endif

static const struct system_head *system_valid(void)
{
    const struct system_head *h = (const struct system_head *)SYSTEM_BASE;

    if (h->magic != SYSTEM_MAGIC || CRC16(h, 14) != h->head_crc)
        return 0;
    if (h->size <= sizeof(*h) || h->size > SYSTEM_MAX)
        return 0;
    if (h->entry < SYSTEM_BASE + sizeof(*h) || h->entry >= SYSTEM_BASE + h->size || (h->entry & 1u))
        return 0;
    /* the body in pieces, with the watchdog fed between them: the checksum costs about 57
     * instructions a byte, so a large system image would otherwise be millions of instructions
     * with no feed */
    {
        const u8 *p = (const u8 *)(h + 1);
        u32 left = h->size - sizeof(*h);
        u16 crc = 0;

        while (left) {
            u32 n = left > 2048u ? 2048u : left;

            crc = CRC16_with_initval(p, n, crc);
            p += n;
            left -= n;
            wdt_clear();
        }
        if (crc != h->crc)
            return 0;
    }
    return h;
}

int main(void)
{
    const struct system_head *sys;
    u32 why;

    core_state = 1;
    wdt_clear();
    pin_out(PORTB_BASE, PIN_PWRHOLD, 1);
    why = entry_reason();
    core_entry_reason = why;

#ifndef CORE_TRIAL
    if (why != 2 && !update_keys_held()) {
#else
    /* trial.S has read the keys already: entered by itself after an update, the system image
     * behind the core gets its one run; the chord or a request means update mode */
    if (why == 1 || why == 3 || why == 4) {
#endif
        wdt_clear();
        sys = system_valid();
        if (sys) {
            core_state = 2;
            wdt_clear();
#ifdef CORE_TRIAL
            if (why == 4)
                booting_record();
#endif
            core_jump(sys->entry, &boot_info);
        }
    }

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
