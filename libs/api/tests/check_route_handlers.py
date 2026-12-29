#!/usr/bin/env python3
"""Trasy z docs/api/*.yaml maja obsluge w server/http/src/http.cpp albo `x-es-planned: true`, i odwrotnie.

Trasy sieciowe: `case api::RouteId::X`. Trasy panelu: `is(bhttp::verb::metoda, {"czesc", "*"})`.
Uzycie: check_route_handlers.py --source http.cpp --openapi openapi.yaml --admin admin-local.yaml | --selftest
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

METHODS = ("get", "post", "put", "patch", "delete")
# Kanaly zdarzen: tls_server.cpp i pipe.cpp, przed dyspozytorem.
ELSEWHERE = {"openEvents", "adminOpenEvents"}


def operations(text: str) -> dict[str, tuple[str, str, bool]]:
    """operationId -> (metoda, sciezka, planowana)."""
    out: dict[str, tuple[str, str, bool]] = {}
    path = method = op = ""
    for line in text.splitlines():
        if m := re.match(r"^  (/\S*):\s*$", line):
            path, method = m.group(1), ""
        elif m := re.match(r"^    (\w+):\s*$", line):
            method = m.group(1) if m.group(1) in METHODS else ""
        elif method and (m := re.match(r"^      operationId:\s*(\w+)", line)):
            op = m.group(1)
            out[op] = (method, path, False)
        elif method and re.match(r"^      x-es-planned:\s*true\s*$", line):
            out[op] = (method, path, True)
    return out


def matches(pattern: tuple[str, ...], path: tuple[str, ...]) -> bool:
    return len(pattern) == len(path) and all(p in ("*", s) for p, s in zip(pattern, path))


def problems(source: str, openapi: str, admin: str) -> list[str]:
    out: list[str] = []

    def judge(op: str, planned: bool, handled: bool) -> None:
        if op in ELSEWHERE:
            return
        if planned and handled:
            out.append(f"{op}: ma obsluge, a w dokumentacji jest planowana")
        elif not planned and not handled:
            out.append(f"{op}: brak obslugi i brak x-es-planned")

    cases = set(re.findall(r"case api::RouteId::(\w+)", source))
    for op, (_, _, planned) in operations(openapi).items():
        judge(op, planned, op in cases)

    handlers = {
        (verb.rstrip("_"), tuple(re.findall(r'"([^"]*)"', parts)))
        for verb, parts in re.findall(r"\bis\(bhttp::verb::(\w+),\s*\{([^}]*)\}\)", source)
    }
    routes = {
        op: (method, tuple("*" if s.startswith("{") else s for s in path.removeprefix("/admin/").split("/")), planned)
        for op, (method, path, planned) in operations(admin).items()
    }
    for op, (method, path, planned) in routes.items():
        judge(op, planned, any(v == method and matches(p, path) for v, p in handlers))
    for verb, pattern in sorted(handlers):
        if not any(m == verb and matches(pattern, p) for m, p, _ in routes.values()):
            out.append(f"{verb} /admin/{'/'.join(pattern)}: obslugiwana, brak w admin-local.yaml")
    return out


def selftest() -> None:
    src = 'case api::RouteId::a: is(bhttp::verb::delete_, {"x", "*"})'
    net = "  /a:\n    get:\n      operationId: a\n"
    adm = "  /admin/x/{id}:\n    delete:\n      operationId: dx\n"
    assert problems(src, net, adm) == []
    assert len(problems("", net, adm)) == 2
    assert len(problems(src, net, "")) == 1
    assert len(problems(src, net + "      x-es-planned: true\n", adm)) == 1
    assert problems(src, net + "  /b:\n    put:\n      operationId: b\n      x-es-planned: true\n", adm) == []


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("--source", "--openapi", "--admin"):
        ap.add_argument(name, type=Path)
    ap.add_argument("--selftest", action="store_true")
    args = ap.parse_args()
    if args.selftest:
        selftest()
        print("selftest OK")
        return 0
    if not (args.source and args.openapi and args.admin):
        ap.error("wymagane --source, --openapi i --admin (albo --selftest)")
    found = problems(*(p.read_text(encoding="utf-8") for p in (args.source, args.openapi, args.admin)))
    for p in found:
        print("  - " + p, file=sys.stderr)
    if not found:
        print("OK: kazda trasa ma obsluge albo jest oznaczona jako planowana")
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main())
