# The BLOWFANG website

Static files for <https://baitisj.github.io/blowfang/>. There is no build step: open a page in a
browser to see it.

- `index.html`: the front page, with a toy SURF animation (`surf.js`, a made-up band, no real
  station or recording).
- `pigalarm.html`: PIGALARM, with a cage of three pixel guinea pigs (`pigcage.js`). The pigs are
  the real herd, CowCow, Paula and Deb (coats, hair, eyes, noses and sizes as their human
  described them, 12-19); one seed (`#cage-N` in the address) sets the room, the bowls, where
  they land, their patches and behaviour vectors; the pigs choose what to do by weighting each action with their vector and
  their hunger, energy and happiness. A while after feeding (and from the Cold snap button) the
  cold snap plays: thermometer, frost and snow, the huddle, the Mini and the P4, a pig's call into
  the Mini and out on the air, a human with a ringing K6, the blanket, purrs. `window.PigCage.step(seconds)` runs the clock without
  waiting, for screenshots and tests.
- `wheek.js`: the K6's guinea pig calls, a line-for-line port of `c/k6/mod/wheek.h`; its samples
  are identical to the C's (checked 2026-12-19 by compiling wheek.h and comparing all five
  calls). Keep the two in step when the calls change. The page's soundboard plays pigalarm.c's
  ring patterns (`PIG_RING_*`).
- `audio/`: the front page's two SSB clips, MP3s of `docs/ssb-course/audio/`'s FLACs (the UV-5R Mini's
  own 70 cm sends of a LibriSpeech sentence, CC BY 4.0, heard by the bench's Pluto as USB). The
  score bars next to them are the course's numbers (`docs/ssb-course/make_figures.py`, fig. progress).
- `style.css` and `img/`.

`.github/workflows/pages.yml` checks that every local link and image resolves on a pull request
that touches `site/`, and deploys the folder to GitHub Pages on a push to main. Nothing else in
CI runs for a change here (`site/` is in the `[ignore]` section of `.github/ci-radios.txt`).

Images: `fish.webp` and the icons are cut from `docs/img/blowfang-black-bg.png`, `banner.jpg`
and `og.jpg` (the link preview) from `docs/img/blowfang-logo.jpg`; the screens are copies of
`docs/img/surf/k6.png`, `docs/img/surf/uv21-history.png`, `docs/img/surf/uv21-workbench.png` and
`docs/fstv-course/figures/on-the-radio.png`. Keep the page's claims in step with the README's
radios table.
