// pigcage.js: three pixel guinea pigs in a cage, for the PIGALARM page.
//
// Everything comes from one seed: the room and cage colours, the bowls, each pig's coat, size,
// name and behaviour vector (how greedy, zoomy, popcorny, lazy, chatty and social it is, and how
// bold). The pigs pick what to do next by weighting each action with their own vector, how hungry
// and tired they are and how happy the food made them, so no two cages play out the same.
// The story: bowls and pigs drop in, the pigs line up at the front bars and beg, pellets and
// lettuce fall, they munch, then they wander, follow each other, zoom about and popcorn.
// Their voices are the K6's own (wheek.js, a port of c/k6/mod/wheek.h), once sound is on.
// SPDX-License-Identifier: MIT
(function () {
  "use strict";

  var canvas = document.getElementById("cage");
  if (!canvas || !canvas.getContext) {
    return;
  }
  var view = canvas.getContext("2d");

  var W = 240;
  var H = 150;
  var low = document.createElement("canvas");
  low.width = W;
  low.height = H;
  var lctx = low.getContext("2d");
  var img = lctx.createImageData(W, H);
  var buf = new Uint32Array(img.data.buffer);
  var base = new Uint32Array(W * H);

  var reduce = window.matchMedia && window.matchMedia("(prefers-reduced-motion: reduce)").matches;

  // ---- seeded randomness ----

  function mulberry32(a) {
    return function () {
      a = (a + 0x6D2B79F5) | 0;
      var t = Math.imul(a ^ (a >>> 15), 1 | a);
      t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t;
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }
  var rng = Math.random;
  function rand(a, b) {
    return a + (b - a) * rng();
  }
  function pick(list) {
    return list[Math.floor(rng() * list.length)];
  }
  function gauss() {
    return (rng() + rng() + rng() - 1.5) * 0.8;
  }
  function clamp(v, a, b) {
    return v < a ? a : v > b ? b : v;
  }
  function hash(x, y, s) {
    var h = Math.imul(x | 0, 73856093) ^ Math.imul(y | 0, 19349663) ^ s;
    h = Math.imul(h ^ (h >>> 13), 1274126177);
    return ((h ^ (h >>> 16)) & 255) / 255;
  }

  // ---- colours: packed for the Uint32 pixel buffer (little-endian ABGR) ----

  function rgb(hex) {
    var n = parseInt(hex.slice(1), 16);
    return ((255 << 24) | ((n & 255) << 16) | (n & 0xFF00) | (n >>> 16)) >>> 0;
  }
  function shade(c, f) {
    var r = Math.min(255, (c & 255) * f) | 0;
    var g = Math.min(255, ((c >>> 8) & 255) * f) | 0;
    var b = Math.min(255, ((c >>> 16) & 255) * f) | 0;
    return ((255 << 24) | (b << 16) | (g << 8) | r) >>> 0;
  }
  function mix(d, s, a) {
    var r = ((d & 255) * (1 - a) + (s & 255) * a) | 0;
    var g = (((d >>> 8) & 255) * (1 - a) + ((s >>> 8) & 255) * a) | 0;
    var b = (((d >>> 16) & 255) * (1 - a) + ((s >>> 16) & 255) * a) | 0;
    return ((255 << 24) | (b << 16) | (g << 8) | r) >>> 0;
  }
  function px(x, y, c) {
    x = Math.round(x);
    y = Math.round(y);
    if (x >= 0 && x < W && y >= 0 && y < H) {
      buf[y * W + x] = c;
    }
  }
  function pxa(x, y, c, a) {
    x = Math.round(x);
    y = Math.round(y);
    if (x >= 0 && x < W && y >= 0 && y < H) {
      buf[y * W + x] = mix(buf[y * W + x], c, a);
    }
  }
  function rect(x, y, w, h, c) {
    for (var j = 0; j < h; j++) {
      for (var i = 0; i < w; i++) {
        px(x + i, y + j, c);
      }
    }
  }
  function ellipse(cx, cy, rx, ry, c, a) {
    for (var y = -ry; y <= ry; y++) {
      for (var x = -rx; x <= rx; x++) {
        if ((x * x) / ((rx + 0.5) * (rx + 0.5)) + (y * y) / ((ry + 0.5) * (ry + 0.5)) <= 1) {
          if (a == null) {
            px(cx + x, cy + y, c);
          } else {
            pxa(cx + x, cy + y, c, a);
          }
        }
      }
    }
  }

  var INK = rgb("#2a1a12");
  var PINK = rgb("#f29aa6");
  var PINK_DARK = rgb("#d9707f");
  var TONGUE = rgb("#ff6f8e");
  var EYE = rgb("#140c08");
  var RED_EYE = rgb("#b3263a");
  var METAL = rgb("#d6dde3");
  var METAL_DARK = rgb("#8c99a3");
  var PELLET = rgb("#9b7a3f");
  var PELLET_DARK = rgb("#6e5428");
  var LEAF = rgb("#7cc24a");
  var LEAF_LIGHT = rgb("#c4ec8a");
  var LEAF_DARK = rgb("#3f7d24");
  var SHADOW = rgb("#000000");
  var DUST = rgb("#e9dcc0");

  var COATS = [
    { name: "ginger", base: "#d9833b", spots: ["#f6efe3", "#3b2a20"] },
    { name: "cream", base: "#f0d7a8", spots: ["#ffffff", "#c88a4a"] },
    { name: "black and white", base: "#2b2522", spots: ["#f8f5ef", "#c8743a"] },
    { name: "agouti", base: "#8a6a44", spots: ["#c9a46a"], agouti: true },
    { name: "white", base: "#f7f3ec", spots: ["#e8dcc8"], redEyes: true },
    { name: "tortoiseshell", base: "#3a2a22", spots: ["#d0782f", "#f1e6d6"] },
    { name: "golden", base: "#e3a64a", spots: ["#fff3dc"] },
    { name: "himalayan", base: "#f8f4ec", spots: ["#5a4436"], points: true, redEyes: true },
    { name: "lilac", base: "#b8a6a8", spots: ["#f4efe8"] },
    { name: "chocolate", base: "#6a4430", spots: ["#f4efe6", "#d9a066"] }
  ];
  var NAMES = [
    "Biscuit",
    "Pepper",
    "Nugget",
    "Clover",
    "Mochi",
    "Waffle",
    "Pickle",
    "Basil",
    "Truffle",
    "Sprout",
    "Pudding",
    "Hazel",
    "Ginger",
    "Oreo",
    "Toffee",
    "Bean",
    "Parsnip",
    "Muffin",
    "Dumpling",
    "Fig"
  ];
  // behaviour vectors to start from; every pig gets one, plus its own noise
  var ARCHETYPES = [
    { title: "the boss", greed: 0.9, zoomy: 0.4, popcorn: 0.3, lazy: 0.3, chatty: 0.8, social: 0.3, bold: 0.9 },
    { title: "the baby", greed: 0.5, zoomy: 0.8, popcorn: 0.9, lazy: 0.2, chatty: 0.6, social: 0.8, bold: 0.4 },
    { title: "the chonk", greed: 1.0, zoomy: 0.15, popcorn: 0.2, lazy: 0.85, chatty: 0.5, social: 0.4, bold: 0.6 },
    { title: "the zoomer", greed: 0.5, zoomy: 1.0, popcorn: 0.7, lazy: 0.15, chatty: 0.4, social: 0.5, bold: 0.7 },
    { title: "the shy one", greed: 0.6, zoomy: 0.3, popcorn: 0.4, lazy: 0.6, chatty: 0.2, social: 0.7, bold: 0.15 },
    { title: "the talker", greed: 0.7, zoomy: 0.5, popcorn: 0.5, lazy: 0.4, chatty: 1.0, social: 0.6, bold: 0.6 }
  ];
  var TRAITS = [
    "greed",
    "zoomy",
    "popcorn",
    "lazy",
    "chatty",
    "social",
    "bold"
  ];

  // ---- the cage ----

  var BACK_Y = 70;
  var FRONT_Y = 128;
  var BACK_L = 28;
  var BACK_R = 212;
  var FRONT_L = 12;
  var FRONT_R = 228;
  var RAIL_BACK = 38;
  var RAIL_FRONT = 96;
  var FLOOR_TOP = 76;
  var FLOOR_BOTTOM = 124;

  function edgeL(y) {
    return BACK_L + (FRONT_L - BACK_L) * (y - BACK_Y) / (FRONT_Y - BACK_Y);
  }
  function edgeR(y) {
    return BACK_R + (FRONT_R - BACK_R) * (y - BACK_Y) / (FRONT_Y - BACK_Y);
  }
  function inside(x, y, margin) {
    y = clamp(y, FLOOR_TOP, FLOOR_BOTTOM);
    x = clamp(x, edgeL(y) + margin, edgeR(y) - margin);
    return { x: x, y: y };
  }
  function randomSpot(margin) {
    var y = rand(FLOOR_TOP + 2, FLOOR_BOTTOM - 2);
    return { x: rand(edgeL(y) + margin, edgeR(y) - margin), y: y };
  }

  var world = null;

  function makeWorld(seed) {
    rng = mulberry32(seed);
    var w = {
      seed: seed,
      t: 0,
      phase: "intro",
      phaseT: 0,
      wall: rgb(pick(["#2f5f74", "#3d4f7a", "#5a4a6e", "#2e6a62", "#6a5a3c"])),
      tray: rgb(pick(["#3aa6d8", "#e46a9c", "#8a6ad8", "#3cc29a", "#f0a030"])),
      fleece: rgb(pick(["#e9d7f2", "#d5ecf7", "#f6e2c8", "#dff1d6", "#f7d6de"])),
      fleeceDots: rng() < 0.5,
      bowls: [],
      food: [],
      falling: [],
      parts: [],
      bubbles: [],
      pigs: []
    };

    // the hideout in one back corner, hay in the other
    var left = rng() < 0.5;
    w.hide = {
      x: left ? 46 : 194,
      y: 84,
      color: rgb(pick(["#b9824f", "#c79a5c", "#a8703e"])),
      roof: rgb(pick(["#7a4a2a", "#5e3b22", "#8e5a34"]))
    };
    w.hay = { x: left ? 186 : 52, y: 80 };
    w.bottleX = Math.round(rand(80, 160));

    var nb = 2 + (rng() < 0.45 ? 1 : 0);
    var bowlColor = rgb(pick(["#f4f1ea", "#f6c94c", "#e86a5a", "#6ab0e8", "#9ad07a"]));
    for (var b = 0; b < nb; b++) {
      var spot = { x: 70 + (b + rand(0.2, 0.8)) * (100 / nb), y: rand(96, 112) };
      w.bowls.push({
        x: spot.x,
        y: spot.y,
        z: 110 + b * 30 + rand(0, 20),
        vz: 0,
        landed: false,
        fill: 0,
        color: bowlColor,
        delay: 0.2 + b * 0.35
      });
    }

    // three pigs, each with its own archetype
    var order = ARCHETYPES.slice().sort(function () {
      return rng() - 0.5;
    });
    var names = NAMES.slice().sort(function () {
      return rng() - 0.5;
    });
    var coats = COATS.slice().sort(function () {
      return rng() - 0.5;
    });
    for (var i = 0; i < 3; i++) {
      var arch = order[i];
      var tr = {};
      TRAITS.forEach(function (k) {
        tr[k] = clamp(arch[k] + gauss() * 0.3, 0.02, 1);
      });
      var coat = coats[i];
      var size = clamp((arch.title === "the chonk" ? 0.85 : arch.title === "the baby" ? 0.1 : 0.45) + gauss() * 0.2, 0, 1);
      var spots = [];
      var ns = coat.points ? 0 : Math.floor(rand(0, 3.6));
      for (var s = 0; s < ns; s++) {
        spots.push({
          u: rand(-0.9, 0.9),
          v: rand(-0.9, 0.6),
          r: rand(0.3, 0.75),
          c: rgb(pick(coat.spots))
        });
      }
      var x0 = 60 + i * 60 + rand(-12, 12);
      var y0 = rand(80, 92);
      w.pigs.push({
        id: i,
        name: names[i],
        title: arch.title,
        coatName: coat.name,
        tr: tr,
        size: size,
        rx: 8 + Math.round(size * 2),
        ry: 5 + Math.round(size * 1.4),
        base: rgb(coat.base),
        spots: spots,
        agouti: !!coat.agouti,
        points: !!coat.points,
        pointColor: rgb(coat.spots[0]),
        eye: coat.redEyes ? RED_EYE : EYE,
        voice: 1.18 - size * 0.3 + rand(-0.05, 0.05),
        x: x0,
        y: y0,
        z: 150 + i * 45 + rand(0, 30),
        vz: 0,
        facing: rng() < 0.5 ? 1 : -1,
        mode: "fall",
        perchZ: y0 - RAIL_BACK,
        timer: 0,
        delay: 0.9 + i * 0.45 + rand(0, 0.3),
        target: null,
        speed: 0,
        legs: [],
        hunger: rand(0.6, 0.9),
        energy: rand(0.6, 1),
        happy: 0.2,
        squash: 0,
        blink: rand(1, 4),
        mouth: 0,
        tongue: 0,
        say: 0,
        step: 0,
        food: null
      });
    }

    if (reduce) {
      // no drop and no popcorn: a quiet cage, already fed
      w.phase = "free";
      w.bowls.forEach(function (bw) {
        bw.z = 0;
        bw.landed = true;
        bw.fill = 10;
      });
      w.pigs.forEach(function (p) {
        p.z = 0;
        p.mode = "idle";
        p.timer = rand(0.5, 2);
        p.tr.zoomy = 0;
        p.tr.popcorn = 0;
      });
    }
    paintBase(w);
    return w;
  }

  // ---- the parts that never move: room, back wall, floor, bottle, hay ----

  function paintBase(w) {
    buf.fill(0);
    var x;
    var y;
    for (y = 0; y < H; y++) {
      for (x = 0; x < W; x++) {
        var c;
        if (y < 112) {
          c = shade(w.wall, 0.82 + 0.18 * (y / 112));
          if ((x % 16) < 1) {
            c = shade(c, 0.94);
          }
        } else {
          c = rgb("#8a6040");
          if ((y - 112) % 9 === 0) {
            c = rgb("#6e4a30");
          } else if (hash(x >> 3, y, 7) < 0.15) {
            c = rgb("#946a48");
          }
        }
        px(x, y, c);
      }
    }
    // the back plastic and the floor
    rect(BACK_L, 62, BACK_R - BACK_L + 1, 9, shade(w.tray, 0.8));
    for (y = BACK_Y; y <= FRONT_Y; y++) {
      for (x = Math.round(edgeL(y)); x <= Math.round(edgeR(y)); x++) {
        var f = w.fleece;
        if (w.fleeceDots && (x + (y % 2) * 3) % 7 === 0 && y % 4 === 0) {
          f = shade(f, 0.86);
        } else if (hash(x, y, w.seed) < 0.08) {
          f = shade(f, 0.95);
        }
        px(x, y, f);
      }
    }
    // the back bars and rail
    for (x = BACK_L; x <= BACK_R; x += 5) {
      for (y = RAIL_BACK; y < 62; y++) {
        pxa(x, y, METAL, 0.75);
      }
    }
    rect(BACK_L, RAIL_BACK - 1, BACK_R - BACK_L + 1, 2, METAL);
    // the water bottle, hung on the back bars
    var bx = w.bottleX;
    rect(bx - 3, 30, 7, 22, rgb("#bfe6ff"));
    rect(bx - 3, 36, 7, 16, rgb("#7cc8f2"));
    rect(bx - 3, 30, 7, 2, rgb("#e85d5d"));
    rect(bx - 1, 52, 3, 3, METAL_DARK);
    rect(bx, 55, 1, 5, METAL);
    // hay
    for (var k = 0; k < 90; k++) {
      var hx = w.hay.x + (hash(k, 1, w.seed) - 0.5) * 26;
      var hy = w.hay.y + (hash(k, 2, w.seed) - 0.5) * 10;
      var len = 2 + Math.floor(hash(k, 3, w.seed) * 4);
      var dir = hash(k, 4, w.seed) < 0.5 ? 1 : -1;
      var hc = hash(k, 5, w.seed) < 0.5 ? rgb("#d8c06a") : rgb("#b8a24e");
      for (var j = 0; j < len; j++) {
        px(hx + j * dir, hy - (j >> 1), hc);
      }
    }
    base.set(buf);
  }

  // ---- the front of the cage, drawn over everything inside ----

  function paintFront(w) {
    var x;
    var y;
    var t;
    // the side walls: bars between the back and front corners
    for (t = 0; t <= 1.0001; t += 0.125) {
      var lx = BACK_L + (FRONT_L - BACK_L) * t;
      var rx = BACK_R + (FRONT_R - BACK_R) * t;
      var top = RAIL_BACK + (RAIL_FRONT - RAIL_BACK) * t;
      var bot = 62 + (FRONT_Y - 62) * t;
      for (y = top; y < bot; y++) {
        pxa(lx, y, METAL, 0.6);
        pxa(rx, y, METAL, 0.6);
      }
    }
    for (t = 0; t <= 1; t += 0.01) {
      px(BACK_L + (FRONT_L - BACK_L) * t, RAIL_BACK + (RAIL_FRONT - RAIL_BACK) * t, METAL);
      px(BACK_R + (FRONT_R - BACK_R) * t, RAIL_BACK + (RAIL_FRONT - RAIL_BACK) * t, METAL);
    }
    // the front plastic base
    for (y = FRONT_Y; y < FRONT_Y + 12; y++) {
      for (x = FRONT_L; x <= FRONT_R; x++) {
        px(x, y, y === FRONT_Y ? shade(w.tray, 1.25) : y > FRONT_Y + 9 ? shade(w.tray, 0.7) : w.tray);
      }
    }
    // the side plastic
    for (t = 0; t <= 1; t += 0.01) {
      var sy = 62 + (FRONT_Y - 62) * t;
      for (var d = 0; d < 9 + 3 * t; d++) {
        px(BACK_L + (FRONT_L - BACK_L) * t, sy + d, shade(w.tray, 0.9));
        px(BACK_R + (FRONT_R - BACK_R) * t, sy + d, shade(w.tray, 0.9));
      }
    }
    // the front bars
    for (x = FRONT_L; x <= FRONT_R; x += 6) {
      for (y = RAIL_FRONT; y < FRONT_Y; y++) {
        pxa(x, y, METAL, 0.55);
      }
    }
    for (x = FRONT_L; x <= FRONT_R; x++) {
      px(x, RAIL_FRONT, METAL);
      px(x, RAIL_FRONT + 1, METAL_DARK);
    }
  }

  // ---- pigs ----

  function coatAt(p, u, v, xi, yi) {
    var c = p.base;
    if (p.points) {
      if (u > 0.72 || v < -0.85) {
        c = p.pointColor;
      }
    }
    for (var i = 0; i < p.spots.length; i++) {
      var s = p.spots[i];
      var du = u - s.u;
      var dv = v - s.v;
      if (du * du + dv * dv < s.r * s.r) {
        c = s.c;
      }
    }
    if (p.agouti && hash(xi, yi, p.id) < 0.3) {
      c = shade(c, 0.72);
    } else if (hash(xi, yi, p.id + 9) < 0.06) {
      c = shade(c, 0.9);
    }
    return c;
  }

  // side view: feet at (x, y - z), facing +1 right or -1 left
  function drawPigSide(p, loaf) {
    var rx = p.rx;
    var ry = loaf ? p.ry - 1 : p.ry;
    var sq = p.squash;
    var rxs = rx + Math.round(sq * 2);
    var rys = Math.max(3, ry - Math.round(sq * 2));
    var footY = Math.round(p.y - p.z);
    var lift = loaf ? 0 : 1;
    var cy = footY - rys - lift;
    var cx = Math.round(p.x);
    var d = p.facing;
    var bob = p.mode === "eat" && Math.sin(p.step * 18) > 0 ? 1 : 0;
    var x;
    var y;

    // feet, behind the body
    if (!loaf) {
      var run = p.mode === "walk" || p.mode === "zoom" || p.mode === "follow";
      var ph = Math.sin(p.step * (p.mode === "zoom" ? 40 : 22));
      var air = p.z > 1;
      var spread = air && p.mode === "popcorn" ? 2 : 0;
      var fx = Math.round(rxs * 0.5) + spread;
      if (!run || ph > -0.3) {
        px(cx + d * fx, footY, PINK);
        px(cx + d * (fx - 1), footY, PINK);
      }
      if (!run || ph < 0.3) {
        px(cx - d * fx, footY, PINK);
        px(cx - d * (fx - 1), footY, PINK);
      }
    }
    // body with a 1-pixel outline
    for (y = -rys - 1; y <= rys + 1; y++) {
      for (x = -rxs - 1; x <= rxs + 1; x++) {
        // a guinea pig is a loaf: a little taller at the front
        var front = x * d > 0 ? 1 + 0.15 * (x * d) / rxs : 1;
        var e = (x * x) / (rxs * rxs) + (y * y) / (rys * rys * front * front);
        var eo = (x * x) / ((rxs + 1) * (rxs + 1)) + (y * y) / ((rys + 1) * (rys + 1) * front * front);
        if (e <= 1) {
          var u = (x * d) / rxs;
          var v = y / rys;
          var c = coatAt(p, u, v, x * d + 20, y + 20);
          if (v > 0.55) {
            c = shade(c, 0.88);
          }
          px(cx + x, cy + y + (x * d > rxs * 0.4 ? bob : 0), c);
        } else if (eo <= 1) {
          px(cx + x, cy + y + (x * d > rxs * 0.4 ? bob : 0), INK);
        }
      }
    }
    // ear, eye, nose, mouth
    var hy = cy + bob;
    var earX = cx + d * Math.round(rxs * 0.2);
    px(earX, hy - rys - 1, PINK_DARK);
    px(earX + d, hy - rys - 1, PINK_DARK);
    px(earX, hy - rys, PINK_DARK);
    var ex = cx + d * Math.round(rxs * 0.58);
    var ey = hy - Math.round(rys * 0.3);
    if (p.blink > 0.12 && !loaf) {
      px(ex, ey, p.eye);
      px(ex, ey - 1, p.eye);
      px(ex + d, ey - 1, rgb("#ffffff"));
    } else {
      px(ex, ey, shade(p.base, 0.55));
      px(ex - d, ey, shade(p.base, 0.55));
    }
    var nx = cx + d * (rxs + 1);
    px(nx, hy + 1, PINK);
    if (p.mouth > 0) {
      px(nx - d, hy + 3, INK);
      px(nx, hy + 3, TONGUE);
    }
  }

  // standing on hind legs, facing out of the cage, paws on the bars
  function drawPigBeg(p) {
    var cx = Math.round(p.x + Math.sin(p.step * 3 + p.id) * 0.6);
    var footY = Math.round(p.y - p.z);
    var rx = Math.round(p.rx * 0.7);
    var ry = p.ry + 2;
    var cy = footY - ry - 1;
    var hr = rx;
    var hy = cy - ry - 1;
    var x;
    var y;
    // feet
    px(cx - 2, footY, PINK);
    px(cx - 3, footY, PINK);
    px(cx + 2, footY, PINK);
    px(cx + 3, footY, PINK);
    // body and head, outlined
    for (y = -ry - hr - 2; y <= ry + 1; y++) {
      for (x = -rx - 2; x <= rx + 2; x++) {
        var inBody = (x * x) / (rx * rx) + (y * y) / (ry * ry) <= 1;
        var hyRel = y - (hy - cy);
        var inHead = (x * x) / (hr * hr) + (hyRel * hyRel) / ((hr - 1) * (hr - 1)) <= 1;
        var outBody = (x * x) / ((rx + 1) * (rx + 1)) + (y * y) / ((ry + 1) * (ry + 1)) <= 1;
        var outHead = (x * x) / ((hr + 1) * (hr + 1)) + (hyRel * hyRel) / (hr * hr) <= 1;
        if (inBody || inHead) {
          var c = coatAt(p, x / rx * 0.8, (y + 2) / (ry + 4), x + 20, y + 40);
          if (inBody && !inHead && Math.abs(x) < rx - 2 && y > -ry + 3) {
            c = mix(c, rgb("#fff3e6"), 0.25);
          }
          if (p.points && inHead && Math.abs(x) < 2 && hyRel > 0) {
            c = p.pointColor;
          }
          px(cx + x, cy + y, c);
        } else if (outBody || outHead) {
          px(cx + x, cy + y, INK);
        }
      }
    }
    // ears
    px(cx - hr + 1, hy - hr + 1, PINK_DARK);
    px(cx - hr, hy - hr + 2, PINK_DARK);
    px(cx + hr - 1, hy - hr + 1, PINK_DARK);
    px(cx + hr, hy - hr + 2, PINK_DARK);
    // eyes
    if (p.blink > 0.12) {
      px(cx - 2, hy - 1, p.eye);
      px(cx + 2, hy - 1, p.eye);
    } else {
      px(cx - 2, hy - 1, shade(p.base, 0.55));
      px(cx + 2, hy - 1, shade(p.base, 0.55));
    }
    // nose, lips, mouth and the little pink tongue
    px(cx, hy + 1, PINK);
    px(cx - 1, hy + 2, PINK_DARK);
    px(cx + 1, hy + 2, PINK_DARK);
    if (p.mouth > 0) {
      px(cx, hy + 2, INK);
      px(cx - 1, hy + 3, PINK_DARK);
      px(cx + 1, hy + 3, PINK_DARK);
      px(cx, hy + 3, INK);
      if (p.tongue > 0) {
        px(cx, hy + 3, TONGUE);
        px(cx, hy + 4, TONGUE);
      }
    }
    // paws up on the bars
    var pawY = Math.min(RAIL_FRONT + 4, cy - ry + 4);
    px(cx - rx - 1, pawY, PINK);
    px(cx - rx - 2, pawY, PINK);
    px(cx + rx + 1, pawY, PINK);
    px(cx + rx + 2, pawY, PINK);
  }

  function drawShadow(x, y, rx, z) {
    var f = Math.max(0.35, 1 - z / 60);
    ellipse(Math.round(x), Math.round(y) + 1, Math.max(2, Math.round(rx * f)), 1, SHADOW, 0.18);
  }

  // ---- food and bowls ----

  function drawBowl(b) {
    var sy = Math.round(b.y - b.z);
    var cx = Math.round(b.x);
    // a dish: its side, then the rim, then the hollow with the pellets in it
    ellipse(cx, sy, 7, 2, shade(b.color, 0.62));
    rect(cx - 7, sy - 2, 15, 2, shade(b.color, 0.8));
    ellipse(cx, sy - 3, 8, 2, b.color);
    ellipse(cx, sy - 3, 6, 1, shade(b.color, 0.55));
    px(cx - 5, sy - 4, shade(b.color, 1.2));
    px(cx - 4, sy - 5, shade(b.color, 1.2));
    var n = Math.min(14, Math.round(b.fill));
    for (var i = 0; i < n; i++) {
      var ox = Math.round((hash(i, 1, 99) - 0.5) * 11);
      var oy = Math.round((hash(i, 2, 99) - 0.5) * 2);
      px(cx + ox, sy - 3 + oy - (i > 8 ? 1 : 0), i % 3 ? PELLET : PELLET_DARK);
    }
  }

  function drawLeaf(f, flutter) {
    var sy = Math.round(f.y - f.z);
    var cx = Math.round(f.x);
    var rx = Math.max(1, Math.round((4 + f.big) * Math.sqrt(f.amount) * (flutter ? 0.6 + 0.4 * Math.abs(Math.sin(f.spin)) : 1)));
    var ry = f.amount > 0.4 ? 2 : 1;
    for (var y = -ry; y <= ry; y++) {
      for (var x = -rx; x <= rx; x++) {
        var e = (x * x) / (rx * rx + 0.5) + (y * y) / (ry * ry + 0.5);
        if (e <= 1) {
          var c = e > 0.6 ? LEAF_DARK : y === 0 ? LEAF_LIGHT : LEAF;
          if (hash(x + 9, y + 9, f.id) < 0.15) {
            c = LEAF_LIGHT;
          }
          px(cx + x, sy + y, c);
        }
      }
    }
  }

  function drawHide(w) {
    var h = w.hide;
    var x0 = h.x - 12;
    var y0 = h.y - 14;
    rect(x0, y0, 25, 15, h.color);
    for (var i = 0; i < 25; i += 5) {
      rect(x0 + i, y0, 1, 15, shade(h.color, 0.85));
    }
    for (var k = 0; k < 8; k++) {
      rect(x0 - 2 + k, y0 - 1 - k, 29 - 2 * k, 1, h.roof);
    }
    ellipse(h.x, h.y - 3, 5, 6, rgb("#2a1c12"));
    rect(h.x - 6, h.y + 1, 13, 1, rgb("#2a1c12"));
  }

  // ---- what the pigs do ----

  function bubble(p, text, life) {
    world.bubbles = world.bubbles.filter(function (b) {
      return b.pig !== p;
    });
    world.bubbles.push({ pig: p, text: text, t: 0, life: life });
  }

  function say(p, text, call) {
    bubble(p, text, 1.3);
    p.say = 1.3;
    if (sound && call) {
      window.Wheek.play(call, { rate: p.voice, volume: 0.22 });
    }
  }

  function goTo(p, x, y, speed, then) {
    var s = inside(x, y, p.rx + 2);
    p.target = s;
    p.speed = speed;
    p.mode = then === "zoom" ? "zoom" : then === "follow" ? "follow" : "walk";
    p.next = then;
  }

  function foodLeft() {
    var n = 0;
    world.bowls.forEach(function (b) {
      if (b.landed && b.fill > 0.5) {
        n++;
      }
    });
    world.food.forEach(function (f) {
      if (f.landed && f.amount > 0.05) {
        n++;
      }
    });
    return n;
  }

  function chooseFood(p) {
    var best = null;
    var bestScore = -1e9;
    world.bowls.forEach(function (b) {
      if (b.landed && b.fill > 0.5) {
        var s = -Math.hypot(b.x - p.x, b.y - p.y) + 15 * p.tr.bold + rand(0, 25);
        if (s > bestScore) {
          bestScore = s;
          best = { kind: "bowl", ref: b };
        }
      }
    });
    world.food.forEach(function (f) {
      if (f.landed && f.amount > 0.05) {
        var s = -Math.hypot(f.x - p.x, f.y - p.y) + 30 * p.tr.greed + rand(0, 25);
        if (s > bestScore) {
          bestScore = s;
          best = { kind: "leaf", ref: f };
        }
      }
    });
    return best;
  }

  function decide(p) {
    var happy = p.happy;
    var hasFood = foodLeft() > 0;
    var options = [
      ["eat", hasFood ? 0.2 + 1.8 * p.tr.greed * p.hunger : 0],
      ["wander", 0.35 * (1 - p.tr.lazy) + 0.1],
      ["zoom", p.tr.zoomy * p.energy * (0.4 + happy) * 0.9],
      ["popcorn", p.tr.popcorn * p.energy * (0.25 + happy) * 1.1],
      ["loaf", p.tr.lazy * (1.2 - p.energy) * 0.9 + 0.05],
      ["wheek", p.tr.chatty * 0.22],
      ["follow", p.tr.social * 0.35]
    ];
    var total = 0;
    options.forEach(function (o) {
      total += o[1];
    });
    var r = rng() * total;
    var act = "wander";
    for (var i = 0; i < options.length; i++) {
      r -= options[i][1];
      if (r <= 0) {
        act = options[i][0];
        break;
      }
    }
    start(p, act);
  }

  function start(p, act) {
    var s;
    p.act = act;
    if (act === "eat") {
      var f = chooseFood(p);
      if (!f) {
        return start(p, "wander");
      }
      p.food = f;
      var side = p.x < f.ref.x ? -1 : 1;
      var off = f.kind === "bowl" ? p.rx + 6 : p.rx + 3;
      goTo(p, f.ref.x + side * off + rand(-1, 1), f.ref.y + rand(-2, 2), 26 + 10 * p.tr.greed, "eat");
    } else if (act === "wander") {
      s = randomSpot(p.rx + 2);
      goTo(p, (s.x + p.x * 2) / 3, s.y, 16 + 10 * (1 - p.tr.lazy), "idle");
    } else if (act === "zoom") {
      p.legs = Math.floor(rand(2, 5));
      s = randomSpot(p.rx + 2);
      goTo(p, s.x, s.y, 70 + 25 * p.tr.zoomy, "zoom");
    } else if (act === "popcorn") {
      p.hops = Math.floor(rand(1, 2 + 3 * p.tr.popcorn));
      hop(p);
    } else if (act === "loaf") {
      if (rng() < 0.5) {
        goTo(p, world.hide.x + rand(-6, 6), world.hide.y + 4, 16, "loaf");
      } else {
        p.mode = "loaf";
        p.timer = rand(3, 9) * (0.5 + p.tr.lazy);
      }
    } else if (act === "wheek") {
      p.mode = "idle";
      p.timer = rand(0.8, 1.6);
      p.mouth = 0.5;
      say(p, rng() < 0.6 ? "wheek!" : "wheeeek!", rng() < 0.6 ? "W" : "WL");
    } else if (act === "follow") {
      var others = world.pigs.filter(function (q) {
        return q !== p;
      });
      p.lead = pick(others);
      p.timer = rand(3, 7);
      p.mode = "follow";
      p.target = { x: p.lead.x, y: p.lead.y };
      p.speed = 30 + 15 * p.tr.social;
    }
  }

  function hop(p) {
    p.mode = "popcorn";
    p.vz = rand(70, 105) * (0.8 + 0.3 * p.tr.popcorn) * (1.05 - p.size * 0.25);
    p.z = Math.max(p.z, 0.01);
    p.flipAt = rng() < 0.6;
    p.flipped = false;
    if (rng() < 0.5) {
      bubble(p, "pop!", 0.6);
    }
    if (sound && rng() < 0.3) {
      window.Wheek.play("C", { rate: p.voice, volume: 0.15 });
    }
  }

  function dust(x, y, n, spread) {
    for (var i = 0; i < n; i++) {
      world.parts.push({
        x: x + rand(-spread, spread),
        y: y,
        z: rand(0, 2),
        vx: rand(-14, 14),
        vz: rand(8, 26),
        life: rand(0.3, 0.6),
        c: DUST
      });
    }
  }

  function crumbs(x, y, c) {
    world.parts.push({ x: x, y: y, z: 3, vx: rand(-10, 10), vz: rand(10, 25), life: 0.5, c: c });
  }

  // ---- the director: the story, then free play ----

  function frontSlots() {
    var pigs = world.pigs.slice().sort(function () {
      return rng() - 0.5;
    });
    var span = (FRONT_R - FRONT_L) - 50;
    pigs.forEach(function (p, i) {
      p.slot = {
        x: FRONT_L + 25 + (i + 0.5) * span / pigs.length + rand(-8, 8),
        y: FLOOR_BOTTOM
      };
    });
  }

  function beg() {
    world.phase = "beg";
    world.phaseT = 0;
    frontSlots();
    world.pigs.forEach(function (p) {
      p.act = "beg";
      p.food = null;
      p.lead = null;
      p.z = Math.min(p.z, 30);
      p.mode = "walk";
      p.next = "stand";
      p.target = { x: p.slot.x, y: p.slot.y };
      p.speed = 38 + 22 * p.tr.greed;
    });
  }

  function feed() {
    world.phase = "feed";
    world.phaseT = 0;
    var nLeaves = Math.floor(rand(3, 7));
    world.bowls.forEach(function (b, bi) {
      var n = Math.floor(rand(10, 16));
      for (var i = 0; i < n; i++) {
        var miss = rng() < 0.1;
        world.falling.push({
          kind: "pellet",
          x: b.x + (miss ? rand(-14, 14) : rand(-4, 4)),
          y: b.y + (miss ? rand(4, 8) : 0),
          z: rand(90, 140),
          vz: 0,
          bowl: miss ? null : b,
          delay: bi * 0.25 + rand(0, 1.2)
        });
      }
    });
    for (var k = 0; k < nLeaves; k++) {
      var intoBowl = rng() < 0.35 && world.bowls.length;
      var b = intoBowl ? pick(world.bowls) : null;
      var s = b ? { x: b.x + rand(-3, 3), y: b.y + 1 } : randomSpot(12);
      world.falling.push({
        kind: "leaf",
        id: Math.floor(rand(0, 1e6)),
        x: s.x,
        y: s.y,
        x0: s.x,
        z: rand(110, 150),
        vz: -18,
        spin: rand(0, 6),
        big: Math.floor(rand(0, 2)),
        amount: 1,
        delay: 0.3 + rand(0, 1.8)
      });
    }
  }

  // ---- update ----

  var GRAV = 420;

  function updatePig(p, dt) {
    p.step += dt;
    p.blink -= dt;
    if (p.blink < -0.12) {
      p.blink = rand(1.5, 5);
    }
    p.squash = Math.max(0, p.squash - dt * 4);
    p.mouth = Math.max(0, p.mouth - dt);
    p.say = Math.max(0, p.say - dt);
    p.hunger = clamp(p.hunger + dt * 0.012, 0, 1);
    p.happy = clamp(p.happy - dt * 0.02, 0, 1);

    if (p.mode === "fall") {
      if (world.t < p.delay) {
        return;
      }
      p.vz -= GRAV * dt;
      p.z += p.vz * dt;
      if (p.z <= p.perchZ) {
        p.z = p.perchZ;
        if (p.vz < -80) {
          p.vz = -p.vz * 0.3;
          p.squash = 1;
        } else {
          p.vz = 0;
          p.mode = "perch";
          p.timer = rand(0.4, 1.0) + (1 - p.tr.bold) * 0.9;
        }
      }
      return;
    }
    if (p.mode === "perch") {
      p.timer -= dt;
      if (rng() < dt * 1.5) {
        p.facing = -p.facing;
      }
      if (p.timer <= 0) {
        p.mode = "tumble";
        p.vz = 35;
        if (rng() < p.tr.chatty) {
          say(p, "wheek!", "W");
        }
      }
      return;
    }
    if (p.mode === "tumble") {
      p.vz -= GRAV * 0.7 * dt;
      p.z += p.vz * dt;
      p.y += dt * 8;
      if (p.z <= 0) {
        p.z = 0;
        p.vz = 0;
        p.squash = 1;
        p.mode = "idle";
        p.timer = rand(0.2, 0.6);
        dust(p.x, p.y, 6, p.rx);
      }
      return;
    }
    if (p.mode === "popcorn") {
      p.vz -= GRAV * dt;
      p.z += p.vz * dt;
      if (p.flipAt && !p.flipped && p.vz < 0) {
        p.facing = -p.facing;
        p.flipped = true;
      }
      if (p.z <= 0) {
        p.z = 0;
        p.squash = 0.8;
        p.energy = clamp(p.energy - 0.06, 0, 1);
        dust(p.x, p.y, 3, p.rx * 0.6);
        p.hops--;
        if (p.hops > 0) {
          hop(p);
        } else {
          p.mode = "idle";
          p.timer = rand(0.3, 1);
        }
      }
      return;
    }
    if (p.mode === "walk" || p.mode === "zoom" || p.mode === "follow") {
      if (p.mode === "follow" && p.lead) {
        p.timer -= dt;
        var back = p.lead.facing * -(p.lead.rx + p.rx + 3);
        p.target = inside(p.lead.x + back, p.lead.y, p.rx + 2);
        if (p.timer <= 0) {
          p.mode = "idle";
          p.timer = rand(0.5, 1.5);
          return;
        }
      }
      var dx = p.target.x - p.x;
      var dy = p.target.y - p.y;
      var dist = Math.hypot(dx, dy);
      if (Math.abs(dx) > 0.5) {
        p.facing = dx > 0 ? 1 : -1;
      }
      var stepLen = p.speed * dt;
      if (dist <= stepLen || dist < 0.8) {
        p.x = p.target.x;
        p.y = p.target.y;
        arrive(p);
      } else {
        p.x += dx / dist * stepLen;
        p.y += dy / dist * stepLen;
        p.energy = clamp(p.energy - dt * (p.mode === "zoom" ? 0.07 : 0.006), 0, 1);
        if (p.mode === "zoom" && rng() < dt * 25) {
          dust(p.x - p.facing * p.rx, p.y, 1, 1);
        }
      }
      return;
    }
    if (p.mode === "stand") {
      p.timer -= dt;
      if (rng() < dt * 3) {
        p.mouth = rand(0.3, 0.7);
      }
      p.tongue = p.mouth > 0 && Math.sin(p.step * 30 + p.id) > 0.2 ? 1 : 0;
      if (rng() < dt * (0.35 + 0.9 * p.tr.chatty)) {
        say(p, pick(["wheek!", "wheek wheek!", "wheeeeek!"]), pick(["W", "WW", "WL"]));
      }
      return;
    }
    if (p.mode === "eat") {
      p.timer -= dt;
      p.mouth = Math.sin(p.step * 14) > 0 ? 0.2 : 0;
      var f = p.food;
      var gone = !f || (f.kind === "bowl" ? f.ref.fill <= 0.3 : f.ref.amount <= 0.05);
      if (f && !gone) {
        if (f.kind === "bowl") {
          f.ref.fill = Math.max(0, f.ref.fill - dt * 0.9);
          if (rng() < dt * 3) {
            crumbs(f.ref.x, f.ref.y, PELLET);
          }
        } else {
          f.ref.amount = Math.max(0, f.ref.amount - dt * 0.1);
          if (rng() < dt * 4) {
            crumbs(f.ref.x, f.ref.y, LEAF);
          }
        }
        p.hunger = clamp(p.hunger - dt * 0.12, 0, 1);
        p.happy = clamp(p.happy + dt * 0.12, 0, 1);
        p.energy = clamp(p.energy + dt * 0.03, 0, 1);
        if (rng() < dt * 0.15 * p.tr.chatty) {
          bubble(p, "nom", 0.9);
        }
        if (sound && rng() < dt * 0.04) {
          window.Wheek.play("R", { rate: p.voice, volume: 0.25 });
          bubble(p, "purr", 1);
        }
      }
      if (gone || p.timer <= 0 || p.hunger < 0.05) {
        p.food = null;
        p.mode = "idle";
        p.timer = rand(0.2, 1);
        if (gone && rng() < 0.5) {
          start(p, "eat");
        }
      }
      return;
    }
    if (p.mode === "loaf") {
      p.timer -= dt;
      p.energy = clamp(p.energy + dt * 0.1, 0, 1);
      p.blink = Math.min(p.blink, 0.05 + Math.max(0, Math.sin(p.step * 0.7)) * 0.2);
      if (p.timer <= 0) {
        p.mode = "idle";
        p.timer = rand(0.2, 0.8);
      }
      return;
    }
    // idle: wait, then decide
    p.timer -= dt;
    if (p.timer <= 0 && world.phase === "free") {
      decide(p);
    } else if (p.timer <= 0 && world.phase === "intro") {
      p.timer = rand(0.2, 0.5);
    }
  }

  function arrive(p) {
    var next = p.next;
    if (next === "stand") {
      p.mode = "stand";
      p.facing = 1;
      p.timer = 99;
      p.mouth = 0.5;
    } else if (next === "eat") {
      p.mode = "eat";
      if (p.food) {
        p.facing = p.food.ref.x > p.x ? 1 : -1;
      }
      p.timer = rand(2.5, 6) * (0.6 + p.tr.greed);
    } else if (next === "zoom") {
      p.legs--;
      if (p.legs > 0) {
        var s = randomSpot(p.rx + 2);
        p.target = inside(s.x, s.y, p.rx + 2);
        if (rng() < p.tr.popcorn * 0.45) {
          p.hops = 1;
          hop(p);
          p.mode = "popcorn";
        }
      } else {
        p.mode = "idle";
        p.timer = rand(0.3, 1);
      }
    } else if (next === "loaf") {
      p.mode = "loaf";
      p.timer = rand(3, 9) * (0.5 + p.tr.lazy);
    } else {
      p.mode = "idle";
      p.timer = rand(0.3, 1.5) * (0.5 + p.tr.lazy);
    }
  }

  function separate(dt) {
    var ps = world.pigs;
    for (var i = 0; i < ps.length; i++) {
      for (var j = i + 1; j < ps.length; j++) {
        var a = ps[i];
        var b = ps[j];
        if (a.z > 2 || b.z > 2 || a.mode === "fall" || b.mode === "fall" || a.mode === "perch" || b.mode === "perch") {
          continue;
        }
        var dx = b.x - a.x;
        var dy = (b.y - a.y) * 2;
        var d = Math.hypot(dx, dy) || 0.01;
        var min = (a.rx + b.rx) * 0.8;
        if (d < min) {
          var push = (min - d) * 0.5 * Math.min(1, dt * 6);
          var still = function (p) {
            return p.mode === "eat" || p.mode === "stand";
          };
          if (!still(a)) {
            a.x -= dx / d * push;
            a.y -= dy / d * push * 0.5;
          }
          if (!still(b)) {
            b.x += dx / d * push;
            b.y += dy / d * push * 0.5;
          }
        }
      }
    }
    ps.forEach(function (p) {
      if (p.z <= 0.01 && p.mode !== "fall" && p.mode !== "perch" && p.mode !== "tumble") {
        var s = inside(p.x, p.y, p.rx + 1);
        p.x = s.x;
        p.y = s.y;
      }
    });
  }

  function update(dt) {
    var w = world;
    w.t += dt;
    w.phaseT += dt;

    w.bowls.forEach(function (b) {
      if (b.landed || w.t < b.delay) {
        return;
      }
      b.vz -= GRAV * dt;
      b.z += b.vz * dt;
      if (b.z <= 0) {
        b.z = 0;
        if (b.vz < -60) {
          b.vz = -b.vz * 0.3;
          dust(b.x, b.y, 3, 6);
        } else {
          b.vz = 0;
          b.landed = true;
        }
      }
    });

    w.pigs.forEach(function (p) {
      updatePig(p, dt);
    });
    separate(dt);

    if (w.phase === "intro") {
      var down = w.pigs.every(function (p) {
        return p.mode !== "fall" && p.mode !== "perch" && p.mode !== "tumble";
      });
      if (down && w.phaseT > 1) {
        beg();
      }
    } else if (w.phase === "beg") {
      var standing = w.pigs.filter(function (p) {
        return p.mode === "stand";
      }).length;
      if ((standing === w.pigs.length && w.phaseT > 3.2) || w.phaseT > 9) {
        feed();
      }
    } else if (w.phase === "feed") {
      var landed = w.falling.length === 0;
      var anyLanded = w.food.length > 0 || w.bowls.some(function (b) {
        return b.fill > 2;
      });
      if (anyLanded && w.pigs.some(function (p) {
        return p.mode === "stand";
      }) && w.phaseT > 1.2) {
        w.pigs.forEach(function (p) {
          if (p.mode === "stand") {
            p.mode = "idle";
            p.squash = 0.6;
            p.timer = 0;
            p.mouth = 0;
            p.tongue = 0;
            start(p, "eat");
          }
        });
      }
      if (landed && w.phaseT > 2.5) {
        w.phase = "free";
      }
    }

    // falling food
    for (var i = w.falling.length - 1; i >= 0; i--) {
      var f = w.falling[i];
      if (f.delay > 0) {
        f.delay -= dt;
        continue;
      }
      if (f.kind === "leaf") {
        f.spin += dt * 6;
        f.vz = Math.max(f.vz - GRAV * 0.25 * dt, -55);
        f.z += f.vz * dt;
        f.x = f.x0 + Math.sin(f.spin * 0.7) * 4 * Math.min(1, f.z / 40);
      } else {
        f.vz -= GRAV * dt;
        f.z += f.vz * dt;
      }
      if (f.z <= 0) {
        f.z = 0;
        w.falling.splice(i, 1);
        if (f.kind === "pellet") {
          if (f.bowl) {
            f.bowl.fill = Math.min(14, f.bowl.fill + 1);
          } else {
            w.food.push({ kind: "pellet", x: f.x, y: f.y, z: 0, amount: 0.3, landed: true, id: 0, big: -2 });
          }
        } else {
          f.x = f.x0;
          f.landed = true;
          w.food.push(f);
        }
      }
    }
    w.food = w.food.filter(function (f) {
      return f.amount > 0.05;
    });

    // particles and bubbles
    for (var k = w.parts.length - 1; k >= 0; k--) {
      var q = w.parts[k];
      q.life -= dt;
      q.vz -= 120 * dt;
      q.z = Math.max(0, q.z + q.vz * dt);
      q.x += q.vx * dt;
      if (q.life <= 0) {
        w.parts.splice(k, 1);
      }
    }
    w.bubbles = w.bubbles.filter(function (b) {
      b.t += dt;
      return b.t < b.life;
    });
  }

  // ---- render ----

  function render() {
    var w = world;
    buf.set(base);

    // shadows first
    w.pigs.forEach(function (p) {
      if (p.mode === "fall" && w.t < p.delay) {
        return;
      }
      if (p.mode === "fall" || p.mode === "perch") {
        return;
      }
      drawShadow(p.x, p.y, p.rx, p.z);
    });
    w.bowls.forEach(function (b) {
      if (w.t >= b.delay) {
        drawShadow(b.x, b.y, 8, b.z);
      }
    });

    // everything inside, back to front
    var list = [];
    list.push({ y: w.hide.y, draw: function () {
      drawHide(w);
    } });
    w.bowls.forEach(function (b) {
      if (w.t >= b.delay) {
        list.push({ y: b.y, draw: function () {
          drawBowl(b);
        } });
      }
    });
    w.food.forEach(function (f) {
      list.push({ y: f.y - 0.5, draw: function () {
        if (f.kind === "pellet") {
          px(f.x, f.y, PELLET);
        } else {
          drawLeaf(f, false);
        }
      } });
    });
    w.pigs.forEach(function (p) {
      if (p.mode === "fall" && w.t < p.delay) {
        return;
      }
      // a perched pig sits on the back rail: draw it with the back of the cage
      var y = p.mode === "fall" || p.mode === "perch" || p.mode === "tumble" ? p.y - 30 : p.y;
      list.push({ y: y, draw: function () {
        if (p.mode === "stand") {
          drawPigBeg(p);
        } else {
          drawPigSide(p, p.mode === "loaf");
        }
      } });
    });
    w.falling.forEach(function (f) {
      if (f.delay > 0) {
        return;
      }
      list.push({ y: f.y + 0.1, draw: function () {
        if (f.kind === "pellet") {
          px(f.x, f.y - f.z, PELLET);
          px(f.x, f.y - f.z - 1, PELLET_DARK);
        } else {
          drawLeaf(f, true);
        }
      } });
    });
    list.sort(function (a, b) {
      return a.y - b.y;
    });
    list.forEach(function (d) {
      d.draw();
    });
    w.parts.forEach(function (q) {
      pxa(q.x, q.y - q.z, q.c, Math.min(1, q.life * 2));
    });

    paintFront(w);
    lctx.putImageData(img, 0, 0);

    // scale up, crisp
    var cw = canvas.width;
    var ch = canvas.height;
    view.imageSmoothingEnabled = false;
    view.drawImage(low, 0, 0, cw, ch);

    // speech bubbles at full resolution
    var s = cw / W;
    var fs = Math.max(11, Math.round(s * 4.2));
    view.font = "bold " + fs + "px ui-rounded, system-ui, sans-serif";
    view.textAlign = "center";
    view.textBaseline = "bottom";
    w.bubbles.forEach(function (b) {
      var p = b.pig;
      var top = p.mode === "stand" ? p.ry * 2 + p.rx + 8 : p.ry * 2 + 6;
      var x = p.x * s;
      var y = (p.y - p.z - top) * s - b.t * 10 * s;
      var a = 1 - b.t / b.life;
      var tw = view.measureText(b.text).width + fs * 0.8;
      view.globalAlpha = a;
      view.fillStyle = "rgba(255,255,255,0.92)";
      roundRect(view, x - tw / 2, y - fs * 1.35, tw, fs * 1.45, fs * 0.5);
      view.fill();
      view.fillStyle = "#3a1d00";
      view.fillText(b.text, x, y - fs * 0.12);
      view.globalAlpha = 1;
    });
  }

  function roundRect(c, x, y, w, h, r) {
    c.beginPath();
    c.moveTo(x + r, y);
    c.arcTo(x + w, y, x + w, y + h, r);
    c.arcTo(x + w, y + h, x, y + h, r);
    c.arcTo(x, y + h, x, y, r);
    c.arcTo(x, y, x + w, y, r);
    c.closePath();
  }

  // ---- the page around the canvas ----

  var sound = false;
  var soundBtn = document.getElementById("cage-sound");
  var feedBtn = document.getElementById("cage-feed");
  var newBtn = document.getElementById("cage-new");
  var seedOut = document.getElementById("cage-seed");
  var cards = document.getElementById("pig-cards");

  function esc(t) {
    return String(t).replace(/[&<>"']/g, function (ch) {
      return "&#" + ch.charCodeAt(0) + ";";
    });
  }

  function showCards() {
    if (!cards) {
      return;
    }
    var labels = {
      greed: "Greed",
      zoomy: "Zoomies",
      popcorn: "Popcorn",
      lazy: "Laziness",
      chatty: "Chattiness",
      social: "Follows friends",
      bold: "Boldness"
    };
    cards.innerHTML = world.pigs.map(function (p) {
      var c = p.base;
      var hex = "#" + [c & 255, (c >>> 8) & 255, (c >>> 16) & 255].map(function (v) {
        return ("0" + v.toString(16)).slice(-2);
      }).join("");
      return "<div class=\"pig-card\">" +
        "<h3><span class=\"swatch\" style=\"background:" + hex + "\"></span>" + esc(p.name) + "</h3>" +
        "<p class=\"pig-sub\">" + esc(p.coatName) + ", " + esc(p.title) + "</p>" +
        TRAITS.map(function (k) {
          return "<div class=\"trait\"><span>" + labels[k] + "</span>" +
            "<span class=\"bar\"><span style=\"width:" + Math.round(p.tr[k] * 100) + "%\"></span></span></div>";
        }).join("") +
        "</div>";
    }).join("");
  }

  function seedFromUrl() {
    var m = /cage-(\d+)/.exec(location.hash) || /[?&]cage=(\d+)/.exec(location.search);
    return m ? parseInt(m[1], 10) % 1000000 : 0;
  }

  function newCage(seed) {
    seed = seed || 1 + Math.floor(Math.random() * 999999);
    world = makeWorld(seed);
    if (seedOut) {
      seedOut.textContent = String(seed);
    }
    showCards();
    return seed;
  }

  function resize() {
    var dpr = window.devicePixelRatio || 1;
    var cssW = canvas.clientWidth || W * 3;
    canvas.width = Math.round(cssW * dpr);
    canvas.height = Math.round(cssW * dpr * H / W);
  }

  if (soundBtn) {
    soundBtn.addEventListener("click", function () {
      sound = !sound;
      if (sound && window.Wheek) {
        window.Wheek.unlock();
        window.Wheek.play("W", { volume: 0.2 });
      }
      soundBtn.textContent = sound ? "Sound on" : "Sound off";
      soundBtn.setAttribute("aria-pressed", sound ? "true" : "false");
    });
  }
  if (feedBtn) {
    feedBtn.addEventListener("click", function () {
      if (world.phase === "free" || world.phase === "feed") {
        beg();
      }
    });
  }
  if (newBtn) {
    newBtn.addEventListener("click", function () {
      var s = newCage(0);
      try {
        history.replaceState(null, "", "#cage-" + s);
      } catch (e) {
        // a sandboxed frame may refuse; the cage still changes
      }
    });
  }
  // the soundboard: the K6's ring patterns; the pigs answer an alarm
  document.querySelectorAll("[data-ring]").forEach(function (b) {
    b.addEventListener("click", function () {
      if (!window.Wheek) {
        return;
      }
      window.Wheek.unlock();
      window.Wheek.play(b.getAttribute("data-ring"), { volume: 0.35 });
      if (b.hasAttribute("data-alarm") && world.phase === "free") {
        world.pigs.forEach(function (p) {
          if (rng() < 0.4 + 0.5 * p.tr.chatty) {
            p.mode = "idle";
            p.timer = rand(0.8, 1.6);
            p.facing = 1;
            bubble(p, "wheek?!", 1.2);
          }
        });
      }
    });
  });

  window.addEventListener("resize", resize);
  window.addEventListener("hashchange", function () {
    var s = seedFromUrl();
    if (s && s !== world.seed) {
      newCage(s);
    }
  });

  resize();
  newCage(seedFromUrl());

  var last = 0;
  function frame(now) {
    var dt = last ? Math.min(0.05, (now - last) / 1000) : 0.016;
    last = now;
    update(dt);
    render();
    requestAnimationFrame(frame);
  }
  requestAnimationFrame(frame);

  // for tests: step the clock without waiting
  window.PigCage = {
    step: function (seconds) {
      for (var t = 0; t < seconds; t += 1 / 30) {
        update(1 / 30);
      }
      render();
    },
    world: function () {
      return world;
    },
    newCage: newCage
  };
})();
