#!/usr/bin/env python3
"""The ADALM-Pluto on the hamlet bench: the standard instrument for 2 m and 70 cm HT tests (Jeff,
2026-11-16), so the IC-7100 stays free for other work. A flat FM transmitter (no audio path: no
pre-emphasis, no low cut, no 3 kHz top) and a flat receiver, driven through libiio's command-line
tools (iio_attr, iio_writedev, iio_readdev; libiio 0.26 on hamlet): numpy and scipy only.
docs/pluto-bench.md has the bench notes.

  python3 tools/pluto_bench.py info                 the Pluto's state, range and stored calibration
  python3 tools/pluto_bench.py quiet                TX LO down, DDS test tones off (the Pluto boots
                                                    with tones keyed at 2.45 GHz: run after a replug),
                                                    RX LO parked at 2.4 GHz (it leaks out of the RX port)
  python3 tools/pluto_bench.py send WAV             any audio as FM on 440.850 (or --hz in 430-450),
         [--hz F] [--dev 3000] [--gain -60]         full scale = --dev Hz peak, AG7EW in MCW first
         [--preemph] [--rf-off]                     and last; --preemph for voice (750 us)
         [--peak HZ]                                or the wav's own peak = HZ (before --preemph):
                                                    modem.k6 wavs are half scale, so --dev 3700
                                                    gives them only ~1850 Hz; --peak 3000 = what
                                                    k6_upload sends (PLUTO_PEAK_HZ)
  python3 tools/pluto_bench.py steps WAV            the same audio at each TX gain in turn (a
         --gains -70,-73,... [--preemph] [--out J]  sensitivity ladder; times to J for a report)
  python3 tools/pluto_bench.py cue WAV [--hz F]     wait for one burst on --listen-hz (a K6 module's
         [--listen-hz F] [--wait-s 900]             CW ID: its over-the-air "ready" call), then send
         [--delay-s 1] [--min-s S] [--max-s S]      WAV as send does (tools/pluto_parrot.py cue);
         [--min-peak P] [send's options]            --min-s 3.5 --min-peak 30: only a K6 call
  python3 tools/pluto_bench.py relay WAV           the WAV at each total TX gain in turn on --hz (70 cm),
         --gains -60,-80,-100 --rx-hz F            each its own send with the ID, while the Pluto's own RX
         [--decode pigfsk:slow] [--out N.json]      hears --rx-hz (a cross-band repeater's output): per send
         [--rx-gain 20] [--dev 3250]                a discriminator WAV beside N.json (stays on hamlet), the
                                                    repeater's carrier share and what decoded (modem/pigfsk.py);
                                                    gains under -89.75 dB go digital, the signal 250 kHz off the LO
  python3 tools/pluto_bench.py pigcap --hz F       the 16-FSK (modem/pigfsk.py) into the K6's own receiver: once
         --follow LOG [--gain -76] [--out P]        chirpcap (-D CAP_HZ=F -D SLOTS=39) says "chirp ready", the cue ID,
         [--profile fast] [--rounds 3]              then a burst a slot at 0 to -44 dB under --gain and silent slots;
                                                    --out: the K6's lines in parts and the report (Es/N0, symbol
                                                    errors, the K6's RSSI a step) in P.json
  python3 tools/pluto_bench.py rx OUT [--hz F]      capture, TX down: OUT.cf32 = complex64 at 240 kHz
         [--seconds 10] [--gain 30]                 (beside it OUT.cf32.json: frequency, rate, xo),
                                                    OUT.wav = the FM discriminator, flat, 48 kHz,
                                                    5 kHz deviation = full scale
  python3 tools/pluto_bench.py measure CAP.cf32     carrier offset (Hz, ppm), peak deviation, level
  python3 tools/pluto_bench.py cal CAP.cf32         from a capture of a carrier on a known frequency
         [--ref-hz F] [--save]                      (the IC-7100's CW ID: its TCXO): the Pluto's
                                                    crystal (xo_correction); --save stores it and
                                                    every later command applies it
  python3 tools/pluto_bench.py fsk24 [--rounds N]   fsk24 run 3 (docs/k6-fsk24.md)
  python3 tools/pluto_bench.py fsk24 --sweep        the sensitivity sweep for fsk24rx_sweep: timed
         --follow LOG --gain -70                    from the K6 logger's "fsk24 start" line, 0 to
                                                    -44 dB in 4 dB steps (digital), the signal
                                                    250 kHz above the LO (its leak off channel)
  python3 tools/pluto_bench.py tnc                  the Pluto as a radio of the K6 and Mini's data
         --kiss-port P --cmd-port Q [--hz F]        link and the KISS modem on TCP that Ragtime wants
         [--gain -30] [--minutes 10]                (tools/pluto_minilink.py, tools/bench_tnc.py):
         [--leave-after S] [--out F.json]           the far end of a link through a Mini
  python3 tools/pluto_bench.py cw TEXT [--wpm 20]   a keyed carrier (real CW, not MCW): TEXT once at each
         [--levels 0,-20] [--follow LOG]            of --levels dB under --gain, for a BFO receiver
         [--hz F] [--gain -60]                      (c/k6/mod/morsecw.c, SURF's CW mode); TEXT must
                                                    carry AG7EW; the signal 250 kHz above the LO, so
                                                    the LO's leak is no carrier between the marks;
                                                    --follow: once LOG says "say morse"
  python3 tools/pluto_bench.py sotto BIN OUTDIR    SOTTO TRX's listener on the Pluto's own ARM
         [--hz 440850000] [--seconds 600]           (tools/pluto_sotto/): a WAV and a line a talk;
         [--gain 30] [--play]                       receive only (docs/pluto-sotto.md)
  python3 tools/pluto_bench.py adv [--name AG7EW]  Bluetooth LE style advertising packets (1 Mb/s GFSK)
         [--hz F] [--seconds 60] [--gain -60]       named NAME (it must carry AG7EW), whitened for
         [--channels 37,38,39] [--gap-ms 10]        each of --channels in turn, all on --hz: for a
                                                    Bluetooth receiver moved off its channels
                                                    (radios/uv5rmini/mod/btrx.c); MCW ID first and last
  python3 tools/pluto_bench.py fstv --hz F         fast-scan TV (tools/pluto_fstv.py): the test card (or
         [--mode am|vsb|nbfm] [--seconds 60]        --motion, or a clip's frames --video CLIP.npz with
         [--gain G] [--motion] [--video CLIP.npz]   AG7EW burnt in), 262-line fields at 4 MS/s, +-1.25 MHz;
         [--check S] [--out PREFIX]                 13 cm only, under an OK (bench_jeff_ok.py); MCW ID
                                                    first and last; --check: the Pluto's own RX reads
                                                    S s back (tools/pluto_pluto_fstv_rx.py), PREFIX.png/.json
  python3 tools/pluto_bench.py chirp [--lin]        chirp1 for c/k6/mod/chirpcap.c: once the K6
         --follow LOG [--gain -70] [--out P]        logger's file says "chirp ready", the cue ID,
                                                    then chirp packets 0 to -40 dB below --gain
                                                    and silent slots, on the module's grid (the
                                                    IF as fsk24 --sweep; docs/k6-chirp.md); --out:
                                                    then the K6's lines in parts and the report
  python3 tools/pluto_bench.py ft8                  the FT8 sweep for c/k6/mod/ft8sweep.c: once the
         --follow LOG [--gain -48] [--out P]        K6 says "ft8wf gain", three check tones (where
                                                    the Pluto lands in its window), then 60
                                                    self-labelled FT8 frames, USB and FM, in three
                                                    transmissions at --gain, -20 and -40 dB, each
                                                    0 to -16 dB in its samples (modem/ft8sweep.py)

Receive works anywhere the Pluto tunes (this one is an ad9364: 70 MHz to 6 GHz). Transmit keeps
the project's bench rules: only 430.010-449.990 MHz (440.850, the K6 bench frequency, by default;
anything outside 70 cm needs Jeff's OK and a change here), at most gain -30 dB (-60, the default,
is about -55 dBm into the antenna), only under the bench's PTT lock and owner check
(tools/k6_bench.py), AG7EW in MCW (800 Hz at 2.5 kHz deviation) before and after every
transmission, and the TX LO powered down before the stream starts and after it ends (and on any
error), so there is never a bare carrier outside a transmission. --rf-off streams with the TX LO
left down: a rehearsal that checks USB keeps up, no RF at all.

The Pluto's crystal is +-25 ppm (+-11 kHz at 440 MHz). cal sets the AD9361's xo_correction, which
moves TX and RX together; the stored value lives in $BLOWFANG_WORK/state/pluto-cal.json.
SPDX-License-Identifier: MIT
"""
import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))

# ip: (the Pluto's USB network link), not usb:: over usb: iio_writedev claims the USB interface
# and the iio_attr that powers the TX LO up and down can't open a second context (11-16 run 3)
URI = os.environ.get("PLUTO_URI", "ip:192.168.2.1")
HZ = 440_850_000
TX_LO_MIN, TX_LO_MAX = 430_010_000, 449_990_000     # the bench authorization: 70 cm only
OFFSET_MAX = 20_000
IF_MAX = 500_000            # the sweep's IF: the signal this far from the LO at most
SWEEP_IF = 250_000          # fsk24 --sweep: LO leak and image 250 and 500 kHz below the channel
GAIN_MAX = -30.0
GAIN_MIN = -89.75
JEFF_OK = None              # --jeff-ok JOB: the runner's job whose entry in bench_jeff_ok.py may apply
RATE = 2_400_000            # above 2.083 MS/s: no FIR needed in the AD9361
FS_TRACK = 48_000
IQ_FS_SAVE = 240_000
WAV_FULL_DEV = 5000.0       # rx OUT.wav: this deviation = full scale
AMP = 0.5 * 32767           # the DAC takes the top 12 of 16 bits; half scale
WIDE_BW = 2_000_000          # RX analog filter for several channels (rx --channels, chan)
CHUNK = 1 << 17             # samples a buffer (about 55 ms at 2.4 MS/s)
TX_DEV = "cf-ad9361-dds-core-lpc"
RX_DEV = "cf-ad9361-lpc"
PHY = "ad9361-phy"
ID_TEXT = "AG7EW"
ID_DEV = 2500.0
XO_NOMINAL = 40_000_000


# ---- libiio's command-line tools ----
def _iio(args, uri=None, check=True):
    cmd = ["iio_attr", "-u", uri or URI] + [str(a) for a in args]
    r = subprocess.run(cmd, capture_output=True, text=True)
    if check and r.returncode:
        raise SystemExit(f"{' '.join(cmd)}: {r.stderr.strip() or r.returncode}")
    return r.stdout


def parse_value(out):
    """iio_attr's read line (libiio 0.26 prints nothing for a read under -q) -> the value"""
    m = re.findall(r"value '([^']*)'", out)
    return m[-1] if m else out.strip()


def get(where, *path, uri=None):
    """where: "in"/"out" (a channel attribute: path = dev, channel, attr) or "dev" (dev, attr)"""
    flag = {"in": ["-c", "-i"], "out": ["-c", "-o"], "dev": ["-d"]}[where]
    return parse_value(_iio(flag + list(path), uri=uri, check=False))


def put(where, *path_value, uri=None, check=True):
    """write with -q; -i or -o always given, so a write never lands on both directions' channel
    of the same name (voltage0 is RX and TX on ad9361-phy)"""
    flag = {"in": ["-c", "-i"], "out": ["-c", "-o"], "dev": ["-d"]}[where]
    _iio(["-q"] + flag + list(path_value), uri=uri, check=check)


# ---- the stored calibration ----
def cal_path():
    import k6_bench as kb
    return os.path.join(kb.work(), "state", "pluto-cal.json")


def load_cal():
    try:
        with open(cal_path()) as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def xo_from(offset_hz, ref_hz, xo_used):
    """a carrier on ref_hz read offset_hz high with the AD9361 told its crystal is xo_used: the
    real LO was offset_hz low, so the crystal is slow by offset_hz / ref_hz -> the corrected xo"""
    return int(round(xo_used * (1.0 - offset_hz / ref_hz)))


def tx_power(on, uri=None):
    """the TX LO on (0) or powered down (1): no RF at all while it is down"""
    put("out", PHY, "altvoltage1", "powerdown", 0 if on else 1, uri=uri)


RX_PARK_HZ = 2_400_000_000   # the RX LO leaks out of the RX port: park it far from the bands under test


def park_rx(uri=None):
    put("out", PHY, "altvoltage0", "frequency", RX_PARK_HZ, uri=uri, check=False)


def quiet(uri=None):
    tx_power(False, uri)
    park_rx(uri)
    for ch in ("altvoltage0", "altvoltage1", "altvoltage2", "altvoltage3"):
        put("out", TX_DEV, ch, "raw", 0, uri=uri, check=False)   # the DDS test tones off


def setup(rate=RATE, tx_hz=None, rx_hz=None, gain=None, rx_gain=None, uri=None, rx_bw=200000, tx_bw=200000):
    """rx_bw: the RX analog filter, Hz (200 kHz for one channel; rx --channels and chan open it to
    WIDE_BW so channels 750 kHz off the LO are not cut); tx_bw: the TX's (adv opens it: its
    packets are +-250 kHz at 1 Mb/s, about a MHz wide)"""
    quiet(uri)
    c = load_cal()
    if c:
        put("dev", PHY, "xo_correction", int(c["xo"]), uri=uri)
    put("out", PHY, "voltage0", "sampling_frequency", int(rate), uri=uri)
    put("out", PHY, "voltage0", "rf_bandwidth", int(tx_bw), uri=uri)
    put("in", PHY, "voltage0", "rf_bandwidth", int(rx_bw), uri=uri)
    if tx_hz is not None:
        put("out", PHY, "altvoltage1", "frequency", int(tx_hz), uri=uri)
        put("out", PHY, "voltage0", "hardwaregain", f"{gain:.2f}", uri=uri)
    if rx_hz is not None:
        put("out", PHY, "altvoltage0", "frequency", int(rx_hz), uri=uri)   # RX_LO is an output channel
        put("in", PHY, "voltage0", "gain_control_mode", "manual", uri=uri)
        put("in", PHY, "voltage0", "hardwaregain", int(rx_gain if rx_gain is not None else 30), uri=uri)


def check_tx(hz, offset, gain, if_hz=0):
    """-> the TX LO. if_hz: the signal sent that far above the LO (digitally), so the LO's leak
    and the IQ image (the LO minus if_hz) sit off the channel; all three stay in the band"""
    if abs(offset) > OFFSET_MAX:
        raise SystemExit(f"refusing: offset {offset} Hz is more than {OFFSET_MAX}")
    if abs(if_hz) > IF_MAX:
        raise SystemExit(f"refusing: IF {if_hz} Hz is more than {IF_MAX}")
    lo = hz - offset - if_hz
    image = lo - if_hz
    if not all(TX_LO_MIN <= f <= TX_LO_MAX for f in (hz, lo, image)):
        import bench_jeff_ok as jo       # one job's OK'd frequency outside 70 cm (--jeff-ok JOB)
        ch = jo.channel(hz, jo.CHANNEL_SPAN_HZ)
        if ch is not None:                # a standing channel (any job): the signal and gain inside it
            ok = jo.allows(None, hz, gain, span_hz=jo.CHANNEL_SPAN_HZ) and \
                all(abs(f - ch["hz"]) <= jo.SPAN_HZ for f in (lo, image))
            why = f"the standing channel {ch['hz']} Hz: {ch['why']}"
        else:
            ok = bool(JEFF_OK) and jo.allows(JEFF_OK, hz, gain) and \
                all(jo.allows(JEFF_OK, f, span_hz=jo.SPAN_HZ) for f in (lo, image))
            why = f"job {JEFF_OK}: {jo.entry(JEFF_OK)['why']}" if ok else ""
        if not ok:
            raise SystemExit(f"refusing: transmit only in {TX_LO_MIN}..{TX_LO_MAX} Hz (asked {hz}, LO {lo},"
                             f" image {image}); outside 70 cm needs Jeff's OK (tools/bench_jeff_ok.py)")
        print(f"outside 70 cm under Jeff's OK, {why}", flush=True)
    top = GAIN_MAX
    if not all(TX_LO_MIN <= f <= TX_LO_MAX for f in (hz, lo, image)):
        import bench_jeff_ok as jo       # an OK outside 70 cm may name a higher gain for its job,
        if JEFF_OK:                      # and a standing channel has its own
            top = jo.gain_cap(JEFF_OK, GAIN_MAX)
        if hasattr(jo, "channel_gain_cap"):
            top = max(top, jo.channel_gain_cap(hz, GAIN_MAX))
    if not (GAIN_MIN <= gain <= top):
        raise SystemExit(f"refusing: gain {gain} dB outside {GAIN_MIN}..{top}")
    return lo


# ---- what goes on air ----
def id_track(fs=FS_TRACK, text=ID_TEXT):
    from modem import k6
    a = k6.cw(text, fs, wpm=20, tone=800.0, level=1.0)
    return np.concatenate([np.zeros(int(0.2 * fs)), a * ID_DEV, np.zeros(int(0.2 * fs))])


def audio_track(x, fs, dev, preemph=False):
    """audio (full scale +-1) -> instantaneous frequency in Hz at FS_TRACK, +-dev at full scale.
    preemph: 750 us (6 dB an octave from 212 Hz), shelved at 3 kHz, the level kept at 1 kHz"""
    from scipy import signal as sps
    x = np.asarray(x, float)
    if fs != FS_TRACK:
        g = np.gcd(int(fs), FS_TRACK)
        x = sps.resample_poly(x, FS_TRACK // g, int(fs) // g)
    if preemph:
        w1, w2 = 1.0 / 750e-6, 2 * np.pi * 3000.0
        b, a = sps.bilinear([1.0 / w1, 1.0], [1.0 / w2, 1.0], FS_TRACK)
        _, h = sps.freqz(b, a, [1000.0], fs=FS_TRACK)
        x = sps.lfilter(b, a, x) / abs(h[0])
    return np.clip(x, -1.0, 1.0) * dev


def full_scale_dev(x, dev, peak=None):
    """the deviation (Hz) for full scale: --dev as given, or with --peak the one that puts the
    wav's own peak there (modem.k6 audio is 0.5 level: --dev 3700 sent F/1800 test packets at
    ~1850 Hz, under the 3000 Hz an upload uses, and the K6 dropped bits or never synced,
    2026-11-17, docs/k6-fsk24.md)"""
    if peak is None:
        return dev
    m = float(np.max(np.abs(np.asarray(x, float)))) if len(x) else 0.0
    if m <= 0:
        raise SystemExit("--peak: the wav is silent")
    return peak / m


def iq_chunks(track, fs_track=FS_TRACK, rate=RATE, chunk=CHUNK, level=None, if_hz=0.0):
    """instantaneous frequency (Hz at fs_track) -> int16 interleaved IQ bytes, chunk by chunk,
    phase continuous (the track interpolated linearly to rate). level: the amplitude (1 = AMP)
    a track sample, held; if_hz: added to the frequency (the signal that far above the LO)"""
    n_out = int(len(track) * rate / fs_track)
    t_src = np.arange(len(track)) / fs_track
    phase = 0.0
    for a in range(0, n_out, chunk):
        b = min(n_out, a + chunk)
        f = np.interp(np.arange(a, b) / rate, t_src, track) + if_hz
        ph = phase + 2 * np.pi * np.cumsum(f) / rate
        phase = float(ph[-1] % (2 * np.pi))
        amp = AMP
        if level is not None:
            amp = AMP * np.asarray(level)[np.minimum((np.arange(a, b) * fs_track) // rate, len(level) - 1)]
        iq = np.empty(2 * (b - a), np.int16)
        iq[0::2] = np.round(amp * np.cos(ph))
        iq[1::2] = np.round(amp * np.sin(ph))
        yield iq.tobytes()


def stream(track, rate=RATE, uri=None, rf=True, what="pluto", level=None, if_hz=0.0, hz=None, chunks=None, secs=None):
    """the track through iio_writedev, under the bench's PTT lock and owner check; the TX LO up
    only while it plays. The caller has put the ID in the track; hz is the signal's frequency for
    the owner check (None: unknown, refused while anyone else holds any claim). chunks: the IQ
    bytes ready made (int16 interleaved at rate, the ID in them), secs their length in seconds.
    -> (seconds of signal, took)"""
    import k6_bench as kb
    if chunks is None:
        secs = len(track) / FS_TRACK
    if (uri or URI).startswith("usb:"):
        raise SystemExit("refusing to stream over usb: (iio_writedev holds the interface, so the TX LO"
                         " could not be powered down from here): use ip:192.168.2.1")
    kb.check_owner(hz=hz)
    with kb.ptt_lock(), kb.unkey_on_signal():     # a SIGTERM still powers the TX LO down
        cmd = ["iio_writedev", "-u", uri or URI, "-b", str(CHUNK), TX_DEV, "voltage0", "voltage1"]
        p = subprocess.Popen(cmd, stdin=subprocess.PIPE)
        t0 = time.time()
        try:
            gen = chunks if chunks is not None else iq_chunks(track, rate=rate, level=level, if_hz=if_hz)
            p.stdin.write(next(gen))          # first buffer queued before RF comes up
            if rf:
                tx_power(True, uri)
            for buf in gen:
                p.stdin.write(buf)
            p.stdin.close()
            p.wait(timeout=10)
        finally:
            tx_power(False, uri)
            if p.poll() is None:
                p.kill()
            t1 = time.time()
            if rf:
                # its own MCW ID first and last: logged, but kept out of the IC-7100 keeper's state
                kb.note_self_ided(t0, t1, f"{what} (Pluto IQ, {secs:.1f} s)", ID_TEXT)
    return secs, t1 - t0


def send(track, hz, offset, gain, rate, uri, rf, what, level=None):
    """ID + track + ID on hz, with the bench checks; prints the start and end in UTC. level: the
    track's amplitude, 0..1 a sample (send --ssb), the IDs at full amplitude"""
    lo = check_tx(hz, offset, gain)
    ident = id_track()
    full = np.concatenate([ident, track, ident])
    if level is not None:
        level = np.concatenate([np.ones(len(ident)), np.asarray(level, float), np.ones(len(ident))])
    import k6_bench as kb
    with kb.ptt_lock():                     # set-up too: no retuning under another Pluto user's stream
        setup(rate, tx_hz=lo, gain=gain, uri=uri)
        print(f"{what}: {len(full) / FS_TRACK:.1f} s on {hz} Hz (LO {lo}), gain {gain} dB, rate {rate}, "
              f"{'RF OFF (rehearsal)' if not rf else 'RF on'}")
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
        secs, took = stream(full, rate, uri, rf=rf, what=what, hz=hz, level=level)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, gaps on air'})")


# ---- receive and measure ----
class Decimator:
    """int16 IQ at rate -> complex64 at rate / q, chunk by chunk (a 100 kHz low-pass first)"""

    def __init__(self, rate, q):
        from scipy import signal as sps
        self.sps, self.q, self.k = sps, q, 0
        self.h = sps.firwin(161, 100e3, fs=rate)
        self.zi = np.zeros(len(self.h) - 1, complex)

    def __call__(self, raw):
        x = np.frombuffer(raw, np.int16).astype(np.float32)
        iq = (x[0::2] + 1j * x[1::2]) / 2048.0
        y, self.zi = self.sps.lfilter(self.h, 1.0, iq, zi=self.zi)
        out = y[(-self.k) % self.q::self.q]
        self.k = (self.k + len(iq)) % self.q
        return out.astype(np.complex64)


def ram_file(size, where="/dev/shm"):
    """an open file in RAM (its name already gone) when size bytes fit there twice over, or None"""
    try:
        v = os.statvfs(where)
        if v.f_bavail * v.f_frsize < 2 * size:
            return None
        return tempfile.TemporaryFile(dir=where)
    except OSError:
        return None


def capture(seconds, hz=HZ, gain=30, uri=None, rate=RATE, sink=None, raw=False, rx_bw=200000):
    """-> complex64 at IQ_FS_SAVE, the meta dict; with sink, each part goes to sink(part) instead
    and nothing is kept (y is then empty): long captures without holding the IQ in memory.
    raw=True hands the sink the int16 IQ at rate as read, not decimated (rx --channels)"""
    import k6_bench as kb
    del kb                                  # imported for its error if the tools dir is missing
    setup(rate, rx_hz=hz, rx_gain=gain, uri=uri, rx_bw=rx_bw)
    xo = get("dev", PHY, "xo_correction", uri=uri)
    n = int(seconds * rate)
    cmd = ["iio_readdev", "-u", uri or URI, "-b", str(CHUNK), "-s", str(n), RX_DEV, "voltage0", "voltage1"]
    # kept whole, the samples go straight to RAM and are filtered after: with hamlet's CPUs busy the
    # filter fell behind the Pluto and samples were lost (60 s took 83: 2026-12-24)
    ram = ram_file(4 * n) if sink is None else None
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=ram or subprocess.PIPE, stderr=subprocess.PIPE)
    dec, parts, took = Decimator(rate, rate // IQ_FS_SAVE), [], None
    try:
        if ram:
            p.wait()
            took = time.time() - t0
            ram.seek(0)
        src = ram or p.stdout
        while True:
            chunk = src.read(4 * CHUNK)
            if not chunk:
                break
            if raw:
                sink(chunk[: len(chunk) // 4 * 4])
                parts.append(np.zeros(0, np.complex64))
                continue
            part = dec(chunk[: len(chunk) // 4 * 4])
            if sink is None:
                parts.append(part)
            else:
                sink(part)
                parts.append(part[:0])
        took = took or time.time() - t0
        err = p.stderr.read().decode(errors="replace").strip()
    finally:
        if p.poll() is None:
            p.kill()
        park_rx(uri)                        # its LO sat on the K6's channel after a capture (11-16)
        if ram:
            ram.close()
    if p.wait() or not parts:
        raise SystemExit(f"iio_readdev failed: {err or p.returncode}"
                         + (" (stuck RX buffer: unplug and replug the Pluto)" if "busy" in err else ""))
    y = np.concatenate(parts)
    meta = {"hz": int(hz), "fs": IQ_FS_SAVE, "rate": int(rate), "gain": gain,
            "xo": int(float(xo)) if xo.replace(".", "", 1).isdigit() else None,
            "t0": t0, "utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0)),
            "took_s": round(took, 2)}
    return y, meta


def kept_up(took, secs):
    """a capture's line: samples lost when it took longer than its length (60 s took 83: 2026-12-24)"""
    return "kept up" if took < secs * 1.02 + 2.0 else f"SLOW: {took:.0f} s for {secs:.0f} s, samples were lost"


def measure(iq, fs=IQ_FS_SAVE):
    """-> dict: carrier offset Hz (the mean of the discriminator where the signal is 20 dB over
    the capture's floor), peak deviation (99.5th percentile about it), the share of the capture
    with a signal, and its level and the floor in dBFS"""
    from scipy import signal as sps
    h = sps.firwin(255, 8000, fs=fs)
    x = sps.lfilter(h, 1.0, iq)
    p = np.abs(x) ** 2
    floor = max(float(np.percentile(p, 10)), 1e-20)
    on = p > 100 * floor
    out = {"share": float(np.mean(on)), "floor_dbfs": 10 * np.log10(floor),
           "offset": None, "dev": None, "level_dbfs": None}
    d = np.angle(x[1:] * np.conj(x[:-1])) * fs / (2 * np.pi)
    d = d[on[1:]]
    if len(d) < fs * 0.2:
        return out
    c = float(np.mean(d))
    out.update(offset=c, dev=float(np.percentile(np.abs(d - c), 99.5)),
               level_dbfs=10 * np.log10(float(np.mean(p[on]))))
    return out


def offset_of(iq, fs=IQ_FS_SAVE):
    m = measure(iq, fs)
    return m["offset"], m["dev"], m["share"]


def read_cap(path):
    iq = np.fromfile(path, np.complex64)
    try:
        with open(path + ".json") as f:
            meta = json.load(f)
    except (OSError, ValueError):
        meta = {"hz": HZ, "fs": IQ_FS_SAVE, "xo": None}
    return iq, meta


# ---- commands ----
def cmd_info(a):
    rows = [("out", PHY, "altvoltage1", "frequency"), ("out", PHY, "altvoltage1", "powerdown"),
            ("out", PHY, "altvoltage1", "frequency_available"),
            ("out", PHY, "voltage0", "sampling_frequency"), ("out", PHY, "voltage0", "hardwaregain"),
            ("out", PHY, "altvoltage0", "frequency"), ("in", PHY, "voltage0", "gain_control_mode"),
            ("in", PHY, "voltage0", "hardwaregain"), ("dev", PHY, "xo_correction")]
    rows += [("out", TX_DEV, f"altvoltage{i}", "raw") for i in range(4)]
    for r in rows:
        print(" ".join(r[1:]), "=", get(r[0], *r[1:], uri=a.uri))
    print("stored calibration:", load_cal() or "none (see cal)")


def cmd_quiet(a):
    quiet(a.uri)
    print("TX LO powerdown =", get("out", PHY, "altvoltage1", "powerdown", uri=a.uri))


def wav_track(a):
    """the wav a.wav as an FM track (a.dev, a.peak, a.preemph), its scaling printed"""
    from scipy.io import wavfile
    fs, x = wavfile.read(a.wav)
    x = np.asarray(x, float)
    if x.ndim > 1:
        x = x[:, 0]
    if np.issubdtype(np.asarray(x).dtype, np.floating) and np.max(np.abs(x)) > 1.5:
        x = x / 32768.0                     # integer PCM read as float
    dev = full_scale_dev(x, a.dev, a.peak)
    print(f"send: wav peak {np.max(np.abs(x)):.3f} of full scale -> {np.max(np.abs(x)) * dev:.0f} Hz "
          f"before pre-emphasis", flush=True)
    return audio_track(x, fs, dev, a.preemph)


SSB_BAND = (300.0, 2800.0)    # send --ssb: the voice band kept, Hz


def ssb_track(x, fs, side="usb"):
    """audio (full scale +-1) -> (frequency track Hz, amplitude track 0..1) at FS_TRACK: one sideband
    sent polar, so iq_chunks' frequency and level carry it. The analytic signal of the voice band;
    its peak at amplitude 1. At the envelope's nulls the frequency jumps (up to FS_TRACK / 2, a
    phase step of half a turn): kept whole, or the phase after each null is wrong."""
    from scipy import signal as sps
    x = np.asarray(x, float)
    if fs != FS_TRACK:
        g = np.gcd(int(fs), FS_TRACK)
        x = sps.resample_poly(x, FS_TRACK // g, int(fs) // g)
    sos = sps.butter(6, SSB_BAND, "bandpass", fs=FS_TRACK, output="sos")
    z = sps.hilbert(sps.sosfiltfilt(sos, x))
    if side == "lsb":
        z = np.conj(z)
    level = np.abs(z)
    level = level / max(float(level.max()), 1e-9)
    f = np.diff(np.unwrap(np.angle(z)), prepend=np.angle(z[0])) * FS_TRACK / (2 * np.pi)
    f[0] = f[1] if len(f) > 1 else 0.0
    return f, level


def cmd_send(a):
    if a.ssb:
        from scipy.io import wavfile
        fs, x = wavfile.read(a.wav)
        x = np.asarray(x, float)
        if x.ndim > 1:
            x = x[:, 0]
        track, level = ssb_track(x / max(float(np.max(np.abs(x))), 1e-9), fs, a.ssb)
        print(f"send: {a.ssb.upper()} on {a.hz} Hz (the suppressed carrier), voice "
              f"{SSB_BAND[0]:.0f}-{SSB_BAND[1]:.0f} Hz, peak at full amplitude", flush=True)
        send(track, a.hz, a.offset_hz, a.gain, a.rate, a.uri, not a.rf_off,
             f"send {os.path.basename(a.wav)} {a.ssb}", level=level)
        return
    track = wav_track(a)
    send(track, a.hz, a.offset_hz, a.gain, a.rate, a.uri, not a.rf_off,
         f"send {os.path.basename(a.wav)}")


SWEEP_WAIT_S = 30.0          # fsk24rx_sweep's WAIT_MS: slot 0 starts this long after "fsk24 start"
SWEEP_EARLY_S = 0.3          # start writing this much before the plan (iio_writedev's queue)


def follow(path, needle, timeout_s, poll=0.05, from_start=False):
    """wait for a new line holding needle at the end of a log another process writes ->
    (the time it was seen, the line). from_start: lines already there count too (a job's own
    fresh log, when the line may come before this step starts)"""
    t_end = time.time() + timeout_s
    while not os.path.exists(path):
        if time.time() > t_end:
            raise SystemExit(f"no log {path} after {timeout_s:.0f} s")
        time.sleep(poll)
    with open(path, errors="replace") as f:
        if not from_start:
            f.seek(0, os.SEEK_END)
        buf = ""
        while time.time() < t_end:
            got = f.read()
            if not got:
                time.sleep(poll)
                continue
            buf += got
            *done, buf = buf.split("\n")
            for ln in done:
                if needle in ln:
                    return time.time(), ln
    raise SystemExit(f"no '{needle}' in {path} after {timeout_s:.0f} s")


def cmd_fsk24_sweep(a):
    """the sensitivity sweep: each of the module's slots gets its rate's packets at its step's
    level, on the module's grid (slot 0 SWEEP_WAIT_S after its "fsk24 start" line)"""
    from modem import fsk24
    track, level, segs = fsk24.sweep_track(FS_TRACK)
    lo = check_tx(HZ, a.offset_hz, a.gain, a.if_hz)
    ident = id_track()
    one = np.ones(len(ident))
    full = np.concatenate([ident, track, ident])
    lev = np.concatenate([one, level, one])
    id_s = len(ident) / FS_TRACK
    print(f"fsk24 sweep: {len(segs)} slots of {fsk24.SWEEP_SLOT_S} s, steps {fsk24.SWEEP_STEPS[0]} to "
          f"{fsk24.SWEEP_STEPS[-1]} dB, {sum(s[4] for s in segs)} packets, {len(full) / FS_TRACK:.1f} s on"
          f" {HZ} Hz (LO {lo}, IF {a.if_hz:+.0f} Hz), gain {a.gain} dB,"
          f" {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}", flush=True)
    if a.follow:
        print(f"waiting for 'fsk24 start' in {a.follow} ...", flush=True)
        seen, ln = follow(a.follow, "say fsk24 start", a.wait_s)
        print(f"{time.strftime('%H:%M:%S', time.gmtime(seen))}Z {ln.strip()}", flush=True)
        s0 = seen + SWEEP_WAIT_S
    elif a.t0 == "now":
        s0 = time.time() + id_s + 1.0
    else:
        s0 = float(a.t0) + SWEEP_WAIT_S
    go = s0 - id_s - SWEEP_EARLY_S
    import k6_bench as kb
    # the PTT lock from set-up to the end: another Pluto user (k6_upload --via pluto, whose last
    # send can still be on air after the K6 starts the module) neither retunes it under us nor
    # keys over us; it waits for that send to end
    with kb.ptt_lock():
        setup(a.rate, tx_hz=lo, gain=a.gain, uri=a.uri)
        if go < time.time():
            raise SystemExit(f"too late: slot 0 was due {time.time() - s0:.1f} s ago")
        print(f"slot 0 due {time.strftime('%H:%M:%S', time.gmtime(s0))}Z; keying at "
              f"{time.strftime('%H:%M:%S', time.gmtime(go))}Z", flush=True)
        time.sleep(go - time.time())
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
        secs, took = stream(full, a.rate, a.uri, rf=not a.rf_off, what="fsk24 sweep", level=lev,
                            if_hz=a.if_hz, hz=HZ)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, the grid slipped'})")


def chirp_plan(lin=False, rounds=None):
    """chirp1's whole transmission -> (track Hz, level, seconds from the start to slot 0, segs):
    the opening ID at chirp.CUE_LEVEL (the K6's cue: its end starts the grid), chirp.LEAD_S
    with the Pluto silent, the slots, the closing ID"""
    from modem import chirp
    track, level, segs = chirp.slots_track(lin, FS_TRACK, rounds)
    ident = id_track()
    cue = np.full(len(ident), chirp.CUE_LEVEL)
    lead = np.zeros(int(round(chirp.LEAD_S * FS_TRACK)))
    full = np.concatenate([ident, lead, track, ident])
    lev = np.concatenate([cue, lead, level, cue])
    return full, lev, (len(ident) + len(lead)) / FS_TRACK, segs


def cmd_chirp(a):
    """chirp1 (c/k6/mod/chirpcap.c, docs/k6-chirp.md): once the K6 says "chirp ready", the
    packets on the module's grid at the ladder of levels below --gain"""
    from modem import chirp
    full, lev, s0, segs = chirp_plan(a.lin, a.rounds)
    lo = check_tx(HZ, a.offset_hz, a.gain, a.if_hz)
    kinds = sorted({k for _, _, _, k in segs})
    print(f"chirp1 {'linear' if a.lin else 'FM'} pass: {len(segs)} slots of {chirp.SLOT_S:g} s ({', '.join(kinds)}),"
          f" steps {chirp.STEPS[0]} to {chirp.STEPS[-1]} dB and silent, {len(full) / FS_TRACK:.1f} s on {HZ} Hz"
          f" (LO {lo}, IF {a.if_hz:+.0f} Hz), gain {a.gain} dB, {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}",
          flush=True)
    if a.follow:
        print(f"waiting for 'chirp ready' in {a.follow} ...", flush=True)
        seen, ln = follow(a.follow, "say chirp ready", a.wait_s, from_start=True)
        print(f"{time.strftime('%H:%M:%S', time.gmtime(seen))}Z {ln.strip()}", flush=True)
    import k6_bench as kb
    with kb.ptt_lock():
        setup(a.rate, tx_hz=lo, gain=a.gain, uri=a.uri)
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z; slot 0 {s0:.1f} s after", flush=True)
        secs, took = stream(full, a.rate, a.uri, rf=not a.rf_off, what="chirp1", level=lev, if_hz=a.if_hz, hz=HZ)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, the grid slipped'})")
    if a.follow and a.out:
        chirp_read(a.follow, a.out)


def chirp_read(log, out, wait_s=120.0):
    """after the run: the K6's lines in parts small enough to come back from the bench inbox
    (OUT-00.txt ...), and the report (printed, and OUT.json)"""
    from modem import chirp
    try:
        follow(log, "say chirp done", wait_s, from_start=True)
    except SystemExit as e:
        print(f"{e}: reading what there is", flush=True)
    with open(log, errors="replace") as f:
        parts = chirp.split(f.read().splitlines())
    for i, t in enumerate(parts):
        with open(f"{out}-{i:02d}.txt", "w") as f:
            f.write(t)
    try:
        chirp.main(["report"] + [f"{out}-{i:02d}.txt" for i in range(len(parts))] + ["--json", out + ".json"])
    except Exception as e:                  # the transmission went out: a reader bug is not the run's
        print(f"report failed: {e!r}", flush=True)


# ---- pigcap: the 16-FSK into the K6's own receiver (c/k6/mod/chirpcap.c -D CAP_HZ) ----
PIGCAP_CUE_LEVEL = 2.0      # the opening and closing IDs: 6 dB over the base level, the K6's cue


def pigcap_plan(profile="fast", rounds=None):
    """the whole transmission -> (track Hz, level, seconds from the start to slot 0, segs): the
    opening ID (the K6's cue: its end starts the grid), the lead with the Pluto silent, the slots
    (modem/pigfsk.py cap_track), the closing ID"""
    from modem import pigfsk
    track, level, segs = pigfsk.cap_track(profile, rounds or pigfsk.CAP_ROUNDS, FS_TRACK)
    ident = id_track()
    cue = np.full(len(ident), PIGCAP_CUE_LEVEL)
    lead = np.zeros(int(round(pigfsk.CAP_LEAD_S * FS_TRACK)))
    full = np.concatenate([ident, lead, track, ident])
    lev = np.concatenate([cue, lead, level, cue])
    return full, lev, (len(ident) + len(lead)) / FS_TRACK, segs


def cmd_pigcap(a):
    """pigcap (docs/pigfsk.md): once the K6's chirpcap (built with -D CAP_HZ, -D SLOTS to match)
    says "chirp ready", modem/pigfsk.py's 16-FSK on its grid, a burst a slot at a ladder of levels
    under --gain, on --hz (the Pluto playing a repeater's 2 m output); then the K6's lines in parts
    and the report (Es/N0, symbol errors and the K6's RSSI a step) in --out"""
    from modem import pigfsk
    full, lev, s0, segs = pigcap_plan(a.profile, a.rounds)
    lo = check_tx(a.hz, a.offset_hz, a.gain, a.if_hz)
    if len(full) / FS_TRACK > 600:
        raise SystemExit(f"pigcap: {len(full) / FS_TRACK:.0f} s is too long for one send")
    print(f"pigcap {a.profile}: {len(segs)} slots of {pigfsk.CAP_SLOT_S:g} s, steps {pigfsk.CAP_STEPS[0]} to"
          f" {pigfsk.CAP_STEPS[-1]} dB and silent, {len(full) / FS_TRACK:.1f} s on {a.hz} Hz (LO {lo},"
          f" IF {a.if_hz:+.0f} Hz), gain {a.gain} dB, {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}", flush=True)
    if a.follow:
        print(f"waiting for 'chirp ready' in {a.follow} ...", flush=True)
        seen, ln = follow(a.follow, "say chirp ready", a.wait_s, from_start=True)
        print(f"{time.strftime('%H:%M:%S', time.gmtime(seen))}Z {ln.strip()}", flush=True)
    import k6_bench as kb
    with kb.ptt_lock():
        setup(a.rate, tx_hz=lo, gain=a.gain, uri=a.uri)
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z; slot 0 {s0:.1f} s after", flush=True)
        secs, took = stream(full, a.rate, a.uri, rf=not a.rf_off, what="pigcap", level=lev, if_hz=a.if_hz, hz=a.hz)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, the grid slipped'})")
    if a.follow and a.out:
        pigcap_read(a.follow, a.out, a.profile, a.rounds)


def pigcap_read(log, out, profile, rounds, wait_s=120.0):
    """after the run: the K6's lines in parts (OUT-00.txt ..., each under the inbox's 512 KB) and
    the report (printed, and OUT.json)"""
    from modem import chirp, pigfsk
    try:
        follow(log, "say chirp done", wait_s, from_start=True)
    except SystemExit as e:
        print(f"{e}: reading what there is", flush=True)
    with open(log, errors="replace") as f:
        text = f.read()
    parts = chirp.split(text.splitlines())
    for i, t in enumerate(parts):
        with open(f"{out}-{i:02d}.txt", "w") as f:
            f.write(t)
    try:
        _, caps = chirp.captures(chirp.say_lines(text))
        rep = pigfsk.cap_report(caps, profile, rounds or pigfsk.CAP_ROUNDS)
        print(pigfsk.cap_table(rep), flush=True)
        with open(out + ".json", "w") as f:
            json.dump(rep, f, indent=1)
    except Exception as e:                  # the transmission went out: a reader bug is not the run's
        print(f"report failed: {e!r}", flush=True)


def log_rows(log):
    """-> (ft8wf's start fields, rows so far) from the K6 logger's file"""
    from modem import ft8log
    start, rows, _ = ft8log.parse(log)
    return start, rows


def cmd_ft8(a):
    """the receive-only FT8 sweep (c/k6/mod/ft8sweep.c, modem/ft8sweep.py): once the K6 says
    "ft8wf gain", a check of three steady tones (where the Pluto lands in the K6's window), then
    the blocks of self-labelled frames, each block its own transmission at its gain"""
    from modem import ft8sweep as fs8
    blocks = fs8.plan(a.gain, a.rounds)
    for b in blocks:
        check_tx(HZ, a.offset_hz, b["gain"], a.if_hz)
    lo = check_tx(HZ, a.offset_hz, a.gain, a.if_hz)
    ident = id_track()
    id_s = len(ident) / FS_TRACK
    n_fr = sum(1 for b in blocks for f in b["frames"] if f)
    secs = sum(len(b["frames"]) for b in blocks) * fs8.SLOT_S + (len(blocks) + 1) * 2 * id_s \
        + len(fs8.CAL_TONES) * fs8.CAL_TONE_S
    print(f"ft8 sweep: {n_fr} frames in {len(blocks)} blocks at gains {', '.join('%g' % b['gain'] for b in blocks)} dB,"
          f" steps 0 to {min(f['step'] for b in blocks for f in b['frames'] if f)} dB, about {secs:.0f} s on {HZ} Hz"
          f" (LO {lo}, IF {a.if_hz:+.0f} Hz), {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}", flush=True)
    doc = dict(base_gain=a.gain, blocks=blocks, cal=None, id_s=id_s)
    plan_path = (a.out + ".plan.json") if a.out else None

    def save():
        if plan_path:
            with open(plan_path, "w") as f:
                json.dump(doc, f, indent=1)
    start = None
    if a.follow:
        print(f"waiting for 'ft8wf gain' in {a.follow} ...", flush=True)
        seen, ln = follow(a.follow, "say ft8wf gain", a.wait_s, from_start=True)
        print(f"{time.strftime('%H:%M:%S', time.gmtime(seen))}Z {ln.strip()}", flush=True)
    import k6_bench as kb
    off = 0.0
    if not a.no_check:
        f, lev = fs8.cal_track(FS_TRACK)
        one = np.ones(len(ident))
        n0 = t_n0 = None
        if a.follow:
            time.sleep(1.0)
            start, rows = log_rows(a.follow)
            n0, t_n0 = len(rows) // (int(start["nb"]) // 2), time.time()
        with kb.ptt_lock():
            setup(a.rate, tx_hz=lo, gain=a.gain, uri=a.uri)
            t_go = time.time()
            print(f"check tones {', '.join('%g' % t for t in fs8.CAL_TONES)} Hz, {fs8.CAL_TONE_S:g} s each:"
                  f" start {time.strftime('%H:%M:%S', time.gmtime(t_go))}Z", flush=True)
            stream(np.concatenate([ident, f, ident]), a.rate, a.uri, rf=not a.rf_off, what="ft8 check",
                   level=np.concatenate([one, lev, one]), if_hz=a.if_hz, hz=HZ)
        if a.follow:
            time.sleep(2.0)
            start, rows = log_rows(a.follow)
            nb = int(start["nb"])
            if len(rows) // (nb // 2) <= n0:
                # no waterfall from the K6 (job ft8s1: the module died after its gain line): the
                # frames would go out to nobody
                save()
                raise SystemExit("check: the K6 sent no waterfall rows during the check tones: stopping")
            # the rows already in the log when it started, then the ID; the log lags the air
            # by a line or two (0.2 s), well inside the second skipped at each tone's ends
            got, per = fs8.offset_from_rows(rows, nb, float(start.get("f", 1500)),
                                            n0 + int(round((t_go - t_n0 + id_s) / 0.08)))
            doc["cal"] = dict(offset=got, tones=per)
            if got is None:
                print("check: no tone stood out in the K6's window: sending at the nominal frequency", flush=True)
            else:
                off = got
                print(f"check: the Pluto lands {off:+.1f} Hz from nominal in the K6's window; the frames move"
                      f" by {-off:+.1f} Hz", flush=True)
            for p_ in per:
                print(f"  tone {p_['tone']:g} Hz: {p_}", flush=True)
        save()
    for k, b in enumerate(blocks):
        f, lev = fs8.block_track(b, FS_TRACK, offset_hz=-off)
        one = np.ones(len(ident))
        with kb.ptt_lock():
            setup(a.rate, tx_hz=lo, gain=b["gain"], uri=a.uri)
            t_go = time.time()
            b["t0"] = t_go + id_s           # wall clock; the report maps it onto the K6's by the decodes
            print(f"block {k}: gain {b['gain']:g} dB, {len(b['frames'])} slots, start "
                  f"{time.strftime('%H:%M:%S', time.gmtime(t_go))}Z", flush=True)
            save()
            s_, took = stream(np.concatenate([ident, f, ident]), a.rate, a.uri, rf=not a.rf_off,
                              what=f"ft8 block {k}", level=np.concatenate([one, lev, one]), if_hz=a.if_hz, hz=HZ)
        print(f"block {k} end {time.strftime('%H:%M:%S', time.gmtime())}Z: {s_:.1f} s in {took:.1f} s"
              f" ({'kept up' if took < s_ + 2.0 else 'SLOW: the link did not keep up'})", flush=True)
    save()
    if a.follow and a.out:
        ft8_read(a.follow, a.out, plan_path, a.done_wait_s)


def ft8_read(log, out, plan_path, wait_s):
    """after the run: the K6's ft8wf lines in parts small enough for the bench inbox
    (OUT-00.txt ...) and the report (printed, and OUT.json)"""
    from modem import ft8sweep as fs8
    try:
        follow(log, "say ft8wf done", wait_s, from_start=True)
    except SystemExit as e:
        print(f"{e}: reading what there is", flush=True)
    with open(log, errors="replace") as f:
        parts = fs8.split(f.read().splitlines())
    names = []
    for i, t in enumerate(parts):
        names.append(f"{out}-{i:02d}.txt")
        with open(names[-1], "w") as f:
            f.write(t)
    try:
        fs8.main(["report"] + names + (["--plan", plan_path] if plan_path else []) + ["--json", out + ".json"])
    except BaseException as e:              # the transmission went out: a reader bug is not the run's
        print(f"report failed: {e!r}", flush=True)


def cmd_fsk24(a):
    from modem import fsk24
    if a.sweep:
        return cmd_fsk24_sweep(a)
    track, segs = fsk24.freq_track(a.rounds)
    print(f"fsk24 run 3: {a.rounds} rounds, {len(segs) * fsk24.PER_BLOCK} packets")
    send(track, HZ, a.offset_hz, a.gain, a.rate, a.uri, not a.rf_off, "fsk24 run 3")


CW_MAX_S = 150.0             # cw: the keyed part at most this long (morsecw listens 120 s)
CW_GAP_S = 2.0              # cw: carrier off between the repeats


def cw_envelope(text, fs=FS_TRACK, wpm=20):
    """TEXT's keying as a carrier level 0..1 at fs, 5 ms edges (modem.k6.cw's timing)"""
    from modem import k6
    keys = [0, 0, 0]
    for ch in text.upper():
        if ch == " ":
            keys += [0] * 4
            continue
        for e in k6.MORSE[ch]:
            keys += [1] * (1 if e == "." else 3) + [0]
        keys += [0] * 2
    mask = np.repeat(np.array(keys, float), int(fs * 1.2 / wpm))
    r = int(0.005 * fs)
    return np.clip(np.convolve(mask, np.ones(r) / r, "same"), 0.0, 1.0)


def cw_plan(text, wpm, levels, fs=FS_TRACK):
    """-> (frequency track, level track, [(level dB, start s, end s)]) of TEXT at each level"""
    from modem import k6
    bad = sorted({c for c in text.upper() if c != " " and c not in k6.MORSE})
    if bad:
        raise SystemExit(f"cw: no Morse for {''.join(bad)!r}")
    if ID_TEXT not in text.upper():
        raise SystemExit(f"cw: the text must carry {ID_TEXT} (every test transmission identifies)")
    env = cw_envelope(text, fs, wpm)
    gap = np.zeros(int(CW_GAP_S * fs))
    parts, segs, t = [], [], 0.0
    for db in levels:
        if db > 0:
            raise SystemExit(f"cw: level {db} dB is above --gain")
        parts += [env * 10 ** (db / 20), gap]
        segs.append((db, t, t + len(env) / fs))
        t += (len(env) + len(gap)) / fs
    lev = np.concatenate(parts)
    if len(lev) / fs > CW_MAX_S:
        raise SystemExit(f"cw: {len(lev) / fs:.0f} s of keying is over {CW_MAX_S:.0f} s")
    return np.zeros(len(lev)), lev, segs


def cmd_cw(a):
    """a keyed carrier for a BFO receiver: the MCW ID (full level) first and last, as every send"""
    levels = [float(x) for x in a.levels.split(",") if x.strip()]
    track, level, segs = cw_plan(a.text, a.wpm, levels)
    lo = check_tx(a.hz, a.offset_hz, a.gain, a.if_hz)
    ident = id_track()
    one = np.ones(len(ident))
    full = np.concatenate([ident, track, ident])
    lev = np.concatenate([one, level, one])
    id_s = len(ident) / FS_TRACK
    print(f"cw: {a.text!r} at {a.wpm} wpm, levels {','.join(f'{d:g}' for d in levels)} dB under gain {a.gain} dB,"
          f" {len(full) / FS_TRACK:.1f} s on {a.hz} Hz (LO {lo}, IF {a.if_hz:+.0f} Hz),"
          f" {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}", flush=True)
    if a.follow:
        print(f"waiting for 'say morse' in {a.follow} ...", flush=True)
        seen, ln = follow(a.follow, "say morse", a.wait_s, from_start=True)   # the job's own fresh log
        print(f"{time.strftime('%H:%M:%S', time.gmtime(seen))}Z {ln.strip()}", flush=True)
        time.sleep(a.delay_s)
    import k6_bench as kb
    with kb.ptt_lock():
        setup(a.rate, tx_hz=lo, gain=a.gain, uri=a.uri)
        t0 = time.time()
        print(f"start {time.strftime('%H:%M:%S', time.gmtime(t0))}Z", flush=True)
        secs, took = stream(full, a.rate, a.uri, rf=not a.rf_off, what="cw", level=lev, if_hz=a.if_hz, hz=a.hz)
    for db, s0, s1 in segs:
        print(f"cw level {db:g} dB: {time.strftime('%H:%M:%S', time.gmtime(t0 + id_s + s0))}Z to "
              f"{time.strftime('%H:%M:%S', time.gmtime(t0 + id_s + s1))}Z", flush=True)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, gaps on air'})")


ADV_RATE = 4_000_000          # 4 samples a bit (pluto_ble's modulator wants whole MHz)
ADV_ADDR = "C2:41:47:37:45:57"  # random static: C2 then "AG7EW" in ASCII
ADV_MAX_S = 150.0             # the bench's keying cap for one transmission
ADV_TX_BW = 2_000_000         # the TX analog filter for adv (setup's 200 kHz cut the packets: mini-btpkt-a/b)
ADV_GAP_MS = 10.0
ADV_EDGE_BITS = 4             # soft edges: the preamble's alternation this many bits earlier, as many after the CRC
ADV_RAMP_US = 2.0             # and the amplitude's raised-cosine rise and fall, inside those extra bits
ADV_CHECK_MAX_S = 2.0         # --check: the Pluto's own RX hears this much of its packets at most
ADV_CHECK_GAIN = 20           # --check: RX gain, dB (the TX next door is strong)
ADV_CHANNELS = (
    37,
    38,
    39,
)


def soft_burst(bits, rate=ADV_RATE, edge_bits=ADV_EDGE_BITS, ramp_us=ADV_RAMP_US):
    """a packet's bits -> GFSK IQ with soft edges (Gemini's review, 12-12): the preamble's 0101
    runs edge_bits further back and edge_bits more alternate after the CRC, so the Gaussian filter
    never meets silence inside the packet itself, and the amplitude rises and falls over ramp_us
    within those extra bits (not a hard on/off on the first preamble bit)"""
    import pluto_ble as pb
    b = np.asarray(bits, np.uint8)
    lead = np.array([(int(b[0]) + edge_bits - i) % 2 for i in range(edge_bits)], np.uint8)
    tail = np.array([(int(b[-1]) + 1 + j) % 2 for j in range(edge_bits)], np.uint8)
    z = pb.modulate(np.concatenate([lead, b, tail]), fs=rate)
    nr = min(round(ramp_us * rate / 1e6), edge_bits * (rate // 1_000_000))
    if nr > 0:
        up = (0.5 - 0.5 * np.cos(np.pi * (np.arange(nr) + 0.5) / nr)).astype(np.float32)
        z[:nr] *= up
        z[-nr:] *= up[::-1]
    return z


def adv_cycle(name, channels=ADV_CHANNELS, gap_ms=ADV_GAP_MS, rate=ADV_RATE, addr=ADV_ADDR, soft=True):
    """one ADV_NONCONN_IND named NAME, whitened for each of channels in turn, each followed by
    gap_ms of nothing: complex IQ at rate, unit amplitude. All of them on the one frequency: a
    receiver that listens there on any advertising channel can take one of them. soft: the
    packets' edges ramped (soft_burst); False: switched hard on the first and last bit"""
    import pluto_ble as pb
    raw = name.encode("ascii")
    data = bytes([1 + len(raw), 0x09]) + raw                  # Complete Local Name
    pdu = pb.adv_pdu(addr, data, kind=2)                      # ADV_NONCONN_IND, random address
    gap = np.zeros(int(round(rate * gap_ms / 1000.0)), np.complex64)
    parts = []
    for ch in channels:
        bits = pb.packet_bits(pdu, ch)
        parts.append(soft_burst(bits, rate) if soft else pb.modulate(bits, fs=rate))
        parts.append(gap)
    return np.concatenate(parts)


def adv_check_read(raw, channel, rate=ADV_RATE, addr=ADV_ADDR):
    """the Pluto's own RX capture (int16 IQ) of its packets -> what it heard: packets whose CRC is
    right as sent and as mirrored (a TX that swaps I and Q), their carrier offset, deviation and
    level. Only our own address is counted: the RX hears the neighbours' adverts too"""
    import pluto_ble as pb
    iq = pb.from_cs16(raw)
    out = {"seconds": len(iq) / rate}
    for key, z in (("plain", iq), ("mirrored", np.conj(iq))):
        s = pb.read(z, rate, channel, addr)
        out[key] = {"packets": s["packets"], "offset_hz": s["offset_hz"], "dev_hz": s["dev_hz"],
                    "level_dbfs": s["level_dbfs"]}
    out["floor_dbfs"] = s.get("floor_dbfs")
    return out


def adv_check_line(c):
    def f(v, fmt):
        return "-" if v is None else format(v, fmt)
    p, m = c["plain"], c["mirrored"]
    return (f"adv check: {c['seconds']:.2f} s heard by the Pluto's own RX: {p['packets']} packets right as sent"
            f" (offset {f(p['offset_hz'], '.0f')} Hz, dev {f(p['dev_hz'], '.0f')} Hz,"
            f" level {f(p['level_dbfs'], '.1f')} dBFS), {m['packets']} right mirrored,"
            f" floor {f(c['floor_dbfs'], '.1f')} dBFS")


class AdvCheck:
    """--check: while the packets go out, the Pluto's own RX (LO on the same frequency) takes
    seconds of them, after the ID, and reads them back: proves what is on air is a packet a
    Bluetooth receiver takes, before blaming the radio under test"""

    def __init__(self, seconds, delay_s, uri=None, rate=ADV_RATE):
        import threading
        self.n, self.delay_s, self.uri, self.rate = int(seconds * rate), delay_s, uri, rate
        self.raw, self.err = b"", None
        self.t = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self.t.start()

    def _run(self):
        time.sleep(self.delay_s)
        cmd = ["iio_readdev", "-u", self.uri or URI, "-b", str(CHUNK), "-s", str(self.n), RX_DEV,
               "voltage0", "voltage1"]
        try:
            p = subprocess.run(cmd, capture_output=True, timeout=60, check=False)
            self.raw = p.stdout[: len(p.stdout) // 4 * 4]
            if p.returncode:
                self.err = p.stderr.decode(errors="replace").strip() or f"rc {p.returncode}"
        except (OSError, subprocess.SubprocessError) as e:
            self.err = str(e)

    def result(self, channel):
        self.t.join(timeout=90)
        if self.err or not self.raw:
            return None, f"adv check: no capture ({self.err or 'nothing read'})"
        c = adv_check_read(self.raw, channel, self.rate)
        return c, adv_check_line(c)


def iq_bytes(z, amp=AMP):
    """complex (unit peak) -> int16 IQ bytes, the peak at amp (AMP: half the DAC's scale)"""
    iq = np.empty(2 * len(z), np.int16)
    iq[0::2] = np.round(amp * z.real)
    iq[1::2] = np.round(amp * z.imag)
    return iq.tobytes()


def adv_chunks(ident, cycle, n, rate=ADV_RATE, invert=False):
    """the MCW ID, the cycle n times, the ID again: int16 IQ bytes. invert: the packets' spectrum
    mirrored (each bit's frequency the other way), to test which way round a receiver takes it"""
    if invert:
        cycle = np.conj(cycle)
    yield from iq_chunks(ident, rate=rate)
    buf = iq_bytes(cycle)
    for _ in range(n):
        yield buf
    yield from iq_chunks(ident, rate=rate)


def cmd_adv(a):
    """Bluetooth LE style advertising packets (1 Mb/s GFSK, +-250 kHz) carrying the name, for a
    Bluetooth receiver's test (mod/btrx.c): the MCW ID first and last, as every send"""
    if ID_TEXT not in a.name:
        raise SystemExit(f"refusing: the name must carry {ID_TEXT}")
    if not (1 <= len(a.name) <= 20) or not a.name.isascii():
        raise SystemExit("refusing: the name is 1..20 ASCII characters")
    if not (0 < a.seconds <= ADV_MAX_S):
        raise SystemExit(f"refusing: --seconds 0..{ADV_MAX_S:g}")
    chans = [int(c) for c in a.channels.split(",") if c.strip()]
    if not chans or any(c not in ADV_CHANNELS for c in chans):
        raise SystemExit("refusing: --channels from 37,38,39")
    if not (TX_LO_MIN <= a.hz <= TX_LO_MAX):
        import bench_jeff_ok as jo       # outside 70 cm: the OK must name packets, not only a marker
        if not (JEFF_OK and (jo.entry(JEFF_OK) or {}).get("packets")):
            raise SystemExit(f"refusing: packets on {a.hz} Hz need an OK that names them"
                             " (bench_jeff_ok.py \"packets\": True)")
    if not (0 <= a.check <= ADV_CHECK_MAX_S):
        raise SystemExit(f"refusing: --check 0..{ADV_CHECK_MAX_S:g} s")
    lo = check_tx(a.hz, a.offset_hz, a.gain)
    cycle = adv_cycle(a.name, chans, a.gap_ms, soft=not a.hard_edges)
    n = max(1, int(a.seconds * ADV_RATE / len(cycle)))
    ident = id_track()
    secs = 2 * len(ident) / FS_TRACK + n * len(cycle) / ADV_RATE
    print(f"adv: {a.name!r} from {ADV_ADDR}, channels {','.join(map(str, chans))} whitening, {n} rounds of "
          f"{len(cycle) / ADV_RATE * 1000:.1f} ms, {secs:.1f} s on {a.hz} Hz (LO {lo}), gain {a.gain} dB, "
          f"{'RF OFF (rehearsal)' if a.rf_off else 'RF on'}{', spectrum MIRRORED' if a.invert else ''}"
          f"{', hard edges' if a.hard_edges else ', soft edges'}"
          f"{f', own RX check {a.check:g} s' if a.check else ''}", flush=True)
    import k6_bench as kb
    chk = None
    with kb.ptt_lock():
        rx = {"rx_hz": a.hz, "rx_gain": a.check_gain, "rx_bw": ADV_TX_BW} if a.check else {}
        setup(ADV_RATE, tx_hz=lo, gain=a.gain, uri=a.uri, tx_bw=ADV_TX_BW, **rx)
        if a.check:      # after the ID (its length) and a second of packets
            chk = AdvCheck(a.check, len(ident) / FS_TRACK + 1.0, a.uri)
            chk.start()
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
        try:
            secs, took = stream(None, ADV_RATE, a.uri, rf=not a.rf_off, what="adv", hz=a.hz,
                                chunks=adv_chunks(ident, cycle, n, invert=a.invert), secs=secs)
        finally:
            if a.check:
                park_rx(a.uri)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, gaps on air'})")
    if chk is not None:
        _, line = chk.result(chans[0])
        print(line, flush=True)


FSTV_RATE = 4_000_000          # 254 samples a 63.5 us line (tools/pluto_fstv.py)
FSTV_TX_BW = 3_000_000         # the TX analog filter: the picture is +-1.25 MHz
FSTV_HALF_BW = {               # what must stay inside the OK's band either side of the carrier
    "am": 1_300_000,
    "vsb": 1_300_000,
    "nbfm": 2_000_000,          # +-1.25 MHz deviation by 1.25 MHz video: the Pluto's whole +-2 MHz
    "color": 1_300_000,         # I/Q line-sequential color: +-1.25 MHz Y on I, +-0.6 MHz Cb/Cr on Q
}
FSTV_MAX_S = 140.0             # the picture; with the two IDs a send stays under the bench's 150 s
FSTV_CHECK_MAX_S = 2.0
FSTV_CHECK_GAIN = 10           # --check: RX gain, dB (the TX is next door)
# --check's RX LO sits this far under the carrier: the AD9363's RX DC tracking takes out whatever
# lands on 0 Hz, and for AM/VSB that is the carrier (the envelope comes out as garbage, run
# mini-13cm-vid-c: lock 5%). NBFM's carrier carries nothing at DC, and its +-2 MHz would not fit
# 4 MS/s off centre, so it stays on the carrier
FSTV_CHECK_IF = {
    "am": 500_000,
    "vsb": 500_000,
    "nbfm": 0,
    "color": 500_000,
}


# fields packed ahead of the stream by fstv_chunks' worker (about 0.5 s of picture): a clip's new
# picture takes ~25 ms to make, and made in line with the writes it left that much dead air on
# every one (runs mini-13cm-vid-r4f, r5l: 137 s of signal took 173 s, and the Mini lost its
# line timing at each gap)
FSTV_AHEAD = 32
# fstv --amp: the picture's peak (sync tip) as a fraction of the DAC's full scale. AMP's half scale is
# the default; up to FSTV_AMP_MAX (+5.1 dB) only under an OK marked full_power (bench_jeff_ok.py),
# for the Mini's range (Jeff 2026-12-14: at 0 dB gain the picture reached ~3 ft)
FSTV_AMP = AMP / 32767
FSTV_AMP_MAX = 0.9


def fstv_chunks(ident, fields, n, ahead=FSTV_AHEAD, amp=AMP):
    """the MCW ID, n fields, the ID again: int16 IQ bytes (each distinct field packed once). The
    fields are made and packed by a worker thread up to `ahead` fields before they are sent, so
    a clip's new pictures cost no air time (numpy's FFTs let the writer run meanwhile). The worker
    starts before the ID, so the queue is full when the picture starts. amp: the fields' peak in
    DAC counts (the ID stays at AMP)"""
    import queue
    import threading
    q = queue.Queue(maxsize=max(1, ahead))
    stop = threading.Event()

    def put(x):
        while not stop.is_set():
            try:
                q.put(x, timeout=0.2)
                return True
            except queue.Full:
                pass
        return False

    def work():
        packed = {}
        try:
            for k in range(n):
                i = fields.picture(k)
                if i not in packed:
                    if len(packed) > 64:
                        packed.clear()
                    packed[i] = iq_bytes(fields.field(k), amp)
                if not put(packed[i]):
                    return
            put(None)
        except BaseException as e:      # handed to the writer, raised there
            put(e)

    t = threading.Thread(target=work, name="fstv-fields", daemon=True)
    t.start()                           # the queue fills while the ID goes out
    try:
        yield from iq_chunks(ident, rate=FSTV_RATE)
        while True:
            x = q.get()
            if x is None:
                break
            if isinstance(x, BaseException):
                raise x
            yield x
    finally:
        stop.set()
        t.join(timeout=5)
    yield from iq_chunks(ident, rate=FSTV_RATE)


def cmd_fstv(a):
    """fast-scan amateur TV from tools/pluto_fstv.py (docs/uv5rmini-fstv-plan.md): the test card,
    the moving card or a clip, for the Mini's 2.4 GHz receiver; 13 cm only, under an OK that names
    the band (bench_jeff_ok.py), the MCW ID first and last, AG7EW in every picture too"""
    import pluto_fstv as fc
    import bench_jeff_ok as jo
    if not (0 < a.seconds <= FSTV_MAX_S):
        raise SystemExit(f"refusing: --seconds 0..{FSTV_MAX_S:g}")
    if not (0 <= a.check <= FSTV_CHECK_MAX_S):
        raise SystemExit(f"refusing: --check 0..{FSTV_CHECK_MAX_S:g} s")
    if a.video and a.motion:
        raise SystemExit("refusing: --video or --motion, not both")
    if not (0.05 <= a.amp <= FSTV_AMP_MAX):
        raise SystemExit(f"refusing: --amp 0.05..{FSTV_AMP_MAX:g} of the DAC's full scale")
    if TX_LO_MIN <= a.hz <= TX_LO_MAX:
        raise SystemExit("refusing: fstv is for 13 cm (a 2.5 MHz picture stays off 70 cm's repeaters)")
    half = FSTV_HALF_BW[a.mode]
    if not (JEFF_OK and all(jo.allows(JEFF_OK, f) for f in (a.hz - half, a.hz + half))):
        raise SystemExit(f"refusing: the picture ({a.hz} Hz +-{half}) must lie inside the job's OK"
                         " (bench_jeff_ok.py, e.g. a mini-13cm-* job id)")
    if a.amp > FSTV_AMP + 1e-9 and not (jo.entry(JEFF_OK) or {}).get("full_power"):
        raise SystemExit(f"refusing: --amp over {FSTV_AMP:g} needs an OK marked full_power (bench_jeff_ok.py)")
    lo = check_tx(a.hz, a.offset_hz, a.gain)
    frames = fps = None
    if a.video:
        frames, fps = fc.load_clip(a.video)
    fields = fc.Fields(FSTV_RATE, a.mode, frames=frames, fps=fps, motion=a.motion)
    n = fields.count(a.seconds)
    ident = id_track()
    secs = 2 * len(ident) / FS_TRACK + n * fields.field_s
    what = "clip" if a.video else ("moving card" if a.motion else "test card")
    print(f"fstv: {what}, {a.mode}, {n} fields of {fields.field_s * 1e3:.3f} ms, {secs:.1f} s on {a.hz} Hz"
          f" (LO {lo}), gain {a.gain} dB, amp {a.amp:g} ({20 * np.log10(a.amp / FSTV_AMP):+.1f} dB),"
          f" {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}"
          f"{f', own RX check {a.check:g} s' if a.check else ''}", flush=True)
    import k6_bench as kb
    chk = None
    with kb.ptt_lock():
        rx = {"rx_hz": a.hz - FSTV_CHECK_IF[a.mode], "rx_gain": a.check_gain, "rx_bw": FSTV_TX_BW} if a.check else {}
        setup(FSTV_RATE, tx_hz=lo, gain=a.gain, uri=a.uri, tx_bw=FSTV_TX_BW, **rx)
        if a.check:      # after the ID and a second of picture
            chk = AdvCheck(a.check, len(ident) / FS_TRACK + 1.0, a.uri, rate=FSTV_RATE)
            chk.start()
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
        try:
            secs, took = stream(None, FSTV_RATE, a.uri, rf=not a.rf_off, what="fstv", hz=a.hz,
                                chunks=fstv_chunks(ident, fields, n, amp=a.amp * 32767), secs=secs)
        finally:
            if a.check:
                park_rx(a.uri)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, gaps on air'})", flush=True)
    if chk is not None:
        fstv_check(chk, a.mode, a.out)


def fstv_check(chk, mode, out=None):
    """the Pluto's own capture of its picture through the reference receiver: a line, and with
    out PREFIX.png (twice size) and PREFIX.json"""
    import pluto_fstv_rx as fr
    chk.t.join(timeout=90)
    if chk.err or not chk.raw:
        print(f"fstv check: no capture ({chk.err or 'nothing read'})", flush=True)
        return None
    x = np.frombuffer(chk.raw, np.int16).astype(np.float32)
    r = fr.receive(x[0::2] + 1j * x[1::2], FSTV_RATE, mode, FSTV_CHECK_IF[mode])
    print("fstv check: " + fr.summary(r), flush=True)
    if out:
        if r["picture"] is not None:
            fr.write_png(out + ".png", r["picture"], 2)
        with open(out + ".json", "w") as f:
            json.dump({k: v for k, v in r.items() if k != "picture"}, f, indent=1)
    return r


def datv_chunks(ident, stream_obj, n, ahead=8, amp=AMP):
    """the MCW ID, n DATV-OFDM frames (30 strips each, 40.32 ms), the ID again: int16 IQ bytes at
    3.0 MS/s, pre-packed by a worker thread so video frames keep up with zero air gaps"""
    import queue
    import threading
    import pluto_datv as dv
    q = queue.Queue(maxsize=max(1, ahead))
    stop = threading.Event()

    def put(x):
        while not stop.is_set():
            try:
                q.put(x, timeout=0.2)
                return True
            except queue.Full:
                pass
        return False

    def work():
        packed = {}
        try:
            for k in range(n):
                i = stream_obj.picture(k)
                if i not in packed:
                    if len(packed) > 32:
                        packed.clear()
                    packed[i] = iq_bytes(stream_obj.frame_iq(k), amp)
                if not put(packed[i]):
                    return
            put(None)
        except BaseException as e:
            put(e)

    t = threading.Thread(target=work, name="datv-frames", daemon=True)
    t.start()
    try:
        yield from iq_chunks(ident, rate=dv.FS_TX)
        while True:
            x = q.get()
            if x is None:
                break
            if isinstance(x, BaseException):
                raise x
            yield x
    finally:
        stop.set()
        t.join(timeout=5)
    yield from iq_chunks(ident, rate=dv.FS_TX)


def cmd_datv(a):
    """digital fast-scan amateur TV (tools/pluto_datv.py: JL_FFT-matched 3 MS/s OFDM + Golay (24,12)
    + 4-color DXT1 strips, 13 cm only, under an OK that names the band, MCW ID first and last,
    AG7EW burnt into every frame)"""
    import pluto_datv as dv
    import pluto_fstv as fc
    import bench_jeff_ok as jo
    if not (0 < a.seconds <= FSTV_MAX_S):
        raise SystemExit(f"refusing: --seconds 0..{FSTV_MAX_S:g}")
    if not (0 <= a.check <= FSTV_CHECK_MAX_S):
        raise SystemExit(f"refusing: --check 0..{FSTV_CHECK_MAX_S:g} s")
    if a.video and a.motion:
        raise SystemExit("refusing: --video or --motion, not both")
    if TX_LO_MIN <= a.hz <= TX_LO_MAX:
        raise SystemExit("refusing: datv is for 13 cm")
    if not (0.05 <= a.amp <= FSTV_AMP_MAX):
        raise SystemExit(f"refusing: --amp 0.05..{FSTV_AMP_MAX:g} of the DAC's full scale")
    half = dv.HALF_BW
    if not (JEFF_OK and all(jo.allows(JEFF_OK, f) for f in (a.hz - half, a.hz + half))):
        raise SystemExit(f"refusing: the DATV signal ({a.hz} Hz +-{half}) must lie inside the job's OK"
                         " (bench_jeff_ok.py, e.g. a mini-13cm-* job id)")
    if a.amp > FSTV_AMP + 1e-9 and not (jo.entry(JEFF_OK) or {}).get("full_power"):
        raise SystemExit(f"refusing: --amp over {FSTV_AMP:g} needs an OK marked full_power (bench_jeff_ok.py)")
    lo = check_tx(a.hz, a.offset_hz, a.gain)
    frames = fps = None
    if a.video:
        frames, fps = fc.load_clip(a.video)
    if not (0 <= a.hold <= 50):
        raise SystemExit("refusing: --hold 0..50 passes")
    st = dv.DatvStream(frames=frames, fps=fps, motion=a.motion, hold=a.hold)
    n = st.count(a.seconds)
    ident = id_track()
    secs = 2 * len(ident) / FS_TRACK + n * st.frame_s
    what = "clip" if a.video else ("moving color card" if a.motion else "color card")
    hold_s = f", hold {a.hold} ({1.0 / (a.hold * st.frame_s):.1f} fps)" if a.hold else ""
    print(f"datv: {what}, OFDM+Golay+DXT1, {n} frames of {st.frame_s * 1e3:.2f} ms{hold_s}, {secs:.1f} s on {a.hz} Hz"
          f" (LO {lo}), gain {a.gain} dB, amp {a.amp:g} ({20 * np.log10(a.amp / FSTV_AMP):+.1f} dB),"
          f" clip {dv.CLIP_RMS:g} x RMS, {'RF OFF (rehearsal)' if a.rf_off else 'RF on'}"
          f"{f', own RX check {a.check:g} s' if a.check else ''}", flush=True)
    import k6_bench as kb
    chk = None
    with kb.ptt_lock():
        rx = {"rx_hz": a.hz - dv.CHECK_IF, "rx_gain": a.check_gain, "rx_bw": FSTV_TX_BW} if a.check else {}
        setup(dv.FS_TX, tx_hz=lo, gain=a.gain, uri=a.uri, tx_bw=FSTV_TX_BW, **rx)
        if a.check:
            chk = AdvCheck(a.check, len(ident) / FS_TRACK + 1.0, a.uri, rate=dv.FS_TX)
            chk.start()
        print(f"start {time.strftime('%H:%M:%S', time.gmtime())}Z", flush=True)
        try:
            secs, took = stream(None, dv.FS_TX, a.uri, rf=not a.rf_off, what="datv", hz=a.hz,
                                chunks=datv_chunks(ident, st, n, amp=a.amp * 32767), secs=secs)
        finally:
            if a.check:
                park_rx(a.uri)
    print(f"end {time.strftime('%H:%M:%S', time.gmtime())}Z: {secs:.1f} s of signal in {took:.1f} s"
          f" ({'kept up' if took < secs + 2.0 else 'SLOW: the link did not keep up, gaps on air'})", flush=True)
    if chk is not None:
        datv_check(chk, a.out)


def datv_check(chk, out=None):
    import pluto_datv as dv
    import pluto_fstv_rx as fr
    chk.t.join(timeout=90)
    if chk.err or not chk.raw:
        print(f"datv check: no capture ({chk.err or 'nothing read'})", flush=True)
        return None
    x = np.frombuffer(chk.raw, np.int16).astype(np.float32)
    r = dv.receive(x[0::2] + 1j * x[1::2], dv.FS_TX, dv.CHECK_IF)
    print("datv check: " + dv.summary(r), flush=True)
    if out:
        if r["picture"] is not None:
            fr.write_png(out + ".png", r["picture"], 2)
        with open(out + ".json", "w") as f:
            json.dump({k: v for k, v in r.items() if k != "picture"}, f, indent=1)
    return r


def cmd_steps(a):
    """the same audio at each TX gain in turn, each its own transmission (ID first and last), a
    pause between; the times go to --out (json) for a report against the receiver's log"""
    from scipy.io import wavfile
    gains = [float(g) for g in a.gains.split(",")]
    for g in gains:
        check_tx(a.hz, a.offset_hz, g)
    fs, x = wavfile.read(a.wav)
    x = np.asarray(x, float)
    if x.ndim > 1:
        x = x[:, 0]
    if np.max(np.abs(x)) > 1.5:
        x = x / 32768.0
    dev = full_scale_dev(x, a.dev, a.peak)
    track = audio_track(x, fs, dev, a.preemph)
    print(f"steps: {len(gains)} sends of {os.path.basename(a.wav)} ({len(x) / fs:.1f} s), peak deviation "
          f"{np.max(np.abs(x)) * dev:.0f} Hz before pre-emphasis, {np.max(np.abs(track)):.0f} Hz sent, "
          f"gains {a.gains} dB", flush=True)
    out = {"wav": os.path.abspath(a.wav), "hz": a.hz, "dev": dev, "peak": a.peak, "preemph": a.preemph,
           "steps": []}
    for g in gains:
        t0 = time.time()
        send(track, a.hz, a.offset_hz, g, a.rate, a.uri, not a.rf_off, f"steps gain {g:g}")
        out["steps"].append({"gain": g, "t0": t0, "t1": time.time()})
        if a.out:
            with open(a.out, "w") as f:
                json.dump(out, f, indent=1)
        time.sleep(a.pause)


# ---- relay: send on 70 cm while the RX hears a repeater's output ----
RELAY_MAX_S = 180            # one transmission (the IDs and the WAV): a repeater's time-out
RELAY_GAINS_MAX = 24         # sends in one run
RELAY_DIG_MIN = -50.0        # digital attenuation under GAIN_MIN at most (the DAC keeps ~3 LSB)
RELAY_RX_IF = 60_000         # the RX LO this far below --rx-hz (the DC spur off the channel)
RELAY_PRE_S, RELAY_POST_S = 1.5, 2.5      # the RX runs this long before and after each send


def relay_split(total):
    """a total TX gain (dB) -> (the AD9361's hardware gain, the digital level under it): the
    hardware takes all it can (its own noise falls with it), the samples take the rest"""
    hw = max(float(total), GAIN_MIN)
    return hw, float(total) - hw


def relay_levels(levels, t0, t1, floor_s=RELAY_PRE_S):
    """0.1 s carrier levels (dBFS) of one send's capture -> the floor before the send, the median
    while it was on air, and the share of that time the repeater's carrier stood 10 dB over the floor"""
    lv = np.asarray(levels, float)
    if not len(lv):
        return {"floor_dbfs": None, "on_dbfs": None, "carrier_share": 0.0}
    pre = lv[: max(1, int(floor_s * 10) - 2)]
    on = lv[int(t0 * 10): max(int(t0 * 10) + 1, int(t1 * 10))]
    floor = float(np.median(pre))
    return {"floor_dbfs": round(floor, 1), "on_dbfs": round(float(np.median(on)), 1) if len(on) else None,
            "carrier_share": round(float(np.mean(on > floor + 10)), 3) if len(on) else 0.0}


def relay_decode(wav, spec):
    """--decode MODE:PROFILE on one send's discriminator WAV -> list of packets (dicts)"""
    mode, _, prof = spec.partition(":")
    if mode != "pigfsk":
        raise SystemExit(f"relay --decode: unknown mode {mode} (pigfsk:PROFILE)")
    from modem import pigfsk
    x, fs = pigfsk.read_wav(wav)
    return pigfsk.report(pigfsk.decode(x, prof or "slow", fs))


def cmd_relay(a):
    """the same audio at each of --gains (total dB: the hardware down to GAIN_MIN, then digital,
    the signal --if-hz above the TX LO so its leak is off the channel), each its own
    transmission on --hz with the MCW ID first and last, while the Pluto's own RX hears --rx-hz
    (a repeater's output) through each send: a discriminator WAV per send beside --out (it stays
    on hamlet), the repeater's carrier level, and with --decode what came through, in --out"""
    from scipy.io import wavfile
    import k6_bench as kb
    gains = [float(g) for g in a.gains.split(",") if g.strip()]
    if not 0 < len(gains) <= RELAY_GAINS_MAX:
        raise SystemExit(f"relay: 1..{RELAY_GAINS_MAX} gains")
    for g in gains:
        hw, dig = relay_split(g)
        if dig < RELAY_DIG_MIN:
            raise SystemExit(f"relay: gain {g:g} is under {GAIN_MIN + RELAY_DIG_MIN:g} dB")
        check_tx(a.hz, a.offset_hz, hw, if_hz=a.if_hz)
    lo = check_tx(a.hz, a.offset_hz, relay_split(gains[0])[0], if_hz=a.if_hz)
    if not 70_000_000 <= a.rx_hz <= 6_000_000_000:
        raise SystemExit("relay: --rx-hz outside the AD9364's 70 MHz..6 GHz")
    if a.out and not a.out.endswith(".json"):
        raise SystemExit("relay: --out must end in .json")
    fs, x = wavfile.read(a.wav)
    x = np.asarray(x, float)
    if x.ndim > 1:
        x = x[:, 0]
    if np.max(np.abs(x)) > 1.5:
        x = x / 32768.0
    dev = full_scale_dev(x, a.dev, a.peak)
    ident = id_track()
    full = np.concatenate([ident, audio_track(x, fs, dev), ident])
    secs = len(full) / FS_TRACK
    if secs > RELAY_MAX_S:
        raise SystemExit(f"relay: one send would be {secs:.0f} s (IDs included), over {RELAY_MAX_S}")
    base = (a.out or os.path.join(os.getcwd(), "relay.json"))[:-5]
    rx_lo = a.rx_hz - RELAY_RX_IF
    out = {"wav": os.path.abspath(a.wav), "hz": a.hz, "tx_lo": lo, "if_hz": a.if_hz, "rx_hz": a.rx_hz,
           "rx_lo": rx_lo, "rx_gain": a.rx_gain, "dev": dev, "send_s": secs, "decode": a.decode, "sends": []}
    print(f"relay: {len(gains)} sends of {os.path.basename(a.wav)} ({secs:.1f} s with the IDs) on {a.hz} Hz,"
          f" {dev:.0f} Hz full scale, gains {a.gains} dB; RX on {a.rx_hz} Hz (LO {rx_lo}), gain {a.rx_gain}",
          flush=True)
    n_rx = int((RELAY_PRE_S + secs + RELAY_POST_S + 1.0) * a.rate)
    try:
        with kb.ptt_lock():
            setup(a.rate, tx_hz=lo, gain=relay_split(gains[0])[0], rx_hz=rx_lo, rx_gain=a.rx_gain,
                  uri=a.uri, rx_bw=400_000)
            for i, g in enumerate(gains):
                hw, dig = relay_split(g)
                put("out", PHY, "voltage0", "hardwaregain", f"{hw:.2f}", uri=a.uri)
                raw = f"{base}-{i:02d}.cs16"
                wav = f"{base}-{i:02d}.wav"
                with open(raw, "wb") as fh:
                    rd = subprocess.Popen(["iio_readdev", "-u", a.uri or URI, "-b", str(CHUNK), "-s", str(n_rx),
                                           RX_DEV, "voltage0", "voltage1"], stdout=fh, stderr=subprocess.PIPE)
                    t_rx = time.time()
                    time.sleep(RELAY_PRE_S)
                    t0 = time.time()
                    print(f"send {i}: gain {g:g} dB (hardware {hw:.2f}, digital {dig:.1f}) start"
                          f" {time.strftime('%H:%M:%S', time.gmtime(t0))}Z", flush=True)
                    s, took = stream(full, a.rate, a.uri, rf=not a.rf_off, what=f"relay gain {g:g}",
                                     level=np.array([10 ** (dig / 20)]), if_hz=a.if_hz, hz=a.hz)
                    t1 = time.time()
                    try:
                        err = rd.communicate(timeout=RELAY_POST_S + secs + 30)[1].decode(errors="replace").strip()
                    except subprocess.TimeoutExpired:
                        rd.kill()
                        err = "iio_readdev overran"
                snk = ChannelSink(wav, a.rx_hz, rx_lo, a.rate, 8000)
                with open(raw, "rb") as fh:
                    for chunk in iter(lambda: fh.read(4 * CHUNK), b""):
                        v = np.frombuffer(chunk[: len(chunk) // 4 * 4], np.int16).astype(np.float32)
                        snk(((v[0::2] + 1j * v[1::2]) / 2048.0).astype(np.complex64))
                snk.close()
                got = os.path.getsize(raw) // 4
                os.remove(raw)
                rec = {"gain": g, "hw_gain": hw, "digital_db": dig, "t0": t0, "t1": t1,
                       "utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0)), "kept_up": took < s + 2.0,
                       "rx_samples": got, "rx_short": got < n_rx * 0.98, "rx_err": err or None,
                       "wav": os.path.basename(wav)}
                rec.update(relay_levels(snk.levels, t0 - t_rx, t1 - t_rx))
                if a.decode:
                    rec["packets"] = relay_decode(wav, a.decode)
                out["sends"].append(rec)
                print(f"send {i}: gain {g:g}: repeater carrier {rec['carrier_share']:.0%} of the send"
                      f" (floor {rec['floor_dbfs']} dBFS, on {rec['on_dbfs']}), "
                      + (f"{len(rec['packets'])} packet(s) decoded" if a.decode else "no decode")
                      + ("" if rec["kept_up"] else ", TX SLOW") + (", RX SHORT" if rec["rx_short"] else ""),
                      flush=True)
                if a.out:
                    with open(a.out, "w") as f:
                        json.dump(out, f, indent=1)
                if i + 1 < len(gains):
                    time.sleep(a.pause)
    finally:
        tx_power(False, a.uri)
        park_rx(a.uri)


class AudioSink:
    """complex64 parts at IQ_FS_SAVE -> FM discriminator audio at fs, written to a WAV as it comes
    (no IQ kept), and the carrier level each 0.1 s (dBFS): rx --wav-only"""

    def __init__(self, path, fs=8000):
        import soundfile as sf
        from scipy import signal as sps
        self.sps, self.q = sps, IQ_FS_SAVE // fs
        self.wav = sf.SoundFile(path, "w", samplerate=fs, channels=1, subtype="PCM_16")
        self.hc = sps.firwin(255, 8000, fs=IQ_FS_SAVE)           # the channel
        self.zc = np.zeros(len(self.hc) - 1, complex)
        self.ha = sps.firwin(255, 0.45 * fs, fs=IQ_FS_SAVE)       # audio, before the decimation
        self.za = np.zeros(len(self.ha) - 1)
        self.last, self.k, self.acc, self.levels = 1 + 0j, 0, [], []

    def __call__(self, part):
        if not len(part):
            return
        x, self.zc = self.sps.lfilter(self.hc, 1.0, part.astype(complex), zi=self.zc)
        self.acc.extend(np.abs(x) ** 2)
        n10 = IQ_FS_SAVE // 10
        while len(self.acc) >= n10:
            self.levels.append(round(10 * np.log10(np.mean(self.acc[:n10]) + 1e-20), 1))
            del self.acc[:n10]
        d = np.angle(x * np.conj(np.concatenate([[self.last], x[:-1]]))) * IQ_FS_SAVE / (2 * np.pi)
        self.last = x[-1]
        a, self.za = self.sps.lfilter(self.ha, 1.0, d, zi=self.za)
        out = a[(-self.k) % self.q::self.q]
        self.k = (self.k + len(a)) % self.q
        self.wav.write(np.clip(out / WAV_FULL_DEV, -1, 1).astype(np.float32))

    def close(self):
        self.wav.close()


class StreamFir:
    """a decimating FIR over a stream: x in parts, h applied, every q-th output kept; the parts
    can be any size and the state carries over (only the kept outputs are computed)"""

    def __init__(self, h, q, dtype=np.complex64):
        self.h, self.q = np.asarray(h[::-1], np.float32), q
        self.tail, self.ph = np.zeros(len(h) - 1, dtype), 0

    def __call__(self, x):
        from numpy.lib.stride_tricks import sliding_window_view
        z = np.concatenate([self.tail, x.astype(self.tail.dtype)])
        L = len(self.h)
        w = sliding_window_view(z, L)[self.ph::self.q]
        y = w @ self.h if len(w) else np.zeros(0, z.dtype)
        self.ph += len(w) * self.q - (len(z) - (L - 1))
        self.tail = z[len(z) - (L - 1):]
        return y


class ChannelSink:
    """int16 IQ at rate, centred on lo_hz -> one FM channel at hz: mixed down, filtered to 32 kS/s,
    discriminated, 8 kHz audio to a WAV and the carrier level each 0.1 s (rx --channels: several of
    these share one capture). Only the kept samples of each filter are computed, so six channels
    run in real time on hamlet"""
    FS1 = 32_000

    def __init__(self, path, hz, lo_hz, rate=RATE, fs=8000):
        from math import gcd

        import soundfile as sf
        from scipy import signal as sps
        self.hz, self.off, self.rate = int(hz), int(hz) - int(lo_hz), rate
        if rate % self.FS1 or self.FS1 % fs:
            raise SystemExit(f"rx --channels: rate {rate} must be a multiple of {self.FS1}")
        if abs(self.off) > rate / 2 - 40e3:
            raise SystemExit(f"rx --channels: {hz} is {self.off / 1e3:+.1f} kHz from the LO {lo_hz}, "
                             f"outside +-{(rate / 2 - 40e3) / 1e3:.0f} kHz")
        self.mix = StreamFir(sps.firwin(601, 8000, fs=rate), rate // self.FS1)    # the channel, +-8 kHz
        self.aud = StreamFir(sps.firwin(127, 0.45 * fs, fs=self.FS1), self.FS1 // fs, np.float32)
        p = rate // gcd(rate, abs(self.off) or rate)                            # the LO table's period
        self.tab = np.exp(-2j * np.pi * self.off * np.arange(p) / rate).astype(np.complex64)
        self.n, self.last, self.acc, self.levels = 0, np.complex64(1), np.zeros(0, np.float32), []
        self.wav = sf.SoundFile(path, "w", samplerate=fs, channels=1, subtype="PCM_16")

    def __call__(self, iq):
        """iq: complex64 at rate, scaled as the Decimator's (full scale 1.0)"""
        lo = self.tab[(self.n + np.arange(len(iq))) % len(self.tab)]
        self.n = (self.n + len(iq)) % len(self.tab)
        x = self.mix(iq * lo)
        if not len(x):
            return
        self.acc = np.concatenate([self.acc, (np.abs(x) ** 2).astype(np.float32)])
        n10 = self.FS1 // 10
        k = len(self.acc) // n10 * n10
        for v in self.acc[:k].reshape(-1, n10).mean(axis=1):
            self.levels.append(round(10 * np.log10(float(v) + 1e-20), 1))
        self.acc = self.acc[k:]
        d = np.angle(x * np.conj(np.concatenate([[self.last], x[:-1]]))) * self.FS1 / (2 * np.pi)
        self.last = x[-1]
        self.wav.write(np.clip(self.aud(d.astype(np.float32)) / WAV_FULL_DEV, -1, 1))

    def close(self):
        self.wav.close()


class MultiSink:
    """one raw capture -> a ChannelSink each"""

    def __init__(self, sinks):
        self.sinks = sinks

    def __call__(self, chunk):
        x = np.frombuffer(chunk, np.int16).astype(np.float32)
        iq = ((x[0::2] + 1j * x[1::2]) / 2048.0).astype(np.complex64)
        for s in self.sinks:
            s(iq)

    def close(self):
        for s in self.sinks:
            s.close()


def channel_path(out, hz):
    """rx --channels: OUT.wav -> OUT_442.2500.wav for each channel"""
    return f"{out[:-4]}_{hz / 1e6:.4f}.wav"


def rx_channels(a):
    """rx OUT.wav --channels HZ,HZ,...: the LO at --hz, one WAV and levels json per channel"""
    hzs = [int(float(v)) for v in a.channels.split(",") if v.strip()]
    if not a.out.endswith(".wav"):
        raise SystemExit("rx --channels: OUT must end in .wav")
    for h in hzs:
        if abs(h - a.hz) < 15_000:
            raise SystemExit(f"rx --channels: {h} is within 15 kHz of the LO {a.hz} (its DC spur):"
                             " move --hz between channels")
    sinks = [ChannelSink(channel_path(a.out, h), h, a.hz, RATE, a.wav_rate) for h in hzs]
    ms = MultiSink(sinks)
    t0 = time.time()
    try:
        _, meta = capture(a.seconds, a.hz, a.gain, a.uri, sink=ms, raw=True, rx_bw=WIDE_BW)
    finally:
        ms.close()
    took = time.time() - t0
    for s in sinks:
        lv = np.array(s.levels) if s.levels else np.zeros(1)
        floor = float(np.percentile(lv, 10))
        m = dict(meta, hz=s.hz, lo_hz=int(a.hz), wav_rate=a.wav_rate, levels_dbfs_100ms=s.levels,
                 floor_dbfs=floor)
        with open(channel_path(a.out, s.hz) + ".json", "w") as f:
            json.dump(m, f)
        print(f"{channel_path(a.out, s.hz)}: {len(s.levels) / 10:.1f} s on {s.hz} Hz"
              f" ({s.off / 1e3:+.1f} kHz from the LO), floor {floor:.1f} dBFS, carrier (floor + 20 dB)"
              f" on {float(np.mean(lv > floor + 20)):.0%}")
    print(f"{len(sinks)} channels in {took:.1f} s for {a.seconds:.0f} s of capture"
          f" ({'kept up' if took < a.seconds + 10 else 'SLOW: samples may have been dropped'})")


def cmd_rx(a):
    if a.channels:
        return rx_channels(a)
    if a.wav_only:
        if not a.out.endswith(".wav"):
            raise SystemExit("rx --wav-only: OUT must end in .wav")
        snk = AudioSink(a.out, a.wav_rate)
        try:
            _, meta = capture(a.seconds, a.hz, a.gain, a.uri, sink=snk)
        finally:
            snk.close()
        lv = np.array(snk.levels) if snk.levels else np.zeros(1)
        floor = float(np.percentile(lv, 10))
        meta.update(wav_rate=a.wav_rate, levels_dbfs_100ms=snk.levels, floor_dbfs=floor)
        with open(a.out + ".json", "w") as f:
            json.dump(meta, f)
        print(f"{a.out}: {len(snk.levels) / 10:.1f} s on {a.hz} Hz, FM audio at {a.wav_rate} Hz only"
              f" (no IQ kept), floor {floor:.1f} dBFS, carrier (floor + 20 dB) on"
              f" {float(np.mean(lv > floor + 20)):.0%}")
        return
    y, meta = capture(a.seconds, a.hz, a.gain, a.uri)
    base = a.out
    if base.endswith(".wav"):
        from modem import k6, sdr
        d = sdr.fm_demodulate(y, IQ_FS_SAVE, FS_TRACK, bw_hz=8000.0)
        k6._write(base, d / WAV_FULL_DEV, FS_TRACK)
        base = base[:-4] + ".cf32"
    y.tofile(base)
    with open(base + ".json", "w") as f:
        json.dump(meta, f)
    m = measure(y)
    print(f"{a.out}: {len(y) / IQ_FS_SAVE:.1f} s on {a.hz} Hz at {IQ_FS_SAVE} complex64 ({base}),"
          f" floor {m['floor_dbfs']:.1f} dBFS, signal on {m['share']:.0%}, {kept_up(meta['took_s'], a.seconds)}")


def cmd_cue(a):
    import pluto_parrot
    a.what = f"cue {os.path.basename(a.wav)}"
    pluto_parrot.cue(a, wav_track(a), a.rate)


def cmd_parrot(a):
    import pluto_parrot
    pluto_parrot.run(a)


def cmd_tnc(a):
    import pluto_minilink
    pluto_minilink.run(a)


def cmd_measure(a):
    iq, meta = read_cap(a.cap)
    m = measure(iq, meta.get("fs", IQ_FS_SAVE))
    if m["offset"] is None:
        print(f"no signal 20 dB over the floor ({m['floor_dbfs']:.1f} dBFS; on {m['share']:.1%} of the capture)")
        return
    hz = meta.get("hz", HZ)
    print(f"carrier {m['offset']:+.0f} Hz from {hz} ({m['offset'] / hz * 1e6:+.2f} ppm), peak deviation "
          f"{m['dev']:.0f} Hz, level {m['level_dbfs']:.1f} dBFS over a floor of {m['floor_dbfs']:.1f}, "
          f"signal on {m['share']:.0%} of the capture")


def lines(iq, fs=IQ_FS_SAVE, span_hz=10000.0, bin_hz=10.0, top=5):
    """-> (floor_dbfs, [(offset Hz, dB over the floor, level dBFS)]): the strongest narrow lines
    within +-span_hz of the capture's centre, from power spectra of bin_hz resolution averaged over
    the capture (Hann, half overlap). A steady carrier far under measure()'s 20 dB in 16 kHz still
    stands up here: each 10 Hz bin holds 1/1600 of that noise. Peaks are local maxima at least
    5 bins apart; the floor is the median bin within the span."""
    n = int(round(fs / bin_hz))
    if len(iq) < n:
        n = len(iq)
    w = np.hanning(n).astype(np.float32)
    acc = np.zeros(n)
    k = 0
    for i in range(0, len(iq) - n + 1, n // 2):
        acc += np.abs(np.fft.fft(iq[i:i + n] * w)) ** 2
        k += 1
    p = np.fft.fftshift(acc / max(k, 1)) / (np.sum(w) ** 2)
    f = np.fft.fftshift(np.fft.fftfreq(n, 1.0 / fs))
    sel = np.abs(f) <= span_hz
    p, f = p[sel], f[sel]
    db = 10 * np.log10(np.maximum(p, 1e-30))
    floor = float(np.median(db))
    out = []
    for i in np.argsort(db)[::-1]:
        if len(out) >= top:
            break
        if any(abs(i - j) < 5 for j, _, _ in out):
            continue
        out.append((int(i), float(db[i] - floor), float(db[i])))
    return floor, [(float(f[i]), over, lv) for i, over, lv in out]


def cmd_peaks(a):
    iq, meta = read_cap(a.cap)
    fs = meta.get("fs", IQ_FS_SAVE)
    hz = meta.get("hz", HZ)
    floor, pk = lines(iq, fs, a.span, a.bin)
    txt = ", ".join(f"{o:+.0f} Hz {d:.1f} dB" for o, d, _ in pk)
    print(f"{os.path.basename(a.cap)}: lines within +-{a.span:.0f} Hz of {hz} ({a.bin:g} Hz bins,"
          f" floor {floor:.1f} dBFS): {txt}")


def cmd_cal(a):
    iq, meta = read_cap(a.cap)
    m = measure(iq, meta.get("fs", IQ_FS_SAVE))
    if m["offset"] is None:
        raise SystemExit("no signal in the capture to calibrate on")
    ref = a.ref_hz or meta.get("hz", HZ)
    xo_used = meta.get("xo") or XO_NOMINAL
    off = m["offset"] + (meta.get("hz", HZ) - ref)
    xo = xo_from(off, ref, xo_used)
    print(f"carrier read {off:+.0f} Hz from {ref} ({off / ref * 1e6:+.2f} ppm) with xo {xo_used}: "
          f"crystal {xo} Hz ({(xo / XO_NOMINAL - 1) * 1e6:+.2f} ppm from nominal)")
    if a.save:
        c = {"xo": xo, "measured_utc": meta.get("utc"), "ref_hz": ref, "offset_hz": round(off, 1),
             "xo_used": xo_used, "cap": os.path.abspath(a.cap)}
        os.makedirs(os.path.dirname(cal_path()), exist_ok=True)
        with open(cal_path(), "w") as f:
            json.dump(c, f, indent=1)
        print(f"saved {cal_path()}: every later command sets xo_correction {xo}")


# ---- chan: the channelizer on the Pluto's own ARM (tools/pluto_chan/) ----
CHAN_ALLOWED = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pluto_chan", "allowed.sha256")
CHAN_REMOTE = "/tmp/pluto_chan"
# the RX DMA buffer read straight from /dev/iio:deviceN (iio_readdev hands each sample to a callback,
# a third of an A9 core at 2.4 MS/s): find cf-ad9361-lpc, enable I and Q of RX1 only, start it
CHAN_DEV_SETUP = ("for d in /sys/bus/iio/devices/iio:device*; do [ \"$(cat $d/name)\" = " + RX_DEV
                  + " ] && D=$d; done; N=${D##*/}; echo 0 > $D/buffer/enable;"
                  " for c in $D/scan_elements/*_en; do echo 0 > $c; done;"
                  " echo 1 > $D/scan_elements/in_voltage0_en; echo 1 > $D/scan_elements/in_voltage1_en;"
                  f" echo {CHUNK} > $D/buffer/length; echo 1 > $D/buffer/enable")
CHAN_CLEAN = ("killall pluto_chan iio_readdev pluto-fpga-source 2>/dev/null; sleep 1;"
              " for d in /sys/bus/iio/devices/iio:device*; do [ \"$(cat $d/name)\" = " + RX_DEV
              + " ] && echo 0 > $d/buffer/enable; done; true")
SSH_OPTS = ["-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null", "-o", "LogLevel=ERROR",
            "-o", "ConnectTimeout=10", "-o", "PubkeyAuthentication=no", "-o", "NumberOfPasswordPrompts=1"]


def chan_allowed(path):
    """the binary's sha256 must be listed in tools/pluto_chan/allowed.sha256 (on main): a queued job
    names the file, but only a reviewed build goes onto the Pluto, which could otherwise key its TX"""
    import hashlib
    h = hashlib.sha256(open(path, "rb").read()).hexdigest()
    ok = set()
    if os.path.exists(CHAN_ALLOWED):
        for line in open(CHAN_ALLOWED):
            if line.strip() and not line.startswith("#"):
                ok.add(line.split()[0].lower())
    if h not in ok:
        raise SystemExit(f"chan: {os.path.basename(path)} (sha256 {h[:16]}...) is not in {CHAN_ALLOWED}")
    return h


def ssh_cmd(uri, remote):
    """ssh to the Pluto over its USB Ethernet (stock firmware: root / analog, from $PLUTO_PASS)"""
    import tempfile
    host = (uri or URI).split(":", 1)[1] if (uri or URI).startswith("ip:") else None
    if not host:
        raise SystemExit("chan: needs an ip: URI (the Pluto's USB Ethernet)")
    fd, ask = tempfile.mkstemp(prefix="pluto_ask_", suffix=".sh")
    os.write(fd, b"#!/bin/sh\necho \"${PLUTO_PASS:-analog}\"\n")
    os.close(fd)
    os.chmod(ask, 0o700)
    env = dict(os.environ, SSH_ASKPASS=ask, SSH_ASKPASS_REQUIRE="force", DISPLAY=os.environ.get("DISPLAY", ":0"))
    return ["ssh"] + SSH_OPTS + [f"root@{host}", remote], env, ask


def ssh_run(uri, remote, stdin=None, timeout=60):
    cmd, env, ask = ssh_cmd(uri, remote)
    try:
        return subprocess.run(cmd, input=stdin, capture_output=True, env=env, timeout=timeout, check=False,
                              stdin=None if stdin is not None else subprocess.DEVNULL)
    finally:
        os.unlink(ask)


def cmd_chan(a):
    """the channelizer on the Pluto: setup from here (as rx), the IQ read and split on the Pluto,
    only gated HamFLAC overs and levels back over the link"""
    import pluto_chan.pluto_chan as pc
    if a.probe:
        r = ssh_run(a.uri, "uname -a; grep -m1 -i 'model name\\|Processor' /proc/cpuinfo; nproc; free;"
                           " which iio_readdev; iio_readdev -h 2>&1 | head -3; cat /etc/os-release 2>/dev/null"
                           " | head -2; df -h /tmp | tail -1")
        print(r.stdout.decode(errors="replace") + r.stderr.decode(errors="replace"))
        return
    if not a.bin or not a.out:
        raise SystemExit("chan: BIN and OUTDIR (or --probe)")
    hzs = [int(float(v)) for v in a.channels.split(",") if v.strip()]
    if a.hz is None or not hzs:
        raise SystemExit("chan: --hz LO and --channels are required")
    if a.bins:
        return chan_bins(a, hzs, pc)
    for h in hzs:
        if abs(h - a.hz) < 15_000 or abs(h - a.hz) > RATE / 2 - 40e3:
            raise SystemExit(f"chan: {h} must be 15 kHz to {(RATE / 2 - 40e3) / 1e3:.0f} kHz from the LO {a.hz}")
    sha = chan_allowed(a.bin)
    import signal
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("chan: stopped (SIGTERM)"))   # the finally below runs
    ssh_run(a.uri, CHAN_CLEAN, timeout=30)       # a run cut short may have left one going (11-22 06:07Z)
    r = ssh_run(a.uri, f"rm -f {CHAN_REMOTE}; cat > {CHAN_REMOTE} && chmod 755 {CHAN_REMOTE} && sha256sum {CHAN_REMOTE}",
                stdin=open(a.bin, "rb").read())
    if r.returncode or sha not in r.stdout.decode():
        raise SystemExit(f"chan: upload failed: {(r.stdout + r.stderr).decode(errors='replace').strip()}")
    print(f"chan: {os.path.basename(a.bin)} ({sha[:16]}...) in the Pluto's RAM at {CHAN_REMOTE}")
    os.makedirs(a.out, exist_ok=True)
    setup(RATE, rx_hz=a.hz, rx_gain=a.gain, uri=a.uri, rx_bw=WIDE_BW)
    n = int(a.seconds * RATE)
    run = (f"THREADS={int(a.threads)} A1MODE={int(a.a1mode)} NSAMP={n} {CHAN_REMOTE} -f {a.hz} {RATE} "
           + " ".join(str(h) for h in hzs))
    if a.reader == "readdev":
        remote = f"iio_readdev -b {CHUNK} -s {n} {RX_DEV} voltage0 voltage1 | {run}"
    else:                                        # the IIO buffer's own device: no copy through a pipe
        remote = CHAN_DEV_SETUP + f"; {run} < /dev/$N; R=$?; echo 0 > $D/buffer/enable; exit $R"
    cmd, env, ask = ssh_cmd(a.uri, remote)
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=env)
    try:
        res = pc.write_stream(p.stdout, a.out, hzs, t0)
        err = p.stderr.read().decode(errors="replace").strip()
        rc = p.wait(timeout=30)
    finally:
        if p.poll() is None:
            p.kill()
        os.unlink(ask)
        park_rx(a.uri)
        ssh_run(a.uri, CHAN_CLEAN + f"; rm -f {CHAN_REMOTE}", timeout=30)
    took = time.time() - t0
    meta = {"lo_hz": int(a.hz), "rate": RATE, "threads": a.threads, "a1mode": a.a1mode, "reader": a.reader, "gain": a.gain, "rx_bw": WIDE_BW, "bin_sha256": sha,
            "seconds": a.seconds, "took_s": round(took, 1), "pluto_stderr": err, "rc": rc,
            "utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0)), **res}
    with open(os.path.join(a.out, "chan.json"), "w") as f:
        json.dump(meta, f, indent=1)
    print(err)
    print(f"chan: {a.seconds:.0f} s in {took:.1f} s on {len(hzs)} channels, {res['overs']} overs,"
          f" {res['bytes']} bytes ({res['bytes'] / max(a.seconds, 1):.0f} B/s)"
          f" ({'kept up' if took < a.seconds * 1.03 + 10 else 'SLOW: the Pluto did not keep up'})")
    if rc:
        raise SystemExit(f"chan: the Pluto side exited {rc}")


# ---- sotto: SOTTO TRX heard and decoded on the Pluto's own ARM (tools/pluto_sotto/) ----
SOTTO_REMOTE = "/tmp/pluto_sotto"
SOTTO_IF = 50_000         # the RX LO this far under the channel: its leak and the DC spur off it
SOTTO_CLEAN = CHAN_CLEAN.replace("killall pluto_chan", "killall pluto_sotto pluto_chan")


def play_wav(path):
    """the talk on this computer's speaker, while the listening goes on"""
    import shutil
    player = next((x for x in ("paplay", "aplay") if shutil.which(x)), None)
    if player is None:
        print("sotto: no paplay or aplay here: the talk is only in its file", flush=True)
        return
    subprocess.Popen([player, path], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def cmd_sotto(a):
    """SOTTO TRX's listener: setup from here (as rx: the TX LO down), the IQ read, demodulated and
    decoded on the Pluto, only what it heard back over the link. Receive only"""
    import signal

    import pluto_sotto.pluto_sotto as ps
    sha = chan_allowed(a.bin)                    # the one list of programs the Pluto may be given
    if a.seconds < 0:
        raise SystemExit("sotto: --seconds is 0 (until Ctrl-C) or more")
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("sotto: stopped (SIGTERM)"))   # the finally below runs
    lo, n = a.hz - SOTTO_IF, int(a.seconds * RATE)
    ssh_run(a.uri, SOTTO_CLEAN, timeout=30)
    r = ssh_run(a.uri, f"rm -f {SOTTO_REMOTE}; cat > {SOTTO_REMOTE} && chmod 755 {SOTTO_REMOTE} && sha256sum {SOTTO_REMOTE}",
                stdin=open(a.bin, "rb").read())
    if r.returncode or sha not in r.stdout.decode():
        raise SystemExit(f"sotto: upload failed: {(r.stdout + r.stderr).decode(errors='replace').strip()}")
    setup(RATE, rx_hz=lo, rx_gain=a.gain, uri=a.uri)
    cmd, env, ask = ssh_cmd(a.uri, f"iio_readdev -b {CHUNK} {RX_DEV} voltage0 voltage1"      # (ends with the listener)
                                   f" | {SOTTO_REMOTE} {lo} {RATE} {a.hz} {n}")
    print(f"sotto: listening on {a.hz / 1e6:.4f} MHz, gain {a.gain} dB, "
          + (f"for {a.seconds:.0f} s" if n else "until Ctrl-C"), flush=True)
    end, rc, t0 = None, None, time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=env)
    try:
        end = ps.keep(p.stdout, a.out, a.hz, t0, say=lambda x: print(x, flush=True),
                      heard=play_wav if a.play else None)
        rc = p.wait(timeout=30)
    except KeyboardInterrupt:
        print("sotto: stopped")
    finally:
        if p.poll() is None:
            p.kill()
        os.unlink(ask)
        park_rx(a.uri)
        ssh_run(a.uri, SOTTO_CLEAN + f"; rm -f {SOTTO_REMOTE}", timeout=30)
    if end is None:
        if rc is not None:
            raise SystemExit(f"sotto: the Pluto side stopped ({rc}): {p.stderr.read().decode(errors='replace').strip()}")
        return
    with open(os.path.join(a.out, "sotto.json"), "w") as f:
        json.dump({"hz": a.hz, "lo_hz": lo, "rate": RATE, "gain": a.gain, "bin_sha256": sha, "utc": ps.utc(t0), **end}, f, indent=1)
    slow = end["took_s"] > end["input_s"] * 1.03 + 2 or end["backlog_most"] > 0.9
    print(f"sotto: {end['talks']} talks in {end['input_s']:.0f} s; packets {end['packets_good']} good,"
          f" {end['packets_bad']} bad; {100 * end['cpu_s'] / max(end['input_s'], 0.1):.0f}% of one of the Pluto's cores"
          f" ({'SLOW: the Pluto did not keep up' if slow else 'kept up'})")


BIN_HZ = 50_000           # earshot's channelizer: 512 bins of 50 kHz over 25.6 MS/s, 100 kS/s each
BINS_SPAN = 9_900_000     # inside the 20 MHz RF filter it sets
RIQ_PORT = 9010
PRODUCER_REMOTE = "/tmp/pluto-fpga-source"


def bin_stream(hz, lo):
    """earshot's stream ID for a frequency: the nearest bin k (k * 50 kHz from the LO, k - 512 below
    it), plus one"""
    return round((hz - lo) / BIN_HZ) % 512 + 1


def chan_bins(a, hzs, pc):
    """chan --bins: earshot's FPGA channelizer splits the band in the Pluto's PL (fpga loaded it), its
    producer serves the bins on the Pluto, and pluto_chan -R there reads them from it over the
    loopback: the A9 only mixes, filters and demodulates 100 kS/s a channel. Overs back as usual."""
    import hashlib
    import signal
    import pluto_fw as pf
    want = pf.EARSHOT.get("producer")
    psha = hashlib.sha256(open(a.bins, "rb").read()).hexdigest()
    if not want or psha != want:
        raise SystemExit(f"chan: {os.path.basename(a.bins)} (sha256 {psha[:16]}...) is not the pinned earshot producer")
    for h in hzs:
        if abs(h - a.hz) > BINS_SPAN:
            raise SystemExit(f"chan: {h} is over {BINS_SPAN / 1e6:.1f} MHz from the LO {a.hz}")
    band = None
    if a.band:
        band = [int(float(v)) for v in a.band.split(",")]
        if len(band) != 2 or not band[0] < band[1]:
            raise SystemExit("chan: --band LO_HZ,HI_HZ")
    if a.hz < 300e6 and a.gain > 50:
        raise SystemExit("chan: VHF gain at most 50 (the big antenna clips the Pluto above it)")
    sha = chan_allowed(a.bin)
    ids = sorted({bin_stream(h, a.hz) for h in hzs})
    host = (a.uri or URI).split(":", 1)[1] if (a.uri or URI).startswith("ip:") else "192.168.2.1"
    signal.signal(signal.SIGTERM, lambda *_: sys.exit("chan: stopped (SIGTERM)"))
    ssh_run(a.uri, CHAN_CLEAN, timeout=30)
    for src, dst, h in ((a.bin, CHAN_REMOTE, sha), (a.bins, PRODUCER_REMOTE, psha)):
        r = ssh_run(a.uri, f"rm -f {dst}; cat > {dst} && chmod 755 {dst} && sha256sum {dst}",
                    stdin=open(src, "rb").read())
        if r.returncode or h not in r.stdout.decode():
            raise SystemExit(f"chan: upload of {os.path.basename(src)} failed: {(r.stdout + r.stderr).decode(errors='replace').strip()}")
    print(f"chan: pluto_chan ({sha[:16]}...) and the producer ({psha[:16]}...) in the Pluto's RAM; streams {ids}")
    os.makedirs(a.out, exist_ok=True)
    quiet(a.uri)
    # the producer refuses a sample-rate readback that is not exactly 25.6 MS/s, and the stored
    # crystal cal (xo_correction) makes it read 25599999 (kws-bins-1, 11-22): leave the AD9361 on
    # the nominal crystal and move the targets instead. With the crystal slow by e, the LO and the
    # sample clock both run slow by e, so a carrier on f shows at f * XO_NOMINAL / xo from the LO.
    put("dev", PHY, "xo_correction", XO_NOMINAL, uri=a.uri)
    c = load_cal()
    k = XO_NOMINAL / int(c["xo"]) if c else 1.0
    seen = [round(h * k) for h in hzs]
    ids = sorted({bin_stream(h, a.hz) for h in seen})
    remote = (f"{PRODUCER_REMOTE} --port {RIQ_PORT} --center {int(a.hz)} --gain {int(a.gain)}"
              f" --forward-streams {','.join(map(str, ids))} --seconds {int(a.seconds) + 10}"
              " > /tmp/pluto-fpga-source.log 2>&1 < /dev/null & P=$!;"
              + (f" BAND={band[0]},{band[1]}" if band else "")
              + f" NSAMP={int(a.seconds * 100_000)} {CHAN_REMOTE} -f -R {host}:{RIQ_PORT} {int(a.hz)} "
              + " ".join(str(h) for h in seen)
              + "; R=$?; kill $P 2>/dev/null; sleep 2; tail -20 /tmp/pluto-fpga-source.log >&2; exit $R")
    cmd, env, ask = ssh_cmd(a.uri, remote)
    t0 = time.time()
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, stdin=subprocess.DEVNULL, env=env)
    try:
        res = pc.write_stream(p.stdout, a.out, hzs, t0)
        err = p.stderr.read().decode(errors="replace").strip()
        rc = p.wait(timeout=30)
    finally:
        if p.poll() is None:
            p.kill()
        os.unlink(ask)
        ssh_run(a.uri, CHAN_CLEAN + f"; rm -f {CHAN_REMOTE} {PRODUCER_REMOTE}", timeout=30)
        park_rx(a.uri)
    took = time.time() - t0
    meta = {"lo_hz": int(a.hz), "source": "earshot bins", "streams": ids, "xo_scale": k, "gain": a.gain, "bin_sha256": sha,
            "producer_sha256": psha, "seconds": a.seconds, "took_s": round(took, 1), "pluto_stderr": err, "rc": rc,
            "utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0)), **res}
    with open(os.path.join(a.out, "chan.json"), "w") as f:
        json.dump(meta, f, indent=1)
    print(err)
    print(f"chan: {a.seconds:.0f} s in {took:.1f} s on {len(hzs)} channels from {len(ids)} bins, {res['overs']} overs,"
          f" {res['bytes']} bytes ({res['bytes'] / max(a.seconds, 1):.0f} B/s)")
    if rc:
        raise SystemExit(f"chan: the Pluto side exited {rc}")
    if res.get("secs", 0) < 0.5 * a.seconds:
        raise SystemExit(f"chan: only {res.get('secs', 0):.1f} s of {a.seconds:.0f} came back (the producer's log is above)")


def main(argv=None):
    ap = argparse.ArgumentParser(prog="tools/pluto_bench.py", description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--uri", default=None, help=f"libiio URI (default $PLUTO_URI or {URI})")
    ap.add_argument("--jeff-ok", metavar="JOB", default=None,
                    help="the bench job whose one-off OK outside 70 cm (tools/bench_jeff_ok.py) applies; the runner's to set")
    ap.add_argument("--as", dest="as_who", metavar="WHO",
                    help="act as bench holder WHO (sets $K6_BENCH_AS: no env prefix, so one allow rule fits)")
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("info")
    sub.add_parser("quiet")

    def tx_args(p):
        p.add_argument("--offset-hz", type=float, default=0.0,
                       help="a fine correction on top of the stored calibration (Hz; the LO moves by minus it)")
        p.add_argument("--gain", type=float, default=-60.0, help=f"TX attenuation, dB ({GAIN_MIN}..{GAIN_MAX})")
        p.add_argument("--rate", type=int, default=RATE)
        p.add_argument("--rf-off", action="store_true", help="stream with the TX LO powered down (rehearsal)")

    s = sub.add_parser("send")
    s.add_argument("wav")
    s.add_argument("--hz", type=int, default=HZ)
    s.add_argument("--dev", type=float, default=3000.0, help="peak deviation at full scale, Hz")
    s.add_argument("--peak", type=float, default=None, metavar="HZ",
                   help="scale the wav so its own peak is HZ (before --preemph), overriding --dev; "
                        "3000 matches k6_upload's F/1800 uploads")
    s.add_argument("--preemph", action="store_true", help="750 us pre-emphasis (voice)")
    s.add_argument("--ssb", choices=("usb", "lsb"), default=None,
                   help="single sideband instead of FM: --hz is the suppressed carrier (the dial), the "
                        "voice 300-2800 Hz above it (usb) or below (lsb); --dev, --peak, --preemph unused")
    tx_args(s)
    cu = sub.add_parser("cue", help="wait for one burst on --listen-hz (a module's CW 'ready' call), then send WAV")
    cu.add_argument("wav")
    cu.add_argument("--hz", type=int, default=HZ, help="where the WAV goes")
    cu.add_argument("--listen-hz", type=int, default=HZ, help="where the call comes (the K6's bench frequency)")
    cu.add_argument("--wait-s", type=float, default=900.0, help="how long to wait for the call")
    cu.add_argument("--delay-s", type=float, default=1.0, help="after the call ends, before the send")
    cu.add_argument("--min-s", type=float, default=None, help="shortest call, s (default: pluto_parrot.CUE_MIN_S)")
    cu.add_argument("--max-s", type=float, default=None, help="longest call, s (default: pluto_parrot.CUE_MAX_S)")
    cu.add_argument("--min-peak", type=float, default=0.0, help="weakest call, ADC peak of 2047 (the K6's: 63-66)")
    cu.add_argument("--rx-gain", type=int, default=10, help="RX gain, dB (manual; the K6 keys 5 W nearby)")
    cu.add_argument("--dev", type=float, default=3000.0, help="peak deviation at full scale, Hz")
    cu.add_argument("--peak", type=float, default=None, metavar="HZ", help="as send --peak")
    cu.add_argument("--preemph", action="store_true", help="750 us pre-emphasis (voice)")
    cu.add_argument("--fsk", default=None, metavar="TEXT",
                    help="the call is a link packet (tools/pluto_minilink.py) whose data has TEXT: a radio's go key")
    cu.add_argument("--repeat", type=int, default=1, help="send the WAV this many times after the call")
    cu.add_argument("--gap-s", type=float, default=20.0, help="between repeats, s")
    tx_args(cu)
    f = sub.add_parser("fsk24")
    f.add_argument("--rounds", type=int, default=20)
    f.add_argument("--sweep", action="store_true",
                   help="the sensitivity sweep for c/k6/mod/fsk24rx_sweep.c (use --gain -70)")
    f.add_argument("--follow", metavar="LOG", help="--sweep: time it from the K6 logger's 'fsk24 start' line")
    f.add_argument("--t0", help="--sweep: the module's start (epoch s), or 'now' (a rehearsal)")
    f.add_argument("--wait-s", type=float, default=900.0, help="--follow: how long to wait for the line")
    f.add_argument("--if-hz", type=float, default=SWEEP_IF,
                   help="--sweep: the signal this far above the TX LO (its leak off the channel)")
    tx_args(f)
    st = sub.add_parser("steps", help="the same audio at each of --gains in turn (a sensitivity ladder)")
    st.add_argument("wav")
    st.add_argument("--gains", required=True, help="TX gains in dB, comma separated, e.g. -70,-73,-76")
    st.add_argument("--hz", type=int, default=HZ)
    st.add_argument("--dev", type=float, default=3000.0, help="peak deviation at full scale, Hz")
    st.add_argument("--peak", type=float, default=None, metavar="HZ",
                    help="scale the wav so its own peak is HZ (before --preemph), overriding --dev; "
                         "3000 matches k6_upload's F/1800 uploads")
    st.add_argument("--preemph", action="store_true", help="750 us pre-emphasis (voice, FFSK)")
    st.add_argument("--pause", type=float, default=3.0, help="seconds between sends")
    st.add_argument("--out", help="the sends' gains and times (json), for modem.fsk24 report-steps")
    tx_args(st)
    st.set_defaults(gain=GAIN_MAX)
    rl = sub.add_parser("relay", help="WAV at each of --gains on --hz while the RX hears --rx-hz (a repeater's output)")
    rl.add_argument("wav")
    rl.add_argument("--gains", required=True, help="total TX gains in dB, comma separated (under -89.75: digital)")
    rl.add_argument("--hz", type=int, default=HZ)
    rl.add_argument("--rx-hz", type=int, required=True, help="the repeater's output frequency (receive only)")
    rl.add_argument("--rx-gain", type=int, default=20, help="RX gain, dB (manual)")
    rl.add_argument("--dev", type=float, default=3250.0, help="peak deviation at full scale, Hz")
    rl.add_argument("--peak", type=float, default=None, metavar="HZ", help="scale the wav so its own peak is HZ")
    rl.add_argument("--if-hz", type=float, default=SWEEP_IF, help="the signal this far above the TX LO")
    rl.add_argument("--decode", default=None, metavar="MODE:PROFILE", help="decode each send's WAV (pigfsk:slow)")
    rl.add_argument("--pause", type=float, default=3.0, help="seconds between sends")
    rl.add_argument("--out", default=None, help="NAME.json: the sends, levels and packets (WAVs beside it)")
    tx_args(rl)
    r = sub.add_parser("rx")
    r.add_argument("out", help="OUT.cf32, or OUT.wav (the FM discriminator; the .cf32 is kept beside it)")
    r.add_argument("--hz", type=int, default=HZ)
    r.add_argument("--seconds", type=float, default=10.0)
    r.add_argument("--gain", type=int, default=30, help="RX gain, dB (manual)")
    r.add_argument("--wav-only", action="store_true",
                   help="OUT.wav: stream the FM audio to the WAV and keep no IQ (long receive captures)")
    r.add_argument("--wav-rate", type=int, default=8000, choices=(8000, 16000, 24000, 48000),
                   help="--wav-only: the WAV's sample rate")
    r.add_argument("--channels", metavar="HZ,HZ,...", default=None,
                   help="FM audio only (as --wav-only) for each of these channels at once, all within"
                        " +-1.16 MHz of --hz (the LO; keep it 15 kHz or more off every channel):"
                        " OUT_<MHz>.wav and .json each. --wav-rate 8000 or 16000")
    ch = sub.add_parser("chan", help="FM channels split on the Pluto's ARM, gated HamFLAC overs back (tools/pluto_chan/)")
    ch.add_argument("bin", nargs="?", help="pluto_chan.armhf (its sha256 listed in tools/pluto_chan/allowed.sha256)")
    ch.add_argument("out", nargs="?", help="OUTDIR: <MHz>_<UTC>.flac a over, levels.json, overs.json, chan.json")
    ch.add_argument("--hz", type=int, required=False, default=None, help="the RX LO, between channels (required unless --probe)")
    ch.add_argument("--channels", default="", metavar="HZ,HZ,...")
    ch.add_argument("--seconds", type=float, default=60.0)
    ch.add_argument("--gain", type=int, default=50, help="RX gain, dB (manual)")
    ch.add_argument("--reader", choices=("dev", "readdev"), default="readdev",
                    help="readdev: iio_readdev into a pipe (default; any build); dev: pluto_chan reads"
                         " /dev/iio:deviceN itself (builds with NSAMP, 2026-11-22 06:20Z on)")
    ch.add_argument("--threads", type=int, default=2, help="worker threads on the Pluto (its A9 has 2 cores)")
    ch.add_argument("--a1mode", type=int, default=3, choices=(0, 1, 2, 3),
                    help="pluto_chan's first stage: 3 mix then one 63-tap stage (default, fastest on the Pluto),"
                         " 0 LO in a 9-tap triangle, 1 mix then boxcars, 2 none (a CPU floor)")
    ch.add_argument("--bins", metavar="PRODUCER",
                    help="read earshot's FPGA channelizer bins instead of raw IQ (pluto_fw.py fpga loads it): its"
                         " pluto-fpga-source, pinned in pluto_fw.py; the LO may be up to 9.9 MHz from each channel")
    ch.add_argument("--band", metavar="LO_HZ,HI_HZ",
                    help="with --bins: the heat map's range (band.json: the most active 50 kHz bins), default all 25.6 MHz")
    ch.add_argument("--probe", action="store_true", help="only report the Pluto's CPU, memory and iio_readdev")
    so = sub.add_parser("sotto", help="hear SOTTO TRX (the K6's or the Mini's sotto 1200 voice at 2400 baud), decoded"
                                      " on the Pluto's ARM: a WAV a talk (tools/pluto_sotto/)")
    so.add_argument("bin", help="pluto_sotto.armhf (its sha256 listed in tools/pluto_chan/allowed.sha256)")
    so.add_argument("out", help="OUTDIR: <MHz>_<UTC>.wav and .sotto a talk, talks.jsonl, packets.jsonl, levels.jsonl")
    so.add_argument("--hz", type=int, default=HZ)
    so.add_argument("--seconds", type=float, default=600.0, help="0: until Ctrl-C")
    so.add_argument("--gain", type=int, default=30, help="RX gain, dB (manual)")
    so.add_argument("--play", action="store_true", help="play each talk on this computer as it ends (paplay or aplay)")
    pa = sub.add_parser("parrot", help="send back each YSF or M17 sotto message heard (tools/pluto_parrot.py)")
    pa.add_argument("--hz", type=int, default=441_850_000)
    pa.add_argument("--minutes", type=float, default=20.0)
    pa.add_argument("--delay-s", type=float, default=2.0, help="after the burst ends, before the reply")
    pa.add_argument("--rx-gain", type=int, default=20, help="RX gain, dB (manual)")
    pa.add_argument("--max-replies", type=int, default=30)
    pa.add_argument("--save", metavar="DIR", help="keep each burst heard (cf32 at 240 kS/s)")
    tx_args(pa)
    pa.set_defaults(gain=-40.0)
    tn = sub.add_parser("tnc", help="the K6 and Mini's data link as a KISS modem on TCP (tools/pluto_minilink.py)")
    tn.add_argument("--kiss-port", type=int, required=True)
    tn.add_argument("--cmd-port", type=int, required=True)
    tn.add_argument("--hz", type=int, default=HZ)
    tn.add_argument("--minutes", type=float, default=10.0)
    tn.add_argument("--leave-after", type=float, default=0.0,
                    help="stop S seconds after the last program has left with nothing waiting (0: stay)")
    tn.add_argument("--rx-gain", type=int, default=20, help="RX gain, dB (manual)")
    tn.add_argument("--dev", type=float, default=3000.0, help="the data's deviation, Hz (the BK4829s were measured at 3 kHz)")
    tn.add_argument("--baud", type=lambda x: x if x == "auto" else int(x), default=2400,
                    help="the modem's rate both ways, for the rate trials (1200..9600; the link's own is 2400); "
                         "auto: every burst is tried at each of --gears, and the modem sends at the rate it "
                         "last heard packets at (2400 until then)")
    tn.add_argument("--gears", help="with --baud auto: the rates, commas between them (default 1200,2400,4800,6347)")
    tn.add_argument("--echo", action="store_true",
                    help="answer every burst that brought new data with one packet (\"AG7EW ECHO qq\") at the rate it sends at")
    tn.add_argument("--beacon", type=int, default=0, help="send this many full overs of its own, for a receiver under test")
    tn.add_argument("--beacon-after", type=float, default=0.0, help="seconds before the first of them")
    tn.add_argument("--out", help="the counts as JSON, when it stops")
    tn.add_argument("--heard", help="every new data packet heard, a JSON line each (utc, seq, data hex), appended")
    tn.add_argument("--copies", type=int, default=2, choices=(1, 2),
                    help="each packet sent this many times (the Mini's fast link: 1, mod/link.h LINK_COPIES)")
    tn.add_argument("--pre-next", type=int, default=None,
                    help="preamble bytes behind the chip's own 20 for every packet after an over's first "
                         "(mod/link.h LINK_PRE_NEXT); default: the whole 64 before each")
    tn.add_argument("--over-pkts", type=int, default=5, help="packets an over carries (1..24; the Mini's LINK_MANY_PKTS)")
    tn.add_argument("--wide", action="store_true",
                    help="take frames of up to 58 bytes and send those over 40 as wide packets (no call sign in "
                         "the packet: minilink.h ML_WIDE, the Mini's LINK_WIDE)")
    tn.add_argument("--gap-ms", type=float, default=0.0,
                    help="bare carrier between one copy and the next (0..300 ms): a radio sender's modem gap (the Mini's ~150)")
    tx_args(tn)
    tn.set_defaults(gain=-40.0)
    cw = sub.add_parser("cw", help="a keyed carrier (real CW) for a BFO receiver: TEXT at each of --levels")
    cw.add_argument("text", help="what to key; must carry AG7EW")
    cw.add_argument("--wpm", type=int, default=20, choices=range(5, 41), metavar="5..40")
    cw.add_argument("--levels", default="0", help="dB under --gain, comma separated: TEXT once at each")
    cw.add_argument("--hz", type=int, default=HZ)
    cw.add_argument("--if-hz", type=float, default=SWEEP_IF, help="the signal this far above the TX LO")
    cw.add_argument("--follow", metavar="LOG", help="start once LOG says 'say morse' (the module's start line)")
    cw.add_argument("--wait-s", type=float, default=300.0, help="--follow: how long to wait for the line")
    cw.add_argument("--delay-s", type=float, default=2.0, help="--follow: after the line, before keying")
    tx_args(cw)
    av = sub.add_parser("adv", help="Bluetooth LE style advertising packets named NAME (with AG7EW), for mod/btrx.c")
    av.add_argument("--name", default=ID_TEXT, help="the Complete Local Name; must carry AG7EW")
    av.add_argument("--hz", type=int, default=HZ)
    av.add_argument("--seconds", type=float, default=60.0, help=f"at most {ADV_MAX_S:g}")
    av.add_argument("--channels", default="37,38,39", help="whitening for these advertising channels, in turn")
    av.add_argument("--gap-ms", type=float, default=ADV_GAP_MS, help="nothing sent between packets this long")
    av.add_argument("--offset-hz", type=float, default=0.0)
    av.add_argument("--gain", type=float, default=-60.0, help=f"TX attenuation, dB ({GAIN_MIN}..{GAIN_MAX})")
    av.add_argument("--rf-off", action="store_true", help="stream with the TX LO powered down (rehearsal)")
    av.add_argument("--invert", action="store_true",
                    help="the packets' spectrum mirrored (a 1 sent low): which way round the receiver takes it")
    av.add_argument("--hard-edges", action="store_true",
                    help="switch each packet on and off on its first and last bit (before 12-12: no ramp, no extra bits)")
    av.add_argument("--check", type=float, default=0.0, metavar="S",
                    help=f"the Pluto's own RX reads S s of the packets back (0..{ADV_CHECK_MAX_S:g}; RX LO on --hz)")
    av.add_argument("--check-gain", type=int, default=ADV_CHECK_GAIN, help="--check: RX gain, dB")
    tv = sub.add_parser("fstv", help="fast-scan TV: the test card, the moving card or a clip (13 cm, under an OK)")
    tv.add_argument("--hz", type=int, required=True, help="the picture's carrier")
    tv.add_argument("--mode", choices=("am", "vsb", "nbfm", "color"), default="am")
    tv.add_argument("--seconds", type=float, default=60.0, help=f"of picture, at most {FSTV_MAX_S:g}")
    tv.add_argument("--motion", action="store_true", help="a square that moves across the card (16 steps)")
    tv.add_argument("--video", metavar="CLIP.npz", help="frames (n x 120 x 128 [x 3 RGB] uint8) and fps; AG7EW burnt in")
    tv.add_argument("--offset-hz", type=float, default=0.0)
    tv.add_argument("--gain", type=float, default=-60.0, help=f"TX attenuation, dB ({GAIN_MIN}..the OK's cap)")
    tv.add_argument("--amp", type=float, default=FSTV_AMP,
                    help=f"the picture's peak, a fraction of the DAC's full scale (default {FSTV_AMP:g}; up to"
                         f" {FSTV_AMP_MAX:g} only under an OK marked full_power)")
    tv.add_argument("--rf-off", action="store_true", help="stream with the TX LO powered down (rehearsal)")
    tv.add_argument("--check", type=float, default=0.0, metavar="S",
                    help=f"the Pluto's own RX reads S s back through tools/pluto_pluto_fstv_rx.py (0..{FSTV_CHECK_MAX_S:g})")
    tv.add_argument("--check-gain", type=int, default=FSTV_CHECK_GAIN, help="--check: RX gain, dB")
    tv.add_argument("--out", metavar="PREFIX", help="--check: PREFIX.png and PREFIX.json")
    dv = sub.add_parser("datv", help="digital FSTV (tools/pluto_datv.py: JL_FFT OFDM + Golay + DXT1, 13 cm)")
    dv.add_argument("--hz", type=int, required=True, help="the DATV carrier")
    dv.add_argument("--seconds", type=float, default=60.0, help=f"of video, at most {FSTV_MAX_S:g}")
    dv.add_argument("--motion", action="store_true", help="moving color card (16 steps)")
    dv.add_argument("--video", metavar="CLIP.npz", help="frames (n x 120 x 128 [x 3 RGB] uint8) and fps; AG7EW burnt in")
    dv.add_argument("--hold", type=int, default=0, metavar="N",
                    help="hold each video/motion picture for N 40.32 ms passes with a fixed frame_id"
                         " for tear-free Mini staging (e.g. 4 or 5; 0: off)")
    dv.add_argument("--offset-hz", type=float, default=0.0)
    dv.add_argument("--gain", type=float, default=-60.0, help=f"TX attenuation, dB ({GAIN_MIN}..the OK's cap)")
    dv.add_argument("--amp", type=float, default=FSTV_AMP,
                    help=f"the signal's peak, a fraction of the DAC's full scale (default {FSTV_AMP:g}; up to"
                         f" {FSTV_AMP_MAX:g} only under an OK marked full_power)")
    dv.add_argument("--rf-off", action="store_true", help="stream with the TX LO powered down (rehearsal)")
    dv.add_argument("--check", type=float, default=0.0, metavar="S",
                    help=f"the Pluto's own RX reads S s back through tools/pluto_datv.py (0..{FSTV_CHECK_MAX_S:g})")
    dv.add_argument("--check-gain", type=int, default=FSTV_CHECK_GAIN, help="--check: RX gain, dB")
    dv.add_argument("--out", metavar="PREFIX", help="--check: PREFIX.png and PREFIX.json")
    cp = sub.add_parser("chirp", help="chirp1: chirp packets for c/k6/mod/chirpcap.c (docs/k6-chirp.md)")
    cp.add_argument("--lin", action="store_true", help="the linear pass (chirpcap_lin: fmo and rf packets)")
    cp.add_argument("--rounds", type=int, default=None, help="rounds of the ladder (default modem.chirp's)")
    cp.add_argument("--follow", metavar="LOG", help="start once the K6 logger's file has 'chirp ready'")
    cp.add_argument("--wait-s", type=float, default=600.0, help="--follow: how long to wait for the line")
    cp.add_argument("--if-hz", type=float, default=SWEEP_IF, help="the signal this far above the TX LO")
    cp.add_argument("--out", metavar="PREFIX", help="with --follow: after the run, the K6's lines in parts"
                    " (PREFIX-00.txt ...) and the report (PREFIX.json)")
    tx_args(cp)
    cp.set_defaults(gain=-70.0)            # modem.chirp.BASE_GAIN
    pc = sub.add_parser("pigcap", help="pigcap: the 16-FSK on chirpcap's grid at a ladder of levels (docs/pigfsk.md)")
    pc.add_argument("--hz", type=int, required=True, help="where the K6 listens (chirpcap -D CAP_HZ)")
    pc.add_argument("--profile", default="fast", choices=("fast", "slow", "slower"))
    pc.add_argument("--rounds", type=int, default=None, help="rounds of the steps (3: chirpcap -D SLOTS=39)")
    pc.add_argument("--follow", metavar="LOG", help="the K6's log: start once it says 'chirp ready'")
    pc.add_argument("--wait-s", type=float, default=300.0)
    pc.add_argument("--out", help="--follow: the K6's lines as OUT-NN.txt and the report OUT.json")
    pc.add_argument("--if-hz", type=float, default=SWEEP_IF, help="the signal this far above the TX LO")
    tx_args(pc)
    fp = sub.add_parser("ft8", help="the receive-only FT8 sweep for c/k6/mod/ft8sweep.c (modem/ft8sweep.py)")
    fp.add_argument("--rounds", type=int, default=None, help="rounds of each block (default modem.ft8sweep's)")
    fp.add_argument("--follow", metavar="LOG", help="start once the K6 logger's file has 'ft8wf gain'")
    fp.add_argument("--wait-s", type=float, default=600.0, help="--follow: how long to wait for the line")
    fp.add_argument("--done-wait-s", type=float, default=400.0, help="--out: how long to wait for 'ft8wf done'")
    fp.add_argument("--no-check", action="store_true", help="skip the three check tones (no frequency correction)")
    fp.add_argument("--if-hz", type=float, default=SWEEP_IF, help="the signal this far above the TX LO")
    fp.add_argument("--out", metavar="PREFIX", help="PREFIX.plan.json (the plan, the check, the times); with"
                    " --follow, after the run the K6's lines in parts (PREFIX-00.txt ...) and the report (PREFIX.json)")
    tx_args(fp)
    fp.set_defaults(gain=-48.0)            # modem.ft8sweep.BASE_GAIN
    m = sub.add_parser("measure")
    m.add_argument("cap")
    pk = sub.add_parser("peaks", help="the strongest narrow lines in a capture (a weak steady carrier, an LO)")
    pk.add_argument("cap")
    pk.add_argument("--span", type=float, default=10000.0, help="Hz either side of the capture's centre")
    pk.add_argument("--bin", type=float, default=10.0, help="the spectrum's resolution, Hz")
    c = sub.add_parser("cal")
    c.add_argument("cap")
    c.add_argument("--ref-hz", type=int, default=None, help="the carrier's true frequency (default: the capture's)")
    c.add_argument("--save", action="store_true")
    a = ap.parse_args(argv)
    global JEFF_OK
    JEFF_OK = a.jeff_ok
    if a.as_who:
        os.environ["K6_BENCH_AS"] = a.as_who
    {
        "info": cmd_info,
        "quiet": cmd_quiet,
        "send": cmd_send,
        "fsk24": cmd_fsk24,
        "rx": cmd_rx,
        "peaks": cmd_peaks,
        "chan": cmd_chan,
        "sotto": cmd_sotto,
        "steps": cmd_steps,
        "measure": cmd_measure,
        "cal": cmd_cal,
        "parrot": cmd_parrot,
        "tnc": cmd_tnc,
        "cue": cmd_cue,
        "chirp": cmd_chirp,
        "ft8": cmd_ft8,
        "cw": cmd_cw,
        "adv": cmd_adv,
        "fstv": cmd_fstv,
        "datv": cmd_datv,
        "relay": cmd_relay,
        "pigcap": cmd_pigcap,
    }[a.cmd](a)


if __name__ == "__main__":
    main()
