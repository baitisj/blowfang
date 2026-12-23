// The web flasher's PigAlarm profile (web/flasher/pigalarm.js, pigcfg.js) under Node, for
// tests/test_pigalarm_flasher.py: the same stdio protocol as tests/k6_web_driver.cjs (one JSON
// request a line out, one answer a line in), the K6 answered by the test's emulated radio.
//   node tests/pigalarm_web_driver.cjs '{"run": "install", "release": DIR, "key": HEX, "cfg": {...}}'
// SPDX-License-Identifier: MIT
"use strict";
const fs = require("fs");
const path = require("path");
const readline = require("readline");
const WEB = path.join(__dirname, "..", "web");
const K6Web = require(path.join(WEB, "k6-installer", "k6web.js"));
const PigCfg = require(path.join(WEB, "flasher", "pigcfg.js"));
const PigAlarm = require(path.join(WEB, "flasher", "pigalarm.js"));

const cfg = JSON.parse(process.argv[2]);
const rl = readline.createInterface({ input: process.stdin });
const answers = [];
const waiting = [];
rl.on("line", (l) => (waiting.length ? waiting.shift()(JSON.parse(l)) : answers.push(JSON.parse(l))));

function call(req) {
  process.stdout.write(JSON.stringify(req) + "\n");
  return new Promise((r) => (answers.length ? r(answers.shift()) : waiting.push(r)));
}

const port = {
  async write(b) { await call({ op: "write", hex: K6Web.hex(b) }); },
  async read(ms) {
    const end = Date.now() + ms;
    for (;;) {
      const a = await call({ op: "read" });
      if (a.hex || Date.now() >= end) return K6Web.unhex(a.hex || "");
      await new Promise((r) => setTimeout(r, 1));
    }
  },
  async clear() { await call({ op: "clear" }); },
};
const ui = { log: (text) => call({ op: "log", text }), ask: async () => "", save: () => {}, progress: () => {} };

function readDir(d) {
  const out = {};
  for (const f of fs.readdirSync(d)) out[f] = new Uint8Array(fs.readFileSync(path.join(d, f)));
  return out;
}

async function main() {
  if (cfg.run === "pigcfg") {
    const code = K6Web.unhex(cfg.code);
    const out = {};
    try { out.written = K6Web.hex(PigCfg.write(code, cfg.cfg)); } catch (e) { out.error = e.message; }
    try { out.read = PigCfg.read(out.written ? K6Web.unhex(out.written) : code); } catch (e) { out.read = { set: false }; }
    out.mhz = (cfg.mhz || []).map(PigCfg.mhz);
    await call({ op: "result", ...out });
    return 0;
  }
  let rel;
  try {
    rel = await PigAlarm.loadRelease(readDir(cfg.release));
  } catch (e) {
    await call({ op: "result", error: e.message });
    return 1;
  }
  if (cfg.run === "release") {
    const out = { version: rel.version, slots: rel.k6.library.map((e) => e.slot) };
    try {
      out.k6 = PigAlarm.k6Bundle(rel, cfg.cfg).library.map((e) => ({ slot: e.slot, hex: K6Web.hex(e.data) }));
      if (rel.mini) { const m = PigAlarm.miniApp(rel, cfg.cfg); out.mini = { name: m.name, hex: K6Web.hex(m.data) }; }
      if (rel.p4) out.p4 = (cfg.revs || []).map((r) => {
        const p = PigAlarm.p4Profile(r);
        try { return [p, PigAlarm.p4Command(rel, p, "/dev/ttyACM0")]; } catch (e) { return [p, "ERROR " + e.message]; }
      });
    } catch (e) { out.error = e.message; }
    await call({ op: "result", ...out });
    return 0;
  }
  if (cfg.run === "install") {
    const inst = new K6Web.Installer(port, ui, cfg.opts || {});
    return PigAlarm.installK6(inst, rel, K6Web.parseKey(cfg.key), cfg.cfg);
  }
  throw new Error("no such run: " + cfg.run);
}

main().then(
  (r) => call({ op: "done", result: r }).then(() => process.exit(0)),
  (e) => call({ op: "done", error: e.message || String(e) }).then(() => process.exit(0)),
);
