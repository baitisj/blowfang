"""The armed-test helper (c/common/arm.h, docs/armed-tests.md; Jeff 2026-12-14: one way to arm a
hands-on test, so that one press starts it within seconds): the shared state machine on a PC
against a scripted radio (c/common/arm_host.c), and the K6's go module (c/k6/mod/keygo.c, on
c/k6/mod/arm_k6.h) on an emulated M0. The Mini's side runs in its own simulator
(radios/uv5rmini/system/emu_system.py --arm, .github/workflows/uv5rmini.yml)."""
import os
import re
import shutil
import subprocess
import sys

import pytest

sys.path.insert(0, os.path.dirname(__file__))
from test_k6_i2s import ROOT, START, need_clang, rssi_reg, run  # noqa: E402

COMMON = os.path.join(ROOT, "c", "common")
KEYGO = os.path.join(ROOT, "c", "k6", "mod", "keygo.c")
MORSE_AG7EW = 14            # elements: A .- G --. 7 --... E . W .--


@pytest.fixture(scope="module")
def host(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("needs a C compiler")
    exe = str(tmp_path_factory.mktemp("arm") / "arm_host")
    subprocess.run([cc, "-std=c99", "-O1", "-Wall", "-Wextra", "-Werror", "-I" + COMMON,
                    os.path.join(COMMON, "arm_host.c"), "-o", exe], check=True)

    def go(*args):
        out = subprocess.run([exe, *args], check=True, capture_output=True, text=True).stdout
        ev = [ln.split(" ", 2) for ln in out.splitlines()]
        return ev, int(out.strip().splitlines()[-1].split()[1]) if "rc" in out else None
    return go


def said(ev):
    return [(int(t), s) for k, t, *s in ev if k == "say" for s in s]


def screens(ev):
    return [s[0] for k, t, *s in ev if k == "screen"]


def test_key_go_after_the_screen_and_the_ready_line(host):
    ev, rc = host("cfg:dtmf=1,wait=20", "key:go:3000:3200")
    assert rc == 1
    first = [e[0] for e in ev].index("say")
    assert "screen" in [e[0] for e in ev[:first]]          # the screen before the ready line
    assert screens(ev)[0] == "TEST|ARMED|PRESS UP|OR DTMF 1"
    assert said(ev) == [(0, "ARM ready name=TEST go=UP dtmf=1 cue=0 wait_s=20"), (3200, "ARM go via=key s=3")]
    assert screens(ev)[-1] == "TEST|GO|RUNNING|"


def test_the_light_flashes_and_is_put_back(host):
    ev, rc = host("cfg:wait=3")
    lights = [(int(t), int(s[0])) for k, t, *s in ev if k == "light"]
    assert lights == [(0, 1), (600, 0), (1000, 1), (1600, 0), (2000, 1), (2600, 0), (3000, -1)]
    assert rc == 0 and said(ev)[-1] == (3000, "ARM no via=timeout")
    assert screens(ev)[-1] == "TEST|NO GO|NOTHING|SENT"


def test_a_key_held_at_the_arming_must_be_let_go_first(host):
    ev, rc = host("key:go:0:500", "key:go:2000:2100")
    assert rc == 1 and said(ev)[-1] == (2100, "ARM go via=key s=2")


def test_cancel_other_keys_and_the_cables_stop(host):
    ev, rc = host("key:other:500:600", "key:cancel:1000:1100")
    assert rc == 0 and said(ev)[-1] == (1100, "ARM no via=cancel")
    ev, rc = host("cfg:stop=2500")
    assert rc == 0 and said(ev)[-1] == (2500, "ARM no via=stop")


def test_dtmf_go_needs_the_right_digit_held(host):
    ev, rc = host("cfg:dtmf=1,wait=5", "dtmf:2:1000:2000", "dtmf:1:2500:2520")
    assert rc == 0 and said(ev)[-1][1] == "ARM no via=timeout"      # a wrong digit, a 20 ms blip
    ev, rc = host("cfg:dtmf=1", "dtmf:1:4000:4600")
    assert rc == 2 and said(ev)[-1] == (4020, "ARM go via=dtmf s=4")
    ev, rc = host("cfg:dtmf=-1,wait=5", "dtmf:1:1000:2000")
    assert rc == 0                                                   # no detector, no DTMF go


def test_cue_waits_for_a_clear_channel_and_sends_ag7ew(host):
    """a DTMF go from the Pluto (its carrier up to 9 s), then the cue: keyed only once the channel
    has been clear 1 s and 1.5 s more, AG7EW in Morse at 48 ms a unit"""
    ev, rc = host("cfg:dtmf=1,cue=1,hz=440850000", "rssi:-60:5000:9000", "dtmf:1:6000:6600")
    assert rc == 2
    tx = [(int(t), s[0]) for k, t, *s in ev if k == "tx"]
    tone = [(int(t), s[0]) for k, t, *s in ev if k == "tone"]
    assert tx[0][1] == "on" and tx[0][0] >= 9000 + 1000 + 1500 - 20 and tx[-1][1] == "off"
    ons = [t for t, s in tone if s == "on"]
    offs = [t for t, s in tone if s == "off"]
    assert len(ons) == MORSE_AG7EW and len(offs) == MORSE_AG7EW
    lens = [b - a for a, b in zip(ons, offs)]
    assert set(lens) == {48, 144}
    assert "".join("-" if n == 144 else "." for n in lens) == ".-" "--." "--..." "." ".--"
    assert said(ev)[-1][1] == "ARM cue rc=0"
    assert "TEST|GO|SENDING ID|" in screens(ev)


def test_cue_never_keys_over_a_busy_channel(host):
    ev, rc = host("cfg:dtmf=1,cue=1", "rssi:-60:0:99000", "key:go:100:200")
    assert rc == 1 and not [e for e in ev if e[0] == "tx"] and said(ev)[-1][1] == "ARM cue rc=-9"


def test_cable_out_screen_and_a_busy_channel_first(host):
    ev, rc = host("cfg:clear=-90,cable=1", "rssi:-50:0:4000", "key:go:6000:6100")
    assert rc == 1 and screens(ev)[0] == "TEST|ARMING|CHANNEL|BUSY"
    assert "TEST|ARMED|PULL CABLE|THEN UP" in screens(ev)
    t_ready = [t for t, s in said(ev) if s.startswith("ARM ready")][0]
    assert 4990 <= t_ready <= 5010


def test_ask_is_the_same_wait(host):
    ev, rc = host("cfg:ask=1,wait=10", "key:go:1000:1100", "key:go:4000:4100")
    assert [s for _, s in said(ev)][-2:] == ["ARM ask PLUG CABLE THEN", "ARM asked s=3"]
    assert screens(ev)[-1] == "TEST|PLUG CABLE|THEN|PRESS UP"


# ---- keygo on the K6 (an emulated M0, the module API as the image gives it) ----

def keygo(level=10, **kw):
    pytest.importorskip("unicorn")
    lcd, led, settings = {}, [], {}
    regs = {0x67: rssi_reg(-120), **kw.pop("regs", {})}
    ret, said_, regs, _ = run(regs, src=kw.pop("src", KEYGO), level=level, lcd=lcd, led=led,
                              settings=settings, count=2_000_000_000, **kw)
    return ret, said_, regs, lcd, led, settings


@need_clang
def test_keygo_key_go_with_its_screen_light_and_old_lines():
    ret, said_, regs, lcd, led, st = keygo(keys=((3_000_000, 3_100_000),))
    assert ret == 1, said_
    assert said_[:2] == ["ARM ready name=KEYGO go=any dtmf=1 cue=0 wait_s=2400", "keygo armed"], said_
    assert re.fullmatch(r"ARM go via=key s=[12]", said_[2]) and said_[3] == "keygo go", said_
    texts = [f["text"] for f in lcd["frames"]]
    assert ["KEYGO", "ARMED", "PRESS ANY KEY", "OR DTMF 1", "", ""] in texts
    assert texts[-1][:3] == ["KEYGO", "GO", "RUNNING"]
    assert len(led) >= 3 and led[-1][1] == 0                  # flashing, then dark
    assert [(i, v) for _, i, v, _ in st["log"]][:2] == [(0, -1), (0, 0)] and st["light"] == 2   # held on, put back
    assert not st.get("saves")


@need_clang
def test_keygo_dtmf_go_and_the_detector_put_back():
    import test_k6_c4fm as c4
    ret, said_, regs, *_ = keygo(regs={0x0B: c4.dtmf_reg((4_000_000, 4_020_000, 1), (5_000_000, 5_300_000, 1)),
                                       0x21: 0x1234, 0x24: 0x0042})
    assert ret == 1 and re.fullmatch(r"ARM go via=dtmf s=[34]", said_[2]), said_
    assert regs[0x21] == 0x1234 and regs[0x24] == 0x0042


@need_clang
def test_keygo_on_an_old_image_has_only_its_lines():
    ret, said_, *_ = keygo(level=4, keys=((2_000_000, 2_100_000),))
    assert ret == 1 and said_[1] == "keygo armed" and said_[-1] == "keygo go", said_


@need_clang
def test_keygo_builds_with_the_cue():
    from modem import k6mod
    code, _ = k6mod.build(KEYGO)
    cue, _ = k6mod.build(KEYGO, cflags=k6mod.CFLAGS + ["-DKEYGO_CUE=1"])
    assert len(code) < 4096 and len(cue) < 4096, (len(code), len(cue))
