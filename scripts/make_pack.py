#!/usr/bin/env python3
"""Turns a staged pack (the output of the `wiistero_pack` CMake target) into release assets.

    python scripts/make_pack.py --stage build/pack/stage --target linux-x64-gnu --out dist \\
        --git https://github.com/faqro/wiistero --tag v0.27.0a4 --commit <sha> [--module platforms/hosted] \\
        [--toolchain "gcc 13.2"] [--variant lite] [--distribution public]

Writes, into --out (names derive from the version and target, see docs/reference/packs.md):

    wiistero-<ver>-<target>.tar.xz           (.zip for windows-* targets)  the pack
    wiistero-<ver>-<target>.pack.json        the manifest, also stored inside the archive as wiistero-pack.json
    wiistero-<ver>-<target>.sha256           "<sha256>  <archive name>"

The version is read from the staged cmake/wiistero-config.cmake, so a pack always describes the build that produced it.
"""
import argparse
import hashlib
import json
import os
import re
import sys
import tarfile
import zipfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from wiistero_version import Version  # noqa: E402

SPI_VERSION_RE = re.compile(r"#define WIISTERO_SPI_VERSION (\d+)")


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_config_values(stage):
    with open(os.path.join(stage, "cmake", "wiistero-config.cmake"), encoding="utf-8") as f:
        text = f.read()

    def value(name):
        m = re.search(r'set\(%s "([^"]*)"\)' % name, text)
        if not m:
            raise SystemExit(f"{stage}/cmake/wiistero-config.cmake: {name} not found (is this a staged pack?)")
        return m.group(1)

    libs = re.findall(r'^\s+"([^"]+\.(?:a|lib))"\s*$', text, re.M)
    sys_libs = re.search(r"INTERFACE \$\{_wiistero_libs\}([^)]*)\)", text)
    opts = re.search(r"target_link_options\(wiistero::wiistero INTERFACE ([^)]*)\)", text)
    defs = re.search(r"target_compile_definitions\(wiistero::wiistero INTERFACE ([^)]*)\)", text)
    quoted = lambda m: re.findall(r'"([^"]*)"', m.group(1)) if m else []
    return {
        "version": value("wiistero_VERSION_STRING"),
        "protocol": value("wiistero_PROTOCOL_VERSION"),
        "platform": value("wiistero_PLATFORM"),
        "libs": libs,
        "system_libs": sys_libs.group(1).split() if sys_libs else [],
        "ld_flags": quoted(opts),
        "defines": quoted(defs),
    }


def spi_version(stage):
    path = os.path.join(stage, "include", "wiistero", "version.hpp")
    with open(path, encoding="utf-8") as f:
        m = SPI_VERSION_RE.search(f.read())
    return int(m.group(1)) if m else 1


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--stage", required=True)
    p.add_argument("--target", required=True, help="target id, for example linux-x64-gnu or wii-ppc")
    p.add_argument("--out", required=True)
    p.add_argument("--git", required=True, help="git URL of the repository the pack was built from")
    p.add_argument("--tag", required=True)
    p.add_argument("--commit", required=True)
    p.add_argument("--module", default="", help="path of the platform module inside the repository")
    p.add_argument("--core-version", default="", help="core release the pack was built against (default: the pack's)")
    p.add_argument("--toolchain", default="")
    p.add_argument("--variant", default="")
    p.add_argument("--profile", default="lite")
    p.add_argument("--distribution", default="public", choices=["public", "restricted"])
    p.add_argument("--dependency", action="append", default=[], metavar="NAME=VERSION")
    p.add_argument("--workflow", default=".github/workflows/release.yml")
    args = p.parse_args()

    cfg = read_config_values(args.stage)
    version = Version(cfg["version"])
    base = f"wiistero-{version}-{args.target}" + (f"+{args.variant}" if args.variant else "")
    zip_pack = args.target.startswith("windows-")
    archive_name = base + (".zip" if zip_pack else ".tar.xz")
    os.makedirs(args.out, exist_ok=True)

    files = {}
    for root, _, names in os.walk(args.stage):
        for name in sorted(names):
            if name == "wiistero-pack.json":
                continue
            full = os.path.join(root, name)
            files[os.path.relpath(full, args.stage).replace(os.sep, "/")] = "sha256:" + sha256_file(full)

    repo = re.sub(r"^https://github\.com/", "", re.sub(r"\.git$", "", args.git))
    manifest = {
        "name": "wiistero",
        "version": str(version),
        "platform_patch": version.platform_patch,
        "target": args.target,
        "variant": args.variant,
        "core_version": args.core_version or str(version),
        "source": {"git": args.git, "tag": args.tag, "commit": args.commit, "module": args.module},
        "archive": {"name": archive_name, "sha256": ""},
        "spi_version": spi_version(args.stage),
        "protocol": "trystero-" + ".".join(cfg["protocol"].split(".")[:2]),
        "platform": cfg["platform"],
        "profile": args.profile,
        "features": ["nostr", "mqtt", "actions", "request-actions"],
        "distribution": args.distribution,
        "toolchain": {"compiler": args.toolchain},
        "dependencies": [dict(zip(("name", "version"), d.split("=", 1))) for d in args.dependency],
        "link": {
            "include_dirs": ["include"],
            "libs": ["lib/" + n for n in cfg["libs"]],
            "system_libs": cfg["system_libs"],
            "ld_flags": cfg["ld_flags"],
            "defines": cfg["defines"],
        },
        "files": files,
        "provenance": {"repo": repo, "workflow": args.workflow, "commit": args.commit},
    }

    manifest_path = os.path.join(args.stage, "wiistero-pack.json")
    archive_path = os.path.join(args.out, archive_name)

    def write_archive():
        with open(manifest_path, "w", encoding="utf-8") as f:
            json.dump(manifest, f, indent=2)
            f.write("\n")
        entries = sorted(os.path.join(r, n) for r, _, ns in os.walk(args.stage) for n in ns)
        if zip_pack:
            with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as z:
                for full in entries:
                    z.write(full, os.path.relpath(full, args.stage).replace(os.sep, "/"))
        else:
            with tarfile.open(archive_path, "w:xz") as t:
                for full in entries:
                    info = t.gettarinfo(full, os.path.relpath(full, args.stage).replace(os.sep, "/"))
                    info.uid = info.gid = 0
                    info.uname = info.gname = ""
                    with open(full, "rb") as fh:
                        t.addfile(info, fh)

    # The archive holds wiistero-pack.json, which does not (and cannot) contain the archive's own hash.
    write_archive()
    manifest["archive"]["sha256"] = sha256_file(archive_path)
    standalone = os.path.join(args.out, base + ".pack.json")
    with open(standalone, "w", encoding="utf-8") as f:
        json.dump(manifest, f, indent=2)
        f.write("\n")
    with open(os.path.join(args.out, base + ".sha256"), "w", encoding="utf-8") as f:
        f.write(f"{manifest['archive']['sha256']}  {archive_name}\n")
    print(archive_path)
    print(standalone)


if __name__ == "__main__":
    main()
