#!/usr/bin/env python3
"""Lint QML: `Text` z tekstem z wiązania musi mieć `textFormat: Text.PlainText`.

Dane z serwera (tytuły, opisy, loginy, komunikaty) nie mogą być interpretowane jako rich text (znaczniki HTML,
linki, obrazy) — ETAPY wiersz 4, odpowiednik ochrony przed XSS w QML. Element `Text` z `text:` będącym stałym
łańcuchem w cudzysłowie albo bez `text:` jest dozwolony bez `textFormat`.

Skanuje `client/ui/qml` i `admin/ui/qml`. Wyjście: lista naruszeń `plik:linia`, kod 1 przy naruszeniach.
`--selftest` sprawdza samą regułę na przykładach.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

SCAN_DIRS = ("client/ui/qml", "admin/ui/qml")
TEXT_OPEN = re.compile(r"(?<![\w.])Text\s*\{")
CONST_TEXT = re.compile(r'^"(?:[^"\\]|\\.)*"\s*(//.*)?$')


def blocks(source: str):
    """(początek, treść) każdego bloku `Text { ... }` z dopasowaniem nawiasów, bez komentarzy i łańcuchów."""
    for m in TEXT_OPEN.finditer(source):
        depth = 0
        i = m.end() - 1
        in_str = False
        while i < len(source):
            c = source[i]
            if in_str:
                if c == "\\":
                    i += 1
                elif c == '"':
                    in_str = False
            elif c == '"':
                in_str = True
            elif c == "/" and source.startswith("//", i):
                nl = source.find("\n", i)
                i = len(source) if nl < 0 else nl
                continue
            elif c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    yield m.start(), source[m.end():i]
                    break
            i += 1


def own_properties(body: str):
    """Właściwości najwyższego poziomu bloku (bez zagnieżdżonych obiektów)."""
    depth = 0
    line = []
    out = []
    for c in body:
        if c == "{":
            depth += 1
        elif c == "}":
            depth -= 1
        elif depth == 0:
            if c in "\n;":
                out.append("".join(line).strip())
                line = []
                continue
            line.append(c)
    out.append("".join(line).strip())
    return [p for p in out if p]


def violation(body: str) -> bool:
    props = own_properties(body)
    text = next((p.split(":", 1)[1].strip() for p in props if re.match(r"^text\s*:", p)), None)
    if text is None or CONST_TEXT.match(text):
        return False
    return not any(re.match(r"^textFormat\s*:\s*Text\.PlainText\b", p) for p in props)


def check_text(source: str) -> list[int]:
    return [source.count("\n", 0, start) + 1 for start, body in blocks(source) if violation(body)]


def main(argv: list[str]) -> int:
    if "--selftest" in argv:
        cases = {
            'Text { text: model.title }': 1,
            'Text { text: model.title; textFormat: Text.PlainText }': 0,
            'Text { text: "STAŁY" }': 0,
            'Text { id: t }': 0,
            'Text {\n  text: a + b\n  Rectangle { textFormat: Text.PlainText }\n}': 1,
            'Text {\n  text: game.title\n  textFormat: Text.PlainText\n  Text { text: x }\n}': 1,
            'TextInput { text: x }': 0,
            'Item { property Text t: Text { text: "a" } }': 0,
        }
        bad = [src for src, n in cases.items() if len(check_text(src)) != n]
        for src in bad:
            print("selftest: zły wynik dla:", src)
        print("selftest OK" if not bad else "selftest FAIL")
        return 1 if bad else 0
    root = Path(argv[1]) if len(argv) > 1 else Path(".")
    problems = []
    files = 0
    for d in SCAN_DIRS:
        for f in sorted((root / d).rglob("*.qml")):
            files += 1
            src = f.read_text(encoding="utf-8")
            problems += [f"{f.relative_to(root).as_posix()}:{n}" for n in check_text(src)]
    if problems:
        print(f"Lint QML: {len(problems)} Text bez textFormat: Text.PlainText:")
        for p in problems:
            print("  -", p)
        return 1
    print(f"OK: {files} plik(ow) QML, kazdy Text z wiazaniem ma textFormat: Text.PlainText")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
