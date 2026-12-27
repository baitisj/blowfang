#!/usr/bin/env python3
"""Build a clean, deduplicated English + amateur-radio sentence corpus for SottoTTS (Path B).

Combines:
  - ~80% clean conversational English sentences from public-domain Project Gutenberg books
    (or user-supplied --extra-txt files), filtered to crisp 25..160 char ASCII sentences.
  - ~20% synthetic amateur-radio & telemetry sentences (callsigns, NATO phonetics,
    frequencies, signal reports, battery/voltage/weather, APRS/pager messages, numbers).
  - Strictly excludes all 55 held-out evaluation sentences from tools/tts_compare.py.

Usage:
  python3 tools/sotto_tts/make_corpus.py --out-dir ~/blowfang-work/sotto-tts/corpus --n-train 4800 --n-val 150

SPDX-License-Identifier: MIT
"""
import argparse
import os
import random
import re
import sys
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tts_compare as tc  # noqa: E402

# Clean, modern-phrasing public-domain books on Project Gutenberg
GUTENBERG_URLS = (
    "https://www.gutenberg.org/cache/epub/1661/pg1661.txt",  # Adventures of Sherlock Holmes
    "https://www.gutenberg.org/cache/epub/2852/pg2852.txt",  # Hound of the Baskervilles
    "https://www.gutenberg.org/cache/epub/215/pg215.txt",    # Call of the Wild
    "https://www.gutenberg.org/cache/epub/35/pg35.txt",      # The Time Machine
    "https://www.gutenberg.org/cache/epub/120/pg120.txt",    # Treasure Island
)

NATO = (
    "alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel",
    "india", "juliett", "kilo", "lima", "mike", "november", "oscar", "papa",
    "quebec", "romeo", "sierra", "tango", "uniform", "victor", "whiskey",
    "x-ray", "yankee", "zulu",
)
DIGITS = ("zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine")
LETTERS = tuple("ABCDEFGHIJKLMNOPQRSTUVWXYZ")
CALL_PREFIXES = ("K", "W", "N", "A", "KA", "KB", "KC", "KD", "KE", "KF", "KG", "KI", "KJ", "KK",
                 "WA", "WB", "WD", "AA", "AB", "AC", "AD", "AE", "AF", "AG", "AI", "AJ", "AK", "VE")
MODES = ("F M", "D M R", "M seventeen", "sotto", "F S K", "C W", "single sideband", "A P R S", "P O C S A G")
CONDITIONS = ("clear", "cloudy", "overcast", "light rain", "foggy", "windy", "partly sunny", "snow showers")
DIRS = ("north", "south", "east", "west", "northeast", "northwest", "southeast", "southwest")
PLACES = ("the bench", "the ridge", "the hilltop", "base camp", "the mobile", "the repeater", "station two", "the harbor")
NAMES = ("Jeff", "Alex", "Sam", "Chris", "Jordan", "Morgan", "Taylor", "Casey", "Riley", "Jamie")


def norm_key(s: str) -> str:
    return re.sub(r"[^a-z0-9 ]", "", s.lower()).strip()


def strip_gutenberg(text: str) -> str:
    m1 = re.search(r"\*\*\*\s*START OF (?:THE|THIS) PROJECT GUTENBERG.*?\*\*\*", text, re.S | re.I)
    if m1:
        text = text[m1.end():]
    m2 = re.search(r"\*\*\*\s*END OF (?:THE|THIS) PROJECT GUTENBERG.*", text, re.S | re.I)
    if m2:
        text = text[:m2.start()]
    return text


def extract_clean_sentences(raw: str) -> list[str]:
    text = raw.replace("\r\n", "\n")
    # Normalize quotes and dashes
    text = text.replace("“", '"').replace("”", '"').replace("‘", "'").replace("’", "'")
    text = text.replace("—", ", ").replace("--", ", ").replace("_", "")
    # Collapse paragraph line wraps while keeping paragraph breaks
    paras = re.split(r"\n\s*\n", text)
    out = []
    for p in paras:
        p = re.sub(r"\s+", " ", p).strip()
        if not p:
            continue
        # Split on sentence-ending punctuation
        for s in re.split(r"(?<=[.!?])\s+(?=[A-Z\"])", p):
            s = s.strip().strip('"').strip()
            if not (28 <= len(s) <= 155):
                continue
            if not s[-1] in ".!?":
                continue
            # Require clean ASCII English without chapter headers, digits, or awkward symbols
            if not re.fullmatch(r"[A-Za-z ,.'!?;:\-]+", s):
                continue
            if s.isupper():
                continue
            # Avoid abbreviations like "Mr." / "Dr." / "St." getting split awkwardly or all-caps roman numerals
            if re.search(r"\b(?:CHAPTER|SECTION|PART|ACT|SCENE|I{2,}|IV|VI{1,3}|IX|XI)\b", s):
                continue
            words = s.split()
            if not (5 <= len(words) <= 26):
                continue
            out.append(s)
    return out


def spell_callsign(rng: random.Random) -> str:
    pfx = rng.choice(CALL_PREFIXES)
    num = rng.randint(0, 9)
    sfx_len = rng.choice((1, 2, 2, 3, 3, 3))
    sfx = "".join(rng.choice(LETTERS) for _ in range(sfx_len))
    raw = f"{pfx}{num}{sfx}"
    if rng.random() < 0.35:
        return " ".join(NATO[ord(c) - 65] if c.isalpha() else DIGITS[int(c)] for c in raw)
    return " ".join(DIGITS[int(c)] if c.isdigit() else c for c in raw)


def spell_freq(rng: random.Random) -> str:
    band = rng.choice(("2m", "70cm", "70cm", "hf"))
    if band == "2m":
        mhz = rng.randint(144, 147)
        khz = rng.choice((0, 50, 100, 150, 200, 390, 520, 610, 760, 880, 940))
        s = f"{mhz}.{khz:03d}"
    elif band == "70cm":
        mhz = rng.randint(430, 449)
        khz = rng.choice((0, 125, 250, 500, 600, 725, 850, 925))
        s = f"{mhz}.{khz:03d}".rstrip("0")
        if s.endswith("."):
            s += "0"
    else:
        mhz = rng.choice((3, 7, 10, 14, 18, 21, 28))
        khz = rng.randint(10, 350)
        s = f"{mhz}.{khz:03d}"
    return " ".join("point" if c == "." else DIGITS[int(c)] for c in s)


def spell_int(n: int) -> str:
    ones = ("zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
            "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
            "seventeen", "eighteen", "nineteen")
    tens = ("", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety")
    if n < 20:
        return ones[n]
    if n < 100:
        t, o = divmod(n, 10)
        return tens[t] if o == 0 else f"{tens[t]} {ones[o]}"
    h, r = divmod(n, 100)
    return f"{ones[h]} hundred" if r == 0 else f"{ones[h]} hundred {spell_int(r)}"


def generate_radio_sentences(n: int, seed: int = 42) -> list[str]:
    rng = random.Random(seed)
    out = []
    for _ in range(n * 2):
        if len(out) >= n:
            break
        kind = rng.randint(0, 9)
        cs = spell_callsign(rng)
        fq = spell_freq(rng)
        mode = rng.choice(MODES)
        if kind == 0:
            s = f"This is {cs}, monitoring {fq} megahertz on {mode}."
        elif kind == 1:
            pkts = spell_int(rng.randint(1, 24))
            errs = rng.choice(("no errors", "one error", "two errors"))
            s = f"Received {mode} packet from {cs}. {pkts.capitalize()} packets, {errs}."
        elif kind == 2:
            s_unit = spell_int(rng.randint(1, 9))
            snr = spell_int(rng.randint(1, 25))
            s = f"Signal report from {cs}: S {s_unit}, signal to noise {snr} decibels."
        elif kind == 3:
            volts_i = rng.randint(6, 13)
            volts_d = rng.randint(0, 9)
            pct = spell_int(rng.randint(10, 99))
            s = f"Battery voltage is {spell_int(volts_i)} point {DIGITS[volts_d]} volts, {pct} percent remaining."
        elif kind == 4:
            deg = spell_int(rng.randint(0, 38))
            wind = spell_int(rng.randint(2, 30))
            s = f"Weather at {rng.choice(PLACES)}: {rng.choice(CONDITIONS)}, {deg} degrees, wind {wind} from the {rng.choice(DIRS)}."
        elif kind == 5:
            ch = spell_int(rng.randint(1, 99))
            s = f"Channel {ch}, frequency {fq}, tone {spell_int(rng.choice((67, 88, 100, 103, 123, 141, 156)))} point {DIGITS[rng.randint(0, 9)]}."
        elif kind == 6:
            hh = spell_int(rng.randint(0, 23))
            mm = spell_int(rng.randint(10, 59))
            s = f"Message from {rng.choice(NAMES)} at {hh} {mm} Zulu. Meet at {rng.choice(PLACES)}."
        elif kind == 7:
            n1 = spell_int(rng.randint(10, 350))
            s = f"Echo test on {fq}. {n1.capitalize()} frames decoded cleanly by {cs}."
        elif kind == 8:
            # Pure phonetics + digits drill so every letter and number has strong coverage
            chunk = " ".join(rng.choice(NATO) for _ in range(rng.randint(4, 7)))
            nums = " ".join(rng.choice(DIGITS) for _ in range(rng.randint(3, 5)))
            s = f"Phonetic check: {chunk}, numbers {nums}."
        else:
            s = rng.choice((
                f"Low battery warning on channel {spell_int(rng.randint(1, 64))}. Please charge the radio soon.",
                f"Repeater {cs} active on {fq}. Offset minus five megahertz.",
                f"Calling {cs}, this is {spell_callsign(rng)}, over.",
                f"Range test passed at {rng.choice(PLACES)}. Copy loud and clear.",
                f"Pager alert received. Check the screen for message number {spell_int(rng.randint(1, 50))}.",
                f"Switching to {mode} mode on {fq}. Standing by for reply.",
            ))
        out.append(s)
    return out


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--out-dir", required=True, help="directory to write train.txt and val.txt")
    ap.add_argument("--n-train", type=int, default=4800, help="training sentences (default: 4800)")
    ap.add_argument("--n-val", type=int, default=150, help="validation sentences (default: 150)")
    ap.add_argument("--radio-frac", type=float, default=0.20, help="fraction of ham-radio/telemetry sentences")
    ap.add_argument("--extra-txt", action="append", default=[], help="optional local text file(s) to include")
    ap.add_argument("--no-download", action="store_true", help="skip Project Gutenberg download")
    ap.add_argument("--seed", type=int, default=2026)
    a = ap.parse_args(argv)

    out_dir = Path(a.out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    cache_dir = out_dir / "raw_cache"
    cache_dir.mkdir(exist_ok=True)

    # Strictly exclude all 55 held-out evaluation sentences from blowfang/tools/tts_compare.py
    heldout = {norm_key(s) for s in (tc.SENTENCES + tc.MORE)}

    english_pool = []
    for p in a.extra_txt:
        english_pool.extend(extract_clean_sentences(Path(p).read_text(encoding="utf-8", errors="ignore")))

    if not a.no_download:
        for url in GUTENBERG_URLS:
            fname = cache_dir / os.path.basename(url)
            if not fname.is_file():
                print(f"Downloading {url}...", flush=True)
                urllib.request.urlretrieve(url, fname)
            raw = strip_gutenberg(fname.read_text(encoding="utf-8", errors="ignore"))
            english_pool.extend(extract_clean_sentences(raw))

    rng = random.Random(a.seed)
    seen = set(heldout)
    clean_eng = []
    rng.shuffle(english_pool)
    for s in english_pool:
        k = norm_key(s)
        if k and k not in seen:
            seen.add(k)
            clean_eng.append(s)

    total = a.n_train + a.n_val
    n_radio = int(round(total * a.radio_frac))
    n_eng = total - n_radio
    if len(clean_eng) < n_eng:
        print(f"warning: only {len(clean_eng)} English sentences available (wanted {n_eng})", file=sys.stderr)
        n_eng = len(clean_eng)

    radio_raw = generate_radio_sentences(n_radio + 50, seed=a.seed + 1)
    clean_radio = []
    for s in radio_raw:
        k = norm_key(s)
        if k and k not in seen:
            seen.add(k)
            clean_radio.append(s)
        if len(clean_radio) >= n_radio:
            break

    all_sents = clean_eng[:n_eng] + clean_radio[:n_radio]
    rng.shuffle(all_sents)
    val_sents = all_sents[: a.n_val]
    train_sents = all_sents[a.n_val :]

    (out_dir / "train.txt").write_text("\n".join(train_sents) + "\n", encoding="utf-8")
    (out_dir / "val.txt").write_text("\n".join(val_sents) + "\n", encoding="utf-8")
    print(f"Wrote {len(train_sents)} train + {len(val_sents)} val sentences to {out_dir} "
          f"({n_eng} English + {len(clean_radio[:n_radio])} radio; 0 overlap with tts_compare.py)")


if __name__ == "__main__":
    main()
