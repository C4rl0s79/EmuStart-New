#!/usr/bin/env python3
"""Lint QML: jeden przycisk i jeden rząd przycisków w kliencie i panelu.

1. Przycisk = `ActionButton` (moduł EmuStart). Ręczny przycisk — `Rectangle` z własną `MouseArea` i napisem
   czcionką przycisków (`Theme.displayFont`) — jest błędem.
2. Rząd przycisków = `ButtonRow` (zawija, nic nie jest ucinane). `Row`, który bezpośrednio zawiera `ActionButton`,
   jest błędem, chyba że linia przed nim ma komentarz „Wyjątek od `ButtonRow`” z powodem.

Skanuje `client/ui/qml` i `admin/ui/qml`. Wyjście: `plik:linia: reguła`, kod 1 przy naruszeniach.
`--selftest` sprawdza reguły na przykładach.
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

SCAN_DIRS = ("client/ui/qml", "admin/ui/qml")
OPEN = re.compile(r"(?<![\w.])(Rectangle|Row)\s*\{")
EXCEPTION = "Wyjątek od `ButtonRow`"


def block_end(source: str, brace: int) -> int:
    """Indeks `}` zamykającego blok otwarty w `brace` (pomija łańcuchy i komentarze `//`)."""
    depth = 0
    i = brace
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
                return i
        i += 1
    return len(source)


def children(body: str) -> list[tuple[str, str]]:
    """(typ, treść) obiektów potomnych pierwszego poziomu bloku."""
    out = []
    for m in re.finditer(r"(?<![\w.])([A-Z]\w*)\s*\{", body):
        before = body[: m.start()]
        if before.count("{") - before.count("}") != 0:
            continue
        end = block_end(body, m.end() - 1)
        out.append((m.group(1), body[m.end() : end]))
    return out


def violations(source: str) -> list[tuple[int, str]]:
    out = []
    for m in OPEN.finditer(source):
        end = block_end(source, m.end() - 1)
        kids = children(source[m.end() : end])
        line = source.count("\n", 0, m.start()) + 1
        if m.group(1) == "Row" and any(k == "Repeater" and "ActionButton" in b or k == "ActionButton" for k, b in kids):
            # Komentarz bezpośrednio nad `Row` (może mieć kilka linii).
            above = source[: source.rfind("\n", 0, m.start()) + 1].splitlines()
            comment = []
            while above and above[-1].strip().startswith("//"):
                comment.append(above.pop())
            if EXCEPTION not in "".join(comment):
                out.append((line, "rząd przycisków w Row zamiast ButtonRow"))
        if m.group(1) == "Rectangle":
            names = [k for k, _ in kids]
            if "MouseArea" in names and any(k == "Text" and "Theme.displayFont" in b for k, b in kids):
                out.append((line, "ręczny przycisk zamiast ActionButton"))
    return out


def run(root: Path) -> int:
    bad = []
    for d in SCAN_DIRS:
        for f in sorted((root / d).rglob("*.qml")):
            if f.name == "ActionButton.qml":  # sam przycisk
                continue
            for line, rule in violations(f.read_text(encoding="utf-8")):
                bad.append(f"{f.relative_to(root).as_posix()}:{line}: {rule}")
    if bad:
        print("Lint QML (przyciski):", len(bad))
        for b in bad:
            print("  -", b)
        return 1
    return 0


def selftest() -> int:
    cases = [
        ("Row { ActionButton { text: \"A\" } }", 1),
        ("ButtonRow { ActionButton { text: \"A\" } }", 0),
        ("Row { Repeater { model: 3; ActionButton { } } }", 1),
        ("// Wyjątek od `ButtonRow`: wiersz tabeli\nRow { ActionButton { } }", 0),
        ("// Wyjątek od `ButtonRow`: wiersz\n// tabeli, dwie linie\nRow { ActionButton { } }", 0),
        ("Rectangle { Text { font.family: Theme.displayFont } MouseArea { } }", 1),
        ("Rectangle { Text { font.family: Theme.bodyFont } MouseArea { } }", 0),  # pozycja listy, nie przycisk
        ("Row { Text { } Text { } }", 0),
    ]
    failed = [(src, want) for src, want in cases if len(violations(src)) != want]
    for src, want in failed:
        print("selftest: oczekiwano", want, "naruszeń:", src)
    return 1 if failed else 0


if __name__ == "__main__":
    if len(sys.argv) > 1 and sys.argv[1] == "--selftest":
        sys.exit(selftest())
    sys.exit(run(Path(sys.argv[1] if len(sys.argv) > 1 else ".")))
