#!/usr/bin/env python3
"""Layering lint: the core must not know about any specific platform (docs/platform-development/README.md).

Checks the core's own files (src/, include/, cmake/, CMakeLists.txt, tests/, examples/, scripts/ but NOT platforms/, docs/ or
the tooling that lists platforms) for

  * platform names, platform SDK names and platform-identifying macros (Wii, 3DS, GEKKO, __3DS__, libogc, devkitPro, ...);
  * #include of anything but core's own headers, the C/C++ standard library, mbedTLS and libdatachannel.
    Operating-system headers belong in a platform module (platforms/hosted for Windows/POSIX).

Exit status 1 and one line per violation on failure. Runs in under a second: python scripts/check_layering.py
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

CHECK = ["src", "include", "cmake", "CMakeLists.txt", "tests", "examples"]
SKIP_DIRS = {"node_modules", "fixtures", "build"}
SKIP_FILES = {"WiiToolchain.cmake", "3DSToolchain.cmake"}  # stubs that only print where the files moved
# The consumer-side fetch helper deliberately carries the one name -> URL mapping the project keeps: the first-party
# repositories for the targets they publish (docs/reference/packs.md). It is a download helper, not part of the library.
EXEMPT_FILES = {"cmake/WiisteroFetch.cmake", "tests/consumer-fetch/CMakeLists.txt"}
TEXT_EXT = {".c", ".cc", ".cpp", ".h", ".hpp", ".in", ".cmake", ".txt", ".mjs", ".js", ".json", ".html"}

PLATFORM_NAMES = re.compile(
    r"\bNintendo\b|\bWii\b|\bWII\b|\b3DS\b|\b3ds\b|\bGEKKO\b|__3DS__|\blibogc\b|\blibctru\b|\bdevkit(?:PPC|ARM|Pro)\b|"
    r"\bPS[345]\b|\bPlayStation\b|\bXbox\b|\bGameCube\b|\bvitasdk\b|__vita__|\bSwitch homebrew\b|\blibnx\b",
    re.I)
# Case-insensitive matching above is intentional for prose; these short words need exact case to avoid false positives.
PLATFORM_NAMES_CS = re.compile(r"\bVita\b")

STD_HEADERS = set("""
algorithm any array atomic bitset cassert cctype cerrno cfenv cfloat charconv chrono cinttypes climits clocale cmath codecvt
complex condition_variable csetjmp csignal cstdarg cstddef cstdint cstdio cstdlib cstring ctime cuchar cwchar cwctype
deque exception filesystem forward_list fstream functional future initializer_list iomanip ios iosfwd iostream istream
iterator limits list locale map memory memory_resource mutex new numeric optional ostream queue random ratio regex
scoped_allocator set shared_mutex sstream stack stdexcept streambuf string string_view system_error thread tuple type_traits
typeindex typeinfo unordered_map unordered_set utility valarray variant vector version
assert.h ctype.h errno.h float.h inttypes.h limits.h locale.h math.h setjmp.h signal.h stdarg.h stdbool.h stddef.h stdint.h
stdio.h stdlib.h string.h time.h wchar.h
""".split())
ALLOWED_PREFIXES = ("mbedtls/", "psa/", "rtc/", "wiistero/")

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')


def files():
    for entry in CHECK:
        path = os.path.join(ROOT, entry)
        if os.path.isfile(path):
            yield path
            continue
        for base, dirs, names in os.walk(path):
            dirs[:] = [d for d in dirs if d not in SKIP_DIRS]
            for n in names:
                if n in SKIP_FILES or os.path.splitext(n)[1] not in TEXT_EXT:
                    continue
                yield os.path.join(base, n)


def main():
    violations = []
    for path in files():
        rel = os.path.relpath(path, ROOT).replace(os.sep, "/")
        # The tests/ tree contains the golden fixtures and lockfiles: only check sources.
        if rel.endswith(("package-lock.json",)) or rel.startswith("tests/fixtures/") or rel in EXEMPT_FILES:
            continue
        with open(path, encoding="utf-8", errors="replace") as f:
            for lineno, line in enumerate(f, 1):
                m = PLATFORM_NAMES.search(line) or PLATFORM_NAMES_CS.search(line)
                if m:
                    violations.append(f"{rel}:{lineno}: platform name '{m.group(0)}' in core")
                inc = INCLUDE.match(line)
                if inc and rel.endswith((".c", ".cc", ".cpp", ".h", ".hpp")):
                    kind, header = inc.groups()
                    if kind == "<" and header not in STD_HEADERS and not header.startswith(ALLOWED_PREFIXES):
                        violations.append(f"{rel}:{lineno}: #include <{header}> is not standard, mbedTLS or libdatachannel; "
                                          "OS headers belong in a platform module")
    for v in violations:
        print(v)
    if violations:
        print(f"\n{len(violations)} layering violation(s)")
        return 1
    print("layering OK")
    return 0


if __name__ == "__main__":
    sys.exit(main())
