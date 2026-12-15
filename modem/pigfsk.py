"""PIG: a slow 16-FSK audio mode for pigalarm, built to cross an FM voice repeater and still decode
when the repeater's input is weak (Jeff, 2026-12-15). docs/pigfsk.md has the design and results.

Everything is audio, so the repeater's discriminator, de-emphasis, PL filter, pre-emphasis and
limiter carry it like speech, and the receiver never has to find a carrier: an audio tone keeps
its frequency through any number of FM hops (a carrier offset only moves the discriminator's DC).
Only the timing is unknown.

  one packet = 30 bytes of payload + CRC-16 (CCITT) = 256 bits
             -> tail-biting K=7 rate 1/3 (modem/fec.py: 133 171 165) = 768 coded bits
             -> interleaved (i * 467 mod 768), 4 bits a symbol, Gray coded -> 192 data symbols
             -> C16 D96 C16 D96 C16: 240 symbols, C16 the order-16 Welch-Costas array (3^i mod 17)
  one symbol = one of 16 tones, phase continuous, the tones one baud apart from F0 up
  profiles (8 kHz samples a symbol, baud, tones, packet length):
      fast    320  25    Hz  600-975 Hz  9.6 s
      slow    640  12.5  Hz  600-787 Hz  19.2 s
      slower  1280 6.25  Hz  600-694 Hz  38.4 s
  The tones stay inside one octave above the repeater's PL filter (300 Hz) so a limiter's 2nd and
  3rd harmonics land outside the set, and low, because above the FM threshold a discriminator's
  noise rises with frequency (6 dB less noise at 600 Hz than at 1200).

On air (wav): a PL 100 Hz tone under everything (the repeater opens on it), 1 s of PL alone (the
repeater's key-up), AG7EW in MCW, the packet(s), AG7EW again. Levels: data DATA_LEVEL, PL
PL_LEVEL of full scale, so --dev 3250 sends the data at 2500 Hz and the PL at 750 Hz.

The receiver: the 16 tones' energies on a fine time grid, a sync search on the three Costas
arrays (normalised per symbol, so a click that lights every tone at once scores nothing), then
for each candidate start the data energies normalised per tone (each tone's median), bit LLRs
from the noncoherent likelihood log I0(2 sqrt(snr * e)), deinterleave, Viterbi, CRC.

  python3 -m modem.pigfsk wav OUT.wav [--profile slow] [--text "..."|--hex ..] [--packets 1]
  python3 -m modem.pigfsk decode IN.wav [--profile slow] [--json OUT.json]
  python3 -m modem.pigfsk ladder IN.wav PLAN.json [--json OUT.json]   (a pluto_bench relay run)
SPDX-License-Identifier: MIT
"""
import argparse
import json
import sys

import numpy as np

from modem import fec

FS = 8000
M = 16
BITS = 4
PAYLOAD = 30
INFO = PAYLOAD * 8 + 16                     # 256
CODED = 3 * INFO                            # 768
NDATA = CODED // BITS                       # 192
ILV_STEP = 467                              # prime, coprime with 768
COSTAS = (2, 8, 9, 12, 4, 14, 10, 15, 13, 7, 6, 3, 11, 1, 5, 0)    # 3^i mod 17 - 1, i = 1..16
HALF = NDATA // 2
LAYOUT = ("C", "D", "C", "D", "C")
NSYM = 3 * M + NDATA                        # 240
F0 = 600.0
PROFILES = {
    "fast": 320,
    "slow": 640,
    "slower": 1280,
}
DATA_LEVEL = 2500.0 / 3250.0
PL_LEVEL = 750.0 / 3250.0
PL_HZ = 100.0
CALL = "AG7EW"

_GRAY = np.array([i ^ (i >> 1) for i in range(M)])          # symbol value -> tone
_UNGRAY = np.argsort(_GRAY)                                  # tone -> symbol value
_PERM = (np.arange(CODED) * ILV_STEP) % CODED                # coded bit i goes to slot _PERM[i]
_TONE_BITS = np.array([[(_UNGRAY[t] >> (BITS - 1 - b)) & 1 for b in range(BITS)] for t in range(M)])


def sync_positions():
    """symbol index -> ("C", k) or ("D", data index)"""
    out, d = [], 0
    for part in LAYOUT:
        if part == "C":
            out += [("C", k) for k in range(M)]
        else:
            out += [("D", d + k) for k in range(HALF)]
            d += HALF
    return out


POS = sync_positions()
SYNC_IDX = np.array([i for i, (k, _) in enumerate(POS) if k == "C"])
SYNC_TONE = np.array([COSTAS[j] for k, j in POS if k == "C"])
DATA_IDX = np.array([i for i, (k, _) in enumerate(POS) if k == "D"])


def tones(profile):
    n = PROFILES[profile]
    return F0 + np.arange(M) * FS / n


# ---- the packet ----
def crc16(data):
    """CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF) over bytes"""
    c = 0xFFFF
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) if c & 0x8000 else (c << 1)
            c &= 0xFFFF
    return c


def _bits(data):
    return np.unpackbits(np.frombuffer(bytes(data), np.uint8)).astype(np.int8)


def payload_of(text=None, hexs=None):
    """30 bytes: hex, or text padded with spaces (cut at 30)"""
    if hexs is not None:
        b = bytes.fromhex(hexs)
    else:
        b = (text or "").encode("ascii", "replace")
    if len(b) > PAYLOAD:
        raise ValueError(f"payload is {len(b)} bytes, at most {PAYLOAD}")
    return b + b" " * (PAYLOAD - len(b)) if hexs is None else b + bytes(PAYLOAD - len(b))


def symbols(payload):
    """30 bytes -> 240 tone indices"""
    payload = bytes(payload)
    if len(payload) != PAYLOAD:
        raise ValueError(f"payload must be {PAYLOAD} bytes")
    c = crc16(payload)
    info = np.concatenate([_bits(payload), _bits([c >> 8, c & 0xFF])])
    coded = fec.encode(info).reshape(-1)                     # (256, 3) row by row
    slots = np.zeros(CODED, np.int8)
    slots[_PERM] = coded
    vals = slots.reshape(NDATA, BITS) @ (1 << np.arange(BITS - 1, -1, -1))
    data = _GRAY[vals]
    out = np.zeros(NSYM, int)
    out[SYNC_IDX] = SYNC_TONE
    out[DATA_IDX] = data
    return out


def fsk_audio(syms, profile, fs=FS):
    """tone indices -> phase-continuous audio, amplitude 1"""
    n = PROFILES[profile] * fs // FS
    f = np.repeat(tones(profile)[np.asarray(syms)], n)
    return np.sin(2 * np.pi * np.cumsum(f) / fs)


def transmission(payloads, profile="slow", fs=FS, pl=True, ident=True, lead_s=1.0, gap_s=0.5):
    """the on-air audio (full scale 1): PL lead, MCW ID, the packets, MCW ID, all over PL 100.
    -> (audio, [(start_s, end_s) of each packet])"""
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
        a = fsk_audio(symbols(p), profile, fs)
        spans.append((t, t + len(a) / fs))
        add(a)
    add(np.zeros(int(gap_s * fs)))
    if ident:
        add(k6.cw(CALL, fs, wpm=20, tone=800.0, level=1.0))
    add(np.zeros(int(0.3 * fs)))
    x = np.concatenate(parts) * (DATA_LEVEL if pl else 1.0)
    if pl:
        x = x + PL_LEVEL * np.sin(2 * np.pi * PL_HZ * np.arange(len(x)) / fs)
    return x, spans


# ---- the receiver ----
def tone_grid(x, profile, hop, fs=FS):
    """energy of each tone over one symbol starting every hop samples: (starts, 16)"""
    n = PROFILES[profile] * fs // FS
    x = np.asarray(x, float)
    t = np.arange(len(x)) / fs
    f = tones(profile)
    nst = (len(x) - n) // hop + 1
    if nst <= 0:
        return np.zeros((0, M))
    e = np.empty((nst, M))
    for k in range(M):
        z = np.concatenate([[0], np.cumsum(x * np.exp(-2j * np.pi * f[k] * t))])
        s = z[n + hop * np.arange(nst)] - z[hop * np.arange(nst)]
        e[:, k] = np.abs(s) ** 2
    return e


def _bandpass(x, profile, fs=FS):
    from scipy import signal as sps
    f = tones(profile)
    lo, hi = f[0] - 60, f[-1] + 60
    sos = sps.butter(4, [lo, hi], btype="band", fs=fs, output="sos")
    return sps.sosfiltfilt(sos, np.asarray(x, float))


def sync_scores(e, steps):
    """steps = samples a symbol / hop. -> score per start: the Costas tones' share of each sync
    symbol's energy, summed (16/16 ideal, 3 at random)"""
    nst = len(e) - (NSYM - 1) * steps
    if nst <= 0:
        return np.zeros(0)
    tot = e.sum(axis=1) + 1e-30
    sc = np.zeros(nst)
    for i, tone in zip(SYNC_IDX, SYNC_TONE):
        r = e[i * steps:i * steps + nst, tone] / tot[i * steps:i * steps + nst]
        sc += r
    return sc / len(SYNC_IDX)


def llrs(es, snr):
    """data energies normalised to the noise (192, 16) -> (768,) coded-bit LLRs, + = 0"""
    from scipy.special import i0e
    a = 2.0 * np.sqrt(np.maximum(snr, 1e-3) * np.maximum(es, 0.0))
    m = np.log(i0e(a)) + a                                   # log I0(a)
    out = np.empty((NDATA, BITS))
    for b in range(BITS):
        one = _TONE_BITS[:, b] == 1
        m1 = m[:, one]
        m0 = m[:, ~one]
        out[:, b] = np.logaddexp.reduce(m0, axis=1) - np.logaddexp.reduce(m1, axis=1)
    slots = out.reshape(-1)
    return slots[_PERM]                                      # back to coded order


def decode_at(x, start, profile, fs=FS):
    """one candidate: the packet's first sample -> dict (ok, payload, snr, ...)"""
    n = PROFILES[profile] * fs // FS
    seg = np.asarray(x[start:start + NSYM * n], float)
    if len(seg) < NSYM * n:
        return None
    t = np.arange(n) / fs
    f = tones(profile)
    basis = np.exp(-2j * np.pi * np.outer(f, t))             # (16, n)
    e = np.abs(seg.reshape(NSYM, n) @ basis.T) ** 2          # (240, 16)
    # each tone's own noise: its median over the data symbols (a tone is on 1/16 of them)
    d = e[DATA_IDX]
    noise = np.median(d, axis=0) / np.log(2.0) + 1e-30
    en = e / noise
    s = en[SYNC_IDX, SYNC_TONE]
    snr = float(max(np.mean(s) - 1.0, 0.05))                # Es/N0 per symbol, from the sync tones
    llr = llrs(en[DATA_IDX], snr).reshape(INFO, 3)
    info = fec.decode(llr)
    pay = np.packbits(info[:PAYLOAD * 8]).tobytes()
    crc = int(np.packbits(info[PAYLOAD * 8:]).view(">u2")[0])
    ok = crc == crc16(pay)
    # raw symbol errors against the re-encoded packet (a channel quality figure)
    ser = None
    if ok:
        ref = symbols(pay)
        ser = float(np.mean(np.argmax(e, axis=1) != ref))
    return {"ok": ok, "payload": pay, "snr_db": 10 * np.log10(snr), "ser": ser,
            "sync": float(np.mean(e[SYNC_IDX, SYNC_TONE] / (e[SYNC_IDX].sum(axis=1) + 1e-30)))}


def decode(x, profile="slow", fs=FS, max_cands=12, min_score=0.09):
    """audio (any level) at fs -> list of packets found (dicts with start_s, payload, ...)"""
    if fs != FS:
        from scipy import signal as sps
        g = np.gcd(int(fs), FS)
        x = sps.resample_poly(np.asarray(x, float), FS // g, int(fs) // g)
    x = _bandpass(x, profile)
    n = PROFILES[profile]
    hop = n // 8
    e = tone_grid(x, profile, hop)
    sc = sync_scores(e, n // hop)
    if not len(sc):
        return []
    found, tried = [], []
    order = np.argsort(sc)[::-1]
    for j in order:
        if len(tried) >= max_cands or sc[j] < min_score:
            break
        if any(abs(j - k) < 8 * 4 for k in tried):            # within 4 symbols of a tried one
            continue
        tried.append(j)
        best = None
        for off in range(-hop, hop + 1, max(1, hop // 4)):  # refine to 1/32 symbol
            st = j * hop + off
            if st < 0:
                continue
            r = decode_at(x, st, profile)
            if r is None:
                continue
            if r["ok"]:
                best = (st, r)
                break
            if best is None or r["sync"] > best[1]["sync"]:
                best = (st, r)
        if best and best[1]["ok"]:
            st, r = best
            if not any(abs(st - f["start"]) < n * 8 for f in found):
                r.update(start=st, start_s=st / FS, score=float(sc[j]))
                found.append(r)
    found.sort(key=lambda r: r["start"])
    return found


def report(found):
    return [{"start_s": round(r["start_s"], 3), "payload_hex": r["payload"].hex(),
             "payload": r["payload"].decode("ascii", "replace"), "snr_db": round(r["snr_db"], 1),
             "ser": None if r["ser"] is None else round(r["ser"], 3), "sync": round(r["sync"], 3)}
            for r in found]


def read_wav(path):
    import soundfile as sf
    x, fs = sf.read(path, always_2d=True)
    return x[:, 0], fs


def write_wav(path, x, fs=FS):
    import soundfile as sf
    peak = max(1.0, float(np.max(np.abs(x))))
    sf.write(path, (x / peak).astype(np.float32), fs, subtype="PCM_16")


def test_payload(i=0, profile="slow"):
    """the bench's self-labelled payload: our call, the profile and a counter (30 bytes)"""
    return payload_of(f"{CALL} PIG {profile[:6]:<6} {i:04d} TEST")


def main(argv=None):
    ap = argparse.ArgumentParser(prog="modem.pigfsk", description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("wav", help="a transmission as a WAV (8 kHz, full scale = the deviation you send at)")
    w.add_argument("out")
    w.add_argument("--profile", default="slow", choices=sorted(PROFILES))
    w.add_argument("--text")
    w.add_argument("--hex")
    w.add_argument("--packets", type=int, default=1)
    w.add_argument("--no-pl", action="store_true")
    w.add_argument("--json", help="the packets' times and payloads")
    d = sub.add_parser("decode", help="find packets in a WAV")
    d.add_argument("wav")
    d.add_argument("--profile", default="slow", choices=sorted(PROFILES))
    d.add_argument("--json")
    a = ap.parse_args(argv)
    if a.cmd == "wav":
        if a.text or a.hex:
            pays = [payload_of(a.text, a.hex)] * a.packets
        else:
            pays = [test_payload(i, a.profile) for i in range(a.packets)]
        x, spans = transmission(pays, a.profile, pl=not a.no_pl)
        write_wav(a.out, x)
        meta = {"profile": a.profile, "fs": FS, "seconds": len(x) / FS, "packets": [
            {"start_s": s0, "end_s": s1, "payload_hex": p.hex()} for (s0, s1), p in zip(spans, pays)]}
        if a.json:
            with open(a.json, "w") as f:
                json.dump(meta, f, indent=1)
        print(f"{a.out}: {len(x) / FS:.1f} s, {len(pays)} packet(s) of {NSYM} symbols at "
              f"{FS / PROFILES[a.profile]:g} baud ({NSYM * PROFILES[a.profile] / FS:.1f} s each)")
    elif a.cmd == "decode":
        x, fs = read_wav(a.wav)
        rep = report(decode(x, a.profile, fs))
        for r in rep:
            print(f"{r['start_s']:8.2f} s  snr {r['snr_db']:5.1f} dB  ser {r['ser']}  {r['payload']!r}")
        print(f"{len(rep)} packet(s)")
        if a.json:
            with open(a.json, "w") as f:
                json.dump(rep, f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
