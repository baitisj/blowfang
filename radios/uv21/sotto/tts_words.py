#!/usr/bin/env python3
"""Write radios/uv21/sotto/uv21_tts_words.h: the phoneme ids of the words the UV-21 speaks
(digits, "point", "megahertz") for Sotto-Micro, from sotto's front end (sotto/tts/stts_frontend.py,
the submodule), so the radio needs no text front end.

    python3 radios/uv21/sotto/tts_words.py [--check]
SPDX-License-Identifier: MIT
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.join(ROOT, "sotto"))
from tts import stts_frontend as S  # noqa: E402

OUT = os.path.join(ROOT, "radios", "uv21", "sotto", "uv21_tts_words.h")
DIGITS = [
    "zero",
    "one",
    "two",
    "three",
    "four",
    "five",
    "six",
    "seven",
    "eight",
    "nine",
]


def word(w):
    ids, ipa = S.text_to_ids(w)
    return ids[1:-2], ipa.rstrip(".")      # no BOS, ".", EOS


def arr(name, w):
    ids, ipa = word(w)
    return f"static const uint8_t {name}[] = {{{len(ids)}, {', '.join(map(str, ids))}}};   /* {w}: {ipa} */\n"


def main():
    src = ["/* The words the UV-21 speaks, as Sotto-Micro's phoneme ids (length first), written by\n"
           "   radios/uv21/sotto/tts_words.py from sotto's front end (tts/stts_frontend.py): do not edit.\n"
           "   SPDX-License-Identifier: MIT */\n",
           "#ifndef UV21_TTS_WORDS_H\n#define UV21_TTS_WORDS_H\n#include <stdint.h>\n\n"]
    for i, d in enumerate(DIGITS):
        src.append(arr(f"TTSW_D{i}", d))
    src.append(arr("TTSW_POINT", "point"))
    src.append(arr("TTSW_MEGAHERTZ", "megahertz"))
    src.append("static const uint8_t *const TTSW_DIGIT[10] = {\n" +
               "".join(f"    TTSW_D{i},\n" for i in range(10)) + "};\n\n#endif\n")
    text = "".join(src)
    if "--check" in sys.argv:
        ok = os.path.exists(OUT) and open(OUT, encoding="utf-8").read() == text
        print(OUT, "is up to date" if ok else "is out of date: run python3 radios/uv21/sotto/tts_words.py")
        return 0 if ok else 1
    open(OUT, "w", encoding="utf-8").write(text)
    print(OUT)
    return 0


if __name__ == "__main__":
    sys.exit(main())
