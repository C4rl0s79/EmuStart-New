# EsIndex v1 i EsManifest v1

Status: kontrakt Etapu 1 (rewizja 2026-11-25), zamrożony po Etapie 3. Właściciel: solution-architect. Kod: `libs/manifest`.

## 1. Pojęcia
- **Chunk:** ciągły fragment pliku. Identyfikator `sha256` to SHA-256 bajtów po dekompresji.
- **EsManifest:** pliki jednej jednostki (depot, zależność, extras, pliki ROM-u lub emulatora).
- **EsIndex:** wersja pakietu, czyli lista jednostek z hashami manifestów i metadane instalacji.
- **Manifest instalacji:** wynik `merge_units` wybranych jednostek. Przechowuje go klient, serwer go nie zna.

## 2. Kanonizacja (wspólna dla obu dokumentów)
- **Kodowanie:** UTF-8 bez BOM; teksty w NFC; brak znaków `U+0000–U+001F`.
- **Postać JSON:**
  - obiekty z kluczami posortowanymi bajtowo; bez białych znaków;
  - liczby wyłącznie całkowite `0 ≤ n < 2^53`, bez wiodących zer, bez `-0`;
  - stringi: escape tylko `"` i `\`;
  - pola opcjonalne o wartości domyślnej są **pomijane**, nie zapisujemy `null`.
- **Kolejność tablic:** `files` posortowane po `fold(path)` bajtowo (`fold` = Unicode simple case folding z `CaseFolding.txt`, statusy C i S, jak $UpCase NTFS: `ẞ` = `ß`, ale `ß` ≠ `ss`; wyjątek `ı` → `i`; `es_common::fold_path_utf8`); `chunks` po `offset`; pozostałe tablice opisanych typów jak w §3 i §4.
- **Hash:** `sha256` dokumentu = SHA-256 kanonicznych bajtów.
- **Walidacja:** parser odrzuca dokument, który po ponownej serializacji nie daje identycznych bajtów (`non_canonical`).

## 3. EsManifest
```json
{"chunks_total":3,"files":[{"chunks":[{"comp":"zlib","csize":412001,"offset":0,"sha256":"…","size":1048576}],
 "flags":["support"],"path":"bin/Game.exe","sha256":"…","size":1048576}],
 "format":"es-manifest","size":1048576,"unit":{"key":"…","kind":"depot"},"version":1}
```

| Pole | Typ | Reguła |
|---|---|---|
| `format`, `version` | `"es-manifest"`, `1` | inna wartość → `unsupported_format` |
| `unit.kind` | `UnitKind` | `depot`, `dependency`, `extras`, `files` |
| `unit.key` | string ≤ 256 | klucz jednostki z EsIndex |
| `files[].path` | string | §5 |
| `files[].size` | int ≤ 2^48 | suma `chunks[].size` |
| `files[].sha256` | hex64 małe litery | SHA-256 całego pliku |
| `files[].flags` | tablica `FileFlag`, posortowana, unikalna | `support` (GOG: instalacja do podkatalogu wsparcia), `keep` (nie nadpisuj istniejącego, nie usuwaj) |
| `files[].chunks[]` | `{sha256, offset, size, csize, comp}` | offsety ciągłe od 0, bez dziur i nakładania; `1 ≤ size ≤ 32 MiB` (w GOG są chunki do około 20 MiB: 814 ponad 16 MiB w próbce 40 gier, 2026-11-30); `comp ∈ {none, zlib}`; `csize = size`, gdy `none`; `csize ≤ size + size/1000 + 64`, gdy `zlib` |
| `size` | int | suma `files[].size` |
| `chunks_total` | int | liczba wpisów chunków (z powtórzeniami) |

Plik pusty: `size = 0`, `chunks = []`, `sha256` pustego ciągu. Dowiązania i katalogi puste nie istnieją.

**Warianty:**
- **Gra GOG (depot):** jednostka = grupa depotów o tym samym kluczu (koncepcja `depot_group_key`, `depot_archive.py:391–400`). Mały plik z `sfcRef` ma w manifeście własny chunk (`sha256` jego treści, `comp: none`), który serwer serwuje jako wycinek rozpakowanego kontenera SFC (ADR 0016, „Kontener małych plików”); klient nie widzi różnicy.
- **Gra v1:** chunki 1 MiB z `main.bin`.
- **Gra emulowana:** pakiet `rom:<variant_id>` per wariant (ADR 0021); jedna jednostka `files` z plikami wariantu (chunki to zakresy plików w korzeniu ROM-ów na serwerze, bez kopii, ADR 0016) (wszystkie płyty, `.cue`, `.bin`, `.chd`, `.m3u`), chunki 1 MiB, `comp = none` dla już skompresowanych formatów (zip, 7z, chd, rvz, cso).
- **Program klienta (`client_app`):** jedna jednostka `files`; ścieżki i SHA-256 plików muszą być identyczne z podpisanym `release.json` (ADR 0015).
- **Paczka emulatora:** jedna jednostka `files`; pliki konfiguracji użytkownika (wzorce z `emulators.json`, koncepcja `keep` z `emucatalog.py:38–85`) mają flagę `keep`.

## 4. EsIndex
```json
{"format":"es-index","install":{"dir":"The Witcher 3"},"package":{"id":"gog:1207664663","kind":"gog_game"},
 "release":{"label":"4.04","source":{"build_id":"…","type":"gog_build"}},
 "requires":[{"package":"gogr:MSVC2017_x64"}],
 "units":[{"bitness":["64"],"csize":0,"files":0,"key":"…","kind":"depot","languages":["en-US"],
           "manifest":"…","os":"windows","product_id":"1207664663","size":0}],"version":1}
```

| Pole | Reguła |
|---|---|
| `package.kind`, `package.id` | `PackageKind`; id według wyrażenia rodzaju (tabela niżej, C-24) |
| `release.label` | tekst do wyświetlenia, ≤ 64 znaki |
| `release.source` | `{type: ReleaseSourceType, …}` (`gog_build`, `gog_adopt`, `github_release`, `buildbot_stable`, `rom_index`, `admin_upload`, `client_release`), pola zależne od typu; `gog_build`: `build_id`, opcjonalnie `dlc_names` = {product_id DLC → nazwa} dla DLC obecnych w `units` (wybór DLC w kliencie, 5c-8), opcjonalnie `single_language: true` = depoty gry z jednym językiem mają ten sam plik z różną treścią (bez `goggame-*.info`), klient pozwala wybrać jeden język (5c-16) |
| `units[]` | posortowane po `key`; `key` unikalny; `manifest` = sha256 EsManifest; `languages` posortowane (BCP 47); `product_id` = produkt GOG (baza albo DLC); `os`, `bitness` opcjonalne |
| `requires[]` | posortowane po `package`; tylko zależności statyczne (redist; rdzeń → `emu:retroarch:<kanał>`) |
| `install.dir` | jeden segment ścieżki według §5; domyślna nazwa katalogu pod `<root>/games/` (ADR 0014) |
| `signature` | **zarezerwowane, opcjonalne** (O-3, ADR 0003): obiekt; serwer 1.0 go nie zapisuje; klient 1.0 ignoruje je przy odczycie, a `index_sha256` liczy z bajtów, które otrzymał (pole, jeśli jest, wchodzi do kanonicznych bajtów jak każde inne). Zawartość zdefiniuje przyszły ADR. |

**Wyrażenia id pakietów (C-24):**
```
gog_game   ^gog:[0-9]{1,20}$
gog_extras ^gogx:[0-9]{1,20}$
gog_redist ^gogr:[A-Za-z0-9_-]{1,64}$
rom        ^rom:[0-9]{1,20}$
emulator   ^emu:[a-z0-9_]{1,32}:(stable|nightly)$
emu_core   ^core:[a-z0-9_]{1,64}:(stable|nightly)$
bios_set   ^bios:[a-z0-9_]{1,32}$
client_app ^client:windows$
```
Do potwierdzenia na danych GOG w Etapie 5: czy id zależności (`MSVC2017_x64` itp.) nie zawierają kropki ani spacji.

Wybór emulatora dla gry **nie** jest w indeksie, bo zależy od konta (`/games/{id}/runtime`). Dzięki temu `index_sha256` jest taki sam dla wszystkich użytkowników.

## 5. Walidacja ścieżek (`safe_rel`, koncepcja `depot_archive.py:88`, `gogarchive.py:61–83`)
- **Postać:** separator `/` (wczytywanie zamienia `\` z GOG); ścieżka względna; bez litery dysku, bez `//`, bez segmentów pustych, `.` i `..`.
- **Znaki:** zabronione `<>:"|?*`, `U+0000–U+001F`, `U+007F`; segment nie kończy się spacją ani kropką.
- **Nazwy zarezerwowane Windows** (także z rozszerzeniem): `CON`, `PRN`, `AUX`, `NUL`, `COM1–9`, `LPT1–9`, `COM¹²³`, `LPT¹²³`.
- **Długość:** segment ≤ 255 jednostek UTF-16; ścieżka ≤ 1024 bajtów UTF-8. Klient używa prefiksu `\\?\`.
- **Unikalność:** `fold(path)` unikalne w manifeście (`duplicate_path`); żaden plik nie jest prefiksem katalogu innego pliku (`path_prefix_conflict`).
- **Wynik u klienta:** `safe_join(root, path)` po kanonizacji musi leżeć pod `root`, a żaden składnik nie może być reparse pointem.

## 6. Wybór i scalanie jednostek (`select_units`, `merge_units`)
- **Wybór:** jednostka bez `languages` zawsze; z `languages` tylko, gdy przecina się z wybranymi językami; `product_id` DLC tylko, gdy DLC jest wybrane; `os = windows` (serwer i tak pobiera tylko depoty Windows, ADR 0001).
- **Priorytet przy kolizji ścieżki** (ten sam `fold(path)`): baza < DLC w kolejności `product_id`; w obrębie gry i każdego DLC: bez języka < języki dodatkowe w kolejności wyboru (wcześniejszy wyżej) < język główny. Wyższy priorytet wygrywa. GOG ma osobny depot DLC na każdy język, każdy z innym `goggame-<id>.info` (Dying Light, 5c-15).
- **Remis:** równy priorytet i różna treść → błąd `ambiguous_path`. Założenie do potwierdzenia na przypadkach z `test_depot_conflicts.py` GogGui.
- **Wynik:** manifest instalacji w postaci kanonicznej z `unit.kind = files`, `unit.key = "install"`.

## 7. Diff (`diff(old, new, local)`)
**Wejście:** manifest instalacji `old` (może być pusty), `new`, opcjonalnie `local` (indeks sha256 chunków dostępnych lokalnie, domyślnie chunki z `old`).

**Wyjście (deterministyczne, posortowane po `fold(path)`):**
- `add[]`: ścieżki tylko w `new`;
- `replace[]`: w obu, różne `sha256`, `size` albo `flags`; pliki z `keep` istniejące lokalnie są pomijane;
- `rename_case[]`: ten sam `fold(path)`, inne bajty ścieżki, ta sama treść;
- `remove[]`: tylko w `old`, bez flagi `keep`;
- dla każdego pliku z `add` i `replace`: lista chunków ze źródłem `local{path, offset}` albo `remote`;
- `download_set`: unikalne sha256 z `remote` i suma `csize`;
- `reuse_bytes`.

**Własności (testy własnościowe w `es_tests_unit_manifest`):**

| # | Własność |
|---|---|
| P1 | `diff(A, A)` = brak `add`, `replace`, `remove`, `rename_case` |
| P2 | `apply(A, diff(A, B)) = B` (zbiór ścieżek, treść, flagi), z wyjątkiem plików `keep` |
| P3 | `diff(∅, B)`: wszystko w `add`, `download_set` = unikalne chunki `B` |
| P4 | każdy chunk w `download_set` występuje raz; `Σ csize(download_set) ≤ Σ csize(unikalne chunki B)` |
| P5 | chunk dostępny w `local` nigdy nie jest w `download_set` |
| P6 | idempotencja po przerwaniu: diff liczony z dziennika (A częściowo zastosowane) daje plan, który kończy się stanem B |
| P7 | determinizm: ta sama para wejść daje identyczne bajty planu na każdym komputerze (niezależnie od ustawień regionalnych i kolejności plików na dysku) |
| P8 | zmiana tylko wielkości liter → wyłącznie `rename_case` |
| P9 | zgodność z przypadkami `DiffManifests` (17 testów, `GogGui/tests/test_archive.py:1206–1340`) po zamianie MD5 → SHA-256 i bez SFC |

## 8. Limity
- Dokument (manifest i indeks) ≤ 256 MiB po dekompresji; ≤ 1 mln plików; ≤ 4 mln chunków; ≤ 1024 jednostek w indeksie; ≤ 64 `requires`.
- Inflate zawsze z limitem: chunk do `size`, manifest do 256 MiB. Przekroczenie → `decompression_limit`.

## 9. Błędy walidacji (`ManifestError`)
`unsupported_format`, `non_canonical`, `invalid_path`, `duplicate_path`, `path_prefix_conflict`, `chunk_gap`, `chunk_overlap`, `size_mismatch`, `limit_exceeded`, `decompression_limit`, `ambiguous_path`, `hash_mismatch`.

## 10. Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): zarezerwowane pole `signature` w EsIndex (O-3); pełne wyrażenia id (C-24) z `client_app`; nowe typy `release.source`; tylko Windows.
- 2026-11-25 (rewizja): pakiet `rom:` per wariant (ADR 0021).
