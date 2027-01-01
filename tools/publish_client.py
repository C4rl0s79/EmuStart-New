#!/usr/bin/env python3
"""Wydanie klienta na serwer EmuStart (8-1, ADR 0015).

    python tools/publish_client.py keygen <plik klucza>
        nowy klucz prywatny (hex) do pliku poza repozytorium; wypisuje klucz publiczny do kReleaseKey

    python tools/publish_client.py pack --build <katalog budowania> --key <plik klucza> --out <katalog>
        składa klienta (`cmake --install`), pakuje do ZIP-a i podpisuje opis

    python tools/publish_client.py publish --out <katalog z pack> --server <dane serwera>
        kopiuje ZIP, a na końcu opis do <dane serwera>/clients; tylko dla serwera bez internetu

    python tools/publish_client.py release --out <katalog z pack>
        wydanie na GitHubie; każdy serwer pobiera je sam (zadanie `client_release_check`)

Numer wersji to numer z budowania: `cmake -DES_BUILD_NUMBER=$(git rev-list --count HEAD)`.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
import zipfile
from pathlib import Path

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

PLATFORM = "windows"
SERVER_META = "serwer.json"  # tak nazywa go `check_server_release`
ROOT = Path(__file__).resolve().parent.parent
KEY_SOURCE = ROOT / "libs/manifest/include/es/manifest/client_release.hpp"
REPO_SOURCE = ROOT / "server/emu/include/es/srv/emu/client_release_check.hpp"


def public_key() -> bytes:
    """Klucz wkompilowany w klienta: podpis innym kluczem byłby odrzucony dopiero u gracza."""
    m = re.search(r'kReleaseKey\s*=\s*"([0-9a-f]{64})"', KEY_SOURCE.read_text(encoding="utf-8"))
    if not m:
        sys.exit(f"brak kReleaseKey w {KEY_SOURCE}")
    return bytes.fromhex(m[1])


def git(*args: str) -> str:
    return subprocess.run(["git", "-C", str(ROOT), *args], check=True, capture_output=True, text=True).stdout.strip()


def server_min(version: str) -> str:
    """Najstarszy serwer z tym samym kontraktem: numer commita, który ostatnio zmienił `libs/api`."""
    last = git("log", "-1", "--first-parent", "--format=%H", "--", "libs/api/include", "libs/api/src")
    return f"{version.rsplit('.', 1)[0]}.{git('rev-list', '--count', last)}"


def sha256(path: Path) -> str:
    with path.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


def keygen(path: Path) -> None:
    if path.resolve().is_relative_to(ROOT):
        sys.exit("klucz prywatny musi leżeć poza repozytorium")
    if path.exists():
        sys.exit(f"{path} już istnieje, nie nadpisuję klucza")
    key = Ed25519PrivateKey.generate()
    with path.open("x", encoding="ascii") as f:
        f.write(key.private_bytes_raw().hex() + "\n")
    print(key.public_key().public_bytes_raw().hex())


def sign(key: Ed25519PrivateKey, out: Path, product: str, version: str, name: str, meta: str, extra: dict,
         platform: str = PLATFORM) -> None:
    release = json.dumps({"api": 1, "product": product, "platform": platform, "version": version, "file": name,
                          "size": (out / name).stat().st_size, "sha256": sha256(out / name),
                          "commit": git("rev-parse", "HEAD"), "published_at": int(time.time() * 1000), **extra},
                         sort_keys=True, separators=(",", ":"))
    signature = key.sign(release.encode())
    try:
        Ed25519PublicKey.from_public_bytes(public_key()).verify(signature, release.encode())
    except InvalidSignature:
        sys.exit("ten klucz nie pasuje do kReleaseKey w programie")
    (out / meta).write_text(json.dumps({"release": release, "signature": signature.hex()}), encoding="ascii")


def licences(build: Path) -> str:
    """Licencje bibliotek w paczce: Qt (LGPL i cudzy kod w nim), biblioteki z vcpkg, dane w repozytorium."""
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    qt = Path(re.search(r"^Qt6_DIR:\w+=(.+)$", cache, re.M)[1]).parents[2]
    boms = sorted((qt / "sbom").glob("qt*.spdx.json"))
    if not boms:
        sys.exit(f"brak opisu licencji Qt w {qt / 'sbom'}")
    own = ROOT / "licencje"
    out = ["EmuStart korzysta z poniższych bibliotek. Qt jest użyte na licencji LGPL 3.0, jako osobne pliki DLL,",
           "które można podmienić. Źródła Qt: https://download.qt.io/archive/qt/", ""]
    parts: dict[tuple[str, str], set[str]] = {}
    texts: dict[str, str] = {}
    used: set[str] = set()
    for bom in boms:
        doc = json.loads(bom.read_text(encoding="utf-8"))
        texts |= {x["licenseId"]: x["extractedText"] for x in doc.get("hasExtractedLicensingInfos", [])
                  if "Commercial" not in x["licenseId"]}
        for p in doc["packages"]:
            if "Attribution" in p["name"] or p["name"].startswith("Bundled"):
                used |= set(re.findall(r"[A-Za-z0-9.+-]+", p.get("licenseConcluded", ""))) - {"AND", "OR", "WITH"}
                parts.setdefault((p.get("licenseConcluded", ""), p.get("copyrightText", "")), set()).add(p["name"])
    for name in sorted(used - texts.keys() - {"GPL-3.0-or-later", "GPL-2.0-or-later"}):  # są obok jako GPL-3.0 i -only
        texts[name] = (own / "spdx" / f"{name}.txt").read_text(encoding="utf-8")
    out.append("==== Kod innych autorów w Qt ====")
    out += [f"\n{', '.join(sorted(names))}\nLicencja: {lic}\n{who}" for (lic, who), names in sorted(parts.items())]
    out += [f"\n---- {name} ----\n{text}" for name, text in sorted(texts.items())]
    same: dict[str, list[str]] = {}
    ports = sorted((build / "vcpkg_installed/x64-windows-static-md/share").glob("*/copyright"))
    if not ports:
        sys.exit("brak licencji bibliotek vcpkg")
    for file in ports:
        if not file.parent.name.startswith(("vcpkg-", "catch2", "pkgconf")):  # tylko do budowania i testów
            same.setdefault(file.read_text(encoding="utf-8", errors="replace"), []).append(file.parent.name)
    for text, names in same.items():
        out.append(f"\n==== {', '.join(names)} ====\n{text}")
    for file in (*sorted(own.glob("*.txt")), *sorted((ROOT / "assets/brand/fonts").glob("*-OFL.txt")),
                 ROOT / "client/ui/data/gog_saves-LICENSE.txt",
                 ROOT / "server/data/releases-LICENSE.txt"):
        out.append(f"\n==== {file.stem} ====\n{file.read_text(encoding='utf-8')}")
    return "\n".join(out)


def pack(build: Path, key_file: Path, out: Path, apk: Path | None = None) -> None:
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8")
    version = re.search(r"^CMAKE_PROJECT_VERSION:STATIC=(\d+\.\d+\.\d+)$", cache, re.M)[1]
    if version.endswith(".0"):
        sys.exit("budowanie bez numeru wydania (-DES_BUILD_NUMBER)")
    if git("status", "--porcelain", "--", ".", ":!graphify-out"):
        sys.exit("niezatwierdzone zmiany: wydanie musi odpowiadać commitowi")
    if git("rev-list", "--count", "HEAD") != version.rsplit(".", 1)[1]:
        sys.exit("program zbudowany z innego commita niż bieżący")
    key = Ed25519PrivateKey.from_private_bytes(bytes.fromhex(key_file.read_text(encoding="ascii").strip()))
    out.mkdir(parents=True, exist_ok=True)
    name = f"EmuStart-{version}-{PLATFORM}.zip"
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        subprocess.run(["cmake", "--install", str(build), "--prefix", tmp, "--component", "klient"], check=True,
                       stdout=subprocess.DEVNULL)
        client = Path(tmp) / "klient"
        (client / "LICENCJE.txt").write_text(licences(build), encoding="utf-8")
        files = sorted(p for p in client.rglob("*") if p.is_file())
        names = {p.relative_to(client).as_posix() for p in files}
        for must in ("es-client.exe", "es-launcher.exe", "es-extract.exe", "Qt6Core.dll", "vcruntime140.dll"):
            if must not in names:
                sys.exit(f"paczka bez {must}")
        said = subprocess.run([client / "es-client.exe", "--version"], capture_output=True, text=True).stdout.strip()
        if said != f"es-client {version}":  # zmieniony numer bez ponownego budowania
            sys.exit(f"program podaje {said!r}, a wydanie ma mieć {version}")
        with zipfile.ZipFile(out / name, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for p in files:
                z.write(p, p.relative_to(client).as_posix())
    sign(key, out, "es-client", version, name, f"{PLATFORM}.json", {"server_min": server_min(version)})
    print(f"{name}: {len(files)} plików, {(out / name).stat().st_size / 2**20:.1f} MB")
    if apk is not None:
        if not apk.is_file():
            sys.exit(f"brak pliku APK: {apk}")
        apk_name = f"EmuStart-{version}-android.apk"
        shutil.copyfile(apk, out / apk_name)
        sign(key, out, "es-client", version, apk_name, "android.json", {"server_min": server_min(version)},
             platform="android")
        print(f"{apk_name}: {(out / apk_name).stat().st_size / 2**20:.1f} MB")
    pack_server(build, version, key, out)


def pack_server(build: Path, version: str, key: Ed25519PrivateKey, out: Path) -> None:
    """ZIP serwera do tego samego wydania: dla nowej osoby i dla aktualizacji z panelu."""
    name = f"EmuStart-serwer-{version}-{PLATFORM}.zip"
    with tempfile.TemporaryDirectory(dir=out) as tmp:
        subprocess.run(["cmake", "--install", str(build), "--prefix", tmp, "--component", "serwer"], check=True,
                       stdout=subprocess.DEVNULL)
        server = Path(tmp) / "serwer"
        (server / "LICENCJE.txt").write_text(licences(build), encoding="utf-8")
        files = sorted(p for p in server.rglob("*") if p.is_file())
        names = {p.relative_to(server).as_posix() for p in files}
        for must in ("es-server.exe", "es-launcher.exe", "es-extract.exe", "es-imgdec.exe", "data/systems.json"):
            if must not in names:
                sys.exit(f"paczka serwera bez {must}")
        for own in ("es-server.json", "diagnostyka.txt"):
            if own in names:
                sys.exit(f"paczka serwera nadpisałaby {own}")
        said = subprocess.run([server / "es-server.exe", "--version"], capture_output=True, text=True).stdout.strip()
        if said != f"es-server {version}":
            sys.exit(f"serwer podaje {said!r}, a wydanie ma mieć {version}")
        with zipfile.ZipFile(out / name, "w", zipfile.ZIP_DEFLATED, compresslevel=6) as z:
            for p in files:
                z.write(p, p.relative_to(server).as_posix())
    sign(key, out, "es-server", version, name, SERVER_META, {})
    print(f"{name}: {len(files)} plików, {(out / name).stat().st_size / 2**20:.1f} MB")


def release(out: Path) -> None:
    repo = re.search(r'kProgramRepo\s*=\s*"([^"]+)"', REPO_SOURCE.read_text(encoding="utf-8"))[1]
    meta = out / f"{PLATFORM}.json"
    info = json.loads(json.loads(meta.read_text(encoding="ascii"))["release"])
    version = info["version"]
    head = git("rev-parse", "HEAD")
    if head != info["commit"]:
        sys.exit("wydanie zbudowane z innego commita niż bieżący")
    git("fetch", "-q", "origin", "main")
    if subprocess.run(["git", "-C", str(ROOT), "merge-base", "--is-ancestor", head, "origin/main"]).returncode:
        sys.exit("wydanie tylko z main")
    server = json.loads(json.loads((out / SERVER_META).read_text(encoding="ascii"))["release"])
    if (server["version"], server["commit"]) != (version, head):
        sys.exit("serwer i klient z różnych budowań")
    files = [out / info["file"], out / server["file"], meta, out / SERVER_META]
    if sha256(files[0]) != info["sha256"] or sha256(files[1]) != server["sha256"]:
        sys.exit("ZIP różni się od opisu")
    android_meta = out / "android.json"
    if android_meta.is_file():
        android = json.loads(json.loads(android_meta.read_text(encoding="ascii"))["release"])
        if (android["version"], android["commit"]) != (version, head):
            sys.exit("APK i klient Windows z różnych budowań")
        apk_file = out / android["file"]
        if sha256(apk_file) != android["sha256"]:
            sys.exit("APK różni się od opisu")
        files.extend([apk_file, android_meta])
    # Szkic do końca wysyłania: serwery nie zobaczą wydania bez plików.
    tag = f"v{version}"
    subprocess.run(["gh", "release", "create", tag, *map(str, files), "--repo", repo, "--target", head, "--title",
                    f"EmuStart {version}", "--notes", "Klient i serwer EmuStart dla Windows.", "--draft"], check=True)
    subprocess.run(["gh", "release", "edit", tag, "--repo", repo, "--draft=false", "--latest"], check=True)


def publish(out: Path, server: Path) -> None:
    if not (server / "server.sqlite").exists() and not (server / "store").is_dir():
        sys.exit(f"{server} nie wygląda na dane serwera")
    for meta_name, glob_pat in ((f"{PLATFORM}.json", f"EmuStart-*-{PLATFORM}.zip"),
                                ("android.json", "EmuStart-*-android.apk")):
        meta = out / meta_name
        if not meta.is_file():
            continue
        release = json.loads(json.loads(meta.read_text(encoding="ascii"))["release"])
        clients = server / "clients"
        clients.mkdir(exist_ok=True)
        target = clients / release["file"]
        part = target.with_suffix(".part")
        shutil.copyfile(out / release["file"], part)
        if sha256(part) != release["sha256"]:
            part.unlink()
            sys.exit("kopia na serwerze różni się od paczki")
        os.replace(part, target)
        shutil.copyfile(meta, clients / "opis.part")
        os.replace(clients / "opis.part", clients / meta.name)  # od tej chwili serwer podaje nowe wydanie
        for old in clients.glob(glob_pat):
            if old != target:
                try:
                    old.unlink()
                except OSError:
                    print(f"{old.name} zostaje: ktoś go właśnie pobiera")
        print(f"serwer podaje {meta_name}: {release['version']}")


def main() -> None:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="cmd", required=True)
    sub.add_parser("keygen").add_argument("file", type=Path)
    a = sub.add_parser("pack")
    for name in ("--build", "--key", "--out"):
        a.add_argument(name, type=Path, required=True)
    a.add_argument("--apk", type=Path, default=None)
    b = sub.add_parser("publish")
    for name in ("--out", "--server"):
        b.add_argument(name, type=Path, required=True)
    sub.add_parser("release").add_argument("--out", type=Path, required=True)
    o = p.parse_args()
    if o.cmd == "keygen":
        keygen(o.file)
    elif o.cmd == "pack":
        pack(o.build.resolve(), o.key, o.out.resolve(), o.apk.resolve() if o.apk else None)
    elif o.cmd == "release":
        release(o.out.resolve())
    else:
        publish(o.out, o.server)


if __name__ == "__main__":
    main()
