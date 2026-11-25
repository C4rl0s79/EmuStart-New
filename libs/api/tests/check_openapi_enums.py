#!/usr/bin/env python3
"""Zgodność enumów z granicy: libs/api/include/es/api/enums.hpp == docs/api/openapi.yaml == docs/spec/enums.md.

Tylko stdlib, bez parsera YAML. Skrypt czyta wprost trzy znane formaty:
  * enums.hpp: listy X-macro `#define ES_XXX(X) ...` z wpisami `X(id)` albo `X(id, "nazwa")` i rejestr
    `#define ES_API_ENUMS(E, EW)` z wpisami `E(Typ, ES_XXX)` / `EW(Typ, ES_XXX)`;
  * openapi.yaml: `components:` -> `schemas:` -> `    Nazwa:` z wierszem `      enum: [a, b, c]` (styl przepływu, jak
    w pliku; schemat z `enum:` w innym stylu jest błędem, a nie cichym pominięciem);
  * enums.md: wiersze tabeli `| `Typ` ... | `a`, `b`, `c` | ... |`.

Porównanie jest dokładne i uwzględnia kolejność (kolejność = wartość, a dla masek bitów = numer bitu).
Nazwa na drodze (openapi) to id bez końcowego `_` albo jawna nazwa z `X(id, "nazwa")`; enums.md opisuje id
enumeratorów (np. `library_delta`; na drodze `library.delta`).

Użycie:
  check_openapi_enums.py --header H --openapi Y --enums-md M
  check_openapi_enums.py --selftest
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Enumy z enums.hpp, których nie ma jako osobny schemat w openapi.yaml (z powodem). Lista jest sprawdzana w
# obie strony: wpis, który jednak ma schemat, jest błędem (przeterminowany wyjątek).
NOT_IN_OPENAPI = {
    "UpdateCheckInterval": "ustawienie klienta, poza siecią (enums.md)",
    "UpdateApplyPolicy": "ustawienie klienta, poza siecią (enums.md)",
    "EventType": "nazwy ramek WS opisuje docs/api/events.md, w openapi tylko jako tekst",
}
# Schematy enum w openapi.yaml, których nie ma w enums.hpp (z powodem). Obecnie żadnych.
OPENAPI_ONLY: dict[str, str] = {}
# Wpisy tabeli enums.md, które nie są enumami nazw (z powodem).
NOT_IN_HEADER_MD: dict[str, str] = {}


class Failure(Exception):
    pass


# --------------------------------------------------------------------------------------------- enums.hpp
def parse_header(text: str) -> dict[str, list[tuple[str, str]]]:
    """Zwraca {Typ: [(id, nazwa_na_drodze), ...]} w kolejności z rejestru ES_API_ENUMS."""
    # Sklej kontynuacje wierszy (`\` na końcu) i usuń komentarze `//`.
    joined = re.sub(r"\\\r?\n", " ", text)
    joined = re.sub(r"//[^\n]*", "", joined)
    macros: dict[str, str] = {}
    for m in re.finditer(r"^[ \t]*#define[ \t]+(ES_[A-Z0-9_]+)\(([A-Za-z_, ]*)\)[ \t]*([^\n]*)$", joined, re.M):
        macros[m.group(1)] = m.group(3)
    if "ES_API_ENUMS" not in macros:
        raise Failure("enums.hpp: brak makra ES_API_ENUMS")

    result: dict[str, list[tuple[str, str]]] = {}
    for m in re.finditer(r"\b(EW?)\(\s*(\w+)\s*,\s*(ES_[A-Z0-9_]+)\s*\)", macros["ES_API_ENUMS"]):
        kind, typ, lst = m.groups()
        if typ in result:
            raise Failure(f"enums.hpp: typ {typ} w rejestrze dwa razy")
        if lst not in macros:
            raise Failure(f"enums.hpp: {typ}: brak makra {lst}")
        body = macros[lst]
        entries: list[tuple[str, str]] = []
        if kind == "E":
            for e in re.finditer(r"\bX\(\s*(\w+)\s*\)", body):
                ident = e.group(1)
                entries.append((ident, ident[:-1] if ident.endswith("_") else ident))
            stripped = re.sub(r"\bX\(\s*\w+\s*\)", "", body).strip()
        else:
            for e in re.finditer(r'\bX\(\s*(\w+)\s*,\s*"([^"]*)"\s*\)', body):
                entries.append((e.group(1), e.group(2)))
            stripped = re.sub(r'\bX\(\s*\w+\s*,\s*"[^"]*"\s*\)', "", body).strip()
        if stripped:
            raise Failure(f"enums.hpp: {typ}: nierozpoznana treść listy: {stripped[:60]!r}")
        if not entries:
            raise Failure(f"enums.hpp: {typ}: pusta lista")
        wires = [w for _, w in entries]
        if len(set(wires)) != len(wires):
            raise Failure(f"enums.hpp: {typ}: powtórzone nazwy na drodze")
        result[typ] = entries
    if len(result) < 50:
        raise Failure(f"enums.hpp: znaleziono tylko {len(result)} enumów (oczekiwano >= 50), zły format?")
    return result


# ------------------------------------------------------------------------------------------- openapi.yaml
def parse_openapi_enums(text: str) -> dict[str, list[str]]:
    """Zwraca {Schemat: [wartości]} dla schematów z `components/schemas` z `enum:` na poziomie schematu."""
    lines = text.splitlines()
    try:
        comp = next(i for i, ln in enumerate(lines) if ln.rstrip() == "components:")
        sch = next(i for i in range(comp + 1, len(lines)) if lines[i].rstrip() == "  schemas:")
    except StopIteration:
        raise Failure("openapi.yaml: brak sekcji components/schemas") from None
    result: dict[str, list[str]] = {}
    current: str | None = None
    for ln in lines[sch + 1 :]:
        if ln.strip() == "" or ln.lstrip().startswith("#"):
            continue
        if re.match(r"^  \S", ln) or re.match(r"^\S", ln):
            break  # koniec `schemas:`
        m = re.match(r"^    ([A-Za-z0-9_]+):\s*$", ln)
        if m:
            current = m.group(1)
            continue
        if current is None:
            continue
        if re.match(r"^      enum:", ln):
            m2 = re.match(r"^      enum:\s*\[(.*)\]\s*(#.*)?$", ln)
            if not m2:
                raise Failure(f"openapi.yaml: schemat {current}: enum w nieobsługiwanym stylu: {ln.strip()[:60]!r}")
            values = [v.strip().strip("'\"") for v in m2.group(1).split(",") if v.strip()]
            if current in result:
                raise Failure(f"openapi.yaml: schemat {current}: dwa wiersze enum")
            result[current] = values
    if not result:
        raise Failure("openapi.yaml: nie znaleziono żadnego enum w components/schemas")
    return result


# -------------------------------------------------------------------------------------------- enums.md
def parse_enums_md(text: str) -> dict[str, list[str]]:
    """Zwraca {Typ: [id, ...]} z tabeli enumów (pierwsza kolumna: `Typ`, druga: wartości w backtickach)."""
    result: dict[str, list[str]] = {}
    for ln in text.splitlines():
        m = re.match(r"^\|\s*`([A-Za-z0-9_]+)`[^|]*\|\s*((?:`[^`|]+`(?:,\s*)?)+)\s*\|", ln)
        if not m:
            continue
        typ = m.group(1)
        values = re.findall(r"`([^`|]+)`", m.group(2))
        if typ in result:
            raise Failure(f"enums.md: typ {typ} w tabeli dwa razy")
        result[typ] = values
    if len(result) < 50:
        raise Failure(f"enums.md: znaleziono tylko {len(result)} enumów (oczekiwano >= 50), zły format?")
    return result


# ----------------------------------------------------------------------------------------- porównanie
def diff_lists(a: list[str], b: list[str]) -> str:
    sa, sb = set(a), set(b)
    parts = []
    if sa - sb:
        parts.append("tylko po lewej: " + ", ".join(sorted(sa - sb)))
    if sb - sa:
        parts.append("tylko po prawej: " + ", ".join(sorted(sb - sa)))
    if not parts:
        parts.append("ta sama zawartość, inna kolejność")
    return "; ".join(parts)


def compare(
    header: dict[str, list[tuple[str, str]]],
    openapi: dict[str, list[str]],
    md: dict[str, list[str]],
) -> list[str]:
    errors: list[str] = []

    for typ, entries in header.items():
        wires = [w for _, w in entries]
        ids = [i[:-1] if i.endswith("_") else i for i, _ in entries]

        # enums.hpp <-> openapi.yaml (nazwy na drodze)
        if typ in openapi:
            if typ in NOT_IN_OPENAPI:
                errors.append(f"{typ}: jest w openapi.yaml, a figuruje w NOT_IN_OPENAPI (przeterminowany wyjątek)")
            if openapi[typ] != wires:
                errors.append(f"{typ}: enums.hpp != openapi.yaml ({diff_lists(wires, openapi[typ])})")
        elif typ not in NOT_IN_OPENAPI:
            errors.append(f"{typ}: brak schematu w openapi.yaml components/schemas (dodaj schemat albo wyjątek)")

        # enums.hpp <-> enums.md (identyfikatory)
        if typ in md:
            if md[typ] != ids:
                errors.append(f"{typ}: enums.hpp != enums.md ({diff_lists(ids, md[typ])})")
        elif typ not in NOT_IN_HEADER_MD:
            errors.append(f"{typ}: brak wiersza w tabeli docs/spec/enums.md")

    for typ in openapi:
        if typ not in header:
            if typ in OPENAPI_ONLY:
                continue
            errors.append(f"{typ}: schemat enum w openapi.yaml, którego nie ma w enums.hpp")
    for typ, why in OPENAPI_ONLY.items():
        if typ in header:
            errors.append(f"{typ}: jest w enums.hpp, a figuruje w OPENAPI_ONLY ({why}) - przeterminowany wyjątek")
    for typ in md:
        if typ not in header and typ not in NOT_IN_HEADER_MD:
            errors.append(f"{typ}: wiersz w enums.md, którego nie ma w enums.hpp")
    return errors


def run(header_path: Path, openapi_path: Path, md_path: Path) -> int:
    header = parse_header(header_path.read_text(encoding="utf-8"))
    openapi = parse_openapi_enums(openapi_path.read_text(encoding="utf-8"))
    md = parse_enums_md(md_path.read_text(encoding="utf-8"))
    errors = compare(header, openapi, md)
    if errors:
        print(f"NIEZGODNOŚĆ enumów ({len(errors)}):", file=sys.stderr)
        for e in errors:
            print("  - " + e, file=sys.stderr)
        return 1
    in_openapi = sum(1 for t in header if t in openapi)
    print(f"OK: {len(header)} enumów w enums.hpp, {in_openapi} zgodnych z openapi.yaml, {len(md)} z enums.md")
    return 0


# ---------------------------------------------------------------------------------------------- selftest
def selftest() -> int:
    """Sprawdza, że porównanie naprawdę wykrywa różnice (żeby test nie przechodził „na pusto”)."""
    hdr = {
        "Color": [("red", "red"), ("green", "green"), ("default_", "default")],
        "EventLike": [("a_b", "a.b")],
    }
    api = {"Color": ["red", "green", "default"]}
    md = {"Color": ["red", "green", "default"], "EventLike": ["a_b"]}
    saved = dict(NOT_IN_OPENAPI)
    NOT_IN_OPENAPI.clear()
    NOT_IN_OPENAPI["EventLike"] = "test"
    try:
        assert compare(hdr, api, md) == [], "zgodne dane muszą przejść"
        bad_value = {"Color": ["red", "green", "blue"]}
        assert any("Color" in e for e in compare(hdr, bad_value, md)), "inna wartość musi zostać wykryta"
        bad_order = {"Color": ["green", "red", "default"]}
        assert any("kolejność" in e for e in compare(hdr, bad_order, md)), "inna kolejność musi zostać wykryta"
        assert any("brak schematu" in e for e in compare(hdr, {}, md)), "brak schematu musi zostać wykryty"
        extra = dict(api, Extra=["x"])
        assert any("Extra" in e for e in compare(hdr, extra, md)), "dodatkowy schemat musi zostać wykryty"
        bad_md = {"Color": ["red", "green"], "EventLike": ["a_b"]}
        assert any("enums.md" in e for e in compare(hdr, api, bad_md)), "różnica w enums.md musi zostać wykryta"
        NOT_IN_OPENAPI["Color"] = "przeterminowany"
        assert any("przeterminowany" in e for e in compare(hdr, api, md)), "przeterminowany wyjątek musi zostać wykryty"
    finally:
        NOT_IN_OPENAPI.clear()
        NOT_IN_OPENAPI.update(saved)

    sample = (
        "#define ES_COLOR(X) \\\n    X(red) X(default_)\n"
        '#define ES_EV(X) X(a, "x.a") X(b, "x.b")\n'
        "#define ES_API_ENUMS(E, EW) \\\n    E(Color, ES_COLOR) \\\n    EW(Ev, ES_EV)\n"
    )
    try:
        parse_header(sample)
    except Failure as e:
        assert "oczekiwano >= 50" in str(e), e  # parser działa, ale próbka ma za mało enumów
    else:
        raise AssertionError("parser powinien odrzucić próbkę z za małą liczbą enumów")

    yaml_sample = "components:\n  schemas:\n    A:\n      type: string\n      enum: [x, y]\n    B:\n      enum:\n        - z\n"
    try:
        parse_openapi_enums(yaml_sample)
    except Failure as e:
        assert "nieobsługiwanym stylu" in str(e), e
    else:
        raise AssertionError("enum w stylu blokowym musi dać błąd, a nie zostać pominięty")
    print("selftest OK")
    return 0


def main() -> int:
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="replace")
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--header", type=Path)
    ap.add_argument("--openapi", type=Path)
    ap.add_argument("--enums-md", type=Path)
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    try:
        if args.selftest:
            return selftest()
        if not (args.header and args.openapi and args.enums_md):
            ap.error("wymagane --header, --openapi i --enums-md (albo --selftest)")
        return run(args.header, args.openapi, args.enums_md)
    except Failure as e:
        print(f"BŁĄD: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
