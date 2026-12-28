#!/usr/bin/env python3
"""Builds the website into one folder: site/ as it is, plus the high-school courses as web pages.

The courses stay written in Markdown under docs/ (they read on GitHub too, and their figure
scripts sit beside them); this renders each one into OUT/courses/<slug>/, a page a chapter, with
the site's look, a contents list, and the figures and clips copied along. Links between chapters
become links between pages, links to other files in the repository go to GitHub, and
SITE-SPECIFIC markers (HTML comments) are left out of the pages. OUT/courses/index.html lists
these and the sotto courses, which live on sotto's own site.

    pip install markdown==3.7
    python3 site/_build/courses.py _site        # then open _site/index.html

It also copies the browser installers (web/k6-installer, web/flasher) in beside the pages.

The Website workflow (.github/workflows/pages.yml) runs this, checks every local link in the
result, and deploys it. SPDX-License-Identifier: MIT
"""
import html
import os
import posixpath
import re
import shutil
import sys

import markdown

HERE = os.path.dirname(os.path.abspath(__file__))
SITE = os.path.dirname(HERE)
REPO = os.path.dirname(SITE)
GITHUB = "https://github.com/baitisj/blowfang"
# the browser installers in web/, published beside the site's pages (Jeff 2026-12-28: "Add to
# website"): /k6-installer/ and /flasher/?profile=pigalarm, which loads ../k6-installer/k6web.js
WEB = ["k6-installer", "flasher"]

# one per line: (slug, the course's folder under docs/, the radio it's about, a one-line pitch)
COURSES = [
    (
        "ssb",
        "ssb-course",
        "UV-5R Mini",
        "What a sideband is, and how a $15 FM radio was made to send SSB voice and FT8 by steering its carrier thousands of times a second.",
    ),
    (
        "fstv",
        "fstv-course",
        "UV-5R Mini",
        "Pictures as numbers, analog TV, digital TV with OFDM, and how a Bluetooth chip became a 13 cm television receiver.",
    ),
    (
        "signal",
        "signal-course",
        "UV-K6",
        "Why a handheld radio could never read airliners' ACARS texts, and what that teaches about detecting any signal.",
    ),
]

# the sotto courses are web pages on sotto's site already
ELSEWHERE = [
    (
        "How sotto works",
        "https://baitisj.github.io/sotto/course/",
        "sotto codec",
        "How a voice becomes 48 bits every 40 milliseconds: pitch, harmonics, envelopes and vector quantizing, with sounds to compare.",
    ),
    (
        "How sotto-tts talks",
        "https://baitisj.github.io/sotto/tts-course/",
        "sotto-tts",
        "A tiny text-to-speech engine that speaks by writing the numbers a sotto decoder expects, one diphone at a time.",
    ),
]

SITE_MARK = re.compile(r"<!--\s*SITE-SPECIFIC[^>]*-->\s?")
HREF = re.compile(r'(href|src)="([^"]+)"')


def chapters(src):
    """README first, then the numbered chapters, then anything else (the glossary)"""
    names = sorted(n for n in os.listdir(src) if n.endswith(".md") and n != "README.md")
    numbered = [n for n in names if re.match(r"\d", n)]
    rest = [n for n in names if n not in numbered]
    return ["README.md"] + numbered + rest


def page_name(md):
    return "index.html" if md == "README.md" else md[:-3] + ".html"


def title_of(text):
    m = re.search(r"^# (.+)$", text, flags=re.M)
    return m.group(1).strip() if m else "Course"


def strip_front_matter(text):
    if text.startswith("---\n"):
        end = text.find("\n---\n", 4)
        if end > 0:
            return text[end + 5:]
    return text


def fix_link(url, course_dir, slugs):
    """a link as written in docs/<course>/X.md -> the link from courses/<slug>/X.html"""
    if re.match(r"[a-z]+:", url) or url.startswith(("#", "//")):
        return url
    path, _, frag = url.partition("#")
    frag = "#" + frag if frag else ""
    if not path:
        return url
    repo_path = posixpath.normpath(posixpath.join("docs", course_dir, path))
    top = repo_path.split("/")
    # another page of a course we build
    rest = "/".join(top[2:])
    local = rest in ("", "README.md") or rest.endswith(".md") or rest.startswith(("figures/", "audio/"))
    if len(top) >= 2 and top[0] == "docs" and top[1] in slugs and local:
        if rest == "" or rest == "README.md":
            rest = "index.html"
        elif rest.endswith(".md"):
            rest = rest[:-3] + ".html"
        here = slugs[course_dir]
        there = slugs[top[1]]
        return (rest if here == there else "../%s/%s" % (there, rest)) + frag
    # anything else in the repository: on GitHub
    kind = "tree" if path.endswith("/") or os.path.isdir(os.path.join(REPO, repo_path)) else "blob"
    return "%s/%s/main/%s%s" % (GITHUB, kind, repo_path, frag)


def render(text, course_dir, slugs):
    text = SITE_MARK.sub("", strip_front_matter(text))
    text = text.replace("<details>", '<details markdown="1">')
    body = markdown.markdown(text, extensions=["md_in_html", "tables", "fenced_code"])

    def sub(m):
        attr, url = m.group(1), html.unescape(m.group(2))
        return '%s="%s"' % (attr, html.escape(fix_link(url, course_dir, slugs), quote=True))

    body = HREF.sub(sub, body)
    # a link to a clip gets a player beside it
    def player(m):
        clip = re.search(r'<a href="(audio/[^"]+\.(?:flac|mp3|ogg|wav))"', m.group(0))
        if not clip:
            return m.group(0)
        tag = m.group(1)
        return m.group(0)[:-len("</%s>" % tag)] + '<audio controls preload="none" src="%s"></audio></%s>' % (clip.group(1), tag)

    body = re.sub(r"<(li|p)>.*?</\1>", player, body, flags=re.S)
    return body


PAGE = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{title} · {course} · BLOWFANG</title>
<meta name="description" content="{pitch}">
<meta name="theme-color" content="#04233a">
<link rel="icon" href="{up}img/favicon.png">
<link rel="stylesheet" href="{up}style.css">
</head>
<body class="course-body">
<nav class="course-nav">
  <a class="course-home" href="{up}index.html"><img src="{up}img/favicon.png" alt="" width="28" height="28"> BLOWFANG</a>
  <a href="{up}courses/index.html">Courses</a>
  <a class="course-name" href="index.html">{course}</a>
</nav>
<main class="course-main">
<details class="course-toc">
<summary>Contents</summary>
<ol>
{toc}
</ol>
</details>
<article class="course-page">
{body}
</article>
</main>
<footer class="course-foot">
  <p>A BLOWFANG course for high-school students and anyone curious. MIT, like the rest of BLOWFANG.
    <a href="{source}">This page's source</a> is Markdown in the repository.</p>
</footer>
</body>
</html>
"""


def build_course(out, slug, course_dir, pitch, slugs):
    src = os.path.join(REPO, "docs", course_dir)
    dst = os.path.join(out, "courses", slug)
    os.makedirs(dst, exist_ok=True)
    for sub in ("figures", "audio"):
        if os.path.isdir(os.path.join(src, sub)):
            shutil.copytree(os.path.join(src, sub), os.path.join(dst, sub), dirs_exist_ok=True)
    names = chapters(src)
    texts = {n: open(os.path.join(src, n), encoding="utf-8").read() for n in names}
    course = title_of(strip_front_matter(texts["README.md"]))
    toc = []
    for n in names:
        t = title_of(strip_front_matter(texts[n])) if n != "README.md" else "Introduction"
        toc.append('<li><a href="%s">%s</a></li>' % (page_name(n), html.escape(t)))
    for n in names:
        body = render(texts[n], course_dir, slugs)
        title = title_of(strip_front_matter(texts[n]))
        with open(os.path.join(dst, page_name(n)), "w", encoding="utf-8") as f:
            f.write(PAGE.format(
                title=html.escape(title),
                course=html.escape(course),
                pitch=html.escape(pitch),
                up="../../",
                toc="\n".join(toc).replace('href="%s"' % page_name(n), 'href="%s" aria-current="page"' % page_name(n)),
                body=body,
                source="%s/blob/main/docs/%s/%s" % (GITHUB, course_dir, n),
            ))
    return course, len(names)


INDEX = """<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Courses · BLOWFANG</title>
<meta name="description" content="High-school courses on how BLOWFANG and sotto work: SSB from an FM radio, television from a Bluetooth chip, signal detection, a voice codec and a tiny text-to-speech engine.">
<meta name="theme-color" content="#04233a">
<link rel="icon" href="../img/favicon.png">
<link rel="stylesheet" href="../style.css">
</head>
<body class="course-body">
<nav class="course-nav">
  <a class="course-home" href="../index.html"><img src="../img/favicon.png" alt="" width="28" height="28"> BLOWFANG</a>
  <a href="index.html" aria-current="page">Courses</a>
</nav>
<main class="course-main">
<section class="course-list">
  <h1>Courses</h1>
  <p>Every time this project learns something the hard way, we try to write it down so a high-school student
    could follow it: about 10th grade, a little algebra, no electronics needed. Each course is built from real
    bench runs, with figures drawn from the same code and a few <strong>Try it</strong> questions at the end of
    every chapter.</p>
  <ul class="course-cards">
{cards}
  </ul>
</section>
</main>
<footer class="course-foot">
  <p>MIT, like the rest of BLOWFANG. Found a mistake, or taught one of these? <a href="https://github.com/baitisj/blowfang/issues">Tell us</a>.</p>
</footer>
</body>
</html>
"""

CARD = """    <li class="course-card">
      <a href="{href}"><h2>{title}</h2></a>
      <p class="course-tag">{tag} · {count}</p>
      <p>{pitch}</p>
    </li>"""


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    out = argv[1]
    if os.path.exists(out):
        shutil.rmtree(out)
    shutil.copytree(SITE, out, ignore=shutil.ignore_patterns("_build", "README.md"))
    for name in WEB:                    # the browser installers, beside the site's pages
        shutil.copytree(os.path.join(REPO, "web", name), os.path.join(out, name),
                        ignore=shutil.ignore_patterns("README.md"))
    slugs = {c[1]: c[0] for c in COURSES}
    cards = []
    for slug, course_dir, radio, pitch in COURSES:
        title, n = build_course(out, slug, course_dir, pitch, slugs)
        cards.append(CARD.format(href="%s/index.html" % slug, title=html.escape(title), tag=radio,
                                 count="%d pages" % n, pitch=html.escape(pitch)))
        print("courses/%s: %d pages" % (slug, n))
    for title, href, tag, pitch in ELSEWHERE:
        cards.append(CARD.format(href=href, title=html.escape(title), tag=tag, count="on sotto's site",
                                 pitch=html.escape(pitch)))
    with open(os.path.join(out, "courses", "index.html"), "w", encoding="utf-8") as f:
        f.write(INDEX.format(cards="\n".join(cards)))


if __name__ == "__main__":
    main(sys.argv)
