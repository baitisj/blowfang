"""Compact 64-symbol (6-bit) English phoneme inventory for SottoTTS (Path B).

Covers 100% of Kokoro/espeak-ng en-us IPA output plus framing/punctuation symbols so:
  - Embedding table stays tiny (64 x 12 = 768 bytes in int8)
  - Over-the-air phoneme streaming packs 4 phonemes per 3 bytes (~90 bps)
  - On-radio NRL / exception-dict G2P targets the exact same IDs.

SPDX-License-Identifier: MIT
"""

# Fixed 64-entry symbol table (IDs 0..63). ID 0 = PAD/BOS/EOS framing matches Kokoro's 0 pad.
SYMBOLS = (
    "^",   # 0: BOS / leading pause (Kokoro token 0)
    "$",   # 1: EOS / trailing pause (Kokoro token 0)
    " ",   # 2: word space
    ".",   # 3: period
    ",",   # 4: comma
    "?",   # 5: question mark
    "!",   # 6: exclamation
    ":",   # 7: colon
    ";",   # 8: semicolon
    "-",   # 9: hyphen / short break
    "ˈ",   # 10: primary stress
    "ˌ",   # 11: secondary stress
    "ː",   # 12: length mark
    # Consonants (28)
    "p", "b", "t", "d", "k", "ɡ", "ʔ", "ɾ",  # 13..20
    "f", "v", "θ", "ð", "s", "z", "ʃ", "ʒ", "h",  # 21..29
    "m", "n", "ŋ", "l", "ɹ", "w", "j",  # 30..36
    "r", "x", "c", "g",  # 37..40 (rare espeak-ng fallbacks / aliases)
    # Vowels (19)
    "i", "ɪ", "e", "ɛ", "æ", "a", "ɑ", "ɒ", "ɔ", "o",  # 41..50
    "ʊ", "u", "ʌ", "ə", "ɚ", "ɜ", "ɐ", "ᵻ", "ᵊ",  # 51..59
    # Reserved / extra prosody slots (4)
    "(", ")", '"', "—",  # 60..63
)

assert len(SYMBOLS) == 64, f"expected 64 symbols, got {len(SYMBOLS)}"

SYM_TO_ID = {s: i for i, s in enumerate(SYMBOLS)}
BOS_ID = 0
EOS_ID = 1

# Normalize any rare alternate codepoints into our 64-symbol set.
ALIASES = {
    "g": "ɡ",
    "’": "'",
    "–": "-",
    "…": ".",
    "\n": " ",
    "\t": " ",
}


def ipa_to_ids(ipa: str) -> tuple[list[int], list[int]]:
    """Map an espeak-ng/Kokoro IPA string to (sotto_ids, kept_char_indices).

    Returns compact IDs framed [BOS, ..., EOS] and the corresponding index into
    Kokoro's [0, *toks, 0] token sequence (so exact Kokoro durations transfer 1-to-1).
    """
    ids = [BOS_ID]
    src_idx = [0]
    for i, ch in enumerate(ipa):
        ch = ALIASES.get(ch, ch)
        pid = SYM_TO_ID.get(ch)
        if pid is not None:
            ids.append(pid)
            src_idx.append(i + 1)  # +1 because Kokoro prepends token 0
    ids.append(EOS_ID)
    src_idx.append(len(ipa) + 1)  # Kokoro's trailing token 0
    return ids, src_idx
