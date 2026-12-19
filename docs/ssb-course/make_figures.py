#!/usr/bin/env python3
"""Draws the figures of the SSB course (docs/ssb-course/).

The curves come from the Mini's measured tables in radios/uv5rmini/tools/data/ (cdcss_cal.json,
fskhold_cal.json, bias_cal.json, pagain_map.json) and the gain ladder the voice generator builds
from them (radios/uv5rmini/tools/mini_fmssb.py). The scores in fig. progress are the bench runs'
numbers in docs/uv5rmini-characteristics.md. Everything else is drawn from synthetic signals made
here: no recording is needed.

    pip install numpy scipy matplotlib
    python3 docs/ssb-course/make_figures.py        # writes docs/ssb-course/figures/*.png

SPDX-License-Identifier: MIT
"""
import json
import os
import sys

import numpy as np
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
FIG = os.path.join(HERE, "figures")
DATA = os.path.join(HERE, "..", "..", "radios", "uv5rmini", "tools", "data")
sys.path.insert(0, os.path.join(HERE, "..", "..", "radios", "uv5rmini", "tools"))
import mini_fmssb as fm  # noqa: E402

BLUE = "#2a6fdb"
ORANGE = "#e8772e"
GREEN = "#2e9e5b"
GREY = "#777777"
RED = "#c8323c"

plt.rcParams.update({
    "figure.dpi": 110,
    "font.size": 10,
    "axes.spines.top": False,
    "axes.spines.right": False,
})


def load(name):
    with open(os.path.join(DATA, name)) as f:
        return json.load(f)


def save(fig, name):
    os.makedirs(FIG, exist_ok=True)
    fig.savefig(os.path.join(FIG, name), bbox_inches="tight")
    plt.close(fig)
    print("wrote figures/" + name)


def speech_bump(f):
    """a voice's spectrum, roughly: 300-3000 Hz, loudest low"""
    s = np.where((f > 300) & (f < 3000), 1.0, 0.0)
    return s * (1.1 - f / 3600.0)


def fig_sidebands():
    fig, ax = plt.subplots(3, 1, figsize=(7.5, 6.2), sharex=False)
    f = np.linspace(0, 3500, 700)
    ax[0].fill_between(f, speech_bump(f), color=BLUE, alpha=0.6)
    ax[0].set_xlim(0, 3500)
    ax[0].set_title("A voice: sound from 300 to 3000 Hz")
    ax[0].set_xlabel("audio frequency (Hz)")

    d = np.linspace(-3500, 3500, 1400)
    for a, title, lsb, carrier in ((ax[1], "AM: a carrier and two mirror-image sidebands", True, True),
                                   (ax[2], "SSB (upper sideband): one sideband, no carrier", False, False)):
        a.fill_between(d, speech_bump(d), color=BLUE, alpha=0.6, label="upper sideband")
        if lsb:
            a.fill_between(d, speech_bump(-d), color=ORANGE, alpha=0.6, label="lower sideband")
        if carrier:
            a.bar([0], [2.2], width=60, color=RED, label="carrier")
        a.set_xlim(-3500, 3500)
        a.set_ylim(0, 2.4)
        a.set_title(title)
        a.set_xlabel("Hz from the carrier's frequency")
        a.legend(loc="upper left", fontsize=8, frameon=False)
    for a in ax:
        a.set_yticks([])
    fig.tight_layout()
    save(fig, "sidebands.png")


def fig_polar():
    """a two-tone SSB signal (1000 and 1500 Hz, equal): its wave, envelope, frequency and I/Q path"""
    fs = 200_000
    t = np.arange(int(fs * 0.004)) / fs
    z = np.exp(2j * np.pi * 1000 * t) + 0.8 * np.exp(2j * np.pi * 1500 * t)
    carrier = 20_000                       # drawn on a slow carrier so the wave can be seen
    wave = np.real(z * np.exp(2j * np.pi * carrier * t))
    env = np.abs(z)
    inst = np.diff(np.unwrap(np.angle(z))) * fs / (2 * np.pi)
    ms = t * 1000
    fig = plt.figure(figsize=(8.5, 6))
    a1 = fig.add_subplot(2, 2, (1, 2))
    a1.plot(ms, wave, color=GREY, lw=0.6, label="the radio wave")
    a1.plot(ms, env, color=RED, lw=1.8, label="its strength (envelope)")
    a1.plot(ms, -env, color=RED, lw=1.8)
    a1.set_xlabel("time (ms)")
    a1.set_title("Two tones, 1000 and 1500 Hz, sent as SSB")
    a1.legend(loc="upper center", bbox_to_anchor=(0.5, -0.18), ncol=2, fontsize=8, frameon=False)
    a2 = fig.add_subplot(2, 2, 3)
    a2.plot(ms[1:], inst, color=BLUE)
    a2.set_ylim(500, 2000)
    a2.text(1.15, 650, "at each dip it swings\nfar off the chart", fontsize=8, color=GREY)
    a2.set_xlabel("time (ms)")
    a2.set_ylabel("Hz over the dial")
    a2.set_title("Its frequency, moment by moment")
    a3 = fig.add_subplot(2, 2, 4)
    a3.plot(z.real, z.imag, color=GREEN)
    a3.plot([0], [0], "k+", ms=10)
    a3.set_aspect("equal")
    a3.set_title("The same signal as an arrow (I and Q)")
    a3.set_xlabel("I")
    a3.set_ylabel("Q")
    fig.tight_layout()
    save(fig, "polar.png")


def fig_steering():
    cd = load("cdcss_cal.json")
    fk = load("fskhold_cal.json")
    fig, ax = plt.subplots(1, 2, figsize=(9, 3.8))
    for side, sty in (("pos", "-o"), ("neg", "-o")):
        g, h = zip(*cd[side])
        ax[0].plot(g, h, sty, color=ORANGE, ms=3)
    g, h = zip(*fk["pos"])
    ax[0].plot(g, h, "-o", color=BLUE, ms=3)
    ax[0].text(60, 4300, "held FSK, REG_70", color=BLUE)
    ax[0].text(40, -1500, "tone code, REG_51", color=ORANGE)
    ax[0].axhline(0, color=GREY, lw=0.6)
    ax[0].set_xlabel("gain number g written")
    ax[0].set_ylabel("carrier moves (Hz)")
    ax[0].set_title("How far each control moves the carrier")

    rates = np.array([100, 150, 200, 250, 300, 1000, 1744])
    # REG_51's swing at each toggle rate (runs mini-cdcss3c, mini-cdcurve3): full, full, slight
    # loss, half, gone; REG_70's held FSK kept its full swing at every rate (run mini-fskdc2)
    r51 = np.array([1.0, 1.0, 0.85, 0.5, 0.0, 0.0, 0.0])
    r70 = np.ones_like(rates, float)
    ax[1].semilogx(rates, r51, "-o", color=ORANGE, label="tone code (REG_51)")
    ax[1].semilogx(rates, r70, "-o", color=BLUE, label="held FSK (REG_70)")
    ax[1].set_ylim(-0.05, 1.15)
    ax[1].set_xlabel("how often the carrier is flipped (times a second)")
    ax[1].set_ylabel("swing kept (1 = all)")
    ax[1].set_title("How fast each control can move it")
    ax[1].legend(fontsize=8, frameon=False, loc="lower left")
    fig.tight_layout()
    save(fig, "steering.png")


def fig_envelope():
    b = load("bias_cal.json")
    bias, lev = zip(*b["level_db"])
    gm = load("pagain_map.json")
    codes, d = fm.gain_ladder(gm, 120, deep=True)
    fig, ax = plt.subplots(1, 2, figsize=(9, 3.8))
    ax[0].plot(bias, lev, "-o", color=ORANGE, ms=3)
    ax[0].axvspan(84, 85, color=RED, alpha=0.25)
    ax[0].text(90, -20, "a 7 dB jump\nbetween 84 and 85", color=RED, fontsize=9)
    ax[0].text(5, -33, "72 and under: off", color=GREY, fontsize=9)
    ax[0].set_xlabel("amplifier bias (REG_36 high byte)")
    ax[0].set_ylabel("level (dB from full)")
    ax[0].set_title("Slow and lumpy: the amplifier's bias")
    ax[1].step(np.arange(len(d)), d, where="mid", color=GREEN)
    ax[1].plot(np.arange(len(d)), d, "o", color=GREEN, ms=3)
    ax[1].set_xticks(np.arange(len(d)))
    ax[1].set_xticklabels(["%02X" % c for c in codes], rotation=90, fontsize=7)
    ax[1].set_xlabel("driver-gain code at bias 120 (REG_36 low byte)")
    ax[1].set_ylabel("level (dB from the loudest rung)")
    ax[1].set_title("Fast and even: the driver-gain ladder")
    fig.tight_layout()
    save(fig, "envelope.png")


def fig_tracking():
    """a gliding tone sent by steps: setting each step's frequency from the wanted frequency drifts
    off in phase; picking each step to land on the wanted phase stays on it"""
    rate = 4000
    fs = 64 * rate
    secs = 0.03
    t = np.arange(int(fs * secs)) / fs
    f_want = 900 + 500 * np.sin(2 * np.pi * 40 * t) + 250 * np.sin(2 * np.pi * 170 * t)
    ph_want = 2 * np.pi * np.cumsum(f_want) / fs
    step = fs // rate
    ladder = np.arange(100, 2600, 43.4)           # steps like REG_70's between g 32 and g 64

    def run(closed):
        ph = 0.0
        out = np.zeros_like(t)
        for i in range(0, len(t), step):
            j = min(i + step, len(t)) - 1
            if closed:          # land on the wanted phase at the step's end
                need = (ph_want[j] - ph) / (2 * np.pi) * rate
            else:               # the wanted frequency at the step's start
                need = f_want[i]
            f = ladder[np.argmin(np.abs(ladder - need))]
            k = np.arange(i, j + 1)
            out[k] = ph + 2 * np.pi * f * (k - i + 1) / fs
            ph = out[j]
        return out

    fig, ax = plt.subplots(1, 1, figsize=(7.5, 3.4))
    for closed, col, lab in ((False, ORANGE, "each step set to the wanted frequency"),
                             (True, BLUE, "each step picked to land on the wanted phase")):
        err = np.degrees(np.angle(np.exp(1j * (run(closed) - ph_want))))
        ax.plot(t * 1000, err, color=col, label=lab)
    ax.axhline(0, color=GREY, lw=0.6)
    ax.set_ylim(-190, 190)
    ax.set_yticks([-180, -90, 0, 90, 180])
    ax.set_xlabel("time (ms)")
    ax.set_ylabel("phase error (degrees)")
    ax.set_title("4,000 steps a second, 43 Hz between choices")
    ax.legend(fontsize=8, frameon=False, loc="lower left")
    fig.tight_layout()
    save(fig, "tracking.png")


def fig_progress():
    # STOI of the 11 s clip's two overs on the air, from docs/uv5rmini-characteristics.md
    # (the frequency-only line is the 15 s clip of run mini-fmssb4)
    steps = [
        ("frequency only", 0.50, 0.53),
        ("+ envelope by the bias", 0.59, 0.61),
        ("+ phase tracking", 0.63, 0.68),
        ("+ envelope by the driver gains", 0.65, 0.69),
        ("+ 4,000 writes a second, deeper ladder", 0.71, 0.76),
    ]
    fig, ax = plt.subplots(figsize=(7.5, 3.2))
    y = np.arange(len(steps))[::-1]
    for yy, (name, a, b) in zip(y, steps):
        ax.barh(yy, (a + b) / 2, color=BLUE, alpha=0.75)
        ax.plot([a, b], [yy, yy], "k|", ms=10)
        ax.text(b + 0.012, yy, "%.2f / %.2f" % (a, b), va="center", fontsize=8)
    ax.axvline(0.54, color=GREY, ls="--", lw=1)
    ax.text(0.545, y[0] + 0.55, "the best that frequency alone can do (model)", fontsize=7, color=GREY)
    ax.set_ylim(-0.6, y[0] + 0.9)
    ax.set_yticks(y)
    ax.set_yticklabels([s[0] for s in steps], fontsize=8)
    ax.set_xlim(0.3, 0.9)
    ax.set_xlabel("STOI on the air (two overs of one clip)")
    ax.set_title("Five steps toward clear SSB from the Mini")
    fig.tight_layout()
    save(fig, "progress.png")


def main():
    fig_sidebands()
    fig_polar()
    fig_steering()
    fig_envelope()
    fig_tracking()
    fig_progress()


if __name__ == "__main__":
    main()
