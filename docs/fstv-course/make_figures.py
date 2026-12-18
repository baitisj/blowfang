#!/usr/bin/env python3
"""Draws the figures of the FSTV and DATV course (docs/fstv-course/).

Every waveform, spectrum and picture here comes from the bench's own code: the Pluto's
transmitters (tools/pluto_fstv.py, tools/pluto_datv.py) and the reference receivers
(tools/pluto_fstv_rx.py, pluto_datv.receive). The two pictures the Mini received
(figures/mini-analog-x1a.png and figures/mini-datv-r2a.png) were cut from the bench runs
mini-13cm-vid-x1a and mini-13cm-vid-r2a of 2026-12-14 and are kept as they are. The Mini's time
budget (fig. mini-budget) is drawn from the measured numbers in docs/uv5rmini-fstv-notes.md.

    pip install numpy matplotlib
    python3 docs/fstv-course/make_figures.py        # writes docs/fstv-course/figures/*.png

SPDX-License-Identifier: MIT
"""
import os
import sys

import numpy as np
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.patches import FancyBboxPatch, Rectangle  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
FIG = os.path.join(HERE, "figures")
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))
import pluto_fstv as fc  # noqa: E402
import pluto_datv as dv  # noqa: E402
import pluto_fstv_rx as frx  # noqa: E402

FS = 6_000_000            # the Mini's tap rate, and a rate with whole lines (381 samples a line)
BLUE = "#2a6fdb"
ORANGE = "#e8772e"
GREEN = "#2e9e5b"
GREY = "#777777"
RED = "#c8323c"

plt.rcParams.update({
    "font.size": 10,
    "axes.spines.top": False,
    "axes.spines.right": False,
    "figure.dpi": 100,
    "savefig.bbox": "tight",
    "savefig.pad_inches": 0.12,
})


def save(fig, name):
    path = os.path.join(FIG, name)
    fig.savefig(path)
    plt.close(fig)
    print("wrote", os.path.relpath(path, os.getcwd()))


def show(ax, img, title=None):
    ax.imshow(img, cmap="gray", vmin=0, vmax=255, interpolation="nearest")
    ax.set_xticks([])
    ax.set_yticks([])
    for s in ax.spines.values():
        s.set_visible(True)
        s.set_color("#bbbbbb")
        s.set_linewidth(0.8)
    if title:
        ax.set_title(title, fontsize=10)


def psd(z, fs, nfft=1024):
    """averaged power spectrum (linear, per bin), frequencies in MHz, centered"""
    z = np.asarray(z, np.complex128)
    n = len(z) // nfft
    w = np.hanning(nfft)
    p = np.zeros(nfft)
    for k in range(n):
        p += np.abs(np.fft.fft(z[k * nfft:(k + 1) * nfft] * w)) ** 2
    p = np.fft.fftshift(p / max(n, 1))
    f = np.fft.fftshift(np.fft.fftfreq(nfft, 1 / fs)) / 1e6
    return f, p / np.sum(w ** 2)


def datv_at_6ms(z3):
    """a 3 MS/s DATV stream -> 6 MS/s (the Mini's rate), by zero-padding its spectrum"""
    n = len(z3)
    f = np.fft.fft(z3)
    g = np.zeros(2 * n, complex)
    g[:n // 2] = f[:n // 2]
    g[-n // 2:] = f[-n // 2:]
    z = np.fft.ifft(g)
    return z / np.max(np.abs(z))


# ---------------------------------------------------------------- chapter 1

def fig_cards():
    fig, ax = plt.subplots(1, 2, figsize=(8.4, 4.2))
    show(ax[0], fc.test_card(), "The grey test card")
    show(ax[1], fc.test_card_color(), "The colour test card")
    fig.suptitle("128 × 120 pixels: the pictures the Pluto sends", y=0.98)
    save(fig, "cards.png")


def fig_scan():
    card = fc.test_card_color()
    fig, ax = plt.subplots(1, 2, figsize=(8.6, 4.0), gridspec_kw={"width_ratios": [1, 1.1]})
    show(ax[0], card, "Read like a book: left to right, top to bottom")
    for r in range(4, 120, 12):
        ax[0].annotate("", xy=(126, r), xytext=(1, r),
                       arrowprops=dict(arrowstyle="->", color="white", lw=1.4))
        if r + 12 < 120:
            ax[0].plot([126, 1], [r, r + 12], color="white", lw=0.6, ls=":")
    # one row of pixels as numbers
    row = fc.rgb_to_ycbcr(card)[0][10]
    ax[1].step(np.arange(128), row, where="mid", color=BLUE)
    ax[1].set_xlim(0, 127)
    ax[1].set_ylim(-5, 265)
    ax[1].set_xlabel("pixel across the row (0-127)")
    ax[1].set_ylabel("brightness (0 black, 255 white)")
    ax[1].set_title("Row 10 as numbers: the eight colour bars")
    save(fig, "scan.png")


# ---------------------------------------------------------------- chapter 2

def fig_line():
    lv = fc.field_levels(fc.test_card(), FS).reshape(fc.LINES, -1)
    n = lv.shape[1]
    t = np.arange(n) / FS * 1e6
    fig, ax = plt.subplots(2, 1, figsize=(8.6, 5.6), sharex=True)
    for a, (ln, what) in zip(ax, ((30, "line 30: through the grey bars"),
                                  (90, "line 90: through the letters AG7EW and the thin bars"))):
        a.plot(t, lv[ln - 1], color=BLUE, lw=1.4)
        a.set_ylim(0, 1.08)
        a.set_ylabel("carrier strength")
        a.set_title(what, fontsize=10, loc="left")
        for y, dy, lab in ((fc.SYNC, 0, "sync tip 1.00"), (fc.BLANK, 0.03, "blanking 0.75"),
                           (fc.BLACK, -0.03, "black 0.70"), (fc.WHITE, 0, "white 0.15")):
            a.axhline(y, color=GREY, lw=0.6, ls=":")
            a.text(64.2, y + dy, lab, fontsize=8, va="center", color=GREY)
    a = ax[0]
    a.axvspan(0, fc.HSYNC_US, color=ORANGE, alpha=0.18)
    a.text(fc.HSYNC_US / 2, 0.05, "sync\n4.7 µs", ha="center", fontsize=8)
    a.axvspan(fc.HSYNC_US, fc.ACTIVE_AT_US, color=GREEN, alpha=0.15)
    a.text((fc.HSYNC_US + fc.ACTIVE_AT_US) / 2, 0.05, "back\nporch", ha="center", fontsize=8)
    a.text(fc.ACTIVE_AT_US + fc.ACTIVE_US / 2, 0.05, "the picture: 52.6 µs for 128 pixels",
           ha="center", fontsize=8)
    ax[1].set_xlabel("time into the line (µs); one line lasts 63.5 µs")
    save(fig, "line.png")


def fig_field():
    lv = fc.field_levels(fc.test_card(), FS).reshape(fc.LINES, -1)
    fig, ax = plt.subplots(figsize=(7.6, 5.4))
    ax.imshow(lv, cmap="gray", vmin=0, vmax=1, aspect="auto", interpolation="nearest",
              extent=(0, fc.LINE_US, fc.LINES + 0.5, 0.5))
    ax.set_xlabel("time into the line (µs)\nlines 20-259 carry the picture, upside down in brightness (white is weak)")
    ax.set_ylabel("line number")
    ax.set_title("One whole field (16.6 ms) as carrier strength: bright = strong")
    ax.annotate("vertical sync:\nlines 1-9", xy=(40, 6), xytext=(44, 40), color=ORANGE,
                fontsize=9, arrowprops=dict(arrowstyle="->", color=ORANGE))
    ax.annotate("horizontal sync\non every line", xy=(2.3, 150), xytext=(-21, 150), color=ORANGE,
                fontsize=9, ha="left", annotation_clip=False,
                arrowprops=dict(arrowstyle="->", color=ORANGE))
    save(fig, "field.png")


# ---------------------------------------------------------------- chapter 3

def fig_spectrum():
    card = fc.test_card_color()
    za = np.tile(fc.field_iq(fc.test_card(), FS, "am"), 2)
    zc = np.tile(fc.field_iq(card, FS, "color"), 2)
    zd = datv_at_6ms(np.tile(dv.modulate_frame(card), 4))
    fig, ax = plt.subplots(figsize=(8.6, 4.4))
    curves = []
    for z, col, lab in ((za, BLUE, "analog FSTV, grey (AM)"),
                        (zc, ORANGE, "analog FSTV, colour (AM + Q)"),
                        (zd, GREEN, "DATV (OFDM)")):
        f, p = psd(z, FS)
        curves.append((f, p, col, lab))
    top = max(c[1].max() for c in curves)          # one scale for all: the same transmitter peak
    for f, p, col, lab in curves:
        ax.plot(f, 10 * np.log10(p / top + 1e-12), color=col, lw=1.1, label=lab)
    ax.axvspan(-3, 3, color=GREY, alpha=0.08)
    ax.text(0, 3, "what the Mini can hear at once: 6 MHz", ha="center", fontsize=9, color=GREY)
    ax.annotate("", xy=(-1.25, -66), xytext=(1.25, -66),
                arrowprops=dict(arrowstyle="<->", color=BLUE))
    ax.text(-2.9, -66, "picture detail:\n±1.25 MHz", va="center", fontsize=8, color=BLUE)
    ax.annotate("the carrier", xy=(0.03, -1), xytext=(0.5, -6), fontsize=8,
                arrowprops=dict(arrowstyle="->", color="black"))
    ax.set_xlim(-3.2, 3.2)
    ax.set_ylim(-72, 6)
    ax.set_xlabel("frequency away from the carrier (MHz)")
    ax.set_ylabel("power (dB, same transmitter peak)")
    ax.set_title("Where the signal's power sits")
    ax.legend(loc="upper right", fontsize=8, frameon=False)
    save(fig, "spectrum.png")


def fig_color():
    card = fc.test_card_color()
    y, cb, cr = fc.rgb_to_ycbcr(card)
    fig, ax = plt.subplots(1, 4, figsize=(10.4, 2.9))
    show(ax[0], card, "the colour card")
    show(ax[1], y, "Y: brightness (on I)")
    ax[2].imshow(cb, cmap="coolwarm_r", vmin=-0.5, vmax=0.5, interpolation="nearest")
    ax[3].imshow(cr, cmap="coolwarm", vmin=-0.5, vmax=0.5, interpolation="nearest")
    for a, t in ((ax[2], "Cb: blue minus Y (on Q, even lines)"), (ax[3], "Cr: red minus Y (on Q, odd lines)")):
        a.set_xticks([])
        a.set_yticks([])
        a.set_title(t, fontsize=9)
    save(fig, "color.png")

    lv = fc.field_levels(card, FS).reshape(fc.LINES, -1)
    ch = fc.field_chroma(card, FS).reshape(fc.LINES, -1)
    n = lv.shape[1]
    t = np.arange(n) / FS * 1e6
    fig, ax = plt.subplots(2, 1, figsize=(8.6, 4.6), sharex=True)
    for a, ln in zip(ax, (30, 31)):
        a.plot(t, lv[ln - 1], color=BLUE, lw=1.3, label="I: brightness and sync")
        a.plot(t, ch[ln - 1], color=ORANGE, lw=1.3,
               label="Q: Cb" if ln % 2 == 0 else "Q: Cr")
        a.axhline(0, color=GREY, lw=0.5)
        a.set_ylim(-0.42, 1.08)
        a.set_title(f"line {ln}: Q carries {'Cb (blueness)' if ln % 2 == 0 else 'Cr (redness)'}",
                    fontsize=10, loc="left")
        a.legend(loc="upper center", fontsize=8, frameon=False, ncol=2)
    ax[1].set_xlabel("time into the line (µs)")
    save(fig, "color-lines.png")


# ---------------------------------------------------------------- chapter 4

def fig_dxt1():
    card = fc.test_card_color()
    strips = dv.dxt1_encode_frame(card)
    dec = np.concatenate([dv.dxt1_decode_strip(s.tobytes()) for s in strips])
    fig = plt.figure(figsize=(10.6, 4.0))
    gs = fig.add_gridspec(1, 4, width_ratios=[1, 1, 0.7, 0.7])
    a0, a1 = fig.add_subplot(gs[0]), fig.add_subplot(gs[1])
    show(a0, card, "the card: 16 bits a pixel")
    show(a1, dec, "after DXT1: 4 bits a pixel")
    fish = card[32:80, 64:124].astype(float)
    spread = [((fish[y:y + 4, x:x + 4].reshape(16, 3).std(axis=0)).sum(), y + 32, x + 64)
              for y in range(0, 48, 4) for x in range(0, 60, 4)]
    _, by, bx = max(spread)                          # the fish's busiest 4x4 block
    for a in (a0, a1):
        a.add_patch(Rectangle((bx - 0.5, by - 0.5), 4, 4, fill=False, ec="red", lw=1.4))
    a2 = fig.add_subplot(gs[2])
    show(a2, card[by:by + 4, bx:bx + 4], "that 4×4 block,\nzoomed")
    # its palette: the two stored colours and the two in between
    blk = strips[by // 4][(bx // 4) * 8:(bx // 4) * 8 + 8].tobytes()
    c0 = blk[0] | blk[1] << 8
    c1 = blk[2] | blk[3] << 8
    p0 = dv.rgb565_to_rgb888(np.array([c0], np.uint16))[0].astype(int)
    p1 = dv.rgb565_to_rgb888(np.array([c1], np.uint16))[0].astype(int)
    pal = np.array([p0, p1, (2 * p0 + p1 + 1) // 3, (p0 + 2 * p1 + 1) // 3], np.uint8)
    bits = int.from_bytes(blk[4:8], "little")
    idx = np.array([(bits >> (2 * k)) & 3 for k in range(16)]).reshape(4, 4)
    a3 = fig.add_subplot(gs[3])
    show(a3, pal[idx], "rebuilt from 2 colours\n+ a 2-bit choice each")
    for r in range(4):
        for c in range(4):
            a3.text(c, r, str(idx[r, c]), ha="center", va="center", fontsize=9,
                    color="white" if pal[idx[r, c]].mean() < 128 else "black")
    save(fig, "dxt1.png")


def fig_golay():
    """how many of 1,000 packets come through, with and without the Golay code, as bit errors rise"""
    rng = np.random.default_rng(7)
    ber = np.array([0.001, 0.003, 0.01, 0.02, 0.03, 0.05, 0.07, 0.09])
    raw_ok = (1 - ber) ** (dv.PKT_BYTES * 8)          # every one of the 2,096 bits must arrive right
    coded = []
    pkt = dv.pack_strip(0, 0, bytes(rng.integers(0, 256, dv.PKT_PAYLOAD_BYTES, dtype=np.uint8)))
    bits = dv.golay_encode_packet(pkt)
    for p in ber:
        ok = 0
        trials = 200
        for _ in range(trials):
            flip = (rng.random(len(bits)) < p).astype(np.uint8)
            got, _bad = dv.golay_decode_packet(bits ^ flip)
            ok += bytes(got) == pkt
        coded.append(ok / trials)
    fig, ax = plt.subplots(figsize=(7.2, 3.8))
    ax.plot(ber * 100, raw_ok * 100, "o-", color=RED, label="no code: 2,096 bits, all must be right")
    ax.plot(ber * 100, np.array(coded) * 100, "o-", color=GREEN,
            label="Golay (24,12): 4,200 bits, up to 3 wrong in every 24 fixed")
    ax.set_xscale("log")
    ax.set_xticks([0.1, 0.3, 1, 3, 9])
    ax.set_xticklabels(["0.1%", "0.3%", "1%", "3%", "9%"])
    ax.set_xlabel("share of bits that arrive wrong")
    ax.set_ylabel("strips that arrive whole (%)")
    ax.set_ylim(-3, 103)
    ax.legend(fontsize=8, frameon=False, loc="center left")
    ax.set_title("Error correction: one strip of 262 bytes, sent 200 times at each error rate")
    save(fig, "golay.png")


# ---------------------------------------------------------------- chapter 5

def fig_ofdm():
    fig, ax = plt.subplots(2, 1, figsize=(8.6, 5.8))
    n = dv.N_TX
    t = np.arange(-dv.CP_TX, n)
    for k, col in zip((1, 2, 3), (BLUE, ORANGE, GREEN)):
        ax[0].plot(t / 3, np.cos(2 * np.pi * k * t / n), color=col, lw=1.2, label=f"subcarrier {k}")
    ax[0].axvspan(-dv.CP_TX / 3, 0, color=GREY, alpha=0.15)
    ax[0].text(-dv.CP_TX / 6, 1.12, "cyclic\nprefix", ha="center", fontsize=8)
    ax[0].set_xlim(-dv.CP_TX / 3, n / 3)
    ax[0].set_ylim(-1.2, 1.35)
    ax[0].set_xlabel("time in one symbol (µs): 96 µs, of which the last 85.3 µs are listened to")
    ax[0].set_title("Each subcarrier fits a whole number of waves into the listening window", fontsize=10)
    ax[0].legend(fontsize=8, frameon=False, loc="lower right", ncol=3)
    df = dv.FS_TX / n
    f = np.linspace(-3.5, 5.5, 2000)
    for k, col in zip(range(-2, 5), (GREY, GREY, BLUE, ORANGE, GREEN, GREY, GREY)):
        ax[1].plot(f * df / 1e3, np.sinc(f - k), color=col, lw=1.2 if col != GREY else 0.8)
    for k in range(-3, 6):
        ax[1].axvline(k * df / 1e3, color=GREY, lw=0.4, ls=":")
    ax[1].axhline(0, color=GREY, lw=0.5)
    ax[1].set_xlabel("frequency (kHz): subcarriers sit 11.72 kHz apart")
    ax[1].set_title("Their spectra overlap, but at each subcarrier's centre all the others are zero", fontsize=10)
    fig.tight_layout()
    save(fig, "ofdm.png")


def fig_packet():
    card = fc.test_card_color()
    strips = dv.dxt1_encode_frame(card)
    z = dv.modulate_packet(dv.pack_strip(3, 0, strips[3]))
    t = np.arange(len(z)) / dv.FS_TX * 1e3
    fig, ax = plt.subplots(2, 1, figsize=(8.6, 4.8), gridspec_kw={"height_ratios": [1.6, 1]})
    ax[0].plot(t, np.abs(z), color=BLUE, lw=0.4)
    sym = dv.SYM_TX / dv.FS_TX * 1e3
    for s in range(dv.PKT_SYMS + 1):
        ax[0].axvline(s * sym, color=GREY, lw=0.5, ls=":")
    for s, lab in ((0, "STF"), (1, "LTF")):
        ax[0].axvspan(s * sym, (s + 1) * sym, color=ORANGE if s == 0 else GREEN, alpha=0.18)
        ax[0].text((s + 0.5) * sym, 1.05, lab, ha="center", fontsize=8)
    ax[0].text(8 * sym, 1.05, "12 data symbols: 4,200 coded bits = one strip of the picture",
               ha="center", fontsize=8)
    ax[0].set_ylim(0, 1.15)
    ax[0].set_xlim(0, t[-1])
    ax[0].set_ylabel("strength")
    ax[0].set_title("One packet: 14 symbols, 1.344 ms", fontsize=10, loc="left")
    # one frame: 30 packets
    for k in range(30):
        ax[1].add_patch(Rectangle((k * 1.344, 0), 1.25, 1, color=BLUE if k % 2 else "#7fa8ea"))
        if k % 5 == 0:
            ax[1].text(k * 1.344 + 0.62, 0.5, str(k), ha="center", va="center", fontsize=7,
                       color="white")
    ax[1].set_xlim(0, 30 * 1.344)
    ax[1].set_ylim(0, 1)
    ax[1].set_yticks([])
    ax[1].set_xlabel("time (ms): 30 packets = 30 strips = one whole picture in 40.3 ms")
    for s in ("left",):
        ax[1].spines[s].set_visible(False)
    fig.tight_layout()
    save(fig, "packet.png")


def fig_constellation():
    """equalized QPSK points of one packet at three signal levels (the reference receiver's
    steps: LTF channel estimate, pilot phase, then the data subcarriers)"""
    rng = np.random.default_rng(3)
    payload = bytes(rng.integers(0, 256, dv.PKT_PAYLOAD_BYTES, dtype=np.uint8))
    z0 = dv.modulate_packet(dv.pack_strip(5, 0, payload)).astype(np.complex128)
    pw = np.mean(np.abs(z0) ** 2)
    act = np.array([k & (dv.N_TX - 1) for k in dv.ACTIVE_SC])
    dat = np.array([k & (dv.N_TX - 1) for k in dv.DATA_SC])
    dat_in = np.array([dv.ACTIVE_SC.index(k) for k in dv.DATA_SC])
    fig, ax = plt.subplots(1, 3, figsize=(9.6, 3.4))
    for a, snr in zip(ax, (25, 12, 6)):
        z = z0 + np.sqrt(pw / 10 ** (snr / 10) / 2) * (rng.standard_normal(len(z0)) + 1j * rng.standard_normal(len(z0)))
        sym = z.reshape(dv.PKT_SYMS, dv.SYM_TX)[:, dv.CP_TX:]
        y = np.fft.fft(sym, axis=1)
        h = y[1, act] * dv.LTF_PN
        pts = (y[2:, dat] / h[dat_in][None, :]).ravel()
        a.plot(pts.real, pts.imag, ".", ms=1.6, color=BLUE, alpha=0.6)
        a.axhline(0, color=GREY, lw=0.6)
        a.axvline(0, color=GREY, lw=0.6)
        a.set_xlim(-2.2, 2.2)
        a.set_ylim(-2.2, 2.2)
        a.set_aspect("equal")
        a.set_xticks([])
        a.set_yticks([])
        a.set_title(f"signal {snr} dB above the noise", fontsize=9)
    fig.suptitle("QPSK: each subcarrier lands in one of four corners = 2 bits", y=1.0)
    save(fig, "constellation.png")


# ---------------------------------------------------------------- chapter 6

def fig_mini_blocks():
    fig, ax = plt.subplots(figsize=(10.4, 3.2))
    ax.set_xlim(0, 10.2)
    ax.set_ylim(0, 3.2)
    ax.axis("off")
    boxes = (
        (0.1, "antenna\n2.4 GHz", "#dfe8f7"),
        (1.8, "Bluetooth radio\n(AC695N)\nLO 1.5 MHz\nunder the carrier", "#dfe8f7"),
        (3.5, "I/Q tap\n6 million\nsamples/s\n(by DMA)", "#fde3cf"),
        (5.2, "RAM\n88 KB for a\nmodule; a burst\nof ~1.4 ms", "#fde3cf"),
        (6.9, "CPU 120 MHz\n+ hardware FFT\n(demodulate,\ndecode)", "#dcefe3"),
        (8.6, "screen\n128 × 128\n(SPI1)", "#dcefe3"),
    )
    w = 1.4
    for i, (x, lab, col) in enumerate(boxes):
        ax.add_patch(FancyBboxPatch((x, 0.9), w, 1.6, boxstyle="round,pad=0.04", fc=col, ec=GREY))
        ax.text(x + w / 2, 1.7, lab, ha="center", va="center", fontsize=8.5)
        if i < len(boxes) - 1:
            nx = boxes[i + 1][0]
            ax.annotate("", xy=(nx - 0.02, 1.7), xytext=(x + w + 0.06, 1.7),
                        arrowprops=dict(arrowstyle="->", color="black"))
    ax.text(5.1, 0.35, "Rule learned the hard way: nothing may talk to the screen or scan the keys while the tap runs.",
            ha="center", fontsize=8.5, color=RED)
    ax.text(5.1, 2.95, "Inside the UV-5R Mini: a Bluetooth chip turned into a TV receiver (receive only)",
            ha="center", fontsize=10)
    save(fig, "mini-blocks.png")


def fig_mini_budget():
    """measured at 120 MHz (run h7a, docs/uv5rmini-fstv-notes.md)"""
    stages = (("find the packet (STF)", 0.35, ORANGE),
              ("FFTs", 1.5, BLUE),
              ("equalizer", 1.8, GREEN),
              ("Golay + CRC", 0.17, RED))
    fig, ax = plt.subplots(2, 1, figsize=(8.6, 4.6), gridspec_kw={"height_ratios": [1, 1.25]})
    x = 0.0
    for i, (lab, ms, col) in enumerate(stages):
        ax[0].barh(1, ms, left=x, color=col, height=0.5)
        ax[0].text(x + ms / 2 + (0.25 if i == 0 else 0), 1.3, f"{lab}\n{ms} ms",
                   ha="center", va="bottom", fontsize=7.5)
        x += ms
    for k in range(4):
        ax[0].barh(0, 1.344, left=k * 1.344, color="#9bb7e6" if k % 2 else "#c6d6f2", height=0.5,
                   ec="white")
        ax[0].text(k * 1.344 + 0.672, 0, f"packet {k + 1}", ha="center", va="center", fontsize=7.5)
    ax[0].set_yticks([0, 1])
    ax[0].set_yticklabels(["on the air", "Mini's work\nfor one packet"])
    ax[0].set_xlim(0, 5.6)
    ax[0].set_ylim(-0.5, 2.0)
    ax[0].set_xlabel("time (ms)")
    ax[0].set_title("While the Mini decodes one packet (3.8 ms), almost three more fly past", fontsize=10,
                    loc="left")
    L = np.array([6, 5, 4, 3])
    fps = np.array([4.0, 4.8, 6.1, 8.3])
    ax[1].bar(L.astype(str), fps, color=[GREY, GREY, GREY, GREEN])
    for xi, v in zip(range(4), fps):
        ax[1].text(xi, v + 0.15, f"{v} fps", ha="center", fontsize=8)
    ax[1].set_xlabel("packets that pass while the Mini handles one (L)")
    ax[1].set_ylabel("whole pictures a second")
    ax[1].set_ylim(0, 9.8)
    ax[1].set_title("Catching one packet in every L: the Mini reached L = 3 (7.9 fps measured)", fontsize=10,
                    loc="left")
    fig.tight_layout()
    save(fig, "mini-budget.png")


def fig_on_the_radio():
    from PIL import Image
    card = fc.test_card_color()
    ana = np.asarray(Image.open(os.path.join(FIG, "mini-analog-x1a.png")).convert("RGB"))
    dig = np.asarray(Image.open(os.path.join(FIG, "mini-datv-r2a.png")).convert("RGB"))
    fig, ax = plt.subplots(1, 3, figsize=(10.4, 3.5))
    show(ax[0], card, "what the Pluto sent")
    show(ax[1], ana, "the Mini, analog colour\n(10-11 pictures a second)")
    show(ax[2], dig, "the Mini, DATV\n(7-8 pictures a second)")
    save(fig, "on-the-radio.png")


# ---------------------------------------------------------------- chapter 7

def fig_cliff():
    """the same colour card, analog and digital, with more and more noise: equal transmitter
    peak (the Pluto's limit), noise measured against that peak, over the Mini's 6 MHz"""
    rng = np.random.default_rng(11)
    card = fc.test_card_color()
    za = np.tile(fc.field_iq(card, FS, "color"), 2)
    zd = datv_at_6ms(dv.modulate_frame(card))
    zd = np.concatenate([zd[-2000:], zd, zd[:2000]])
    levels = (30, 20, 16, 14, 13, 12)
    fig, ax = plt.subplots(2, len(levels), figsize=(11.6, 4.4))
    for j, nd in enumerate(levels):
        sig = 10 ** (-nd / 20) / np.sqrt(2)
        ra = frx.receive(za + sig * (rng.standard_normal(len(za)) + 1j * rng.standard_normal(len(za))),
                         FS, "color")
        rd = dv.receive(zd + sig * (rng.standard_normal(len(zd)) + 1j * rng.standard_normal(len(zd))), FS)
        blank = np.zeros((fc.H, fc.W, 3), np.uint8)
        show(ax[0, j], ra["picture"] if ra["picture"] is not None else blank, f"noise {nd} dB\nbelow the peak")
        show(ax[1, j], rd["picture"] if rd["picture"] is not None else blank)
        ax[1, j].set_xlabel(f"{rd['strips_got']}/30 strips", fontsize=8)
        print(f"  cliff {nd} dB: analog lock {ra['lock']}, digital {dv.summary(rd)}")
    ax[0, 0].set_ylabel("analog", fontsize=10)
    ax[1, 0].set_ylabel("DATV", fontsize=10)
    fig.suptitle("Stronger ←  the same picture through more and more noise  → weaker", y=1.02)
    save(fig, "cliff.png")


def fig_rates():
    picture_bits = dv.STRIPS_PER_FRAME * dv.PKT_PAYLOAD_BYTES * 8   # one DXT1 picture: 7,680 bytes
    rows = (("70 cm FSK, 2,400 bit/s\n(the BK4829 in our HTs)", 2400),
            ("2 m OFDM idea, ~30 kbit/s\n(the Mini's FM-chip I/Q)", 30_000),
            ("13 cm DATV, 1.56 Mbit/s\n(after its error correction)", 744 * dv.PKT_BYTES * 8))
    fig, ax = plt.subplots(figsize=(8.2, 2.8))
    for i, (lab, rate) in enumerate(rows):
        secs = picture_bits / rate
        ax.barh(i, secs, color=(GREY, ORANGE, GREEN)[i])
        txt = f"{secs:.3g} s a picture" if secs >= 0.1 else f"{secs * 1e3:.0f} ms a picture"
        ax.text(secs * 1.15, i, txt, va="center", fontsize=8.5)
    ax.set_yticks(range(3))
    ax.set_yticklabels([r[0] for r in rows], fontsize=8.5)
    ax.set_xscale("log")
    ax.set_xlim(0.01, 300)
    ax.set_xlabel("time to send one 128 × 120 DXT1 picture (7,680 bytes), log scale")
    save(fig, "rates.png")


def main():
    os.makedirs(FIG, exist_ok=True)
    for f in (fig_cards, fig_scan, fig_line, fig_field, fig_spectrum, fig_color, fig_dxt1,
              fig_golay, fig_ofdm, fig_packet, fig_constellation, fig_mini_blocks,
              fig_mini_budget, fig_on_the_radio, fig_cliff, fig_rates):
        f()


if __name__ == "__main__":
    main()
