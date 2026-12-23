/* pigcfg.js: PigAlarm's per-owner settings block (c/common/pigcfg.h) in the browser, the same steps
   as modem/pigcfg.py: find the block by its magic in a module's unsigned code, check the owner's
   values, write them and the sum. The page writes the block before it signs a module, as it
   writes the owner's key into an image. No DOM, so it also runs under Node for the tests.
   SPDX-License-Identifier: MIT */
(function (root) {
  "use strict";
  const MAGIC = [0x50, 0x49, 0x47, 0x43, 0x46, 0x47, 0x31, 0x00];   // "PIGCFG1\0"
  const SIZE = 28;
  const UP = [420000000, 450000000];     // the Mini sends on 70 cm only (the image's tx_on)
  const DOWN = [18000000, 1300000000];   // the K6's receiver
  const PL = [670, 2541];                // tenths of a Hz; 0 for none
  const DEFAULTS = { call: "AG7EW", upHz: 440850000, downHz: 145750000, plDhz: 1000 };

  class PigCfgError extends Error {}

  function checksum(b) {
    let s = 0x5047;
    for (let i = 8; i < 26; i++) s += b[i] * (i - 7);
    s &= 0xffff;
    return s || 1;
  }

  function find(code) {
    const hits = [];
    outer: for (let i = 0; i + MAGIC.length <= code.length; i++) {
      for (let k = 0; k < MAGIC.length; k++) if (code[i + k] !== MAGIC[k]) continue outer;
      hits.push(i);
    }
    if (hits.length !== 1)
      throw new PigCfgError(`${hits.length} settings blocks in the module (want 1): is this the PigAlarm relay or receiver?`);
    const off = hits[0];
    if (off % 4 || off + SIZE > code.length) throw new PigCfgError(`the settings block at ${off} is misplaced`);
    return off;
  }

  function check({ call, upHz, downHz, plDhz }) {
    call = String(call || "").trim().toUpperCase();
    if (!/^[A-Z0-9/]{3,7}$/.test(call) || !/[0-9]/.test(call))
      throw new PigCfgError(`call sign "${call}": 3 to 7 of A-Z, 0-9 and /, with a digit`);
    if (!(upHz >= UP[0] && upHz <= UP[1]))
      throw new PigCfgError("the repeater's input must be 420 to 450 MHz: the Mini sends on 70 cm only");
    if (!(downHz >= DOWN[0] && downHz <= DOWN[1]))
      throw new PigCfgError("the repeater's output must be 18 to 1300 MHz: the K6's receiver");
    if (plDhz && !(plDhz >= PL[0] && plDhz <= PL[1]))
      throw new PigCfgError("the PL must be 67.0 to 254.1 Hz, or 0 for none");
    return { call, upHz: Math.round(upHz), downHz: Math.round(downHz), plDhz: Math.round(plDhz || 0) };
  }

  function read(code) {
    const off = find(code);
    const b = code.subarray(off, off + SIZE);
    const dv = new DataView(b.buffer, b.byteOffset, SIZE);
    let call = "";
    for (let i = 8; i < 16 && b[i]; i++) call += String.fromCharCode(b[i]);
    const v = { call, upHz: dv.getUint32(16, true), downHz: dv.getUint32(20, true), plDhz: dv.getUint16(24, true) };
    const s = dv.getUint16(26, true);
    let ok = s !== 0 && s === checksum(b);
    try { check(v); } catch (e) { ok = false; }
    return Object.assign(v, { set: ok, offset: off });
  }

  function write(code, cfg) {
    const v = check(cfg);
    const out = new Uint8Array(code);
    const off = find(out);
    const b = out.subarray(off, off + SIZE);
    const dv = new DataView(b.buffer, b.byteOffset, SIZE);
    for (let i = 0; i < 8; i++) b[8 + i] = i < v.call.length ? v.call.charCodeAt(i) : 0;
    dv.setUint32(16, v.upHz, true);
    dv.setUint32(20, v.downHz, true);
    dv.setUint16(24, v.plDhz, true);
    dv.setUint16(26, checksum(b), true);
    return out;
  }

  function mhz(text) {
    // "442.100" (MHz) or "442100000" (Hz) -> Hz
    const v = Number(String(text).trim());
    if (!isFinite(v) || v <= 0) return NaN;
    return Math.round(v > 10000 ? v : v * 1e6);
  }

  const PigCfg = { PigCfgError, MAGIC, SIZE, UP, DOWN, PL, DEFAULTS, checksum, find, check, read, write, mhz };
  if (typeof module !== "undefined" && module.exports) module.exports = PigCfg;
  else root.PigCfg = PigCfg;
})(typeof self !== "undefined" ? self : this);
