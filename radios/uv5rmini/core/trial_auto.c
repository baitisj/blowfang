/* SPDX-License-Identifier: MIT
 * The trial build's second way in, for a bench nobody is standing at: the first start after a
 * cable update that the loader finished with "success" enters the update core once, with no
 * key held. Only a trial image with an odd stamp does this, so "trial 1" comes up in the core
 * by itself and "trial 2", sent through that core, comes up in the other firmware again.
 *
 * The loader ends every update by writing its result into the hand-over record in RAM
 * (UPDATA_PARM at 0x2FF88: type 0, result, the kind of update, a CRC16 over the 78 bytes after
 * the checksum) and restarting the chip; JieLi's own applications read it at their next start
 * (update_result_get). The record is spoiled before the core is entered, so it acts once: a
 * core that fails is left by a restart or a power cycle, and the other firmware runs again.
 * What is left in it tells the core why it runs (TRIAL_WHY_*, jl.h): after an update the core
 * starts the system image behind it, if there is one.
 *
 * A system image that wants update mode leaves the same kind of record with UPDATA_REQUEST as
 * the result and restarts the chip; that is honoured whatever the stamp. So is UPDATA_AGAIN,
 * which a system image leaves while it runs a RAM module: a watchdog reset then starts the
 * system image again instead of the other firmware, once.
 * If the record does not live through the restart on a radio, nothing here happens and the
 * chord is the way in, as before.
 *
 * A stamp with TRIAL_BOOT_SYSTEM (image 10 on, jl.h) also starts the system image at power-on:
 * when no record acts, the core is entered with TRIAL_WHY_BOOT and starts it (core_main.c),
 * leaving UPDATA_BOOTING behind with its checksum until the system image has run a while. A
 * restart that finds that record came during the system image's start: the other firmware
 * runs instead, once, so an image that cannot start still leaves a firmware that takes a cable
 * update. EXIT held at power-on gives the other firmware too (EXIT is the key matrix's column
 * PA6 and row PC2; PC2 alone low is "=", the update chord's key, so PC2 must read high with
 * PA6 left as found before PA6 is driven low; PA6 is put back as found).
 *
 * Called from trial.S on the bootloader's stack, before crt0: no data, no constants in RAM,
 * no call into anything else (the Makefile checks the object). */
#include "jl.h"
#include "../platform/ac695n.h"

extern const u32 trial_stamp;                /* trial.S: set by tools/mini_image.py trial */

#define EXIT_COL 6u                          /* PA6: the key matrix's column of EXIT */
#define EXIT_ROW 2u                          /* PC2: its row (trial.S's update_keys_held set its pull-up) */

static int exit_held(void)
{
    u32 dir = PORT_DIR(PORTA_BASE), out = PORT_OUT(PORTA_BASE), die = PORT_DIE(PORTA_BASE);
    u32 m = 1u << EXIT_COL;
    int held = 1;

    for (volatile u32 i = 0; i < 600u; i++)
        ;
    if (!((PORT_IN(PORTC_BASE) >> EXIT_ROW) & 1u))
        return 0;                            /* "=" (or the row low anyway): not EXIT */
    PORT_DIE(PORTA_BASE) = die | m;
    PORT_OUT(PORTA_BASE) = out & ~m;
    PORT_DIR(PORTA_BASE) = dir & ~m;
    for (u32 k = 0; k < 3u; k++) {
        for (volatile u32 i = 0; i < 400u; i++)
            ;
        if ((PORT_IN(PORTC_BASE) >> EXIT_ROW) & 1u)
            held = 0;
    }
    PORT_DIR(PORTA_BASE) = dir;
    PORT_OUT(PORTA_BASE) = out;
    PORT_DIE(PORTA_BASE) = die;
    return held;
}

int trial_after_update(void)
{
    volatile u16 *rec = (volatile u16 *)((u32)&UPDATA_BEG + 8u);
    const volatile u8 *b = (const volatile u8 *)rec + 2;
    u16 crc = 0, why = 0;

    for (u32 n = 0; n < sizeof(UPDATA_PARM) - 2; n++) {
        crc ^= (u16)(b[n] << 8);
        for (u32 i = 0; i < 8; i++)
            crc = (crc & 0x8000u) ? (u16)((crc << 1) ^ 0x1021u) : (u16)(crc << 1);
    }
    if (rec[1] == 0 && rec[3] == UART_UPDATA && crc && crc == rec[0]) {
        if (rec[2] == UPDATA_SUCC && (trial_stamp & 1u))
            why = TRIAL_WHY_UPDATED;
        else if (rec[2] == UPDATA_REQUEST)
            why = TRIAL_WHY_REQUEST;
        else if (rec[2] == UPDATA_AGAIN)
            why = TRIAL_WHY_AGAIN;
        else if (rec[2] == UPDATA_BOOTING) {
            rec[0] = 0;                      /* the system image did not start: the other firmware, once */
            return 0;
        }
        if (why) {
            rec[0] = 0;
            rec[3] = why;
            return 1;
        }
    }
    if (!(trial_stamp & TRIAL_BOOT_SYSTEM) || exit_held())
        return 0;
    rec[0] = 0;
    rec[1] = 0;
    rec[2] = UPDATA_BOOTING;
    rec[3] = TRIAL_WHY_BOOT;
    return 1;
}
