/* pigmsg.h: the PigAlarm alert as it rides the 70 cm data link (blowfang's c/k6/mod/minilink.h
 * packet, ML_DATA). Shared by the UV-5R Mini relay (mini/pignus.c) and the K6 receiver
 * (k6/pigrx.c), and by the PC host test (host/pig_host.c).
 *
 * The ESP32-P4 PigAlarm writes newline-terminated MKS lines to the Mini over BLE NUS
 * (docs/BLE_PROTOCOL.md):
 *
 *   ALERT TEMP=1.20 THRESH=2.00      FAULT BME280_LOST
 *   CLEAR TEMP=3.40                  TEST TEMP=21.50
 *
 * The Mini puts "PIG " in front and sends the line as the packet's data, up to ML_MAX (40) bytes,
 * so any receiver that prints a link packet as text (minilink.c, linkrx.c) shows it as it is:
 *
 *   PIG ALERT TEMP=1.20 THRESH=2.00
 *
 * Only these four words are relayed: anything else that arrives over NUS stays off the air.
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

enum { PIG_NONE = 0, PIG_ALERT, PIG_FAULT, PIG_CLEAR, PIG_TEST, PIG_KINDS };

/* the word that opens a line of each kind (index: PIG_*) */
static inline const char *pig_word(int kind) {
  switch (kind) {
    case PIG_ALERT: return "ALERT";
    case PIG_FAULT: return "FAULT";
    case PIG_CLEAR: return "CLEAR";
    case PIG_TEST: return "TEST";
    default: return "?";
  }
}

static inline char pig_upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c; }

/* The kind of a line s (n bytes, upper case) by its first word: the word must be followed by a
 * space or the end. PIG_NONE when it is not one of the four. */
static inline int pig_kind(const uint8_t *s, int n) {
  for (int k = PIG_ALERT; k < PIG_KINDS; k++) {
    const char *w = pig_word(k);
    int i = 0;
    while (w[i] && i < n && (char)s[i] == w[i]) i++;
    if (!w[i] && (i == n || s[i] == ' ')) return k;
  }
  return PIG_NONE;
}

/* The Mini's half: a NUS line (NUL-terminated, '\r' and '\n' already stripped) into the packet's
 * data. out: at least PIG_DATA_MAX bytes. Returns the data's length, or 0 when the line is not a
 * PigAlarm alert (nothing to send). Leading spaces are skipped; the rest is folded to upper case,
 * bytes outside printable ASCII become '?', and the line is cut at PIG_DATA_MAX. */
static inline int pig_from_line(const char *line, uint8_t *out) {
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

/* The K6's half: the kind of a packet's data, PIG_NONE if it is not a PigAlarm alert. */
static inline int pig_parse(const uint8_t *data, int n) {
  if (n < PIG_TAG_LEN) return PIG_NONE;
  for (int i = 0; i < PIG_TAG_LEN; i++)
    if (data[i] != (uint8_t)PIG_TAG[i]) return PIG_NONE;
  return pig_kind(data + PIG_TAG_LEN, n - PIG_TAG_LEN);
}

#endif
