#!/usr/bin/env python3
"""Generuje server/data/releases.json: tytuły, pod którymi ta sama gra wyszła w różnych krajach.

Użycie:
  python -I tools/gen_releases.py --dats <folder> [--dats <folder>] [--retool <clonelists.tgz>] [--wikidata <folder>] \
      --systems server/data/systems.json --out server/data/releases.json

Źródła: powiązania parent/clone z plików DAT No-Intro, dla płyt nazwy z Wikidanych (<system>.json: [[element, nazwa], …])
i jednorazowo listy Retool (BSD-3-Clause). Plik ma tylko klucze tytułów (`key`), bez nazw plików i sum. Lista jest wersjonowana w
repozytorium; odświeżenie to świadoma zmiana.
"""
import argparse
import collections
import html
import json
import os
import re
import tarfile

# Te wydania nie mogą połączyć dwóch gier.
SKIP = re.compile(r"\((?:[^)]*\b)?(beta|proto|prototype|demo|sample|pirate|unl|aftermarket|hack|program|kiosk|debug|promo|"
                  r"bootleg|homebrew|alt)\b[^)]*\)|\[(?:b|h|p|t|o|a)\d*\b|\[bios\]", re.I)
GAME = re.compile(r"<(?:game|machine)\b([^>]*)>")
MAX_TITLES = 16
MAX_FILE = 120 << 20
# Nazwy w DAT-ach i listach inne niż `libretro_db`.
NAMES = {
    "pcengine": ["NEC - PC Engine - TurboGrafx-16", "NEC - PC Engine CD & TurboGrafx CD"],
    "supergrafx": ["NEC - PC Engine SuperGrafx"],
    "segacd": ["Sega - Mega CD & Sega CD"],
    "3do": ["Panasonic - 3DO Interactive Multiplayer"],
    "ngp": ["SNK - NeoGeo Pocket"],
    "ngpc": ["SNK - NeoGeo Pocket Color"],
    "atari2600": ["Atari - Atari 2600"],
    "atari5200": ["Atari - Atari 5200"],
    "atari7800": ["Atari - Atari 7800"],
    "atarijaguar": ["Atari - Atari Jaguar"],
    "lynx": ["Atari - Atari Lynx"],
    "atari800": ["Atari - 8-bit Family"],
    "atarist": ["Atari - Atari ST"],
    "c64": ["Commodore - Commodore 64"],
    "pc88": ["NEC - PC-88"],
    "pc98": ["NEC - PC-98"],
}


def short(name: str) -> str:
    return re.sub(r"\s+", " ", re.split(r"\s*[(\[]", name, maxsplit=1)[0]).strip()


def key(title: str) -> str:
    """To samo co `launchbox_key` na serwerze (server/emu/src/launchbox.cpp); zmieniać razem."""
    t = re.sub(r"\s*[(\[][^)\]]*[)\]]", " ", title.lower())
    if m := re.fullmatch(r"(.*?),\s+(the|a|an)(?![a-z])(.*)", t):
        t = f"{m[2]} {m[1]} {m[3]}"
    t = re.sub(r"^\s*(the|an|a)\s+", "", t.replace("&", " and "))
    k = re.sub(r"[^a-z0-9]+", "", t)
    return "" if not t.isascii() and k.isdigit() else k


class Groups:
    def __init__(self) -> None:
        self.parent: dict[str, str] = {}

    def root(self, x: str) -> str:
        while self.parent.setdefault(x, x) != x:
            x = self.parent[x]
        return x

    def join(self, titles) -> None:
        first, *rest = titles
        for t in rest:
            self.parent[self.root(t)] = self.root(first)

    def all(self) -> list[list[str]]:
        out = collections.defaultdict(list)
        for x in list(self.parent):
            out[self.root(x)].append(x)
        return [sorted(v) for v in out.values() if len(v) > 1]


def read_dat(path: str) -> list[tuple[str, str]]:
    """Pary (rodzic, nazwa) bez wydań z SKIP; rodzic = nazwa, gdy gra stoi sama."""
    with open(path, encoding="utf-8", errors="replace") as f:
        attrs = GAME.findall(f.read())
    rows, ids = [], {}
    for a in attrs:
        get = {k: html.unescape(v) for k, v in re.findall(r'\b(id|name|cloneof(?:id)?)="([^"]*)"', a)}
        if "name" in get:
            if "id" in get:
                ids[get["id"]] = get["name"]
            rows.append(get)
    return [(ids.get(g.get("cloneofid"), g.get("cloneof") or g["name"]), g["name"]) for g in rows if not SKIP.search(g["name"])]


def main() -> None:
    p = argparse.ArgumentParser()
    p.add_argument("--dats", action="append", required=True)
    p.add_argument("--retool")
    p.add_argument("--wikidata")
    p.add_argument("--systems", required=True)
    p.add_argument("--out", required=True)
    a = p.parse_args()
    with open(a.systems, encoding="utf-8") as f:
        systems = [s for s in json.load(f)["systems"] if s["family"] != "arcade"]
    of_name = collections.defaultdict(list)
    for s in systems:
        for n in {s.get("libretro_db"), *NAMES.get(s["id"], [])} - {None}:
            of_name[n.lower()].append(s["id"])

    files = {}
    for root in a.dats:
        for d, _, names in os.walk(root):
            for n in names:
                if n.lower().endswith((".dat", ".xml")):
                    files.setdefault(n, os.path.join(d, n))
    titles = collections.defaultdict(dict)  # system → klucz → tytuł
    votes = collections.defaultdict(list)   # system → rodziny z DAT
    for n, path in sorted(files.items()):
        ids = of_name.get(re.split(r" \(| - Datfile", n, maxsplit=1)[0].lower(), [])
        if not ids or os.path.getsize(path) > MAX_FILE:
            continue
        families = collections.defaultdict(set)
        for parent, name in read_dat(path):
            if key(short(name)):
                for s in ids:
                    titles[s].setdefault(key(short(name)), short(name))
                families[parent].add(key(short(name)))
        for s in ids:
            votes[s] += [f for f in families.values() if len(f) > 1]

    lists = {}
    if a.retool:
        with tarfile.open(a.retool) as tar:
            for m in tar:
                if "/clonelists/" in m.name and m.name.endswith(").json") and m.size < 5 << 20:
                    name = m.name.rsplit("/", 1)[1].rsplit(" (", 1)[0].lower()
                    lists.setdefault(name, []).extend(json.load(tar.extractfile(m)).get("variants", []))

    out, stats = {}, {}
    for s in systems:
        sid, known = s["id"], titles[s["id"]]
        groups, count = Groups(), collections.Counter()
        for f in votes[sid]:
            groups.join(sorted(f))
        count["dat"] = sum(len(g) - 1 for g in groups.all())
        for n in {s.get("libretro_db"), *NAMES.get(sid, [])} - {None}:
            for v in lists.get(n.lower(), []) if s["kind"] != "cart" else []:
                f = {key(short(t["searchTerm"])) for t in v.get("titles", []) if t.get("nameType", "short") == "short"}
                if len(f & known.keys()) > 1:
                    groups.join(sorted(f & known.keys()))
        count["retool"] = sum(len(g) - 1 for g in groups.all()) - count["dat"]
        path = os.path.join(a.wikidata, sid + ".json") if a.wikidata else ""
        if s["kind"] != "cart" and os.path.isfile(path):
            with open(path, encoding="utf-8") as f:
                names = [(q, key(t)) for q, t in json.load(f)]
            owners = collections.defaultdict(set)
            for q, k in names:
                owners[k].add(q)
            same = collections.defaultdict(set)
            for q, k in names:
                if len(k) > 4 and len(owners[k]) == 1 and k in known:
                    same[q].add(k)
            # Pod jednym elementem bywają kolejne części: łączy się tylko ten sam zestaw liczb.
            for f in same.values():
                parts = collections.defaultdict(set)
                for k in f:
                    parts[tuple(sorted(re.findall(r"\d+|\b[ivx]+\b", known[k].lower())))].add(k)
                for part in parts.values():
                    if len(part) > 1:
                        groups.join(sorted(part))
        count["wikidata"] = sum(len(g) - 1 for g in groups.all()) - count["dat"] - count["retool"]
        every = groups.all()
        done = [g for g in every if len(g) <= MAX_TITLES]
        if done:
            out[sid] = sorted(done)
        stats[sid] = (len(known), dict(count), len(every) - len(done))
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write('{"systems": {\n')
        f.write(",\n".join('"%s": [\n%s\n]' % (s, ",\n".join(json.dumps(g) for g in v))
                           for s, v in sorted(out.items())))
        f.write("\n}}\n")
    for s, v in stats.items():
        print(s, *v)
    print("rodzin", sum(map(len, out.values())), "tytułów", sum(len(g) for v in out.values() for g in v))


if __name__ == "__main__":
    main()
