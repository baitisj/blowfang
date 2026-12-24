/* SPDX-License-Identifier: MIT
 * The RF chip (a BK4829, register 0 = 0x4829) on the UV-5R Mini, for the system image.
 * This file is the only one that writes the chip. It receives; and from image 6 on it has
 * ONE way to key the chip, rf_tx_on, for a RAM module's data and tones (the image itself
 * never calls it for its own ends). Outside rf_tx_on .. rf_tx_off:
 *
 *   register 0x30 (the chip's state) is written with three values only: 0 (idle), 0x0200 and
 *     0xBFF1 (receive: bits 1 to 3, the transmit side, are never set)
 *   register 0x36 (the power amplifier) only with 0x0022, its idle value
 *     (keyed, image 11 on: a module may lower the amplifier's bias, 0 up to the keyed pa, with the
 *     same gain byte: an envelope for SSB voice; never more than rf_tx_on gave it)
 *   register 0x33 (the chip's own output pins): pins 3 and 4, which switch this board's
 *     transmit paths, are always written driven and low
 *   PR0 (high only while the stock firmware transmits) is driven low
 *
 * The transmitter's gate (rf_tx_on):
 *
 *   only where the receiver is tuned, and only from 430 to 450 MHz (the 70 cm band as this
 *     project uses it); the frequency is written again from the image's own word, and while
 *     keyed nothing can move it (rf_poke refuses 0x38, 0x39, 0x30 and the deviation 0x40)
 *   the state is 0xC3FA, the stock firmware's state for its tones: the transmit side with the
 *     microphone's converter (bit 2) off. The room is never on the air
 *   pa = 0: 0x36 stays 0x0022, the transmit switches stay off and PR0 stays low. Only what
 *     leaks from the chip goes out, enough for a bench
 *   pa >= 1: the amplifier's bias is pa with the stock low power gain byte, the UHF transmit
 *     switch is on and PR0 is high, in the stock order. The most pa can be (rf_tx_pa_max) is
 *     the radio's own: the bias the factory stored for the stock firmware's LOW power on this
 *     frequency (cal.c reads it from the settings flash; image 7 on), so a module never gets
 *     more out of the amplifier than the stock firmware's low power does. A radio whose
 *     calibration cannot be believed stays at RF_TX_PA_MAX, far under the amplifier's turn-on
 *     (measured 2026-12-07: steps 1 to 32 all read alike, 49 dB under a K6 on low power)
 *   a low battery (Jeff's rule, 2026-12-07): with the battery under RF_TX_BATT_MIN_MV, 6.31 V,
 *     the stock firmware's low-battery mark, only pa = 0 keys; anything more is refused (-3)
 *     before a register is touched. The battery is read at that moment, at rest; a converter
 *     that does not answer counts as a low battery
 *   the deviation and the sub-audio register (0x40, 0x52), which keying changes, are put
 *     back as they were at the key-down (image 7 on)
 *   a time limit, at most the transmit timeout (rf_tx_limit): rf_tx_poll keys down when it is
 *   up, and the arena
 *     calls that in everything a module can call; a module that hangs keyed is ended by the
 *     watchdog, and rf_init (PR0 low, the chip reset) is the first thing the image does to
 *     the chip when it comes back
 *   rf_tune and rf_hop key down first; the speaker stays off while keyed
 *
 * The simulator's model of the chip (system/emu_system.py) fails the run on any write outside
 * these rules.
 *
 * Facts used, no code, from the public GPL firmware for this board (fw/src/mini_rf.c and
 * mini_app.c, which give the stock firmware's own values): the bus (chip select PC1, clock
 * PA10, one data line PC0, most significant bit first, the address byte with bit 7 set
 * reads), the reset (register 0: 0x8000, then 0), the table of start values and its order,
 * the receive sequence (state 0, band pin, frequency word = Hz / 10 in registers 0x38 low and
 * 0x39 high, bandwidth in 0x43, the receive path bit in 0x33, state 0x0200 then 0xBFF1, 30 ms
 * to settle; and its scan's hop: the frequency word, then 0x0200 and 0xBFF1 with the state
 * never at 0 and no wait), PC7 high for VHF and low from 300 MHz up, the transmit sequence
 * (the audio off; the amplifier idle and state 0; the switches at pin 5 alone and PC7 high;
 * the tone generator 0x70 off; 0x37; the frequency word; no sub-audio in 0x52 and 0x51; state
 * 0x0200 then the transmit state and 10 ms; then the amplifier 0x36 = bias << 8 | gain byte
 * (0xD7 at low power), the band's switch (pin 4 on UHF) and PR0 high; the state and the
 * frequency read back; the release: the amplifier, state 0, the switches low, PR0 low; the
 * deviation 0x40's low twelve bits 1290; 0xC3FA the state for tones), the audio (register 0x47: 0x6142 on,
 * 0x6042 off; PB8 the audio power, PB9 the speaker amplifier, power first on the way up and
 * last on the way down), the level in register 0x67 and the squelch bit in 0x0C.
 * Not used yet: the radio's own calibration (crystal trim, squelch tables) in the settings
 * flash; the frequency is the nominal one and the squelch the stock start value. */
#include "sys.h"
#include "rf.h"
#include "cal.h"
#include "../../../c/common/bk_power.h"
#include "tick.h"

#define RF_CS   1u                 /* PC1 */
#define RF_CLK  10u                /* PA10 */
#define RF_DATA 0u                 /* PC0 */
#define RF_BAND 7u                 /* PC7: high = VHF */
#define PIN_AUDIO_POWER 8u         /* PB8 */
#define PIN_SPEAKER 9u             /* PB9 */
/* The bus's half bit, in passes of sys_wait. Image 4 waited 60 passes everywhere and a
 * register read took 1.144 ms, a write 1.187 ms (mod/hop.c on the radio, 2026-12-07): a band
 * scan's whole time. From image 5 on rf_init times the wait loop against the timer and asks for
 * BUS_HALF_US a half bit, three times what this chip family is driven with in other radios'
 * firmware (a microsecond); the chip's ID and a register written and read back must then be
 * right, or the bus stays as slow as it was. */
#define BUS_SLOW 60u
#define BUS_HALF_US 3u
#define BUS_FAST_MIN 2u
#define BUS_WAIT bus_wait
static u32 bus_wait = BUS_SLOW;
static u32 bus_us;             /* one register read, in microseconds, as rf_init timed it */

#define STATE_IDLE    0x0000u
#define STATE_RX_ARM  0x0200u
#define STATE_RX      0xBFF1u
#define STATE_TX      0xC3FAu      /* the transmit side, the microphone's converter off */
#define PA_IDLE       0x0022u
#define PA_GAIN_LOW   0x00D7u      /* 0x36's low byte at the stock low power */
/* register 0x33, the chip's own pins: the low byte their levels, the high byte 1 = not driven */
#define GPIO_PATHS    0x3838u      /* pins 3, 4 and 5 in both bytes: this board's path switches */
#define GPIO_TX_PATHS 0x1818u      /* pins 3 and 4, the transmit paths: always driven, always low */
#define GPIO_RX_PATH  0x0020u      /* pin 5 high: the receive path */
#define GPIO_TX_UHF   0x0010u      /* pin 4 high: the UHF transmit path (pin 3 is VHF's: never) */

static u32 tuned_hz;
static u32 present;            /* the chip gave a BK4829's ID: nothing is written to it before */
/* the transmitter: keyed between rf_tx_on's checks and rf_tx_off, and nowhere else */
static u32 tx_keyed;
static u32 tx_pa;              /* the amplifier's bias while keyed, 0: amplifier and switches off */
static u32 tx_t0, tx_ms;       /* keyed at (tick_ms), and for how long at most */
static u32 tx_r40, tx_r52;     /* the deviation and the sub-audio register as they were before the key-up */

static void rf_byte(u32 b)
{
    for (u32 i = 0; i < 8; i++) {
        pin_out(PORTA_BASE, RF_CLK, 0);
        pin_out(PORTC_BASE, RF_DATA, (b >> 7) & 1u);
        sys_wait(BUS_WAIT);
        pin_out(PORTA_BASE, RF_CLK, 1);
        sys_wait(BUS_WAIT);
        b <<= 1;
    }
}

uint32_t rf_reg(uint32_t reg)
{
    u32 v = 0;

    pin_out(PORTC_BASE, RF_CS, 0);
    sys_wait(BUS_WAIT);
    rf_byte(reg | 0x80u);
    pin_out(PORTA_BASE, RF_CLK, 0);
    pin_in_pullup(PORTC_BASE, RF_DATA);
    sys_wait(BUS_WAIT);
    for (u32 i = 0; i < 16; i++) {
        pin_out(PORTA_BASE, RF_CLK, 1);
        sys_wait(BUS_WAIT);
        v = (v << 1) | (u32)pin_get(PORTC_BASE, RF_DATA);
        pin_out(PORTA_BASE, RF_CLK, 0);
        sys_wait(BUS_WAIT);
    }
    pin_out(PORTC_BASE, RF_CS, 1);
    out_plain(PORTC_BASE, RF_DATA, 0);
    return v;
}

/* the one place a register is written */
/* REG_36 while keyed with the amplifier on (image 11): the bias from 0 up to the pa rf_tx_on gave
 * it; (image 12) the low byte's driver gains at or under the stock low power's (D7: bits 7-6 as
 * they are, pa_gain1 [5:3] 0..2, pa_gain2 [2:0] 0..7), so never more drive than key-up's */
static int __attribute__((noinline)) pa_ok(u32 v)
{
    return tx_keyed && tx_pa && (v & 0xF8u) <= (PA_GAIN_LOW & 0xF8u) && (v & 0xC0u) == 0xC0u && v >> 8 <= tx_pa;
}

static void rf_write(u32 reg, u32 v)
{
    reg &= 0x7Fu;
    v &= 0xFFFFu;
    if (!present)
        return;
    if (reg == 0x30u && v != STATE_IDLE && v != STATE_RX_ARM && v != STATE_RX && !(tx_keyed && v == STATE_TX))
        return;
    if (reg == 0x36u && !pa_ok(v))
        v = PA_IDLE;
    if (reg == 0x33u)
        v &= ~(tx_keyed && tx_pa ? GPIO_TX_PATHS & ~GPIO_TX_UHF : GPIO_TX_PATHS);
    pin_out(PORTC_BASE, RF_CS, 0);
    sys_wait(BUS_WAIT);
    rf_byte(reg);
    rf_byte(v >> 8);
    rf_byte(v);
    pin_out(PORTC_BASE, RF_CS, 1);
    sys_wait(BUS_WAIT);
    pin_out(PORTA_BASE, RF_CLK, 0);
}

int rf_poke(uint32_t reg, uint32_t v)
{
    reg &= 0x7Fu;
    v &= 0xFFFFu;
    if (!present || reg == 0x33u || reg == 0x37u)
        return -1;
    /* the amplifier (image 11 on, Jeff 2026-12-16: the SSB envelope): keyed with the amplifier
     * on, its bias may go from 0 up to the pa rf_tx_on gave it, with the stock low power's gain
     * byte. Nothing else, and never while not keyed */
    if (reg == 0x36u && !pa_ok(v))
        return -1;
    /* the state register: a module may arm the receiver again (the chip takes a new frequency
     * word only then: mod/hop.c on the radio, 2026-12-07) and nothing else. Idle is the
     * image's, and every other value is refused: the transmitter's bits are in this register. */
    if (reg == 0x30u && v != STATE_RX_ARM && v != STATE_RX)
        return -1;
    /* keyed: the state, the frequency and the deviation are the image's */
    if (tx_keyed && (reg == 0x30u || reg == 0x38u || reg == 0x39u || reg == 0x40u))
        return -1;
    rf_write(reg, v);
    return 0;
}

void rf_pins(void)
{
    out_plain(PORTC_BASE, RF_CS, 1);
    out_plain(PORTA_BASE, RF_CLK, 0);
    out_plain(PORTC_BASE, RF_DATA, 0);
}

static void speaker(int on)
{
    if (on) {
        pin_out(PORTB_BASE, PIN_AUDIO_POWER, 1);
        pin_out(PORTB_BASE, PIN_SPEAKER, 1);
    } else {
        pin_out(PORTB_BASE, PIN_SPEAKER, 0);
        pin_out(PORTB_BASE, PIN_AUDIO_POWER, 0);
    }
}

void rf_audio(int on)
{
    if (!tuned_hz || tx_keyed)
        on = 0;
    if (!on)
        speaker(0);
    rf_write(0x47u, on ? 0x6142u : 0x6042u);
    if (on)
        speaker(1);
}

/* the chip's own pins: the receive path on or off, the transmit paths always off */
static void path(int rx)
{
    rf_write(0x33u, (rf_reg(0x33u) & ~GPIO_PATHS) | (rx ? GPIO_RX_PATH : 0u));
}

static const struct {
    u8 reg;
    u16 v;
} start[] = {
    {0x37, 0x9D1F},
    {0x36, PA_IDLE},
    {0x10, 0x0318},
    {0x11, 0x033A},
    {0x12, 0x03DB},
    {0x13, 0x03DE},
    {0x14, 0x0210},
    {0x49, 0x2A32},
    {0x7B, 0x73DC},
    {0x17, 0x7829},
    {0x1C, 0x0422},
    {0x1D, 0x2AAB},
    {0x1E, 0x4C58},
    {0x1F, 0x1657},
    {0x3E, 0x94C6},
    {0x73, 0x6681},
    {0x77, 0x88EF},
    {0x28, 0x0B40},
    {0x29, 0xAA00},
    {0x2A, 0x6600},
    {0x2C, 0x0022},
    {0x2F, 0x9890},
    {0x53, 0x2028},
    {0x7E, 0x303E},
    {0x19, 0x1041},
    {0x3A, 0x9A7C},
    {0x46, 0x6050},
    {0x4D, 0xA015},
    {0x4E, 0x5C10},
    {0x4F, 0x2A28},
    {0x4C, 0xE520},
    {0x25, 0x6DBA},
    {0x7D, 0xE912},
    {0x48, 0xB3FF},
};

/* the wait loop against the timer: passes of sys_wait in 16 us (0: the timer does not count) */
static u32 passes_16us(void)
{
    u32 t0, t1;

    if (tick_fault)
        return 0;
    tick_count();
    t0 = tick_100us();
    while ((t1 = tick_100us()) == t0)
        ;
    sys_wait(5000u);
    t0 = tick_100us() - t1;                    /* 5,000 passes took t0 x 100 us */
    tick_count();
    return t0 ? 5000u * 16u / (t0 * 100u) : 0;
}

/* the ID eight times and four words through the frequency register, at the bus's speed now */
static int bus_good(void)
{
    static const u16 word[4] = {0xA5A5u, 0x5A5Au, 0xFFFFu, 0x0000u};

    for (u32 i = 0; i < 8; i++)
        if (rf_reg(0x00u) != RF_ID)
            return 0;
    for (u32 i = 0; i < 4; i++) {
        rf_write(0x38u, word[i]);
        if (rf_reg(0x38u) != word[i])
            return 0;
    }
    tick_count();
    return rf_reg(0x00u) == RF_ID;
}

static void bus_speed(void)
{
    u32 p = passes_16us(), t0;

    if (p) {
        p = (p * BUS_HALF_US + 15u) / 16u;
        bus_wait = p < BUS_FAST_MIN ? BUS_FAST_MIN : p > BUS_SLOW ? BUS_SLOW : p;
        if (!bus_good()) {
            bus_wait = BUS_SLOW;
            rf_write(0x38u, 0x0000u);
        }
    }
    tick_count();
    t0 = tick_100us();
    for (u32 i = 0; i < 20; i++)
        (void)rf_reg(0x00u);
    bus_us = (tick_100us() - t0) * 5u;         /* 20 reads in units of 100 us */
    tick_count();
}

uint32_t rf_bus(void) { return bus_wait << 16 | (bus_us & 0xFFFFu); }

/* The bus timed again, at the CPU clock of now (image 9: a module that raised the clock calls
 * it through bus_retime). bus_good writes test words through the frequency register 0x38; the
 * chip takes a new frequency from it only when 0x30 is cycled, so putting the word back keeps
 * the receiver where it was. Not while keyed (the caller checks). */
uint32_t rf_bus_retime(void)
{
    u32 keep;

    if (!present)
        return rf_bus();
    bus_wait = BUS_SLOW;
    keep = rf_reg(0x38u);
    bus_speed();
    rf_write(0x38u, (u16)keep);
    return rf_bus();
}

uint32_t rf_init(void)
{
    u32 id;

    tuned_hz = 0;
    present = 0;
    tx_keyed = 0;
    tx_pa = 0;
    bus_wait = BUS_SLOW;
    bus_us = 0;
    out_plain(PORTB_BASE, PIN_SPEAKER, 0);
    out_plain(PORTB_BASE, PIN_AUDIO_POWER, 0);
    /* PR0 low, an output: where the stock firmware keeps it while it is not transmitting.
     * Only its bit: PR1 is the display's data/command line. */
    p33_and(R3_PR_OUT, 0xFEu);
    p33_and(R3_PR_DIR, 0xFEu);
    id = rf_reg(0x00u);
    if (id != RF_ID)
        return id;
    present = 1;
    rf_write(0x00u, 0x8000u);
    rf_write(0x00u, 0x0000u);
    for (u32 i = 0; i < sizeof(start) / sizeof(start[0]); i++) {
        rf_write(start[i].reg, start[i].v);
        if ((i & 7u) == 7u)
            tick_count();
    }
    rf_write(0x30u, STATE_IDLE);
    path(0);
    tick_count();
    rf_write(0x47u, 0x6042u);
    /* plain FM, no tone or code wanted, the stock squelch start value */
    rf_write(0x31u, rf_reg(0x31u) & ~1u);
    rf_write(0x42u, 0x6B5Au);
    rf_write(0x2Au, 0x7400u);
    rf_write(0x2Bu, 0x0000u);
    rf_write(0x51u, 0x0000u);
    rf_write(0x3Fu, 0x0000u);
    rf_write(0x78u, 0x5957u);
    tick_count();
    out_plain(PORTC_BASE, RF_BAND, 1);
    bus_speed();                               /* (the chip is set up, at the slow speed: now the quick one) */
    return id;
}

int rf_tune(uint32_t hz)
{
    u32 word;

    if (!present || hz < RF_MIN_HZ || hz > RF_MAX_HZ)
        return 0;
    rf_tx_off();
    rf_audio(0);
    rf_write(0x30u, STATE_IDLE);
    path(0);
    pin_out(PORTC_BASE, RF_BAND, hz < 300000000u);
    rf_write(0x36u, PA_IDLE);
    rf_write(0x37u, 0x9D1Fu);
    word = hz / 10u;
    rf_write(0x38u, word & 0xFFFFu);
    rf_write(0x39u, word >> 16);
    rf_write(0x43u, 0x3028u);                  /* the wide FM filter */
    path(1);
    tick_count();
    rf_write(0x30u, STATE_RX_ARM);
    rf_write(0x30u, STATE_RX);
    tick_delay_us(30000u);
    tuned_hz = hz;
    return (rf_reg(0x38u) | rf_reg(0x39u) << 16) == word && rf_reg(0x30u) == STATE_RX;
}

int rf_hop(uint32_t hz)
{
    u32 word;

    if (!present || !tuned_hz || hz < RF_MIN_HZ || hz > RF_MAX_HZ)
        return 0;
    rf_tx_off();
    if ((hz < 300000000u) != (tuned_hz < 300000000u)) {
        path(0);
        pin_out(PORTC_BASE, RF_BAND, hz < 300000000u);
        path(1);
    }
    word = hz / 10u;
    rf_write(0x38u, word & 0xFFFFu);
    rf_write(0x39u, word >> 16);
    rf_write(0x30u, STATE_RX_ARM);
    rf_write(0x30u, STATE_RX);
    tuned_hz = hz;
    return 1;
}

uint32_t rf_tx_pa_max(void)
{
    u32 low = cal_pa_low(tuned_hz);

    return low ? low : RF_TX_PA_MAX;
}

static u32 tx_limit = RF_TX_MAX_MS;    /* the transmit timeout */

void rf_tx_limit(uint32_t ms) { tx_limit = ms; }

int rf_tx_on(uint32_t max_ms, uint32_t pa)
{
    u32 word, most = rf_tx_pa_max();

    if (tx_keyed)
        return -2;
    if (!present || tick_fault || !max_ms || tuned_hz < RF_TX_MIN_HZ || tuned_hz > RF_TX_MAX_HZ)
        return -1;
    if (pa && BATT_MV(batt_read()) < RF_TX_BATT_MIN_MV)
        return -3;                             /* a low battery: the amplifier stays off */
    word = tuned_hz / 10u;
    rf_audio(0);
    rf_write(0x36u, PA_IDLE);
    rf_write(0x30u, STATE_IDLE);
    path(1);                                   /* pin 5 alone, as the stock firmware keys up */
    pin_out(PORTC_BASE, RF_BAND, 1);
    rf_write(0x70u, 0x0000u);                  /* no tone until the module makes one */
    rf_write(0x37u, 0x9D1Fu);
    rf_write(0x38u, word & 0xFFFFu);
    rf_write(0x39u, word >> 16);
    tx_r52 = rf_reg(0x52u);
    tx_r40 = rf_reg(0x40u);
    rf_write(0x52u, tx_r52 & 0x1FFFu);         /* no sub-audio */
    rf_write(0x51u, 0x0000u);
    rf_write(0x40u, (tx_r40 & 0xF000u) | 1290u);
    tick_count();
    tx_pa = pa > most ? most : pa;
    tx_ms = max_ms > tx_limit ? tx_limit : max_ms;
    tx_t0 = tick_ms();
    tx_keyed = 1;
    rf_write(0x30u, STATE_RX_ARM);
    rf_write(0x30u, STATE_TX);
    tick_delay_us(10000u);
    if (tx_pa) {
        rf_write(BK_PA_REG, bk_pa_word(tx_pa, PA_GAIN_LOW));
        rf_write(0x33u, (rf_reg(0x33u) & ~GPIO_PATHS) | GPIO_RX_PATH | GPIO_TX_UHF);
        p33_or(R3_PR_OUT, 0x01u);
    }
    if (rf_reg(0x30u) != STATE_TX || (rf_reg(0x38u) | rf_reg(0x39u) << 16) != word) {
        rf_tx_off();
        return -1;
    }
    return 0;
}

void rf_tx_off(void)
{
    if (!tx_keyed)
        return;
    rf_write(0x36u, PA_IDLE);
    rf_write(0x30u, STATE_IDLE);
    tx_keyed = 0;
    tx_pa = 0;
    path(0);
    p33_and(R3_PR_OUT, 0xFEu);
    rf_write(0x70u, 0x0000u);
    rf_write(0x40u, tx_r40);
    rf_write(0x52u, tx_r52);
    /* the receiver again, where it was */
    pin_out(PORTC_BASE, RF_BAND, tuned_hz < 300000000u);
    path(1);
    rf_write(0x30u, STATE_RX_ARM);
    rf_write(0x30u, STATE_RX);
    tick_count();
}

int rf_tx_poll(void)
{
    if (tx_keyed && tick_ms() - tx_t0 >= tx_ms)
        rf_tx_off();
    return (int)tx_keyed;
}

uint32_t rf_hz(void) { return tuned_hz; }

uint32_t rf_level(void) { return rf_reg(0x67u) & 0x1FFu; }

int rf_squelch_open(void) { return (rf_reg(0x0Cu) >> 1) & 1u; }
