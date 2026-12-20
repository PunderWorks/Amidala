#!/usr/bin/env python3
"""changelog.py: reads CHANGELOG.md, the source of every release's notes.

Each release is a level-2 heading with its version and date, newest first:

    ## [2.0.0](https://github.com/PunderWorks/Amidala/releases/tag/v2.0.0) - 2026-12-19

(the link is optional: `## 2.0.0 - 2026-12-19` works too). Everything up to the
next level-2 heading is that release's notes. Headings inside ``` code fences
don't count.

Every entry is a release: there's no `## Unreleased` section. Notes are written
in the PR that bumps include/version.h, so what's in the changelog is what
shipped (or what the bump PR is about to ship).

Commands:
    changelog.py check            CHANGELOG.md has a dated, non-empty entry for
                                  the version in include/version.h (CI runs this,
                                  so a version bump has to bring its entry)
    changelog.py notes [VERSION]  print a release's notes (default: version.h's)
    changelog.py notes --release  the same, plus the paragraph the GitHub release
                                  page carries about CI attaching the binaries

scripts/release_notes.py builds a release's notes into its firmware from here.
"""

import os
import re
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

_HEADING = re.compile(
    r"^##\s+\[?(?P<version>\d+\.\d+\.\d+)\]?(?:\([^)]*\))?"
    r"(?:\s+-\s+(?P<date>.+?))?\s*$",
    re.IGNORECASE,
)
_DATE = re.compile(r"^\d{4}-\d{2}-\d{2}$")
_UNRELEASED = re.compile(r"unreleased", re.IGNORECASE)

RELEASE_FOOTER = (
    "Prebuilt binaries for this release are attached automatically by CI shortly "
    "after this release is published — if they're not showing up below yet, give "
    "it a few minutes."
)


class Entry:
    def __init__(self, version, date, body, line):
        self.version = version  # "2.0.0"
        self.date = date        # "2026-12-19", or None
        self.body = body        # the notes, stripped
        self.line = line        # 1-based line of the heading

    def __repr__(self):
        return "Entry(%r, %r, line %d)" % (self.version, self.date, self.line)


def parse(text):
    """The entries in CHANGELOG.md text, in file order. Raises ValueError on a
    level-2 heading that isn't a version heading."""
    entries = []
    fence = False
    current = None
    body = []
    for n, line in enumerate(text.replace("\r\n", "\n").split("\n"), 1):
        if line.startswith("```"):
            fence = not fence
        if not fence and line.startswith("## "):
            m = _HEADING.match(line)
            if not m and _UNRELEASED.search(line):
                raise ValueError("line %d: no 'Unreleased' section: every entry is a "
                                 "release, written in the PR that bumps "
                                 "include/version.h" % n)
            if not m:
                raise ValueError("line %d: %r isn't a release heading "
                                 "(want '## [X.Y.Z](link) - YYYY-MM-DD')" % (n, line))
            if current:
                entries.append(Entry(current[0], current[1], "\n".join(body).strip(), current[2]))
            current = (m.group("version"), m.group("date"), n)
            body = []
        elif current:
            body.append(line)
    if current:
        entries.append(Entry(current[0], current[1], "\n".join(body).strip(), current[2]))
    return entries


def _key(version):
    return tuple(int(p) for p in version.split("."))


def find(entries, version):
    version = version.lstrip("vV")
    for e in entries:
        if e.version == version:
            return e
    return None


def notes(text, version):
    """A release's notes, or None when CHANGELOG.md has no entry for it."""
    e = find(parse(text), version)
    return e.body if e else None


def problems(text, version):
    """What's wrong with CHANGELOG.md for releasing `version`; empty when fine."""
    try:
        entries = parse(text)
    except ValueError as err:
        return [str(err)]
    found = []
    seen = set()
    for e in entries:
        if e.version in seen:
            found.append("line %d: %s appears twice" % (e.line, e.version))
        seen.add(e.version)
        if not e.date or not _DATE.match(e.date):
            found.append("line %d: %s needs a date as YYYY-MM-DD" % (e.line, e.version))
    for a, b in zip(entries, entries[1:]):
        if _key(a.version) <= _key(b.version):
            found.append("line %d: %s comes after %s, but entries go newest first"
                         % (b.line, b.version, a.version))
    e = find(entries, version)
    if e is None:
        found.append("no entry for %s, the version in include/version.h: add a "
                     "'## [%s](https://github.com/PunderWorks/Amidala/releases/tag/v%s)"
                     " - YYYY-MM-DD' section with its notes" % (version, version, version))
    elif not e.body:
        found.append("line %d: the %s entry has no notes" % (e.line, version))
    return found


def firmware_version(repo_root=REPO_ROOT):
    with open(os.path.join(repo_root, "include", "version.h"), encoding="utf-8") as f:
        text = f.read()
    parts = []
    for name in ("MAJOR", "MINOR", "PATCH"):
        m = re.search(r"#define\s+FIRMWARE_%s\s+(\d+)" % name, text)
        if not m:
            raise ValueError("FIRMWARE_%s not found in include/version.h" % name)
        parts.append(m.group(1))
    return ".".join(parts)


def read(repo_root=REPO_ROOT):
    with open(os.path.join(repo_root, "CHANGELOG.md"), encoding="utf-8") as f:
        return f.read()


def main(argv):
    if not argv or argv[0] not in ("check", "notes"):
        print(__doc__.strip(), file=sys.stderr)
        return 2
    text = read()
    if argv[0] == "check":
        version = firmware_version()
        found = problems(text, version)
        for p in found:
            print("CHANGELOG.md: " + p, file=sys.stderr)
        if not found:
            print("CHANGELOG.md has an entry for %s." % version)
        return 1 if found else 0
    args = [a for a in argv[1:] if a != "--release"]
    version = args[0] if args else firmware_version()
    body = notes(text, version)
    if body is None:
        print("CHANGELOG.md: no entry for %s" % version, file=sys.stderr)
        return 1
    if "--release" in argv:
        body += "\n\n" + RELEASE_FOOTER
    print(body)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
