#!/usr/bin/env python3
"""Wiistero release versions: <trystero-version><stage><N>[-p<K>], for example 0.27.0r5 or 0.27.0a3.

The grammar is the single source of truth for the CLI tooling and the workflows (cmake/WiisteroVersion.cmake implements the
same one). See docs/reference/versioning.md.

    wiistero_version.py parse 0.27.0r5            print the parsed fields as JSON
    wiistero_version.py compare 0.27.0a3 0.27.0r1 print -1, 0 or 1
    wiistero_version.py latest [--pre] <tags...>  newest stable (or any, with --pre) tag from the arguments or stdin
    wiistero_version.py semver 0.27.0r5           lossless SemVer form for npm/NuGet/UPM: 0.27.5
    wiistero_version.py check-tag <tag> [VERSION] fail unless the tag is v<contents of the VERSION file>
"""
import json
import re
import sys

GRAMMAR = re.compile(r"^v?(\d+)\.(\d+)\.(\d+)(a|b|rc|r)(\d+)(?:-p(\d+))?$")
STAGE_ORDER = {"a": 0, "b": 1, "rc": 2, "r": 3}
STAGE_NAME = {"a": "alpha", "b": "beta", "rc": "rc"}
MAX_COUNTER = 999  # the 0.27.<patch*1000+N> mapping is lossless only while N < 1000


class Version:
    def __init__(self, text):
        m = GRAMMAR.match(text.strip())
        if not m:
            raise ValueError(f"'{text}' is not <trystero-version><stage><N>[-p<K>] (for example 0.27.0r5)")
        self.major, self.minor, self.patch = int(m[1]), int(m[2]), int(m[3])
        self.stage, self.revision = m[4], int(m[5])
        self.platform_patch = int(m[6]) if m[6] else 0

    @property
    def protocol(self):
        return f"{self.major}.{self.minor}.{self.patch}"

    @property
    def stable(self):
        return self.stage == "r"

    def key(self):
        return (self.major, self.minor, self.patch, STAGE_ORDER[self.stage], self.revision, self.platform_patch)

    def __str__(self):
        suffix = f"-p{self.platform_patch}" if self.platform_patch else ""
        return f"{self.protocol}{self.stage}{self.revision}{suffix}"

    def semver(self):
        if self.revision > MAX_COUNTER:
            raise ValueError("release counter above 999 cannot be mapped to SemVer losslessly")
        if self.stable:
            core = f"{self.major}.{self.minor}.{self.patch * 1000 + self.revision}"
            return f"{core}+p{self.platform_patch}" if self.platform_patch else core
        pre = f"{STAGE_NAME[self.stage]}.{self.revision}"
        if self.platform_patch:
            pre += f".p{self.platform_patch}"
        return f"{self.protocol}-{pre}"

    def as_dict(self):
        return {"version": str(self), "protocol": self.protocol, "stage": self.stage, "revision": self.revision,
                "platform_patch": self.platform_patch, "stable": self.stable, "semver": self.semver()}


def compare(a, b):
    ka, kb = Version(a).key(), Version(b).key()
    return (ka > kb) - (ka < kb)


def latest(tags, include_pre=False):
    """The newest tag that matches the grammar; pre-releases (a, b, rc) only when include_pre is set."""
    best = None
    for tag in tags:
        try:
            v = Version(tag)
        except ValueError:
            continue
        if not include_pre and not v.stable:
            continue
        if best is None or v.key() > best[0].key():
            best = (v, tag)
    return best[1] if best else None


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    cmd, args = argv[1], argv[2:]
    try:
        if cmd == "parse":
            print(json.dumps(Version(args[0]).as_dict(), indent=2))
        elif cmd == "compare":
            print(compare(args[0], args[1]))
        elif cmd == "latest":
            include_pre = "--pre" in args
            tags = [a for a in args if a != "--pre"] or sys.stdin.read().split()
            tag = latest(tags, include_pre)
            if not tag:
                print("no matching tag", file=sys.stderr)
                return 1
            print(tag)
        elif cmd == "semver":
            print(Version(args[0]).semver())
        elif cmd == "check-tag":
            path = args[1] if len(args) > 1 else "VERSION"
            with open(path, encoding="utf-8") as f:
                file_version = Version(f.read())
            tag_version = Version(args[0])
            if tag_version.key() != file_version.key():
                print(f"tag {args[0]} does not match {path} ({file_version})", file=sys.stderr)
                return 1
        else:
            print(__doc__)
            return 2
    except (ValueError, IndexError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
