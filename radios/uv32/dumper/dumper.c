/* UV-32 dumper: one 1 KB page of blowfang that reads the radio out over the K-plug serial line.
 *
 * Why it exists: the FT32F072's read-out protection lets only code running from the radio's own
 * flash read that flash, and no stock image for the UV-32 is published. Baofeng's bootloader (the
 * KDH one, as on the UV-21 Pro) writes an update one 1 KB page at a time, so this image (page 0 of
 * the 120 KB app area) costs one page of the stock app; radios/uv32/README.md says what that means.
 *
 * It only reads. Nothing here writes or erases flash (no FLASH register is touched), writes the SPI
 * flash (only RELEASE FROM POWER-DOWN 0xAB, JEDEC ID 0x9F, READ 0x03 and DEEP POWER-DOWN 0xB9, the
 * state the stock firmware keeps the chip in, are sent), or touches the RF chip, the screen, the
 * keys, the GPS or the Bluetooth module (ports B, C, D and F are never written). The talk button
 * (PA10) is the serial receive pin and is read as serial data only.
 *
 * Board facts (public: the WaveX project's docs/HARDWARE.md, github.com/uv32-wavex/wavex-uv32, not
 * yet checked on our radio): FT32F072, a Cortex-M0 with STM32F0-style peripherals; the bootloader
 * leaves USART1 (PA9/PA10) running at 115200 baud, and this image uses it as it was left, clocks
 * untouched, as WaveX does; the SPI flash is on SPI1 PA5/PA6/PA7 (AF0), mode 3, CS PA8. The stock
 * firmware also raises PA15 while it talks to that chip; what PA15 does is not known (WaveX: with
 * the chip left awake the power switch stops working), so the first taste leaves PA15 alone and
 * only if no chip answers does a second taste raise it, for that read only.
 *
 * A Cortex-M0 has no vector table register: faults and interrupts go to the bootloader's table.
 * Interrupts stay masked. A read of an address the chip doesn't have would end in the bootloader's
 * fault handler, so the reads outside the flash (option bytes, the factory values, the ROM) are
 * sent only on request ('X'), after the flash and the SPI flash are safely out.
 *
 * Output: frames A5 5A, type, addr (4, little-endian), len (2, little-endian, <= 256), data,
 * CRC-16/XMODEM (2, big-endian) over type..data, as the UV-21 Pro's dumper sends them. Types:
 * 'B' banner (text; addr = where it sits in this image), 'T' SPI taste (addr = variant | JEDEC ID << 8, data = the first 256
 * bytes; variant 3 = SPI mode 3, 0x13 = mode 3 with PA15 raised), 'F' MCU flash at addr, 'J' SPI
 * JEDEC ID (in addr, no data), 'S' SPI flash at offset addr, 'E' end (addr = pass number, 0 for a
 * taste), 'X' MCU memory outside the flash at addr, 'x' end of those. At boot: the banner and a
 * taste. 'T' received: the banner and another taste (how the PC confirms which radio this is); 'D': a full pass (the 128 KB of MCU flash, a taste, the whole
 * SPI flash); 'X': the extras; 'R', or the byte 0x42 (the command byte of the bootloader's flash-mode
 * frame, AA 42 ..): a system reset, so the bootloader listens for that frame again and the next
 * image can go on with no hands. tools/uv21_kdh.py dump reads it.
 *
 * SPDX-License-Identifier: MIT */
#include <stdint.h>

#define REG(a) (*(volatile uint32_t *)(a))
#define RCC_AHBENR REG(0x40021014)
#define RCC_APB2ENR REG(0x40021018)
#define PA(off) REG(0x48000000 + (off))
#define MODER 0x00
#define PUPDR 0x0C
#define BSRR 0x18
#define AFRL 0x20
#define BRR 0x28
#define U_ISR REG(0x4001381C)
#define U_ICR REG(0x40013820)
#define U_RDR REG(0x40013824)
#define U_TDR REG(0x40013828)
#define S_CR1 REG(0x40013000)
#define S_CR2 REG(0x40013004)
#define S_SR REG(0x40013008)
#define S_DR (*(volatile uint8_t *)0x4001300C)   /* byte access: 8-bit frames */
#define IWDG_KR REG(0x40003000)
#define SCB_AIRCR REG(0xE000ED0C)

#define CS (1u << 8)
#define PA15 (1u << 15)
#define HOLD 0x10u                            /* taste variant bit: PA15 raised */

static uint16_t crc;
static uint32_t best;                         /* the variant the full read uses */

static void kick(void) { IWDG_KR = 0xAAAA; }  /* reload, in case the bootloader started the watchdog */

static void tx(uint32_t b) {
    while (!(U_ISR & (1u << 7))) {}           /* TXE */
    U_TDR = b & 0xFF;
}

static void txc(uint32_t b) {                 /* send and add to the CRC-16/XMODEM */
    uint32_t c = crc ^ (b & 0xFF) << 8;
    for (int i = 0; i < 8; i++) c = (c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1;
    crc = (uint16_t)c;
    tx(b);
}

/* one or more frames: n bytes from get(addr), get(addr + 1), ... (n = 0: one empty frame) */
static void out(uint32_t type, uint32_t addr, uint32_t n, uint32_t (*get)(uint32_t)) {
    do {
        uint32_t k = n > 256 ? 256 : n;
        tx(0xA5);
        tx(0x5A);
        crc = 0;
        txc(type);
        for (int i = 0; i < 32; i += 8) txc(addr >> i);
        txc(k);
        txc(k >> 8);
        for (uint32_t i = 0; i < k; i++) txc(get(addr + i));
        uint32_t c = crc;
        tx(c >> 8);
        tx(c);
        kick();
        addr += k;
        n -= k;
    } while (n);
}

static uint32_t mem(uint32_t a) { return *(volatile uint8_t *)a; }   /* code in flash may read flash */

static uint32_t spi(uint32_t b) {
    while (!(S_SR & 2u)) {}                   /* TXE */
    S_DR = (uint8_t)b;
    while (!(S_SR & 1u)) {}                   /* RXNE */
    return S_DR;
}

static uint32_t spi0(uint32_t a) { (void)a; return spi(0); }

static const char banner[] = "blowfang uv32 dumper 2";

static void cs(uint32_t sel) {                /* CS PA8, active low */
    PA(sel ? BRR : BSRR) = CS;
    for (volatile int i = 0; i < 40; i++) {}  /* CS set-up and hold; after 0xAB, tRES1 */
}

static void cmd1(uint32_t c) {                /* a one-byte command */
    cs(1);
    spi(c);
    cs(0);
}

/* wake the chip and read its JEDEC ID; variant & HOLD: with PA15 an output, high */
static uint32_t wake(uint32_t variant) {
    if (variant & HOLD) {
        PA(BSRR) = PA15;
        PA(MODER) = (PA(MODER) & ~(3u << 30)) | (1u << 30);
    }
    cmd1(0xAB);                               /* release from deep power-down */
    cs(1);
    spi(0x9F);
    uint32_t id = 0;
    for (int i = 0; i < 24; i += 8) id |= spi(0) << i;
    cs(0);
    return id;
}

static void sleep(uint32_t variant) {         /* back to deep power-down, PA15 an input again */
    cs(0);
    cmd1(0xB9);
    if (variant & HOLD) PA(MODER) &= ~(3u << 30);
}

static void read_from0(void) {
    cs(1);
    for (int i = 0; i < 4; i++) spi(i ? 0 : 0x03);   /* READ from 0; CS stays low */
}

static void taste(void) {
    best = 0;
    for (uint32_t v = 3; v <= (3 | HOLD); v += HOLD) {
        uint32_t id = wake(v);
        uint32_t real = id && id != 0xFFFFFF;
        read_from0();
        out('T', v | id << 8, 256, spi0);
        sleep(v);
        if (real) {
            best = v;
            return;                           /* PA15 is raised only if the chip didn't answer without */
        }
    }
    best = 3;
}

static void pass(uint32_t n) {
    out('F', 0x08000000, 0x20000, mem);       /* bootloader + app (this page included) */
    taste();
    uint32_t id = wake(best);
    out('J', id, 0, spi0);
    uint32_t cap = id >> 16 & 0xFF;           /* JEDEC capacity code: 2^cap bytes */
    if (cap < 0x11 || cap > 0x18) cap = 0x15; /* unknown: 2 MB */
    read_from0();
    out('S', 0, 1u << cap, spi0);
    sleep(best);
    out('E', n, 0, spi0);
}

static void extras(void) {                    /* STM32F072 addresses; the FT32F072's are unconfirmed */
    out('X', 0x1FFFF7A0, 0x70, mem);          /* unique ID, factory values, flash size; option bytes */
    out('X', 0x1FFFC800, 0x2FA0, mem);        /* the ROM */
    out('x', 2, 0, spi0);
}

void reset(void) {
    __asm__ volatile("cpsid i");              /* the bootloader's table would take any interrupt */
    RCC_AHBENR |= 1u << 17;                   /* GPIOA */
    RCC_APB2ENR |= 1u << 12;                  /* SPI1 */
    PA(BSRR) = CS;
    /* PA5-PA7 alternate function 0 (SPI1); PA8 an output (CS, high first); PA6 pulled up, so no
       chip reads as FF. PA9/PA10 (the serial port) and everything else stay as they were */
    PA(AFRL) &= ~(0xFFFu << 20);
    PA(PUPDR) = (PA(PUPDR) & ~(3u << 12)) | (1u << 12);
    PA(MODER) = (PA(MODER) & ~(0xFFu << 10)) | (0x2Au << 10) | (1u << 16);
    S_CR1 = 0;
    S_CR2 = (7u << 8) | (1u << 12);           /* 8-bit frames, RXNE at 8 bits */
    /* soft CS, master, mode 3, clock / 128: 750 kHz if the bootloader left 96 MHz (the pins stay at
       their slow default, good to 2 MHz), and still as fast as the serial line at 8 MHz */
    S_CR1 = (1u << 9) | (1u << 8) | (6u << 3) | (1u << 2) | 3u;
    S_CR1 |= 1u << 6;
    uint32_t n = 1, c = 'T';                  /* at boot: the banner and a taste */
    for (;;) {
        if (c == 'D') pass(n++);
        if (c == 'X') extras();
        /* a system reset: the bootloader listens again. 0x42 is the command byte of the frame
           that asks it for flash mode (AA 42 ..), sent every 50 ms by a waiting kdh.probe: the
           first one resets this page, a later one finds the bootloader, and no hand is needed */
        if ((c | 0x10) == 'R') SCB_AIRCR = 0x05FA0004;      /* 'R' is 0x52: one bit from 0x42 */
        if (c == 'T') {                       /* the banner each time: it says which radio this is */
            out('B', (uint32_t)banner, sizeof banner - 1, mem);
            taste();
            out('E', 0, 0, spi0);
        }
        uint32_t s;
        do {
            kick();
            s = U_ISR;
            if (s & 0xFu) U_ICR = 0xFu;       /* a framing, noise or overrun error: clear it */
        } while (!(s & (1u << 5)));
        c = U_RDR & 0xFF;
    }
}

__attribute__((section(".vectors"), used)) static const void *const vectors[] = {
    (void *)0x20002000, (void *)reset,
};
