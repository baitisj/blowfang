/* pigmsg.h: the PigAlarm alert as it rides the 70 cm data link (blowfang's c/k6/mod/minilink.h
 * packet, ML_DATA). Shared by the UV-5R Mini relay (mini/pignus.c) and the K6 receiver
 * (k6/pigrx.c), and by the PC host test (host/pig_host.c).
 *
 * The ESP32-P4 PigAlarm writes newline-terminated MKS lines to the Mini over BLE NUS
 * (docs/BLE_PROTOCOL.md):
 *
 *   ALERT TEMP=1.20 THRESH=2.00 U=F  FAULT BME280_LOST
 *   CLEAR TEMP=3.40 U=F              TEST TEMP=21.50 U=F
 *   HB TEMP=21.50 U=F B=87           (the heartbeat: every 60 s, never on the air)
 *   BATT LOW SOC=9 MIN=10 V=12.85    the repeater battery's charge (B=, SOC: percent, from its BMS
 *   BATT OK SOC=16 MIN=10 V=13.20    over BLE) at or under MIN, and back over MIN + 5
 *
 * TEMP and THRESH are always degrees C (NA: no reading); U is the unit the P4's screen shows, so
 * the K6 shows the same one. Fields a receiver doesn't know are ignored.
 *
 * The Mini puts "PIG " in front and sends the line as the packet's data, up to ML_MAX (40) bytes,
 * so any receiver that prints a link packet as text (minilink.c, linkrx.c) shows it as it is:
 *
 *   PIG ALERT TEMP=1.20 THRESH=2.00
 *
 * B= is the battery's state of charge (NA: no fresh reading); BATT's second word, LOW or OK,
 * tells the alarm from its clear. Only these five words are relayed (ALERT, FAULT, CLEAR, TEST,
 * BATT): anything else that arrives over NUS stays off the air. The
 * Mini adds three of its own (Jeff, 2026-12-15: a heartbeat between the Mini and the P4, and one
 * on the air to the K6):
 *
 *   PIG LOST BT TEMP=21.50 U=F       nothing heard from the P4 for 2 minutes (TEMP, U: the last
 *                                    ones it sent, when it sent any); again every 15 minutes
 *   PIG LINK OK                      the P4 heard again after a LOST
 *   PIG BEAT TEMP=21.50 U=F B=87     the Mini's own heartbeat, every 5 minutes (TEMP, U, B: the
 *                                    P4's last); the K6 takes any packet of ours as a heartbeat
 *
 * Lower case from the P4 is folded to upper case on the way (one form on the air).
 *
 * No divide and no writable statics: the K6's modules are position independent and the M0 has
 * no divide instruction.
 * SPDX-License-Identifier: MIT */
#ifndef PIGMSG_H
#define PIGMSG_H
#include <stdint.h>

#define PIG_TAG "PIG "
#define PIG_TAG_LEN 4
#define PIG_DATA_MAX 40         /* minilink.h ML_MAX */

enum { PIG_NONE = 0, PIG_ALERT, PIG_FAULT, PIG_CLEAR, PIG_TEST, PIG_LOST, PIG_LINK, PIG_HB, PIG_BEAT, PIG_BATT, PIG_KINDS };

/* the word that opens a line of each kind (index: PIG_*) */
static inline const char *pig_word(int kind) {
  switch (kind) {
    case PIG_ALERT: return "ALERT";
    case PIG_FAULT: return "FAULT";
    case PIG_CLEAR: return "CLEAR";
    case PIG_TEST: return "TEST";
    case PIG_LOST: return "LOST";
    case PIG_LINK: return "LINK";
    case PIG_HB: return "HB";
    case PIG_BEAT: return "BEAT";
    case PIG_BATT: return "BATT";
    default: return "?";
  }
}

static inline char pig_upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c; }

/* The kind of a line s (n bytes, upper case) by its first word: the word must be followed by a
 * space or the end. PIG_NONE when it is none of them. */
static inline int pig_kind(const uint8_t *s, int n) {
  for (int k = PIG_ALERT; k < PIG_KINDS; k++) {
    const char *w = pig_word(k);
    int i = 0;
    while (w[i] && i < n && (char)s[i] == w[i]) i++;
    if (!w[i] && (i == n || s[i] == ' ')) return k;
  }
  return PIG_NONE;
}

/* The Mini's half: a line (NUL-terminated, '\r' and '\n' already stripped) into the packet's
 * data. out: at least PIG_DATA_MAX bytes. Returns the data's length, or 0 when the line has no
 * kind. Leading spaces are skipped; the rest is folded to upper case, bytes outside printable ASCII
 * become '?', and the line is cut at PIG_DATA_MAX. pig_from_line is the P4's lines: only the four
 * alerts and BATT (pig_relayed) give a packet; pig_pack takes the Mini's own LOST and LINK too. */
static inline int pig_pack(const char *line, uint8_t *out) {
  int n = PIG_TAG_LEN, start;
  if (!line) return 0;
  while (*line == ' ') line++;
  for (int i = 0; i < PIG_TAG_LEN; i++) out[i] = (uint8_t)PIG_TAG[i];
  start = n;
  while (*line && n < PIG_DATA_MAX) {
    char c = pig_upper(*line++);
    out[n++] = (uint8_t)(c >= ' ' && c <= '~' ? c : '?');
  }
  while (n > start && out[n - 1] == ' ') n--;
  return pig_kind(out + start, n - start) ? n : 0;
}

/* the kinds the P4 sends that go on the air */
static inline int pig_relayed(int kind) { return (kind >= PIG_ALERT && kind <= PIG_TEST) || kind == PIG_BATT; }

static inline int pig_from_line(const char *line, uint8_t *out) {
  int n = pig_pack(line, out);
  return n && pig_relayed(pig_kind(out + PIG_TAG_LEN, n - PIG_TAG_LEN)) ? n : 0;
}

/* The value of field key ("TEMP=") in s (n bytes): a word of s that begins with key. Copies the
 * value (up to the next space, at most max - 1 bytes) to out, NUL-ended; returns its length, or
 * -1 when s has no such field. */
static inline int pig_field(const uint8_t *s, int n, const char *key, char *out, int max) {
  for (int i = 0; i < n; i++) {
    int j = 0, k = 0;
    if (i && s[i - 1] != ' ') continue;
    while (key[j] && i + j < n && (char)s[i + j] == key[j]) j++;
    if (key[j]) continue;
    for (i += j; i < n && s[i] != ' ' && k < max - 1; i++) out[k++] = (char)s[i];
    out[k] = 0;
    return k;
  }
  return -1;
}

/* A temperature field's value ("-12.34", "3.4", "21") in hundredths into *centi: 1, or 0 when it
 * is not a number (NA, empty, past +-999.99). */
static inline int pig_centi(const char *v, int32_t *centi) {
  int32_t x = 0;
  int neg = 0, frac = -1, digits = 0;
  if (*v == '-') neg = 1, v++;
  for (; *v; v++) {
    if (*v == '.' && frac < 0) {
      frac = 0;
    } else if (*v >= '0' && *v <= '9') {
      if (frac >= 2) continue;              /* past hundredths: dropped */
      if (frac >= 0) frac++;
      x = x * 10 + (*v - '0');
      if (++digits > 5) return 0;
    } else {
      return 0;
    }
  }
  if (!digits) return 0;
  for (; frac < 2; frac = frac < 0 ? 1 : frac + 1) x *= 10;
  *centi = neg ? -x : x;
  return 1;
}

/* n / d by shift and subtract (the K6's M0 has no divide instruction); the remainder to *rem */
static inline uint32_t pig_udiv(uint32_t n, uint32_t d, uint32_t *rem) {
  uint32_t q = 0, r = 0;
  for (int i = 31; i >= 0; i--) {
    r = r << 1 | (n >> i & 1u);
    if (r >= d) r -= d, q |= 1u << i;
  }
  if (rem) *rem = r;
  return q;
}

static inline char *pig_dec(char *p, uint32_t v) {
  char t[10];
  int n = 0;
  do {
    uint32_t r;
    v = pig_udiv(v, 10, &r);
    t[n++] = (char)('0' + r);
  } while (v);
  while (n) *p++ = t[--n];
  return p;
}

/* A temperature for the screen: centi (hundredths of a degree C) in unit u ('F' or 'C'), to one
 * decimal, rounded, then deg (the degree sign's byte; ' ' on a plain text line) and the unit:
 * "34.2" deg "F". Returns the end (not NUL-ended). */
static inline char *pig_temp_text(char *p, int32_t centi, char u, char deg) {
  int neg = centi < 0;
  uint32_t x = (uint32_t)(neg ? -centi : centi), t, whole, tenth;
  if (u == 'F') {                           /* F = C * 9 / 5 + 32 */
    int32_t f = (int32_t)pig_udiv(x * 9u, 5, 0);
    f = neg ? 3200 - f : 3200 + f;
    neg = f < 0;
    x = (uint32_t)(neg ? -f : f);
  } else {
    u = 'C';
  }
  t = pig_udiv(x + 5u, 10, 0);
  whole = pig_udiv(t, 10, &tenth);
  if (neg && t) *p++ = '-';
  p = pig_dec(p, whole);
  *p++ = '.';
  *p++ = (char)('0' + tenth);
  *p++ = deg;
  *p++ = u;
  return p;
}

/* The K6's half: the kind of a packet's data, PIG_NONE if it is not a PigAlarm alert. */
static inline int pig_parse(const uint8_t *data, int n) {
  if (n < PIG_TAG_LEN) return PIG_NONE;
  for (int i = 0; i < PIG_TAG_LEN; i++)
    if (data[i] != (uint8_t)PIG_TAG[i]) return PIG_NONE;
  int k = pig_kind(data + PIG_TAG_LEN, n - PIG_TAG_LEN);
  return k == PIG_HB ? PIG_NONE : k;        /* (the heartbeat never goes on the air) */
}

/* ---- the 30-byte line of quick 16-FSK (blowfang docs/pigfsk.md; Jeff's final cut, 2026-12-17) ----
 * A 16-FSK packet carries 30 bytes, and the P4's longest lines run to 35 (PIG_SELF_LONG's), 39 with
 * "PIG " in front. On that mode the Mini sends a line's short form: no "PIG " (the packet's CRC
 * and its 16 tones are PigAlarm's own already, and AG7EW goes in Morse before and after) and the
 * four long keys cut to their first letter:
 *
 *   TEMP= T=     THRESH= H=     SOC= S=     MIN= M=          (U=, B=, R=, V= as they are)
 *
 *   ALERT TEMP=-12.34 THRESH=-10.00 U=F   ->  ALERT T=-12.34 H=-10.00 U=F     (27)
 *   BATT LOW SOC=100 MIN=100 V=12.85      ->  BATT LOW S=100 M=100 V=12.85    (28)
 *
 * The K6 puts them back (pig_long) and reads the line as it always has. Anything past 30 bytes is
 * cut; the sender pads the rest with spaces. */
#define PIG_SHORT_MAX 30

/* the long key of a short one's letter, or 0 */
static inline const char *pig_key_long(char c) {
  switch (c) {
    case 'T': return "TEMP=";
    case 'H': return "THRESH=";
    case 'S': return "SOC=";
    case 'M': return "MIN=";
    default: return 0;
  }
}

/* the Mini's half: packet data d (n bytes, "PIG " and the line, as pig_pack made it) into its
   short form in out (at least PIG_SHORT_MAX bytes): its length */
static inline int pig_short(const uint8_t *d, int n, uint8_t *out) {
  int i = PIG_TAG_LEN, o = 0;
  while (i < n && o < PIG_SHORT_MAX) {
    if (i == PIG_TAG_LEN || d[i - 1] == ' ') {     /* a word begins: one of the long keys? */
      static const char lets[4] = {'T', 'H', 'S', 'M'};
      int k, hit = 0;
      for (k = 0; k < 4 && !hit; k++) {
        const char *key = pig_key_long(lets[k]);
        int j = 0;
        while (key[j] && i + j < n && (char)d[i + j] == key[j]) j++;
        if (!key[j]) {
          out[o++] = (uint8_t)lets[k];
          i += j - 1;                                /* (its '=' is copied below) */
          hit = 1;
        }
      }
      if (hit) {
        if (o < PIG_SHORT_MAX) out[o++] = d[i];
        i++;
        continue;
      }
    }
    out[o++] = d[i++];
  }
  return o;
}

/* the K6's half: a 16-FSK packet's 30 bytes (s) back into the link packet's data, "PIG " and the
   line with its long keys, in out (at least PIG_DATA_MAX bytes): its length, the padding and
   anything past PIG_DATA_MAX dropped */
static inline int pig_long(const uint8_t *s, int n, uint8_t *out) {
  int i = 0, o;
  while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == 0)) n--;
  for (o = 0; o < PIG_TAG_LEN; o++) out[o] = (uint8_t)PIG_TAG[o];
  while (i < n && o < PIG_DATA_MAX) {
    const char *key = (i == 0 || s[i - 1] == ' ') && i + 1 < n && s[i + 1] == '=' ? pig_key_long((char)s[i]) : 0;
    if (key) {
      while (*key && o < PIG_DATA_MAX) out[o++] = (uint8_t)*key++;
      i += 2;
      continue;
    }
    out[o++] = s[i++];
  }
  return o;
}

#endif
