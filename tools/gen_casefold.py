#!/usr/bin/env python3
"""Generuje libs/common/src/casefold_table.inc z pełnego case foldingu Unicode (statusy C + F).

Użycie: python -I tools/gen_casefold.py <ścieżka-wyjściowa>

Źródłem jest str.casefold() z interpretera Pythona (implementuje CaseFolding.txt bez statusu T). Wersja Unicode
trafia do nagłówka pliku. Tabela jest generowana raz i wersjonowana w repozytorium; zmiana wersji Unicode to
świadoma zmiana (osobny commit), bo zmienia wynik `fold` na obu systemach identycznie.
"""
import sys
import unicodedata


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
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
    lines = [
        "// Wygenerowane przez tools/gen_casefold.py (Unicode %s). Nie edytować ręcznie." % unicodedata.unidata_version,
        "// Format: {punkt kodowy, {do 3 punktów docelowych, 0 = brak}}; posortowane rosnąco po pierwszym polu.",
    ]
    for cp, targets in rows:
        t = targets + [0] * (3 - len(targets))
        lines.append("{0x%X, {0x%X, 0x%X, 0x%X}}," % (cp, t[0], t[1], t[2]))
    with open(sys.argv[1], "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print(f"zapisano {len(rows)} wpisów (Unicode {unicodedata.unidata_version})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
