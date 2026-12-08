#!/usr/bin/env python3
"""bench_hfp.py: hamlet's Bluetooth adapter as a stand-in Hands-Free headset for one of our radios'
Audio Gateway host (the UV-5R Mini's radios/uv5rmini/mod/hshost.c with mod/bt/hfp_ag.c), for the
bench runner's bt.hf step: the headset test with no hands.

  bench_hfp.py headset OUT.json --log FILE [--seconds S] [--start-pattern REGEX] [--start-wait S]
                                 [--adapter hci0] [--clip WAV] [--radio-opens]

It waits until the radio's module is up (--start-pattern in --log, the module's lines as the runner
writes them: "hag st=00000001", it looks for a headset), then:
  1. a pairing agent on BlueZ's D-Bus with no input and no output (Just Works), answering only our
     own radios (bench_ble.OURS);
  2. a classic discovery for the radio (its address in OURS, a name starting BLOWFANG MINI);
  3. RFCOMM to the radio's Audio Gateway (channel 2, its SDP record says so), with security asked,
     which pairs the two (the radio asks for authentication itself too);
  4. the Hands-Free side of HFP 1.7's service level connection: AT+BRSF, AT+CIND=?, AT+CIND?,
     AT+CMER (each must end in OK);
  5. AT+BVRA=1 (the headset's talk button), the radio opens the voice link (eSCO, CVSD), which the
     kernel's SCO socket takes (bound to the adapter's own address, so it wins over a PipeWire
     listener on any address; PipeWire's HFP profile is never asked: the RFCOMM is our own socket); the tool writes TONE_PLAN as 8 kHz 16-bit samples (the adapter
     codes CVSD on the air) and reads what the radio sends back (CVSD idle: near silence);
  6. AT+BVRA=0, the radio closes the voice link; RFCOMM closed; BlueZ forgets the radio.
With --radio-opens steps 5 and 6 come from the radio instead (its PTT; on the bench a module built
with -D HS_AUTO_TALK=N holds it for a while once): the tool sends no AT+BVRA, waits up to 60 s for
the radio's voice link, writes the tones (or the clip) into it and then silence until the radio
closes it (RADIO_TAIL_S at most), and expects the radio's own "+BVRA: 1" line among the answers.
With --listen the radio (mod/hsplay.c) opens the voice link itself to play a talk it heard on the
air: the tool sends no AT+BVRA, waits up to --listen-wait s for it, writes silence (the radio sends
one packet for each it gets), keeps what it hears (--heard-out), and passes on the radio's "hs play
sf=" and "hs play end" lines (with --play-hash, the decoded samples' hash the PC gives) and two or
more loud seconds heard.
With --clip the tool writes a speech clip instead of the tones (for mod/hssotto.c, which codes the
talk into sotto and sends it on the air after the stop: a Pluto's `tnc --heard` and hs_air.py check
that side).

It passes (exit 0) when every AT command got OK, the voice link came up, and the radio's own lines
show the service level connection ("hs ev ready"), the talk ("hs ev talk"), each second of voice
("hs pcm sec=N n=N rms=N peak=N lost=N": about 8000 samples a second, loud seconds during the
tones and a quiet one during the gap) and the stop ("hs ev stop"). OUT.json has the steps with
their times, the AT answers, the voice link's numbers, "pass" and "why".

Only our own radios: the agent answers only a device whose address is in OURS, and no other
address is written anywhere (bench_ble.mask). Bluetooth only: nothing on 70 cm. The adapter is
shared: it is never powered or reconfigured here; pairable is switched on for the job only if it
was off and put back; the agent is the job's own; at the end BlueZ forgets the radio, so no pairing
entry outlives the job.

Audio guard: other programs on hamlet have PipeWire streams (Jeff's Ragtime modem's are pinned to the
IC-7100's codec, but a stream that follows the default device would move with a new card), so the
tool reads PipeWire's cards and default sink/source before it starts (it does nothing if pactl
cannot be asked or a Bluetooth card is there already) and every 0.3 s while it runs; if a Bluetooth
card appears or a default moves, it shuts its sockets at once (voice link and RFCOMM end), forgets
the radio (the card goes with it) and fails with the reason. It changes nothing in PipeWire. The
radio's module is built -D HAG_DIAL_BACK=0 for this, so it never calls hamlet's own HFP profile.

It needs dbus-fast (bleak brings it: hamlet's venv ~/blowfang-work/venvs/ble), BlueZ 5.50 or later,
and an adapter that carries SCO over HCI. `selftest` checks the parts that need no Bluetooth.
SPDX-License-Identifier: MIT"""
import argparse
import asyncio
import contextlib
import json
import math
import os
import re
import select
import signal
import socket
import struct
import subprocess
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench_ble import OURS, mask, utc, wait_for  # noqa: E402

ROOT = "/org/blowfang/hf"
RADIO_NAME = "BLOWFANG MINI"
AG_CHANNEL = 2                                    # mod/bt/hfp_ag.c HAG_CHAN
HF_FEATURES = 8                                   # HFP: voice recognition activation (bit 3)
SECONDS_MAX = 900.0
RATE = 8000
SOL_BLUETOOTH, BT_SECURITY, BT_SECURITY_MEDIUM = 274, 4, 2
SOL_SCO, SCO_OPTIONS = 17, 1
# (Hz or 0 for silence, amplitude 0..1, seconds): two tones with a gap between them
TONE_PLAN = (
    (1000, 0.3, 3.0),
    (0, 0.0, 3.0),
    (400, 0.3, 3.0),
)
AT_SLC = (
    f"AT+BRSF={HF_FEATURES}",
    "AT+CIND=?",
    "AT+CIND?",
    "AT+CMER=3,0,0,1",
)
RE_PCM = re.compile(r"hs pcm sec=(\d+) n=(\d+) rms=(\d+) peak=(\d+) lost=(\d+)")
TALK_WAIT_S = 180.0                               # --talks: the most between one talk's end and the next
RADIO_TAIL_S = 30                                 # --radio-opens: silence after the plan, at most
LISTEN_MAX_S = 60                                 # --listen: the longest play listened to
SCO_SIZE = 48                                     # bytes written until the first packet comes in
AUDIO_EVERY_S = 0.3                               # the audio guard's look at PipeWire's cards
LOUD_RMS = 2000                                   # a tone at amplitude 0.3 is near 7000
QUIET_PART = 0.1                                  # the gap's second: under a tenth of the loudest


def log(msg):
    print(utc(), mask(msg), flush=True)


def forget(addr):
    with contextlib.suppress(OSError, subprocess.SubprocessError):
        r = subprocess.run(["bluetoothctl", "--timeout", "5", "devices"], capture_output=True, text=True, timeout=15)
        if addr in r.stdout.upper():
            subprocess.run(["bluetoothctl", "--timeout", "5", "remove", addr], capture_output=True, text=True,
                           timeout=15)


def goertzel(x, freq, rate=RATE):
    """Level of one frequency in samples x, as an rms amplitude."""
    if not x:
        return 0.0
    w = 2 * math.pi * freq / rate
    c = 2 * math.cos(w)
    s1 = s2 = 0.0
    for v in x:
        s1, s2 = v + c * s1 - s2, s1
    p = s1 * s1 + s2 * s2 - c * s1 * s2
    return math.sqrt(max(0.0, p)) * math.sqrt(2) / len(x)


def heard_summary(raw, rate=RATE):
    """What hamlet heard from the radio over SCO (16-bit little-endian), as numbers only: rms, and
    the 1 kHz and 400 Hz levels, each second (a -D HAG_TONE module sends 1 kHz)."""
    x = struct.unpack(f"<{len(raw) // 2}h", raw[: len(raw) // 2 * 2])
    secs = []
    for i in range(0, len(x), rate):
        part = x[i:i + rate]
        secs.append({
            "n": len(part),
            "rms": round(math.sqrt(sum(v * v for v in part) / len(part)), 1),
            "tone1k": round(goertzel(part, 1000, rate), 1),
            "tone400": round(goertzel(part, 400, rate), 1),
        })
    rms = math.sqrt(sum(v * v for v in x) / len(x)) if x else 0.0
    return {"got_rms": round(rms, 1), "heard_secs": secs}


def tone_pcm(plan=TONE_PLAN, rate=RATE):
    """the plan as 16-bit little-endian samples"""
    out = bytearray()
    n0 = 0
    for hz, amp, sec in plan:
        n = int(round(sec * rate))
        for i in range(n):
            v = amp * 32767 * math.sin(2 * math.pi * hz * (n0 + i) / rate) if hz else 0.0
            out += struct.pack("<h", int(round(v)))
        n0 += n
    return bytes(out)


CLIP_MAX_S = 20.0                                 # the radio's sotto module keeps 20 s of a talk
CLIP_PEAK = 0.5                                   # a clip is scaled to this of full scale


def clip_pcm(path, rate=RATE):
    """a speech clip (WAV, 16-bit mono, 8 or 16 kHz) as 8 kHz 16-bit little-endian samples, scaled
    to CLIP_PEAK and cut at CLIP_MAX_S (16 kHz is low-passed under 3.6 kHz and halved)"""
    import wave
    with wave.open(path, "rb") as w:
        if w.getnchannels() != 1 or w.getsampwidth() != 2 or w.getframerate() not in (rate, 2 * rate):
            raise SystemExit(f"--clip {path}: 16-bit mono at {rate} or {2 * rate} Hz only")
        fs = w.getframerate()
        x = list(struct.unpack(f"<{w.getnframes()}h", w.readframes(w.getnframes())))
    if fs == 2 * rate:                            # a windowed-sinc low-pass, then every second sample
        taps = 31
        h = []
        for k in range(taps):
            m = k - taps // 2
            sinc = 1.0 if m == 0 else math.sin(math.pi * 0.45 * m) / (math.pi * 0.45 * m)
            h.append(0.45 * sinc * (0.54 - 0.46 * math.cos(2 * math.pi * k / (taps - 1))))
        x = [sum(h[k] * x[i - k] for k in range(taps) if 0 <= i - k < len(x)) for i in range(0, len(x), 2)]
    x = x[:int(CLIP_MAX_S * rate)]
    peak = max((abs(v) for v in x), default=0) or 1
    g = CLIP_PEAK * 32767 / peak
    return struct.pack(f"<{len(x)}h", *(int(round(v * g)) for v in x))


def pactl(*args):
    """pactl's answer, or None when it cannot be asked"""
    try:
        r = subprocess.run(["pactl", *args], capture_output=True, text=True, timeout=5)
    except (OSError, subprocess.SubprocessError):
        return None
    return r.stdout if r.returncode == 0 else None


def bluez_cards(listing):
    """the Bluetooth cards in `pactl list cards short`"""
    return [ln.split()[1] for ln in listing.splitlines() if len(ln.split()) > 1 and "bluez" in ln.split()[1]]


def audio_state():
    """what the audio guard compares: default sink and source, the Bluetooth cards; None if pactl fails"""
    cards = pactl("list", "cards", "short")
    sink = pactl("get-default-sink")
    source = pactl("get-default-source")
    if cards is None or sink is None or source is None:
        return None
    return {"sink": sink.strip(), "source": source.strip(), "bluez": bluez_cards(cards)}


class AudioGuard:
    """Other programs on hamlet have PipeWire streams; one that follows the default device would move. If a
    Bluetooth card appears or a default moves while the test runs, everything stops at once (the
    sockets are shut, which ends the voice link and RFCOMM) and the radio is forgotten, which takes
    the card away again. Nothing in PipeWire is changed by the guard."""

    def __init__(self, before, look=audio_state):
        self.before, self.look = before, look
        self.tripped = None
        self.socks = []
        self._stop = threading.Event()
        self._t = threading.Thread(target=self._run, daemon=True)

    def start(self):
        self._t.start()

    def stop(self):
        self._stop.set()
        self._t.join(timeout=5)

    def hold(self, sock):
        self.socks.append(sock)
        if self.tripped:
            self._shut(sock)

    @staticmethod
    def _shut(sock):
        with contextlib.suppress(OSError):
            sock.shutdown(socket.SHUT_RDWR)
        with contextlib.suppress(OSError):
            sock.close()

    def check(self, now):
        if now is None:
            return "pactl could not be asked"
        if now["bluez"]:
            return "a Bluetooth card appeared in PipeWire"
        if now["sink"] != self.before["sink"] or now["source"] != self.before["source"]:
            return "PipeWire's default sink or source moved"
        return None

    def _run(self):
        while not self._stop.wait(AUDIO_EVERY_S):
            why = self.check(self.look())
            if why:
                self.tripped = why
                for s in self.socks:
                    self._shut(s)
                return


def at_done(buf):
    """an answer is complete with a final OK or ERROR line"""
    return "\r\nOK\r\n" in buf or "\r\nERROR\r\n" in buf


def read_text(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


RE_PLAY_END = re.compile(r"hs play end sf=(\d+) dec=(\d+)/(\d+) us under=(\d+) hash=([0-9A-Fa-f]{8})")   # (the radio prints it lowercase)


def listen_verdict(res, text, want_hash=None):
    """--listen: the radio played a talk it heard into the voice link; sets pass/why"""
    why = []
    m = RE_PLAY_END.search(text)
    secs = (res.get("sco") or {}).get("heard_secs") or []
    loud = [s for s in secs if s["rms"] >= LOUD_RMS / 8]
    res["play"] = ({"sf": int(m[1]), "dec_mean_us": int(m[2]), "dec_max_us": int(m[3]), "under": int(m[4]),
                    "hash": m[5].upper()} if m else None)
    res["heard_loud_secs"] = len(loud)
    if not res.get("at_ok"):
        why.append("an AT command did not end in OK, or the radio said +BVRA for a play")
    if not res.get("sco"):
        why.append("the voice link never came up on hamlet's side")
    if "hs play sf=" not in text:
        why.append("the radio never said 'hs play sf=' (no talk heard on the air)")
    if not m:
        why.append("the radio never said 'hs play end'")
    elif want_hash and m[5].upper() != want_hash.upper():
        why.append(f"decoded samples hash {m[5].upper()}, the PC's decoder gives {want_hash.upper()}")
    if len(loud) < 2:
        why.append(f"{len(loud)} loud seconds heard from the radio, not 2 or more")
    res["pass"] = not why
    res["why"] = "; ".join(why) if why else "paired, HFP up, the radio played the talk it heard"
    return res


def verdict(res, text, clip=False):
    """the radio's own lines against what the tool did; sets pass/why (with a clip: speech, so no
    quiet second is asked for, and a quarter of LOUD_RMS is loud enough)"""
    pcm = [tuple(int(x) for x in m) for m in RE_PCM.findall(text)]
    res["radio_pcm"] = [{"sec": p[0], "n": p[1], "rms": p[2], "peak": p[3], "lost": p[4]} for p in pcm]
    why = []
    if not res.get("at_ok"):
        why.append("an AT command did not end in OK")
    if not res.get("sco"):
        why.append("the voice link never came up on hamlet's side")
    if "hs ev ready" not in text:
        why.append("the radio never said 'hs ev ready'")
    if "hs ev talk" not in text:
        why.append("the radio never said 'hs ev talk'")
    if "hs ev stop" not in text:
        why.append("the radio never said 'hs ev stop'")
    if len(pcm) < 6:
        why.append(f"{len(pcm)} seconds of voice from the radio, not 6 or more")
    else:
        full = sorted(p[1] for p in pcm[1:-1]) or [0]
        mid = full[len(full) // 2]
        loud = max(p[2] for p in pcm)
        quiet = min(p[2] for p in pcm[1:-1] or pcm)
        res["radio_rate"], res["radio_loud"], res["radio_quiet"] = mid, loud, quiet
        if not 7000 <= mid <= 9000:
            why.append(f"{mid} samples a second from the radio, not about 8000")
        need = LOUD_RMS // 4 if clip else LOUD_RMS
        if loud < need:
            why.append(f"the loudest second was rms {loud}, under {need}")
        if not clip and quiet > loud * QUIET_PART:
            why.append(f"no quiet second (least rms {quiet} of {loud}): the gap was not heard")
    res["pass"] = not why
    res["why"] = "; ".join(why) if why else ("paired, HFP up, the clip came through, talk and stop" if clip
                                             else "paired, HFP up, the tones and the gap came through, talk and stop")
    return res


class Session:
    def __init__(self, o):
        self.o = o
        self.t0 = time.monotonic()
        self.res = {"radio": None, "steps": [], "at": [], "at_ok": False, "sco": None, "pass": False,
                    "why": "", "errors": [], "audio_before": None, "audio_after": None, "audio_guard": None}
        self.guard = None

    def step(self, what):
        t = round(time.monotonic() - self.t0, 2)
        self.res["steps"].append({"t": t, "what": mask(what)})
        log(what)


def rfcomm_and_voice(addr, own, sess, guard):
    """the blocking part (sockets): RFCOMM, the AT exchange, the voice link, the tones"""
    rf = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_STREAM, socket.BTPROTO_RFCOMM)
    guard.hold(rf)
    rf.setsockopt(SOL_BLUETOOTH, BT_SECURITY, struct.pack("BB", BT_SECURITY_MEDIUM, 0))
    rf.settimeout(40.0)
    sco = None
    try:
        try:
            rf.connect((addr, AG_CHANNEL))
        except OSError as e:
            sess.step(f"RFCOMM to channel {AG_CHANNEL} failed: {type(e).__name__} {e}")
            raise
        sess.step(f"RFCOMM up to channel {AG_CHANNEL} (paired)")
        buf = ""

        def at(cmd):
            nonlocal buf
            rf.sendall((cmd + "\r").encode())
            end = time.monotonic() + 10.0
            while not at_done(buf) and time.monotonic() < end:
                with contextlib.suppress(socket.timeout):
                    rf.settimeout(max(0.1, end - time.monotonic()))
                    d = rf.recv(256)
                    if not d:
                        break
                    buf += d.decode(errors="replace")
            ans, buf = buf, ""
            ok = "\r\nOK\r\n" in ans
            sess.res["at"].append({"cmd": cmd, "answer": ans.strip(), "ok": ok})
            return ok

        ok = all(at(c) for c in AT_SLC)
        sess.step("service level connection " + ("up" if ok else "FAILED"))
        sco = socket.socket(socket.AF_BLUETOOTH, socket.SOCK_SEQPACKET, socket.BTPROTO_SCO)
        guard.hold(sco)
        sco.bind(own or socket.BDADDR_ANY)          # (the adapter's own address: the kernel gives a
        #                                             voice link to the most exact listener, ahead of
        #                                             PipeWire's on any address)
        sco.listen(1)
        listen = getattr(sess.o, "listen", False)
        radio_opens = getattr(sess.o, "radio_opens", False) or listen
        if listen:                                  # the radio plays what it heard: we only listen
            pcm = b""
        else:                                       # (before the link: loading a clip took ~0.4 s)
            pcm = clip_pcm(sess.o.clip) if getattr(sess.o, "clip", None) else tone_pcm()
        wait_s = sess.o.listen_wait if listen else 60.0
        if radio_opens:                             # the radio's PTT opens it: no button from us
            sco.settimeout(wait_s)
        else:
            sco.settimeout(15.0)
            ok = at("AT+BVRA=1") and ok
        talks = o_talks(sess.o) if radio_opens and not listen else 1
        sess.res["sco_talks"] = []
        for k in range(talks):                      # --talks N: the radio's PTT opens it N times
            if k:
                sco.settimeout(TALK_WAIT_S)
            try:
                link, peer = sco.accept()
            except socket.timeout:
                if k:                               # a later talk never came
                    sess.step(f"no voice link for talk {k + 1} in {TALK_WAIT_S:g} s")
                    ok = False
                    break
                sess.step("no voice link from the radio in " + (f"{wait_s:g} s" if radio_opens else "15 s"))
                sess.res["at_ok"] = ok and (radio_opens or at("AT+BVRA=0"))
                return
            guard.hold(link)
            mtu = struct.unpack("H", link.getsockopt(SOL_SCO, SCO_OPTIONS, 2))[0] or 48
            sess.step(f"voice link up (SCO, {mtu} bytes a packet)")
            out = pcm                                   # with --radio-opens: then silence until the radio
            if radio_opens:                             # closes the link (its PTT let go), so the close is
                out = pcm + bytes(2 * RATE * (LISTEN_MAX_S if listen else RADIO_TAIL_S))  # the radio's
            sent = 0
            heard = bytearray()
            sizes = {}
            size = SCO_SIZE                             # written as the adapter delivers: the size of what
            link.setblocking(False)                     # came in last (PipeWire does the same), not the MTU
            t_next = time.monotonic()
            while sent < len(out) and not guard.tripped:
                wait = max(0.0, t_next - time.monotonic())
                ready, _, _ = select.select([link], [], [], wait)
                try:
                    if ready:                           # take everything the radio sent before writing
                        d = link.recv(mtu)
                        if not d:                       # the link closed (the radio reset or hung up)
                            sess.step("the radio closed the voice link" if radio_opens and sent >= len(pcm)
                                      else "the voice link closed under us")
                            break
                        heard += d
                        sizes[len(d)] = sizes.get(len(d), 0) + 1
                        size = max(2, min(len(d), mtu) & ~1)
                        continue
                    if time.monotonic() < t_next:
                        continue
                    link.send(out[sent:sent + size])
                    sent += size
                    t_next += size / 2 / RATE
                except (BlockingIOError, InterruptedError):
                    continue
                except OSError as e:
                    sess.step("the radio closed the voice link" if radio_opens and sent >= len(pcm)
                              else f"the voice link failed: {e}")
                    break
            if radio_opens and sent >= len(out):
                sess.step(f"the radio kept the voice link {(len(out) - len(pcm)) // (2 * RATE)} s past the plan")
            if getattr(sess.o, "heard_out", None):  # (hamlet's run folder only; talk 2 on: .2, .3 ...)
                with open(sess.o.heard_out + (f".{k + 1}" if k else ""), "wb") as f:
                    f.write(bytes(heard))
            got = len(heard)
            sco_k = {"mtu": mtu, "sent": sent, "got": got, "sizes_in": sizes}
            sco_k.update(heard_summary(bytes(heard)))
            sess.res["sco_talks"].append(sco_k)
            if not k:                                   # (the first talk's, as before --talks)
                sess.res["sco"] = sco_k
            sess.step(f"tones sent ({min(sent, len(pcm)) // 2} samples, then {max(0, sent - len(pcm)) // 2} "
                      f"of silence); heard {got // 2} back")
            if radio_opens:                             # the radio closes it (its PTT let go): read its lines
                rf.settimeout(1.0)
                with contextlib.suppress(OSError):
                    buf += rf.recv(256).decode(errors="replace")
                sess.res["radio_bvra"] = sess.res.get("radio_bvra", True) and "+BVRA: 1" in buf
                sess.res["radio_bvra0"] = sess.res.get("radio_bvra0", True) and "+BVRA: 0" in buf
                want = ("+BVRA" not in buf) if listen else sess.res["radio_bvra"]   # (a play is not a talk)
                sess.res["at"].append({"cmd": "(radio)", "answer": buf.strip(), "ok": want})
                buf = ""
                ok = ok and want
            else:
                ok = at("AT+BVRA=0") and ok
            with contextlib.suppress(OSError):
                link.close()
        sess.res["at_ok"] = ok
        time.sleep(2.0)
    finally:
        with contextlib.suppress(OSError):
            if sco:
                sco.close()
        with contextlib.suppress(OSError):
            rf.close()


def o_talks(o):
    """--talks, 1 when absent (older callers' namespaces)"""
    return max(1, int(getattr(o, "talks", 1) or 1))


async def bluez(o, sess):
    """agent and discovery on BlueZ (dbus-fast), then the sockets in a thread"""
    from dbus_fast import BusType, Variant
    from dbus_fast.aio import MessageBus
    from dbus_fast.errors import DBusError
    from dbus_fast.service import ServiceInterface, method

    loop = asyncio.get_running_loop()
    adapter_path = f"/org/bluez/{o.adapter}"

    def ours(path):
        return path.rsplit("/dev_", 1)[-1].replace("_", ":").upper() in OURS

    class Agent(ServiceInterface):
        def __init__(self):
            super().__init__("org.bluez.Agent1")

        @method()
        def Release(self):
            pass

        @method()
        def RequestConfirmation(self, device: "o", passkey: "u"):     # noqa: F821
            if not ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def RequestAuthorization(self, device: "o"):                  # noqa: F821
            if not ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def AuthorizeService(self, device: "o", uuid: "s"):           # noqa: F821
            if not ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def RequestPinCode(self, device: "o") -> "s":                 # noqa: F821
            if not ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")
            return "0000"

        @method()
        def Cancel(self):
            pass

    bus = await MessageBus(bus_type=BusType.SYSTEM).connect()
    agent = Agent()
    bus.export(ROOT + "/agent", agent)

    async def iface(path, name):
        obj = bus.get_proxy_object("org.bluez", path, await bus.introspect("org.bluez", path))
        return obj.get_interface(name)

    agents = await iface("/org/bluez", "org.bluez.AgentManager1")
    adapter = await iface(adapter_path, "org.bluez.Adapter1")
    manager = await iface("/", "org.freedesktop.DBus.ObjectManager")
    done = []
    try:
        if not await adapter.get_powered():          # (never switched here: the adapter is shared)
            sess.step("the adapter is off: nothing done")
            return
        was_pairable = await adapter.get_pairable()
        if not was_pairable:                        # pairable for this job only, put back at its end
            await adapter.set_pairable(True)
            done.append(lambda: adapter.set_pairable(False))
        await agents.call_register_agent(ROOT + "/agent", "NoInputNoOutput")
        done.append(lambda: agents.call_unregister_agent(ROOT + "/agent"))
        await agents.call_request_default_agent(ROOT + "/agent")
        await adapter.call_set_discovery_filter({"Transport": Variant("s", "bredr")})
        await adapter.call_start_discovery()
        done.append(lambda: adapter.call_stop_discovery())
        sess.step("looking for the radio (classic discovery)")
        addr = None
        end = loop.time() + 40.0
        while addr is None and loop.time() < end:
            for path, ifs in (await manager.call_get_managed_objects()).items():
                d = ifs.get("org.bluez.Device1")
                if not d or not path.startswith(adapter_path + "/"):
                    continue
                a = str(d["Address"].value).upper()
                if a in OURS and d.get("Name") and str(d["Name"].value).startswith(RADIO_NAME):
                    addr = a
            if addr is None:
                await asyncio.sleep(1.0)
        if addr is None:
            sess.step("the radio was not found in 40 s")
            return
        with contextlib.suppress(Exception):
            await adapter.call_stop_discovery()
        done.pop()
        sess.res["radio"] = addr
        sess.step(f"found {RADIO_NAME}")
        own = str(await adapter.get_address()).upper()
        try:
            await loop.run_in_executor(None, rfcomm_and_voice, addr, own, sess, sess.guard)
        except OSError as e:
            if not sess.guard.tripped:
                raise
            sess.res["errors"].append(mask(f"{type(e).__name__}: {e}"))
    finally:
        for undo in reversed(done):
            with contextlib.suppress(Exception):
                await undo()
        bus.disconnect()


def main_headset(o, run=None):
    if not wait_for(o.log, o.start_pattern, o.start_wait):
        res = {"radio": None, "steps": [], "at": [], "at_ok": False, "sco": None, "errors": [], "pass": False,
               "why": f"no /{o.start_pattern}/ from the radio in {o.start_wait:g} s"}
        json.dump(res, open(o.out, "w"), indent=1)
        log(f"FAIL: {res['why']}")
        return 1

    before = audio_state() if run is None else {"sink": "s", "source": "m", "bluez": []}
    if before is None or before["bluez"]:
        why = ("pactl could not be asked: the audio guard cannot watch, so nothing is done" if before is None
               else "a Bluetooth card is in PipeWire already: nothing is done")
        res = {"radio": None, "steps": [], "at": [], "at_ok": False, "sco": None, "errors": [], "pass": False,
               "why": why, "audio_before": before}
        json.dump(res, open(o.out, "w"), indent=1)
        log(f"FAIL: {why}")
        return 1

    async def go():
        sess = Session(o)
        sess.res["audio_before"] = before
        sess.guard = AudioGuard(before, audio_state if run is None else (lambda: before))
        sess.guard.start()
        task = asyncio.ensure_future((run or bluez)(o, sess))
        loop = asyncio.get_running_loop()
        for s in (signal.SIGTERM, signal.SIGINT):
            with contextlib.suppress(NotImplementedError, RuntimeError):
                loop.add_signal_handler(s, task.cancel)
        try:
            fin, _ = await asyncio.wait({task}, timeout=o.seconds)
            if not fin:                             # (a socket's own timeout is an error of the task's)
                task.cancel()
                sess.res["errors"].append(f"not done in {o.seconds:g} s")
                with contextlib.suppress(asyncio.CancelledError, Exception):
                    await task
            else:
                task.result()
        except asyncio.CancelledError:
            sess.res["errors"].append("stopped")
        except Exception as e:                      # noqa: BLE001 (BlueZ's and the sockets' errors, written down)
            sess.res["errors"].append(mask(f"{type(e).__name__}: {e}"))
        finally:
            sess.guard.stop()
            sess.res["audio_guard"] = sess.guard.tripped
            if sess.guard.tripped:
                log("AUDIO GUARD: " + sess.guard.tripped + "; stopped and forgetting the radio")
        return sess.res

    if run is None:
        for a in OURS:                              # (an old record of the radio makes BlueZ refuse it)
            forget(a)
    res = asyncio.run(go())
    if run is None:
        for a in OURS:
            forget(a)
        time.sleep(2.0)
        res["audio_after"] = audio_state()
    end = time.monotonic() + 20.0                   # the radio's last seconds and its stop line
    done_line = "hs play end" if getattr(o, "listen", False) else "hs ev stop"
    while time.monotonic() < end and done_line not in read_text(o.log) and res.get("sco"):
        time.sleep(1.0)
    if getattr(o, "listen", False):
        listen_verdict(res, read_text(o.log), o.play_hash)
    else:
        verdict(res, read_text(o.log), clip=bool(getattr(o, "clip", None)))
    if res.get("audio_guard"):
        res["pass"] = False
        res["why"] = "audio guard: " + res["audio_guard"] + "; " + res["why"]
    with open(o.out, "w") as f:
        json.dump(res, f, indent=1)
    log(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
    return 0 if res["pass"] else 1


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    h = sub.add_parser("headset")
    h.add_argument("out")
    h.add_argument("--log", required=True)
    h.add_argument("--seconds", type=float, default=240.0)
    h.add_argument("--start-pattern", default=r"hag st=00000001")
    h.add_argument("--start-wait", type=float, default=600.0)
    h.add_argument("--adapter", default="hci0")
    h.add_argument("--clip", help="a speech clip to write into the voice link instead of the tones (WAV, 16-bit mono, "
                                  "8 or 16 kHz, up to 20 s)")
    h.add_argument("--radio-opens", action="store_true",
                   help="the radio opens and closes the voice link itself (its PTT; -D HS_AUTO_TALK on the "
                        "bench): send no AT+BVRA")
    h.add_argument("--talks", type=int, default=1,
                   help="--radio-opens: the radio opens the voice link this many times (-D HS_AUTO_TALKS); "
                        "the clip goes into each")
    h.add_argument("--listen", action="store_true",
                   help="the radio plays a talk it heard on the air into the voice link (mod/hsplay.c): send no "
                        "AT+BVRA, wait --listen-wait s for its voice link, write silence, keep what is heard")
    h.add_argument("--listen-wait", type=float, default=240.0)
    h.add_argument("--heard-out", help="what was heard from the radio, raw 16-bit 8 kHz (keep it in the run folder); "
                                       "with --talks, talk 2 on goes to FILE.2, FILE.3 ...")
    h.add_argument("--play-hash", help="--listen: the hash the radio's 'hs play end' line must carry (PC decoder)")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "headset":
        if not 1 <= o.seconds <= SECONDS_MAX:
            ap.error(f"--seconds: 1 to {SECONDS_MAX:g}")
        if not re.fullmatch(r"hci\d{1,2}", o.adapter):
            ap.error("--adapter: hciN")
        if not 1 <= o.talks <= 8:
            ap.error("--talks: 1 to 8")
        if o.clip and not os.path.isfile(o.clip):
            ap.error(f"--clip {o.clip}: no such file")
    return o


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    pcm = tone_pcm()
    check("the tone plan is 9 s of 16-bit samples", len(pcm) == 2 * 9 * RATE)
    s = struct.unpack(f"<{len(pcm) // 2}h", pcm)
    check("tones at amplitude 0.3, the gap silent",
          9800 <= max(s[:3 * RATE]) <= 9831 and not any(s[3 * RATE:6 * RATE]))
    import tempfile
    import wave
    with tempfile.TemporaryDirectory() as d:
        p16 = os.path.join(d, "c16.wav")
        with wave.open(p16, "wb") as w:            # 1 s of 500 Hz + 6 kHz at 16 kHz
            w.setnchannels(1)
            w.setsampwidth(2)
            w.setframerate(2 * RATE)
            w.writeframes(struct.pack("<16000h", *(int(8000 * math.sin(2 * math.pi * 500 * i / 16000)
                                                         + 8000 * math.sin(2 * math.pi * 6000 * i / 16000))
                                                     for i in range(16000))))
        c = clip_pcm(p16)
        cx = struct.unpack(f"<{len(c) // 2}h", c)
    check("a 16 kHz clip comes out at 8 kHz, its 6 kHz gone, scaled to half of full scale",
          len(cx) == RATE and 16000 <= max(cx[100:-100]) <= 16400
          and goertzel(cx[100:-100], 500) > 50 * goertzel(cx[100:-100], 2000))
    h = heard_summary(pcm)
    check("heard: 1 kHz found in the first second, 400 Hz in the last, the gap silent",
          h["heard_secs"][0]["tone1k"] > 6000 > 100 > h["heard_secs"][0]["tone400"]
          and h["heard_secs"][8]["tone400"] > 6000 and h["heard_secs"][4]["rms"] == 0)
    check("AT answers end in OK or ERROR", at_done("\r\n+BRSF: 4\r\n\r\nOK\r\n") and at_done("\r\nERROR\r\n")
          and not at_done("\r\n+BRSF: 4\r\n"))
    good = "\n".join([
        "hag st=00000001",
        "hs ev ready",
        "hs ev talk",
        "hs pcm sec=1 n=7900 rms=6100 peak=9700 lost=0",
        "hs pcm sec=2 n=8000 rms=6900 peak=9800 lost=0",
        "hs pcm sec=3 n=8000 rms=6800 peak=9800 lost=0",
        "hs pcm sec=4 n=8000 rms=120 peak=600 lost=0",
        "hs pcm sec=5 n=8000 rms=90 peak=500 lost=0",
        "hs pcm sec=6 n=8000 rms=3000 peak=9000 lost=0",
        "hs pcm sec=7 n=8000 rms=6700 peak=9700 lost=0",
        "hs pcm sec=8 n=8000 rms=6600 peak=9700 lost=0",
        "hs ev stop",
    ])
    r = verdict({"at_ok": True, "sco": {"mtu": 48}}, good)
    check("a good run passes", r["pass"] and r["radio_rate"] == 8000 and r["radio_quiet"] == 90)
    r = verdict({"at_ok": True, "sco": {"mtu": 48}}, good.replace("rms=120", "rms=5000").replace("rms=90", "rms=5000"))
    check("no quiet second fails", not r["pass"] and "gap" in r["why"])
    r = verdict({"at_ok": True, "sco": {"mtu": 48}}, good.replace("n=8000", "n=4000"))
    check("half the samples fails", not r["pass"] and "8000" in r["why"])
    r = verdict({"at_ok": False, "sco": None}, "hs ev ready")
    check("no voice link fails", not r["pass"] and "voice link" in r["why"] and "OK" in r["why"])
    g = AudioGuard({"sink": "a", "source": "b", "bluez": []})
    check("the audio guard trips on a Bluetooth card", g.check({"sink": "a", "source": "b",
                                                               "bluez": ["bluez_card.X"]}) is not None)
    check("the audio guard trips on a moved default", g.check({"sink": "c", "source": "b", "bluez": []}) is not None)
    check("the audio guard trips when pactl fails", g.check(None) is not None)
    check("the audio guard is quiet when nothing changed", g.check({"sink": "a", "source": "b", "bluez": []}) is None)
    check("Bluetooth cards found in pactl's short list", bluez_cards(
        "46\talsa_card.usb-x\talsa\n57\tbluez_card.C2_46_4D_49_4E_02\tbluez5\n") == ["bluez_card.C2_46_4D_49_4E_02"])
    check("the agent's own address list is the radios'", all(re.fullmatch(r"([0-9A-F]{2}:){5}[0-9A-F]{2}", a)
                                                            for a in OURS))
    print("selftest " + ("FAIL" if bad else "ok"))
    return 1 if bad else 0


def main(argv=None):
    o = options(argv)
    if o.cmd == "selftest":
        return selftest()
    return main_headset(o)


if __name__ == "__main__":
    sys.exit(main())
