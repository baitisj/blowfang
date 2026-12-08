/* bt/bt_kbd.h: the Bluetooth keyboard host (mod/bt/bt_kbd.c, built with -D BT_KBD). The radio
 * is the central: it scans for a keyboard (HID service 0x1812, appearance 0x03C1) or the one it
 * has a bond with, connects, pairs (LE legacy: a passkey the radio shows and the user types on
 * the keyboard followed by Enter, or Just Works), encrypts, puts the keyboard in boot protocol
 * and takes its 8-byte reports as key events. Reconnects by itself when the link drops.
 * The bond lives in the module's RAM: gone when the module ends (until the image keeps it).
 * All calls are for the module's loop (bt.h's hooks), never an interrupt handler.
 * SPDX-License-Identifier: MIT */
#ifndef BT_KBD_H
#define BT_KBD_H
#include <stdint.h>

typedef struct {
  uint8_t usage;   /* HID usage: 0x04 'a' .. 0x1D 'z', 0x1E '1' .. 0x27 '0', 0x28 Enter, 0x29 Esc,
                      0x2A Backspace, 0x2B Tab, 0x2C space, 0x4F Right, 0x50 Left, 0x51 Down,
                      0x52 Up, ... */
  uint8_t mods;    /* HID modifier byte: bit 0 LCtrl, 1 LShift, 2 LAlt, 3 LGUI, 4-7 the right ones */
  uint8_t down;    /* 1 pressed (or an autorepeat), 0 released */
  char ch;         /* ASCII on a US layout, Shift and Caps Lock applied; 0 when not printable */
} bt_key_t;

enum {
  BT_KBD_OFF,
  BT_KBD_SCAN,     /* looking for a keyboard or the bonded one */
  BT_KBD_CONNECT,
  BT_KBD_PAIR,
  BT_KBD_PASSKEY,  /* show status.passkey: the user types it on the keyboard, then Enter */
  BT_KBD_READY,
  BT_KBD_LOST,     /* the link dropped; scanning again by itself */
};

typedef struct {
  uint8_t state;     /* BT_KBD_* */
  uint8_t bonded;    /* a bond is held (this module run) */
  int8_t rssi;       /* dBm, the last advertisement heard from it */
  uint8_t why;       /* the last failure: 0 none, else an SMP reason (0x01-0x0E) or 0x80 + an
                        HCI disconnect reason */
  uint32_t passkey;  /* six digits, valid in BT_KBD_PASSKEY */
  char name[17];     /* the keyboard's advertised name, may be empty */
} bt_kbd_status_t;

/* start (scan, connect, pair): repeat_ms the autorepeat interval for a held key, 0 none */
int bt_kbd_open(uint32_t repeat_ms);
/* 1 = one event taken into *k, 0 = none waiting (also before READY, and when not open) */
int bt_kbd_poll(bt_key_t *k);
void bt_kbd_status(bt_kbd_status_t *s);
/* the keyboard's lights (its output report): bit 0 Num Lock, 1 Caps Lock, 2 Scroll Lock */
void bt_kbd_leds(uint8_t leds);
/* disconnect and stop scanning */
void bt_kbd_close(void);
#endif
