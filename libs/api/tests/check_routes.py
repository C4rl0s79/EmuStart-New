#!/usr/bin/env python3
"""Zgodnosc tabeli tras z granicy: libs/api/include/es/api/routes.hpp == docs/api/openapi.yaml.

Tylko stdlib, bez parsera YAML (jak check_openapi_enums.py). Czyta:
  * routes.hpp: liste X-macro `#define ES_ROUTES(R)` z wpisami
    `R(operationId, metoda, "sciezka", auth, rola, siec, limit)`;
  * openapi.yaml: sekcje `paths:` (do `components:`): `  /sciezka:`, `    metoda:`, `      operationId:`,
    `      x-es-requires: {auth: .., role: .., network: ..}`, `      x-es-max-body: N` (domyslnie 0 dla get/delete, 65536 dla pozostalych).

Porownanie jest dokladne w obie strony: kazda operacja openapi ma wiersz w tabeli i odwrotnie (po operationId),
a metoda, sciezka, auth, rola, siec i limit tresci sa identyczne. Siec w API nie ma tras `/admin/*` (ADR 0019):
taka sciezka w openapi.yaml albo w tabeli jest bledem.

Uzycie:
  check_routes.py --header H --openapi Y
  check_routes.py --selftest
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

DEFAULT_MAX_BODY = 65536
DEFAULT_MAX_BODY_NO_CONTENT = 0  # get i delete: operacje bez tresci
NO_CONTENT_METHODS = ("get", "delete")
METHODS = ("get", "post", "put", "patch", "delete")
AUTH = ("none", "bearer")
BACKSLASH = chr(92)

# (operationId, metoda, sciezka, auth, rola, siec, limit)
Route = tuple[str, str, str, str, str, str, int]


class Failure(Exception):
    pass


# ------------------------------------------------------------------------------------------------ routes.hpp
def parse_header(text: str) -> dict[str, Route]:
    joined = re.sub(r"\\\r?\n", " ", text)
    joined = re.sub(r"//[^\n]*", "", joined)
    m = re.search(r"^[ \t]*#define[ \t]+ES_ROUTES\(R\)[ \t]*([^\n]*)$", joined, re.M)
    if not m:
        raise Failure("routes.hpp: brak makra ES_ROUTES(R)")
    body = m.group(1)
    routes: dict[str, Route] = {}
    pattern = re.compile(
        r'\bR\(\s*(\w+)\s*,\s*(\w+)\s*,\s*"([^"]*)"\s*,\s*(\w+)\s*,\s*(\w+)\s*,\s*(\w+)\s*,\s*(\d+)\s*\)'
    )
    for e in pattern.finditer(body):
        op, meth, path, auth, role, net, limit = e.groups()
        meth = "delete" if meth == "delete_" else meth
        role_name = {"any_role": "any", "admin": "admin"}.get(role)
        net_name = {"any_network": "any", "private_": "private"}.get(net)
        if role_name is None or net_name is None:
            raise Failure(f"routes.hpp: {op}: nieznana rola albo siec")
        if meth not in METHODS:
            raise Failure(f"routes.hpp: {op}: nieznana metoda {meth}")
        if auth not in AUTH:
            raise Failure(f"routes.hpp: {op}: nieznane auth {auth}")
        if op in routes:
            raise Failure(f"routes.hpp: operationId {op} dwa razy")
        routes[op] = (op, meth, path, auth, role_name, net_name, int(limit))
    leftover = pattern.sub("", body).strip()
    if leftover:
        raise Failure(f"routes.hpp: nierozpoznana tresc listy: {leftover[:60]!r}")
    if not routes:
        raise Failure("routes.hpp: pusta tabela tras")
    return routes


# ------------------------------------------------------------------------------------------------ openapi.yaml
def parse_openapi(text: str) -> dict[str, Route]:
    lines = text.splitlines()
    try:
        start = lines.index("paths:")
    except ValueError:
        raise Failure("openapi.yaml: brak sekcji paths:") from None
    end = next((i for i, l in enumerate(lines) if i > start and l.startswith("components:")), len(lines))
    routes: dict[str, Route] = {}
    state: dict = {"path": "", "cur": None}

    def close() -> None:
        cur = state["cur"]
        if cur is None:
            return
        state["cur"] = None
        for key in ("operationId", "requires"):
            if key not in cur:
                raise Failure(f"openapi.yaml: {cur['method']} {cur['path']}: brak {key}")
        req = cur["requires"]
        unknown = set(req) - {"auth", "role", "network"}
        if unknown:
            raise Failure(f"openapi.yaml: {cur['operationId']}: nieznane pola x-es-requires: {sorted(unknown)}")
        if req.get("auth") not in AUTH:
            raise Failure(f"openapi.yaml: {cur['operationId']}: x-es-requires.auth musi byc none|bearer")
        if req.get("role", "any") not in ("any", "admin") or req.get("network", "any") not in ("any", "private"):
            raise Failure(f"openapi.yaml: {cur['operationId']}: nieznana rola albo siec")
        if cur["operationId"] in routes:
            raise Failure(f"openapi.yaml: operationId {cur['operationId']} dwa razy")
        # Trasa bez wymogu logowania ma `security: []`; spojnosc z x-es-requires.auth.
        if (req["auth"] == "none") != cur["security_empty"]:
            raise Failure(f"openapi.yaml: {cur['operationId']}: `security: []` niezgodne z x-es-requires.auth")
        routes[cur["operationId"]] = (
            cur["operationId"],
            cur["method"],
            cur["path"],
            req["auth"],
            req.get("role", "any"),
            req.get("network", "any"),
            cur["max_body"],
        )

    for line in lines[start + 1 : end]:
        m = re.match(r"^  (/\S*):\s*$", line)
        if m:
            close()
            state["path"] = m.group(1)
            continue
        m = re.match(r"^    (\w+):\s*$", line)
        if m and state["path"]:
            close()
            if m.group(1) in METHODS:
                state["cur"] = {
                    "method": m.group(1),
                    "path": state["path"],
                    "max_body": DEFAULT_MAX_BODY_NO_CONTENT
                    if m.group(1) in NO_CONTENT_METHODS
                    else DEFAULT_MAX_BODY,
                    "security_empty": False,
                }
            continue
        cur = state["cur"]
        if cur is None:
            continue
        m = re.match(r"^      operationId:\s*(\w+)\s*$", line)
        if m:
            cur["operationId"] = m.group(1)
        m = re.match(r"^      x-es-max-body:\s*(\d+)\s*$", line)
        if m:
            cur["max_body"] = int(m.group(1))
        m = re.match(r"^      x-es-requires:\s*\{(.*)\}\s*$", line)
        if m:
            req: dict[str, str] = {}
            for part in m.group(1).split(","):
                k, _, v = part.partition(":")
                req[k.strip()] = v.strip()
            cur["requires"] = req
        if re.match(r"^      security:\s*\[\]\s*$", line):
            cur["security_empty"] = True
    close()
    if not routes:
        raise Failure("openapi.yaml: nie znaleziono zadnej operacji")
    return routes


# ------------------------------------------------------------------------------------------------ porownanie
def compare(header: dict[str, Route], openapi: dict[str, Route]) -> list[str]:
    problems: list[str] = []
    for op in sorted(set(openapi) - set(header)):
        problems.append(f"{op}: jest w openapi.yaml, brak w routes.hpp")
    for op in sorted(set(header) - set(openapi)):
        problems.append(f"{op}: jest w routes.hpp, brak w openapi.yaml")
    names = ("operationId", "metoda", "sciezka", "auth", "rola", "siec", "limit tresci")
    for op in sorted(set(header) & set(openapi)):
        for name, a, b in zip(names, header[op], openapi[op]):
            if a != b:
                problems.append(f"{op}: {name}: routes.hpp={a!r}, openapi.yaml={b!r}")
    for src, routes in (("routes.hpp", header), ("openapi.yaml", openapi)):
        seen: dict[str, str] = {}
        for op, route in routes.items():
            meth, path = route[1], route[2]
            if path == "/admin" or path.startswith("/admin/"):
                problems.append(f"{src}: {op}: trasa {path} (/admin/* nie istnieje w API sieciowym, ADR 0019)")
            key = f"{meth} {path}"
            if key in seen:
                problems.append(f"{src}: {key} dwa razy ({seen[key]}, {op})")
            seen[key] = op
    return problems


def run(header_path: Path, openapi_path: Path) -> int:
    try:
        header = parse_header(header_path.read_text(encoding="utf-8"))
        openapi = parse_openapi(openapi_path.read_text(encoding="utf-8"))
    except Failure as e:
        print(f"BLAD: {e}", file=sys.stderr)
        return 1
    problems = compare(header, openapi)
    if problems:
        print(f"Zgodnosc tras: {len(problems)} problem(ow):", file=sys.stderr)
        for p in problems:
            print("  - " + p, file=sys.stderr)
        return 1
    print(f"OK: {len(header)} tras zgodnych z openapi.yaml")
    return 0


# ------------------------------------------------------------------------------------------------ selftest
_HDR = (
    "#define ES_ROUTES(R) " + BACKSLASH + "\n"
    '    R(getInfo, get, "/info", none, any_role, any_network, 0) ' + BACKSLASH + "\n"
    '    R(dropDev, delete_, "/devices/{id}", bearer, admin, private_, 256)\n'
)
_YAML = """paths:
  /info:
    get:
      operationId: getInfo
      security: []
      x-es-requires: {auth: none}
  /devices/{id}:
    delete:
      operationId: dropDev
      x-es-requires: {auth: bearer, role: admin, network: private}
      x-es-max-body: 256
components:
  schemas: {}
"""


def selftest() -> int:
    failures: list[str] = []

    def expect(name: str, cond: bool) -> None:
        if not cond:
            failures.append(name)

    h, y = parse_header(_HDR), parse_openapi(_YAML)
    expect("zgodne wejscie bez problemow", compare(h, y) == [])
    expect("domyslny limit GET to 0", y["getInfo"][6] == 0)
    expect("delete_ -> delete", h["dropDev"][1] == "delete")

    def mutated(old: str, new: str) -> list[str]:
        assert old in _YAML
        return compare(h, parse_openapi(_YAML.replace(old, new)))

    expect("inny limit", any("limit tresci" in p for p in mutated("x-es-max-body: 256", "x-es-max-body: 257")))
    expect("inna sciezka", any("sciezka" in p for p in mutated("/devices/{id}:", "/devices/{x}:")))
    expect("inna siec", any("siec" in p for p in mutated("network: private", "network: any")))
    expect("inna rola", any("rola" in p for p in mutated("role: admin", "role: any")))
    expect("brak trasy w tabeli", any("brak w routes.hpp" in p for p in compare({"getInfo": h["getInfo"]}, y)))
    expect("nadmiarowa trasa", any("brak w openapi.yaml" in p for p in compare(h, {"getInfo": y["getInfo"]})))
    admin = _YAML.replace("/devices/{id}:", "/admin/users:")
    expect("trasa /admin/*", any("/admin/*" in p for p in compare(h, parse_openapi(admin))))
    try:
        parse_openapi(_YAML.replace("      security: []\n", ""))
        failures.append("security: [] niezgodne z auth: none nie jest bledem")
    except Failure:
        pass
    try:
        parse_header(_HDR.replace("any_role", "kazdy"))
        failures.append("nieznana rola w naglowku nie jest bledem")
    except Failure:
        pass
    if failures:
        print("selftest: NIEZALICZONE: " + "; ".join(failures), file=sys.stderr)
        return 1
    print("selftest OK")
    return 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--header", type=Path)
    ap.add_argument("--openapi", type=Path)
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        return selftest()
    if not args.header or not args.openapi:
        ap.error("wymagane --header i --openapi (albo --selftest)")
    return run(args.header, args.openapi)


if __name__ == "__main__":
    sys.exit(main())
