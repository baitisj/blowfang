// wheek.js: the K6's guinea pig calls (c/k6/mod/wheek.h) for the browser.
//
// A line-for-line port of wheek.h: the same contour tables, the same integer maths (a 2nd
// harmonic, a 28 Hz vibrato of about 3 %, breath noise from a 16-bit Galois LFSR), at the same
// 16 kHz, so the samples match what PIGALARM plays on the radio's speaker. pigalarm.c's ring
// patterns are here too: W wheek, L long wheek, C chut, P sonar ping, R purr, _ 100 ms, | 500 ms.
// SPDX-License-Identifier: MIT
(function () {
  "use strict";

  var WK_RATE = 16000;
  var WK_BLK = 16;
  var WK_STEP_BLKS = 16;
  var WK_PEAK = 900;
  var WK_INC_PER_HZ = 268435;
  var WK_VIB_INC = 120259084;

  var WK_WHEEK = 0;
  var WK_LONG = 1;
  var WK_CHUT = 2;
  var WK_PING = 3;
  var WK_PURR = 4;

  var F = [
    // WK_WHEEK: 18 points, 288 ms
    1150, 1300, 1500, 1750, 2000, 2250, 2450, 2600, 2700, 2780, 2840, 2880, 2900, 2880, 2820, 2700,
    2500, 2250,
    // WK_LONG: 30 points, 480 ms
    1100, 1200, 1350, 1500, 1680, 1860, 2050, 2240, 2420, 2580, 2700, 2800, 2870, 2920, 2950, 2960,
    2960, 2950, 2940, 2950, 2960, 2960, 2950, 2920, 2880, 2800, 2680, 2520, 2350, 2150,
    // WK_CHUT: 6 points, 96 ms
    700, 820, 940, 1000, 980, 900,
    // WK_PING: 56 points, 896 ms
    1520, 1518, 1517, 1515, 1513, 1512, 1510, 1509, 1507, 1505, 1504, 1502, 1500, 1499, 1497, 1495,
    1494, 1492, 1491, 1489, 1487, 1486, 1484, 1482, 1481, 1479, 1477, 1476, 1474, 1473, 1471, 1469,
    1468, 1466, 1464, 1463, 1461, 1459, 1458, 1456, 1455, 1453, 1451, 1450, 1448, 1446, 1445, 1443,
    1441, 1440, 1438, 1437, 1435, 1433, 1432, 1430,
    // WK_PURR: 40 points, 640 ms
    320, 340, 320, 340, 319, 339, 319, 339, 318, 338, 318, 338, 317, 337, 317, 337, 316, 336, 316,
    336, 315, 335, 315, 335, 314, 334, 314, 334, 313, 333, 313, 333, 312, 332, 312, 332, 311, 331,
    311, 331
  ];
  var A = [
    40, 140, 220, 250, 255, 255, 255, 255, 255, 255, 255, 250, 240, 225, 190, 130, 60, 0,
    30, 90, 150, 200, 235, 250, 255, 255, 255, 255, 255, 255, 255, 255, 255, 255,
    255, 255, 255, 255, 255, 255, 255, 250, 240, 220, 180, 130, 70, 0,
    60, 130, 140, 120, 70, 0,
    0, 255, 228, 204, 183, 164, 146, 131, 117, 105, 94, 84, 75, 67, 60, 54, 48, 43, 39, 35, 31, 58,
    103, 90, 78, 69, 60, 52, 46, 40, 35, 31, 27, 23, 21, 18, 16, 14, 12, 11, 9, 8, 7, 6, 6, 5, 4, 4,
    3, 3, 3, 2, 2, 2, 2, 1,
    0, 15, 115, 45, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60,
    230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 230, 60, 192, 40, 115, 20, 38, 0
  ];
  var START = [
    0,
    18,
    48,
    54,
    110
  ];
  var LEN = [
    18,
    30,
    6,
    56,
    40
  ];
  var QSIN = [
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602, 6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530, 18204, 18868, 19519, 20159, 20787, 21403,
    22005, 22594, 23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790, 27245, 27683, 28105, 28510,
    28898, 29268, 29621, 29956, 30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971, 32137, 32285,
    32412, 32521, 32609, 32678, 32728, 32757, 32767
  ];

  // sin(2 pi ph / 2^32), Q15
  function wkSin(ph) {
    var q = ph >>> 30;
    var x = (ph >>> 14) & 0xFFFF;
    if (q & 1) {
      x = 0x10000 - x;
    }
    var i = x >>> 10;
    var f = x & 1023;
    var a = QSIN[i];
    var v = i < 64 ? a + (((QSIN[i + 1] - a) * f) >> 10) : a;
    return q & 2 ? -v : v;
  }

  function block(w) {
    var k = w.blk >>> 4;
    var fr = w.blk & 15;
    var i0 = w.first + k;
    var i1 = k + 1 < w.n ? i0 + 1 : i0;
    var f = F[i0] + (((F[i1] - F[i0]) * fr) >> 4);
    var a = A[i0] + (((A[i1] - A[i0]) * fr) >> 4);
    w.gain = (a * WK_PEAK) >> 8;
    if (w.call !== WK_PING) {
      w.vph = (w.vph + WK_VIB_INC) >>> 0;
      f += (wkSin(w.vph) * f) >> 20;
    }
    w.inc = (f * WK_INC_PER_HZ) >>> 0;
    w.breath = w.call === WK_PURR ? w.gain >> 2
      : w.call === WK_PING ? 0
        : w.blk < 40 ? (w.gain * (40 - w.blk)) >> 8 : 0;
  }

  // one call's samples, in PWM counts round the middle (+-WK_PEAK), as wheek.h gives them
  function call(c) {
    var w = {
      ph: 0,
      vph: 0,
      inc: 0,
      noise: 0xACE1,
      gain: 0,
      breath: 0,
      blk: 0,
      k: 0,
      first: START[c],
      n: LEN[c],
      call: c
    };
    var blks = LEN[c] * WK_STEP_BLKS;
    var out = new Int16Array(blks * WK_BLK);
    var o = 0;
    block(w);
    while (w.blk < blks) {
      var s = c === WK_PING ? (wkSin(w.ph) * 30000) >> 15
        : (wkSin(w.ph) * 24000 + wkSin((w.ph << 1) >>> 0) * 8700) >> 15;
      w.ph = (w.ph + w.inc) >>> 0;
      w.noise = (w.noise >>> 1) ^ ((w.noise & 1) ? 0xB400 : 0);
      var nz = (w.noise & 0xFF) - 128;
      s = ((s * w.gain) >> 15) + ((nz * w.breath) >> 7);
      if (s > WK_PEAK) {
        s = WK_PEAK;
      }
      if (s < -WK_PEAK) {
        s = -WK_PEAK;
      }
      out[o++] = s;
      if (++w.k === WK_BLK) {
        w.k = 0;
        w.blk++;
        if (w.blk < blks) {
          block(w);
        }
      }
    }
    return out;
  }

  var cache = {};
  function callSamples(c) {
    if (!cache[c]) {
      cache[c] = call(c);
    }
    return cache[c];
  }

  var LETTERS = {
    W: WK_WHEEK,
    L: WK_LONG,
    C: WK_CHUT,
    P: WK_PING,
    R: WK_PURR
  };

  // a ring pattern from pigalarm.c ("WW_L|WW_L|WW_L") as one run of samples
  function pattern(text) {
    var parts = [];
    var total = 0;
    for (var i = 0; i < text.length; i++) {
      var ch = text.charAt(i);
      var part;
      if (ch in LETTERS) {
        part = callSamples(LETTERS[ch]);
      } else if (ch === "_") {
        part = new Int16Array(WK_RATE / 10);
      } else if (ch === "|") {
        part = new Int16Array(WK_RATE / 2);
      } else {
        continue;
      }
      parts.push(part);
      total += part.length;
    }
    var out = new Int16Array(total);
    var o = 0;
    parts.forEach(function (p) {
      out.set(p, o);
      o += p.length;
    });
    return out;
  }

  // the browser side: one AudioContext, made on the first click (browsers want a gesture)
  var ctx = null;
  var buffers = {};

  function audio() {
    if (!ctx) {
      var AC = window.AudioContext || window.webkitAudioContext;
      if (!AC) {
        return null;
      }
      ctx = new AC();
    }
    if (ctx.state === "suspended") {
      ctx.resume();
    }
    return ctx;
  }

  function buffer(text) {
    if (!buffers[text]) {
      var s = pattern(text);
      var b = ctx.createBuffer(1, s.length, WK_RATE);
      var d = b.getChannelData(0);
      for (var i = 0; i < s.length; i++) {
        d[i] = s[i] / WK_PEAK;
      }
      buffers[text] = b;
    }
    return buffers[text];
  }

  // play a pattern; rate > 1 is a smaller (higher) pig. Returns the source, or null.
  function play(text, opts) {
    var a = audio();
    if (!a) {
      return null;
    }
    opts = opts || {};
    var src = a.createBufferSource();
    src.buffer = buffer(text);
    src.playbackRate.value = opts.rate || 1;
    var g = a.createGain();
    g.gain.value = opts.volume == null ? 0.35 : opts.volume;
    src.connect(g);
    g.connect(a.destination);
    src.start(a.currentTime + (opts.delay || 0));
    return src;
  }

  window.Wheek = {
    RATE: WK_RATE,
    PEAK: WK_PEAK,
    call: callSamples,
    pattern: pattern,
    play: play,
    unlock: audio
  };
})();
