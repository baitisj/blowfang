"""Two-chip SURF on the RT-950 Pro (radios/rt950/src/surf2.c) against the two modelled BK4829s of
radios/rt950/sim/rt950_sim.c: chip 1 sweeps all the time and never comes inside the guard round
chip 0, chip 0 listens with its audio open while the sweep goes on, carets come for stations
(a pulsing one too) while chip 0 plays another, the side keys jump and refine with chip 1 reading
the lens first, PTT stops the sweep and turns chip 1 off, monitor, hold, the demodulator on chip
0 only, the per-chip offset, and EXIT leaving both chips as the firmware had them. The guard is
shown to be what keeps a sweeping chip's desense out of the listener (a build with none opens
the squelch on an empty band). Needs make -C radios/rt950. SPDX-License-Identifier: GPL-3.0-or-later"""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT = os.path.join(ROOT, "radios", "rt950")
SIM = os.path.join(RT, "build", "rt950_sim")
NOGUARD = os.path.join(RT, "build", "rt950_sim_noguard")
pytestmark = pytest.mark.skipif(not os.path.exists(SIM), reason="needs make -C radios/rt950")

START = 440_850_000
GUARD = 25_000


def sim(*args, exe=SIM):
    """run the sim; returns (lines, summary dict, frames). A frame is (header dict, bins), each
    bin (hz, lvl, caret, flags)"""
    out = subprocess.run([exe, *map(str, args)], check=True, capture_output=True, text=True).stdout
    lines = out.splitlines()
    summary, frames = {}, []
    for ln in lines:
        w = ln.split()
        if w[0] == "view":
            head, msg = ln.split(" msg=", 1)
            hdr = dict(kv.split("=", 1) for kv in head.split()[1:])
            hdr["msg"] = msg
            frames.append((hdr, []))
        elif w[0] == "bin":
            frames[-1][1].append(tuple(int(x) for x in w[2:]))
        elif len(w) == 2 and not ln.startswith(("t=", "key ", "audio ", "ptt t=")):
            summary[w[0]] = w[1]
    return lines, summary, frames


def audio(lines):
    """[(ms, on, hz)] for each change of the speaker"""
    out = []
    for ln in lines:
        m = re.match(r"audio t=(\d+) (on|off) f=(\d+)", ln)
        if m:
            out.append((int(m.group(1)), m.group(2) == "on", int(m.group(3))))
    return out


def said(lines):
    return [ln.split(" say ", 1)[1] for ln in lines if " say " in ln]


def bin_near(bins, f):
    return min(range(len(bins)), key=lambda i: abs(bins[i][0] - f) if bins[i][0] else 1 << 40)


def test_sweeper_stays_out_of_the_guard_and_only_the_listener_plays():
    lines, s, _ = sim("--end", 10000, "--sig", f"{START}:-80", "--sig", "441200000:-70")
    assert int(s["guard_min"]) >= GUARD
    assert int(s["tunes1"]) > 1000               # chip 1 sweeps all the time
    assert int(s["tunes0"]) < 20                 # chip 0 tunes only for the start, the floor and EXIT
    assert s["c1_audio"] == "0"
    assert said(lines)[1] == "surf2 70cm 440.850 25k" and said(lines)[-1].startswith("end sw=")


def test_listener_plays_without_a_break_while_the_sweep_goes_on():
    # the K6 mutes for every sweep; here chip 0's audio opens once and stays open to EXIT
    lines, s, fr = sim("--end", 12000, "--sig", f"{START}:-80", "--dump", 2000, "--dump", 11000)
    a = audio(lines)
    assert a[0][1] and a[0][0] < 400 and a[0][2] == START
    assert a[1:] == [(a[1][0], False, START)] and a[1][0] >= 12000
    assert int(fr[1][0]["sweeps"]) - int(fr[0][0]["sweeps"]) >= 15
    assert fr[1][0]["audio"] == "1"


def test_carets_come_while_listening_even_for_a_pulser():
    # 441.203 steady and a 0.3 s in 1 s pulser at 440.500 (the 464.495 kind), while 440.850 plays
    lines, s, fr = sim("--end", 9000, "--sig", f"{START}:-80", "--sig", "441203000:-70",
                       "--sig", "440500000:-85:300:1000", "--dump", 8800)
    hdr, bins = fr[0]
    assert hdr["audio"] == "1" and len(audio(lines)) == 2
    for f in (441_203_000, 440_500_000):
        i = bin_near(bins, f)
        assert bins[i][2] > 0, f"no caret near {f}: {bins[i]}"
    c = bin_near(bins, START)
    assert bins[c][2] >= 64                      # chip 0's own station has its caret
    assert bins[c][3] == 1                       # and its bin is chip 0's level
    quiet = [b for b in bins if b[0] and b[3] == 0 and min(abs(b[0] - f) for f in (441_203_000, 440_500_000)) > 30000]
    assert all(b[2] == 0 for b in quiet)


def test_guard_bins_are_the_listeners_or_held():
    _, _, fr = sim("--end", 4000, "--sig", f"{START}:-80", "--dump", 3800)
    for hz, lvl, caret, fl in fr[0][1]:
        d = abs(hz - START)
        if d < GUARD:
            assert fl == (1 if d <= 12_500 else 2)
            assert lvl > 0
        else:
            assert fl == 0


def test_side_key_jumps_to_a_coarse_caret_and_refines_before_the_listener_goes():
    lines, s, fr = sim("--end", 12000, "--sig", "441203000:-70", "--sig", "440200000:-75",
                       "--key", "6000:A", "--key", "8000:M", "--key", "9000:A", "--dump", 9100)
    a = audio(lines)
    assert a[0] == (a[0][0], True, 441_200_000) and 6000 < a[0][0] < 6100
    assert any(x.startswith("sel 441.2000 -70 ") for x in said(lines))
    assert fr[0][0]["msg"] == "no peak"
    assert int(s["guard_min"]) >= GUARD


def test_side_key_down_and_no_peak():
    lines, _, fr = sim("--end", 9000, "--sig", "440200000:-75", "--key", "5000:B", "--key", "7000:B",
                       "--dump", 7050)
    a = audio(lines)
    assert a[0][2] == 440_200_000
    assert fr[0][0]["cen"] == "440200000" and fr[0][0]["msg"] == "no peak"


def test_the_guard_keeps_a_sweeping_chips_desense_out():
    # the model: chip 0 hears -90 dBm more while chip 1 is tuned within 15 kHz of it. An empty band
    lines, s, _ = sim("--end", 10000)
    assert audio(lines) == [] and int(s["guard_min"]) >= GUARD
    if os.path.exists(NOGUARD):
        lines, s, _ = sim("--end", 10000, exe=NOGUARD)
        assert audio(lines) and audio(lines)[0][1]        # the squelch opens on nothing
        assert int(s["guard_min"]) < 15000


def test_ptt_stops_the_sweep_and_turns_chip_1_off():
    lines, s, fr = sim("--end", 9000, "--sig", f"{START}:-80", "--key", "3000:P", "--key", "5000:p",
                       "--dump", 4000)
    assert fr[0][0]["ptt"] == "1" and fr[0][0]["audio"] == "0"
    assert s["ptt_traffic"] == "0"
    # (a key is read between frames: up to a few ms after it is pressed, now that SURF draws)
    assert any(re.fullmatch(r"ptt t=50\d\d c1hz=0 spk=0", ln) for ln in lines)
    a = audio(lines)
    assert [x[1] for x in a] == [True, False, True, False]
    assert 3000 <= a[1][0] < 3010 and 5000 < a[2][0] < 5050


def test_monitor_opens_the_listener_and_the_sweep_goes_on():
    lines, s, fr = sim("--end", 8000, "--key", "2000:*", "--dump", 3000, "--dump", 7000)
    a = audio(lines)
    assert a[0][1] and 2000 <= a[0][0] < 2050
    assert fr[0][0]["mon"] == "1"
    assert int(fr[1][0]["sweeps"]) > int(fr[0][0]["sweeps"])
    assert s["c0r4f"] == "3f3b"                  # chip 0's squelch put back at EXIT


def test_hold_stops_the_sweep():
    _, _, fr = sim("--end", 9000, "--key", "3000:0", "--dump", 4000, "--dump", 8000)
    assert fr[0][0]["hold"] == "1"
    assert fr[0][0]["sweeps"] == fr[1][0]["sweeps"]


def test_dsb_is_the_listeners_only():
    lines, s, fr = sim("--end", 6000, "--key", "2000:4", "--dump", 2100)
    assert fr[0][0]["mode"] == "DSB"
    assert s["c1_demod"] == "0"
    assert s["c0r3d"] == "0000" or s["c0r3d"] == "0"   # (put back as the sim started it: 0)


def test_per_chip_offset_is_measured():
    # chip 1's floor 6 dB hotter than chip 0's: chip 0's floor is chip 1's minus 6
    lines, _, fr = sim("--end", 4000, "--offset1", 6, "--dump", 3000)
    loff = int(said(lines)[0].split()[1])
    assert -6 <= loff <= -5                      # (REG_67 counts half dB; dBm rounds down)
    assert -128 <= int(fr[0][0]["floor"]) <= -127   # chip 0 really is at -127


def test_band_key_moves_both_chips_and_measures_again():
    lines, s, fr = sim("--end", 8000, "--key", "2000:N", "--dump", 6000)
    assert fr[0][0]["band"] == "GMRS" and fr[0][0]["cen"] == "465137500"
    assert said(lines).count("loff 0") == 2
    assert int(s["guard_min"]) >= GUARD


def test_exit_leaves_the_chips_as_the_firmware_had_them():
    _, s, _ = sim("--end", 5000, "--sig", f"{START}:-80", "--key", "1000:9", "--key", "2000:4")
    assert s["c0hz"] == str(START) and s["c1hz"] == "0"
    assert s["c0r47"] == "6142" and s["spk"] == "0"


@pytest.mark.skipif(not shutil.which("clang") or not shutil.which("make"), reason="needs clang")
def test_builds_for_the_at32f403a():
    out = subprocess.run(["make", "-s", "-C", RT, "target"], check=True, capture_output=True, text=True).stdout
    text = int(out.strip().splitlines()[-1].split()[0])   # size's text column
    assert text < 16384, out


def test_long_pound_is_tune_and_pound_enters():
    # the UV-21's TUNE on the RT-950 too (Jeff, 2026-11-24: "Those rules should apply to other
    # firmware variants"): as on the UV-21 the glue sends a held # as # | RT_LONG only (a short
    # one on its release); '*' is the point and # enters, so 446# centres CUSTOM on 446.000 as
    # wide as the band on screen (70 cm's 20 MHz: 16 kept)
    keys = ["1600:L#", "2000:4", "2100:4", "2200:6", "2300:#"]
    lines, s, fr = sim("--end", 6000, *[a for k in keys for a in ("--key", k)], "--dump", 2150, "--dump", 4000)
    typing, done = fr[0][0], fr[1][0]
    assert typing["tune"] == "446_" and typing["band"] == "70cm"
    assert "user 438.000 454.000" in said(lines)
    assert done["tune"] == "-" and done["band"] == "CUSTOM" and done["cen"] == "446000000"
    assert int(done["span"]) <= 10_000_000 and s["c0hz"] == str(START)   # (back where it began)


def test_band_reaches_custom_after_airband():
    # 70cm, then GMRS, MAR/WX, AIR and CUSTOM (the UHF TV band until TUNE sets one)
    lines, s, fr = sim("--end", 8000, *[a for t in range(4) for a in ("--key", f"{1000 + 300 * t}:N")],
                       "--dump", 5000)
    assert fr[0][0]["band"] == "CUSTOM" and fr[0][0]["cen"] == "539000000"


# ---- the UV-21's screen, fast passes and CW wake (Jeff, 2026-11-29: "most like the UV-21 port") ----

SW, SH, BX, BEND, HX, BY, RH, NV, C = 240, 320, 57, 134, 136, 36, 4, 63, 31   # surf2.c's layout


def biny(i):
    return BY + RH * (NV - 1 - i)


def screen(*args, tmp_path):
    """run the sim with --ppm and --texts; returns (lines, summary, frames, pixels, texts) with
    pixels[y][x] as (r, g, b) and texts [(ms, x, y, font, string)]"""
    path = str(tmp_path / "s.ppm")
    lines, s, fr = sim(*args, "--ppm", path, "--texts")
    raw = open(path, "rb").read()
    body = raw[raw.index(b"255\n") + 4:]
    px = [[tuple(body[3 * (y * SW + x):3 * (y * SW + x) + 3]) for x in range(SW)] for y in range(SH)]
    texts = []
    for ln in lines:
        m = re.match(r"text (\d+) (\d+) (\d+) (\d) \|(.*)\|$", ln)
        if m:
            texts.append((int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)), m.group(5)))
    return lines, s, fr, px, texts


def bar(px, i):
    """bin i's bar length in pixels, from the axis rightwards until the first black pixel"""
    n = 0
    while BX + n < BEND and any(px[biny(i) + 1][BX + n]):
        n += 1
    return n


def test_the_screen_is_the_uv21s_tall_one_with_the_highest_frequency_at_the_top(tmp_path):
    lines, s, fr, px, texts = screen("--end", 6000, "--sig", "441200000:-70", "--sig", "440500000:-75",
                                     "--dump", 5800, tmp_path=tmp_path)
    t = {(x, y, f): st for _, x, y, f, st in texts}
    title = [st for (x, y, f), st in t.items() if y == 2]
    assert title[-1].startswith("SURF 70cm 25k") and title[-1].endswith("FM") and len(title[-1]) == 29
    assert any(st == "440.8500" and f == 1 for (x, y, f), st in t.items())
    assert t[(0, biny(NV - 1) - 2, 0)] == "441.85" and t[(0, biny(0) - 2, 0)] == "439.85"
    assert t[(0, biny(C + 8) - 2, 0)] == "+20K"
    assert s["offscreen"] == "0"                             # every fill on the screen
    bins = fr[0][1]
    hi, lo = bin_near(bins, 441_200_000), bin_near(bins, 440_500_000)
    assert hi > C > lo
    assert biny(hi) < biny(C) < biny(lo)                    # higher frequencies higher on the screen
    lens = [bar(px, i) for i in range(NV)]
    floor = sorted(lens)[NV // 2]
    assert lens[hi] > floor + 15 and lens[lo] > floor + 10, lens
    assert lens[hi] > lens[lo]                               # -70 dBm longer than -75
    # the heat colours: the -70 dBm bar is warmer (more red) than the floor's navy
    assert px[biny(hi) + 1][BX][0] > 150 and px[biny(C + 20) + 1][BX][0] < 40


def test_the_history_strip_carries_the_bars_colours_across(tmp_path):
    lines, s, fr, px, _ = screen("--end", 8000, "--sig", "441200000:-70", "--dump", 7800, tmp_path=tmp_path)
    hdr, bins = fr[0]
    assert int(hdr["cols"]) >= 12                            # a column a pass, ~2 a second here
    hi = bin_near(bins, 441_200_000)
    row = px[biny(hi) + 1]
    assert row[HX] == px[biny(hi) + 1][BX]                   # the newest column is the bar's colour
    warm = sum(1 for x in range(HX, SW) if row[x][0] > 150)
    assert warm >= int(hdr["cols"]) - 2                      # and every column since has it
    assert px[biny(hi) + 1][SW - 1][0] < 40                  # (older than the strip's start: none yet)
    assert px[biny(C + 20) + 1][HX][0] < 40                  # an empty row stays at the floor's navy


def test_fast_passes_only_where_a_full_sweep_is_slow():
    # +-1 MHz: a full sweep in about half a second, so none; +-10 MHz: seconds, so the peaks are
    # read again between them and the strip keeps moving (the UV-21's port 19)
    _, _, fr = sim("--end", 8000, "--sig", "441200000:-70", "--dump", 7800)
    assert fr[0][0]["fpass"] == "0" and int(fr[0][0]["sweeps"]) >= 12
    _, s, fr = sim("--end", 15000, "--sig", "441200000:-70", "--sig", "443000000:-75",
                   *[a for t in range(3) for a in ("--key", f"{1000 + 100 * t}:3")], "--dump", 14800)
    hdr = fr[0][0]
    assert hdr["span"] == "10000000"
    assert int(hdr["fpass"]) > 20 and int(hdr["sweeps"]) >= 3
    assert int(hdr["cols"]) > 3 * int(hdr["sweeps"])
    assert int(s["guard_min"]) >= GUARD


def test_cw_wake_on_chip_1_while_chip_0_plays_elsewhere():
    # chip 0 plays 441.500 the whole time; a CW-like beacon keys 440.850 (on 400 ms of 800):
    # chip 1 looks there between sweep reads, so the listener's audio never breaks
    lines, s, fr = sim("--start", 441_500_000, "--end", 9000, "--sig", "441500000:-80",
                       "--sig", "440850000:-70:400:800", "--dump", 8800)
    wake = [x for x in said(lines) if x.startswith("wake ")]
    assert len(wake) == 1 and wake[0].startswith("wake 440.8500 ")
    assert fr[0][0]["wseen"] == "1" and fr[0][0]["msg"] == "-"
    a = audio(lines)
    assert len(a) == 2 and a[0][1] and a[0][2] == 441_500_000 and a[1][0] >= 9000
    assert int(s["tunes0"]) < 20 and int(s["guard_min"]) >= GUARD


def test_no_wake_on_an_empty_wake_frequency():
    lines, _, fr = sim("--start", 441_500_000, "--end", 9000, "--dump", 8800)
    assert not [x for x in said(lines) if x.startswith("wake ")] and fr[0][0]["wseen"] == "0"


def test_cw_wake_through_the_listener_when_it_sits_on_the_wake_frequency():
    # chip 0 on 440.850 itself: chip 1 can't go inside the guard, chip 0's reads are the looks
    lines, s, fr = sim("--end", 9000, "--sig", "440850000:-70:400:800", "--dump", 8800)
    assert [x for x in said(lines) if x.startswith("wake 440.8500 ")]
    assert int(s["guard_min"]) >= GUARD


def test_long_ok_moves_the_wake_and_long_vm_centres_custom_here():
    lines, s, fr = sim("--start", 441_000_000, "--end", 6000, "--key", "2000:LM", "--dump", 2100,
                       "--key", "3000:LN", "--dump", 4000)
    assert fr[0][0]["wake"] == "441000000" and fr[0][0]["msg"] == "wake 441.0000"
    assert fr[1][0]["band"] == "CUSTOM" and fr[1][0]["cen"] == "441000000"
    assert "user 433.000 449.000" in said(lines)


def test_no_wake_looks_across_the_front_ends_split():
    # chip 0 on 2 m: its band relay is VHF, so chip 1 doesn't look at 440.850 through it
    lines, s, fr = sim("--start", 146_520_000, "--end", 6000, "--sig", "440850000:-60", "--dump", 5800)
    assert not [x for x in said(lines) if x.startswith("wake ")]
    assert fr[0][0]["band"] == "2m"


def test_the_battery_on_the_title_and_serial(tmp_path):
    """the battery (Jeff 2026-11-30: check it every 10 min): on the title, red once the firmware
    counts it low, and a "bat" line every 10 s with a "diag" line of both chips every 2 s"""
    lines, s, fr, px, texts = screen("--end", 25000, "--batt", 7450, "--batt-drop", 2000, tmp_path=tmp_path)
    bats = [x for x in said(lines) if x.startswith("bat ")]
    assert bats[0] == "bat 7.4 V" and len(bats) == 3
    assert bats[-1].endswith(" V LOW")              # 7.45 V less 2 V a minute: under 7 V by 14 s
    titles = [t for t in texts if t[2] == 2 and t[4].startswith("SURF ")]
    assert " 7.4V" in titles[0][4] and " 6." in titles[-1][4]
    assert any(px[4][x][0] > 200 and px[4][x][1] < 100 for x in range(SW))   # the title in red
    diags = [x for x in said(lines) if x.startswith("diag ")]
    assert len(diags) >= 12
    w = diags[-1].split()
    assert w[3] == "c1" and int(w[4]) <= int(w[5]) and int(w[6]) > 0 and w[7] == "loff"


def test_the_band_scope_and_registers_on_serial():
    """for the bench without anyone watching the screen (Jeff 2026-11-30): every bar's level
    every 5 s, both chips' registers at the start and on 'R' (a cable-only key), the scope on 'S'"""
    lines, _, fr = sim("--end", 11000, "--sig", "441200000:-70", "--key", "7000:R", "--key", "8000:S")
    ss = said(lines)
    regs = [x for x in ss if x.startswith("reg ")]
    assert len(regs) == 2 * 10                      # 15 registers a chip, 3 a line; twice
    assert any(x.startswith("reg 0 30=bff1") for x in regs)
    heads = [i for i, x in enumerate(ss) if x.startswith("scope ")]
    assert len(heads) == 2                          # 5 s, then 8 s ('S': the next is 5 s on)
    w = ss[heads[0]].split()
    lo, hi = float(w[1]), float(w[2])
    lv = bytes.fromhex("".join(x.split()[2] for x in ss[heads[0] + 1:heads[0] + 7]))
    assert [x.split()[1] for x in ss[heads[0] + 1:heads[0] + 7]] == ["00", "0c", "18", "24", "30", "3c"]
    assert len(lv) == 63
    assert lo < 441.2 < hi
    assert max(lv) >= sorted(lv)[31] + 20                     # the station stands well over the floor
