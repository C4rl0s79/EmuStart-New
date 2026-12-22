#!/usr/bin/env python3
"""clang-tidy dla plików projektu z compile_commands.json (CI: zadanie „Windows MSVC clang-tidy”).

Na MSVC clang-tidy wpięty w build przez CMake (CXX_CLANG_TIDY) gubi /EHsc, więc uruchamiamy go osobno z `-p`.
Sprawdzane są tylko pliki źródłowe projektu (libs/, server/, admin/, client/), bez build/ i bez testów.
Tylko stdlib. Kod wyjścia 1, jeśli clang-tidy zgłosił cokolwiek dla któregokolwiek pliku.

Użycie: run_clang_tidy.py <katalog-build> [--clang-tidy ŚCIEŻKA] [-j N]
"""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SOURCE_DIRS = ("libs", "server", "admin", "client")
# Flagi MSVC, których sterownik clang-cl nie zna; bez tego clang-tidy zgłasza „argument unused during compilation”.
EXTRA_ARGS = ["--extra-arg=-Wno-unused-command-line-argument"]
# Tryb sterownika cl wymuszony jawnie: w CI (clang-tidy z PyPI) nie był rozpoznawany z nazwy kompilatora, przez co
# `-std:c++latest` było pomijane i kod analizowano jako C++14 („no type named 'string_view' in namespace 'std'”).
if os.name == "nt":
    EXTRA_ARGS.insert(0, "--extra-arg-before=--driver-mode=cl")
    # Nowszy CMake zapisuje dla C++23 na MSVC 19.4x+ flagę `/std:c++23preview`, której clang-cl nie zna: clang-tidy
    # wraca wtedy do C++14. Ostatnia flaga /std wygrywa, więc dokładamy standard rozumiany przez clang-cl.
    EXTRA_ARGS.append("--extra-arg=/std:c++latest")


def project_sources(build_dir: Path) -> list[Path]:
    db = json.loads((build_dir / "compile_commands.json").read_text(encoding="utf-8"))
    out: set[Path] = set()
    for entry in db:
        f = Path(entry["file"])
        if not f.is_absolute():
            f = Path(entry["directory"]) / f
        f = f.resolve()
        try:
            rel = f.relative_to(ROOT)
        except ValueError:
            continue
        parts = rel.parts
        if not parts or parts[0] not in SOURCE_DIRS or "tests" in parts:
            continue
        out.add(f)
    return sorted(out)


def run_one(exe: str, build_dir: Path, src: Path) -> tuple[Path, int, str]:
    cmd = [exe, "-p", str(build_dir), "--warnings-as-errors=*", "--quiet", *EXTRA_ARGS, str(src)]
    p = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return src, p.returncode, (p.stdout + p.stderr).strip()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("build_dir", type=Path)
    ap.add_argument("--clang-tidy", default=shutil.which("clang-tidy") or "clang-tidy")
    ap.add_argument("-j", type=int, default=min(4, os.cpu_count() or 1))
    args = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8")  # konsola runnera to cp1252: polska litera w uwadze kończyła skrypt

    db = json.loads((args.build_dir.resolve() / "compile_commands.json").read_text(encoding="utf-8"))
    stds = sorted({tok for e in db for tok in e.get("command", " ".join(e.get("arguments", []))).split()
                   if tok.lstrip("-/").startswith("std")})
    print(f"flagi standardu w compile_commands.json: {', '.join(stds) or '(brak)'}")
    sources = project_sources(args.build_dir.resolve())
    if not sources:
        print("run_clang_tidy: brak plików projektu w compile_commands.json", file=sys.stderr)
        return 1
    failed = 0
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.j) as pool:
        for src, rc, out in pool.map(lambda s: run_one(args.clang_tidy, args.build_dir, s), sources):
            rel = src.relative_to(ROOT).as_posix()
            if rc != 0:
                failed += 1
                print(f"FAIL {rel}\n{out}\n")
            else:
                print(f"ok   {rel}")
    print(f"clang-tidy: {len(sources)} plików, {failed} z uwagami")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
