/* bt/hfp_ag.h: the headset host, the Mini as a Hands-Free Profile Audio Gateway over classic
 * Bluetooth (docs/uv5rmini-headset.md, step 3). The host sits on the classic controller that
 * image 8 carries: it calls the controller's own entry points (lmp_hci_*, lmp_private_*) through
 * the table below, which the module fills from the image (bt_sym) and the PC test fills with a
 * scripted headset (mod/host/hfp_host.c). Events and received ACL come in as standard HCI
 * packets through hag_hci_in, as the LE controller gives them to mod/bt today.
 *
 * What it does, all ours (MIT), written from the specifications: Bluetooth Core 5.x Vol 2 Part
 * E (HCI events), Vol 3 Part A (L2CAP basic mode), Part B (SDP), RFCOMM 1.2 with TS 07.10,
 * Hands-Free Profile 1.7 (AG side, CVSD only, no codec negotiation).
 *
 *   find      a bonded headset is paged; without a bond, an inquiry, and the strongest
 *             answer whose class of device is audio/video is paged
 *   pair      Secure Simple Pairing runs inside the controller; the host answers IO
 *             capability (no input, no output: Just Works) and keeps the link key in RAM
 *   connect   SDP finds the headset's Hands-Free record (0x111E) and its RFCOMM channel; the
 *             AG record (0x111F) is served to headsets that ask first; RFCOMM with credits
 *   SLC       AT+BRSF, AT+CIND=?, AT+CIND?, AT+CMER; voice recognition offered, so the
 *             headset's button sends AT+BVRA=1 (talk) and AT+BVRA=0 (stop)
 *   audio     eSCO with CVSD (voice setting 0x0060), set up on talk; packets are pulled from
 *             the controller, decoded to 8 kHz (bt/cvsd.c) into a ring for the encoder; the
 *             AG sends the CVSD idle pattern back
 * SPDX-License-Identifier: MIT */
#ifndef HFP_AG_H
#define HFP_AG_H
#include <stdint.h>
#include "cvsd.h"

/* the controller's calls (signatures from the controller library's own definitions) */
typedef struct {
  void (*write_local_address)(const uint8_t *addr);   /* 0: the controller's own */
  void (*write_scan_enable)(uint8_t enable);
  void (*write_class_of_device)(uint32_t cod);
  void (*write_local_name)(const char *name);
  void (*write_simple_pairing_mode)(uint8_t on);
  void (*write_page_timeout)(uint16_t slots);
  void (*inquiry)(uint32_t lap, uint8_t len, uint8_t num);
  void (*cancel_inquiry)(void);
  void (*create_connection)(const uint8_t *addr, uint16_t pkt, uint8_t psrm, uint8_t rsv,
                            uint16_t clkoff, uint8_t role_sw);
  void (*accept_connection_request)(uint8_t *addr, uint8_t role);
  void (*reject_connection_request)(uint8_t *addr, uint8_t reason);
  void (*io_capability_request_reply)(uint8_t *addr, uint8_t io, uint8_t oob, uint8_t auth);
  void (*user_confirmation_request_reply)(uint8_t *addr);
  void (*link_key_request_reply)(uint8_t *addr, const uint8_t *key);
  void (*link_key_request_negative_reply)(uint8_t *addr);
  void (*pin_code_request_reply)(uint8_t *addr, uint8_t len, const uint8_t *pin);
  void (*authentication_requested)(uint16_t h);
  int (*set_connection_encryption)(uint16_t h, int on);
  void (*setup_sync_connection)(uint16_t h, uint32_t tx_bw, uint32_t rx_bw, uint16_t latency,
                                uint16_t voice, uint8_t retran, uint16_t pkt);
  void (*accept_sco_connection_request)(uint8_t *addr, uint32_t tx_bw, uint32_t rx_bw,
                                        uint16_t latency, uint16_t format, uint8_t retran,
                                        uint16_t pkt);
  int (*disconnect)(uint16_t h, uint8_t reason);
  int (*disconnect_sync_connection)(uint32_t h, uint8_t reason);
  /* ACL out: a buffer from the controller's pool (4 header bytes + data), then send it */
  uint8_t *(*get_tx_packet_buffer)(int len);
  int (*send_packet)(uint8_t *pkt, int len);
  /* eSCO: the received air bytes come out of the controller here, not through HCI */
  uint8_t *(*get_esco_packet)(int *len, uint32_t *hash);
  void (*free_esco_packet)(uint8_t *p);
  int (*send_esco_packet)(void *priv, uint8_t *p, int len);
  /* the host's own needs */
  uint32_t (*now_ms)(void);
  void (*say)(const char *line);                   /* a trace line (cable), may be 0 */
} hag_ctrl_t;

enum {                                             /* hag_state() */
  HAG_OFF,
  HAG_FIND,                                        /* inquiry */
  HAG_PAGE,                                        /* paging the headset */
  HAG_LINK,                                        /* ACL up: pairing, encryption */
  HAG_SDP,
  HAG_RFCOMM,
  HAG_SLC,                                         /* AT exchange */
  HAG_READY,                                       /* service level connection up */
  HAG_TALK,                                        /* voice link up, audio flowing */
};

enum {                                             /* events for the module (hag_event) */
  HAG_EV_NONE,
  HAG_EV_READY,                                    /* SLC up */
  HAG_EV_TALK,                                     /* the headset's button: start an over */
  HAG_EV_STOP,                                     /* button again or AT+BVRA=0: end it */
  HAG_EV_LOST,                                     /* link gone */
};

#define HAG_PCM_N 2048u                            /* decoded 8 kHz samples, a power of two */

void hag_open(const hag_ctrl_t *c, const uint8_t *bond_addr, const uint8_t *bond_key);
void hag_address(const uint8_t *addr);             /* our own address (6 bytes, low first), before hag_open */
void hag_close(void);
void hag_hci_in(int type, const uint8_t *p, int n);    /* 4 event, 2 ACL (standard HCI) */
void hag_poll(void);                               /* every pass: timers, eSCO */
int hag_state(void);
int hag_event(void);                               /* next event, HAG_EV_NONE when none */
int hag_pcm(int16_t *out, int n);                  /* decoded samples taken, up to n */
int hag_bond(uint8_t *addr, uint8_t *key);         /* 1 with a link key */
int hag_talk(int on);                              /* the module's own PTT: open/close audio */
#ifdef HAG_PLAY                                    /* audio to the headset (hfp_ag.c, at the end) */
#define HAG_OUT_N 2048u                            /* 8 kHz samples waiting to go out, a power of two */
int hag_play(int on);                              /* open (1) or close (0) the voice link for it */
int hag_out(const int16_t *x, int n);              /* samples queued, up to n */
int hag_out_room(void);
uint32_t hag_out_under(void);                      /* samples sent as silence: none waited */
#endif
#endif
