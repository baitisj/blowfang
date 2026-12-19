# The BLOWFANG website

Static files for <https://baitisj.github.io/blowfang/>: one page (`index.html`), its stylesheet,
a toy SURF animation (`surf.js`, a made-up band, no real station or recording) and the images in
`img/`. There is no build step: open `index.html` in a browser to see it.

`.github/workflows/pages.yml` checks that every local link and image resolves on a pull request
that touches `site/`, and deploys the folder to GitHub Pages on a push to main. Nothing else in
CI runs for a change here (`site/` is in the `[ignore]` section of `.github/ci-radios.txt`).

Images: `fish.webp` and the icons are cut from `docs/img/blowfang-black-bg.png`, `banner.jpg`
and `og.jpg` (the link preview) from `docs/img/blowfang-logo.jpg`; the screens are copies of
`docs/img/surf/k6.png`, `docs/img/surf/uv21-history.png`, `docs/img/surf/uv21-workbench.png` and
`docs/fstv-course/figures/on-the-radio.png`. Keep the page's claims in step with the README's
radios table.
