#!/usr/bin/env python3
"""Generuje client/ui/data/gog_saves.json: gdzie gry GOG trzymają zapisy i ustawienia w Windows.

Użycie:
  python -I tools/gen_gog_saves.py --manifest <manifest.yaml> --out client/ui/data/gog_saves.json

Źródło: ludusavi-manifest (MIT, https://github.com/mtkennerly/ludusavi-manifest, gałąź `data`), dane z PCGamingWiki.
Wymaga PyYAML. Lista jest wersjonowana w repozytorium; odświeżenie to świadoma zmiana.
Wynik: {"<numer produktu>": [{"title", "saves": [ścieżka…], "config": [ścieżka…], "registry": true}, …]}.
"""
import argparse
import collections
import json
import os
import re

import yaml

PLACES = {"base", "root", "game", "home", "storeGameId", "storeUserId", "osUserName", "winAppData", "winLocalAppData",
          "winLocalAppDataLow", "winDocuments", "winPublic", "winProgramData"}


def applies(spec, os_names=("windows", "dos")):
    when = (spec or {}).get("when") or []
    return not when or any(w.get("os", "windows") in os_names and w.get("store", "gog") == "gog" for w in when)


def usable(path):
    parts = path.replace("\\", "/").split("/")
    # Folder z kodem gry: zapis z serwera podmieniałby jej moduły.
    return (not re.fullmatch(r"<base>/(system|bin|binaries)", path, re.I) and len(path) <= 300 and ".." not in parts and "." not in parts and path.startswith("<")
            and set(re.findall(r"<([^>]*)>", path)) <= PLACES)


def is_config(spec):
    return set((spec or {}).get("tags") or []) == {"config"}


def entry(title, game):
    out = {"title": title}
    for path, spec in sorted((game.get("files") or {}).items()):
        if applies(spec) and usable(path):
            out.setdefault("config" if is_config(spec) else "saves", []).append(path.replace("\\", "/"))
    if any(applies(s) and not is_config(s) for s in (game.get("registry") or {}).values()):
        out["registry"] = True
    return out


def build(manifest):
    first, extra = collections.defaultdict(list), collections.defaultdict(list)
    for title, game in manifest.items():
        if game.get("alias"):
            continue
        found = entry(title, game)
        if len(found) == 1:
            continue
        main = (game.get("gog") or {}).get("id")
        if main:
            first[str(main)].append(found)
        for i in (game.get("id") or {}).get("gogExtra") or []:
            if i != main:
                extra[str(i)].append(found)
    # Wpis z własnym numerem gry wygrywa z wpisem, który wymienia go tylko jako dodatkowy.
    return {i: first.get(i) or extra[i] for i in sorted(first.keys() | extra.keys(), key=int)}


def keep_old(games, old):
    """Skrót reguły jest nazwą folderu w paczce gracza: poprawiona w źródle zostaje obok starej."""
    for i, entries in old.items():
        for before in entries:
            now = next((e for e in games.setdefault(i, []) if e["title"] == before["title"]), None)
            if now is None:
                if not games[i]:
                    games[i].append(before)
                continue
            for kind in ("saves", "config"):
                paths = sorted({*now.get(kind, []), *filter(usable, before.get(kind, []))})
                if paths:
                    now[kind] = paths


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--out", required=True)
    a = ap.parse_args()
    with open(a.manifest, "rb") as f:
        manifest = yaml.load(f, Loader=getattr(yaml, "CSafeLoader", yaml.SafeLoader))
    if len(manifest) < 10_000:
        raise SystemExit(f"to nie jest pełny spis: {len(manifest)} gier")
    games = build(manifest)
    if os.path.exists(a.out):
        with open(a.out, encoding="utf-8") as f:
            keep_old(games, json.load(f))
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + ",\n".join(f"{json.dumps(i)}: {json.dumps(g, ensure_ascii=False, separators=(',', ':'))}"
                                   for i, g in games.items()) + "\n}\n")
    print(f"gier GOG: {len(games)}, z zapisami: {sum(any('saves' in e for e in g) for g in games.values())}, "
          f"kilka wpisów: {sum(len(g) > 1 for g in games.values())}")


if __name__ == "__main__":
    main()
