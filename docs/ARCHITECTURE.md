# EmuStart New: architektura

Stan: **zaakceptowany przez użytkownika 2026-11-25** (Etap 1, rewizja 2026-11-25; decyzje użytkownika z `docs/etap0/PODSUMOWANIE.md` części 3–5 oraz decyzja o administracji lokalnej, części 6–10). Źródła prawdy: `docs/SPECIFICATION.md`, `CLAUDE.md`, `docs/etap0/PODSUMOWANIE.md`, `docs/security/THREAT-MODEL.md`. Dokument zastępuje `docs/etap0/ARCHITEKTURA-I-PLAN.md`. Decyzje są w `docs/adr/`, kontrakty w `docs/api/`, `docs/spec/` i `docs/db/`.

## 1. Zakres 1.0

**W 1.0:**
- Serwer (osobna maszyna; katalog serwera `<server_data>` z magazynem GOG `<server_data>\store\gog`, ROM-y czytane na miejscu w udziale `<rom_root>\`, ADR 0016): integracja GOG (stale zalogowane jedno konto, posiadane gry, buildy v2 i v1 tylko dla Windows, extras wyłącznie z dodatkami, redist, tygodniowe sprawdzanie), jednorazowe przejęcie archiwum GogGui z przeniesieniem jedną zmianą nazwy z `<rom_root>\gog` do `<server_data>\store\gog` (bez kopii), ROM-y indeksowane na miejscu z okresowym wykrywaniem nowych plików, Steam (metadane, grafiki, posiadane gry per konto), emulacja (ok. 73 systemów, arcade MAME/FBNeo, ROM-y, BIOS-y i emulatory), opisy z priorytetem źródeł, grafiki podstawowe z LaunchBox i sklepów, konta i urządzenia, publikacja wydań klienta.
- Panel administracji `es-admin` wyłącznie lokalnie na komputerze serwera (ADR 0019).
- Klient Windows (Qt 6/QML), w pełni przenośny (ADR 0014): biblioteka, pulpit i TV, Deck, Cover Flow, pad, instalacja i aktualizacja pakietów, automatyczna instalacja **wszystkich** emulatorów i BIOS-ów (ADR 0018), lokalna kopia wszystkich grafik z pobieraniem awaryjnym (ADR 0020), uruchamianie gier natywnych, Steam i emulowanych, aktualizacja programu z serwera (ADR 0015), zatwierdzanie urządzeń przez konto `admin`.

**W budowie:** klient na Androida (ten sam kod C++ i QML, widok TV z dotykiem). **Poza 1.0:** synchronizacja zapisów, RetroAchievements, Wikipedia, demoscena, MIDI, serie IGDB, Xbox, nightly emulatorów, motywy z serwera (ADR 0008: jeden wbudowany motyw), podpis indeksów (ADR 0003: tylko zarezerwowane pole), zdalna administracja, kompatybilność wsteczna.

## 2. Kluczowe pojęcie: pakiet

Wszystko, co klient instaluje, jest **pakietem** (ADR 0003):

| Rodzaj (`PackageKind`) | Przykład id | Zawartość |
|---|---|---|
| `gog_game` | `gog:1207658924` | depoty Windows gry i jej DLC (jednostki wybierane przez klienta) |
| `gog_extras` | `gogx:1207658924` | wyłącznie dodatki: instrukcje, soundtracki, grafiki, wideo (ADR 0001) |
| `gog_redist` | `gogr:MSVC2017_x64` | zależności GOG, wspólne dla wielu gier |
| `rom` | `rom:<variant_id>` | pliki jednego **wariantu** gry emulowanej (region, rewizja, tłumaczenie; wszystkie płyty), serwowane z plików na dysku serwera (zakresy, bez kopii; ADR 0021) |
| `emulator` | `emu:duckstation:stable` | binaria emulatora w kanale |
| `emu_core` | `core:mesen:stable` | jeden rdzeń libretro |
| `bios_set` | `bios:all`, `bios:xemu` | pliki systemowe dla rdzeni; osobny pakiet dla emulatora z listą `firmware` w `emulators.json` |
| `client_app` | `client:windows` | program klienta, podpisany Ed25519 (ADR 0015) |

Pakiet ma dokładnie jedną **bieżącą wersję** na serwerze. Wersję opisuje **EsIndex**, czyli listę jednostek z hashami manifestów. Jednostkę opisuje **EsManifest**: pliki, SHA-256 i chunki. Chunk jest adresowany SHA-256 treści po dekompresji. Łańcuch zaufania: przypięty SPKI TLS → `index_sha256` → `manifest_sha256` → `chunk.sha256` → `file.sha256`. EsIndex ma zarezerwowane pole `signature`, w 1.0 niewypełniane i ignorowane (O-3). Format: `docs/spec/es-manifest-v1.md`.

## 3. Komponenty

```
┌──────────────────────────────── es-server (usługa Windows) ─────────────────┐
│ http/ws (Beast): nasłuch prywatny + opcjonalny publiczny, TLS, auth, router  │
│      /api/v1, WS hub, rate limit, blokady, problem+json                      │
│ admin_ipc: named pipe \\.\pipe\es-server-admin (ACL Administrators), ten sam │
│      router dla tras /admin/* z admin-local.yaml                             │
│ app: Library, GameDetails, Runtime, RuntimeSet, Packages, Updates, Media,    │
│      Descriptions, Devices/Auth, AdminLocal, Scheduler, Jobs, ClientReleases │
│ gog: GogAuth, GogApi, GogCdn, GogSync, GogIngest (v2, v1, SFC, extras,       │
│      redist), DescriptionRefResolver                                         │
│ emu: SystemsCatalog, EmulatorCatalog, ReleaseWatcher, ReleaseVerifier,       │
│      SavestateRules, RomIndexer,  ArcadeIndex, BiosStore                     │
│ media: LaunchBoxSync, MediaFetcher (LaunchBox, GOG, Steam, SGDB, IGDB)       │
│ gog_adopt (jednorazowy): GogGuiArchiveReader, AdoptJob (przejęcie na miejscu)│
│ infra: SQLite (1 writer), ContentStore, ChunkSets, ImagePipeline, SecretStore│
│        CertStore, UPnP (opcjonalnie), klienci HTTP z allowlistą hostów       │
└──────────────────────────────────────────────────────────────────────────────┘
   procesy pomocnicze serwera: es-extract (libarchive), es-imgdec (dekodowanie
   obrazów); osobny proces, Job Object, ograniczony token, bez sieci (T-27, T-66)

┌──────── es-admin.exe (okno) / es-admin-cli.exe (komputer serwera, bez UAC) ┐
│ QML (es_ui) panel administracji; tylko klient pipe, bez logiki       │
└───────────────────────────────────────────────────────────────────────┘
          ▲ HTTPS JSON /api/v1     ▲ WSS /api/v1/events     ▲ chunki (binarne)
┌──────────────────────────────── es-client ───────────────────────────────┐
│ QML (moduł es_ui): jedno drzewo widoków, profile Desktop/TV, Deck,         │
│      FocusManager, ThemeManager (jeden wbudowany motyw), InputRouter       │
│ qt: modele (LibraryModel, JobsModel, PackagesModel), ImageProvider, most   │
│ app (bez Qt): LibrarySync, PackageInstaller, RuntimeProvisioner,           │
│      UpdateScheduler, DownloadEngine, UpdateApplier, Verifier, Uninstaller,│
│      GogFinalizer, Launcher, EmuSession, SteamScanner, ClientUpdater       │
│ emu (bez Qt): adaptery rodzin (RetroArch, DuckStation, PCSX2, …)           │
│ infra: SQLite, OffsetFileWriter, ManifestStore, HTTP/WS, DeviceTokenFile   │
│      (DPAPI), Win32 (procesy, rejestr gier, ShellExecuteEx runas,          │
│      WinVerifyTrust, Job Objects), SDL3, VDF/ACF, ImageDiskCache            │
└────────────────────────────────────────────────────────────────────────────┘
   + es-launcher.exe: podmiana programu klienta z cofaniem (ADR 0015)
```

Zewnętrzne usługi wywołuje serwer: GOG, GitHub (emulatory i wydania klienta), buildbot libretro, LaunchBox, IGDB, Steam Web API, SteamGridDB. Klient łączy się z serwerem i z lokalnym klientem Steam (`steam://`). **Wyjątek (ADR 0020, rewizja 2026-12-23):** grafiki gier i logo platform klient pobiera bezpośrednio od dostawców z wbudowanej listy hostów, kluczami użytkownika; grafiki gier dekoduje w izolowanym `es-imgdec`. Jedynym elevowanym działaniem klienta jest uruchomienie instalatora redist albo `reg.exe import` przez UAC (ADR 0010); stałego pomocnika `es-elevate` nie ma.

## 4. Granica serwer / klient (właściciele logiki)

| Logika | Właściciel | Uzasadnienie |
|---|---|---|
| Logowanie do GOG, posiadane gry, buildy, CDN, konwersja v1, SFC, extras, redist | serwer `gog` | ADR 0001 |
| Harmonogram sprawdzania GOG, emulatorów, LaunchBox i wydań klienta | serwer `app/Scheduler` | ADR 0001, 0004, 0015, 0020 |
| Weryfikacja źródeł emulatorów, przypięcie SHA-256, zgodność stanów zapisu | serwer `emu` | ADR 0004, 0017 |
| Indeksowanie ROM-ów na miejscu, sumy, wykrywanie zmian, tożsamość gry, DAT/RDB | serwer `emu` | ADR 0005, 0016 |
| Przejęcie i utrzymanie magazynu GOG w archiwum GogGui | serwer `gog_adopt` + `gog` | ADR 0016 |
| Lokalna kopia grafik, plan pobierania, pobieranie awaryjne | klient `MediaSync` + `es-imgdec`, serwer `/me/media-plan` | ADR 0020 |
| Wybór emulatora/rdzenia dla gry i zestaw środowisk konta | serwer `app/Runtime` | jedno miejsce, klient dostaje listę pakietów |
| Wymagane ustawienia emulatora (polityka z typami i zakazami) | serwer (dane) | klient tylko nakłada (ADR 0004) |
| Kanonizacja, hash, walidacja EsManifest/EsIndex | `libs/manifest` (oba) | jeden kod |
| Rozpoznanie gry po tytule i numerze sklepu, serie z IGDB i Wikidaty | `libs/catalog` (oba) | jeden kod |
| Wybór jednostek (języki, DLC), scalanie z kolizjami, **diff** | `libs/manifest`, woła **klient** | ADR 0002 |
| Czy pakiet się zmienił (porównanie `index_sha256`) | serwer (`/updates/check`) | bezstanowo |
| Opisy: odwołania, priorytet, sanityzacja do bloków | serwer `gog` + `app/Descriptions` | ADR 0012 |
| Pobieranie, dekodowanie i ponowne kodowanie grafik, warianty | serwer `media` | ADR 0020, T-66 |
| Administracja serwera | serwer `app/AdminLocal` + `es-admin` | ADR 0019 |
| Zatwierdzanie urządzeń | serwer; okno w kliencie (`admin`) lub panelu | ADR 0006, 0019 |
| Pobieranie, weryfikacja SHA-256, zapis pod offsetami, podmiana atomowa | klient `app` (prymitywy z `libs/crypto`) | system lokalny |
| Automatyczna instalacja emulatorów, rdzeni i BIOS-ów | klient `app/RuntimeProvisioner` | ADR 0018 |
| Finalizacja GOG (skrypty, rejestr gier, redist przez UAC) | klient `app/GogFinalizer` | ADR 0010 |
| Weryfikacja podpisu i podmiana programu klienta | klient `ClientUpdater` + `es-launcher` | ADR 0015 |
| Uruchamianie, nakładki konfiguracji, katalogi zapisów | klient `app/Launcher` + `emu` | system lokalny |
| Wykrywanie Steam (VDF/ACF), `steam://` | klient | dysk klienta |
| Filtr, sort, skok po literach | klient `domain` | natychmiastowa reakcja |
| Stan „zainstalowane” | klient (SQLite) | nigdy z obecności folderu |
| Raport stanu instalacji do serwera | klient → serwer | tylko do wglądu w panelu (spec §6), **nie** służy do szukania aktualizacji |

**Uprawnienia (ADR 0018):** nie ma praw per konto. Każde aktywne konto widzi całą bibliotekę i pobiera każdy pakiet. Rola `admin` w kliencie daje tylko zatwierdzanie urządzeń i wyszukiwanie grafik kluczami serwera. Rola, stan konta i urządzenia są sprawdzane przy każdym żądaniu (cache ≤ 5 s).

## 5. Model wątków

**Serwer**
- `io_context` z pulą `min(4, cores)` wątków; `strand` na połączenie; WS hub na własnym strandzie, łączenie delt co 250 ms. Nasłuch pipe panelu na tym samym `io_context` (`windows::stream_handle`).
- SQLite WAL: **jeden wątek zapisujący** (kolejka poleceń, transakcje wsadowe ≤ 50 ms) i pula połączeń tylko do odczytu (4).
- `JobExecutor`: trwała kolejka zadań w bazie z limitami na rodzaj: `gog_ingest` 1 gra naraz, 4 połączenia CDN; `gog_adopt` 1, I/O `gog.adopt_io_threads` (domyślnie 4); `gog_verify` 1; `rom_index` 1 korzeń naraz, `io_threads` korzenia (domyślnie 2); `emu_check` 1; `launchbox_sync` 1; `media_fetch` 4; `client_release_check` 1; `gc` wyłączne z zapisem magazynu.
- `cpu_pool` (`cores − 1`): inflate, MD5, SHA-1, CRC32, SHA-256. Dekodowanie obrazów i archiwów w procesach pomocniczych (`es-imgdec`, `es-extract`), pula ≤ 2 procesy.
- `Scheduler`: jeden zegar, terminy w bazie (`next_run_at`); po restarcie zaległe zadania uruchamiają się z jitterem, nigdy wszystkie naraz.
- Serwowanie chunków strumieniowo, ≤ 8 chunków w locie na połączenie, bez ładowania pliku do RAM poza buforem 1 MiB.

**Klient**
- Wątek GUI + threaded render loop Qt Quick.
- Wątek poleceń (`ClientCore`): stan programu i lokalna baza. Nie pyta serwera ani serwisów, więc polecenie gracza nie czeka na sieć.
- Dwa wątki sieci. Pierwszy odpowiada na to, o co prosi gracz (strona gry, wybory, zapisy, klucze). Drugi robi resztę: biblioteka, zdarzenia, kolekcje, ustawienia, grafiki, serie, środowiska uruchomieniowe do pobrania, nowa wersja programu.
- Wątek zadań: instalacja, gra, usuwanie, zmiana zapisów, rejestracja; jedno zadanie naraz.
- Każdy z nich ma własne połączenie z bazą klienta. Wspólna jest tylko `Session` (chroniona wewnątrz). Obiekt `Link` trzyma jedno połączenie z serwerem; wynik ze starego `Link` jest pomijany.
- Zmiana lokalna zapisuje się od razu z oznaczeniem „do wysłania”. Oznaczenie znika tylko wtedy, gdy serwer przyjął dokładnie tę wartość.
- Core → Qt przez `QueuedConnection`. QML nigdy nie wywołuje blokujących operacji. Szczegóły: `docs/plan/wspolbieznosc-klienta.md`.
- DownloadEngine: `workers` (domyślnie 6) × `inflight` (2) chunków; pamięć ograniczona do `workers × inflight × 2 MiB`. Chunki jednego pliku idą po kolei w jednym wątku, więc SHA-256 pliku liczy się strumieniowo. Zadania `RuntimeProvisioner` mają najniższy priorytet i ustępują grze i pobieraniu gry.
- `QQuickAsyncImageProvider` + LRU 256 MB w RAM; na dysku lokalna kopia **wszystkich** grafik biblioteki (`<root>/data/images`, ADR 0020); kolejka ładowania z priorytetem widocznych, limit 6; tło i logo po 350 ms.
- Pad: SDL3 → `InputRouter`; naciśnięcie przypięte do kontekstu startu (`inputCtx`).

## 6. Przepływy

### 6.1 Instalacja gry GOG
1. `GET /games/{id}` → pakiety `gog:<pid>` (+ `gogx:<pid>`), języki, posiadane DLC, rozmiary jednostek.
2. `GET /packages/gog:<pid>/index` (ETag = `index_sha256`). Klient sprawdza SHA-256 ciała i `package.id` (T-41), potem `es_manifest::select_units(index, {langs, primary_lang, dlcs})` → `GET /manifests/{sha256}` (weryfikacja) → `merge_units` (kolizje według `es-manifest-v1.md` §6) → manifest instalacji M.
3. Sprawdzenie miejsca (rozmiar plików + 5%), ponawiane w trakcie (T-44). Zapis zadania, indeksu i manifestów do SQLite i `ManifestStore` przed pierwszym bajtem.
4. `diff(∅, M)` → plan → `GET /packages/{pkg}/v/{index_sha256}/chunks/{sha256}` → inflate z limitem `size` → SHA-256 → `WriteFile` pod offsetem w `<root>/games/<dir>/` → bitmapa chunków (zapis do SQLite co ≤ 1 s) → SHA-256 pliku strumieniowo.
5. Pakiety z `requires` (`gogr:*`) instalowane tym samym mechanizmem, raz na komputer.
6. Finalizacja (ADR 0010): skrypty `goggame-*.script` jako akcje z allowlisty; wpisy rejestru wymagane przez skrypt w HKCU i HKLM (niezbędne, zaakceptowany wyjątek od przenośności); HKCU bez UAC, HKLM jednym UAC `reg.exe import` pliku z allowlisty; redist jako instalator z UAC po weryfikacji Authenticode albo SHA-256 z tablicy.
7. `installed`; zapis `index_sha256` i manifestów jednostek; `PUT /devices/me/installs/{pkg}` (informacyjnie).
8. Pauza dokańcza chunki w locie. Anulowanie usuwa tylko pliki z planu. Restart wznawia z bitmapy, a przed podmianą liczy SHA-256 pliku z treści (T-39). Błędy sieci: backoff z jitterem 1 → 60 s. 410 `version_gone` → nowy indeks i ponowny plan z ponownym użyciem pobranych chunków (§6.3).

### 6.2 Instalacja gry emulowanej i środowisk (model jak Steam)
1. **Wszystkie środowiska z góry (ADR 0018):** przy pierwszej instalacji klienta i po każdym sprawdzeniu aktualizacji `GET /runtime/packages` → wszystkie pakiety `emulator`, `emu_core`, `bios_set`. `RuntimeProvisioner` instaluje brakujące w tle: najpierw BIOS-y, potem emulatory według liczby gier. Bez limitu rozmiaru; sprawdzane jest tylko wolne miejsce.
2. **Gra na żądanie:** `GET /games/{id}` (lista `variants`) → wariant: wybór konta (`PUT /me/games/{id}/variant`) albo domyślny według `/me/preferences` (region, język, bez wariantów ukrytych), albo jednorazowo `?variant=` → `GET /games/{id}/runtime` → `{variant_id, rom: "rom:<variant_id>", emulator: "emu:<id>:stable", core?: "core:<name>:stable", bios: ["bios:<set>"], launch_profile}`. Serwer rozstrzyga wybór emulatora (gra na koncie > system na koncie > domyślne).
3. Klient instaluje brakujące pakiety mechanizmem z §6.1, kroki 2–4 (brakujące środowisko przed ROM-em):
   - ROM: `<root>/roms/<system>/<game_id>/<variant_id>/`; plik o `sha256` już obecnym u klienta (inny wariant, inny system) jest tworzony jako hardlink zamiast pobierania (`local_files`, ADR 0021);
   - emulator: `<root>/emulators/<emulator>/<kanał>/`;
   - rdzeń: `<root>/cores/<kanał>/`, przekazywany przez `-L`, więc nie miesza się z drzewem RetroArcha;
   - BIOS: `<root>/bios/<set>/`.
4. Pliki z flagą `keep` (konfiguracja użytkownika emulatora) nie są nadpisywane ani usuwane (koncepcja `installer.py:308–311`).
5. Zapis powiązania `runtime_bindings`. Każdy pakiet aktualizuje się niezależnie (§6.3); emulatory, rdzenie i BIOS-y automatycznie.

### 6.3 Aktualizacja u klienta (inicjuje klient)
1. `UpdateScheduler`: interwał `daily` albo `weekly` (ustawienie, domyślnie `daily`), jitter ±10%, przy starcie, jeśli zaległe, oraz ręcznie („Sprawdź teraz”).
2. `POST /updates/check {items:[{package, index_sha256}]}` (≤ 1000 na żądanie) → `{changed:[{package, index_sha256}], gone:[package]}`. Serwer porównuje tylko hashe, niczego nie zapisuje.
3. Dla `changed`: nowy indeks → `select_units` z zapamiętanym wyborem (nowa posiadana DLC dochodzi tylko przy ustawieniu `auto_dlc`) → pobranie tylko manifestów o nowym hashu → `merge_units` → M′ → `diff(M, M′, local_chunks)`.
4. Polityka (`UpdateApplyPolicy`: `auto` albo `ask`; pakiety środowisk zawsze `auto`). Zastosowanie: nowe i zmienione pliki do plików tymczasowych tworzonych `CREATE_NEW` bez podążania za reparse (T-40) → weryfikacja → dziennik `update_journal` → `MoveFileExW(REPLACE_EXISTING)` → usunięcie `remove[]` → zapis M′ i nowego `index_sha256`.
5. Crash w kroku 4: dziennik pozwala dokończyć albo cofnąć; diff liczony ponownie z dziennika daje ten sam wynik (własność P6 w spec).
6. 410 `version_gone`: wróć do kroku 3. Chunki już pobrane (mapa `job_chunks` sha256 → plik tymczasowy i offset) są użyte ponownie.
7. Na końcu `GET /client/release`; nowsza, poprawnie podpisana wersja → aktualizacja programu (ADR 0015, §6.9).

### 6.4 Tygodniowa aktualizacja serwera z GOG
1. `gog_library_refresh` (co 24 h): `embed.gog.com/user/data/games` → `gog_products`. Nowy produkt dostaje `check_slot = SHA-256(pid) mod interval`.
2. `gog_check` w terminie slotu (interwał `gog.check_interval`, dni, domyślnie 7, równomiernie na cały okres; limit 1 żądanie/s do API, jitter). Kroki:
   - `content-system…/products/{pid}/os/windows/builds?generation=2`, a dla gier v1 `generation=1` (tylko Windows);
   - pierwszy build bez gałęzi (koncepcja `_pick_build`, `app.py:2802`), porównany z `source_ref` bieżącej wersji;
   - extras: `api.gog.com/products/{pid}?expand=downloads`, porównanie listy (id, rozmiar, suma), klasyfikacja `ExtrasClassifier` (tylko dodatki).
3. Zmiana → `gog_ingest` (wersja `staging`):
   - meta buildu;
   - manifesty depotów: inflate z limitem 256 MiB, `safe_rel`, `strip_secrets`;
   - brakujące chunki (szukanie po `(md5c, csize, size)` w `chunk_md5c`) → `secure_link` (`app.py:2752`) → pobranie z hostów z allowlisty;
   - weryfikacja: MD5 skompresowanego → inflate z limitem `size` → MD5 po dekompresji (gdy znane) → SHA-256;
   - zapis `.tmp` → `fsync` → `rename` → wiersz w `chunks`;
   - małe pliki z `sfcRef`: pobierany jest tylko kontener SFC (bez osobnych mikrochunków, około 28% mniej żądań niż w GogGui); każdy mały plik dostaje chunk `sfc_slice` = wycinek rozpakowanego SFC (ADR 0016);
   - v1: `main.bin` przez Range, chunki 1 MiB (koncepcja `app.py:3868–4177`);
   - redist: `dependencies/repository?generation=2` (`app.py:2832, 2871`) → pakiety `gogr:*`.
4. EsManifest na jednostkę → EsIndex → sprawdzenie kompletności (każdy chunk w magazynie i zweryfikowany) → **jedna transakcja**: nowa wersja `current`, stara `retiring` z `retire_after = now + 24 h`.
5. Błąd: bieżąca wersja zostaje, ponowienie po 1 h, 6 h, 24 h. 401 po odświeżeniu tokenu → `gog_account.state = auth_required` i zdarzenie `gog.auth_required` w panelu lokalnym.
6. `gc` (codziennie): oznaczenie chunków z wersji `current`, `staging`, niewygasłych `retiring` i dzierżaw odczytu, potem usunięcie reszty w `store/` i w magazynie GOG (`<gog_root>`; nigdy w korzeniach ROM-ów) według zamrożonej listy w dzienniku; `settings['gc.held']` = czeka na zgodę w panelu (8-102) (koncepcja `_run_cleanup`, GC po referencjach `depot_archive.py:714`).

### 6.5 Aktualizacja emulatorów (serwer)
1. `emu_check` (domyślnie co 24 h) dla każdej pozycji katalogu w kanale `stable` (oficjalny kanał wydawcy, także rolling):
   - GitHub `releases/latest` (bez `prerelease` i `draft`) albo oficjalny build rolling; plik wybrany wyrażeniem RE2 z katalogu;
   - RetroArch: najwyższa wersja `^\d+\.\d+\.\d+$` z `buildbot.libretro.com/stable/`, pliki `RetroArch.7z` i `RetroArch_cores.7z` (stan z 1.22.2: brak pojedynczych paczek rdzeni i brak sum).
2. Pobranie do kwarantanny i weryfikacja: `digest` z GitHuba (`sha256:…`, gdy jest), plik sum wydawcy (gdy katalog go wskazuje), inaczej `tofu_pinned`. HTTPS obowiązkowy, allowlista hostów, kontrola adresu po DNS (T-28).
3. Rozpakowanie w `es-extract`: `safe_rel`, bez dowiązań, limity rozmiaru, liczby plików, współczynnika i pamięci. `RetroArch_cores.7z` dzieli się na osobne pakiety `core:<name>:stable`.
4. `emulator_releases.sha256` jest niezmienny. Ta sama wersja z innym hashem → `rejected`, alarm w panelu i `audit_log`.
5. Zgodność stanów zapisu (ADR 0017): reguła rodziny z `emulators.json` → zgodne → commit do `current` od razu; niezgodne lub niepewne → `pending_approval` z `hold_reason`. MAME i FBNeo zawsze `manual`. Bez opóźnienia 72 h.
6. Commit jak w §6.4 krok 4. Administrator w panelu może odrzucić wydanie albo wycofać `current` natychmiast (`revoke now`, T-86).

### 6.6 Biblioteka na dyskach serwera: przejęcie GogGui i indeksowanie ROM-ów (ADR 0016)
1. Administrator w panelu lokalnym dodaje korzenie biblioteki: jeden `gog` (przed przejęciem `<rom_root>\gog`) i katalogi `roms` (pod `<rom_root>\`). Walidacja (C-18): kanonizacja (`GetFinalPathNameByHandleW` / `realpath`), istniejący katalog na dysku lokalnym serwera, poza `<server_data>` i katalogami systemowymi, bez zagnieżdżania korzeni (409), bez śledzenia dowiązań i reparse pointów.
2. **Przejęcie GogGui (`gog_adopt`, raz, bez kopii; fazy w `gog_adoption.phase`, ADR 0016):**
   - `checked`: `archive.json` = `goggui-depot-archive` v1, GogGui nie działa, cel `<server_data>\store\gog` nie istnieje, **ten sam wolumin** co źródło (`GetVolumePathNameW` + `VolumeSerialNumber`; inny wolumin → odmowa, bez kopiowania);
   - `marked`: `archive.json` → format `es-server-gog-store` (kopia `archive.json.goggui`, GogGui odmawia otwarcia);
   - `moving` → `moved`: `MoveFileExW(<rom_root>\gog, <server_data>\store\gog, MOVEFILE_WRITE_THROUGH)` bez `MOVEFILE_COPY_ALLOWED` (atomowa zmiana nazwy na NTFS); w jednej transakcji `library_roots.path` = cel; `es-server.lock` trzymany na wyłączność; udział `<rom_root>` przestaje zawierać `gog`;
   - po awarii: źródło jest, celu nie ma → ponów przeniesienie; cel jest, źródła nie ma → przeniesione; oba albo żadne → decyzja administratora;
   - dokończenie faz `committed`/`cleanup`/`cleanup_failed` według zamrożonej listy (tylko pliki bez odwołań z rekordów `complete`), usunięcie `*.tmp`, `*.gogpart`; `exchange/` pomijany; `pid`, `build` tylko `^[0-9]+$` (T-54);
   - na rekord `complete` (stan w `adopt_records`, wznawialny): meta i manifesty (`safe_rel`, `strip_secrets`); każdy chunk: MD5 skompresowanego = nazwa → inflate z limitem → MD5 po dekompresji → SHA-256 → `chunks` (`gog_chunk`) i `chunk_md5c`; **żaden chunk nie jest uznany po samym rozmiarze** (`has_chunk`, `depot_archive.py:525–531`); plik zostaje pod `chunks/ab/cd/<md5>`;
   - braki i złe chunki → rekord `incomplete` → `gog_ingest` pobiera je z CDN na to samo miejsce;
   - extras jako `file_objects` i `root_file_paths`; EsManifest i EsIndex do `store/` → commit.
   Po przejęciu serwer jest jedynym piszącym w `<gog_root>` i aktualizuje go według §6.4 (nowe chunki pod nazwą `md5c`, manifesty, extras, GC zastąpionych danych); `gog_verify` działa w tle stale, w paczkach, z bramką dzielenia dysku (ADR 0016, „Weryfikacja archiwum GOG w tle”).
3. **ROM-y (`rom_index`, co `scan_interval_h`, domyślnie 24 h, i na żądanie):** wyliczenie ścieżek z rozszerzeniami systemów; dla każdej ścieżki uchwyt z `FILE_FLAG_OPEN_REPARSE_POINT` (dowiązania i junction pomijane) → `FileIdInfo` (`VolumeSerialNumber` + FileId), `size`, `mtime_ns`, `NumberOfLinks`; znany obiekt bez zmian → tylko ścieżka (hardlinki i aliasy hashowane raz); nowy obiekt bez czytania pliku; SHA-256 i chunki 1 MiB (zakresy pliku, bez kopii) dopiero przy pierwszym żądaniu pakietu gry (ADR 0021); warianty i ich grupowanie w gry (ADR 0021: ręczna korekta > DAT parent/clone > tytuł bazowy > kolekcja tłumaczeń), wiele płyt w jednym wariancie; ta sama treść w jednym systemie = jeden wariant, w różnych systemach = osobne gry dzielące zawartość; nowa wersja pakietu `rom:<variant_id>`; `library.delta` albo `resync_hint{bulk_change}`.
4. **Tylko dodawanie:** zmieniony `size`/`mtime_ns` → `changed`, ponowne hashowanie, nowa wersja pakietu, `audit_log`; brak pliku → `missing`, gra zostaje, chunki → 404, alarm w panelu. Serwer nigdy nie zmienia ani nie usuwa plików w korzeniach ROM-ów.
5. **Serwowanie `root_file`:** odczyt zakresu pliku, kontrola `size`/`mtime_ns` (cache 5 s) i SHA-256 zakresu przed wysłaniem; niezgodność → 404, `changed`, `rom_index`.

### 6.7 Uruchamianie
- **Gra GOG:**
  - zadanie z `goggame-<pid>.info` (`isPrimary`, wybór przy kilku);
  - `exe` musi leżeć w katalogu gry (`safe_join`, kontrola reparse w chwili uruchomienia), w manifeście instalacji i mieć rozszerzenie `.exe` (T-71);
  - `CreateProcessW` z jawnym `lpApplicationName`, argv cytowanym według reguł `CommandLineToArgvW`, bez powłoki, bez podniesienia (klient działa jako `asInvoker`).
- **Steam:** `appid` tylko cyfry → `steam://rungameid/<appid>` przez `ShellExecuteW` na stałym schemacie.
- **Gra emulowana:**
  1. Odczyt `runtime_bindings`. Emulator musi być zainstalowanym pakietem w `<root>/emulators`, a `exe` musi być w jego manifeście (E12).
  2. Generacja `.m3u` dla wielu płyt.
  3. Argv z szablonu tokenów (`{rom}`, `{rom_dir}`, `{core}`, `{set}`, `{config}`, `{bios_dir}`); ścieżki zawsze bezwzględne; żaden token nie pochodzi od użytkownika ani z sieci w postaci tekstu polecenia.
  4. Nakładka konfiguracji sesji przez adapter rodziny, z wartościami z typowanej polityki (ADR 0004) i wyłączonymi aktualizatorami wbudowanymi:
     - RetroArch: `--appendconfig <sesja>.cfg` z `savefile_directory`, `savestate_directory`, `system_directory`;
     - DuckStation i PCSX2: tryb przenośny i klucze folderów w `settings.ini` / `PCSX2.ini`.

     Katalog zapisów: `<root>/saves/gracz_<serwer>_<id>/<rodzina>/<rdzeń|_>/<save_key>/` (zapisy i stany zależą od konta i wariantu, ADR 0022). Bez junction (ADR 0004). Dziennik zmian w `<root>/data/sessions/` przywracany przy następnym starcie po awarii (T-76).
  5. Start bez podniesienia. Śledzenie procesu: drzewo procesów i Job Object z `BREAKAWAY_OK`; bez logowania tytułów okien (T-83). Po wyjściu przywrócenie zmienionych kluczy i `POST /me/sessions`.

### 6.8 Rejestracja i zatwierdzanie urządzenia
1. Administrator w panelu lokalnym zakłada konto i opcjonalnie generuje kod (13 znaków, 10 min) z QR `esn-enroll:?host=…&port=…&code=…&fp=<SPKI>`.
2. Klient (nowy `<root>`): adres i pin z QR albo wpisane ręcznie; TLS z przypięciem SPKI **przed** wysłaniem hasła (T-11); `POST /devices/enroll {login, password, device_name, enroll_code?}`.
3. Z kodem → `device_token` od razu. Bez kodu → zgłoszenie (10 min) i zdarzenie `device.enroll_requested` do połączeń kont `admin`; administrator zatwierdza w kliencie (`POST /devices/pending/{id}/decision`, strefa prywatna) albo w panelu; nowy klient odpytuje `/devices/enroll/poll` z `poll_secret`.
4. Klient zapisuje `device_token` w `<root>/data/device.bin` (DPAPI) i pobiera `access_token` (1 h).

### 6.9 Aktualizacja programu klienta (ADR 0015)
1. Serwer (`client_release_check`, raz na dobę): najnowsze wydanie z GitHuba → podpis Ed25519 `windows.json`, wymagana wersja serwera → ZIP, SHA-256 → `<dane>/clients` → `GET /client/{platform}/release` i strona serwera.
2. Klient: podpis własnym kluczem, `version` > zainstalowanej, SHA-256 ZIP-a, rozpakowanie do `<root>/update/new`.
3. `es-launcher.exe --apply`: kopia zmienianych plików i `client.sqlite` do `update/old` → podmiana → start nowej wersji → potwierdzenie albo cofnięcie plików i bazy.
4. Serwer: `client_release_check` → `<dane>/server-release` → zgoda w panelu → `server-update/new` → ten sam launcher (bez kopii bazy, próba bez limitu czasu).

### 6.10 Grafiki (ADR 0020)
Docelowo (Etap 7, rewizja 2026-12-23; kroki w `plan/ETAPY.md`):
1. **Klient** szuka i pobiera grafiki u dostawców kluczami użytkownika (`<root>/data/keys.bin`), dekoduje w `es-imgdec`, trzyma w `data/images`.
2. **Serwer** pamięta tylko wybór dla gry albo platformy (dostawca i `ref`); inne klienty pobierają ten sam plik od dostawcy.
3. Grafiki sklepu GOG: jak dotąd `MediaStore` serwera → `GET /me/media-plan` → `GET /media/{sha256}?v=` → `PUT /devices/me/media`.
4. `launchbox_sync` (serwer): `Metadata.zip` tylko do opisów i metadanych.

## 7. Moduły i targety CMake

| Target | Rodzaj | Zależy od | Zawartość |
|---|---|---|---|
| `es_common` | lib | – | `Result`, błędy, `safe_rel`/`safe_join`, UTF-8 ↔ UTF-16, case folding (tabela z `CaseFolding.txt`), zegar, `RateMeter`, redakcja logów (T-83) |
| `es_update` | lib | common | Podmiana plików działającego programu z cofaniem: klient, serwer, `es-launcher` (ADR 0015) |
| `es_crypto` | lib | common, OpenSSL | SHA-256, SHA-1, MD5, CRC32 (strumieniowo), Ed25519 (weryfikacja), porównanie w stałym czasie, losowe tokeny |
| `es_manifest` | lib | common, crypto, Boost.JSON, zlib | EsIndex/EsManifest, kanoniczny JSON, walidacja, `select_units`, `merge_units`, `diff`, inflate z limitem |
| `es_api` | lib | Boost.JSON | DTO, **wszystkie enumy z granicy** (X-macro), kody błędów, trasy, wersja API |
| `es_net` | lib | common, Asio, Beast, OpenSSL | klient HTTPS z przypięciem SPKI lub CA, allowlista hostów, retry z backoffem, limiter; bez logiki biznesowej |
| `es_srv_domain` | lib | common, manifest, api | encje, `DescriptionPolicy`, `RuntimeResolver`, `ExtrasClassifier`, `TitleMatcher`, `SavestateRules` |
| `es_srv_infra` | lib | domain, SQLite, libsodium, libarchive (tu tylko zapis i kontrola własnych kopii zapasowych; cudze archiwa czyta `es-extract`) | repozytoria, ContentStore, ChunkSets, SecretStore, CertStore, klient procesów pomocniczych |
| `es_srv_gog` | lib | domain, infra, net | GogAuth, GogApi, GogCdn, GogSync, GogIngest, DescriptionRefResolver |
| `es_srv_emu` | lib | domain, infra, net | katalogi, ReleaseWatcher, ReleaseVerifier, RomIndexer, ArcadeIndex, BiosStore |
| `es_srv_media` | lib | domain, infra, net | LaunchBoxSync, MediaFetcher, ImagePipeline (klient `es-imgdec`) |
| `es_srv_gog_adopt` | lib | infra, gog (parser manifestu depotu) | czytnik archiwum GogGui v1, AdoptJob (przejęcie na miejscu); **do usunięcia po 1.0** |
| `es_srv_app` | lib | domain, infra, gog, emu, media, gog_adopt | przypadki użycia, Scheduler, JobExecutor, ClientReleases, AdminLocal |
| `es_srv_http` | lib | app, api, Beast | router, auth, strefy sieci, blokady, WS hub, problem+json |
| `es_srv_admin_ipc` | lib | http | nasłuch named pipe / gniazda Unix z kontrolami ADR 0019 |
| `es-server` | exe | http, admin_ipc | `main`, konfiguracja, usługa Windows (pierwszy administrator powstaje w panelu lokalnym, T-08) |
| `es-extract`, `es-imgdec` | exe | common, libarchive / libwebp, libpng, libjpeg-turbo, zstd | procesy pomocnicze bez sieci, z limitami; `es-imgdec` także w paczce klienta (ADR 0020) |
| `es-admin` | exe | admin_core, es_admin_ui (moduł QML `EsAdmin`), es_ui | okno panelu administracji (QML): sekcje, tabele z akcjami, postęp z `/admin/events` |
| `es-admin-cli` | exe | admin_cli, admin_ipc | ten sam panel w konsoli, do skryptów |
| `es_admin_core` | lib | api, admin_ipc | `AdminClient`: typowane trasy `/admin/*` i kanał zdarzeń, bez Qt |
| `es_cli_domain` | lib | common, api | InstallState, Job, filtr/sort/litery |
| `es_cli_emu` | lib | common, api | adaptery rodzin: nakładki, katalogi, argv (czysta logika) |
| `es_cli_infra` | lib | domain, net, SQLite | SQLite, OffsetFileWriter, ManifestStore, DeviceTokenFile (DPAPI), Win32 (procesy, rejestr gier, UAC, WinVerifyTrust, Job Object), SDL3, VDF/ACF |
| `es_cli_app` | lib | domain, emu, infra, manifest | PackageInstaller, RuntimeProvisioner, UpdateScheduler, DownloadEngine, UpdateApplier, GogFinalizer, Launcher, EmuSession, SteamScanner, ClientUpdater, MediaSync (plan grafik, pobieranie awaryjne, klient `es-imgdec`) |
| `es_cli_qt` | lib | app, Qt6::Quick | modele, ImageProvider, most Asio ↔ Qt, przekierowanie cache Qt do `<root>/data` |
| `es_ui` | moduł QML `EmuStart` (statyczny) | Qt6::Quick, cli_infra | modele biblioteki (`LibraryModel`, `SourcesModel`), `AppState` (profil pulpit/TV), widoki, `Theme` z tokenów marki, mapowanie wejścia `Input` |
| `es-client` | exe | cli_qt, es_ui | `main` |
| `es-launcher` | exe | common, cli_infra | podmiana programu klienta (`--apply`, `--recover`) z cofaniem |
| `es_tests_*` | testy | – | `unit_<lib>`, `api`, `qml`, `integration`, `perf`, `portability` (etykiety `fast` / `full`) |

```
es_common ◄─ es_crypto ◄─ es_manifest            es_api ◄─ (wszystkie)
     ▲            ▲            ▲                    ▲
     └── es_net ──┘            │                    │
server: srv_domain ◄─ srv_infra ◄─ {srv_gog, srv_emu, srv_media, srv_gog_adopt} ◄─ srv_app ◄─ srv_http ◄─ srv_admin_ipc ◄─ es-server
        es-extract, es-imgdec (osobne procesy)
admin:  es_admin_core ◄─ es_admin_ui ◄─ es-admin (+ es_ui);  es_admin_cli ◄─ es-admin-cli
client: cli_domain ◄─ cli_infra ◄─ cli_app ◄─ cli_qt ◄─ es-client (+ es_ui)
        cli_emu ◄──────────────────┘
        es-launcher: es_common, es_cli_infra
```

Reguły:
- `*_domain`, `es_manifest`, `es_cli_emu` i `es_cli_app` nie linkują Qt ani SQLite. Wyjątek: `cli_app` korzysta z SQLite przez interfejsy z `infra`.
- `srv_gog`, `srv_emu`, `srv_media` i `srv_gog_adopt` nie zależą od siebie nawzajem.
- `es_api` zależy tylko od Boost.JSON.
- `es-admin` nie zawiera logiki biznesowej; każdą operację wykonuje serwer.

## 8. Układ katalogów

**Repozytorium**
```
/CMakeLists.txt  CMakePresets.json  vcpkg.json  vcpkg-configuration.json  .clang-format  .clang-tidy
/cmake/                 toolchain, opcje ostrzeżeń, sanitizery
/libs/{common,crypto,manifest,api,net,catalog}/{include,src,tests}
/server/{domain,infra,gog,emu,media,gog_adopt,app,http,admin_ipc,main,helpers}/
/server/data/           systems.json, emulators.json (z regułami stanów zapisu), cores.json, extras-rules.json,
                        redist-allowlist.json (dane, nie kod)
/admin/                 es-admin (panel lokalny)
/client/{domain,emu,infra,app,ui,main,launcher}/   ui = moduł QML `EmuStart` (es_ui): modele Qt + client/ui/qml
/tests/{integration,perf,qml,portability,fixtures}/   fixtures: mini-GOG, mini-archiwum GogGui, ROM-y syntetyczne
/tools/                 generator archiwum testowego, generator biblioteki (51 tys. i 100 tys. gier)
/docs/                  SPECIFICATION.md, ARCHITECTURE.md, adr/, spec/, db/, api/, plan/, security/
/.github/workflows/     ci.yml, full.yml, release.yml
```

**Dane serwera** (`<server_data>`, ścieżka z pliku konfiguracyjnego, poza udziałem; ADR 0016)
```
server.sqlite  secrets.bin  tls/  config/ (nasłuchy, strefa publiczna, UPnP, repozytorium wydań klienta)
store/chunks/<aa>/<bb>/<sha256>        chunk wytworzony przez serwer (emulatory, rdzenie, BIOS-y, klient)
store/manifests/<aa>/<sha256>.json     kanoniczne EsManifest
store/indexes/<aa>/<sha256>.json       kanoniczne EsIndex
store/chunksets/<version_id>.bin       posortowane 32-bajtowe sha256 chunków wersji
store/gog/                             magazyn GOG (opis niżej)
media/  quarantine/  tmp/  logs/
backup/                                kopie zapasowe bazy czekające na folder z panelu (6b-17); zapisy gier idą tam wprost z `saves/` (8-82)
```
Odtworzenie bazy z kopii (ręcznie): zatrzymać serwer; zmienić nazwy `server.sqlite`, `server.sqlite-wal` i `server.sqlite-shm`
w katalogu bazy; wypakować tam `server.sqlite` z `emustart-<data>Z.zip`; uruchomić serwer. Kopia nie zawiera `secrets.bin` ani `tls/`:
na innym komputerze trzeba ponownie zalogować GOG, wpisać dane Google i połączyć urządzenia.
**Biblioteka serwera** (lokalny wolumin serwera, macierz; ADR 0016):
```
<server_data>\store\gog\                magazyn GOG: archiwum GogGui przeniesione przy przejęciu (pisze tylko serwer, poza udziałem)
  archive.json (format es-server-gog-store)  es-server.lock
  chunks/<ab>/<cd>/<md5c>               chunki zlib z CDN GOG; SHA-256 w bazie (chunk_md5c)
  manifests/depot|dep/…  products/…  extras
<rom_root>\<katalog ROM-ów>\          udział (u użytkownika <udział sieciowy>\ROMS\); ROM-y indeksowane na miejscu, tylko czytane, serwowane jako zakresy plików
```
Przed przejęciem archiwum leży w `<rom_root>\gog` (u użytkownika `<udział sieciowy>\GOG\`); po przejęciu ten katalog znika z udziału.

**Dane klienta** (ADR 0014): **wszystko w jednym wybranym katalogu `<root>`**, nic w `AppData`, rejestrze użytkownika ani w systemowym magazynie poświadczeń.
```
<root>/EmuStart.exe   app/   data/{client.sqlite, device.bin, keys.bin, manifests/, images/ (wszystkie grafiki), sessions/, logs/, cache/, tmp/, backup/}
<root>/games/   roms/   emulators/   cores/   bios/   saves/     (gry i ROM-y także w folderach z ustawień dir.games, dir.roms)
```
`device.bin` jest zaszyfrowany DPAPI w zakresie bieżącego użytkownika Windows, więc przeniesienie `<root>` na inny komputer albo do innego konta Windows wymaga ponownej rejestracji urządzenia; przeniesienie na inny dysk tego samego komputera działa bez zmian.

## 9. Pakiety vcpkg

- Wspólne: `boost-asio`, `boost-beast`, `boost-json`, `boost-url`, `openssl`, `zlib-ng[compat]`, `sqlite3`, `spdlog`, `catch2`, `re2`.
- Serwer: `libsodium` (argon2id, Ed25519), `libwebp`, `libjpeg-turbo`, `libpng`, `libarchive[lzma,zstd,bzip2]` (7z/zip, tylko w `es-extract`), `miniupnpc` (opcjonalne UPnP), `expat` albo inny parser XML bez encji zewnętrznych (DAT, LaunchBox), `boost-program-options`.
- Klient: `sdl3`, `libsodium` (Ed25519 w `es-launcher` i `ClientUpdater`). Qt 6 z instalatora lokalnie, `install-qt-action` w CI (ADR 0009). Do sprawdzenia w Etapie 2: obecność `sdl3`, `re2`, `miniupnpc` i obsługi 7z w `libarchive` w baseline.

## 10. Budżety wydajności

| Obszar | Budżet |
|---|---|
| Skala | biblioteka dziś ok. **51 tys.** gier; **cel projektowy 100 tys.** (zapas ok. 2×); wszystkie budżety poniżej podane dla 51 tys. i sprawdzane w CI także dla 100 tys. |
| Biblioteka | zimny start z cache ≤ 1,5 s (51 tys.) / ≤ 2,5 s (100 tys.); pełny sync w LAN ≤ 5 s (51 tys., 11 stron po 5000) / ≤ 10 s (100 tys.); przewijanie 60 FPS (klatka ≤ 16,7 ms, żadna > 32 ms) przy obu rozmiarach; RAM klienta ≤ 400 MB (51 tys.) / ≤ 500 MB (100 tys.), z czego obrazy ≤ 256 MB |
| Grafiki u klienta (dysk) | na grę: okładka `orig` ≤ 2000 px ok. 0,4 MB, logo ok. 0,15 MB, tło `w1920` ok. 0,35 MB, miniatury ok. 0,05 MB, razem ok. 0,95 MB; **51 tys. gier: ok. 35–45 GiB**, 100 tys.: ok. 70–90 GiB (dolna granica: nie każda gra ma logo i tło); tła 4K (`w3840`, ok. 1,2 MB): dodatkowo ok. 40 GiB dla 51 tys.; same miniatury ok. 2,5 GiB (51 tys.) |
| Zdarzenia | delta ≤ 64 KB, łączenie co 250 ms; postęp na ekranie ≤ 4 Hz; raport do serwera ≤ 0,2 Hz |
| `/updates/check` | 1000 pakietów ≤ 50 ms na serwerze; żądanie ≤ 256 KiB; odpowiedź ≤ 160 KiB (C-4) |
| Manifest | parsowanie i walidacja 100 tys. plików ≤ 300 ms; diff 500 tys. plików ≤ 1 s i ≤ 200 MB RAM; typowa gra (50 tys. plików) ≤ 100 ms |
| Pobieranie | ≥ 110 MB/s na klienta w 1 GbE; ≥ 800 MB/s lokalnie na SSD; ≥ 8 jednoczesnych urządzeń; pamięć ≤ `workers × inflight × 2 MiB` |
| Odporność | kill w dowolnym momencie: utrata ≤ 1 chunka na wątek; podmiana bez stanu pośredniego widocznego dla gry; aktualizacja programu z rollbackiem |
| Wczytywanie GOG | weryfikacja + SHA-256 ≥ 300 MB/s na rdzeń; ≤ 1 żądanie/s do API GOG; ≤ 4 połączenia CDN |
| Przejęcie GogGui | weryfikacja + SHA-256 ≥ 100 MB/s z dysku lokalnego; bez zapisu danych; API serwera p99 ≤ 100 ms w trakcie |
| Indeksowanie ROM-ów | cel: 100 tys. gier, 400 tys. wariantów, 500 tys. obiektów plików, 1 mln ścieżek (ADR 0021); ponowny skan 1 mln niezmienionych ścieżek ≤ 60 s (tylko metadane); pierwsze hashowanie ≥ 100 MB/s, każdy obiekt raz; chunki ROM-ów w `chunksets` (48 B na chunk), nie w tabeli `chunks`; serwowanie zakresów z weryfikacją SHA-256 ≥ 110 MB/s na klienta |
| Uruchamianie | od potwierdzenia do `CreateProcessW` ≤ 300 ms (z nakładką konfiguracji ≤ 50 ms) |
| Pamięć serwera | ≤ 512 MB przy 5 mln chunków (zbiory chunków w mmap, nie w słownikach) |

## 11. Indeks API i zdarzeń

Pełne kontrakty: `docs/api/openapi.yaml` (sieć), `docs/api/admin-local.yaml` (panel lokalny), `docs/api/events.md`. Prefiks `/api/v1`; błędy `application/problem+json` z `code` z `ErrorCode`. Strefy: `private` (LAN, Tailscale, loopback) i `public` (osobny port, domyślnie wyłączony), ADR 0007.

| Trasa (sieć) | Opis |
|---|---|
| `GET /info` | bez autoryzacji: `server_id`, `api: 1`, `zone`; w strefie prywatnej też nazwa, wersja, `features`, SPKI (informacyjnie) |
| `POST /devices/enroll`, `POST /devices/enroll/poll` | rejestracja: jednorazowy kod albo login + hasło (6b-16); w strefie publicznej domyślnie wyłączona |
| `POST /auth/token`, `POST /auth/logout` | `device_token` → `access_token` (1 h) |
| `GET /devices`, `DELETE /devices/{id}` | urządzenia konta |
| `GET /devices/pending`, `POST /devices/pending/{id}/decision` | zatwierdzanie urządzeń, rola `admin`, strefa prywatna (jedyna operacja administracyjna w kliencie) |
| `GET /library?since=&cursor=&limit=` | jedna biblioteka dla wszystkich kont, delty po `rev`; `reset` przy `since` starszym niż horyzont (C-8, C-22) |
| `GET /games/{id}` | szczegóły, opis w blokach i źródło, media, pakiety, języki, DLC, dane konta |
| `GET /games/{id}/runtime[?variant=]`, `PUT /me/games/{id}/emulator`, `PUT /me/systems/{id}/emulator` | wybór emulatora |
| `PUT /me/games/{id}/variant`, `GET/PUT /me/preferences` | wariant ROM-u na koncie i preferencje regionów i języków (ADR 0021) |
| `GET /runtime/packages` | wszystkie emulatory, rdzenie i BIOS-y do automatycznej instalacji (ADR 0018) |
| `GET /me/media-plan`, `PUT /devices/me/media` | lokalna kopia grafik u klienta: co i skąd pobrać, co urządzenie ma (ADR 0020) |
| `PUT /me/games/{id}/favorite` | ulubione (C-26); niezbudowane, zastępuje je kolekcja „Ulubione” na koncie |
| `GET/PUT /me/art-choices` | wybór grafik u dostawców, bez plików i kluczy API (ADR 0020) |
| `POST /me/series/lookup` | serie i daty gier ze Steama, rozpoznane przez serwer po numerze i tytule (8-58) |
| `GET/PUT /me/series` | serie gier i serie nadrzędne rozpoznane przez serwer w IGDB i Wikidacie, a gry Steam także przez klienta w Wikidacie, poprawki konta (7-7c) |
| `GET/PUT /me/collections` | kolekcje gracza, zmiana po zmianie (7-7b) |
| `GET/PUT /me/settings` | ustawienia gracza wspólne dla jego urządzeń (6d-2) |
| `GET /media/{sha256}?v=` | grafiki niezmienne (`immutable`), wariant `MediaVariant` (C-16) |
| `GET /packages/{pkg}/index` | bieżący EsIndex (ETag) |
| `GET /manifests/{sha256}` | EsManifest (niezmienny), tylko z wersji `current`/`retiring` |
| `GET /packages/{pkg}/v/{index_sha256}/chunks/{sha256}` | chunk; 410 `version_gone`, 404 `chunk_not_in_version` |
| `POST /updates/check` | które pakiety mają inny `index_sha256` (`changed`, `gone`) |
| `GET /client/release` | podpisane wydanie klienta (ADR 0015) |
| `PUT /devices/me/installs/{pkg}`, `PUT /devices/me/jobs/{id}`, `PUT /devices/me/steam` | raporty informacyjne |
| `POST /me/sessions` | czas gry (idempotentnie, C-9) |
| `GET /events` | WebSocket |

Panel lokalny (`admin-local.yaml`, named pipe, ADR 0019): `/admin/users`, `/admin/enroll-codes`, `/admin/enroll-requests`, `/admin/devices`, `/admin/gog/*`, `/admin/gog/adopt*`, `/admin/library-roots*` (z `scan`), `/admin/games/{id}/variants`, `/admin/variants/{id}/move`, `/admin/extras/{pid}`, `/admin/descriptions/{game_id}`, `/admin/media/{game_id}`, `/admin/dats`, `/admin/bios`, `/admin/emulators/*` (z `approve`, `reject`, `revoke`), `/admin/jobs`, `/admin/settings`, `/admin/secrets`, `/admin/events`. Żądanie `/admin/*` przez TCP → 404. Motywy: brak tras (odłożone, ADR 0008).

| Zdarzenie (sieć) | Odbiorca | Koszt |
|---|---|---|
| `auth {access_token}` | klient → serwer | O(1) |
| `hello {server_id, server_rev, api, heartbeat_s, device_id, user, zone, token_expires_at}` | połączenie | O(1) |
| `library.delta {from_rev, rev, upserts, deletes}` | wszyscy | O(zmienione), ≤ 64 KB |
| `library.resync_hint {rev, reason}` | wszyscy | O(1) |
| `game.changed {id, fields}` | wszyscy | O(1) |
| `media.changed {game_id, kind, sha256}` | wszyscy | O(1) |
| `device.enroll_requested {request_id, login, device_name}` | konta `admin` (strefa prywatna) | O(1) |
| `device.revoked {device_id}` | urządzenie | O(1) |
| `ping` / `pong` | wszyscy | co 30 s |

`job.progress` i `gog.auth_required` trafiają tylko do panelu lokalnego (`/admin/events` po pipe). Serwer **nie** wysyła zdarzeń „aktualizacja dostępna”. Aktualizacje inicjuje klient (ADR 0002).

## 12. Koncepcje do odtworzenia (nowym kodem)

Szczegóły i lokalizacje: `docs/etap0/AUDYT-*.md`.
- **Ścieżki i sekrety:** `safe_rel`/`safe_join` (`depot_archive.py:88, 119`, `gogarchive.py:61–95`), `strip_secrets`.
- **Weryfikacja chunka i GOG:** `check_chunk_bytes` (`depot_archive.py:181`), semantyka `diff_manifests` (`:247`), klucz grupy depotu (`:391–400`), konwersja v1 (`app.py:3868–4177`), klasyfikator extras (`app.py:1922–1926, 2044`, rozszerzony o łatki, patche i instalatory).
- **Struktury i GC:** ChunkSet (`gogarchive.py:258–327`), GC po referencjach.
- **Sieć:** `_near` (adresy prywatne + Tailscale), port publiczny z UPnP, limitem połączeń i blokadami (`public.py`, `serwer-emustart.md:122–124`), `_local_ui` jako wzorzec dostępu wyłącznie lokalnego (zastąpiony named pipe, ADR 0019).
- **Klient i uruchamianie:** finalizacja z allowlistą (bez stałego pomocnika), `keep` przy aktualizacji emulatora (`installer.py:308–311`), szablony argumentów (`emulators.py:21–41`), domyślne rdzenie `CORES` (`emucatalog.py:94–109`), nawigacja warstwowa i przestrzenna, budżet obrazów.
- **Grafiki:** LaunchBox (`launchbox.py:32–34`, `metadata.py:452–484`).
