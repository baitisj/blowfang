"""The Rust vs C equivalence test for the UV-21 Pro base (sim/uv21/equiv.py; the plan "Blowfang:
from Rust to C, radio by radio", step 1). Written before any C, against the Rust port alone.

What must hold before the test can judge a C image:
- the Rust port run twice gives the same record, and the record is not empty: every segment of
  the script has RF traffic and panel commands, the cable lines say what the port says, and the
  gates (receive only, SPI flash read only, internal flash locked, the 42 frame resets) hold;
- the comparison catches a change in each kind of stream: a changed BK4829 init value (rf), a
  changed console word (uart), a changed text gamma (panel pixels), a changed wait (time);
- the gates catch a transmit setting, a PA bias, a TX switch, a flash write and an unlock, and a
  lost reset on the 42 frame, even when both images make the same mistake.
And, once radios/uv21/base exists (stage A on), the C base matches the Rust port."""
import copy
import os
import struct
import sys

import pytest

pytest.importorskip("unicorn")
sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
from sim.uv21 import equiv  # noqa: E402

SHORT = (("boot",), ("check", "boot"), ("wait", 1.0), ("check", "surf"))


@pytest.fixture(scope="module")
def rust():
    return equiv.image_rust()


@pytest.fixture(scope="module")
def rust_run(rust):
    return equiv.run_script(*rust)


def patched(image, find, put, count=1):
    assert image.count(find) == count, (find, image.count(find))
    return image.replace(find, put)


def test_the_rust_port_matches_itself_and_the_record_is_not_empty(rust, rust_run):
    again = equiv.run_script(*rust)
    assert equiv.compare(rust_run, again) == []
    r = rust_run
    assert r["gates"] == [] and r["kdh"] == {"partial": False, "broken": False, "42": True}
    assert r["stats"]["fast_bus"] and r["stats"]["spin_looks"] == 0
    for label, seg in zip(r["labels"], r["segments"]):
        st = seg["streams"]
        assert any(e[0] == "w" for e in st["rf"]), label
        if label != "kdh":                                  # (reset at once: nothing drawn)
            assert st["panel"], label
    seg = dict(zip(r["labels"], r["segments"]))
    boot = seg["boot"]["streams"]
    assert boot["uart"][0].startswith("blowfang uv21 port * build=* sclk_mhz=78")
    assert "rx_only=1 nor_read_only=1" in boot["uart"][0]
    assert boot["nor"] and boot["pins"]
    assert seg["boot"]["periph"]["SCB_VTOR"] == 0x08001000
    assert sum(1 for row in seg["surf"]["panel_px"] for c in row if c) > 5000
    assert "um abi=2 room=3000 stk=*" in seg["cable"]["streams"]["uart"]
    assert any(ln.startswith("fe rx path") for ln in seg["front end"]["streams"]["uart"])
    assert any(ln.startswith("user ") for ln in seg["typed frequency"]["streams"]["uart"])
    wake = seg["up and down"]["streams"]["uart"] + seg["wake and alive"]["streams"]["uart"]
    assert any(ln.startswith("wake 440.8500") for ln in wake)
    assert any(ln.startswith("alive surf") for ln in seg["wake and alive"]["streams"]["uart"])


def test_the_power_switch_lets_go_of_the_latch_the_same_way(rust):
    a = equiv.run_script(*rust, equiv.POWER_OFF)
    assert a["stats"]["halted"] and a["stats"]["latch"] == 0 and a["gates"] == []
    off = a["segments"][-1]["streams"]
    assert any(e[0] == "w" for e in off["rf"]) and off["pins"]       # the RF chip's GPIOs, the latch
    assert equiv.compare(a, equiv.run_script(*rust, equiv.POWER_OFF)) == []


def test_a_sense_line_reading_off_from_boot_is_not_trusted(rust):
    a = equiv.run_script(*rust, equiv.SENSE_OFF_AT_BOOT)
    assert "power_sense_ok=0" in a["segments"][0]["streams"]["uart"][0]
    assert not a["stats"]["halted"] and a["stats"]["latch"] == 1 and a["gates"] == []


def test_a_changed_rf_init_value_is_caught(rust):
    image, syms = rust
    a = equiv.run_script(image, syms, SHORT)
    # REG_37's stock init value 0x9D1F (test_uv21_port.py STOCK_INIT), one bit off
    b = equiv.run_script(patched(image, struct.pack("<H", 0x9D1F), struct.pack("<H", 0x9D1E)),
                         syms, SHORT)
    d = equiv.compare(a, b)
    assert any("[boot] rf differs" in x for x in d), d


def test_a_changed_console_word_is_caught(rust):
    image, syms = rust
    a = equiv.run_script(image, syms, SHORT)
    b = equiv.run_script(patched(image, b"calibration", b"calibratiox"), syms, SHORT)
    d = equiv.compare(a, b)
    assert any("[boot] uart differs" in x for x in d), d


def test_a_changed_text_gamma_is_caught_on_the_panel(rust):
    image, syms = rust
    a = equiv.run_script(image, syms, SHORT)
    gamma = bytes([0, 94, 129, 155, 176, 195, 212, 228, 242, 255])   # ui/font55.rs GAMMA
    b = equiv.run_script(patched(image, gamma, bytes([0, 95]) + gamma[2:]), syms, SHORT)
    d = equiv.compare(a, b)
    assert any("[surf] panel differs" in x for x in d), d
    assert any("[surf] panel:" in x and "pixels differ" in x for x in d), d


def test_a_changed_wait_is_caught(rust):
    # the image's own waits are behaviour (they set where SURF is when a key lands); only the CPU's
    # speed and its looks at the clock are free. Every microsecond wait made 7 us longer:
    image, syms = rust
    a = equiv.run_script(image, syms, SHORT)

    class Slow(equiv.Recorder):
        def _fast_us(self, uc, address, size, ud):
            self.cycles += 7 * (equiv.SCLK // 1_000_000)        # 7 us more on every wait
            return super()._fast_us(uc, address, size, ud)

    orig = equiv.Recorder
    equiv.Recorder = Slow
    try:
        b = equiv.run_script(image, syms, SHORT)
    finally:
        equiv.Recorder = orig
    assert equiv.compare(a, b), "a slower bus went unnoticed"


def test_the_gates_catch_what_must_never_happen(rust):
    image, syms = rust
    rec = equiv.Recorder(image, syms)
    rec.run_until_text("boot done\r\n", 60)
    assert rec.gates() == []
    for ev, want in ((("w", 0x30, 0x00F2), "REG_30"), (("w", 0x36, 0x00A2), "REG_36"),
                     (("w", 0x33, 0x0004), "REG_33")):
        rec.all_rf.append(ev)
        assert any(want in g for g in rec.gates()), ev
        rec.all_rf.pop()
    rec.nor_ops.append((0x06, None))
    assert any("nor_read_only" in g for g in rec.gates())
    rec.nor_ops.pop()
    rec.flash_writes.append((0x40022004, 0x45670123))                    # FLASH_UNLOCK key 1
    assert any("internal flash" in g for g in rec.gates())
    rec.flash_writes.pop()
    rec.flash_writes.append((0x40022000, 0x3))                           # wait states: allowed
    assert rec.gates() == []


def test_compare_fails_both_images_on_a_shared_mistake(rust_run):
    a, b = copy.deepcopy(rust_run), copy.deepcopy(rust_run)
    a["gates"] = b["gates"] = ["rx_only: REG_36=00a2 (not the idle 0022)"]
    assert len([x for x in equiv.compare(a, b) if x.startswith("gate broken")]) == 2
    a, b = copy.deepcopy(rust_run), copy.deepcopy(rust_run)
    a["kdh"]["42"] = b["kdh"]["42"] = False                              # no hands-free reflash
    assert any(x.startswith("kdh:") for x in equiv.compare(a, b))
    a, b = copy.deepcopy(rust_run), copy.deepcopy(rust_run)
    b["segments"][0]["periph"]["CRM_CFG"] ^= 1 << 16                     # the PLL off the crystal
    assert any("CRM_CFG" in x for x in equiv.compare(a, b))


def test_the_c_base_matches_the_rust_port(rust, rust_run):
    # the whole script needs SURF (stage C); stages A and B are held to their own parts of the
    # record by tests/test_uv21_base.py
    # (stage C: all of it but the cable question, which needs the module loader of stage D)
    stage = equiv.base_stage() or ""
    if stage < "C":
        pytest.skip("the C base is at stage %s; the whole script needs stage C" % stage)
    c = equiv.image_c()
    if stage == "C":
        d = equiv.compare(equiv.run_script(*rust, equiv.SCRIPT_SURF),
                          equiv.run_script(*c, equiv.SCRIPT_SURF), ("rust", "c"))
    else:
        d = equiv.compare(rust_run, equiv.run_script(*c), ("rust", "c"))
    assert d == [], "\n".join(d)
