#!/usr/bin/env python3
"""Sotto-Micro's voice (sotto/c/tts/voices/micro.stts) split in two for the UV-21 Pro, whose 60 KB
app area can't hold all 7,974 bytes beside the sotto receiver (sotto's stts_init_parts):

  part A, the token side (embedding, projection, token blocks, 4,080 B): in the SPI flash at
          0x1F8000, written once by the ttsspi RAM module (radios/uv21/mod/ttsspi.c), read into
          the arena only while stts_start runs
  the header and part B (frame blocks, duration, position, head, 3,886 B): in the image

    python3 radios/uv21/sotto/tts_voice.py module [--check]   radios/uv21/mod/ttsspi_voice.h, part A for
                                                       the module (checked in: the bench runner
                                                       builds modules from the checkout's sources)
    python3 radios/uv21/sotto/tts_voice.py base OUT.c         the image's piece (radios/uv21/sotto/build.sh)

Both carry part A's length and CRC-32, so the radio refuses to speak from a stale SPI copy.
SPDX-License-Identifier: MIT
"""
import os
import struct
import sys
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
VOICE = os.path.join(ROOT, "sotto", "c", "tts", "voices", "micro.stts")
MODULE_H = os.path.join(ROOT, "radios", "uv21", "mod", "ttsspi_voice.h")
SECTOR = 4096


def split(blob):
    """(header, part A, part B): sotto's stts_part_a_bytes, the same sizes"""
    h = struct.unpack("<4s12HI", blob[:32])
    assert h[0] == b"STTS" and h[1] == 1 and h[2] == 32, "not an STTS v1 blob"
    vocab, e, d, n_tok, _n_frm, kern, mult = h[3:10]
    pay = h[-1]
    assert len(blob) == 32 + pay + 8, "bad length"
    assert zlib.crc32(blob[32:32 + pay]) == struct.unpack("<I", blob[32 + pay:36 + pay])[0], "bad CRC"
    dm = d * mult
    blk = (4 + d * kern) + 2 * d + (4 + d) + (4 + dm * d) + 2 * dm + (4 + d * dm) + 2 * d + (4 + d)
    a = (4 + vocab * e) + (4 + d * e) + 2 * d + n_tok * blk
    return blob[:32], blob[32:32 + a], blob[32 + a:32 + pay]


def rows(data, per=16):
    return "".join("    " + " ".join(f"0x{b:02x}," for b in data[i:i + per]) + "\n" for i in range(0, len(data), per))


def module_text(a):
    assert len(a) <= SECTOR, "part A must fit the one 4 KB sector"
    return ("/* Sotto-Micro's part A (sotto/c/tts/voices/micro.stts: embedding, projection, token blocks),\n"
            "   for radios/uv21/mod/ttsspi.c, written by radios/uv21/sotto/tts_voice.py: do not edit.\n"
            "   SPDX-License-Identifier: MIT */\n"
            "#ifndef TTSSPI_VOICE_H\n#define TTSSPI_VOICE_H\n"
            f"#define TT_LEN {len(a)}u\n#define TT_CRC 0x{zlib.crc32(a):08x}u\n"
            "static const unsigned char tt_part_a[TT_LEN] = {\n" + rows(a) + "};\n#endif\n")


def base_text(h, a, b):
    return ("/* Sotto-Micro for the UV-21 image (radios/uv21/sotto/tts_voice.py): the header and part B. */\n"
            f"const unsigned uv21_tts_a_len = {len(a)}u;\n"
            f"const unsigned uv21_tts_a_crc = 0x{zlib.crc32(a):08x}u;\n"
            f"const unsigned uv21_tts_b_len = {len(b)}u;\n"
            "const unsigned char uv21_tts_hdr[32] = {\n" + rows(h) + "};\n"
            f"const unsigned char uv21_tts_b[{len(b)}] = {{\n" + rows(b) + "};\n")


def main():
    if len(sys.argv) < 2 or sys.argv[1] not in ("module", "base") or (sys.argv[1] == "base" and len(sys.argv) != 3):
        sys.exit(__doc__)
    h, a, b = split(open(VOICE, "rb").read())
    if sys.argv[1] == "base":
        open(sys.argv[2], "w").write(base_text(h, a, b))
        return 0
    text = module_text(a)
    if "--check" in sys.argv:
        ok = os.path.exists(MODULE_H) and open(MODULE_H).read() == text
        print(MODULE_H, "is up to date" if ok else "is out of date: run python3 radios/uv21/sotto/tts_voice.py module")
        return 0 if ok else 1
    open(MODULE_H, "w").write(text)
    print(MODULE_H)
    return 0


if __name__ == "__main__":
    sys.exit(main())
