#!/usr/bin/env python3
"""Draws the two figures of the signal detection course (docs/signal-course/).

figures/chain.png: the K6's receiver chain and the two doors into the MCU (lesson 2).
figures/levels.png: every signal level from the K6 bench runs of 7 to 11 November 2026 on one
scale (lesson 3), from docs/k6-acars.md, docs/k6-dmr.md and docs/k6-fesw.md. The radio's own
meter is good to a few dB.

    pip install numpy matplotlib
    python3 docs/signal-course/make_figures.py        # writes docs/signal-course/figures/*.png

SPDX-License-Identifier: MIT
"""
import os

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402
from matplotlib.patches import FancyBboxPatch  # noqa: E402

HERE = os.path.dirname(os.path.abspath(__file__))
FIG = os.path.join(HERE, "figures")

INK = "#1d2b36"
QUIET = "#5b6b78"
EDGE = "#7b8a96"
HOT = "#e8772e"
MUTED = "#8fa3b3"

plt.rcParams.update({"figure.dpi": 110, "font.size": 10})


def save(fig, name):
    os.makedirs(FIG, exist_ok=True)
    fig.savefig(os.path.join(FIG, name), bbox_inches="tight", facecolor="white")
    plt.close(fig)
    print("wrote figures/" + name)


def fig_chain():
    # the layout of the course's original diagram, in its 760 x 486 units (y down)
    fig, ax = plt.subplots(figsize=(8.6, 5.5))
    ax.set_xlim(0, 760)
    ax.set_ylim(486, 0)
    ax.axis("off")

    def box(x, y, w, h, name, body=None, hot=False):
        ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0,rounding_size=8",
                                    fc=HOT if hot else "white", alpha=0.16 if hot else 1,
                                    ec="none"))
        ax.add_patch(FancyBboxPatch((x, y), w, h, boxstyle="round,pad=0,rounding_size=8",
                                    fc="none", ec=HOT if hot else EDGE, lw=2 if hot else 1.2))
        if body:
            ax.text(x + w / 2, y + h / 2 - 7, name, ha="center", va="center", color=INK, weight="bold")
            ax.text(x + w / 2, y + h / 2 + 10, body, ha="center", va="center", color=QUIET, fontsize=8.5)
        else:
            ax.text(x + w / 2, y + h / 2, name, ha="center", va="center", color=INK,
                    weight="bold" if y > 150 else "normal")

    def arrow(pts, head=True):
        xs, ys = zip(*pts)
        if head:
            ax.plot(xs[:-1], ys[:-1], color=EDGE, lw=1.2)
            ax.annotate("", xy=pts[-1], xytext=pts[-2],
                        arrowprops=dict(arrowstyle="-|>", color=EDGE, lw=1.2, shrinkA=0, shrinkB=0))
        else:
            ax.plot(xs, ys, color=EDGE, lw=1.2)

    ax.text(24, 30, "AM audio never reaches the parts that hand bits to the MCU",
            fontsize=12.5, weight="bold", color=INK)
    box(24, 56, 140, 48, "Antenna")
    box(208, 56, 140, 48, "Front end")
    box(392, 56, 140, 48, "Mixer (to the IF)")
    box(576, 56, 140, 48, "Channel filter")
    box(80, 172, 220, 56, "IF tap (GP0 pin)", "nearly deaf: needs about -79 dBm")
    box(435, 172, 170, 56, "FM discriminator", "sees frequency")
    box(624, 172, 112, 56, "AM detector", "sees loudness", hot=True)
    box(312, 296, 164, 56, "Plain FSK receiver", "up to 6,348 samples/s")
    box(492, 296, 142, 56, "Tone receiver", "1200 bits/s tones")
    box(650, 296, 86, 56, "Speaker")
    box(90, 406, 550, 56, "MCU: our firmware", "can read only the IF tap and the two FSK receivers")

    arrow([(164, 80), (208, 80)])
    arrow([(348, 80), (392, 80)])
    arrow([(532, 80), (576, 80)])
    arrow([(430, 104), (430, 140), (190, 140), (190, 172)])
    arrow([(600, 104), (600, 140), (520, 140), (520, 172)])
    arrow([(680, 104), (680, 172)])
    arrow([(520, 228), (520, 262)], head=False)
    arrow([(394, 262), (664, 262)], head=False)
    arrow([(394, 262), (394, 296)])
    arrow([(563, 262), (563, 296)])
    arrow([(664, 262), (664, 296)])
    arrow([(712, 228), (712, 296)])
    arrow([(190, 228), (190, 406)])
    arrow([(394, 352), (394, 406)])
    arrow([(563, 352), (563, 406)])
    ax.text(310, 134, "taken before the channel filter", ha="center", color=QUIET, fontsize=8.5)
    ax.text(736, 374, "AF source picks one.", ha="right", color=QUIET, fontsize=8.5)
    ax.text(736, 392, "MCU can't hear it.", ha="right", color=INK, fontsize=8.5, weight="bold")
    save(fig, "chain.png")


# SITE-SPECIFIC: the "at our site" rows are the bench station's own measurements
LEVELS = [
    ("IF tap: weakest signal it decodes", -79, -79, False),
    ("Zero IF floor (the only AM path in)", -93, -93, False),
    ("Real ACARS carriers at our site", -106, -103, True),
    ("2 m floor at our site (varies by day)", -111, -102, False),
    ("Chip floor, normal IF, 6 m", -117, -117, False),
    ("DMR detection edge, chip path", -122, -122, False),
    ("Chip floor on 70 cm", -132, -132, False),
    ("Physics limit (kTB, 12.5 kHz)", -133, -133, False),
    ("Chip alone, front end switched off", -154, -151, False),
]


def fig_levels():
    fig, ax = plt.subplots(figsize=(8.6, 4.4))
    n = len(LEVELS)
    for i, (name, lo, hi, hot) in enumerate(LEVELS):
        y = n - 1 - i
        c = HOT if hot else MUTED
        if lo != hi:
            ax.plot([lo, hi], [y, y], color=c, lw=2.5)
        ax.plot([(lo + hi) / 2], [y], "o", color=c, ms=8)
        ax.text(hi + 2, y, "%d dBm" % lo if lo == hi else "%d to %d" % (lo, hi), va="center",
                fontsize=9, color=INK if hot else QUIET, weight="bold" if hot else "normal")
    ax.set_yticks(range(n))
    ax.set_yticklabels([r[0] for r in LEVELS][::-1], fontsize=9.5)
    for lab, r in zip(ax.get_yticklabels(), LEVELS[::-1]):
        if r[3]:
            lab.set_fontweight("bold")
    ax.set_xlim(-160, -62)
    ax.set_xticks([-160, -140, -120, -100, -80])
    ax.xaxis.tick_top()
    ax.grid(axis="x", color="#e3e8ec")
    ax.set_axisbelow(True)
    for s in ("right", "bottom", "left"):
        ax.spines[s].set_visible(False)
    ax.tick_params(axis="y", length=0)
    ax.set_title("Real aircraft arrived 10 dB under the only path that let AM in\n"
                 "signal level in dBm at the K6, stronger to the right; the radio's own meter, good to a few dB",
                 loc="left", fontsize=10.5, color=INK, pad=24)
    save(fig, "levels.png")


def main():
    fig_chain()
    fig_levels()


if __name__ == "__main__":
    main()
