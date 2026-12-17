"""PIGAFSK2: PigAlarm's 30-byte packet as Bell 202 tones with forward error correction, for any
FM radio's audio path and a software receiver (the K6's afsoft, c/k6/mod/afsoft_core.h). Plain
AX.25 AFSK (modem/aprs.py) has no FEC: one bit wrong loses the frame, so on the bench it decodes
about 15 dB above where modem/pigfsk.py's 16-FSK still does (docs/pigfsk.md, 2026-12-17). This
keeps the tones every FM link carries (1200 and 2200 Hz) and adds what the 16-FSK has:

  one packet = 30 bytes + CRC-16 = 256 bits -> tail-biting K=7 rate 1/3 -> 768 coded bits,
               interleaved (i * 467 mod 768): modem/pigfsk.py's coded bits, slot for slot
  on air (NRZ, 1 = the mark, 1200 Hz):
      PRE_S of alternating bits (the receiver's PLL and tone ranges settle)
      SYNC (64 bits, 0x465FEDE035B0C5A8: off-peak correlation <= 7 of 64, also into the preamble)
      the 768 slots, each XORed with PN9 (x^9 + x^5 + 1, seed all ones) so no long runs
      8 alternating bits (the last slots' tail through the receiver's window)
  baud: 1200 (0.95 s a packet) or 300 (3.7 s: about 6 dB less noise a bit, the "slow gear").

No NRZI, no bit stuffing, no flags: every bit's soft value goes to the Viterbi decoder.

  python3 -m modem.pigafsk2 wav OUT.wav [--baud 1200] [--text "..."] [--packets 1]
SPDX-License-Identifier: MIT
"""
import argparse
import sys

import numpy as np

from modem import aprs, pigfsk

SYNC = 0x465FEDE035B0C5A8
SYNC_BITS = 64
PRE_S = 0.25
TAIL_BITS = 8
CODED = pigfsk.CODED          # 768
BAUDS = (1200, 300)
CALL = "AG7EW"


def sync_bits():
    return np.array([(SYNC >> (SYNC_BITS - 1 - i)) & 1 for i in range(SYNC_BITS)], np.int8)


def pn9(n=CODED):
    """x^9 + x^5 + 1 from all ones: the whitening bit for each slot"""
    s = 0x1FF
    out = np.zeros(n, np.int8)
    for i in range(n):
        b = (s ^ (s >> 4)) & 1          # taps 9 and 5 (bits 0 and 4 of the register)
        out[i] = s & 1
        s = (s >> 1) | (b << 8)
    return out


def slots(payload):
    """30 bytes -> the 768 coded, interleaved bits (pigfsk's, before its 4-bit symbols)"""
    payload = bytes(payload)
    if len(payload) != pigfsk.PAYLOAD:
        raise ValueError(f"payload must be {pigfsk.PAYLOAD} bytes")
    c = pigfsk.crc16(payload)
    info = np.concatenate([pigfsk._bits(payload), pigfsk._bits([c >> 8, c & 0xFF])])
    coded = pigfsk.fec.encode(info).reshape(-1)
    out = np.zeros(CODED, np.int8)
    out[pigfsk._PERM] = coded
    return out


def line_bits(payload, baud=1200):
    """one packet's line bits, 1 = mark"""
    pre = np.arange(int(round(PRE_S * baud))) & 1
    tail = np.arange(TAIL_BITS) & 1
    return np.concatenate([pre.astype(np.int8) ^ 1, sync_bits(), slots(payload) ^ pn9(), tail.astype(np.int8)])


def packet_audio(payload, baud=1200, fs=aprs.FS, twist_db=0.0):
    """one packet's Bell 202 audio, phase continuous, peak 1"""
    return aprs.afsk(line_bits(payload, baud), fs, twist_db, baud)


def transmission(payloads, baud=1200, fs=aprs.FS, ident=True, lead_s=0.5, gap_s=0.5):
    """the on-air audio (peak 1): lead, MCW ID, the packets, MCW ID. -> (audio, [(start_s, end_s)])"""
    from modem import k6
    parts, spans, t = [], [], 0.0

    def add(x):
        nonlocal t
        parts.append(x)
        t += len(x) / fs

    add(np.zeros(int(lead_s * fs)))
    if ident:
        add(k6.cw(CALL, fs, wpm=20, tone=800.0, level=1.0))
    for p in payloads:
        add(np.zeros(int(gap_s * fs)))
        a = packet_audio(p, baud, fs)
        spans.append((t, t + len(a) / fs))
        add(a)
    add(np.zeros(int(gap_s * fs)))
    if ident:
        add(k6.cw(CALL, fs, wpm=20, tone=800.0, level=1.0))
    add(np.zeros(int(0.3 * fs)))
    return np.concatenate(parts), spans


def main(argv=None):
    ap = argparse.ArgumentParser(prog="python3 -m modem.pigafsk2", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("wav", help="write packets as a WAV (48 kHz)")
    w.add_argument("out")
    w.add_argument("--baud", type=int, default=1200, choices=BAUDS)
    w.add_argument("--text", default="AG7EW PIG AFSK2 TEST")
    w.add_argument("--packets", type=int, default=1)
    w.add_argument("--no-ident", action="store_true")
    a = ap.parse_args(argv)
    import soundfile as sf
    pays = [pigfsk.payload_of(f"{a.text} {i:02d}"[:pigfsk.PAYLOAD]) for i in range(a.packets)]
    x, spans = transmission(pays, a.baud, ident=not a.no_ident)
    sf.write(a.out, (0.9 * x).astype(np.float32), aprs.FS, subtype="PCM_16")
    for (s, e), p in zip(spans, pays):
        print(f"{s:7.2f} {e:7.2f} {p.decode('ascii', 'replace')}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
