/* pigalarm.js: the web flasher's PigAlarm profile (Jeff 2026-12-19: one release for the K6, the Mini
   and the P4, built into the web flasher; 2026-12-22: the owner's settings first). The steps under
   the page (index.html?profile=pigalarm, app.js): a release folder from tools/pigalarm_release.py
   (manifest format 2) checked against its SHA-256 list, the owner's call sign and repeater written
   into the modules that carry a settings block (pigcfg.js, c/common/pigcfg.h), then:
     K6:   slot 25 (PIGALARM, the alarm) and then slot 22 (PIG ALARM RX, the receiver: it looks in
           slot 25 on every packet), each signed with the owner's key as it is sent, over the cable
           session of k6web.js. The base image must already be level 18 or later (the K6
           installer's "Install or update" puts it on).
     Mini: app 4 with the owner's settings, saved as a file for the bench runner's mini.system
           store (it signs it with the radio's key). The Mini has no browser flasher yet.
     P4:   the merged image for the board's silicon (rev3_x from chip v3.0 on, rev1_3 before), and
           the esptool command that writes it at 0x0, keeping the P4's own settings (NVS is past it).
   No DOM, so it also runs under Node for the tests.
   SPDX-License-Identifier: MIT */
(function (root) {
  "use strict";
  const node = typeof module !== "undefined" && module.exports;
  const K = node ? require("../k6-installer/k6web.js") : root.K6Web;
  const P = node ? require("./pigcfg.js") : root.PigCfg;

  class PigAlarmError extends Error {}

  async function loadRelease(files) {
    // files: {name: bytes} of a release folder -> the manifest, its files checked, entries with data
    const mf = files["manifest.json"];
    if (!mf) throw new PigAlarmError("no manifest.json: choose the PigAlarm release folder (or its zip)");
    const m = JSON.parse(new TextDecoder().decode(mf));
    if (m.format !== 2 || m.bundle !== "pigalarm")
      throw new PigAlarmError(m.format === 1 ? "this is a K6 release: open it in the K6 installer"
                                             : `not a PigAlarm release (format ${m.format}, ${m.bundle})`);
    for (const [name, want] of Object.entries(m.sha256)) {
      if (!files[name]) throw new PigAlarmError(`${name} is missing from the release folder`);
      if (K.hex(await K.sha256(files[name])) !== want) throw new PigAlarmError(`${name} doesn't match the manifest (damaged download?)`);
    }
    for (const e of m.k6.library) e.data = files[e.file];
    if (m.mini) m.mini.app.data = files[m.mini.app.file];
    if (m.p4) for (const im of Object.values(m.p4.images)) im.data = files[im.file];
    m.files = files;
    return m;
  }

  function settings(cfg) {
    // the form's values -> checked settings ({call, upHz, downHz, plDhz}); throws PigCfgError
    return P.check(cfg);
  }

  function k6Bundle(rel, cfg) {
    // what k6web.js's load() takes: the library entries, the receiver's with the owner's settings
    const v = settings(cfg);
    const library = rel.k6.library.map((e) => Object.assign({}, e, { data: e.settings ? P.write(e.data, v) : e.data }));
    return { build_id: "", library };
  }

  async function installK6(inst, rel, key, cfg, { verify = true } = {}) {
    const b = k6Bundle(rel, cfg);
    const v = settings(cfg);
    inst.log(`PigAlarm ${rel.version} on the K6: listening on ${(v.downHz / 1e6).toFixed(4)} MHz (the repeater's output)`);
    inst.log(`  the K6 needs base level ${rel.k6.min_level} or later: an older base refuses the alarm`);
    const c = await inst.openCable(20000);
    if (!c) throw new PigAlarmError("no cable session: have the K6 on a blowfang image, in EXPLORE or the arena");
    const slots = b.library.map((e) => e.slot);       // the manifest's order: the alarm (25) first
    for (const s of slots) await inst.load(c, b, key, { only: [s], verify });
    await c.end();
    return 0;
  }

  function miniApp(rel, cfg) {
    // app 4 with the owner's settings: {name, data} to save for the bench runner
    if (!rel.mini) throw new PigAlarmError("this release has no Mini app");
    const v = settings(cfg);
    const data = P.write(rel.mini.app.data, v);
    return { name: `pignus16-${v.call.replace(/\//g, "-")}.m5u`, data };
  }

  function p4Profile(rev) {
    // the chip's revision (esptool's "v3.2" or a number 302 / 3.2) -> rev3_x or rev1_3
    const t = String(rev).trim().replace(/^v/i, "");
    const n = Number(t);
    const major = /^\d+$/.test(t) && n >= 100 ? Math.floor(n / 100) : Math.floor(n);
    if (!isFinite(major)) throw new PigAlarmError(`chip revision "${rev}"?`);
    return major >= 3 ? "rev3_x" : "rev1_3";
  }

  function p4Image(rel, profile) {
    if (!rel.p4 || !rel.p4.images[profile]) throw new PigAlarmError(`this release has no P4 image for ${profile}`);
    return rel.p4.images[profile];
  }

  function p4Command(rel, profile, port = "PORT") {
    // the one write that puts the image on: never an erase of the whole chip (the P4's settings)
    const im = p4Image(rel, profile), f = rel.p4.flash;
    return `esptool --chip ${rel.p4.chip} --port ${port} write-flash --flash-mode ${f.mode} --flash-freq ${f.freq} ` +
           `--flash-size ${f.size} 0x${im.offset.toString(16)} ${im.file}`;
  }

  const PigAlarm = { PigAlarmError, loadRelease, settings, k6Bundle, installK6, miniApp, p4Profile, p4Image, p4Command };
  if (node) module.exports = PigAlarm;
  else root.PigAlarm = PigAlarm;
})(typeof self !== "undefined" ? self : this);
