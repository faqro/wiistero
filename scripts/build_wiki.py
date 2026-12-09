#!/usr/bin/env python3
"""Builds a GitHub Wiki from the Markdown files in docs/.

A GitHub wiki is a flat repository of pages, so this script

  * flattens docs/<dir>/<name>.md into one page per file (docs/README.md becomes Home, <dir>/README.md becomes <Dir>),
  * rewrites the relative links between pages to wiki page links, and links to anything outside docs/ (source files,
    the license, examples) to the file on GitHub,
  * generates _Sidebar.md from the section structure of docs/README.md, and _Footer.md.

docs/wiki-names.json (optional) maps file name words to display words ({"ios": "iOS"}), because page names come from file names.

    python scripts/build_wiki.py --repo faqro/wiistero --branch main --out wiki-out
"""
import argparse
import json
import os
import re
import shutil
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DOCS = os.path.join(ROOT, "docs")

LINK_TARGET = re.compile(r"\]\(([^)\s]+)\)")
CODE_SPAN = re.compile(r"`+[^`]*`+")
MD_LINK = re.compile(r"\[([^\]]+)\]\(([^)\s]+)\)")
FENCE = re.compile(r"^\s*(```|~~~)")


def load_names():
    path = os.path.join(DOCS, "wiki-names.json")
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    return {}


def doc_files():
    found = []
    for base, dirs, names in os.walk(DOCS):
        dirs.sort()
        for n in sorted(names):
            if n.endswith(".md"):
                found.append(os.path.join(base, n))
    return found


def page_name(path, names):
    rel = os.path.relpath(path, DOCS).replace(os.sep, "/")
    parts = rel[:-3].split("/")
    if parts[-1] == "README":
        parts = parts[:-1]
    if not parts:
        return "Home"
    words = []
    for part in parts:
        for w in part.split("-"):
            words.append(names.get(w.lower(), w[:1].upper() + w[1:]))
    return "-".join(words)


def first_heading(path):
    with open(path, encoding="utf-8") as f:
        for line in f:
            m = re.match(r"^#\s+(.*?)\s*$", line)
            if m:
                return re.sub(r"[`*]", "", m.group(1))
    return os.path.basename(path)


def rewrite(text, src, pages, repo, branch):
    """Rewrites relative links in `text` (the content of `src`)."""

    def fix(target):
        if target.startswith(("http://", "https://", "mailto:", "#", "<")):
            return target
        file_part, hash_, anchor = target.partition("#")
        dest = os.path.normpath(os.path.join(os.path.dirname(src), file_part))
        if dest in pages:
            return pages[dest] + (hash_ + anchor if anchor else "")
        if os.path.exists(dest):
            rel = os.path.relpath(dest, ROOT).replace(os.sep, "/")
            if rel.startswith(".."):
                print(f"warning: {src}: link {target} leaves the repository", file=sys.stderr)
                return target
            kind = "tree" if os.path.isdir(dest) else "blob"
            return f"https://github.com/{repo}/{kind}/{branch}/{rel}" + (hash_ + anchor if anchor else "")
        print(f"warning: {os.path.relpath(src, ROOT)}: unresolved link {target}", file=sys.stderr)
        return target

    out = []
    in_fence = False
    for line in text.split("\n"):
        if FENCE.match(line):
            in_fence = not in_fence
            out.append(line)
            continue
        if in_fence:
            out.append(line)
            continue
        spans = []

        def mask(m):
            spans.append(m.group(0))
            return f"\x00{len(spans) - 1}\x00"

        masked = CODE_SPAN.sub(mask, line)
        masked = LINK_TARGET.sub(lambda m: "](" + fix(m.group(1)) + ")", masked)
        out.append(re.sub(r"\x00(\d+)\x00", lambda m: spans[int(m.group(1))], masked))
    return "\n".join(out)


def sidebar(pages, repo):
    """Sections and order come from docs/README.md; pages it does not link follow under 'More'."""
    index = os.path.join(DOCS, "README.md")
    lines = ["**[Home](Home)**", ""]
    listed = {os.path.join(DOCS, "README.md")}
    section = None
    entries = []

    def flush():
        if section and entries:
            lines.append(f"### {section}")
            lines.extend(entries)
            lines.append("")

    with open(index, encoding="utf-8") as f:
        text = f.read()
    for line in text.split("\n"):
        h = re.match(r"^##\s+(.*?)\s*$", line)
        if h:
            flush()
            section, entries = h.group(1), []
            continue
        for m in MD_LINK.finditer(line):
            label, target = m.group(1), m.group(2)
            if target.startswith(("http", "#")):
                continue
            dest = os.path.normpath(os.path.join(DOCS, target.partition("#")[0]))
            if dest in pages and dest not in listed:
                listed.add(dest)
                entries.append(f"* [{re.sub(r'[`*]', '', label)}]({pages[dest]})")
    flush()

    rest = [p for p in pages if p not in listed]
    if rest:
        lines.append("### More")
        for p in rest:
            lines.append(f"* [{first_heading(p)}]({pages[p]})")
        lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--repo", required=True, help="owner/name, used for links to files outside docs/")
    ap.add_argument("--branch", default="main")
    ap.add_argument("--out", required=True, help="directory to write the wiki pages into (created, existing pages left alone)")
    args = ap.parse_args()

    names = load_names()
    files = doc_files()
    pages = {os.path.normpath(p): page_name(p, names) for p in files}
    seen = {}
    for p, n in pages.items():
        if n.lower() in seen:
            print(f"error: {p} and {seen[n.lower()]} both map to wiki page {n}", file=sys.stderr)
            return 1
        seen[n.lower()] = p

    os.makedirs(args.out, exist_ok=True)
    for path, name in pages.items():
        with open(path, encoding="utf-8") as f:
            text = f.read()
        with open(os.path.join(args.out, name + ".md"), "w", encoding="utf-8", newline="\n") as f:
            f.write(rewrite(text, path, pages, args.repo, args.branch))

    with open(os.path.join(args.out, "_Sidebar.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(sidebar(pages, args.repo) + "\n")
    with open(os.path.join(args.out, "_Footer.md"), "w", encoding="utf-8", newline="\n") as f:
        f.write(
            f"This wiki is generated from the [`docs/`](https://github.com/{args.repo}/tree/{args.branch}/docs) folder of the repository. "
            f"To change a page, edit the file there: changes made in the wiki are overwritten.\n"
        )
    print(f"wrote {len(pages)} pages to {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
