// A toy SURF screen for the website: 63 bars across a made-up band, carets that rise when a
// peak is heard again and fall back with time, drawn in UV-K6 LCD colours. Nothing here is a
// real station or a real recording; it only looks like the radio does.
(function () {
  "use strict";

  var canvas = document.getElementById("surf");
  if (!canvas || !canvas.getContext) {
    return;
  }
  var ctx = canvas.getContext("2d");

  var W = canvas.width;
  var H = canvas.height;
  var BARS = 63;
  var MID = 31;
  var INK = "#1c2416";
  var LCD = "#9fae8a";
  var TOP = 20;
  var BASE = H - 16;

  // made-up stations: bar index, strength (0-1), how often it keys up
  var stations = [
    { bar: 6, level: 0.55, rate: 0.010 },
    { bar: 14, level: 0.85, rate: 0.006 },
    { bar: 24, level: 0.35, rate: 0.016 },
    { bar: 31, level: 0.7, rate: 0.008 },
    { bar: 40, level: 0.95, rate: 0.005 },
    { bar: 47, level: 0.45, rate: 0.012 },
    { bar: 56, level: 0.65, rate: 0.009 }
  ];
  stations.forEach(function (s) {
    s.on = 0;
  });

  var carets = new Array(BARS).fill(0);
  var levels = new Array(BARS).fill(0);

  function step() {
    stations.forEach(function (s) {
      if (s.on > 0) {
        s.on -= 1;
      } else if (Math.random() < s.rate) {
        s.on = 40 + Math.floor(Math.random() * 120);
      }
    });
    for (var i = 0; i < BARS; i++) {
      var v = 0.04 + Math.random() * 0.06;
      stations.forEach(function (s) {
        if (s.on > 0) {
          var d = Math.abs(i - s.bar);
          if (d === 0) {
            v = Math.max(v, s.level);
          } else if (d === 1) {
            v = Math.max(v, s.level * 0.35);
          }
        }
      });
      levels[i] = v;
      if (v > 0.25 && v > carets[i]) {
        carets[i] = v;
      } else {
        carets[i] = Math.max(0, carets[i] - 0.0025);
      }
    }
  }

  function draw() {
    ctx.fillStyle = LCD;
    ctx.fillRect(0, 0, W, H);
    ctx.fillStyle = INK;

    // title bar
    ctx.fillRect(0, 0, W, 15);
    ctx.fillStyle = LCD;
    ctx.font = "bold 12px ui-monospace, Menlo, Consolas, monospace";
    ctx.textBaseline = "top";
    ctx.fillText("SURF 70cm 25k", 6, 2);
    ctx.fillText("FM", W - 24, 2);
    ctx.fillStyle = INK;

    var bw = W / BARS;
    var span = BASE - TOP;
    for (var i = 0; i < BARS; i++) {
      var x = Math.round(i * bw) + 1;
      var w = Math.max(2, Math.round(bw) - 3);
      var h = Math.round(levels[i] * span);
      ctx.fillRect(x, BASE - h, w, h);
      if (carets[i] > 0.05) {
        var cy = BASE - Math.round(carets[i] * span) - 5;
        ctx.fillRect(x + Math.floor(w / 2) - 1, cy, 3, 3);
      }
    }

    // the middle: the listening frequency
    var mx = Math.round(MID * bw + bw / 2);
    ctx.beginPath();
    ctx.moveTo(mx - 5, TOP - 3);
    ctx.lineTo(mx + 5, TOP - 3);
    ctx.lineTo(mx, TOP + 3);
    ctx.closePath();
    ctx.fill();

    // scale
    ctx.fillRect(0, BASE + 1, W, 2);
    for (var t = 0; t <= BARS; t += 3) {
      var tx = Math.round(t * bw);
      ctx.fillRect(tx, BASE + 3, 1, t % 9 === 0 ? 6 : 3);
    }
  }

  var reduce = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;
  if (reduce) {
    stations.forEach(function (s) {
      s.on = s.level > 0.5 ? 1 : 0;
    });
    step();
    draw();
    return;
  }

  // a few hundred steps first, so the carets are already up when the page opens
  for (var k = 0; k < 300; k++) {
    step();
  }

  var last = 0;
  function frame(now) {
    if (now - last > 80) {
      step();
      draw();
      last = now;
    }
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);
})();
