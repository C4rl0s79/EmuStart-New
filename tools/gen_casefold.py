#!/usr/bin/env python3
"""Generuje tabele składania wielkości liter Unicode dla es_common.

Użycie:
  python -I tools/gen_casefold.py full <wyjście>                       pełne (statusy C + F) → fold_name
  python -I tools/gen_casefold.py simple <CaseFolding.txt> <wyjście>   proste (statusy C + S) → fold_path

Pełne: źródłem jest str.casefold() interpretera Pythona (CaseFolding.txt bez statusu T); wersja Unicode trafia do
nagłówka. Służy do porównywania nazw gier (np. „ß” = „ss”).

Proste: źródłem jest oficjalny CaseFolding.txt (Python nie udostępnia statusu S; np. U+1E9E ma F „ss”, ale S „ß”).
Wersja pliku musi być równa wersji Unicode pełnej tabeli. Służy do ścieżek: jeden punkt kodowy na jeden, jak tablica
$UpCase NTFS.

Tabele są generowane raz i wersjonowane w repozytorium; zmiana wersji Unicode to świadoma zmiana (osobny commit).
"""
import re
import sys
import unicodedata

HEADER = "// Format: {punkt kodowy, {do 3 punktów docelowych, 0 = brak}}; posortowane rosnąco po pierwszym polu."


def write(path: str, title: str, rows: list[tuple[int, list[int]]]) -> None:
    lines = [title, HEADER]
    for cp, targets in rows:
        t = targets + [0] * (3 - len(targets))
        lines.append("{0x%X, {0x%X, 0x%X, 0x%X}}," % (cp, t[0], t[1], t[2]))
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print(f"zapisano {len(rows)} wpisów do {path}")


def full(out: str) -> None:
    rows = []
    for cp in range(0x110000):
        if 0xD800 <= cp <= 0xDFFF:
            continue
        ch = chr(cp)
        folded = ch.casefold()
        if folded != ch:
            targets = [ord(c) for c in folded]
            if len(targets) > 3:
                raise SystemExit(f"U+{cp:04X}: więcej niż 3 znaki docelowe")
            rows.append((cp, targets))
    write(out, "// Wygenerowane przez tools/gen_casefold.py full (Unicode %s). Nie edytować ręcznie."
          % unicodedata.unidata_version, rows)


def simple(source: str, out: str) -> None:
    with open(source, encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"CaseFolding-(\d+\.\d+\.\d+)\.txt", text)
    if not m:
        raise SystemExit("brak wersji w nagłówku CaseFolding.txt")
    if m.group(1) != unicodedata.unidata_version:
        raise SystemExit(f"CaseFolding.txt {m.group(1)} różny od Unicode Pythona {unicodedata.unidata_version}")
    mapping: dict[int, int] = {}
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        code, status, target, _ = [p.strip() for p in line.split(";")]
        if status in ("C", "S"):
            cp = int(code, 16)
            if cp in mapping:
                raise SystemExit(f"U+{cp:04X}: dwa wpisy C/S")
            mapping[cp] = int(target, 16)
    rows = [(cp, [mapping[cp]]) for cp in sorted(mapping)]
    write(out, "// Wygenerowane przez tools/gen_casefold.py simple z CaseFolding-%s.txt. Nie edytować ręcznie."
          % m.group(1), rows)


def main() -> int:
    if len(sys.argv) == 3 and sys.argv[1] == "full":
        full(sys.argv[2])
        return 0
    if len(sys.argv) == 4 and sys.argv[1] == "simple":
        simple(sys.argv[2], sys.argv[3])
        return 0
    print(__doc__)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
