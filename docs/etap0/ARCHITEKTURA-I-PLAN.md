# Etap 0: propozycja architektury i plan

> **Zastąpione** przez `docs/ARCHITECTURE.md`, `docs/adr/` i `docs/plan/ETAPY.md` (Etap 1, 2026-11-25). Zostaje jako zapis historyczny.

> Autor: agent solution-architect, 2026-11-25. Propozycja do akceptacji, nie decyzja.
> Pytania, które blokują decyzje, zebrano w `PODSUMOWANIE.md`.

Źródła: `docs/SPECIFICATION.md`, `CLAUDE.md`, `D:/GIT/EmustartNXT/openwiki/` (architektura, `przeplywy/api-v1.md`, `gry-gog.md`, `motywy-tv.md`, `integracje/most-lumen-silnik.md`), `emustart/docs/GOG.md`, `D:/GIT/GogGui/docs/DEPOT_ARCHIVE.md` (początek), sygnatury z `gogarchive.py`.

## 1. Analiza specyfikacji

### 1.1 Kto tworzy archiwum GOG

Stary serwer **nie loguje się do GOG i nic z GOG nie pobiera** (`emustart/docs/GOG.md:3-8`). Archiwum depotów (`goggui-depot-archive` v1) tworzy osobny program GOG Manager, czyli `D:/GIT/GogGui` (`docs/DEPOT_ARCHIVE.md:1-9`). EmuStart je tylko czyta i indeksuje.

Część znanych pułapek dotyczy GogGui, nie EmuStart: ETag z CDN, konwersja v1 `main.bin` → v2, truncate z zerami, blokada per obiekt, wolne SMB. Specyfikacja mówi, że serwer „obsługuje manifesty, depoty, aktualizacje GOG”, ale nie mówi, skąd biorą się nowe buildy. To pytanie P1. Od niego zależy zakres Etapu 5.

### 1.2 Sprzeczności

| # | Sprzeczność | Gdzie | Rekomendacja |
|---|---|---|---|
| S1 | Spec wymaga SHA-256. GOG identyfikuje chunki przez MD5, a SHA-256 pliku w manifeście „nie zawsze” jest (`GOG.md:20`). | §2, §7, §13 | Serwer przy indeksowaniu liczy SHA-256 każdego chunka po dekompresji i każdego pliku i zapisuje je we własnym manifeście (EsManifest). MD5 zostaje kluczem magazynu i pierwszą kontrolą. |
| S2 | „Serwer i klient obsługują wykrywanie biblioteki Steam”, ale serwer nie widzi dysku klienta. | §8 | Wykrywanie (`libraryfolders.vdf`, `appmanifest_*.acf`) robi klient. Serwer daje metadane, grafiki i opcjonalnie posiadane gry (Web API). |
| S3 | Serwer jest źródłem prawdy dla aktualizacji i depotów, a buildy powstają poza nim. | §4 | Zależy od P1. |
| S4 | Etap 8 „testy i CI” jest na końcu, a DoD i CLAUDE.md wymagają zielonego CI przed każdym merge. | §17 vs §18 | CI i testy szybkie w Etapie 2. Etap 8: wydajność, UI, release, podpisy. |
| S5 | „Testy wielu platform”, a klient jest tylko na Windows. | §14 vs §2 | Serwer i biblioteki wspólne: Windows + Linux w CI. Klient: Windows. |
| S6 | Cel mówi o emulatorach, zakres 1.0 ich nie wymienia. Stary system to głównie emulacja. | §1 vs §2 | Pytanie P2. |
| S7 | Motywy są w modelu klienta, nie serwera. W starym systemie paczki motywów rozsyła serwer. | §5 | Pytanie P10. |
| S8 | „Administrator wybiera źródło opisu”, ale nie ma panelu. | §7 | Ekrany administratora w kliencie Qt (rola `admin`), `/api/v1/admin/*`, bez panelu WWW. |

### 1.3 Luki

- Brak odinstalowania, weryfikacji, naprawy i finalizacji GOG (skrypty `goggame-*.script`, HKLM, redist z UAC). Bez finalizacji część gier nie zadziała.
- Uruchamianie: wybór zadania (`playTasks`), śledzenie sesji, czas gry, „ostatnio grane”.
- Konta: role, prawo do pobierania per konto, zatwierdzanie i unieważnianie urządzeń.
- Grafiki: brak źródeł i formatu animowanych okładek.
- Brak formatu „lokalnego pliku metadanych”.
- „Deck” w starym systemie to osobne okno na pulpicie; w spec może znaczyć coś innego.
- Aktualizacja samej aplikacji: tylko „bezpieczne aktualizacje”.
- Lokalizacja UI, dźwięki, dostępność (`prefers-reduced-motion`).
- Brak liczb do wymagań niefunkcjonalnych.

### 1.4 Wymagania niefunkcjonalne (propozycja liczb)

- Biblioteka 40 tys. gier: zimny start z lokalnym cache ≤ 1,5 s; pełny sync w LAN ≤ 5 s; przewijanie 60 FPS; RAM klienta ≤ 400 MB, z czego obrazy ≤ 256 MB.
- Zdarzenia: żadne nie ma rozmiaru O(biblioteka); delta ≤ 64 KB, łączenie co 250 ms; postęp na ekranie ≤ 4 Hz; raport do serwera ≤ 0,2 Hz.
- Pobieranie: 1 Gb/s w LAN na SSD; pamięć ograniczona do `workers × inflight` chunków; zapis pod offsetami bez rozciągania pliku.
- Serwer: ≥ 8 równocześnie pobierających urządzeń; indeks przyrostowy; skan SMB nie blokuje API.
- Odporność: kill -9 w dowolnym momencie, wznowienie z utratą najwyżej jednego chunka na wątek.
- Bezpieczeństwo: TLS 1.3 poza loopbackiem, sekrety poza bazą, każdy identyfikator z sieci walidowany wyrażeniem.

### 1.5 Pytania z rekomendacjami

| # | Pytanie | Rekomendacja |
|---|---|---|
| P1 | Skąd buildy GOG: (a) archiwum GogGui, (b) serwer sam pobiera z CDN, (c) najpierw a, potem b? | **(c)**: w 1.0 adapter „archiwum GogGui v1 → EsManifest”, pobieranie z CDN po 1.0. Odczyt formatu GogGui to integracja, nie kompatybilność wsteczna. |
| P2 | Gry emulowane w 1.0? | Model danych od razu z `platform` i `source_kind = emu`; implementacja jako Etap 6b albo 1.1. |
| P3 | Sieć? | LAN + Tailscale; bez UPnP i portu publicznego w 1.0; filtr adresów prywatnych (koncepcja `_near`). |
| P4 | System serwera? | Kod przenośny, Windows główny, Linux w CI; zależności systemowe za interfejsami. |
| P5 | Skala? | ≤ 10 kont, ≤ 20 urządzeń, ≤ 4 jednoczesne instalacje; jeden proces, SQLite WAL. |
| P6 | TLS? | Własny certyfikat EC P-256, klient przypina odcisk SHA-256 z kodu/QR rejestracji; opcjonalnie certyfikat z pliku; klucz w DPAPI / pliku 0600. |
| P7 | Logowanie i urządzenia? | Hasło argon2id; rejestracja jednorazowym kodem (10 min) albo kontem z zatwierdzeniem; losowy `device_token` 256 bit (serwer trzyma SHA-256, klient w Credential Manager); `access_token` 1 h. Stary schemat EC/challenge można przywrócić później. |
| P8 | Tokeny GOG i Steam? | GOG: niepotrzebne przy P1(c). Steam: klucz Web API i SteamID64 na serwerze; klient woła tylko `steam://`. Sekrety nigdy nie wracają przez API. |
| P9 | IGDB? | Twitch client_id + secret na serwerze, kolejka i limit zapytań. |
| P10 | Motywy? | Paczki z serwera, wyłącznie dane (`theme.json` + PNG/WebP/WOFF2), **nigdy QML ani skryptów**; walidacja jak `themes.py`. |
| P11 | Format animowanych okładek? | Animowany WebP i GIF (`AnimatedImage` + qtimageformats), bez wideo w 1.0; animacja zatrzymana przy przewijaniu. |
| P12 | Źródła grafik? | Folder GogGui, CDN Steam, SteamGridDB, IGDB; jeden zestaw dla pulpitu, TV i Decka. |
| P13 | Lokalny plik metadanych? | Własny JSON per gra ze schematem w `docs/`; bez importu LaunchBox. |
| P14 | Czym jest Deck? | Drugie okno `QQuickWindow` w tym samym procesie, te same modele. Cover Flow to układ listy w obu profilach. |
| P15 | Odinstalowanie, weryfikacja, naprawa, finalizacja GOG w 1.0? | Tak. Klient bez podniesienia (`asInvoker`); kroki administratora przez pomocnik `es-elevate.exe` z allowlistą i SHA-256 pliku kroków; jedno UAC na listę. |
| P16 | Aktualizacja aplikacji? | GitHub Releases, SHA-256 + podpis Ed25519, podmiana procesem zewnętrznym z rollbackiem. |
| P17 | Qt z vcpkg czy z instalatora? | vcpkg dla wszystkiego oprócz Qt; Qt 6.8 LTS z `install-qt-action` (budowa Qt w vcpkg trwa bardzo długo). Jeśli „wszystko z vcpkg” jest twarde: binary cache w Actions. |
| P18 | Czas gry, ostatnio grane, ulubione? | Na serwerze per konto. |
| P19 | Język UI? | PL + EN przez `qsTr`; treści PL. |
| P20 | Wikipedia, LaunchBox, serie, kolekcje, MIDI, Xbox? | Poza 1.0; źródło opisu rozszerzalne (enum + strategia). |
| P21 | Diff plikowy czy chunkowy? | Plikowy (§9) z ponownym użyciem chunków: dla zmienionego pliku pobierane tylko chunki, których SHA-256 nie ma w starej wersji. |

## 2. Architektura

### 2.1 Komponenty

```
┌──────────────────────────── EmuStart Server (es-server) ────────────────────────────┐
│ http/ws (Beast)  ── auth, router /api/v1, WS hub, rate limit, problem+json          │
│ application      ── use cases: Library, GameDetails, Install/Update planning,         │
│                     Media, Devices/Auth, Admin, Indexing jobs                        │
│ domain           ── Game, Platform, Source, DescriptionPolicy, TitleMatcher,          │
│                     DepotSelector, ManifestDiff (z libs)                             │
│ infrastructure   ── SQLite repos, GogArchiveReader (GogGui v1), ScanCache,            │
│                     ImagePipeline, klienci IGDB/Steam/SteamGridDB, SecretStore,      │
│                     CertStore                                                        │
└─────────────────────────────────────────────────────────────────────────────────────┘
                  ▲ HTTPS JSON /api/v1         ▲ WSS /api/v1/events
┌──────────────────────────── Lumen (es-client, Qt 6) ────────────────────────────────┐
│ presentation (QML) ── jedno drzewo widoków, profile Desktop/TV, FocusManager,         │
│                       ThemeManager, InputRouter                                       │
│ qt adapters        ── QAbstractListModel (LibraryModel, JobsModel), ImageProvider     │
│ application (bez Qt) ── LibrarySync, DownloadEngine, UpdateApplier, Installer,        │
│                       Launcher, Uninstall/Verify, SteamScanner                        │
│ domain (bez Qt)    ── InstallState, Job, filtr/sort/litery biblioteki                 │
│ infrastructure     ── SQLite, OffsetFileWriter, HTTP/WS (Beast), CredStore, Win32,    │
│                       SDL3 pad, parser VDF/ACF, ImageDiskCache                        │
└─────────────────────────────────────────────────────────────────────────────────────┘
          + es-elevate.exe (pomocnik UAC, allowlista kroków)
```

### 2.2 Granica serwer / klient

| Logika | Właściciel | Uzasadnienie |
|---|---|---|
| Wybór depotów (języki, DLC, kolizje, klucz depotu) | serwer (`POST /installs/plan`) | jedno miejsce; klient wykonuje płaski plan |
| Diff manifestów | serwer | kod w `libs/manifest`, woła go tylko serwer |
| „Product Description N”, priorytet opisów, dopasowanie tytułów z numerami części | serwer | klient dostaje gotowy tekst i źródło |
| Sanityzacja opisu | serwer | klient wyświetla `Text.PlainText` |
| Miniatury i warianty grafik | serwer | klient pobiera i cache'uje |
| Weryfikacja SHA-256 | klient (prymityw w `libs/crypto`) | wspólny kod skrótu, nie polityka |
| Filtr, sort, skok po literach | klient | natychmiastowa reakcja UI |
| Steam, uruchamianie, finalizacja, rejestr | klient | system lokalny |
| Stan „zainstalowane” | klient, rejestr instalacji w SQLite | nigdy z obecności folderu ani pliku |

### 2.3 Wspólne biblioteki

- `es_common`: `Result<T, Error>`, kody błędów, `safe_rel` / `safe_join` (koncepcja `gogarchive.py:61, 86`), ścieżki względne tylko w obrębie jednego korzenia, UTF-8 ↔ UTF-16, zegar monotoniczny, `RateMeter`.
- `es_crypto`: strumieniowe SHA-256 i MD5 (OpenSSL EVP), porównanie w stałym czasie, losowe tokeny.
- `es_manifest`: EsManifest v1, kanoniczny JSON, `manifest_sha256`, walidacja, diff, scalanie wyboru języków i DLC. Plik: `path`, `size`, `sha256`, `flags` (`support` → `app\`), chunki (`sha256`, `usize`, `csize`, `storage_key` = MD5 skompresowanego, `offset`).
- `es_api`: DTO + Boost.JSON, **wszystkie enumy przekraczające granicę** (`SourceKind`, `MediaKind`, `InstallState`, `JobState`, `JobKind`, `EventType`, `ErrorCode`, `DescriptionSource`), trasy, wersja API. Każdy enum ma tablicę nazw w tym samym pliku z jednej listy X-macro i `static_assert` na rozmiar.

### 2.4 Przepływy

**Instalacja GOG**
1. `GET /games/{id}` (języki, DLC, buildy), użytkownik wybiera.
2. `POST /installs/plan {game_id, build, langs, primary_lang, dlcs}` → `{plan_id, manifest, manifest_sha256, download_bytes, disk_bytes}`.
3. Klient sprawdza miejsce i zapisuje zadanie i manifest w SQLite przed pierwszym bajtem.
4. DownloadEngine: `GET /chunks/{sha256}?plan=` → MD5 skompresowanego → zlib z limitem `usize` (ochrona przed bombą) → SHA-256 → `WriteFile` pod offsetem (bez `SetEndOfFile` z wyprzedzeniem) → bitmapa chunków w SQLite (wsadowo, ≤ 1 s).
5. Po pliku: SHA-256 pliku.
6. Finalizacja (allowlista, HKLM przez `es-elevate`) → `installed` → `PUT /devices/me/installs/{game_id}`.
7. Pauza dokańcza chunki w locie; anulowanie usuwa tylko pliki z planu; restart wznawia z bitmapy; backoff z jitterem; **409 `changed`** przerywa zamiast mieszać buildy.

**Aktualizacja**
1. `POST /updates/check {installs:[{game_id, manifest_sha256}]}` przy starcie i po `update.available`.
2. `POST /updates/diff {game_id, from_manifest_sha256, selection}`; gdy serwer nie zna starego manifestu: 404 `unknown_manifest`, klient wysyła go (`POST /manifests`). Odpowiedź: `{to_manifest, add[], replace[{path, chunks_needed[], chunks_reuse[]}], remove[], download_bytes}`.
3. Klient pisze do plików `.es-new`, weryfikuje, podmienia atomowo (`MoveFileEx REPLACE_EXISTING`, dziennik w SQLite), usuwa `remove[]`, zapisuje nowy manifest jako stan instalacji.

**Uruchamianie**
- GOG: zadanie z `goggame-<pid>.info`; tylko `.exe` w katalogu gry; `CreateProcessW` z poprawnie cytowanymi argumentami, bez powłoki.
- Steam: `steam://rungameid/<appid>` przez `explorer.exe`.
- Zawsze bez podniesienia: przy podniesionym kliencie token powłoki (`GetShellWindow` → `DuplicateTokenEx` → `CreateProcessWithTokenW`).
- Sesja: proces gry albo proces z plikiem w katalogu gry.

**Zdarzenia WS** (`GET /api/v1/events`; token w nagłówku albo w pierwszej wiadomości, nigdy w URL). `hello {server_rev}`; luka `rev` → `GET /library?since=rev`; zmiana schematu → pełna resynchronizacja stronami.

| Zdarzenie | Treść | Koszt |
|---|---|---|
| `library.delta` | `{rev, upserts:[GameSummary], deletes:[id]}` | O(zmienione), łączone co 250 ms, ≤ 64 KB, nadmiar → `library.resync_hint` |
| `game.changed` | `{id, fields}` | O(1) |
| `media.changed` | `{game_id, kind, sha256}` | O(1) |
| `update.available` | `{game_ids[]}` | O(gry urządzenia) |
| `index.progress` | `{phase, done, total}` | ≤ 1 Hz, tylko admin |
| `device.revoked` | – | O(1) |
| `ping` / `pong` | – | co 30 s |

Klient wpina deltę przez `beginInsertRows` / `dataChanged`, nigdy `beginResetModel`.

### 2.5 Model wątków

**Serwer**: `io_context` z pulą wątków, `strand` per połączenie; SQLite WAL z jednym wątkiem zapisującym i pulą połączeń do odczytu; praca CPU/dysku na `thread_pool`; skan przyrostowy `scan_cache(path, mtime_ns, size, sha256, md5)`, zapis częściowy nigdy nie zmniejsza cache; limit I/O na SMB; strumieniowe serwowanie chunków z limitem w locie.

**Klient**: wątek GUI + threaded render loop; jeden `io_context` dla HTTP/WS/pobierania i pula na zlib/SHA-256/zapis; core → Qt wsadowo przez `QueuedConnection` (co 250 ms), Qt → core przez `asio::post`; `QQuickAsyncImageProvider` + LRU z budżetem; kolejka grafik z priorytetem widocznych, limit ok. 6, anulowanie po zjechaniu kafelka; tło i logo po 350 ms; prefetch logo dwóch sąsiadów. Pad: SDL3 → `InputRouter`; naciśnięcie przypisane do kontekstu startu (`inputCtx`); zdarzenia puszczenia nie są usuwane; fokus przez `GetForegroundWindow()`.

### 2.6 Pulpit i TV

- Jedno drzewo komponentów; singleton `Profile` z tokenami (gęstość, rozmiary, skala, animacje, `mouseEnabled`).
- Jeden `FocusManager`: stos warstw modalnych, nawigacja przestrzenna, akcje abstrakcyjne (`confirm`, `back`, `x`, `y`, `lb`, `rb`, `lt`, `rt`, `start`).
- TV: kursor ukryty, `MouseArea` wyłączone, `confirm` tylko dla elementu z fokusem, hover nie zmienia fokusu.
- Jeden `ThemeManager`; motyw i profil to osobne osie.
- Lista, Cover Flow, plakaty: delegaty jednego `GridView` / `PathView` na tym samym modelu.

### 2.7 API `/api/v1` (szkic)

Błędy `application/problem+json` `{type, title, status, code}`. Identyfikatory walidowane wyrażeniami. Żadna ścieżka pliku nie pochodzi od klienta.

| Metoda i trasa | Opis |
|---|---|
| `GET /info` | bez autoryzacji: `server_id`, wersja, `api: 1`, `features`, odcisk certyfikatu |
| `POST /devices/enroll`, `POST /devices/enroll/poll` | rejestracja urządzenia |
| `POST /auth/token`, `POST /auth/logout` | tokeny |
| `GET /devices`, `DELETE /devices/{id}` | urządzenia |
| `GET /library?since=&cursor=&limit=` | `{rev, items, deletes, next_cursor}` |
| `GET /games/{id}` | szczegóły, gotowy opis + źródło, media, języki, DLC, buildy |
| `GET /media/{sha256}?v=thumb256\|cover512\|full` | niezmienne, `immutable`, `ETag` = sha |
| `POST /installs/plan` | plan instalacji |
| `GET /chunks/{sha256}?plan=` | chunk skompresowany, `X-Es-USize`, `X-Es-Sha256` |
| `POST /updates/check`, `POST /updates/diff`, `POST /manifests` | aktualizacje |
| `PUT /devices/me/installs/{game_id}`, `PUT /devices/me/jobs/{job_id}`, `PUT /devices/me/steam` | raporty klienta |
| `POST /me/sessions` | czas gry (P18) |
| `GET /themes`, `GET /themes/{id}/{file}` | tylko pliki z indeksu |
| `/admin/*` | użytkownicy, kody, urządzenia, źródło i treść opisu, grafiki, sekrety (tylko zapis), indeksowanie, motywy |
| `GET /events` | WebSocket |

### 2.8 Schemat SQLite (szkic)

**Serwer** (`server.sqlite`, WAL, `foreign_keys=ON`, migracje tylko do przodu):

```
users(id, login UNIQUE, pw_hash, role, can_download, created_at, disabled_at)
devices(id, user_id→users, name, kind, token_hash UNIQUE, created_at, last_seen, revoked_at)
enroll_codes(code_hash PK, user_id, expires_at, used_at)
enroll_pending(id, user_id, device_name, kind, created_at, decided_at, allowed)
platforms(id, key UNIQUE, name)
games(id, platform_id, title, sort_title, year, rev, updated_at, deleted)
game_sources(id, game_id, kind, external_id, UNIQUE(kind, external_id))
game_meta(game_id PK, developer, publisher, genres_json, release_date)
descriptions(game_id, source, lang, text, fetched_at, PK(game_id, source, lang))
description_choice(game_id PK, source NULL=auto)          -- auto = ręczny>GOG>Steam>IGDB
media(id, sha256 UNIQUE, mime, w, h, animated, bytes, rel_path)
media_variants(media_id, variant, sha256, rel_path)
game_media(game_id, kind, media_id, source, chosen, PK(game_id, kind, media_id))
gog_builds(id, product_id, build_id, os, generation, source_hash, es_manifest_sha256, state, indexed_at)
gog_depots(id, build_ref, product_id, platform, generation, languages, os_bitness, is_gog_depot,
           manifest_id, UNIQUE(product_id, platform, generation, languages, os_bitness, is_gog_depot, build_ref))
gog_dlc(base_pid, dlc_pid)
manifests(sha256 PK, kind, game_id, build_ref, file_count, total_size, rel_path)
plans(id, device_id, manifest_sha256, created_at, expires_at)
chunk_index(storage_md5 PK, sha256, csize, usize) WITHOUT ROWID   -- przynależność do buildu: posortowane klucze per build (koncepcja ChunkSet), decyzja po benchmarku
scan_cache(root_id, rel_path, mtime_ns, size, sha256, md5, PK(root_id, rel_path)) WITHOUT ROWID
change_log(rev PK AUTOINCREMENT, entity, entity_id, op)
device_installs(device_id, game_id, manifest_sha256, state, updated_at, PK(device_id, game_id))
device_jobs(device_id, job_id, game_id, kind, state, done, total, updated_at)
user_game_stats(user_id, game_id, playtime_s, last_played, favorite)
themes(id PK, name, version, index_sha256, uploaded_at)
settings(key PK, value)
audit_log(id, at, user_id, device_id, action, detail)
```

Sekrety (IGDB, Steam, SteamGridDB, klucz TLS) poza bazą: `secrets.bin` (DPAPI albo plik 0600).

**Klient** (`client.sqlite`):

```
server(id PK, url, cert_sha256, device_id)               -- device_token w Credential Manager
library(game_id PK, kolumny podsumowania…, rev) + meta(key, value)
installs(game_id PK, source, install_root, rel_dir, manifest_sha256, langs, primary_lang, dlcs, state, installed_at)
manifests_local(sha256 PK, rel_path)
jobs(id PK, game_id, kind, plan_id, target_manifest, state, bytes_total, bytes_done, error, created_at)
job_files(job_id, file_idx, state, chunk_bitmap BLOB, tmp_name, PK(job_id, file_idx))
update_journal(job_id, step, path, state)
finalize_steps(game_id, idx, kind, args_json, undo_json, needs_admin, state)
steam_installs(appid PK, library_dir, state, size, last_seen)
image_cache(key PK, rel_path, bytes, last_access)
themes_local(id PK, version, index_sha256, rel_path)
settings(key PK, value)
```

## 3. Moduły, CMake, repo, vcpkg

### 3.1 Graf zależności

```
es_common ◄── es_crypto ◄── es_manifest ◄── es_api
serwer: es_srv_domain ◄ es_srv_app ◄ es_srv_infra ◄ es_srv_http ◄ es-server (exe)
klient: es_cli_domain ◄ es_cli_app ◄ es_cli_infra ◄ es_cli_qt ◄ es-client (exe, moduł QML es_ui)
        es-elevate (exe): es_common, es_crypto
testy:  es_tests_unit_<lib>, es_tests_api, es_tests_qml, es_tests_integration, es_perf
```

`domain` nie zależy od `infra`; `es_cli_domain` i `es_cli_app` nie linkują Qt; `es_api` zależy tylko od Boost.JSON.

### 3.2 Układ katalogów

```
/CMakeLists.txt  CMakePresets.json  vcpkg.json  vcpkg-configuration.json  .clang-format  .clang-tidy
/cmake/
/libs/{common,crypto,manifest,api}/{include,src,tests}
/server/{domain,app,infra,http,main}/
/client/{domain,app,infra,qt,main,elevate}/   /client/qml/{components,desktop,tv,deck,themes}
/tests/{integration,perf,qml,fixtures}/
/tools/   (generator syntetycznego archiwum i biblioteki 40k)
/docs/    SPECIFICATION.md, ARCHITECTURE.md, api/openapi.yaml, events.md, db/, adr/
/.github/workflows/  ci.yml, full.yml, release.yml
```

### 3.3 vcpkg

- Wspólne: `boost-asio`, `boost-beast`, `boost-json`, `boost-url`, `openssl`, `zlib` (lub `zlib-ng[compat]`), `sqlite3`, `spdlog`, `catch2`.
- Serwer: `libsodium`, `libwebp`, `stb` (albo `libjpeg-turbo` + `libpng`), opcjonalnie `boost-program-options`.
- Klient: `sdl3`; Qt 6 z vcpkg albo instalatora (P17).
- Testy: Catch2 v3 + Qt Quick Test.
- Do sprawdzenia w Etapie 2: `sdl3` i `stb` w aktualnym baseline vcpkg.

## 4. Etapy 1–8

| Etap | Zakres | Ukończenie | Ryzyka |
|---|---|---|---|
| 1. Architektura | `ARCHITECTURE.md`, ADR (P1, P2, P6, P7, P10, P17, P21), `openapi.yaml`, `events.md` z kosztem zdarzeń, schematy DB, EsManifest v1, enumy, budżety, model zagrożeń STRIDE | akceptacja użytkownika, przegląd modelu zagrożeń | P1 i P2 blokują Etapy 5 i 6 |
| 2. Repo i szkielet | targety jako stuby, presety Windows/Linux, vcpkg z binary cache, `ci.yml` (build, testy szybkie, clang-format, clang-tidy), ochrona `main`, `es_common`, `es_crypto` (wektory NIST), `es_api` z testem tablic nazw | `ctest -L fast` < 60 s, zielone CI na obu systemach, okno QML w teście dymnym | czas budowy Qt w CI |
| 3. Serwer (bez GOG/Steam) | migracje, auth (argon2id, kody, urządzenia, tokeny), TLS, router, problem+json, library z `change_log`, WS z deltami, media, opisy (priorytet, ręczny, sanityzacja, `TitleMatcher`), `/admin/*`, sekrety, `es_manifest` z diffem (testy własnościowe: diff(A, A) = ∅, apply(A, diff(A, B)) = B) | testy szybkie domeny, diff, API in-process, WS; CI: 40 tys. gier (sync ≤ 5 s, delta ≤ 64 KB); przegląd bezpieczeństwa | wydajność `change_log`, jeden zapisujący w SQLite |
| 4. Klient core + szkielet UI | HTTP/WS z przypięciem, LibrarySync, DownloadEngine (pauza, wznowienie, anulowanie, restart, backoff, `RateMeter`, ETA), OffsetFileWriter, InstallState, UpdateApplier z dziennikiem, uninstall, verify; Qt: modele, ImageProvider, FocusManager, InputRouter, Profile, ThemeManager; ekrany biblioteki, szczegółów, zadań, ustawień, logowania | testy maszyny stanów, wznowienia po „kill”, zapisu pod offsetami, backoffu, filtrów; Qt Quick Test (fokus, TV bez myszy); CI: integracja z prawdziwym serwerem | most Asio ↔ Qt przy zamykaniu, budżet obrazów |
| 5. GOG | serwer: `GogArchiveReader` (GogGui v1), kompletność, `strip_secrets`, konwersja do EsManifest z SHA-256 (przyrostowo), przynależność chunka do planu, `DepotSelector`, `support` z `app\`, metadane i grafiki z GogGui, „Product Description N”; klient: finalizacja z allowlistą, `es-elevate`, wybór zadania, uruchamianie bez podniesienia | testy na syntetycznym mini-archiwum; CI: instalacja, aktualizacja, naprawa na fixture ok. 200 MB; ręcznie na prawdziwych grach (Wing Commander Prophecy, Dying Light z 21 DLC, Wiedźmin 3); przegląd bezpieczeństwa obowiązkowy | pierwsze liczenie SHA-256 całego archiwum na SMB; poprawność finalizacji |
| 6. Steam (6b: emulacja, jeśli P2) | klient: parser VDF/ACF (fuzzing), wykrywanie, `steam://` przez Eksploratora, raport appid; serwer: metadane, grafiki, opisy Steam, posiadane gry przez Web API, IGDB z limitem | testy parserów na zanonimizowanych plikach, dry-run uruchamiania | zmiany formatu VDF, limity API |
| 7. UI i wydajność | Cover Flow, plakaty (odbicie jako odwrócona kopia tej samej tekstury), animacje zatrzymywane przy przewijaniu, tło/logo po 350 ms, motywy z serwera, Deck, dźwięki (opcjonalnie), profilowanie | CI: przewinięcie 40 tys. bez klatek > 32 ms, RAM obrazów w budżecie; testy fokusu w obu profilach; przegląd na TV z padem | wiele `AnimatedImage` naraz (plan B: animacja tylko kafelka z fokusem) |
| 8. Utwardzenie i wydanie | `full.yml` (integracja, wydajność, fuzzing, ASan/UBSan), `release.yml` (podpis Ed25519 + SHA-256, instalator klienta, paczka serwera), aktualizator, dokumentacja | zielone pełne CI, instalacja od zera i aktualizacja do kolejnej wersji, przegląd bezpieczeństwa całości | – |

### Odtworzyć jako koncepcję (nowym kodem, nie kopiować)

Logowanie urządzeń i odcisk certyfikatu (`enroll.py`, `tls.py`); filtr adresów i admin lokalnie (`_near`, `_local_ui`); `safe_rel` / `safe_join`, `strip_secrets`, `content_hash` z przypięciem buildu, 409 `changed`; `ChunkSet`; przepływ instalacji i wznowienia (`goginstall.py`, `GOG.md:83-97`); finalizacja z allowlistą i jednym UAC (`gogfinal.py`, `gogexec.py`, `gogadmin.py`); `pick_play_task`, `unelevated.popen`; walidacja motywów (`themes.py`); `RateMeter` (`jobs.ts`), budżet obrazów 256 MB (`artCache.ts`); nawigacja warstwowa i przestrzenna (`nav/engine.ts`, `nav/spatial.ts`), skok po literach (`letters.ts`); jedna funkcja filtrów (`tv/filters.ts`); aktualizator z podpisem (`updater.ts`, `releaseSigning.ts`); obsługa drugiej kopii (`instances.ts`).

### Usunąć

Klucze `tv|…`, `artTv`, `mergeTvArt`, `oldTvKeys`; `use_server_layout(migrate=True)`, `MIGRATED_ENTRIES`, `PAGE_OF`; stare repozytorium w aktualizatorze; `lumen/engine` i most stdout/HTTP; pywebview, `--browser`, port 8740 dla UI.

### Ryzyka migracji

- Utrata wiedzy o finalizacji GOG: dziesiątki przypadków brzegowych w `test_gog_*.py`. Przed Etapem 5 code-explorer wypisuje je jako scenariusze testowe.
- Zależność od formatu GogGui.
- Brak migracji danych użytkownika: wymaga reinstalacji gier albo narzędzia „przyjmij istniejącą instalację po weryfikacji SHA-256” (decyzja).

## 5. Agenci

### 5.1 Właściciele wspólnych kontraktów

| Kontrakt | Właściciel | Zasada zmiany |
|---|---|---|
| `es_api` (DTO, enumy, tablice nazw, błędy, trasy), `openapi.yaml`, `events.md` | solution-architect | osobny PR „contract” scalany przed PR-ami, które go używają |
| EsManifest v1 i `es_manifest` | solution-architect (spec), backend-implementer (kod) | zamrożony po Etapie 3 |
| Schemat DB serwera | backend-implementer (serwer) | jedna kolejka migracji |
| Schemat DB klienta | backend-implementer (klient core) | jw. |
| Tokeny motywu i profilu, API FocusManager | ui-implementer | – |
| Format paczki motywu | solution-architect + security-reviewer | – |

### 5.2 Etapy, kolejność, równoległość

| Etap | Agenci | Równoległość |
|---|---|---|
| 0 | code-explorer, solution-architect | równolegle (gotowe) |
| 1 | solution-architect → security-reviewer (model zagrożeń) → docs-writer | szeregowo, akceptacja użytkownika |
| 2 | backend-implementer (CMake, vcpkg, CI, common, crypto) → test-engineer | jeden agent, jedno drzewo |
| 3 | backend-implementer → test-engineer → security-reviewer | manifest/diff, auth, http w osobnych worktree, dopiero po scaleniu PR kontraktu `es_api` |
| 4 | backend-implementer (core) ‖ ui-implementer (QML na atrapach) → test-engineer → security-reviewer | osobne worktree i katalogi build; interfejs adapterów Qt zamrożony na starcie |
| 5 | code-explorer (scenariusze z `test_gog_*.py`) → backend-implementer (serwer) ‖ backend-implementer (klient: finalizacja, `es-elevate`) → test-engineer → security-reviewer (obowiązkowo) | po zamrożeniu planu instalacji w `es_api` |
| 6 | backend-implementer (Steam klient) ‖ backend-implementer (Steam/IGDB serwer) → test-engineer → security-reviewer | osobne worktree |
| 7 | ui-implementer ‖ audio-specialist (tylko jeśli dźwięki UI) → test-engineer (wydajność) → security-reviewer (motywy) | osobne pliki |
| 8 | test-engineer → backend-implementer (release, aktualizator) → security-reviewer → docs-writer | szeregowo |

### 5.3 Bramki

- test-engineer po każdej implementacji (etykiety `fast` / `full`).
- security-reviewer przed scaleniem każdego PR dotykającego auth, TLS, ścieżek, procesów, `es-elevate`, serwowania plików, parserów, motywów, sekretów.
- Merge tylko po zielonym CI; docs-writer w tym samym PR albo zaraz po nim.
- Agenci równolegli: każdy we własnym `git worktree` z własnym `build/<agent>`, nigdy wspólny build. Zmiana enumu, DTO albo migracji to osobny PR właściciela, scalony przed rebase zależnych PR-ów.
- Wnioski code-explorera trafiają do ADR jako „koncepcja do odtworzenia” z odnośnikiem, nigdy jako kod do skopiowania.
