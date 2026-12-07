/* ble_host.c: mod/ble.c's host part (the BLE-KISS service over ATT) on a PC. The controller's
 * side is played here: a connection, the discovery a phone or BlueZ does, the client
 * configuration, writes, and a disconnection; every answer is checked byte for byte.
 *   cc -std=c11 -Wall -Werror -D BLE_HOST -D BLE_DRY -I mod mod/host/ble_host.c -o ble_host && ./ble_host
 * SPDX-License-Identifier: MIT */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ble.c"

void P33_CON_SET(u16 addr, u8 start, u8 len, u8 data) { (void)addr; (void)start; (void)len; (void)data; }
void adc_pmu_detect_en(u32 en) { (void)en; }
void adc_pmu_ch_select(u32 ch) { (void)ch; }
int esc_run(void (*f)(void *), void *arg) { (void)f; (void)arg; return 0; }
void esc_out(int rc) { printf("esc_out %d\n", rc); exit(1); }

static u8 sent[16][40];
static int sent_n[16], nsent;
static void capture(int type, const u8 *p, int n) {
  if (type != HCI_ACL || nsent >= 16) return;
  memcpy(sent[nsent], p, (unsigned)n);
  sent_n[nsent++] = n;
}
static void say(const char *t) { printf("   say: %s\n", t); }
static uint32_t ms(void) { return 0; }
static uint32_t ticks(void) { return 0; }
static void dly(uint32_t us) { (void)us; }
static void lines(const char *const *l, uint32_t n) { printf("   screen: %s / %s / %s / %s\n", l[0], l[1], l[2], l[3]); (void)n; }

static int fails, hold;
/* the controller's "number of completed packets": k have gone out on the link */
static void completed(int k) {
  const u8 e[] = {0x13, 5, 1, 0x40, 0x00, (u8)k, 0};
  host_in(HCI_EVT, e, sizeof e);
}
static void acl_more(u16 link, u16 cid, const u8 *d, int n) {
  u8 b[64] = {(u8)link, (u8)(0x20 | link >> 8), (u8)(n + 4), 0, (u8)n, 0, (u8)cid, 0};
  memcpy(b + 8, d, (unsigned)n);
  host_in(HCI_ACL, b, 8 + n);
}
static void acl_from(u16 link, u16 cid, const u8 *d, int n) {
  nsent = 0;
  acl_more(link, cid, d, n);
  if (!hold && nsent) completed(nsent);            /* the other side takes what is sent, at once */
}
static void acl_in(u16 cid, const u8 *d, int n) { acl_from(conn, cid, d, n); }
static void want(const char *what, u16 cid, const u8 *r, int n) {
  int ok = nsent == 1 && sent_n[0] == 8 + n && sent[0][6] == cid && !memcmp(sent[0] + 8, r, (unsigned)n) &&
           sent[0][0] == (u8)conn && sent[0][4] == n;
  printf("%s %s\n", ok ? "ok  " : "FAIL", what);
  if (!ok) {
    fails++;
    for (int i = 0; i < nsent; i++) {
      printf("      got:");
      for (int k = 0; k < sent_n[i]; k++) printf(" %02x", sent[i][k]);
      printf("\n");
    }
  }
}
static void none(const char *what) {
  printf("%s %s\n", nsent ? "FAIL" : "ok  ", what);
  fails += nsent != 0;
}

int main(void) {
  static mm_api_t api;
  api.say = say; api.ms = ms; api.ticks = ticks; api.delay_us = dly; api.lines = lines;
  A = &api;
  ble_to_controller = capture;
  phase = 1;
  const u8 conn_evt[] = {0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01, 0x00, 1, 2, 3, 4, 5, 6, 24, 0, 0, 0, 0x48, 0, 0};
  host_in(HCI_EVT, conn_evt, sizeof conn_evt);
  printf("%s connection 0x0040\n", conn == 0x40 ? "ok  " : "FAIL");
  fails += conn != 0x40;
  u8 U[16];
  memcpy(U, kiss_uuid, 16);

  acl_in(4, (const u8[]){0x02, 0x00, 0x02}, 3);
  want("MTU: 23", 4, (const u8[]){0x03, 23, 0}, 3);

  acl_in(4, (const u8[]){0x10, 1, 0, 0xFF, 0xFF, 0x00, 0x28}, 7);
  u8 g[22] = {0x11, 20, 1, 0, 6, 0};
  memcpy(g + 6, U, 16);
  want("primary services: the KISS service 1-6", 4, g, 22);
  acl_in(4, (const u8[]){0x10, 7, 0, 0xFF, 0xFF, 0x00, 0x28}, 7);
  want("primary services after it: none", 4, (const u8[]){0x01, 0x10, 7, 0, 0x0A}, 5);

  u8 fv[23] = {0x06, 1, 0, 0xFF, 0xFF, 0x00, 0x28};
  memcpy(fv + 7, U, 16);
  acl_in(4, fv, 23);
  want("find the service by its UUID", 4, (const u8[]){0x07, 1, 0, 6, 0}, 5);

  acl_in(4, (const u8[]){0x08, 1, 0, 6, 0, 0x03, 0x28}, 7);
  u8 c1[23] = {0x09, 21, 2, 0, 0x0C, 3, 0};
  memcpy(c1 + 7, U, 16);
  c1[7 + 12] = 2;
  want("characteristic 1: write, value 3, ...0002", 4, c1, 23);
  acl_in(4, (const u8[]){0x08, 3, 0, 6, 0, 0x03, 0x28}, 7);
  u8 c2[23] = {0x09, 21, 4, 0, 0x10, 5, 0};
  memcpy(c2 + 7, U, 16);
  c2[7 + 12] = 3;
  want("characteristic 2: notify, value 5, ...0003", 4, c2, 23);
  acl_in(4, (const u8[]){0x08, 5, 0, 6, 0, 0x03, 0x28}, 7);
  want("no third characteristic", 4, (const u8[]){0x01, 0x08, 5, 0, 0x0A}, 5);

  acl_in(4, (const u8[]){0x04, 6, 0, 6, 0}, 5);
  want("descriptor 6: client configuration", 4, (const u8[]){0x05, 1, 6, 0, 0x02, 0x29}, 6);
  acl_in(4, (const u8[]){0x04, 3, 0, 3, 0}, 5);
  u8 fi[20] = {0x05, 2, 3, 0};
  memcpy(fi + 4, U, 16);
  fi[4 + 12] = 2;
  want("handle 3 is ...0002", 4, fi, 20);

  acl_in(4, (const u8[]){0x52, 3, 0, 0xC0, 0x00, 'h', 'i', 0xC0}, 8);
  none("a write before notifications are on: no answer");
  acl_in(4, (const u8[]){0x12, 6, 0, 1, 0}, 5);
  want("notifications on: write response", 4, (const u8[]){0x13}, 1);
  acl_in(4, (const u8[]){0x0A, 6, 0}, 3);
  want("client configuration reads 1", 4, (const u8[]){0x0B, 1, 0}, 3);
  acl_in(4, (const u8[]){0x52, 3, 0, 0xC0, 0x00, 'h', 'i', 0xC0}, 8);
  want("a KISS frame written comes back notified on 5", 4, (const u8[]){0x1B, 5, 0, 0xC0, 0x00, 'h', 'i', 0xC0}, 8);
  acl_in(4, (const u8[]){0x12, 3, 0, 'x'}, 4);
  printf("%s write request: notification then response\n",
         nsent == 2 && sent[0][8] == 0x1B && sent[1][8] == 0x13 ? "ok  " : "FAIL");
  fails += !(nsent == 2 && sent[0][8] == 0x1B && sent[1][8] == 0x13);
  acl_in(4, (const u8[]){0x12, 1, 0, 'x'}, 4);
  want("the service declaration is not writable", 4, (const u8[]){0x01, 0x12, 1, 0, 0x03}, 5);
  acl_in(4, (const u8[]){0x0E, 1, 0, 2, 0}, 5);
  want("read multiple: not supported", 4, (const u8[]){0x01, 0x0E, 1, 0, 0x06}, 5);
  acl_in(6, (const u8[]){0x01, 0x03, 0x00, 0x01, 0x10, 0x07, 0x07}, 7);
  want("pairing: not supported", 6, (const u8[]){0x05, 0x05}, 2);

  /* the longer supervision timeout, asked for a second into the link (the clock here stands at 0) */
  nsent = 0;
  par_ask(999);
  none("no parameter request before a second has passed");
  par_ask(1000);
  want("then one: 30 to 50 ms, no latency, 5 s", 5, (const u8[]){0x12, 0x01, 8, 0, 24, 0, 40, 0, 0, 0, 0xF4, 0x01}, 12);
  completed(1);
  nsent = 0;
  par_ask(5000);
  none("and no second one");
  acl_in(5, (const u8[]){0x13, 0x01, 2, 0, 0, 0}, 6);
  none("its answer needs none");
  const u8 upd[] = {0x3E, 10, 0x03, 0x00, 0x40, 0x00, 36, 0, 0, 0, 0xF4, 0x01};
  host_in(HCI_EVT, upd, sizeof upd);
  printf("%s the controller's report of the new timing is kept (timeout %d)\n", c_to == 500 && n_par == 1 ? "ok  " : "FAIL", c_to);
  fails += !(c_to == 500 && n_par == 1);

  /* the controller's room: no more than TX_ROOM packets are with it at a time, the rest wait
   * for its completed-packets events and go out in their order */
  hold = 1;
  nsent = 0;
  for (int i = 0; i < 7; i++) acl_more(conn, 4, (const u8[]){0x52, 3, 0, 0xC0, 0x00, (u8)('a' + i), 0xC0}, 7);
  printf("%s seven echoes at once: %d go to the controller\n", nsent == TX_ROOM ? "ok  " : "FAIL", TX_ROOM);
  fails += nsent != TX_ROOM;
  completed(1);
  printf("%s one completed: one more goes\n", nsent == TX_ROOM + 1 ? "ok  " : "FAIL");
  fails += nsent != TX_ROOM + 1;
  completed(3);
  int in_order = nsent == 7;
  for (int i = 0; i < nsent && i < 7; i++) in_order &= sent[i][8] == 0x1B && sent[i][13] == (u8)('a' + i);
  printf("%s three completed: the last two go, all seven in their order\n", in_order ? "ok  " : "FAIL");
  fails += !in_order;
  completed(4);
  printf("%s nothing more to send, nothing lost\n", nsent == 7 && oq_lost == 0 && tx_out == 0 ? "ok  " : "FAIL");
  fails += !(nsent == 7 && oq_lost == 0 && tx_out == 0);
  /* a link ending with packets waiting: they are dropped, and the next link starts with full room */
  nsent = 0;
  for (int i = 0; i < 6; i++) acl_more(conn, 4, (const u8[]){0x52, 3, 0, 0xC0, 0x00, 'z', 0xC0}, 7);
  hold = 0;

  const u8 disc[] = {0x05, 4, 0x00, 0x40, 0x00, 0x13};
  nsent = 0;
  host_in(HCI_EVT, disc, sizeof disc);
  printf("%s disconnected, advertising again\n", conn == 0xFFFF ? "ok  " : "FAIL");
  fails += conn != 0xFFFF;
  /* the ended link's last request, come up late (seen on the radio): no new link, no answer */
  acl_from(0x40, 4, (const u8[]){0x08, 1, 0, 6, 0, 0x02, 0x28}, 7);
  printf("%s late data on the ended link is dropped\n", conn == 0xFFFF && nsent == 0 ? "ok  " : "FAIL");
  fails += !(conn == 0xFFFF && nsent == 0);
  /* a new link may take the same number */
  const u8 again[] = {0x3E, 19, 0x01, 0x00, 0x40, 0x00, 0x01};
  host_in(HCI_EVT, again, sizeof again);
  acl_in(4, (const u8[]){0x02, 0x17, 0x00}, 3);
  printf("%s a new link on that number is served, the old link's waiting packets gone\n",
         conn == 0x40 && nsent == 1 && sent[0][8] == 0x03 ? "ok  " : "FAIL");
  fails += !(conn == 0x40 && nsent == 1 && sent[0][8] == 0x03);
  printf("%s\n", fails ? "FAILED" : "PASS");
  return fails != 0;
}
