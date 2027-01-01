# Schemat SQLite serwera (`server.sqlite`)

Stan: Etap 1, rewizja 2026-11-25 (z PODSUMOWANIE częściami 7–8); utwardzenie z przeglądu bezpieczeństwa Etapu 3.0 (2026-11-30, niżej „Utwardzenie 3.0”). `PRAGMA journal_mode=WAL; foreign_keys=ON; synchronous=NORMAL; application_id=0x45534E31` („ESN1”). Migracje tylko do przodu, wersja w `PRAGMA user_version`, jeden zapisujący. Czas: `INTEGER` ms UTC. Hashe: `BLOB(32)`. Enumy: `TEXT` z nazwą z `docs/spec/enums.md`, `CHECK` generowany z X-macro (C-10; typ podany w komentarzu `-- Enum`). Sekrety nie trafiają do bazy (`secrets.bin`, ADR 0001). Baza leży w `<server_data>` na dysku serwera (ADR 0016).

## Konta i urządzenia
```
users(id INTEGER PK, login TEXT UNIQUE NOT NULL, pw_hash TEXT NOT NULL,
      role TEXT NOT NULL,                              -- UserRole; brak praw per konto (ADR 0018)
      steam_id64 TEXT NULL UNIQUE,                     -- osobne konto Steam per konto EmuStart (Q4)
      created_at INTEGER NOT NULL, disabled_at INTEGER)
devices(id INTEGER PK, user_id → users ON DELETE CASCADE, name TEXT,
        state TEXT,                                    -- DeviceState
        token_hash BLOB UNIQUE, created_at NOT NULL, last_seen, revoked_at)  IDX(user_id)
access_tokens(token_hash BLOB PK, device_id → devices ON DELETE CASCADE, expires_at NOT NULL) WITHOUT ROWID  IDX(expires_at)
enroll_codes(id INTEGER PK, code_hash BLOB UNIQUE NOT NULL, user_id → users ON DELETE CASCADE,
             created_by TEXT NOT NULL,                 -- local:<SID|uid> (panel lokalny, ADR 0019)
             created_at NOT NULL, expires_at NOT NULL, used_at, vault_transfer TEXT)  -- C-7, A4-12
enroll_pending(id INTEGER PK, user_id → users ON DELETE CASCADE, device_name, poll_hash BLOB UNIQUE NOT NULL,
               peer_addr TEXT, zone TEXT,              -- NetworkZone
               created_at NOT NULL, expires_at NOT NULL, decided_at, decided_by TEXT NULL, allowed INTEGER NULL,
               device_id NULL → devices ON DELETE SET NULL, token_issued_at)  -- C-7, T-02
google_links(user_id PK → users ON DELETE CASCADE,     -- konto połączone z Google (6b-16)
             sub TEXT UNIQUE NOT NULL,                 -- stały identyfikator Google; email tylko do wyświetlenia
             email TEXT NOT NULL, linked_at NOT NULL)
web_invites(id INTEGER PK, email TEXT UNIQUE NOT NULL, user_id NULL → users ON DELETE CASCADE,  -- NULL = nowe konto
            token_hash BLOB UNIQUE NOT NULL, created_at NOT NULL, expires_at NOT NULL)
auth_throttle(zone TEXT, addr TEXT, login TEXT,        -- '' = licznik tylko po adresie; zone = NetworkZone
              fails, window_start, blocked_until, block_level  -- INTEGER NOT NULL DEFAULT 0 (wszystkie cztery)
              PK(zone, addr, login)) WITHOUT ROWID      -- T-05; poziom podwaja blokadę w strefie publicznej
```
- Każde żądanie sprawdza `devices.state`, `users.disabled_at` i rolę **bez pamięci podręcznej** (R3-07: unieważniony
  token odrzucony już w następnym żądaniu; decyzja użytkownika 2026-11-30, zastępuje wcześniejsze „cache ≤ 5 s”).
  Unieważnienie urządzenia usuwa jego `access_tokens` (T-06).

### Utwardzenie 3.0 (przegląd bezpieczeństwa, 2026-11-30)
- Triggery: `devices_revoke_tokens` (ustawienie `revoked_at` albo `state` inny niż `active` → usuwa `access_tokens`
  urządzenia) i `users_disable_tokens` (ustawienie `disabled_at` → usuwa tokeny wszystkich urządzeń konta). Tokeny
  znikają w tej samej transakcji, nie zależą od kodu ścieżki 3b.
- Każda kolumna SHA-256 (`*sha256`, `token_hash`, `code_hash`, `poll_hash`) ma `CHECK(length(kol) = 32)`; NULL dalej
  dozwolony tam, gdzie kolumna jest nullable. MD5, SHA-1 i `source_digest` bez tej kontroli.
- Plik bez `application_id` serwera (wersja > 0), z ujemną wersją albo z tabelami przy wersji 0 nie jest migrowany
  (`foreign_database`), bez żadnej zmiany w pliku; WAL włączany dopiero po tej kontroli. Wersja czytana ponownie
  wewnątrz transakcji każdej migracji.
- Ograniczenia zgodne z kontraktem API: `users.login` 3–32 znaki `[a-z0-9._-]`; `devices.name`
  i `enroll_pending.device_name` `NOT NULL`, 1–64 znaki; `devices`: `revoked_at` tylko przy `state = 'revoked'`.
  `user_system_choice` i `user_game_choice` kasowane razem z kontem (`ON DELETE CASCADE`).
- Otwarcie odrzuca nazwę pustą, `:memory:` i URI `file:`, nie podąża za dowiązaniem symbolicznym
  (`SQLITE_OPEN_NOFOLLOW`) i sprawdza, że `foreign_keys` faktycznie jest włączone. ACL pliku bazy: ścieżki 3c/3d.
- Pierwsze konto `admin` tworzy wyłącznie panel lokalny (ADR 0019, T-08). Sieciowe API nie ma trasy tworzącej konto.
- Logowanie GOG (`login_id`, `state` OAuth) trzymane w pamięci procesu; restart unieważnia rozpoczęte logowanie.

## Biblioteka, metadane, opisy, grafiki
```
games(id INTEGER PK, source TEXT NOT NULL,             -- GameSource
      system_id TEXT NULL → systems, title, sort_title, year,
      flags INTEGER NOT NULL DEFAULT 0,                -- bitmaska GameFlag (C-11)
      cover_sha256 BLOB NULL,                          -- domyślna okładka, zdenormalizowana (C-11)
      rev INTEGER NOT NULL, updated_at, deleted INTEGER DEFAULT 0,
      launchbox_id INTEGER NULL,                       -- pozycja w bazie LaunchBox (8-11)
      main_id INTEGER NULL → games)                    -- gra, w której to wydanie jest wersją; NULL = na liście samo
      IDX(rev), IDX(source, sort_title), IDX(system_id, sort_title), IDX(main_id)
game_ext_ids(game_id → games, source TEXT, ext_id TEXT, PK(source, ext_id)) WITHOUT ROWID  IDX(game_id)
game_meta(game_id PK → games, developer, publisher, genres_json, release_date, serial, players)
descriptions(game_id → games, source TEXT,             -- DescriptionSource
             lang TEXT, text_raw, text_resolved,       -- surowe dane źródła, tylko do diagnostyki, nigdy do klienta
             blocks_json TEXT,                         -- zsanityzowany wynik (bloki DescriptionBlockType), jedyne źródło API (T-63)
             ref_state TEXT,                           -- DescriptionRefState
             resolved_from TEXT NULL, fetched_at,
             checked_at,                               -- migracja 0013: NULL dla GOG = pobierz ponownie przy sprawdzeniu
             PK(game_id, source, lang)) WITHOUT ROWID
description_choice(game_id PK → games, source TEXT NULL)        -- nieużywana (8-82); kolejność: manual > gog > steam > launchbox > igdb
description_match(game_id PK → games ON DELETE CASCADE, title, launchbox_id NULL)
                                                       -- 8-70, migracja 38; dopasowanie poprawione przez administratora
release_fix(game_id PK → games ON DELETE CASCADE, target_id NULL → games ON DELETE CASCADE)
                                                       -- 8-75, migracja 39; miejsce wydania od administratora, NULL = osobna gra
launchbox_names(platform, key, id, name, year NULL, PK(platform, key, id)) WITHOUT ROWID
                                                       -- 8-70; nazwy główne i dodatkowe z bazy LaunchBox, tylko do wyszukiwania
media(id PK, sha256 BLOB UNIQUE, mime, w, h, animated, bytes, rel_path)    -- tylko wynik ponownego kodowania (T-66)
media_variants(media_id → media, variant TEXT,         -- MediaVariant
               sha256 BLOB, rel_path, PK(media_id, variant))
game_media(game_id → games, kind TEXT,                 -- MediaKind
           media_id → media, source TEXT,              -- MediaSource
           fetched_by INTEGER NULL → users ON DELETE SET NULL,   -- NULL = zadanie serwera
           is_default INTEGER, PK(game_id, kind, media_id))
art_choice(rev INTEGER PK AUTOINCREMENT, user_id NOT NULL,      -- 0 = wspólny wybór automatyczny; usuwa wyzwalacz users_delete_art
           target TEXT NOT NULL,                            -- klucz gry albo sys:<id>
           kind TEXT, animated INTEGER, provider TEXT NULL, -- ArtProvider; NULL = wybór cofnięty
           ref TEXT NOT NULL, UNIQUE(target, kind, animated, user_id))   -- 7-3, ADR 0020
user_collections(rev INTEGER PK AUTOINCREMENT, user_id → users ON DELETE CASCADE,
                 name TEXT, game TEXT, member INTEGER,          -- member 0 = gra usunięta z kolekcji, żeby inne urządzenia to odebrały
                 UNIQUE(user_id, name, game))                   -- 7-7b, migracja 27; indeks (user_id) do odczytu po rev
user_settings(user_id → users ON DELETE CASCADE, key TEXT, value TEXT, PK(user_id, key)) WITHOUT ROWID
                                                                -- 6d-2, migracja 31; ≤ 64 klucze i 384 KiB na konto, znaczenie zna klient
user_secret_vaults(user_id PK → users ON DELETE CASCADE, vault_id TEXT, revision INTEGER,
                 envelope TEXT NULL)                            -- 8-64, migracja 37; zaszyfrowane klucze gracza, NULL = usunięte
game_series(rev INTEGER PK AUTOINCREMENT, user_id NOT NULL,     -- 0 = wspólny wynik automatyczny; usuwa wyzwalacz users_delete_series
            target TEXT NOT NULL,                               -- klucz gry albo series:<nazwa>
            series TEXT NULL,                                   -- tablica JSON; NULL = wpis cofnięty, [] = bez serii (nadrzędnych)
            grps TEXT NOT NULL,                                 -- tablica JSON: światy i marki gry
            released INTEGER NOT NULL,                          -- premiera oryginału, sekundy UTC
            UNIQUE(target, user_id))                            -- 7-7c; najwyżej 20 000 serii na user_id
igdb_search(game TEXT PK, retry_at INTEGER NULL) WITHOUT ROWID   -- 8-56, migracja 35: gry, o które serwer już pytał IGDB; 8-83, migracja 40: wszystkie jeszcze raz (tła);
                                                                -- NULL = rozpoznana, inaczej kiedy zapytać ponownie
igdb_titles(game TEXT PK, title, asked_at) WITHOUT ROWID         -- 8-58, migracja 36: gry Steam, o które pytali klienci (≤ 20 000);
                                                                -- usunięcie kasuje też wynik w game_series i igdb_search
save_versions(id PK AUTOINCREMENT, user_id → users ON DELETE CASCADE,
              game TEXT, family TEXT, core TEXT, slot INTEGER, kind TEXT, -- klucz paczki; id = numer wersji
              device_id NULL → devices ON DELETE SET NULL, saved_at INTEGER,
              file_count INTEGER, size INTEGER, files_json TEXT)  -- 6c-1, migracja 28; IDX(user_id, game, family, core, slot, kind, id), IDX(device_id)
save_chunks(user_id → users ON DELETE CASCADE, sha256 TEXT, size INTEGER, used_at INTEGER,
            PK(user_id, sha256)) WITHOUT ROWID                 -- plik `<server_data>/saves/<user_id>/<aa>/<sha256>`
save_refs(version_id → save_versions ON DELETE CASCADE, user_id INTEGER, sha256 TEXT,
          PK(version_id, sha256)) WITHOUT ROWID                -- IDX(user_id, sha256); kawałek bez wpisu znika po dobie
save_slots(user_id → users ON DELETE CASCADE, game TEXT, slot INTEGER, at INTEGER,
           PK(user_id, game)) WITHOUT ROWID                    -- 6c-3, migracja 29: slot, w którym gracz gra
user_media_choice(user_id → users ON DELETE CASCADE, game_id → games, kind TEXT, media_id → media,
                  PK(user_id, game_id, kind)) WITHOUT ROWID            -- ADR 0020
change_log(rev INTEGER PK AUTOINCREMENT, entity TEXT, entity_id INTEGER, op TEXT,
           UNIQUE(entity, entity_id))                  -- C-8: jeden wiersz na encję
```
- `change_log`: przy zmianie usuń stary wiersz `(entity, entity_id)` i wstaw nowy z nowym `rev`. Rozmiar ≤ liczba encji, `since` kosztuje O(zmienione).
- Gry `deleted = 1` czyszczone po `library.tombstone_days` (domyślnie 90). Potem `settings['library.min_rev']` = najmniejszy `rev` po czyszczeniu; `since < library.min_rev` → `reset = true` (C-8).
- Przywrócenie bazy z kopii (8-101): numery w `change_log`, `art_choice`, `game_series` i `user_collections` oraz ich liczniki rosną o bieżący czas w ms, a `library.min_rev` = najwyższy `rev` dziennika.
- Zmiana `games.flags` lub `cover_sha256` podnosi `games.rev` i wpis w `change_log`.

## Pakiety i magazyn treści
```
packages(id TEXT PK, kind TEXT NOT NULL,               -- PackageKind
         game_id NULL → games, title,
         current_version_id NULL → package_versions)                  IDX(game_id), IDX(kind)
package_versions(id INTEGER PK, package_id → packages, index_sha256 BLOB UNIQUE NOT NULL,
                 label TEXT, source_json TEXT,
                 state TEXT NOT NULL,                  -- VersionState
                 created_at, committed_at, retire_after, revoked_at NULL)
                 IDX(package_id, state), IDX(state, retire_after)
version_units(version_id → package_versions ON DELETE CASCADE, unit_key TEXT, manifest_sha256 BLOB,
              PK(version_id, unit_key)) WITHOUT ROWID                 IDX(manifest_sha256)
manifests(sha256 BLOB PK, files INTEGER, size INTEGER, chunks INTEGER, rel_path TEXT) WITHOUT ROWID
chunks(sha256 BLOB PK, size INTEGER, csize INTEGER, comp TEXT,  -- ChunkCompression
       loc_kind TEXT NOT NULL,                        -- ChunkLocation: store | gog_chunk | root_file | sfc_slice (ADR 0016)
       loc_file_id INTEGER NULL → file_objects,       -- root_file: tylko extras GOG; chunki ROM-ów mają lokalizację w chunksets (ADR 0021)
       loc_offset INTEGER NULL,                       -- root_file: offset zakresu w pliku; sfc_slice: offset w kontenerze (comp = none)
       verified_at INTEGER,
       loc_sfc BLOB NULL → sfc_containers) WITHOUT ROWID   IDX(loc_file_id), IDX(loc_sfc)  -- migracja 0003; sfc_slice ⇔ loc_sfc i loc_offset
sfc_containers(sha256 PK, size, chunks BLOB)                  -- migracja 0003: kontener SFC = SHA-256 rozpakowanej treści; chunks = SHA-256 jego chunków gog_chunk po kolei
gog_verify_state(id PK CHECK = 1, scanned_at, orphan_files, orphan_bytes, bad_total, last_bad_at, micro_deleted, micro_bytes)  -- migracja 0005 (5b-4a): jeden wiersz, wynik przeglądu katalogów magazynu GOG i licznik napraw; IDX chunks(loc_kind, verified_at); migracja 0006 (5b-4b): usunięte mikrochunki GogGui
chunk_md5c(md5c BLOB, csize INTEGER, size INTEGER, sha256 BLOB NOT NULL,
           PK(md5c, csize, size)) WITHOUT ROWID       -- GOG: MD5 skompresowanego = nazwa pliku w <gog_root>/chunks/ab/cd/ (T-47)
           IDX(sha256)                                -- migracja 0002: serwowanie i GC `gog_chunk` po SHA-256
gc_runs(id PK, started_at, phase TEXT, frozen_list_path TEXT, finished_at, error)
```
- Lokalizacja chunka: `store` = `<server_data>/store/chunks/<aa>/<bb>/<sha256>` (emulatory, rdzenie, BIOS-y, wydania klienta); małe pliki GOG z `sfcRef` = wycinek rozpakowanego kontenera SFC (lokalizacja `sfc_slice`: kontener `loc_sfc` + `loc_offset` + `size`, migracja 0003, ADR 0016); `gog_chunk` = `<gog_root>/chunks/<ab>/<cd>/<md5c>` (plik chunka GOG w przejętym archiwum, bez kopii); `root_file` = zakres `[loc_offset, loc_offset + size)` pliku z `file_objects` (ROM-y i extras GOG, bez kopii). Ten sam SHA-256 w kilku miejscach: jedna lokalizacja wystarcza, pierwsza znaleziona.
- Przynależność chunka do wersji: `store/chunksets/<version_id>.bin` (posortowane 32-bajtowe klucze, SHA-256 pliku w `package_versions.source_json`). Tabela `version_chunks` (plan B) odrzucona po benchmarku z Etapu 3 (ADR 0003, 2026-12-01).
- Usunięta kolumna praw pakietu (ADR 0018). Każde konto pobiera każdy pakiet.
- `revoked_at`: wersja wycofana natychmiast (`revoke now`, T-86), stan `retired` bez okresu łaski.
- `retire_after` = największa liczba 64-bitowa: poprzednia wersja emulatora samodzielnego, trzymana do następnej aktualizacji (8-45).
- GC nie usuwa chunków z wersji `current`, `staging`, niewygasłych `retiring` ani objętych aktywną dzierżawą odczytu (T-87). GC usuwa pliki tylko w `store` i w magazynie GOG (`gog_chunk`, zastąpione manifesty i extras w `<gog_root>`), **nigdy w korzeniach ROM-ów**.

## GOG
```
gog_account(id INTEGER PK CHECK(id=1), gog_user_id TEXT, state TEXT,   -- GogAccountState
            token_secret_ref TEXT, updated_at)
gog_products(product_id TEXT PK, title, kind TEXT, base_product_id TEXT NULL, owned INTEGER,
             generation INTEGER, check_slot INTEGER, next_check_at INTEGER, last_checked_at,
             current_build_id TEXT NULL, last_error TEXT, slug TEXT NULL,
             download_choice TEXT NULL CHECK IN ('always','never'),
             plan_download_bytes INTEGER NULL, plan_reused_bytes INTEGER NULL, plan_total_bytes INTEGER NULL) WITHOUT ROWID  -- migracja 0010/0015: POBIERZ / plan aktualizacji
             IDX(next_check_at), IDX(base_product_id)    -- slug: migracja 0008 (5b-5), nazwa folderu extras
gog_extras_folder(id PK CHECK = 1, path TEXT, set_at)  -- migracja 0008 (5b-5): folder extras wybrany przez administratora
gog_media(product_id TEXT, kind TEXT, url TEXT, media_id → media, PK(product_id, kind)) WITHOUT ROWID  -- migracja 0009 (5b-6): adres grafiki GOG już w magazynie
gog_builds_seen(product_id, os TEXT, build_id TEXT, generation, date_published, branch TEXT NULL,
                state TEXT, PK(product_id, os, build_id)) WITHOUT ROWID       -- os zawsze 'windows'
gog_extras(product_id, extra_id TEXT, name, type, size, md5 BLOB NULL,
           class TEXT,                                 -- ExtrasClass
           decision TEXT,                              -- ExtrasDecision; migracja 0011: `pending` zamiast `exclude_auto`
           admin_override INTEGER DEFAULT 0,
           unavailable INTEGER DEFAULT 0,              -- migracja 0012: GOG nie wydaje pliku; zerowane ręcznym pobraniem gry
           PK(product_id, extra_id)) WITHOUT ROWID
gog_extra_files(product_id, extra_id TEXT, file_id TEXT, api_size, name TEXT, object_id → file_objects,
                chunks BLOB, PK(product_id, extra_id, file_id)) WITHOUT ROWID  -- migracja 0004: plik extras w <gog_root>/extras/<pid>/<name>; chunks = SHA-256 chunków 1 MiB po kolei; api_size z API (zaokrąglony)
gog_redist(dep_id TEXT PK, package_id → packages, updated_at) WITHOUT ROWID
gog_game_redist(product_id, dep_id, PK(product_id, dep_id)) WITHOUT ROWID
```
- `gog_products` (5a-3): wiersz dla każdego produktu z listy posiadanych; zniknięty z konta → `owned = 0`, wiersz
  i pobrane wersje zostają. `kind`: `game`, `dlc`, `pack`, `other`, `unavailable` (brak w API GOG); `NULL` =
  metadane jeszcze nie pobrane. `base_product_id` DLC = gra, której lista DLC go wymienia. `check_slot` w minutach
  okresu `gog.check_interval` (`SHA-256(pid) mod okres`); `next_check_at` przesuwa takt harmonogramu w chwili
  kolejkowania `gog_check`. Sprawdzane są tylko gry (`kind = game`); DLC mają depoty w buildzie gry.
- `gog_builds_seen.state`: `NULL` = widziany; `new` = wybrany build inny niż `current_build_id`, do pobrania (5a-4); `ingested` = pobrany do magazynu (wersja `current` pakietu `gog:<pid>`). Migracja 0014 (5c-22): aktualne buildy z powrotem `new` — przebudowa manifestów z opisem chunków z magazynu.

## Korzenie biblioteki (ADR 0016)
```
library_roots(id INTEGER PK, kind TEXT NOT NULL,       -- LibraryRootKind: gog (≤ 1) | roms
              path TEXT UNIQUE NOT NULL,              -- kanoniczna ścieżka lokalna: gog = <server_data>\store\gog, roms np. <rom_root>\…
              label TEXT, system_hint TEXT NULL, io_threads INTEGER DEFAULT 2,
              scan_interval_h INTEGER DEFAULT 24,     -- roms: okresowe wykrywanie nowych plików
              created_at, last_scan_at,
              unknown_json TEXT NULL)                 -- roms: foldery bez rozpoznanego systemu (6b-4, migracja 0016)
file_objects(id INTEGER PK, vol_serial INTEGER, file_id BLOB(16),   -- FILE_ID_INFO: jeden obiekt = jeden plik NTFS (hardlinki razem, ADR 0021)
             size, mtime_ns, links INTEGER,          -- NumberOfLinks
             sha256 BLOB, crc32 INTEGER, sha1 BLOB, inner_json TEXT,
             state TEXT,                             -- RootFileState: ok | changed | missing (+ suspicious w flags)
             flags INTEGER DEFAULT 0, indexed_at,    -- bit 0 = suspicious: link spoza korzeni (THREAT-MODEL)
             UNIQUE(vol_serial, file_id))             IDX(sha256), IDX(state)
root_file_paths(id INTEGER PK, root_id → library_roots, rel_path TEXT,
                object_id → file_objects, seen_at,
                UNIQUE(root_id, rel_path))            IDX(object_id)        -- ROM-y i extras GOG na miejscu; wiele ścieżek → jeden obiekt
```
- Biblioteka serwera to jego lokalne katalogi (PODSUMOWANIE część 8). Nic nie jest kopiowane do `<server_data>`.
- Korzeń `gog` (`<server_data>\store\gog`, zakładany przy pierwszym POBIERZ; przejmowanie archiwum GogGui usunięte w 5d-5, migracja 0017) jest magazynem GOG serwera: serwer zapisuje tam nowe chunki, manifesty GOG i extras, a GC usuwa dane zastąpione. Jedynym piszącym jest serwer (`archive.json` z formatem `es-server-gog-store`, plik `es-server.lock`).
- Korzenie `roms` są tylko czytane. `rom_index` (6b-4) najpierw szybko skanuje korzeń samym listingiem katalogów: nowe ścieżki i obiekty (bez sum, `state = changed`), hardlink do znanego obiektu (`vol_serial`, `file_id`) dopisuje tylko ścieżkę, zmieniony `size`/`mtime_ns` → `changed` z wyczyszczonymi sumami; gry `emu` i wersje z nazw folderów i plików (reguły EmustartNXT). Sum kontrolnych nie liczy (6b-5, jak EmustartNXT: ROM-y sprawdzone wcześniej narzędziem do DAT, rozpoznawanie po nazwach); obiekt `changed` dostaje sumy przy pierwszym pobraniu pliku przez klienta. Brak ścieżki lub obiektu → `missing`; wersja bez plików zostaje razem z wyborami graczy (8-98), a gdy ten sam plik wróci, obiekt odzyskuje stan i sumy. Wersje bez plików usuwa dopiero polecenie administratora (`forget-missing`); wersja, której plik jest w tym samym folderze pod inną nazwą, jest zastępowana, a wybór gracza przechodzi na nową. Gra bez wersji dostaje `deleted = 1`. Usunięcie wiersza korzenia nie rusza plików.
- Ta sama zawartość w jednym systemie = jeden wariant (aliasy ścieżek); w różnych systemach = osobne gry dzielące `file_objects` i chunki (ADR 0021).

## Emulacja
```
systems(id TEXT PK, name, family, kind TEXT, exts TEXT, libretro_db TEXT, launchbox_platform TEXT NULL,
        data_rev INTEGER) WITHOUT ROWID
rom_variants(id INTEGER PK, game_id → games, system_id → systems,     -- wariant = pakiet rom:<id> (ADR 0021)
             name TEXT, base_title TEXT, regions_json TEXT, languages_json TEXT, revision TEXT NULL,
             tags INTEGER,                            -- bitmaska RomVariantTag
             trans_lang TEXT NULL, trans_by TEXT NULL, trans_version TEXT NULL,
             serial TEXT NULL, discs INTEGER, size INTEGER, dat_entry_id NULL, verified INTEGER,
             group_source TEXT,                       -- override | dat | name | pool | title
             root_id → library_roots NULL,            -- korzeń, z którego pochodzi (6b-4, migracja 0016)
             scan_key TEXT NULL,                      -- system/ścieżka w katalogu systemu: ta sama wersja przy kolejnym skanie
             seen_at NULL)                            -- ostatni skan, który ją widział
             IDX(game_id), IDX(system_id, base_title), UNIQUE(scan_key), IDX(root_id)
rom_files(variant_id → rom_variants ON DELETE CASCADE, pkg_path TEXT,    -- ścieżka w pakiecie rom:<variant_id>
          object_id → file_objects, PK(variant_id, pkg_path)) WITHOUT ROWID   IDX(object_id)
variant_overrides(variant_id PK → rom_variants, game_id → games, set_at, actor TEXT) WITHOUT ROWID   -- ręczna korekta grupowania
user_variant_choice(user_id → users ON DELETE CASCADE, game_id → games, variant_id → rom_variants,
                    PK(user_id, game_id)) WITHOUT ROWID
user_prefs(user_id PK → users ON DELETE CASCADE, rom_regions_json TEXT, rom_languages_json TEXT,
           prefer_translation INTEGER DEFAULT 0, show_hidden_variants INTEGER DEFAULT 0)
rom_identity(variant_id → rom_variants, method TEXT,   -- RomIdentityMethod
             value TEXT, PK(method, value)) WITHOUT ROWID  IDX(variant_id)
dat_sources(id PK, kind TEXT,                          -- DatKind
            system_id NULL, version TEXT, sha256 BLOB, loaded_at)
dat_entries(dat_id → dat_sources ON DELETE CASCADE, name, set_name NULL, serial NULL, size, crc32, sha1 BLOB)
            IDX(sha1), IDX(crc32, size), IDX(set_name), IDX(serial)
arcade_sets(name TEXT PK,                              -- gry z automatów: nazwa zestawu małymi literami
            title, parent, romof TEXT, support INTEGER) WITHOUT ROWID   -- support: BIOS albo urządzenie
emulators(id TEXT PK, family TEXT,                     -- EmulatorFamily
          display, source_type TEXT,                   -- ReleaseSourceType (github_release | buildbot_stable)
          source_ref TEXT, asset_regex TEXT,           -- tylko z pliku danych wydania (T-29), regex RE2
          update_policy TEXT,                          -- UpdatePolicy; MAME: CHECK manual
          savestate_rule_json TEXT,                    -- reguła SavestateRuleKind z emulators.json (ADR 0017)
          keep_globs TEXT) WITHOUT ROWID
emulator_releases(id PK, emulator_id → emulators, channel TEXT,       -- ReleaseChannel
                  version TEXT, source_url, source_commit TEXT NULL, source_digest BLOB NULL,
                  sha256 BLOB NOT NULL, verified_by TEXT,             -- VerificationMethod
                  state TEXT,                                         -- EmulatorReleaseState
                  hold_reason TEXT NULL,                              -- ReleaseHoldReason
                  savestate_version TEXT NULL, revoked_at NULL,
                  package_version_id NULL → package_versions,
                  fetched_at, UNIQUE(emulator_id, channel, version))   IDX(state)
cores(name TEXT PK, display, systems_json, info_display_version TEXT NULL) WITHOUT ROWID
libretro_snapshot(name TEXT PK → cores, snapshot TEXT, info TEXT, license TEXT,
                  experimental INTEGER, active INTEGER) WITHOUT ROWID
system_defaults(system_id → systems, choice_key TEXT, priority INTEGER, PK(system_id, choice_key)) WITHOUT ROWID
system_choice(system_id PK → systems ON DELETE CASCADE, choice_key TEXT) WITHOUT ROWID  -- domyślny z panelu, przed `system_defaults`
user_system_choice(user_id → users ON DELETE CASCADE, system_id, choice_key, PK(user_id, system_id)) WITHOUT ROWID
user_game_choice(user_id → users ON DELETE CASCADE, game_id → games, choice_key, PK(user_id, game_id)) WITHOUT ROWID
emulator_policy(emulator_id → emulators, section TEXT, key TEXT, value TEXT,
                value_type TEXT, domain_json TEXT,     -- typ i dziedzina wartości (T-74)
                PK(emulator_id, section, key)) WITHOUT ROWID
bios_files(sha256 BLOB PK, rel_path, size, md5 BLOB, crc32, known_name NULL, system_id NULL,
           verified TEXT) WITHOUT ROWID                -- BiosVerification; mismatch nie trafia do pakietu bez decyzji (T-59)
bios_requirements(system_id, name TEXT, md5 BLOB NULL, required INTEGER, PK(system_id, name)) WITHOUT ROWID
```

## Konto, klient, zadania, ustawienia
```
user_game_stats(user_id, game_id, playtime_s, last_played, favorite, PK(user_id, game_id)) WITHOUT ROWID
user_steam_games(user_id → users ON DELETE CASCADE, game_id → games, PK(user_id, game_id)) WITHOUT ROWID  -- Q4
play_sessions(device_id → devices ON DELETE CASCADE, client_session_id INTEGER, user_id, game_id,
              started_at, ended_at, PK(device_id, client_session_id)) WITHOUT ROWID   IDX(user_id, game_id)  -- C-9
device_media(device_id → devices ON DELETE CASCADE, game_id, kind TEXT,   -- MediaKind
             sha256 BLOB, source TEXT,                  -- MediaFetchSource; co urządzenie ma lokalnie (ADR 0020)
             fetched_at, PK(device_id, game_id, kind)) WITHOUT ROWID
device_installs(device_id, package_id, index_sha256 BLOB,
                state TEXT,                            -- InstallState
                updated_at, PK(device_id, package_id)) WITHOUT ROWID     -- tylko wgląd
device_jobs(device_id, job_id, package_id,
            kind TEXT,                                 -- JobKind
            state TEXT,                                -- JobState
            done, total, rate_bps INTEGER NULL, eta_s INTEGER NULL, error TEXT NULL,
            updated_at, PK(device_id, job_id)) WITHOUT ROWID                  -- C-10
client_releases(version TEXT PK, published_at, release_json BLOB NOT NULL, signature BLOB NOT NULL,
                package_version_id NULL → package_versions, fetched_at) WITHOUT ROWID   -- ADR 0015
jobs(id PK, kind TEXT,                                 -- ServerJobKind
     target TEXT, state TEXT,                          -- ServerJobState
     priority INTEGER, attempts, next_run_at,
     progress_done, progress_total, error, created_at, updated_at,
     progress_phase TEXT)                              IDX(state, next_run_at), IDX(kind, target)  -- progress_phase: migracja 0007, faza ≤ 32 znaki
job_checkpoints(job_id → jobs ON DELETE CASCADE, key TEXT, value TEXT, PK(job_id, key)) WITHOUT ROWID
settings(key TEXT PK, value TEXT) WITHOUT ROWID       -- klucze Settings z openapi.yaml; zakresy sprawdzane przy zapisie
audit_log(id PK, at, actor TEXT,                       -- local:<SID|uid> albo device:<id>
          user_id NULL, device_id NULL, action TEXT, detail TEXT)     IDX(at)
```
- `play_sessions`: `user_game_stats` aktualizowane w tej samej transakcji tylko przy nowym wierszu (idempotencja, C-9).
- Usunięta tabela motywów (ADR 0008, odłożone).
- `audit_log` obejmuje (T-84): logowanie i rejestrację (sukces i porażka), decyzje o urządzeniach, unieważnienia, zmiany sekretów serwera i kluczy kont (bez wartości), logowanie GOG, zatwierdzenie i wycofanie wydań, importy, zmiany kont i ustawień.
