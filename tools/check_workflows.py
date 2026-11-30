#!/usr/bin/env python3
"""Sprawdza pliki workflow GitHub Actions (THREAT-MODEL R2-05, T-80). Tylko stdlib, analiza tekstowa.

Reguly (fail-closed: wszystko, co nie pasuje dokladnie do dozwolonej postaci, jest bledem):
  1. na poziomie workflow jest `permissions:` z `contents: read` i bez zadnego `write`;
  2. nigdzie nie ma `: write`, `pull_request_target` ani `workflow_run`;
  3. kazdy wiersz z kluczem `uses` ma postac `uses: wlasciciel/akcja@<40 znakow hex>  # vX.Y.Z` (bez cudzyslowow i
     zapisu flow); akcje lokalne (`./`) sa dozwolone, `docker://` nie;
  4. brak odwolan do `secrets.` (workflow dziala bez sekretow; `GITHUB_TOKEN` jest domyslny i tylko do odczytu);
  5. `actions/cache` w trybie odczyt+zapis jest zabroniony; `actions/cache/save` tylko z `if:` zawierajacym
     dokladnie `github.event_name == 'push' && github.ref == 'refs/heads/main'` i bez `||`;
  6. kazdy `actions/checkout` ma `persist-credentials: false`.
Skanowane sa pliki `<katalog>/*.yml|yaml` oraz lokalne akcje `<katalog>/../actions/**/*.yml|yaml`.

Uzycie: check_workflows.py <katalog-workflows>   |   check_workflows.py --selftest
"""
from __future__ import annotations

import re
import sys
from pathlib import Path

USES_KEY_RE = re.compile(r"\buses\s*:")
USES_EXACT_RE = re.compile(
    r"^\s*(?:-\s+)?uses:\s+(?P<action>[A-Za-z0-9_.-]+/[A-Za-z0-9_./-]+)@(?P<sha>[0-9a-f]{40})"
    r"\s+#\s*(?P<ver>v\d+(?:\.\d+)*)\s*$"
)
USES_LOCAL_RE = re.compile(r"^\s*(?:-\s+)?uses:\s+\./[A-Za-z0-9_./-]*\s*(?:#.*)?$")
CACHE_IF = "github.event_name == 'push' && github.ref == 'refs/heads/main'"


def strip_comment(line: str) -> str:
    """Obcina komentarz YAML (`#` poprzedzony biala spacja, poza cudzyslowem); `#` w lancuchach zostaje."""
    quote = ""
    for i, ch in enumerate(line):
        if quote:
            if ch == quote:
                quote = ""
        elif ch in "\"'":
            quote = ch
        elif ch == "#" and (i == 0 or line[i - 1] in " \t"):
            return line[:i]
    return line


def step_block(lines: list[str], idx: int) -> list[str]:
    """Wiersze kroku zawierajacego wiersz `idx` (od `- ` na tym samym wcieciu do nastepnego kroku)."""
    start = idx
    while start > 0 and not re.match(r"^\s*- ", lines[start]):
        start -= 1
    indent = len(lines[start]) - len(lines[start].lstrip())
    end = start + 1
    while end < len(lines):
        ln = lines[end]
        if ln.strip() and (len(ln) - len(ln.lstrip())) <= indent:
            break
        end += 1
    return lines[start:end]


def check_text(name: str, text: str, is_action: bool = False) -> list[str]:
    errors: list[str] = []
    lines = text.splitlines()

    # 1. permissions na poziomie workflow (nie dotyczy akcji kompozytowych)
    if not is_action:
        top = None
        for i, ln in enumerate(lines):
            if re.match(r"^permissions:\s*$", ln):
                top = i
                break
        if top is None:
            errors.append(f"{name}: brak `permissions:` na poziomie workflow")
        else:
            body = []
            for ln in lines[top + 1 :]:
                if ln.strip() and not ln.startswith(" "):
                    break
                body.append(strip_comment(ln).strip())
            if "contents: read" not in body:
                errors.append(f"{name}: permissions na poziomie workflow musi zawierac `contents: read`")

    for i, ln in enumerate(lines, 1):
        code = strip_comment(ln)
        # 2. write / pull_request_target / workflow_run
        if re.search(r":\s*write\b", code):
            errors.append(f"{name}:{i}: uprawnienie write jest zabronione")
        if re.search(r"\bpull_request_target\b", code) or re.search(r"\bworkflow_run\b", code):
            errors.append(f"{name}:{i}: pull_request_target i workflow_run sa zabronione")
        # 4. sekrety
        if re.search(r"\bsecrets\.", code):
            errors.append(f"{name}:{i}: odwolanie do secrets (workflow ma dzialac bez sekretow)")

    # 3, 5, 6: uses (fail-closed), cache, persist-credentials
    for i, ln in enumerate(lines):
        n = i + 1
        if not USES_KEY_RE.search(strip_comment(ln)):
            continue
        if USES_LOCAL_RE.match(ln):
            continue
        m = USES_EXACT_RE.match(ln)
        if not m:
            errors.append(
                f"{name}:{n}: wiersz `uses` w niedozwolonej postaci (wymagane: `uses: wlasciciel/akcja@<40 hex>  "
                f"# vX.Y.Z`, bez cudzyslowow i zapisu flow): {ln.strip()}"
            )
            continue
        action = m.group("action")
        block = "\n".join(step_block(lines, i))
        if action == "actions/cache":
            errors.append(f"{name}:{n}: actions/cache (odczyt+zapis) zabronione; uzyj cache/restore i cache/save")
        if action == "actions/cache/save":
            m_if = re.search(r"^\s*if:\s*(.+)$", block, re.M)
            cond = m_if.group(1).strip() if m_if else ""
            inner = cond[3:-2].strip() if cond.startswith("${{") and cond.endswith("}}") else cond
            if CACHE_IF not in inner or "||" in inner:
                errors.append(f"{name}:{n}: zapis cache wymaga `if:` z `{CACHE_IF}` (bez `||`); jest: {cond!r}")
        if action == "actions/checkout" and not re.search(r"^\s*persist-credentials:\s*false\s*$", block, re.M):
            errors.append(f"{name}:{n}: actions/checkout bez `persist-credentials: false`")
    return errors


def run(directory: Path) -> int:
    files = sorted(list(directory.glob("*.yml")) + list(directory.glob("*.yaml")))
    actions_dir = directory.parent / "actions"
    action_files = (
        sorted(list(actions_dir.rglob("*.yml")) + list(actions_dir.rglob("*.yaml"))) if actions_dir.is_dir() else []
    )
    if not files:
        print(f"BLAD: brak plikow workflow w {directory}", file=sys.stderr)
        return 2
    errors: list[str] = []
    for f in files:
        errors += check_text(f.name, f.read_text(encoding="utf-8"))
    for f in action_files:
        errors += check_text(f"actions/{f.relative_to(actions_dir).as_posix()}", f.read_text(encoding="utf-8"), True)
    if errors:
        print(f"Problemy w workflow ({len(errors)}):", file=sys.stderr)
        for e in errors:
            print("  - " + e, file=sys.stderr)
        return 1
    print(f"OK: {len(files)} workflow i {len(action_files)} akcji lokalnych zgodnych z regulami R2-05")
    return 0


SHA_A = "3d3c42e5aac5ba805825da76410c181273ba90b1"

GOOD = f"""\
name: x
on:
  pull_request:
permissions:
  contents: read
jobs:
  a:
    runs-on: ubuntu-latest
    steps:
      - uses: actions/checkout@{SHA_A}  # v7.0.1
        with:
          persist-credentials: false
      - name: save
        if: ${{{{ !cancelled() && github.event_name == 'push' && github.ref == 'refs/heads/main' }}}}
        uses: actions/cache/save@55cc8345863c7cc4c66a329aec7e433d2d1c52a9  # v6.1.0
        with:
          path: x
      - run: echo "a # b"
"""


def selftest() -> int:
    assert check_text("good", GOOD) == [], check_text("good", GOOD)
    cond_line = "        if: ${{ !cancelled() && github.event_name == 'push' && github.ref == 'refs/heads/main' }}\n"
    assert cond_line in GOOD
    cases = {
        "brak permissions": GOOD.replace("permissions:\n  contents: read\n", ""),
        "write": GOOD.replace("contents: read", "contents: write"),
        "tag zamiast SHA": GOOD.replace(SHA_A, "v4"),
        "krotki SHA": GOOD.replace(SHA_A, SHA_A[:12]),
        "wielkie litery w SHA": GOOD.replace(SHA_A, SHA_A.upper()),
        "brak komentarza": GOOD.replace("  # v7.0.1", ""),
        "komentarz bez wersji": GOOD.replace("# v7.0.1", "# najnowsza"),
        "uses w cudzyslowie": GOOD.replace(f"uses: actions/checkout@{SHA_A}", f"uses: 'actions/checkout@{SHA_A}'"),
        "uses we flow": GOOD.replace(
            f"- uses: actions/checkout@{SHA_A}  # v7.0.1\n        with:\n          persist-credentials: false",
            f"- {{uses: actions/checkout@{SHA_A}, with: {{persist-credentials: false}}}}",
        ),
        "docker": GOOD.replace(f"actions/checkout@{SHA_A}", "docker://alpine:3"),
        "pull_request_target": GOOD.replace("pull_request:", "pull_request_target:"),
        "workflow_run": GOOD.replace("pull_request:", "workflow_run:"),
        "sekret": GOOD + "      - run: echo ${{ secrets.TOKEN }}\n",
        "sekret po # w lancuchu": GOOD + '      - run: echo "# ${{ secrets.TOKEN }}"\n',
        "cache rw": GOOD.replace("actions/cache/save@", "actions/cache@"),
        "zapis cache bez warunku": GOOD.replace(cond_line, ""),
        "zapis cache na innej galezi": GOOD.replace("refs/heads/main", "refs/heads/dev"),
        "zapis cache z ||": GOOD.replace("&& github.ref", "|| github.ref"),
        "zapis cache sam ref": GOOD.replace("github.event_name == 'push' && ", ""),
        "brak persist-credentials": GOOD.replace("        with:\n          persist-credentials: false\n", ""),
        "persist-credentials true": GOOD.replace("persist-credentials: false", "persist-credentials: true"),
    }
    for label, text in cases.items():
        assert check_text("bad", text), f"regula nie wykryla: {label}"
    # `#` w lancuchu nie obcina wiersza; komentarz po spacji i `#` jest ignorowany.
    got = strip_comment('run: echo "a # b" # komentarz')
    assert got == 'run: echo "a # b" ', got
    # Akcje lokalne sa dozwolone; akcja kompozytowa nie wymaga permissions, ale wymaga przypiecia.
    assert check_text("a.yml", "runs:\n  steps:\n    - uses: ./.github/actions/x\n", True) == []
    assert check_text("a.yml", f"runs:\n  steps:\n    - uses: actions/setup-x@{SHA_A}\n", True)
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
