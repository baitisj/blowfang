/* The web flasher's page (index.html?profile=pigalarm): the owner's station, the key, the release,
   then the K6 over the cable and the Mini's and P4's files, around PigAlarm (pigalarm.js).
   SPDX-License-Identifier: MIT */
(function () {
  "use strict";
  const $ = (id) => document.getElementById(id);
  const K = window.K6Web, P = window.PigCfg, A = window.PigAlarm;
  const store = {
    get(k) { try { return localStorage.getItem(k); } catch (e) { return null; } },
    set(k, v) { try { localStorage.setItem(k, v); } catch (e) { /* private window: fine */ } },
    del(k) { try { localStorage.removeItem(k); } catch (e) { /* fine */ } },
  };
  const KEY_STORE = "blowfang-k6-key";             // the K6 installer's: one key for both pages
  const CFG_STORE = "blowfang-pigalarm-station";

  let key = null, rel = null, port = null, busy = false, cfg = null;

  const profile = new URLSearchParams(location.search).get("profile");
  if (profile !== "pigalarm") {
    $("noprofile").style.display = "block";
    for (const s of document.querySelectorAll("main > section")) s.style.display = "none";
    $("nosupport").style.display = "none";
    return;
  }

  const logLines = [];
  function log(text) {
    const t = new Date().toISOString().slice(11, 19);
    logLines.push(`${t} ${text}`);
    $("log").textContent += `${t} ${text}\n`;
    $("log").scrollTop = $("log").scrollHeight;
  }
  function progress(what, done, total) {
    $("bar").max = total; $("bar").value = done;
    $("what").textContent = `${what === "load" ? "Loading the library" : what}: ${done} of ${total}`;
  }
  function download(name, data, type = "application/octet-stream") {
    const url = URL.createObjectURL(new Blob([data], { type }));
    const a = document.createElement("a");
    a.href = url; a.download = name;
    document.body.appendChild(a); a.click(); a.remove();
    setTimeout(() => URL.revokeObjectURL(url), 60000);
  }
  const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));

  // ---- the station ----

  function readStation() {
    try {
      cfg = A.settings({ call: $("call").value, upHz: P.mhz($("up").value), downHz: P.mhz($("down").value),
                         plDhz: Math.round(Number($("pl").value || "0") * 10) });
      $("cfgstate").innerHTML = `<b class="ok">${esc(cfg.call)}</b>: sends on ${(cfg.upHz / 1e6).toFixed(4)} MHz` +
        (cfg.plDhz ? ` with PL ${(cfg.plDhz / 10).toFixed(1)} Hz` : " with no PL") +
        `, the K6 listens on ${(cfg.downHz / 1e6).toFixed(4)} MHz.`;
      store.set(CFG_STORE, JSON.stringify({ call: $("call").value, up: $("up").value, pl: $("pl").value, down: $("down").value }));
    } catch (err) {
      cfg = null;
      const empty = !$("call").value && !$("up").value && !$("down").value;
      $("cfgstate").innerHTML = empty ? "Not set yet." : `<b class="bad">${esc(err.message)}</b>`;
    }
    refresh();
  }
  for (const id of ["call", "up", "pl", "down"]) $(id).addEventListener("input", readStation);

  // ---- state ----

  function refresh() {
    const serial = "serial" in navigator;
    $("nosupport").style.display = serial ? "none" : "block";
    $("connect").disabled = busy || !serial || !!port;
    $("disconnect").disabled = busy || !port;
    $("k6go").disabled = busy || !(port && key && rel && cfg);
    $("minigo").disabled = busy || !(rel && rel.mini && cfg);
    $("p4go").disabled = busy || !(rel && rel.p4);
    $("ministate").textContent = rel && !rel.mini ? "This release has no Mini app." : "";
    if (rel && rel.p4) {
      const prof = $("rev").value === "3" ? "rev3_x" : "rev1_3";
      try { $("p4cmd").textContent = A.p4Command(rel, prof, "PORT") + "\n(PORT: COM3 on Windows, /dev/ttyACM0 on Linux, /dev/cu.usbmodem… on a Mac)"; }
      catch (err) { $("p4cmd").textContent = err.message; }
    } else $("p4cmd").textContent = rel ? "This release has no P4 images." : "Choose a release first.";
  }
  $("rev").onchange = refresh;

  async function setKey(k, how) {
    key = k;
    if (!k) { $("keystate").textContent = "No key yet. A K6 that runs blowfang has one: load its k6-mod.key."; refresh(); return; }
    if ($("rememberkey").checked) store.set(KEY_STORE, K.hex(k));
    $("keystate").innerHTML = `<b class="ok">Key ready</b> (${how}), fingerprint <b>${await K.keyFingerprint(k)}</b>.`;
    refresh();
  }
  $("keyfile").onchange = async (e) => {
    const f = e.target.files[0];
    if (!f) return;
    try { await setKey(K.parseKey(await f.text()), `from ${esc(f.name)}`); }
    catch (err) { $("keystate").innerHTML = `<b class="bad">${esc(err.message)}</b>`; }
    e.target.value = "";
  };
  $("forgetkey").onclick = () => { store.del(KEY_STORE); setKey(null); log("this browser forgot the key"); };
  $("rememberkey").onchange = () => { if (!$("rememberkey").checked) store.del(KEY_STORE); else if (key) store.set(KEY_STORE, K.hex(key)); };

  async function setRelease(files, from) {
    $("relstate").textContent = "Checking…";
    try {
      rel = await A.loadRelease(files);
      const parts = ["the K6's alarm and receiver"];
      if (rel.mini) parts.push("the Mini's app 4");
      if (rel.p4) parts.push(`the P4's ${Object.keys(rel.p4.images).join(" and ")} image`);
      $("relstate").innerHTML = `<b class="ok">PigAlarm ${esc(rel.version)}</b> from ${esc(from)}` +
        (rel.build ? ` (build ${esc(rel.build)})` : "") + `: ${parts.join(", ")}.`;
      log(`release ${rel.version}: ${Object.keys(rel.sha256).length} files, all match the manifest`);
    } catch (err) {
      rel = null;
      $("relstate").innerHTML = `<b class="bad">${esc(err.message)}</b>`;
    }
    refresh();
  }
  $("zip").onchange = async (e) => {
    const f = e.target.files[0];
    if (!f) return;
    try { await setRelease(await K.unzip(new Uint8Array(await f.arrayBuffer())), f.name); }
    catch (err) { rel = null; $("relstate").innerHTML = `<b class="bad">${esc(err.message)}</b>`; refresh(); }
    e.target.value = "";
  };
  $("folder").onchange = async (e) => {
    const files = {};
    let folder = "";
    for (const f of e.target.files) {
      files[f.name] = new Uint8Array(await f.arrayBuffer());
      folder = folder || (f.webkitRelativePath || "").split("/")[0];
    }
    await setRelease(files, folder || "the folder");
    e.target.value = "";
  };

  // ---- the K6 ----

  $("connect").onclick = async () => {
    try {
      const p = new K.WebSerialPort(await navigator.serial.requestPort());
      await p.open();
      port = p;
      $("portstate").innerHTML = '<b class="ok">Connected</b>, 115200 baud.';
      log("connected to the K6's cable");
    } catch (err) {
      if (err.name !== "NotFoundError") $("portstate").innerHTML = `<b class="bad">${esc(err.message)}</b> (is another program using the port?)`;
    }
    refresh();
  };
  $("disconnect").onclick = async () => {
    if (!port) return;
    try { await port.close(); } catch (e) { /* gone already */ }
    port = null;
    $("portstate").textContent = "Not connected.";
    refresh();
  };

  $("k6go").onclick = async () => {
    if (busy) return;
    busy = true; refresh();
    log("---- PigAlarm on the K6");
    $("what").textContent = "Installing on the K6…";
    const t = Date.now();
    try {
      const inst = new K.Installer(port, { log, progress, ask: async () => "", save: () => {} });
      await A.installK6(inst, rel, key, cfg);
      $("what").innerHTML = `<span class="ok">K6: done</span> in ${Math.round((Date.now() - t) / 1000)} s. Now the Mini, then the P4.`;
    } catch (err) {
      log(`stopped: ${err.message}`);
      $("what").innerHTML = `<span class="bad">K6 stopped:</span> ${esc(err.message)}`;
    } finally {
      busy = false;
      refresh();
    }
  };

  // ---- the Mini and the P4: files ----

  $("minigo").onclick = () => {
    try {
      const m = A.miniApp(rel, cfg);
      download(m.name, m.data);
      log(`saved ${m.name}: app 4 with ${cfg.call}'s settings, for mini.system store`);
    } catch (err) { log(`Mini: ${err.message}`); }
  };
  $("p4go").onclick = () => {
    const prof = $("rev").value === "3" ? "rev3_x" : "rev1_3";
    try {
      const im = A.p4Image(rel, prof);
      download(im.file, im.data);
      log(`saved ${im.file} (${prof}); write it at 0x${im.offset.toString(16)} with the command shown`);
    } catch (err) { log(`P4: ${err.message}`); }
  };

  $("savelog").onclick = () => download(`pigalarm-flasher-log-${new Date().toISOString().slice(0, 19).replace(/:/g, "")}.txt`,
                                        logLines.join("\n") + "\n", "text/plain");
  window.addEventListener("beforeunload", (e) => { if (busy) { e.preventDefault(); e.returnValue = ""; } });

  // ---- start ----
  const savedKey = store.get(KEY_STORE);
  if (savedKey) { try { setKey(K.parseKey(savedKey), "remembered by this browser"); } catch (e) { store.del(KEY_STORE); } }
  try {
    const s = JSON.parse(store.get(CFG_STORE) || "null");
    if (s) { $("call").value = s.call || ""; $("up").value = s.up || ""; $("pl").value = s.pl || ""; $("down").value = s.down || ""; }
  } catch (e) { /* none */ }
  readStation();
})();
