# The web flasher's profiles

`index.html?profile=pigalarm` puts a PigAlarm release on its three radios from Chrome, Edge or
Opera (Jeff 2026-12-19: one release, built into the web flasher, with profiles; 2026-12-23: the
profile first, before the Mini's browser flasher).

| Step | What the page does |
|---|---|
| Your station | The call sign, the repeater's input and PL (where the Mini sends) and its output (where the K6 listens), checked as `c/common/pigcfg.h` checks them and remembered by the browser |
| Your key | The K6 installer's key (the same browser storage), or a `k6-mod.key` file |
| The release | A folder or zip from `tools/pigalarm_release.py`, checked against its manifest (format 2) |
| The K6 | Over the cable session: slot 25 (PIGALARM) and then slot 22 (PIG ALARM RX), each signed with the key; the receiver carries the owner's repeater output. Needs a base of level 18 or later, from the K6 installer |
| The Mini | App 4 with the owner's settings, saved as a file for the bench runner's `mini.system store`: the Mini has no browser flasher yet |
| The P4 | The merged image for the board's silicon (rev3_x or rev1_3) and the `esptool` command that writes it at 0x0, keeping the P4's own settings |

## Files

- `pigcfg.js`: the settings block (`c/common/pigcfg.h`), as `modem/pigcfg.py`.
- `pigalarm.js`: the profile's steps around `../k6-installer/k6web.js`. No DOM.
- `app.js`, `index.html`: the page.

## The release folder

```sh
python3 tools/pigalarm_release.py pigalarm-1.0 --version 1.0 \
    --mini-app pignus16.m5u --p4-rev3 pigalarm-rev3_x.bin --p4-rev1 pigalarm-rev1_3.bin \
    --blowfang-tag pigalarm-v1.0 --pigalarm-tag pigalarm-v1.0
```

It builds the K6's two modules here; the Mini's app is CI's `mini_mod.py build` of
`radios/uv5rmini/mod/pignus.c -D PIG_16FSK=1`, and the P4's images are pigalarm's CI merged images.
Nothing in it is keyed or signed, and every settings block is unset.

## Tests

`tests/test_pigalarm_flasher.py` runs `pigcfg.js` and `pigalarm.js` under Node
(`tests/pigalarm_web_driver.cjs`): the settings byte for byte as `modem/pigcfg.py`, the release
folder and a damaged one, and the K6 step against the emulated radio of `tests/test_k6_install.py`
(`make -C c/k6 kl_host` first).
