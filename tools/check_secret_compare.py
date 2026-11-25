#!/usr/bin/env python3
"""Lint R2-03: porownywanie sekretow tylko przez `es::crypto::ct_equal` (heurystyka tekstowa, stdlib).

Skanuje pliki .cpp/.hpp/.h w libs/, server/, client/, admin/ (bez katalogow `tests/`) i zglasza:
  * `memcmp(`, `std::memcmp`, `std::equal(`, `bcmp(` (poza wyjatkami);
  * `==` / `!=` na identyfikatorze zawierajacym token, secret, password, passwd lub hash_of_token.
Komentarze i literaly lancuchowe sa ignorowane. Porownania z nullptr/nullopt/liczba/stala Errc nie sa zglaszane,
a porownanie rozmiaru (`token.size() == n`) nie pasuje do wzorca, bo dlugosc nie jest tajna.

Wyjatki: lista ALLOW ponizej (plik -> powod). Nowy wyjatek wymaga uzasadnienia w tej liscie i przegladu.

Uzycie: check_secret_compare.py <korzen-repozytorium> | --selftest
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

SCAN_DIRS = ("libs", "server", "client", "admin")
EXTENSIONS = {".cpp", ".hpp", ".h"}
# Pliki, w ktorych memcmp/equal sa dozwolone (jedyna implementacja porownania w stalym czasie).
ALLOW = {
    "libs/crypto/src/ct.cpp": "implementacja ct_equal (CRYPTO_memcmp)",
}

SECRET_NAME = r"[A-Za-z_0-9]*(?:token|secret|password|passwd|hash_of_token)[A-Za-z_0-9]*"
RE_BANNED_CALL = re.compile(r"\b(?:std::)?(?:memcmp|bcmp)\s*\(|\bstd::equal\s*\(", re.I)
RE_LEFT = re.compile(rf"\b{SECRET_NAME}(?:\[[^\]]*\]|\.\w+(?!\s*\())?\s*[!=]=(?!=)\s*(?P<rhs>[^\s;)&|,]*)", re.I)
RE_RIGHT = re.compile(rf"(?P<lhs>[^\s(&|,]*)\s*[!=]=\s*{SECRET_NAME}\b(?!\s*[(\[])", re.I)
RE_HARMLESS = re.compile(r"^(?:nullptr|std::nullopt|nullopt|true|false|NULL|\d[\w.']*|Errc::\w+|'.*'|)$")


def strip_code(text: str) -> str:
    """Usuwa komentarze i zawartosc literalow, zachowujac numeracje wierszy."""
    out = []
    i, n = 0, len(text)
    while i < n:
        two = text[i : i + 2]
        c = text[i]
        if two == "//":
            while i < n and text[i] != "\n":
                i += 1
        elif two == "/*":
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append("\n" * text.count("\n", i, j))
            i = j
        elif c == '"':
            out.append('""')
            i += 1
            while i < n and text[i] != '"' and text[i] != "\n":
                i += 2 if text[i] == "\\" else 1
            i += 1
        elif c == "'":
            out.append("''")
            i += 1
            while i < n and text[i] != "'" and text[i] != "\n":
                i += 2 if text[i] == "\\" else 1
            i += 1
        else:
            out.append(c)
            i += 1
    return "".join(out)


def check_text(name: str, text: str) -> list[str]:
    problems = []
    for lineno, line in enumerate(strip_code(text).splitlines(), 1):
        if RE_BANNED_CALL.search(line):
            problems.append(f"{name}:{lineno}: memcmp/equal zabronione (uzyj es::crypto::ct_equal): {line.strip()}")
        for m in RE_LEFT.finditer(line):
            if not RE_HARMLESS.match(m.group("rhs")):
                problems.append(f"{name}:{lineno}: porownanie sekretu przez ==/!= (uzyj ct_equal): {line.strip()}")
        for m in RE_RIGHT.finditer(line):
            if not RE_HARMLESS.match(m.group("lhs")):
                problems.append(f"{name}:{lineno}: porownanie sekretu przez ==/!= (uzyj ct_equal): {line.strip()}")
    return problems


def run(root: Path) -> int:
    problems: list[str] = []
    files = 0
    for d in SCAN_DIRS:
        base = root / d
        if not base.is_dir():
            continue
        for p in sorted(base.rglob("*")):
            if p.suffix not in EXTENSIONS or "tests" in p.relative_to(root).parts:
                continue
            rel = p.relative_to(root).as_posix()
            if rel in ALLOW:
                continue
            files += 1
            problems += check_text(rel, p.read_text(encoding="utf-8"))
    stale = [k for k in ALLOW if not (root / k).exists()]
    problems += [f"ALLOW: nieistniejacy plik {k}" for k in stale]
    if problems:
        print(f"Lint R2-03: {len(problems)} problem(ow):", file=sys.stderr)
        for pr in problems:
            print("  - " + pr, file=sys.stderr)
        return 1
    print(f"OK: {files} plik(ow) bez porownan sekretow poza ct_equal")
    return 0


def selftest() -> int:
    bad = [
        "if (token == expected) {}",
        "return stored_token != other;",
        "if (a == password) {}",
        "bool x = (hash_of_token == h);",
        "if (std::memcmp(a, b, 4) == 0) {}",
        "memcmp(a, b, n);",
        "std::equal(a.begin(), a.end(), b.begin());",
        "if (client_secret[0] == c) {}",
        "if (req.token == other.token) {}",
    ]
    good = [
        "if (token.size() == 43) {}",
        "if (token == nullptr) {}",
        "if (!token.empty()) {}",
        "// if (token == other)",
        'auto s = "token == x";',
        "if (ct_equal(token, expected)) {}",
        "if (password_hash.size() != 32) {}",
        "if (secret_len == 0) {}",
        "const bool ok = a == b;",
    ]
    for line in bad:
        assert check_text("bad", line + "\n"), f"powinno byc zgloszone: {line}"
    for line in good:
        assert not check_text("good", line + "\n"), f"falszywy alarm: {line}: {check_text('good', line + chr(10))}"
    assert check_text("blk", "/* token == x\n */ int a;\n") == []
    print("selftest OK")
    return 0


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    if len(sys.argv) == 2 and sys.argv[1] == "--selftest":
        return selftest()
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    return run(Path(sys.argv[1]))


if __name__ == "__main__":
    sys.exit(main())
