/* SPDX-License-Identifier: MIT
 * The radio's own numbers: the factory's calibration and the battery (cal.h).
 *
 * The calibration is read with platform/setflash.h, which has the settings flash's ID and
 * read commands and no other. What is taken from it is the transmitter's bias at the stock
 * firmware's low power, which rf.c uses as the most a module may ask (rf.c has the rule).
 *
 * Facts used, no code, from the public GPL firmware for this board (fw/src/mini_app.c, which
 * gives where the stock firmware looks): the bias tables at 0xF000 (full power, 400 MHz up),
 * 0xF010 (full, VHF), 0xF080 (low, 400 MHz up) and 0xF090 (low, VHF), sixteen bytes each, a
 * byte for every 10 MHz from 400 MHz and for every 3 MHz from 130 MHz, the last byte for all
 * above. (Read on our radio 2026-12-07 with mod/cal.c: the UHF tables are filled for 400 to
 * 529 MHz, thirteen bytes, and 0 behind; low power is 0xB4 everywhere, full 0xF5 to 0xFA.)
 * The battery: the divider on PB3, the converter's channel 6 (JieLi's adc_api.h), and
 * the converter's control word as mod/batt.h has it, measured on the radio 2026-12-07. */
#include "sys.h"
#include "cal.h"
#include "tick.h"
#include "../platform/setflash.h"

static u8 pa[4][16];               /* full UHF, full VHF, low UHF, low VHF */
static u8 good;
static u32 flash_id;

void cal_load(void)
{
    static const u32 at[4] = {SF_CAL_PA_HIGH_UHF, SF_CAL_PA_HIGH_VHF, SF_CAL_PA_LOW_UHF, SF_CAL_PA_LOW_VHF};
    u8 id[3], again[16];

    good = 0;
    flash_id = 0;
    wdt_clear();
    if (!sf_read(SF_CMD_ID, 0, id, 3))
        return;
    flash_id = (u32)id[0] << 16 | (u32)id[1] << 8 | id[2];
    if (flash_id == 0u || flash_id == 0xFFFFFFu)
        return;
    for (u32 t = 0; t < 4; t++) {
        if (!sf_read(SF_CMD_READ, at[t], pa[t], 16) || !sf_read(SF_CMD_READ, at[t], again, 16))
            return;
        for (u32 i = 0; i < 16; i++) {
            if (pa[t][i] != again[i])
                return;
        }
        wdt_clear();
    }
    good = 1;
}

int cal_ok(void) { return good; }

uint32_t cal_id(void) { return flash_id; }

uint32_t cal_pa_low(uint32_t hz)
{
    u32 mhz = hz / 1000000u, i, t, low, full;

    if (!good)
        return 0;
    if (mhz >= 400u) {
        i = (mhz - 400u) / 10u;
        t = 0;
    } else if (mhz >= 130u && mhz < 300u) {
        i = (mhz - 130u) / 3u;
        t = 1;
    } else {
        return 0;
    }
    if (i > 15u)
        i = 15u;
    low = pa[2u + t][i];
    full = pa[t][i];
    /* a place the factory did not fill (0x00, or the flash's blank 0xFF), or a low power over
     * the full power of the same place: not believed */
    if (low == 0x00u || low == 0xFFu || full == 0xFFu || low > full)
        return 0;
    return low;
}

#define ADC_CON REG32(0x1E3100u)
#define ADC_RES REG32(0x1E3104u)
#define ADC_BATT_CH 6u             /* PB3 */

static int adc_once(u32 *v)
{
    ADC_CON = 6u | 15u << 12 | ADC_BATT_CH << 8 | 1u << 3 | 1u << 6;
    ADC_CON |= 1u << 4;
    ADC_CON |= 1u << 6;
    for (u32 k = 0; k < 200u; k++) {
        if (ADC_CON & (1u << 7)) {
            *v = ADC_RES & 0x3FFu;
            return 1;
        }
        tick_delay_us(10u);
    }
    return 0;
}

uint32_t batt_read(void)
{
    u32 was = ADC_CON, v = 0;

    adc_once(&v);                  /* the first after the channel's change: dropped */
    if (!adc_once(&v))
        v = 0;
    ADC_CON = was;
    return v;
}
