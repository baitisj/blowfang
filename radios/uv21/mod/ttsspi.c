/* ttsspi: puts the token half (part A, 4,080 B) of Sotto-Micro, the 8 KB neural voice, into the
   UV-21 Pro's SPI flash, once, for the image's tts_run (radios/uv21/sotto/uv21_tts.c), which then
   only reads it. The image keeps the voice's other half: the two together don't fit the 60 KB app
   area beside the sotto receiver (radios/uv21/sotto/tts_voice.py). MIT

   It goes in one 4 KB sector at TT_BASE, 0x1F8000: just past the codebook's window (cbspi.c,
   0x1F0000-0x1F7FFF), inside the area that was blank in the dump (uv21-flash-2e: blank from
   0x14C000 to the end). Nothing outside that sector is ever erased or programmed: every erase and
   program checks its address first. The firmware itself stays READ_ONLY (radios/uv21/base/nor.c).

     TT_OP=0  check (reads only): the chip's JEDEC ID and status register, how much of the sector
              is erased, the CRC-32 of its first TT_LEN bytes against TT_CRC. 0 when part A is in
              place, else F_ bits.
     TT_OP=1  write: refuses if part A is already in place, else erases the sector, checks it reads
              erased, programs part A and reads it back, then checks the CRC as TT_OP=0 does.

   Part A comes from ttsspi_voice.h (the same voice the image links, its length and CRC beside it).
   Lines: "tt id=JJJJJJ sr=SS", "tt erased=N/4096 crc=CCCCCCCC want=CCCCCCCC", "tt erase ok|fail",
   "tt prog ok|fail", "tt f=FF". SPI1 (PA5-PA7) and its CS PA2 are driven directly; the port's own
   SPI use is paused while a module runs. */
#include "uv21_mod.h"
#include "ttsspi_voice.h"

#ifndef TT_OP
#define TT_OP 0
#endif

#define TT_BASE 0x1F8000u
#define TT_END 0x1F9000u                 /* the window: one sector */

#define F_IMG 0x01                       /* the sector's CRC isn't TT_CRC */
#define F_PROT 0x04                      /* the status register has block protection set */
#define F_ERASE 0x08                     /* the sector didn't erase */
#define F_PROG 0x10                      /* a byte didn't program, or wasn't erased before */
#define F_RANGE 0x20                     /* an address outside the window (never sent) */
#define F_BUSY 0x40                      /* the chip stayed busy */
#define F_SET 0x80                       /* not enough RAM */

#define REG(a) (*(volatile uint32_t *)(a))
#define S_STS REG(0x40013008u)
#define S_DT REG(0x4001300Cu)
#define GPIOA_SCR REG(0x48000018u)
#define GPIOA_CLR REG(0x48000028u)

static uint8_t spi(uint32_t b) {
  while (!(S_STS & 2u)) {}              /* TDBE */
  S_DT = (uint8_t)b;
  while (!(S_STS & 1u)) {}              /* RDBF */
  return (uint8_t)S_DT;
}

static void cs(int on) {
  if (on) GPIOA_CLR = 1u << 2;          /* CS PA2, active low */
  else GPIOA_SCR = 1u << 2;
}

static void addr24(uint32_t a) {
  spi(a >> 16);
  spi(a >> 8);
  spi(a);
}

static void rd(uint32_t a, uint8_t *b, uint32_t n) {
  cs(1);
  spi(0x03);
  addr24(a);
  while (n--) *b++ = spi(0);
  cs(0);
}

static uint8_t sr1(void) {
  cs(1);
  spi(0x05);
  uint8_t s = spi(0);
  cs(0);
  return s;
}

static uint32_t crc32_add(uint32_t c, const uint8_t *p, uint32_t n) {
  c = ~c;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
  }
  return ~c;
}

/* the sector's erased count and part A's CRC there; the line; F_IMG unless part A is in place */
static int check(const um_api_t *api, uint8_t *b) {
  uint32_t erased = 0, crc = 0;
  char t[64];
  for (uint32_t a = TT_BASE; a < TT_END; a += 256) {
    rd(a, b, 256);
    for (int i = 0; i < 256; i++) erased += b[i] == 0xFF;
    uint32_t off = a - TT_BASE;
    if (off < TT_LEN) crc = crc32_add(crc, b, TT_LEN - off < 256 ? TT_LEN - off : 256);
  }
  char *p = um_put(t, "tt erased=");
  p = um_int(p, (int32_t)erased);
  p = um_put(p, "/4096 crc=");
  p = um_hex(p, crc, 8);
  um_hex(um_put(p, " want="), TT_CRC, 8);
  api->say(t);
  return crc == TT_CRC ? 0 : F_IMG;
}

#if TT_OP == 1
/* a .. a + n inside the window (a above TT_END would make TT_END - a wrap: checked first) */
static int in_window(uint32_t a, uint32_t n) { return a >= TT_BASE && a <= TT_END && n <= TT_END - a; }

static int wait_ready(const um_api_t *api, uint32_t ms) {
  uint32_t t0 = api->ms();
  while (sr1() & 1u)
    if (api->ms() - t0 > ms) return 0;
  return 1;
}

static void wren(void) {
  cs(1);
  spi(0x06);
  cs(0);
}

static int erase4k(const um_api_t *api, uint32_t a) {
  if (!in_window(a, 4096) || (a & 4095u)) return F_RANGE;
  wren();
  cs(1);
  spi(0x20);
  addr24(a);
  cs(0);
  return wait_ready(api, 500) ? 0 : F_BUSY;
}

/* n bytes at SPI address a, inside one 256-byte page, onto erased flash; read back */
static int prog_page(const um_api_t *api, uint32_t a, const uint8_t *p, uint32_t n, uint8_t *tmp) {
  if (n == 0 || n > 256u || !in_window(a, n) || ((a & 255u) + n) > 256u) return F_RANGE;
  rd(a, tmp, n);
  for (uint32_t i = 0; i < n; i++)
    if (tmp[i] != 0xFF) return F_PROG;
  wren();
  cs(1);
  spi(0x02);
  addr24(a);
  for (uint32_t i = 0; i < n; i++) spi(p[i]);
  cs(0);
  if (!wait_ready(api, 50)) return F_BUSY;
  rd(a, tmp, n);
  for (uint32_t i = 0; i < n; i++)
    if (tmp[i] != p[i]) return F_PROG;
  return 0;
}
#endif

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  int f = 0;
  char t[48];
  if (ram_len < 256) return F_SET;
  cs(0);
  cs(1);
  spi(0x9F);
  uint32_t id = (uint32_t)spi(0) << 16;
  id |= (uint32_t)spi(0) << 8;
  id |= spi(0);
  cs(0);
  uint8_t s = sr1();
  char *p = um_hex(um_put(t, "tt id="), id, 6);
  um_hex(um_put(p, " sr="), s, 2);
  api->say(t);
  if (s & 0x7Cu) f |= F_PROT;            /* BP0-BP4 (or TB/SEC): writes would be ignored */
  int img = check(api, ram);
#if TT_OP == 0
  f |= img;
#else
  if (img && !(f & F_PROT)) {
    f |= erase4k(api, TT_BASE);
    for (uint32_t o = 0; o < 4096 && !f; o += 256) {
      rd(TT_BASE + o, ram, 256);
      for (int i = 0; i < 256; i++)
        if (ram[i] != 0xFF) f |= F_ERASE;
    }
    api->say(f ? "tt erase fail" : "tt erase ok");
    for (uint32_t o = 0; o < TT_LEN && !f; o += 256)
      f |= prog_page(api, TT_BASE + o, tt_part_a + o, TT_LEN - o < 256 ? TT_LEN - o : 256, ram);
    api->say(f ? "tt prog fail" : "tt prog ok");
    if (!f) f |= check(api, ram);
  }
#endif
  p = um_hex(um_put(t, "tt f="), (uint32_t)f, 2);
  api->say(t);
  return f;
}
