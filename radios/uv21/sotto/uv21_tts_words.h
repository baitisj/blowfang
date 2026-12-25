/* The words the UV-21 speaks, as Sotto-Micro's phoneme ids (length first), written by
   radios/uv21/sotto/tts_words.py from sotto's front end (tts/stts_frontend.py): do not edit.
   SPDX-License-Identifier: MIT */
#ifndef UV21_TTS_WORDS_H
#define UV21_TTS_WORDS_H
#include <stdint.h>

static const uint8_t TTSW_D0[] = {6, 26, 10, 42, 34, 50, 51};   /* zero: zˈɪɹoʊ */
static const uint8_t TTSW_D1[] = {4, 35, 10, 53, 31};   /* one: wˈʌn */
static const uint8_t TTSW_D2[] = {4, 15, 10, 52, 12};   /* two: tˈuː */
static const uint8_t TTSW_D3[] = {5, 23, 34, 10, 41, 12};   /* three: θɹˈiː */
static const uint8_t TTSW_D4[] = {5, 21, 10, 49, 12, 34};   /* four: fˈɔːɹ */
static const uint8_t TTSW_D5[] = {5, 21, 10, 46, 42, 22};   /* five: fˈaɪv */
static const uint8_t TTSW_D6[] = {5, 25, 10, 42, 17, 25};   /* six: sˈɪks */
static const uint8_t TTSW_D7[] = {6, 25, 10, 44, 22, 54, 31};   /* seven: sˈɛvən */
static const uint8_t TTSW_D8[] = {4, 10, 43, 42, 15};   /* eight: ˈeɪt */
static const uint8_t TTSW_D9[] = {5, 31, 10, 46, 42, 31};   /* nine: nˈaɪn */
static const uint8_t TTSW_POINT[] = {6, 13, 10, 49, 42, 31, 15};   /* point: pˈɔɪnt */
static const uint8_t TTSW_MEGAHERTZ[] = {9, 30, 10, 44, 18, 54, 29, 55, 15, 25};   /* megahertz: mˈɛɡəhɚts */
static const uint8_t *const TTSW_DIGIT[10] = {
    TTSW_D0,
    TTSW_D1,
    TTSW_D2,
    TTSW_D3,
    TTSW_D4,
    TTSW_D5,
    TTSW_D6,
    TTSW_D7,
    TTSW_D8,
    TTSW_D9,
};

#endif
