/* SPDX-License-Identifier: MIT
 * EMULATOR-ONLY bring-up image for the UV-5R Mini platform layer.
 * It has NO cable update stage, so it must never be packaged or flashed: a radio running it
 * could only be recovered by opening the case. tools/mini_pack refuses images without the
 * update-stage marker; this one has none on purpose.
 *
 * What it proves in the emulator: start-up, watchdog clears, power hold, backlight, the
 * PTT-A + "=" chord read at power-on, and a main loop that keeps clearing the watchdog. */
#include "ac695n.h"
#include "platform.h"

volatile uint32_t bringup_state;   /* 1 = normal, 2 = update chord seen */
volatile uint32_t bringup_loops;

int main(void)
{
    wdt_clear();
    gpio_out(PORTB_BASE, PIN_PWRHOLD, 1);
    gpio_out(PORTB_BASE, PIN_BL, 1);
    bringup_state = update_keys_held() ? 2u : 1u;
    for (;;) {
        wdt_clear();
        bringup_loops++;
    }
}
