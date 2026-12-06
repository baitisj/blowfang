"""SURF on the RT-950 Pro (radios/rt950/src/surf2.c) against the two modelled BK4829s of
radios/rt950/sim/rt950_sim.c, where each chip hears only its own bands (chip 0 below 300 MHz,
chip 1 from there up: FerriteFW's board facts, and chip 1 read a flat -144 dBm on the airband on
the radio, 2026-11-30). In each band the chip that owns it sweeps and listens, the UV-21's way:
it parks and plays on a station, the refresh sweeps and +W keep the bars going, carets come,
the side keys jump and refine, PTT mutes and stops everything, monitor, hold, the demodulator
on the receiving chip only, the band key handing over between the chips across 300 MHz, the CW
wake looking on the other chip without breaking the audio, and EXIT leaving both chips as the
firmware had them. Needs make -C radios/rt950. SPDX-License-Identifier: GPL-3.0-or-later"""
import os
import re
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT = os.path.join(ROOT, "radios", "rt950")
SIM = os.path.join(RT, "build", "rt950_sim")
pytestmark = pytest.mark.skipif(not os.path.exists(SIM), reason="needs make -C radios/rt950")

START = 440_850_000
VHF = 146_520_000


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
    """[(ms, on, hz)] for each change of the speaker (hz: where the speaking chip was tuned just
    then, which can be a bin next to the middle for a few ms, as on the UV-21)"""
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


def clean(s):
    """the model's rules: no read on a chip off its bands, never both chips on the speaker"""
    assert s["deaf_reads"] == "0" and s["both_audio"] == "0"


def test_the_chip_that_owns_the_band_does_it_all():
    lines, s, fr = sim("--end", 6000, "--sig", "441200000:-70", "--dump", 5000)
    clean(s)
    assert fr[0][0]["chip"] == "1"
    assert int(s["tunes1"]) > 500 and int(s["tunes0"]) <= 2   # (chip 0: the start and EXIT)
    assert said(lines)[0] == "surf2 70cm 440.850 25k" and said(lines)[-1].startswith("end sw=")
    lines, s, fr = sim("--start", VHF, "--end", 6000, "--sig", "146600000:-70", "--dump", 5000)
    clean(s)
    assert fr[0][0]["chip"] == "0" and fr[0][0]["band"] == "2m"
    assert int(s["tunes0"]) > 500 and int(s["tunes1"]) < 20   # (chip 1: only the wake's looks)
    bins = fr[0][1]
    i = bin_near(bins, 146_600_000)
    assert bins[i][1] > sorted(b[1] for b in bins if b[0])[31] + 20   # the station stands up


def test_a_station_on_the_middle_parks_and_plays():
    lines, s, fr = sim("--end", 12000, "--sig", f"{START}:-80", "--dump", 11000)
    clean(s)
    a = audio(lines)
    assert a[0][1] and a[0][0] < 400 and abs(a[0][2] - START) <= 25000
    on = sum(b[0] - x[0] for x, b in zip(a, a[1:] + [(12000, False, 0)]) if x[1])
    assert on > 0.8 * (12000 - a[0][0])                  # (short hushes for the refresh sweeps only)
    assert fr[0][0]["audio"] == "1" and int(fr[0][0]["sweeps"]) >= 2   # a refresh sweep every 5 s


def test_carets_come_while_listening_with_the_waterfall_on():
    # +W (one '*'): the scan goes on between short listens on the middle. (A pulser, which the
    # two-chip sweep caught, is down to chance now: full sweeps come every 5 s, as on the UV-21)
    lines, s, fr = sim("--end", 12000, "--sig", f"{START}:-80", "--sig", "441203000:-70",
                       "--key", "500:*", "--dump", 11800)
    clean(s)
    hdr, bins = fr[0]
    assert hdr["audio"] == "1"
    assert any(x == "mode SQL+W" for x in said(lines))
    i = bin_near(bins, 441_203_000)
    assert bins[i][2] > 0, f"no caret: {bins[i]}"
    assert bins[bin_near(bins, START)][2] >= 64          # the middle's own station has its caret
    quiet = [b for b in bins if b[0] and min(abs(b[0] - f) for f in (START, 441_203_000)) > 30000]
    assert all(b[2] == 0 for b in quiet)


def test_side_key_jumps_to_a_coarse_caret_and_refines():
    lines, s, fr = sim("--end", 12000, "--sig", "441203000:-70", "--sig", "440200000:-75",
                       "--key", "6000:A", "--key", "8000:M", "--key", "9000:A", "--dump", 9100)
    clean(s)
    a = audio(lines)
    assert a[0][1] and abs(a[0][2] - 441_200_000) <= 25000 and 6000 < a[0][0] < 6300
    assert any(x.startswith("sel 441.2000 -70 ") for x in said(lines))
    assert fr[0][0]["msg"] == "no peak"


def test_side_key_down_and_no_peak():
    lines, _, fr = sim("--end", 9000, "--sig", "440200000:-75", "--key", "5000:B", "--key", "7000:B",
                       "--dump", 7050)
    a = audio(lines)
    assert abs(a[0][2] - 440_200_000) <= 25000
    assert fr[0][0]["cen"] == "440200000" and fr[0][0]["msg"] == "no peak"


def test_an_empty_band_stays_shut():
    lines, s, _ = sim("--end", 10000)
    clean(s)
    assert audio(lines) == []
    lines, s, _ = sim("--start", 162_475_000, "--end", 10000)
    clean(s)
    assert audio(lines) == []


def test_ptt_mutes_and_stops_everything():
    lines, s, fr = sim("--end", 9000, "--sig", f"{START}:-80", "--key", "3000:P", "--key", "5000:p",
                       "--dump", 4000)
    assert fr[0][0]["ptt"] == "1" and fr[0][0]["audio"] == "0"
    assert s["ptt_traffic"] == "0"
    # (a key is read between frames: up to a few ms after it is pressed, now that SURF draws)
    assert any(re.fullmatch(r"ptt t=50\d\d c1hz=0 spk=0", ln) for ln in lines)
    a = audio(lines)
    assert any(not x[1] and 3000 <= x[0] < 3050 for x in a)
    assert not [x for x in a if 3050 <= x[0] < 5000]     # nothing while keyed
    assert any(x[1] and 5000 < x[0] < 5300 for x in a)   # back on after release


def test_monitor_opens_the_receiving_chip():
    # '*' twice: SQL+W, then MON-W (the UV-21's port 20)
    lines, s, fr = sim("--end", 8000, "--key", "2000:*", "--key", "2100:*", "--dump", 3000, "--dump", 7500)
    clean(s)
    a = audio(lines)
    assert a[0][1] and 2100 <= a[0][0] < 2200
    assert fr[0][0]["mon"] == "1"
    assert int(fr[1][0]["sweeps"]) > int(fr[0][0]["sweeps"])   # (its refresh sweeps)
    assert s["c1r4f"] == "3f3b"                  # chip 1's squelch put back at EXIT


def test_hold_stops_the_sweep():
    _, _, fr = sim("--end", 9000, "--key", "3000:0", "--dump", 4000, "--dump", 8000)
    assert fr[0][0]["hold"] == "1"
    assert fr[0][0]["sweeps"] == fr[1][0]["sweeps"]


def test_dsb_is_the_receiving_chips_only():
    lines, s, fr = sim("--end", 6000, "--key", "2000:4", "--dump", 2100)
    assert fr[0][0]["mode"] == "DSB"
    assert s["demod0"] == "2"                    # (chip 0's REG_73 and 3D put back at EXIT, nothing else)
    assert s["c0r3d"] == "0000"


def test_band_key_hands_over_between_the_chips():
    # 70cm (chip 1), GMRS (chip 1), MAR/WX (chip 0): the old chip off the speaker and to standby
    lines, s, fr = sim("--end", 9000, "--sig", "162475000:-75", "--key", "2000:N", "--dump", 3000,
                       "--key", "4000:N", "--dump", 6000, "--dump", 8800)
    clean(s)
    assert fr[0][0]["band"] == "GMRS" and fr[0][0]["chip"] == "1"
    assert fr[1][0]["band"] == "MAR/WX" and fr[1][0]["chip"] == "0"
    assert fr[2][0]["audio"] == "1"              # the weather station plays on chip 0
    a = audio(lines)
    assert a[-2][1] and a[-2][2] == 162_475_000


def test_exit_leaves_the_chips_as_the_firmware_had_them():
    _, s, _ = sim("--end", 5000, "--sig", f"{START}:-80", "--key", "1000:9", "--key", "2000:4")
    clean(s)
    assert s["c0hz"] == str(START) and s["c1hz"] == "0"
    assert s["c0r47"] == "6142" and s["c1r47"] == "0000" and s["c1r48"] == "0000" and s["spk"] == "0"
    _, s, _ = sim("--start", VHF, "--end", 5000, "--sig", f"{VHF}:-80")
    clean(s)
    assert s["c0hz"] == str(VHF) and s["c1hz"] == "0" and s["c0r47"] == "6142"


@pytest.mark.skipif(not shutil.which("clang") or not shutil.which("make"), reason="needs clang")
def test_builds_for_the_at32f403a():
    out = subprocess.run(["make", "-s", "-C", RT, "target"], check=True, capture_output=True, text=True).stdout
    text = int(out.strip().splitlines()[-1].split()[0])   # size's text column
    # (16 KB until 2026-12-06, when fine steps, AM FIX and CW took it to about 16.5 KB; the
    # image's own flash is checked by make surf-image)
    assert text < 17408, out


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


def test_fast_passes_between_full_sweeps():
    # the UV-21's port 19: after a full sweep, the peaks again and again, a full sweep every 5 s
    _, s, fr = sim("--end", 15000, "--sig", "441200000:-70", "--sig", "443000000:-75",
                   *[a for t in range(3) for a in ("--key", f"{1000 + 100 * t}:3")], "--dump", 14800)
    clean(s)
    hdr = fr[0][0]
    assert hdr["span"] == "10000000"
    assert int(hdr["fpass"]) > 20 and int(hdr["sweeps"]) >= 2
    assert int(hdr["cols"]) > 3 * int(hdr["sweeps"])


def test_cw_wake_on_chip_1_while_chip_0_plays_on_2m():
    # chip 0 plays 146.520 the whole time; a CW-like beacon keys 440.850 (on 400 ms of 800):
    # the wake's looks are chip 1's, across the split, so the speaker never breaks for them
    lines, s, fr = sim("--start", VHF, "--end", 9000, "--sig", f"{VHF}:-80",
                       "--sig", "440850000:-70:400:800", "--dump", 8800)
    clean(s)
    wake = [x for x in said(lines) if x.startswith("wake ")]
    assert len(wake) == 1 and wake[0].startswith("wake 440.8500 ")
    assert fr[0][0]["wseen"] == "1" and fr[0][0]["msg"] == "-"
    a = audio(lines)
    assert a[0][1] and abs(a[0][2] - VHF) <= 25000
    gaps = [b[0] - x[0] for x, b in zip(a, a[1:]) if not x[1] and x[0] > 1000]
    assert len(gaps) <= 2 and all(g < 500 for g in gaps)  # (the refresh sweeps' hushes only)


def test_no_wake_on_an_empty_wake_frequency():
    lines, _, fr = sim("--start", 441_500_000, "--end", 9000, "--dump", 8800)
    assert not [x for x in said(lines) if x.startswith("wake ")] and fr[0][0]["wseen"] == "0"


def test_cw_wake_on_the_receiving_chip_when_it_sits_on_the_wake_frequency():
    lines, s, fr = sim("--end", 9000, "--sig", "440850000:-70:400:800", "--dump", 8800)
    clean(s)
    assert [x for x in said(lines) if x.startswith("wake 440.8500 ")]


def test_long_ok_moves_the_wake_and_long_vm_centres_custom_here():
    lines, s, fr = sim("--start", 441_000_000, "--end", 6000, "--key", "2000:LM", "--dump", 2100,
                       "--key", "3000:LN", "--dump", 4000)
    assert fr[0][0]["wake"] == "441000000" and fr[0][0]["msg"] == "wake 441.0000"
    assert fr[1][0]["band"] == "CUSTOM" and fr[1][0]["cen"] == "441000000"
    assert "user 433.000 449.000" in said(lines)


def test_the_battery_on_the_title_and_serial(tmp_path):
    """the battery (Jeff 2026-11-30: check it every 10 min): on the title, red once the firmware
    counts it low, and a "bat" line every 10 s with a "diag" line every 2 s"""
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
    assert w[1] == "440.8500" and w[3] == "chip" and w[4] == "1" and int(w[5]) <= int(w[6]) and int(w[7]) > 0


def test_the_band_scope_and_registers_on_serial():
    """for the bench without anyone watching the screen (Jeff 2026-11-30): every bar's level
    every 5 s, both chips' registers at the start and on 'R' (a cable-only key), the scope on 'S'"""
    lines, _, fr = sim("--end", 11000, "--sig", "441200000:-70", "--key", "7000:R", "--key", "8000:S")
    ss = said(lines)
    regs = [x for x in ss if x.startswith("reg ")]
    assert len(regs) == 2 * 10                      # 15 registers a chip, 3 a line; twice
    assert any(x.startswith("reg 1 30=bff1") for x in regs) and any(x.startswith("reg 0 30=0000") for x in regs)
    heads = [i for i, x in enumerate(ss) if x.startswith("scope ")]
    assert len(heads) == 2                          # 5 s, then 8 s ('S': the next is 5 s on)
    w = ss[heads[0]].split()
    lo, hi = float(w[1]), float(w[2])
    lv = bytes.fromhex("".join(x.split()[2] for x in ss[heads[0] + 1:heads[0] + 7]))
    assert [x.split()[1] for x in ss[heads[0] + 1:heads[0] + 7]] == ["00", "0c", "18", "24", "30", "3c"]
    assert len(lv) == 63
    assert lo < 441.2 < hi
    assert max(lv) >= sorted(lv)[31] + 20                     # the station stands well over the floor


# ---- fine steps, AM FIX and CW (Jeff, 2026-12-06) ----

def rw(lines, reg, c=None):
    """--regs: [(ms, chip, value)] for each write of reg"""
    out = []
    for ln in lines:
        m = re.match(r"rw t=(\d+) c=(\d) r=([0-9a-f]{2}) v=([0-9a-f]{4})", ln)
        if m and int(m.group(3), 16) == reg and (c is None or int(m.group(2)) == c):
            out.append((int(m.group(1)), int(m.group(2)), int(m.group(4), 16)))
    return out


def test_am_fix_on_the_airband_keeps_a_strong_carrier_under_the_knee():
    # AIR is AM: a -60 dBm carrier parks, AM FIX fixes chip 0's gain from its level (-45 dB:
    # -60 - 38 <= -89), the level shown and said is the carrier's own; the gain comes back to the
    # firmware's AGC for each sweep and at EXIT
    lines, s, fr = sim("--start", 127_500_000, "--end", 5000, "--sig", "127500000:-60", "--key", "3000:M",
                       "--regs", "--dump", 2500)
    clean(s)
    assert fr[0][0]["mode"] == "AM" and fr[0][0]["dbm"] == "-60" and fr[0][0]["audio"] == "1"
    assert [ln for ln in said(lines) if ln.startswith("sel ")] == ["sel 127.5000 -60 -121 am-45"]
    g = [v for _, c, v in rw(lines, 0x13)]
    assert 0x031A in g and g[-1] == 0x03DF                       # (the firmware's at EXIT)
    assert all(c == 0 for t, c, _ in rw(lines, 0x13) if t < 5000)   # the receiving chip only (EXIT: both)
    assert 0xB03E in [v for _, _, v in rw(lines, 0x7E)]


def test_cw_listens_700_hz_under_with_the_squelch_open_and_the_narrow_filter():
    lines, s, fr = sim("--end", 9000, "--key", "500:4", "--key", "700:4", "--key", "900:4", "--regs",
                       "--sig", f"{START}:-100", "--dump", 3000)
    clean(s)
    assert fr[0][0]["mode"] == "CW" and fr[0][0]["mon"] == "1" and fr[0][0]["audio"] == "1"
    on = [f for t, o, f in audio(lines) if o and t > 1000]
    assert on and all(f == START - 700 for f in on)                # the speaker on 700 Hz under
    assert [v for _, c, v in rw(lines, 0x4F, 1)] == [0x7F7F, 0x3F3B]   # opened by CW, back at EXIT
    nar = [v for _, c, v in rw(lines, 0x43, 1)]
    assert 0x3658 in nar and nar[-1] == 0                          # narrow parked, wide for sweeps
    assert s["c1r4f"] == "3f3b"


def test_fine_steps_only_off_fm():
    lines, s, fr = sim("--end", 4000, "--key", "500:4", "--key", "1000:#", "--key", "1200:#",
                       "--key", "1400:#", "--key", "1800:U", "--dump", 2500)
    clean(s)
    assert fr[0][0]["cen"] == str(START + 50)                      # DSB: 25k, 50k, 100k, then 50 Hz
    lines, s, fr = sim("--end", 4000, "--key", "1000:#", "--key", "1200:#", "--key", "1400:#",
                       "--key", "1800:U", "--dump", 2500)
    assert fr[0][0]["cen"] == str(START + 1000)                    # FM: 25k, 50k, 100k, then 1 kHz
