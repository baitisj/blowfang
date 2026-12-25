/* The UV-21 Pro base in C, stage D: RAM modules over the cable (radios/uv21/mod, built and signed
 * by modem/uv21mod.py), and the console's `um s` that starts the sotto 1200 receiver. What this
 * does is what the Rust port's umod.rs (this project's own code) does; FACTS.md "Modules (stage
 * D)". SPDX-License-Identifier: MIT
 *
 * A module is position-independent Thumb code that runs once in the 12 KB arena and returns. It
 * reaches the radio only through um_api_t (../mod/uv21_mod.h), whose register writes pass the
 * receive-only gate like every other write. Nothing is kept.
 *
 * The upload is text lines on the cable, each answered on a line of its own:
 *   um ?                    um abi=2 room=3000 stk=SSSS
 *   um b LLLL               begins an image of LLLL bytes (hex)          um ok b
 *   um w OOOO HEX.. CCCC    bytes at offset OOOO, CRC-16/XMODEM CCCC     um ok OOOO
 *   um r CCCCCCCC           runs it, if whole with that CRC-32 and its tag checks under the
 *                           radio's key (c/common/mod_core.c)            um run ... um stk= um end
 *   um s HHHHHHHH [SSSS]    listens for sotto 1200 on HHHHHHHH Hz for SSSS s (30), SURF only
 * Anything wrong answers `um bad WHAT at=VVVV` and changes nothing. While SURF runs its poll reads
 * the lines (umod_service) into the arena's top 160 bytes, above SURF's state; `um b` and `um s`
 * make SURF leave, since SURF's state is in the same arena, and the upload goes on with the whole
 * arena (umod_run_session) until the module has run or the line has been quiet for 10 s. */
#include "base.h"
#include "../../../c/common/mod_core.h"

#define HDR 16u                   /* mod_core's header and tag around the code */
#define TAG 8u
#define RAM_MIN 256u              /* a module gets at least this much RAM above its image */
#define SESSION_IDLE_MS 10000u
#define MC_READY 3
static const char MAGIC[3] = {'U', '2', 'M'};

enum { CONT, LEAVE, RUN };

static uint32_t line_n;           /* SURF's partial line (its bytes: the arena's top) */
static uint32_t pending_want;     /* `um b` while SURF ran */
static uint32_t sotto_hz, sotto_s;
static uint32_t tts_req;          /* Sotto-Micro asked for: 0 no, 1 SURF's frequency, else the Hz to say */
static uint32_t up_want, up_got;  /* the upload: length asked for, bytes written */
static uint32_t run_len, run_entry;

void umod_request_sotto(uint32_t hz, uint32_t listen_s) {
  sotto_s = listen_s;
  sotto_hz = hz;
}

int umod_sotto_requested(void) { return sotto_hz != 0; }

int umod_take_sotto(uint32_t *hz, uint32_t *listen_s) {
  if (!sotto_hz) return 0;
  *hz = sotto_hz, *listen_s = sotto_s;
  sotto_hz = 0;
  line_n = 0;                     /* (the receiver takes the whole arena, the line with it) */
  return 1;
}

void umod_request_tts(uint32_t hz) { tts_req = hz ? hz : 1; }

int umod_tts_requested(void) { return tts_req != 0; }

int umod_take_tts(uint32_t *hz) {
  if (!tts_req) return 0;
  *hz = tts_req == 1 ? 0 : tts_req;
  tts_req = 0;
  line_n = 0;                     /* (the voice takes the whole arena, the line with it) */
  return 1;
}

int umod_pending(void) { return pending_want != 0; }

static void zero(uint8_t *p, uint32_t n) {
  while (n--) *p++ = 0;
}

static int hexval(int c) {
  return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
       : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* 1 to 8 hex digits */
static int num(const uint8_t *t, uint32_t n, uint32_t *v) {
  if (!t || n == 0 || n > 8) return 0;
  uint32_t x = 0;
  for (uint32_t i = 0; i < n; i++) {
    int h = hexval(t[i]);
    if (h < 0) return 0;
    x = x << 4 | (uint32_t)h;
  }
  *v = x;
  return 1;
}

static uint32_t crc32(const uint8_t *d, uint32_t n) {
  uint32_t c = 0xFFFFFFFFu;
  while (n--) {
    c ^= *d++;
    for (int k = 0; k < 8; k++) c = c & 1u ? c >> 1 ^ 0xEDB88320u : c >> 1;
  }
  return ~c;
}

static uint16_t crc16_xmodem(const uint8_t *d, uint32_t n) {
  uint32_t c = 0;
  while (n--) {
    c ^= (uint32_t)*d++ << 8;
    for (int k = 0; k < 8; k++) c = c & 0x8000u ? c << 1 ^ 0x1021u : c << 1;
  }
  return (uint16_t)c;
}

static void bad(const char *what, uint32_t v) {
  con_puts("um bad ");
  con_puts(what);
  con_kv_hex("at", v, 4);
  con_nl();
}

static uint32_t le16(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8; }

static __attribute__((noinline)) void handle_write(const uint8_t *a, uint32_t an, const uint8_t *d,
                                                   uint32_t dn, const uint8_t *c, uint32_t cn) {
  uint32_t off, crc;
  if (!num(a, an, &off) || !d || !num(c, cn, &crc)) {
    bad("line", 0);
    return;
  }
  uint32_t n = dn / 2;
  if (dn % 2 || n == 0 || off != up_got || n > up_want - off) {
    bad("off", up_got);
    return;
  }
  uint8_t buf[UM_LINE_MAX / 2];
  for (uint32_t i = 0; i < n; i++) {
    int h = hexval(d[2 * i]), l = hexval(d[2 * i + 1]);
    if (h < 0 || l < 0) {
      bad("hex", off);
      return;
    }
    buf[i] = (uint8_t)(h << 4 | l);
  }
  if (crc16_xmodem(buf, n) != (uint16_t)crc) {
    bad("crc", off);
    return;
  }
  for (uint32_t i = 0; i < n; i++) arena[off + i] = buf[i];
  up_got = off + n;
  con_puts("um ok ");
  con_hex(off, 4);
  con_nl();
}

/* one line: CONT, LEAVE (in SURF: `um b`, `um s`) or RUN (the image is whole and checked) */
static int handle(const uint8_t *line, uint32_t n, int in_surf) {
  const uint8_t *tok[5] = {0};
  uint32_t len[5] = {0}, k = 0;
  for (uint32_t i = 0; i < n && k < 5;) {
    while (i < n && line[i] == ' ') i++;
    if (i == n) break;
    tok[k] = line + i;
    while (i < n && line[i] != ' ') i++;
    len[k] = (uint32_t)(line + i - tok[k]);
    k++;
  }
  if (len[0] != 2 || tok[0][0] != 'u' || tok[0][1] != 'm') return CONT;
  const uint8_t *cmd = tok[1];
  uint32_t v, w;
  if (len[1] == 1 && cmd[0] == '?') {
    con_puts("um");
    con_kv_hex("abi", UM_ABI, 1);
    con_kv_hex("room", ARENA_BYTES, 4);
    con_kv_hex("stk", stack_spare(), 4);
    con_nl();
  } else if (len[1] == 1 && cmd[0] == 'b') {
    if (!num(tok[2], len[2], &v) || v < HDR + TAG || v > ARENA_BYTES - RAM_MIN) {
      bad("len", 0);
    } else if (in_surf) {
      pending_want = v;
      return LEAVE;
    } else {
      zero(arena, ARENA_BYTES);
      up_want = v, up_got = 0;
      con_puts("um ok b");
      con_nl();
    }
  } else if (len[1] == 1 && cmd[0] == 'w') {
    handle_write(tok[2], len[2], tok[3], len[3], tok[4], len[4]);
  } else if (len[1] == 1 && cmd[0] == 's') {
    int ok = num(tok[2], len[2], &v);
    if (tok[3]) ok = ok && num(tok[3], len[3], &w);
    else w = 30;
    if (ok && in_surf && v >= 136000000u && v <= 520000000u && w <= 600) {
      umod_request_sotto(v, w);
      con_puts("um ok s");
      con_nl();
      return LEAVE;
    }
    bad("sotto", 0);
  } else if (len[1] == 1 && cmd[0] == 't') {
    /* `um t [HZ]`: Sotto-Micro says the frequency (SURF's, or HZ) */
    int ok = !tok[2] || (num(tok[2], len[2], &v) && v >= 1000000u && v <= 999999999u);
    if (ok && in_surf) {
      umod_request_tts(tok[2] ? v : 0);
      con_puts("um ok t");
      con_nl();
      return LEAVE;
    }
    bad("tts", 0);
  } else if (len[1] == 1 && cmd[0] == 'r') {
    if (up_want == 0 || up_got != up_want) {
      bad("short", up_got);
      return CONT;
    }
    if (!num(tok[2], len[2], &v) || v != crc32(arena, up_want)) {
      bad("crc32", up_want);
      return CONT;
    }
    uint32_t code = le16(arena + 4), entry = le16(arena + 6);
    if (HDR + code + TAG != up_want || up_want + RAM_MIN > ARENA_BYTES) {
      bad("header", up_want);
      return CONT;
    }
    int c = mc_check(arena, up_want, MAGIC, UM_LEVEL);
    if (c != MC_READY) {
      bad(c == -4 ? "tag" : c == -5 ? "key" : c == -6 ? "old" : "header", (uint32_t)c);
      return CONT;
    }
    run_len = up_want, run_entry = HDR + entry;
    return RUN;
  } else {
    bad("cmd", 0);
  }
  return CONT;
}

/* the serial line into buf, each whole line acted on, until the ring is empty or a line asks for
   more than a reply; *heard set when a byte came */
static int drain(uint8_t *buf, uint32_t *n, int in_surf, int *heard) {
  int b;
  while ((b = con_getc()) >= 0) {
    *heard = 1;
    uint32_t m = *n;
    if (b == '\n' || b == '\r') {
      *n = 0;
      if (m > 0 && m <= UM_LINE_MAX) {
        int s = handle(buf, m, in_surf);
        if (s != CONT) return s;
      }
    } else if (m < UM_LINE_MAX) {
      buf[m] = (uint8_t)b;
      *n = m + 1;
    } else {
      *n = UM_LINE_MAX + 1;       /* too long: dropped at its end */
    }
  }
  return CONT;
}

int umod_service(void) {
  int heard = 0;
  uint32_t save_want = up_want, save_got = up_got;
  up_want = up_got = 0;           /* (in SURF there is no upload: `um w` and `um r` say so) */
  int s = drain(arena + ARENA_BYTES - UM_LINE_MAX, &line_n, 1, &heard);
  up_want = save_want, up_got = save_got;
  return s != CONT;
}

/* runs the checked image at off (its entry `entry` bytes in), its RAM the arena above it */
static void run_image(const um_api_t *api, uint32_t off, uint32_t len, uint32_t entry) {
  uint32_t ram_at = (off + len + 7u) & ~7u;
  zero(arena + ram_at, ARENA_BYTES - ram_at);
  __asm volatile("dsb\n isb" ::: "memory");
  int (*f)(const um_api_t *, uint8_t *, uint32_t) =
      (int (*)(const um_api_t *, uint8_t *, uint32_t))(((uint32_t)arena + off + entry) | 1u);
  int r = f(api, arena + ram_at, ARENA_BYTES - ram_at);
  tx_off();                                /* a module that returns keyed is keyed down */
  con_puts("um");
  con_kv_hex("stk", stack_spare(), 4);
  con_nl();
  con_puts("um end ");
  con_hex((uint32_t)r, 8);
  con_nl();
}

/* the upload's lines until `um r` checks the image (1), or the line goes quiet (0); not inlined,
   so its 160 B line is off the stack before the module runs */
static __attribute__((noinline)) int upload_loop(const um_api_t *api, void (*check_power)(void)) {
  uint8_t line[UM_LINE_MAX];
  uint32_t n = 0, last = api->ms();
  for (;;) {
    check_power();
    int heard = 0, s = drain(line, &n, 0, &heard);
    if (s == RUN) return 1;
    if (s == LEAVE) return 0;
    uint32_t now = api->ms();
    if (heard) {
      last = now;
    } else if (now - last >= SESSION_IDLE_MS) {
      con_puts("um idle");
      con_nl();
      return 0;
    } else {
      api->delay_us(200);
    }
  }
}

void umod_run_session(const um_api_t *api, void (*check_power)(void)) {
  uint32_t want = pending_want;
  pending_want = 0;
  if (!want) return;
  line_n = 0;                     /* (the upload takes the whole arena, SURF's line with it) */
  zero(arena, ARENA_BYTES);
  up_want = want, up_got = 0;
  con_puts("um ok b");
  con_nl();
  int ok = upload_loop(api, check_power);
  up_want = up_got = 0;
  if (!ok) return;
  con_puts("um run");
  con_nl();
  run_image(api, 0, run_len, run_entry);
}

/* (the receiver checked the image where it landed, mc_check, which also counted its serial; here
   only its shape again, so nothing outside a whole image at an 8-aligned place can run) */
void umod_run_air(const um_api_t *api, uint32_t off, uint32_t len) {
  if (off % 8u || off > ARENA_BYTES || len > ARENA_BYTES - off || ARENA_BYTES - off - len < RAM_MIN
      || len < HDR + TAG || arena[off] != MAGIC[0] || arena[off + 1] != MAGIC[1]
      || arena[off + 2] != MAGIC[2]) {
    bad("air", off);
    return;
  }
  uint32_t code = le16(arena + off + 4), entry = le16(arena + off + 6);
  if (HDR + code + TAG != len || entry >= code || entry % 2u) {
    bad("air", off);
    return;
  }
  con_puts("um run air");
  con_nl();
  run_image(api, off, len, HDR + entry);
}
