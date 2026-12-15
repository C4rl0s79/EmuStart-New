#!/usr/bin/env python3
"""Lint 5c-26: sciezka <-> tekst UTF-8 tylko przez `es::common::utf8_of` / `es::common::path_of` (stdlib).

Na Windows `path::string()` i reczne `u8string()` / `std::u8string(...)` to dwie drogi tej samej konwersji;
pierwsza uzywa strony kodowej ANSI (polskie znaki znieksztalcone, inne rzucaja wyjatek). Skanuje pliki
.cpp/.hpp/.h w libs/, server/, client/, admin/ (bez katalogow `tests/`) i zglasza:
  * `.string()` (konwersja sciezki przez strone kodowa ANSI);
  * `u8string()` i `std::u8string(` poza jedyna implementacja (ALLOW).
Nie wykrywa niejawnej konwersji `sciezka / std::string` — tu pomaga tylko `path_of` w przegladzie.

Uzycie: check_path_utf8.py <korzen-repozytorium> | --selftest
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_secret_compare import strip_code  # noqa: E402  (ta sama obsluga komentarzy i literalow)

SCAN_DIRS = ("libs", "server", "client", "admin")
EXTENSIONS = {".cpp", ".hpp", ".h"}
ALLOW = {
    "libs/common/src/path.cpp": "implementacja utf8_of / path_of",
    "libs/net/src/public_https.cpp": "plik dla Beast (`file_win32::open` przyjmuje UTF-8 jako char*)",
}
RE_STRING = re.compile(r"\.string\(\)")
RE_U8 = re.compile(r"\bu8string\(\)|\bstd::u8string\s*\(")


def check_text(name: str, text: str) -> list[str]:
    problems = []
    for lineno, line in enumerate(strip_code(text).splitlines(), 1):
        if RE_STRING.search(line):
            problems.append(f"{name}:{lineno}: path::string() — uzyj es::common::utf8_of: {line.strip()}")
        if RE_U8.search(line):
            problems.append(f"{name}:{lineno}: reczna konwersja UTF-8 — uzyj utf8_of/path_of: {line.strip()}")
    return problems


def run(root: Path) -> int:
    problems: list[str] = []
    files = 0
    for d in SCAN_DIRS:
        for p in sorted((root / d).rglob("*")):
            if p.suffix not in EXTENSIONS or "tests" in p.relative_to(root).parts:
                continue
            rel = p.relative_to(root).as_posix()
            if rel in ALLOW:
                continue
            files += 1
            problems += check_text(rel, p.read_text(encoding="utf-8"))
    problems += [f"ALLOW: nieistniejacy plik {k}" for k in ALLOW if not (root / k).exists()]
    if problems:
        print(f"Lint 5c-26: {len(problems)} problem(ow):", file=sys.stderr)
        for pr in problems:
            print("  - " + pr, file=sys.stderr)
        return 1
    print(f"OK: {files} plik(ow), sciezki <-> UTF-8 tylko przez utf8_of / path_of")
    return 0


def selftest() -> int:
    bad = [
        'return fail("x " + file.string());',
        "const auto n = it->path().filename().string();",
        "const std::u8string u = p.u8string();",
        "fs::path(std::u8string(s.begin(), s.end()));",
    ]
    good = [
        "const std::string n = common::utf8_of(p.filename());",
        "auto p = common::path_of(rel);",
        "// p.string() w komentarzu",
        'auto s = "x.string()";',
        "std::string s = os.str();",
    ]
    for line in bad:
        assert check_text("bad", line + "\n"), f"powinno byc zgloszone: {line}"
    for line in good:
        assert not check_text("good", line + "\n"), f"falszywy alarm: {line}"
    print("selftest OK")
    return 0


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    return run(Path(sys.argv[1]))


if __name__ == "__main__":
    sys.exit(main())
