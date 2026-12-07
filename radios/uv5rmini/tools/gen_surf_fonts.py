#!/usr/bin/env python3
"""Writes radios/uv5rmini/mod/surf_fonts.h: the fonts the Mini's SURF module draws with.

    python3 radios/uv5rmini/tools/gen_surf_fonts.py            write the header
    python3 radios/uv5rmini/tools/gen_surf_fonts.py --check    1 if the header is not what this writes

Two come from embedded-graphics 0.8's FONT_6X10 and FONT_10X20 (MIT/Apache-2.0, cut from the
X11 misc-fixed fonts, which are public domain), by way of the tables the UV-21 base keeps of
them (radios/uv21/base/mono_glyphs.h): the same pixels on both radios. The other two are
drawn here: 5 x 7 capitals (the Mini image's own letters and digits, platform/lcd.c, with the
punctuation SURF's lines use) and 3 x 5 digits for the axis's labels. The fifth is the UV-21's
5 x 5 capitals for text on the panel's colour stripes (radios/uv21/base/font55.h, blowfang's
own): the same glyphs, here for mod/stripes.c, which asks the Mini's glass how its stripes run.
SPDX-License-Identifier: MIT"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
MONO = os.path.join(HERE, "..", "..", "uv21", "base", "mono_glyphs.h")
FONT55 = os.path.join(HERE, "..", "..", "uv21", "base", "font55.h")
OUT = os.path.join(HERE, "..", "mod", "surf_fonts.h")

# 5 x 7, a row a byte, bit 4 the left dot: ' ' to '_' (0x20-0x5F)
CAPS = {
    " ": "00 00 00 00 00 00 00", "!": "04 04 04 04 04 00 04", '"': "0A 0A 00 00 00 00 00",
    "#": "0A 0A 1F 0A 1F 0A 0A", "$": "04 0F 14 0E 05 1E 04", "%": "18 19 02 04 08 13 03",
    "&": "0C 12 14 08 15 12 0D", "'": "04 04 00 00 00 00 00", "(": "02 04 08 08 08 04 02",
    ")": "08 04 02 02 02 04 08", "*": "00 04 15 0E 15 04 00", "+": "00 04 04 1F 04 04 00",
    ",": "00 00 00 00 0C 04 08", "-": "00 00 00 1F 00 00 00", ".": "00 00 00 00 00 0C 0C",
    "/": "00 01 02 04 08 10 00",
    "0": "0E 11 13 15 19 11 0E", "1": "04 0C 04 04 04 04 0E", "2": "0E 11 01 02 04 08 1F",
    "3": "1E 01 01 0E 01 01 1E", "4": "02 06 0A 12 1F 02 02", "5": "1F 10 1E 01 01 11 0E",
    "6": "06 08 10 1E 11 11 0E", "7": "1F 01 02 04 08 08 08", "8": "0E 11 11 0E 11 11 0E",
    "9": "0E 11 11 0F 01 02 0C",
    ":": "00 0C 0C 00 0C 0C 00", ";": "00 0C 0C 00 0C 04 08", "<": "02 04 08 10 08 04 02",
    "=": "00 00 1F 00 1F 00 00", ">": "08 04 02 01 02 04 08", "?": "0E 11 01 02 04 00 04",
    "@": "0E 11 01 0D 15 15 0E",
    "A": "0E 11 11 1F 11 11 11", "B": "1E 11 11 1E 11 11 1E", "C": "0E 11 10 10 10 11 0E",
    "D": "1E 11 11 11 11 11 1E", "E": "1F 10 10 1E 10 10 1F", "F": "1F 10 10 1E 10 10 10",
    "G": "0E 11 10 17 11 11 0F", "H": "11 11 11 1F 11 11 11", "I": "0E 04 04 04 04 04 0E",
    "J": "07 02 02 02 02 12 0C", "K": "11 12 14 18 14 12 11", "L": "10 10 10 10 10 10 1F",
    "M": "11 1B 15 15 11 11 11", "N": "11 19 15 13 11 11 11", "O": "0E 11 11 11 11 11 0E",
    "P": "1E 11 11 1E 10 10 10", "Q": "0E 11 11 11 15 12 0D", "R": "1E 11 11 1E 14 12 11",
    "S": "0F 10 10 0E 01 01 1E", "T": "1F 04 04 04 04 04 04", "U": "11 11 11 11 11 11 0E",
    "V": "11 11 11 11 11 0A 04", "W": "11 11 11 15 15 1B 11", "X": "11 11 0A 04 0A 11 11",
    "Y": "11 11 0A 04 04 04 04", "Z": "1F 01 02 04 08 10 1F",
    "[": "0E 08 08 08 08 08 0E", "\\": "00 10 08 04 02 01 00", "]": "0E 02 02 02 02 02 0E",
    "^": "04 0A 11 00 00 00 00", "_": "00 00 00 00 00 00 1F",
}

# Narrow capitals for a panel whose colour stripes lie above one another (the Mini's, blue on
# top: Jeff's eye and his macro photo, 2026-12-07): the columns are whole pixels, so a narrow
# letter is a narrow glyph, and the rows go on the stripes, two a row. ' ' to '_', seven rows a
# glyph, a digit a row. NARROW3: three dots wide (a 4-pixel character, 32 a line), bit 2 the
# left dot. NARROW4: four dots wide (5 pixels, 25 a line), bit 3 the left dot.
NARROW3 = (
    "0000000 2222202 5500000 0575750 2342162 5112445 2526553 2200000 1244421 4211124 0527250 0227220 "
    "0000224 0007000 0000022 1122244 "
    "7555557 2622227 6112447 6112116 5557111 7446116 3446552 7112222 2552552 2553116 "
    "0220220 0220224 0124210 0070700 0421240 6112202 2577743 "
    "2557555 6556556 3444443 6555556 7446447 7446444 3445553 5557555 7222227 1111152 5564655 4444447 "
    "5775555 5577755 2555552 6556444 2555521 6556555 3442116 7222222 5555557 5555522 5555775 5522255 "
    "5552222 7112447 "
    "6444446 4422211 3111113 2500000 0000007"
).split()
NARROW4 = (
    "0000000 4444404 AA00000 0AFAFA0 478616E 9124489 4AA4BA5 4400000 2488842 8422248 0A4E4A0 044E440 "
    "0000448 000F000 0000066 1124488 "
    "69BD996 2622227 691248F E11611E 26AAF22 F8E1196 688E996 F122444 6996996 6997116 "
    "0660660 0660624 1248421 00F0F00 8421248 6912404 69BBB87 "
    "699F999 E99E99E 6988896 E99999E F88E88F F88E888 698B997 999F999 E44444E 1111196 9AACAA9 888888F "
    "9FF9999 9DDBB99 6999996 E99E888 69999A5 E99EA99 788611E E444444 9999996 9999966 9999FF9 9966699 "
    "AAA4444 F12488F "
    "6444446 8842211 6222226 4A00000 000000F"
).split()

# 3 x 5, a row a nibble, bit 2 the left dot: the characters an axis label has
TINY = {
    "0": "75557", "1": "26227", "2": "71747", "3": "71717", "4": "55711", "5": "74717",
    "6": "74757", "7": "71222", "8": "75757", "9": "75717", ".": "00002", "+": "02720",
    "-": "00700", "K": "55655", "M": "57755", " ": "00000",
}


def mono():
    """(SMALL: 96 ints, TALL_CHARS, TALL_TOP, TALL: rows per character) out of the UV-21's table"""
    text = open(MONO).read()
    a = text.index("mono_small[96] = {")
    small = [int(x, 16) for x in re.findall(r"^\s+0x([0-9a-f]+)ull,", text[a:text.index("};", a)], re.M)]
    chars = re.search(r'mono_tall_chars\[\] = "([^"]*)"', text).group(1)
    top = int(re.search(r"#define MONO_TALL_TOP (\d+)", text).group(1))
    a = text.index("mono_tall[")
    tall = [[int(x, 16) for x in re.findall(r"0x([0-9a-f]+)", row)]
            for row in re.findall(r"^\s+\{(.*?)\},", text[a:text.index("};", a)], re.M)]
    if len(small) != 96 or len(tall) != len(chars) or len({len(r) for r in tall}) != 1:
        raise SystemExit("mono_glyphs.h is not the table this was written for")
    return small, chars, top, tall


def font55():
    """the UV-21's 5 x 5 capitals: 64 characters of five rows, and its filter's brightness table"""
    text = open(FONT55).read()
    q = re.search(r"#define Q (\{[^}]*\})", text).group(1)
    a = text.index("glyph55[64][5] = {")
    table = re.sub(r"\bQ\b", q, text[a + len("glyph55[64][5] = {"):text.index("\n};", a)])
    rows = [[int(x, 16) for x in re.findall(r"0x([0-9a-f]{2})", g)] for g in re.findall(r"\{([^}]*)\}", table)]
    gamma = [int(x) for x in re.search(r"gamma9\[10\] = \{([^}]*)\}", text).group(1).split(",")]
    if len(rows) != 64 or {len(r) for r in rows} != {5} or len(gamma) != 10:
        raise SystemExit("font55.h is not the table this was written for")
    return rows, gamma


def header():
    small, chars, top, tall = mono()
    f55, gamma = font55()
    o = ["/* surf_fonts.h: the fonts of the Mini's SURF module (mod/surf.c).",
         " * @generated by radios/uv5rmini/tools/gen_surf_fonts.py. Do not edit.",
         " *",
         " * SF_SMALL and SF_TALL are embedded-graphics 0.8's FONT_6X10 and FONT_10X20 (MIT/Apache-2.0,",
         " * from the X11 misc-fixed fonts), the pixels the UV-21 draws; SF_CAPS, SF_TINY and SF_55",
         " * (the UV-21's 5 x 5 capitals, radios/uv21/base/font55.h) are blowfang's own.",
         " * SPDX-License-Identifier: MIT */",
         "#ifndef SURF_FONTS_H",
         "#define SURF_FONTS_H",
         "#include <stdint.h>",
         "",
         "/* 6 x 10, ' ' to DEL: row r (0 the top) in bits 5r..5r+4, bit 5r+4 the left column (the",
         "   sixth column is the gap) */",
         "static const uint64_t SF_SMALL[96] = {"]
    for i in range(0, 96, 4):
        o.append("  " + " ".join(f"0x{v:013x}ull," for v in small[i:i + 4]))
    o += ["};", "",
          f"/* 10 x 20, the characters TUNE's digits need: {len(tall[0])} rows from row SF_TALL_TOP, bit 9 the left",
          "   column; the rows above and below are blank */",
          f'#define SF_TALL_CHARS "{chars}"',
          f"#define SF_TALL_TOP {top}",
          f"#define SF_TALL_ROWS {len(tall[0])}",
          f"static const uint16_t SF_TALL[{len(tall)}][SF_TALL_ROWS] = {{"]
    for c, rows in zip(chars, tall):
        o.append("  {" + ", ".join(f"0x{v:03x}" for v in rows) + "},   /* '" + c + "' */")
    o += ["};", "",
          "/* 5 x 7 capitals, ' ' to '_': a row a byte, bit 4 the left dot */",
          "static const uint8_t SF_CAPS[64][7] = {"]
    for c in range(0x20, 0x60):
        rows = CAPS[chr(c)].split()
        note = "backslash" if chr(c) == "\\" else chr(c)
        o.append("  {" + ", ".join("0x" + r for r in rows) + "},   /* " + note + " */")
    o += ["};", "",
          "/* 3 x 5, an axis label's characters: a row a nibble, the top row the highest, bit 2 the",
          "   left dot */",
          '#define SF_TINY_CHARS "' + "".join(TINY) + '"',
          f"static const uint32_t SF_TINY[{len(TINY)}] = {{"]
    o.append("  " + " ".join(f"0x{int(v, 16):05x}," for v in TINY.values()))
    o += ["};", "",
          "/* 5 x 5 capitals for text on the panel's colour stripes, ' ' to '_': a row a byte, bit 4 the",
          "   left dot; SF_55_GAMMA: the 1-2-3-2-1 filter's sum (0-9) to brightness */",
          "static const uint8_t SF_55[64][5] = {"]
    for i in range(0, 64, 4):
        o.append("  " + " ".join("{" + ", ".join(f"0x{v:02x}" for v in r) + "}," for r in f55[i:i + 4]))
    if len(NARROW3) != 64 or len(NARROW4) != 64 or {len(g) for g in NARROW3 + NARROW4} != {7}:
        raise SystemExit("the narrow fonts are 64 glyphs of seven rows")
    o += ["};", "",
          "/* narrow capitals for stripes that lie above one another, ' ' to '_', seven rows a glyph, a",
          "   row a byte: SF_N3 three dots wide (bit 2 the left dot), SF_N4 four (bit 3 the left dot) */"]
    for name, font in (("SF_N3", NARROW3), ("SF_N4", NARROW4)):
        o.append(f"static const uint8_t {name}[64][7] = {{")
        for i in range(0, 64, 4):
            o.append("  " + " ".join("{" + ", ".join(f"0x{int(d, 16):x}" for d in g) + "}," for g in font[i:i + 4]))
        o.append("};")
    o += ["static const uint8_t SF_55_GAMMA[10] = {" + ", ".join(str(v) for v in gamma) + "};",
          "", "#endif", ""]
    return "\n".join(o)


def main():
    h = header()
    if "--check" in sys.argv[1:]:
        if not os.path.exists(OUT) or open(OUT).read() != h:
            print("surf_fonts.h is not what gen_surf_fonts.py writes: run it again")
            return 1
        print("surf_fonts.h: as generated")
        return 0
    open(OUT, "w").write(h)
    print(f"wrote {os.path.relpath(OUT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
