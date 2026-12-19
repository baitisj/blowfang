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
  var CURL_LIGHT = rgb("#a39890");
  var METAL = rgb("#d6dde3");
  var METAL_DARK = rgb("#8c99a3");
  var PELLET = rgb("#9b7a3f");
  var PELLET_DARK = rgb("#6e5428");
  var LEAF = rgb("#7cc24a");
  var LEAF_LIGHT = rgb("#c4ec8a");
  var LEAF_DARK = rgb("#3f7d24");
  var SHADOW = rgb("#000000");
  var DUST = rgb("#e9dcc0");

  // the three pigs are the real PIGALARM herd (named and described by their human, 12-19): the seed
  // still sets where they stand, their spots and their behaviour vectors, never who they are
  var HERD = [
    {
      name: "CowCow",
      coatName: "curly black with white patches, a Holstein cow",
      base: "#211d1c",
      spots: ["#f6f2ec"],
      patches: [3, 5],
      hair: "curly",
      nose: "#f29aa6",
      eye: "#140c08",
      size: 0.5
    },
    {
      name: "Paula",
      coatName: "short red-brown Teddy",
      base: "#a5512c",
      spots: [],
      patches: [0, 0],
      hair: "teddy",
      nose: "#6e3b24",
      eye: "#d8405a",
      size: 0.3
    },
    {
      name: "Deb",
      coatName: "big long-haired California point",
      base: "#cfa56c",
      spots: ["#e6c48e"],
      patches: [0, 2],
      hair: "long",
      nose: "#2a1c16",
      eye: "#140c08",
      size: 1.0
    }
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
      pigs: [],
      cs: null,
      coldDone: false,
      coldAt: reduce ? Infinity : rand(16, 28),
      look: {
        skin: rgb(pick(SKINS)),
        hair: rgb(pick(HAIRS)),
        shirt: rgb(pick(SHIRTS)),
        hat: rng() < 0.6 ? rgb(pick(SHIRTS)) : 0
      }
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
    // the baby and the chonk are sizes as much as moods: only Deb, the biggest, can be the chonk
    var chonk = ARCHETYPES.filter(function (a) {
      return a.title === "the chonk";
    })[0];
    var debChonk = rng() < 0.4;
    order = order.filter(function (a) {
      return a !== chonk && a.title !== "the baby";
    });
    var herd = HERD.slice().sort(function () {
      return rng() - 0.5;
    });
    for (var i = 0; i < 3; i++) {
      var pig = herd[i];
      var arch = pig.name === "Deb" && debChonk ? chonk : order[i];
      var tr = {};
      TRAITS.forEach(function (k) {
        tr[k] = clamp(arch[k] + gauss() * 0.3, 0.02, 1);
      });
      var size = clamp(pig.size + gauss() * 0.04, 0, 1);
      var spots = [];
      var ns = pig.spots.length ? Math.round(rand(pig.patches[0], pig.patches[1])) : 0;
      for (var s = 0; s < ns; s++) {
        spots.push({
          u: rand(-0.9, 0.9),
          v: rand(-0.9, 0.6),
          r: rand(0.3, 0.6),
          c: rgb(pick(pig.spots))
        });
      }
      var x0 = 60 + i * 60 + rand(-12, 12);
      var y0 = rand(80, 92);
      w.pigs.push({
        id: i,
        name: pig.name,
        title: arch.title,
        coatName: pig.coatName,
        tr: tr,
        size: size,
        rx: 7 + Math.round(size * 4),
        ry: 5 + Math.round(size * 2),
        base: rgb(pig.base),
        spots: spots,
        hair: pig.hair,
        nose: rgb(pig.nose),
        agouti: false,
        points: false,
        pointColor: rgb(pig.nose),
        eye: rgb(pig.eye),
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
    var h = hash(xi, yi, p.id + 31);
    if (p.hair === "curly") {
      // curls: grey ringlets on the black, shadows in the white
      if (h < 0.3) {
        var lum = (c & 255) + ((c >>> 8) & 255) + ((c >>> 16) & 255);
        c = lum < 300 ? mix(c, CURL_LIGHT, 0.45) : shade(c, 0.8);
      }
    } else if (p.hair === "teddy") {
      // a short plush: light tips and dark roots
      if (h < 0.22) {
        c = shade(c, 1.2);
      } else if (h < 0.32) {
        c = shade(c, 0.84);
      }
    } else if (p.hair === "long") {
      // long hair lies in strands toward the back
      if ((yi + Math.round(u * 2)) % 3 === 0) {
        c = shade(c, 0.88);
      } else if (h < 0.1) {
        c = shade(c, 1.1);
      }
    } else if (h < 0.06) {
      c = shade(c, 0.9);
    }
    return c;
  }

  // side view: feet at (x, y - z), facing +1 right or -1 left
  function drawPigSide(p, loaf, headOnly) {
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
    if (!loaf && !headOnly) {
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
        if (headOnly && x * d <= rxs * 0.3) {
          continue;
        }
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
          var oc = INK;
          if (p.hair === "teddy" && hash(x + 40, y + 40, p.id + 7) < 0.4) {
            oc = shade(p.base, 0.7);
          }
          px(cx + x, cy + y + (x * d > rxs * 0.4 ? bob : 0), oc);
        }
      }
    }
    if (p.hair === "long" && !headOnly) {
      // a skirt of long hair over the feet, swept back past the rump
      var fringe = shade(p.base, 0.82);
      for (x = -rxs; x <= Math.round(rxs * 0.45); x++) {
        var xx = x * d;
        var drop = 1 + (hash(x + 60, 3, p.id + 11) < 0.5 ? 1 : 0);
        for (y = 1; y <= drop; y++) {
          px(cx + xx, cy + rys + y - (loaf ? 1 : 0), fringe);
        }
      }
      for (y = -1; y <= 2; y++) {
        px(cx - d * (rxs + 2), cy + y + 1, y === 2 ? INK : fringe);
      }
    }
    // ear, eye, nose, mouth
    var hy = cy + bob;
    var earX = cx + d * Math.round(rxs * 0.2);
    if (!headOnly) {
      px(earX, hy - rys - 1, PINK_DARK);
      px(earX + d, hy - rys - 1, PINK_DARK);
      px(earX, hy - rys, PINK_DARK);
    }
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
    px(nx, hy + 1, p.nose);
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
          var oc = INK;
          if (p.hair === "teddy" && hash(x + 40, y + 40, p.id + 7) < 0.4) {
            oc = shade(p.base, 0.7);
          }
          px(cx + x, cy + y, oc);
        }
      }
    }
    if (p.hair === "long") {
      // long hair hangs down both sides
      for (y = -2; y <= ry; y++) {
        var hang = shade(p.base, 0.82);
        px(cx - rx - 1, cy + y, hang);
        px(cx + rx + 1, cy + y, hang);
        if (y > 1) {
          px(cx - rx - 2, cy + y, hang);
          px(cx + rx + 2, cy + y, hang);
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
    px(cx, hy + 1, p.nose);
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

  // ---- the cold snap: thermometer, huddle, Mini and P4, the human with the K6, the blanket ----

  var SKINS = [
    "#f1c7a1",
    "#d9a477",
    "#a86f4a",
    "#7a4b2f",
    "#ffdcc0"
  ];
  var HAIRS = [
    "#2b1d14",
    "#6b3e1f",
    "#c58b3a",
    "#1a1a1a",
    "#9a9a9a"
  ];
  var SHIRTS = [
    "#c0392b",
    "#2e86de",
    "#27ae60",
    "#8e44ad",
    "#e67e22"
  ];
  var BLANKETS = [
    ["#c0392b", "#f4d03f"],
    ["#2e86de", "#f8f9f9"],
    ["#27ae60", "#1b4f72"],
    ["#e84393", "#fdcb6e"],
    ["#8e44ad", "#f5b7b1"]
  ];
  var ICE = rgb("#eaf6ff");
  var CYAN = rgb("#7ff3ff");
  var HEART = rgb("#ff7a9c");

  function coldSnap() {
    var w = world;
    if (w.phase !== "free") {
      return false;
    }
    w.phase = "cold";
    w.phaseT = 0;
    w.coldDone = true;
    var hx = rand(72, 120);
    var hy = rand(98, 108);
    var singer = w.pigs.slice().sort(function (a, b) {
      return b.tr.chatty - a.tr.chatty;
    })[0];
    w.cs = {
      t: 0,
      hx: hx,
      hy: hy,
      therm: { y: -100, vy: 0, landed: false, gone: false },
      level: 0.72,
      chill: 0,
      frost: 0,
      mini: { x: hx + 34, y: hy + 6, z: 130, vz: 0, landed: false, lit: 0, gone: false },
      p4: { x: hx + 50, y: hy - 4, z: 160, vz: 0, landed: false, gone: false },
      waves: [],
      radio: [],
      human: { x: W + 26, state: "off", t: 0 },
      blanket: null,
      singer: singer,
      warmT: 0,
      flags: {},
      flakes: []
    };
    return true;
  }

  function sendHuddle(cs) {
    // the boldest pigs take the outside places, the shyest the middle
    var pigs = world.pigs.slice().sort(function (a, b) {
      return b.tr.bold - a.tr.bold;
    });
    var spots = [
      { dx: -11, dy: 3, f: -1 },
      { dx: 11, dy: 2, f: 1 },
      { dx: 0, dy: -3, f: 1 }
    ];
    pigs.forEach(function (p, i) {
      var s = spots[i];
      p.act = "huddle";
      p.food = null;
      p.lead = null;
      p.z = 0;
      p.vz = 0;
      p.huddleFacing = s.f;
      p.shiver = true;
      goTo(p, cs.hx + s.dx, cs.hy + s.dy, 42 + 20 * (1 - p.tr.lazy), "huddle");
    });
  }

  function fall(o, dt, delayOk) {
    if (!delayOk || o.landed) {
      return;
    }
    o.vz -= GRAV * dt;
    o.z += o.vz * dt;
    if (o.z <= 0) {
      o.z = 0;
      if (o.vz < -70) {
        o.vz = -o.vz * 0.3;
        dust(o.x, o.y, 3, 4);
      } else {
        o.vz = 0;
        o.landed = true;
      }
    }
  }

  function heart(x, y) {
    world.parts.push({ x: x, y: y, z: 4, vx: rand(-4, 4), vz: rand(10, 16), life: 1.4, c: HEART, heart: true });
  }

  function handPos(h) {
    var up = h.state === "ring" ? 1 : 0;
    if (h.state === "throw") {
      return { x: h.x - 22, y: 66 };
    }
    return { x: h.x - 17, y: up ? 86 : 100 };
  }

  function updateCold(dt) {
    var w = world;
    var cs = w.cs;
    var T = (cs.t += dt);
    var f = cs.flags;
    var th = cs.therm;

    // the thermometer drops in on its string, and later goes back up
    if (!th.landed && !th.lift) {
      th.vy += GRAV * 0.8 * dt;
      th.y += th.vy * dt;
      if (th.y >= 5) {
        th.y = 5;
        if (th.vy > 60) {
          th.vy = -th.vy * 0.25;
        } else {
          th.vy = 0;
          th.landed = true;
        }
      }
    }

    // cold comes in, and goes again once the blanket is on
    if (!f.warm) {
      cs.chill = clamp((T - 1) / 3, 0, 1);
    } else {
      cs.chill = clamp(1 - (T - cs.warmT) / 4, 0, 1);
    }
    cs.level = 0.72 - 0.58 * cs.chill;
    cs.frost = f.warm ? Math.min(cs.frost, Math.pow(cs.chill, 0.7)) : Math.max(cs.frost, Math.pow(cs.chill, 0.8));
    if (cs.chill > 0.25 && rng() < dt * 40 * cs.chill) {
      cs.flakes.push({ x: rand(0, W), y: -2, vy: rand(9, 18), sway: rand(0, 6), big: rng() < 0.25 });
    }
    for (var i = cs.flakes.length - 1; i >= 0; i--) {
      var fl = cs.flakes[i];
      fl.y += fl.vy * dt;
      fl.sway += dt * 2;
      if (fl.y > H || (f.warm && rng() < dt * 0.8)) {
        cs.flakes.splice(i, 1);
      }
    }

    if (T >= 1.8 && !f.huddle) {
      f.huddle = true;
      sendHuddle(cs);
    }
    w.pigs.forEach(function (p) {
      if (p.mode === "huddle" && p.shiver && rng() < dt * 0.25) {
        bubble(p, pick(["brr", "brrr!", "eep"]), 0.9);
      }
    });

    // the Mini and the P4 fall in beside the huddle
    fall(cs.mini, dt, T >= 4.6 && !cs.mini.lift);
    fall(cs.p4, dt, T >= 5.0 && !cs.p4.lift);

    // one pig calls, and the call goes into the Mini
    if (T >= 6.4 && !f.sing) {
      f.sing = true;
      var sp = cs.singer;
      sp.mouth = 1.4;
      bubble(sp, "WHEEEEEK!", 1.6);
      if (sound) {
        window.Wheek.play("WL", { rate: sp.voice, volume: 0.3 });
      }
      for (var k = 0; k < 4; k++) {
        cs.waves.push({ t: -k * 0.28 });
      }
    }
    cs.waves.forEach(function (wv) {
      wv.t += dt;
      if (wv.t >= 1.1 && !wv.hit) {
        wv.hit = true;
        cs.mini.lit = 1;
      }
    });
    cs.waves = cs.waves.filter(function (wv) {
      return wv.t < 1.15;
    });

    // the Mini sends it on the air
    if (cs.mini.lit && !f.radio) {
      f.radio = true;
      f.radioT = T;
      for (var r = 0; r < 6; r++) {
        cs.radio.push({ t: -r * 0.3 });
      }
    }
    cs.radio.forEach(function (rw) {
      rw.t += dt;
    });
    cs.radio = cs.radio.filter(function (rw) {
      return rw.t < 1.4;
    });

    // the human with the K6
    var h = cs.human;
    h.t += dt;
    if (f.radio && h.state === "off" && T >= f.radioT + 0.6) {
      h.state = "walk";
      h.t = 0;
    }
    if (h.state === "walk") {
      h.x -= 48 * dt;
      if (h.x <= 206) {
        h.x = 206;
        h.state = "ring";
        h.t = 0;
        if (sound) {
          window.Wheek.play("WW_L", { volume: 0.35 });
        }
        world.bubbles.push({
          at: function () {
            var hp = handPos(h);
            return { x: hp.x, y: hp.y - 12 };
          },
          text: "PIG ALERT: COLD",
          t: 0,
          life: 1.8
        });
      }
    } else if (h.state === "ring" && h.t > 1.9) {
      h.state = "throw";
      h.t = 0;
    } else if (h.state === "throw" && h.t > 0.3 && !cs.blanket) {
      var pigs = world.pigs;
      var x0 = 1e9;
      var x1 = -1e9;
      var top = 1e9;
      var bot = -1e9;
      pigs.forEach(function (p) {
        x0 = Math.min(x0, p.x - p.rx - 2);
        x1 = Math.max(x1, p.x + p.rx + 2);
        top = Math.min(top, p.y - 2 * p.ry - 1);
        bot = Math.max(bot, p.y + 1);
      });
      var hp = handPos(h);
      var cols = pick(BLANKETS);
      cs.blanket = {
        from: { x: hp.x, y: hp.y },
        x0: x0,
        x1: x1,
        top: top,
        bot: bot,
        t: 0,
        landed: false,
        a: rgb(cols[0]),
        b: rgb(cols[1]),
        lift: 0
      };
    } else if (h.state === "throw" && h.t > 1.2) {
      h.state = "wait";
      h.t = 0;
    } else if (h.state === "wait" && f.warm && T > cs.warmT + 1.6) {
      h.state = "leave";
    } else if (h.state === "leave") {
      h.x += 44 * dt;
      if (h.x > W + 30) {
        h.state = "gone";
      }
    }

    // the blanket flies, lands, and the pigs warm up and purr
    var bl = cs.blanket;
    if (bl && !bl.landed) {
      bl.t += dt;
      if (bl.t >= 1) {
        bl.landed = true;
        f.warm = true;
        cs.warmT = T;
        dust((bl.x0 + bl.x1) / 2, bl.bot, 6, (bl.x1 - bl.x0) / 2);
        world.pigs.forEach(function (p, j) {
          p.shiver = false;
          p.purrAt = T + 0.7 + j * 0.9 + rand(0, 0.4) * (1 - p.tr.social);
        });
      }
    }
    if (f.warm) {
      world.pigs.forEach(function (p) {
        if (p.purrAt && T >= p.purrAt) {
          p.purrAt = 0;
          bubble(p, "purr", 1.2);
          if (sound) {
            window.Wheek.play("R", { rate: p.voice, volume: 0.35 });
          }
        }
        if (p.mode === "huddle" && rng() < dt * 1.2) {
          heart(p.x + p.huddleFacing * p.rx, p.y - p.ry * 2);
        }
      });
      // the props go back up
      if (T > cs.warmT + 2.5) {
        [cs.mini, cs.p4].forEach(function (o) {
          o.lift = true;
          o.landed = false;
          o.z += 90 * dt;
          if (o.z > 200) {
            o.gone = true;
          }
        });
        th.lift = true;
        th.y -= 70 * dt;
      }
      // the pigs get up, and the blanket goes
      if (T > cs.warmT + 7 && bl && !f.up) {
        f.up = true;
        world.pigs.forEach(function (p) {
          p.mode = "idle";
          p.timer = 0;
          if (rng() < 0.3 + 0.7 * p.tr.popcorn) {
            start(p, "popcorn");
          }
        });
      }
      if (f.up && bl) {
        bl.lift += dt * 120;
      }
      if (f.up && T > cs.warmT + 9.5) {
        world.cs = null;
        world.phase = "free";
        world.phaseT = 0;
      }
    }
  }

  // a big thermometer on a string, hung beside the cage
  function drawThermometer(cs) {
    var ty = Math.round(cs.therm.y);
    var x;
    var y;
    var PH = 84;
    for (y = 0; y < ty; y++) {
      px(9, y, rgb("#b8b8b8"));
    }
    var plate = rgb("#f3ead8");
    for (y = 0; y < PH; y++) {
      for (x = 1; x <= 17; x++) {
        if (y < 3 && (x < 4 - y || x > 14 + y)) {
          continue;
        }
        var c = x === 1 || x === 17 || y === 0 || y === PH - 1 ? rgb("#8a7456") : plate;
        var edge = x <= 3 || x >= 15 || y <= 3 || y >= PH - 3;
        if (hash(x, y, 5) < cs.frost * (edge ? 0.8 : 0.22)) {
          c = hash(x, y, 6) < 0.5 ? ICE : rgb("#ffffff");
        }
        px(x, ty + y, c);
      }
    }
    var tTop = ty + 6;
    var tBot = ty + 70;
    for (y = tTop; y <= tBot; y++) {
      px(7, y, rgb("#9fb0bb"));
      px(8, y, rgb("#ffffff"));
      px(9, y, rgb("#eef6fb"));
      px(10, y, rgb("#ffffff"));
      px(11, y, rgb("#9fb0bb"));
    }
    var mTop = Math.round(tBot - (tBot - tTop) * cs.level);
    for (y = mTop; y <= tBot; y++) {
      px(8, y, rgb("#e0182d"));
      px(9, y, rgb("#ff3b4e"));
      px(10, y, rgb("#b8101f"));
    }
    ellipse(9, ty + 76, 5, 5, rgb("#7a0a16"));
    ellipse(9, ty + 76, 4, 4, rgb("#e0182d"));
    px(7, ty + 74, rgb("#ff9aa4"));
    px(8, ty + 73, rgb("#ff9aa4"));
    for (y = tTop; y <= tBot; y += 4) {
      px(13, y, rgb("#5a4a38"));
      if ((y - tTop) % 16 === 0) {
        px(14, y, rgb("#5a4a38"));
        px(15, y, rgb("#5a4a38"));
      }
    }
    // a blue mark for freezing, low on the scale
    px(5, tBot - 10, rgb("#3a7bd5"));
    px(4, tBot - 10, rgb("#3a7bd5"));
    if (cs.frost > 0.35) {
      ellipse(9, ty - 1, 8, 2, rgb("#ffffff"));
      px(3, ty - 2, ICE);
      px(15, ty - 2, ICE);
      px(9, ty - 3, ICE);
    }
    for (x = 2; x <= 16; x += 2) {
      var len = Math.round(cs.frost * (2 + hash(x, 1, 3) * 6));
      for (y = 0; y < len; y++) {
        px(x, ty + PH + y, y === len - 1 ? ICE : rgb("#ffffff"));
      }
    }
  }

  function drawMini(o) {
    var x = Math.round(o.x) - 3;
    var y = Math.round(o.y - o.z) - 13;
    for (var a = 0; a < 7; a++) {
      px(x + 1, y - a, rgb("#151515"));
    }
    rect(x - 1, y, 9, 14, INK);
    rect(x, y + 1, 7, 12, rgb("#33373e"));
    rect(x + 1, y + 2, 5, 3, o.lit ? CYAN : rgb("#1c2a30"));
    for (var r = 0; r < 3; r++) {
      for (var c = 0; c < 3; c++) {
        px(x + 1 + c * 2, y + 7 + r * 2, rgb("#8f98a3"));
      }
    }
    if (o.lit && Math.sin(world.t * 20) > 0) {
      px(x + 6, y + 1, rgb("#ff4040"));
    }
  }

  function drawP4(o) {
    var x = Math.round(o.x) - 6;
    var y = Math.round(o.y - o.z) - 7;
    rect(x, y, 13, 8, rgb("#1f6f4a"));
    rect(x, y + 7, 13, 1, rgb("#134a31"));
    rect(x + 4, y + 2, 4, 4, rgb("#202020"));
    for (var i = 0; i < 13; i += 2) {
      px(x + i, y, rgb("#d4af37"));
    }
    rect(x - 1, y + 3, 2, 2, rgb("#c9c9c9"));
    var cold = world.cs && world.cs.chill > 0.5;
    px(x + 10, y + 2, cold && Math.sin(world.t * 12) > 0 ? rgb("#ff3030") : rgb("#40ff70"));
  }

  function drawWaves(cs) {
    var sp = cs.singer;
    var sx = sp.x + sp.facing * (sp.rx + 2);
    var sy = sp.y - sp.ry;
    var ex = cs.mini.x;
    var ey = cs.mini.y - cs.mini.z - 8;
    var ang = Math.atan2(ey - sy, ex - sx);
    cs.waves.forEach(function (wv) {
      if (wv.t < 0) {
        return;
      }
      var p = Math.min(1, wv.t / 1.1);
      var cx = sx + (ex - sx) * p;
      var cy = sy + (ey - sy) * p - Math.sin(p * Math.PI) * 6;
      [2, 4, 6].forEach(function (rr) {
        for (var a = -0.9; a <= 0.9; a += 0.18) {
          pxa(cx + Math.cos(ang + a) * rr, cy + Math.sin(ang + a) * rr, rgb("#e8336b"), 1 - p * 0.3);
        }
      });
    });
    var ax = cs.mini.x - 2;
    var ay = cs.mini.y - cs.mini.z - 20;
    cs.radio.forEach(function (rw) {
      if (rw.t < 0) {
        return;
      }
      var p = rw.t / 1.4;
      var rr = 3 + 40 * p;
      for (var a = -0.7; a <= 0.7; a += 0.04) {
        pxa(ax + Math.cos(-0.45 + a) * rr, ay + Math.sin(-0.45 + a) * rr, CYAN, 0.9 * (1 - p));
      }
    });
  }

  function drawBlanket(bl, flying) {
    var x0;
    var x1;
    var top;
    var bot;
    if (flying) {
      var p = bl.t;
      var cx = bl.from.x + ((bl.x0 + bl.x1) / 2 - bl.from.x) * p;
      var cy = bl.from.y + ((bl.top + bl.bot) / 2 - bl.from.y) * p - Math.sin(p * Math.PI) * 28;
      var wdt = 8 + (bl.x1 - bl.x0 - 8) * p;
      var hgt = (4 + (bl.bot - bl.top - 4) * p) * (0.75 + 0.25 * Math.sin(bl.t * 14));
      x0 = cx - wdt / 2;
      x1 = cx + wdt / 2;
      top = cy - hgt / 2;
      bot = cy + hgt / 2;
    } else {
      x0 = bl.x0;
      x1 = bl.x1;
      top = bl.top - bl.lift;
      bot = bl.bot - bl.lift;
    }
    var mid = (x0 + x1) / 2;
    var half = Math.max(1, (x1 - x0) / 2);
    for (var x = Math.round(x0); x <= Math.round(x1); x++) {
      var dx = (x - mid) / half;
      var wave = flying ? 0 : Math.round(dx * dx * (bot - top) * 0.45 + Math.sin(x * 0.7) * 0.8);
      for (var y = Math.round(top) + wave; y <= Math.round(bot); y++) {
        var u = x - Math.round(x0);
        var v = y - Math.round(top);
        var c = (u % 6) < 2 || (v % 6) < 2 ? bl.b : bl.a;
        if ((u % 6) < 2 && (v % 6) < 2) {
          c = shade(bl.a, 0.7);
        }
        if (x === Math.round(x0) || x === Math.round(x1) || y === Math.round(top) + wave) {
          c = shade(bl.a, 0.55);
        }
        if (y === Math.round(bot) && !flying && x % 2 === 0) {
          c = bl.b;
        }
        px(x, y, c);
      }
    }
  }

  function drawHuman(h, look) {
    var x = Math.round(h.x);
    var bob = h.state === "walk" || h.state === "leave" ? (Math.sin(h.t * 10) > 0 ? 1 : 0) : 0;
    var hy = 64 + bob;
    var shirt = look.shirt;
    // body, with rounded shoulders and a darker outline
    for (var by = 79; by < H; by++) {
      var inset = by < 82 ? 82 - by : 0;
      for (var bx = -12 + inset; bx <= 11 - inset; bx++) {
        var edgeC = bx === -12 + inset || bx === 11 - inset || by === 79;
        px(x + bx, by + bob, edgeC ? shade(shirt, 0.55) : shirt);
      }
    }
    rect(x - 1, 82 + bob, 2, 70, shade(shirt, 0.82));
    rect(x - 4, 79 + bob, 9, 2, shade(shirt, 0.7));
    // the other arm, down at the side
    rect(x + 11, 82 + bob, 5, 27, shade(shirt, 0.55));
    rect(x + 12, 83 + bob, 3, 25, shade(shirt, 0.85));
    rect(x + 12, 108 + bob, 3, 3, look.skin);
    // neck and head
    rect(x - 2, 74 + bob, 5, 6, shade(look.skin, 0.9));
    ellipse(x, hy, 8, 9, INK);
    ellipse(x, hy, 7, 8, look.skin);
    // hair or a beanie
    if (look.hat) {
      for (var yy = -9; yy <= -2; yy++) {
        for (var xx = -8; xx <= 8; xx++) {
          if ((xx * xx) / 64 + (yy * yy) / 81 <= 1) {
            px(x + xx, hy + yy, (yy + 9) % 3 === 0 ? shade(look.hat, 0.8) : look.hat);
          }
        }
      }
      rect(x - 8, hy - 3, 17, 2, shade(look.hat, 0.75));
      ellipse(x, hy - 11, 2, 2, rgb("#ffffff"));
    } else {
      for (var y2 = -9; y2 <= -4; y2++) {
        for (var x2 = -8; x2 <= 8; x2++) {
          if ((x2 * x2) / 64 + (y2 * y2) / 81 <= 1) {
            px(x + x2, hy + y2, look.hair);
          }
        }
      }
      rect(x - 8, hy - 4, 2, 6, look.hair);
      rect(x + 7, hy - 4, 2, 6, look.hair);
    }
    // face, looking at the pigs
    px(x - 4, hy, EYE);
    px(x + 2, hy, EYE);
    px(x - 6, hy + 2, rgb("#f2a0a0"));
    px(x + 4, hy + 2, rgb("#f2a0a0"));
    rect(x - 3, hy + 4, 4, 1, rgb("#7a3a2a"));
    // the arm with the K6
    var hp = handPos(h);
    var sx = x - 11;
    var sy = 82 + bob;
    var steps = 12;
    for (var i = 0; i <= steps; i++) {
      var ax = sx + (hp.x - sx) * i / steps;
      var ay = sy + (hp.y - sy) * i / steps;
      rect(ax - 2, ay - 2, 5, 5, shade(shirt, 0.55));
    }
    for (var j = 0; j <= steps; j++) {
      rect(sx + (hp.x - sx) * j / steps - 1, sy + (hp.y - sy) * j / steps - 1, 3, 3, shade(shirt, 0.85));
    }
    rect(hp.x - 1, hp.y, 4, 3, look.skin);
    if (h.state !== "throw" || h.t > 0.3) {
      drawK6(hp.x, hp.y, h);
    }
  }

  function drawK6(x, y, h) {
    var ringing = h.state === "ring";
    var bx = Math.round(x);
    var by = Math.round(y) - 9;
    for (var a = 0; a < 5; a++) {
      px(bx + 3, by - 1 - a, rgb("#151515"));
    }
    rect(bx - 1, by, 6, 11, INK);
    rect(bx, by + 1, 4, 9, rgb("#24272b"));
    rect(bx, by + 2, 4, 2, ringing ? rgb("#ffb347") : rgb("#3a4a40"));
    if (ringing && Math.sin(h.t * 30) > 0) {
      px(bx + 1, by - 1, rgb("#fffbe0"));
      ellipse(bx + 1, by - 2, 4, 3, rgb("#fff3a0"), 0.35);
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
    if (p.mode === "huddle") {
      p.energy = clamp(p.energy + dt * 0.05, 0, 1);
      p.blink = p.shiver ? 0.05 : Math.min(p.blink, 0.05);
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
    } else if (next === "huddle") {
      p.mode = "huddle";
      p.facing = p.huddleFacing;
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
            return p.mode === "eat" || p.mode === "stand" || p.mode === "huddle";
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
        w.phaseT = 0;
      }
    } else if (w.phase === "free" && !w.coldDone && w.phaseT > w.coldAt) {
      coldSnap();
    }
    if (w.cs) {
      updateCold(dt);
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
      q.vz -= (q.heart ? 0 : 120) * dt;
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
        var x = p.x;
        if (p.mode === "huddle" && p.shiver) {
          p.x += Math.sin(p.step * 70 + p.id * 2) > 0 ? 1 : 0;
        }
        if (p.mode === "stand") {
          drawPigBeg(p);
        } else {
          drawPigSide(p, p.mode === "loaf" || p.mode === "huddle");
        }
        p.x = x;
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
    var cs = w.cs;
    if (cs) {
      [["mini", drawMini], ["p4", drawP4]].forEach(function (k) {
        var o = cs[k[0]];
        if (cs.t >= (k[0] === "mini" ? 4.6 : 5.0) && !o.gone) {
          list.push({ y: o.y, draw: function () {
            k[1](o);
          } });
        }
      });
    }
    list.sort(function (a, b) {
      return a.y - b.y;
    });
    list.forEach(function (d) {
      d.draw();
    });
    if (cs) {
      drawWaves(cs);
      if (cs.blanket && cs.blanket.landed) {
        drawBlanket(cs.blanket, false);
        if (!cs.flags.up) {
          w.pigs.slice().sort(function (a, b) {
            return a.y - b.y;
          }).forEach(function (p) {
            if (p.mode === "huddle") {
              drawPigSide(p, true, true);
            }
          });
        }
      }
    }
    w.parts.forEach(function (q) {
      var a = Math.min(1, q.life * 2);
      if (q.heart) {
        var hx = Math.round(q.x);
        var hy = Math.round(q.y - q.z);
        [[0, 0], [2, 0], [-1, 1], [0, 1], [1, 1], [2, 1], [3, 1], [0, 2], [1, 2], [2, 2], [1, 3]].forEach(function (d) {
          pxa(hx + d[0] - 1, hy + d[1], q.c, a);
        });
      } else {
        pxa(q.x, q.y - q.z, q.c, a);
      }
    });

    paintFront(w);
    if (cs) {
      if (cs.therm.y > -100) {
        drawThermometer(cs);
      }
      if (cs.human.state !== "off" && cs.human.state !== "gone") {
        drawHuman(cs.human, w.look);
      }
      if (cs.blanket && !cs.blanket.landed) {
        drawBlanket(cs.blanket, true);
      }
      cs.flakes.forEach(function (fl) {
        var fx = fl.x + Math.sin(fl.sway) * 2;
        pxa(fx, fl.y, rgb("#ffffff"), 0.9);
        if (fl.big) {
          pxa(fx + 1, fl.y, rgb("#ffffff"), 0.6);
          pxa(fx, fl.y + 1, rgb("#ffffff"), 0.6);
        }
      });
      if (cs.chill > 0) {
        var a = cs.chill * 0.22;
        var blue = rgb("#9cc8ff");
        for (var i = 0; i < buf.length; i++) {
          buf[i] = mix(buf[i], blue, a);
        }
      }
    }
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
      var x;
      var y;
      if (b.at) {
        var at = b.at();
        x = Math.min(at.x * s, cw - fs * 5);
        y = at.y * s - b.t * 6 * s;
      } else {
        var p = b.pig;
        var top = p.mode === "stand" ? p.ry * 2 + p.rx + 8 : p.ry * 2 + 6;
        x = p.x * s;
        y = (p.y - p.z - top) * s - b.t * 10 * s;
      }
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
  var coldBtn = document.getElementById("cage-cold");
  if (coldBtn) {
    coldBtn.addEventListener("click", function () {
      if (world.phase === "free") {
        coldSnap();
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
    newCage: newCage,
    coldSnap: function () {
      return coldSnap();
    }
  };
})();
