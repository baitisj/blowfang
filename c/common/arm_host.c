/* arm_host: c/common/arm.h on a PC, against a scripted radio (tests/test_k6_arm.py).
 *
 *   arm_host [cfg:dtmf=1,clear=-90,cue=1,wait=60,cable=1,ask=1,stop=MS] [key:go|cancel|other:FROM:TO]...
 *            [dtmf:DIGIT:FROM:TO]... [rssi:DBM:FROM:TO]... [txfail]
 *
 * Times are ms on the fake radio's clock, which only delay_us moves. It prints what the module
 * would do, one event a line: "say MS TEXT", "screen MS L0|L1|L2|L3", "light MS 1|0|-1",
 * "tx MS on|off", "tone MS on|off", "tune MS HZ", and at the end "rc N" (and "ask N").
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "radio_api.h"

typedef struct host_api {
  RADIO_API_PREFIX_FIELDS;
} host_api_t;

#define ARM_API host_api_t
#define ARM_KEY_TEXT "UP"
#include "arm.h"

#define MAXEV 32
typedef struct { int kind, v; uint32_t from, to; } ev_t;   /* kind: 0 key, 1 dtmf, 2 rssi */
static ev_t ev[MAXEV];
static int nev, txfail, keyed;
static uint32_t now_us, stop_ms = 0xFFFFFFFFu;
static uint16_t reg[128];

static uint32_t now_ms(void) { return now_us / 1000u; }

static int ev_at(int kind, int none) {
  uint32_t t = now_ms();
  for (int i = 0; i < nev; i++)
    if (ev[i].kind == kind && t >= ev[i].from && t < ev[i].to) return ev[i].v;
  return none;
}

static void h_say(const char *s) { printf("say %u %s\n", now_ms(), s); }
static uint32_t h_ticks(void) { return now_us / 100u; }
static uint16_t h_read(uint8_t r) {
  if (r == 0x67) return (uint16_t)((ev_at(2, -120) + 174) * 2);
  if (r == 0x0B) {
    int d = reg[0x24] & 0x8000u ? ev_at(1, -1) : -1;
    return d < 0 ? 0 : (uint16_t)(0x1000u | (unsigned)d << 8);
  }
  return reg[r & 127];
}
static int h_write(uint8_t r, uint16_t v) {
  if (r == 0x70 && keyed && (reg[0x70] & 0x8000u) != (v & 0x8000u))
    printf("tone %u %s\n", now_ms(), v & 0x8000u ? "on" : "off");
  reg[r & 127] = v;
  return 0;
}
static void h_delay(uint32_t us) { now_us += us; }
static void h_tune(uint32_t hz, int wide) { (void)wide; printf("tune %u %u\n", now_ms(), hz); }
static uint32_t h_rx(void) { return 440850000u; }
static uint32_t h_ms(void) { return now_ms(); }

static int arm_hw_key(arm_t *a) {
  (void)a;
  return ev_at(0, ARM_K_NONE);
}
static void arm_hw_show(arm_t *a, const char *const *l, int n) {
  (void)a;
  printf("screen %u", now_ms());
  for (int i = 0; i < n; i++) printf("%s%s", i ? "|" : " ", l[i]);
  printf("\n");
}
static void arm_hw_light(arm_t *a, int on) {
  (void)a;
  printf("light %u %d\n", now_ms(), on);
}
static int arm_hw_stop(arm_t *a) {
  (void)a;
  return now_ms() >= stop_ms;
}
static int arm_hw_tx_on(arm_t *a, uint32_t max_ms) {
  (void)a;
  (void)max_ms;
  if (txfail) return -1;
  keyed = 1;
  printf("tx %u on\n", now_ms());
  return 0;
}
static void arm_hw_tx_off(arm_t *a) {
  (void)a;
  keyed = 0;
  printf("tx %u off\n", now_ms());
}

int main(int argc, char **argv) {
  host_api_t api = {1, 1, h_say, h_ticks, h_read, h_write, h_delay, h_tune, h_rx, h_ms};
  arm_cfg_t c = {"TEST", 60, 0, -1, 0, 0, 0};
  arm_t a;
  int ask = 0, rc;
  for (int i = 1; i < argc; i++) {
    char *s = argv[i];
    if (!strncmp(s, "cfg:", 4)) {
      for (char *k = strtok(s + 4, ","); k; k = strtok(0, ",")) {
        char *eq = strchr(k, '=');
        long v = eq ? strtol(eq + 1, 0, 10) : 1;
        if (!strncmp(k, "dtmf", 4)) c.dtmf = (int)v;
        else if (!strncmp(k, "clear", 5)) c.clear_dbm = (int)v;
        else if (!strncmp(k, "cue", 3)) c.cue = (int)v;
        else if (!strncmp(k, "wait", 4)) c.wait_s = (uint32_t)v;
        else if (!strncmp(k, "cable", 5)) c.cable_out = (int)v;
        else if (!strncmp(k, "hz", 2)) c.hz = (uint32_t)v;
        else if (!strncmp(k, "ask", 3)) ask = (int)v;
        else if (!strncmp(k, "stop", 4)) stop_ms = (uint32_t)v;
      }
    } else if (!strcmp(s, "txfail")) {
      txfail = 1;
    } else if (nev < MAXEV) {
      char kind[8], what[8];
      unsigned from, to;
      if (sscanf(s, "%7[a-z]:%7[a-z0-9-]:%u:%u", kind, what, &from, &to) != 4) {
        fprintf(stderr, "bad event %s\n", s);
        return 2;
      }
      ev[nev].from = from;
      ev[nev].to = to;
      if (!strcmp(kind, "key")) {
        ev[nev].kind = 0;
        ev[nev].v = !strcmp(what, "go") ? ARM_K_GO : !strcmp(what, "cancel") ? ARM_K_CANCEL : ARM_K_OTHER;
      } else {
        ev[nev].kind = !strcmp(kind, "dtmf") ? 1 : 2;
        ev[nev].v = atoi(what);
      }
      nev++;
    }
  }
  arm_init(&a, &api);
  rc = arm_go(&a, &c);
  printf("rc %d\n", rc);
  if (ask && rc != ARM_NO) printf("ask %d\n", arm_ask(&a, &c, "PLUG CABLE", "THEN"));
  return 0;
}
