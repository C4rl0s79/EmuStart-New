# Schemat SQLite klienta (`client.sqlite`)

Stan: Etap 1, rewizja 2026-11-25. Klient jest w pełni przenośny (ADR 0014): baza leży w `<root>/data/client.sqlite`, wszystkie ścieżki w bazie są **względne wobec `<root>`** (katalogu wybranego przy instalacji). WAL, `foreign_keys=ON`, migracje tylko do przodu (`user_version`); przed migracją kopia bazy do `<root>/data/backup/` (rollback aktualizacji, ADR 0015). Enumy: `TEXT` z nazwą z `docs/spec/enums.md`.

`device_token` nie jest w bazie. Leży w `<root>/data/device.bin`, zaszyfrowany DPAPI (`CryptProtectData`, zakres bieżącego użytkownika Windows, entropia = `server_id` + `device_id`). Własne klucze API użytkownika (SteamGridDB, IGDB) leżą w `<root>/data/keys.bin`, też DPAPI, wyłącznie do pobierania grafik bez serwera (ADR 0020). Klient nie używa systemowego magazynu poświadczeń, rejestru (poza wpisami gier GOG, ADR 0010) ani `AppData`.

Migracja 18 dodaje do wyboru grafiki poprzedni widoczny SHA na czas pobierania oraz dziennik instalacji ROM-ów.
Dziennik zamyka dopiero zatwierdzony pakiet o zgodnym katalogu i serwerze. W katalogu gracza powstaje
`art-index.sqlite` (wersja 1) i `art-index.previous`, z tabelami obrazów, wyborów i wyników wyszukiwania.
Odtworzenie pustego indeksu wymaga potwierdzonego loginu i identyfikatora serwera. Klucze, tokeny i ustawienia
pozostają poza tą kopią.

`meta.media_report` zawiera identyfikator serwera i urządzenia oraz liczbę potwierdzonych wpisów
`images` po wyczerpaniu planu. Przy pierwszej synchronizacji klient sprawdza te dane i obecność
plików. Zmiana urządzenia, utrata indeksu, niepotwierdzony zapis lub brak pliku w dostępnym
katalogu powodują ponowne uzgodnienie raportu. Niedostępny katalog wstrzymuje naprawę.
Wpis `offline_game:<gra>` zawiera teraz też identyfikator serwera. Starsze zestawy ROM
są sprawdzane względem `rom_origins` przed odczytem danych do gry bez połączenia.

Kilku graczy (6d-1): `client.sqlite` ma dane wybranego gracza, pozostali mają swoje odłożone w `data/konto.sqlite` (gracz 1)
albo `data/konta/<id>/konto.sqlite`, w tym samym schemacie. Do gracza należą: `images`, `art_choice`, `art_search`, `art_match`, `series`,
`series_search`, `releases`, `collections`, `library`, `meta`, `play_sessions`, `setting_pending` i `settings` poza kluczami urządzenia (`accounts.active`, `accounts.remove`,
`updates.*`, `dir.*`, `pads.order`, `offline_game:*`). Reszta jest wspólna. `device.bin` i `keys.bin` leżą w folderze gracza; PIN jest w `keys.bin`.
Nowa tabela wymaga decyzji: gracz (wpis w `accounts.cpp`) albo urządzenie.

```
setting_pending(key TEXT PK) WITHOUT ROWID              -- zmienione ustawienia gracza czekające na /me/settings (6d-2)
accounts(id INTEGER PK, name TEXT, saves TEXT)                     -- gracze na tym komputerze; name = login, pusty przed pierwszym połączeniem; saves = folder w `saves/` (8-85), pusty = jeszcze `konto_<login>`
server(id INTEGER PK CHECK(id=1), server_id TEXT, device_id INTEGER,
       spki_sha256 BLOB,                               -- pin z kodu lub QR rejestracji (`enroll_uri.fp`), nie z GET /info (C-12)
       urls_json TEXT)                                 -- adresy w kolejności prób: LAN, Tailscale, publiczny (ADR 0007)
meta(key TEXT PK, value TEXT) WITHOUT ROWID            -- library_rev, server_id, schemat biblioteki (C-11)
library(game_id TEXT PK, source TEXT, system_id TEXT NULL, title, sort_title, year,
        cover_sha256 BLOB, flags INTEGER,              -- bitmaska GameFlag
        genres_json TEXT NULL, players INTEGER NULL,   -- do filtrów (6b-20)
        developer TEXT NULL, regions_json TEXT NULL, size INTEGER NULL,   -- do filtrów i sortowania (8-32)
        rev INTEGER)                                   IDX(sort_title), IDX(system_id, sort_title)
releases(game_id TEXT PK, main_id TEXT, title TEXT) WITHOUT ROWID   IDX(main_id)
                                                       -- wydanie dołączone do gry main_id (8-11), kopia /library/releases
art_choice(target TEXT, kind TEXT, animated, manual, provider TEXT, ref TEXT, pending, displayed_sha256 TEXT NULL,
           PK(target, kind, animated, manual)) WITHOUT ROWID          -- kopia /me/art-choices; manual -1 = zastępcza bez klucza iiDB, tylko na tym komputerze (8-53); pending: 1 = niewysłane, 2 = skopiowane od pierwszego gracza (6d-1)
art_image(provider TEXT, ref TEXT, sha256 TEXT NULL, retry_at, PK(provider, ref)) WITHOUT ROWID
                                                       -- plik `data/images/<sha256>`; NULL = nieudane, ponów po retry_at (ms)
art_search(target TEXT, provider TEXT, provider_game TEXT NULL, title TEXT, retry_at, PK(target, provider)) WITHOUT ROWID
                                                       -- wynik szukania; NULL = dostawca nie ma gry, ponów po 30 dniach
art_match(target TEXT, provider TEXT, provider_game TEXT, title TEXT, PK(target, provider)) WITHOUT ROWID
                                                       -- gra wskazana przez gracza w serwisie (7-38); pierwsza przed szukaniem
series(target TEXT, manual, series TEXT NULL, grps TEXT, released INTEGER, pending, PK(target, manual)) WITHOUT ROWID
                                                       -- kopia /me/series; target = klucz gry albo series:<nazwa>; listy JSON (7-7c)
collections(name TEXT, game TEXT, member, pending, PK(name, game)) WITHOUT ROWID
                                                       -- kopia /me/collections; pending = 1 czeka na wysłanie (7-7b)
series_search(game TEXT PK, retry_at) WITHOUT ROWID    -- gry sprawdzone; NULL = rozpoznana, inaczej ponów po retry_at (ms); ujemny = szukana bez klucza IGDB, ponów od razu, gdy jest klucz
packages_installed(package_id TEXT PK, kind TEXT,      -- PackageKind
                   game_id NULL, rel_dir TEXT,         -- względem <root>, np. games/<dir>, emulators/<id>/<kanał>
                   index_sha256 BLOB, install_manifest_sha256 BLOB, selection_json TEXT,
                   state TEXT,                         -- InstallState
                   auto_installed INTEGER DEFAULT 0,   -- emulatory, rdzenie, BIOS-y z zestawu środowisk (ADR 0018)
                   installed_at, last_checked_at) WITHOUT ROWID   IDX(game_id), IDX(state)
installed_units(package_id → packages_installed ON DELETE CASCADE, unit_key TEXT, manifest_sha256 BLOB,
                PK(package_id, unit_key)) WITHOUT ROWID
manifest_blobs(sha256 BLOB PK, kind TEXT, rel_path TEXT, refcount INTEGER) WITHOUT ROWID
rom_origins(rom_pkg TEXT PK FK packages_installed ON DELETE CASCADE, server_id TEXT) WITHOUT ROWID
runtime_intent(server_id TEXT, game_id TEXT, variant_id INTEGER, rom_pkg TEXT, emulator_pkg TEXT,
               core_pkg TEXT NULL, bios_pkgs_json TEXT, launch_profile_json TEXT, updated_at INTEGER,
               rel_dir TEXT, PK(server_id, game_id)) WITHOUT ROWID
runtime_bindings(game_id TEXT PK, variant_id INTEGER,     -- wariant wybrany do uruchomienia (ADR 0021)
                 rom_pkg TEXT,                                -- rom:<variant_id>
                 emulator_pkg TEXT, core_pkg TEXT NULL,
                 bios_pkgs_json TEXT, launch_profile_json TEXT, updated_at)
runtime_packages(package_id TEXT PK, kind TEXT, index_sha256 BLOB, size INTEGER,
                 systems_json TEXT, state TEXT) WITHOUT ROWID       -- kopia GET /runtime/packages (wszystkie, ADR 0018)
save_locations(game_id, variant_id, emu_family TEXT, core TEXT, config_dir TEXT, serial TEXT NULL,
               rom_sha256 BLOB, path TEXT,                                      -- path względna wobec <root>
               PK(game_id, variant_id, emu_family, core)) WITHOUT ROWID         -- zapisy zależą od wariantu (ADR 0021)
save_sync(account TEXT, game TEXT, family TEXT, core TEXT, slot, kind TEXT, version, files_json TEXT,
          PK(account, game, family, core, slot, kind)) WITHOUT ROWID  -- ostatnia wersja zapisów wspólna z serwerem (6c-2)
save_slot(account TEXT, game TEXT, slot, at, pending, PK(account, game)) WITHOUT ROWID  -- wybrany slot zapisów (6c-3); pending = nie wysłany
local_files(sha256 BLOB, rel_path TEXT, PK(sha256, rel_path)) WITHOUT ROWID     -- deduplikacja: ta sama treść → hardlink zamiast pobrania
jobs(id PK,                                            -- wysyłany jako {job_id} w PUT /devices/me/jobs/{job_id} (C-12)
     package_id, kind TEXT,                            -- JobKind
     state TEXT,                                       -- JobState
     target_index_sha256 BLOB, bytes_total, bytes_done,
     error TEXT, created_at, updated_at)                IDX(state)
job_files(job_id → jobs ON DELETE CASCADE, file_idx INTEGER, path TEXT, state TEXT, tmp_name TEXT,
          chunk_bitmap BLOB, PK(job_id, file_idx)) WITHOUT ROWID   -- bitmapa to tylko optymalizacja; po wznowieniu SHA-256 pliku z treści (T-39)
job_chunks(job_id → jobs ON DELETE CASCADE, sha256 BLOB, file_idx, offset, PK(job_id, sha256)) WITHOUT ROWID  -- ponowne użycie po 410
update_journal(job_id → jobs, seq INTEGER, op TEXT, path TEXT, state TEXT, PK(job_id, seq)) WITHOUT ROWID
finalize_steps(package_id, idx, kind TEXT, args_json, undo_json,
               needs_uac INTEGER,                      -- redist albo HKLM przez reg import (ADR 0010)
               -- kind: copy|folder|ini|file|hkcu|save_path|skipped (idx 1…), hklm (900000, state pending|done),
               --       undo_json: hkcu {"prev", "new_key"}, hklm {"new_keys": [klucz + widok]} (kasowane przy cofnięciu)
               --       redist (900001, w wierszach `gogr:<id>`, state done|pending|rejected|failed: raz na komputer)
               --       done (1000000), requires (2000000…, {"package":"gogr:<id>"}: licznik użyć zależności)
               state, PK(package_id, idx)) WITHOUT ROWID
play_sessions(id PK,                                   -- = client_session_id w POST /me/sessions (C-9)
              game_id, started_at, ended_at, uploaded INTEGER DEFAULT 0)   IDX(uploaded)
steam_installs(appid INTEGER PK, library_dir TEXT, state TEXT, size, last_seen)  -- nieużywana: gry Steam są w `library` (8-22)
images(game_id TEXT, kind TEXT, sha256 BLOB,
       variant TEXT,                                                -- MediaVariant: orig (okładka, logo ≤ 2000 px), w1920 albo w3840 (tła)
       rel_path TEXT, source TEXT,                                  -- lokalna kopia WSZYSTKICH grafik biblioteki (ADR 0020); MediaFetchSource
       thumb_rel TEXT NULL,                                         -- miniatura 360×540 (okładka) / 360 px (logo), generowana lokalnie w es-imgdec
       reported INTEGER DEFAULT 0, fetched_at, PK(game_id, kind)) WITHOUT ROWID   IDX(reported)
settings(key TEXT PK, value TEXT) WITHOUT ROWID        -- updates.check_interval, updates.apply_policy, profile,
                                                       -- media.fallback (pobieranie bez serwera), media.backgrounds_4k, ui.*,
                                                       -- launch_task:<gra> (wariant), offline_game:<gra> (start bez serwera)
update_schedule(id INTEGER PK CHECK(id=1), next_check_at INTEGER, last_result TEXT)
client_update(id INTEGER PK CHECK(id=1), installed_version TEXT, pending_version TEXT NULL,
              state TEXT, backup_rel TEXT NULL, updated_at)            -- ADR 0015
```

Zmiany w rewizji 2026-12-28 (8-52, migracja 19 `opisy gier Steam`): `steam_store(game_id TEXT PK, fetched_at INTEGER, year INTEGER NULL,
details_json TEXT)`, odpowiedź sklepu Steam jako `GameDetails`; pusty `details_json` = sklep nie zna gry. Daje też `library.year` grom Steam. Terminy gier Steam w `series_search` zmieniają znak.

Zmiany w rewizji 2026-12-25 (8-26, migracja 16 `ponowne szukanie serii`): usunięte wpisy `series_search` gier nieznalezionych w IGDB.

Zmiany w rewizji 2026-12-24 (7-44, migracja 12 `logo alfabetem lacinskim`): usunięte automatyczne logo ze SteamGridDB, do ponownego wyboru.

Zmiany w rewizji 2026-12-24 (7-38, migracja 11 `gra w serwisie grafik`): `art_match`.

Zmiany w rewizji 2026-12-24 (7-32, migracja 10 `ponowne szukanie grafik`): usunięte wpisy `art_search` bez trafienia i wszystkie dla gier GOG.

Zmiany w rewizji 2026-12-24 (6c-3, migracja 9 `slot zapisow`): `save_slot`.

Zmiany w rewizji 2026-12-24 (6c-2, migracja 8 `zapisy gier`): `save_sync`; `game` to `save_key`, `account` to folder konta.

Zmiany w rewizji 2026-12-24 (7-7b, migracja 6 `kolekcje`): `collections`; `meta.collections_rev` to ostatni odebrany numer z
`/me/collections`.

Zmiany w rewizji 2026-12-23 (7-7c, migracja 5 `serie_gier`): `series`, `series_search`; `meta.series_rev` to ostatni odebrany numer z
`/me/series`.

Zmiany w rewizji 2026-12-23 (7-5, migracja 3 `grafiki_dostawcow`): `art_choice`, `art_image`, `art_search` zamiast pustej
`media_choice`; `meta.art_rev` to ostatni odebrany numer z `/me/art-choices`.

Zmiany w rewizji 2026-12-15 (5c-29, migracja 2 `klucze_gier`):
- `game_id` w `library`, `media_choice`, `runtime_bindings`, `save_locations`, `play_sessions` i `images` to klucz
  gry (`GameKey`: `gog:<numer produktu>`, `steam:<appid>`), wspólny dla wszystkich serwerów, a nie numer gry
  serwera. Migracja tworzy te tabele od nowa (danych pod starymi numerami nie da się przypisać kluczom) i usuwa
  `meta.library_rev`, więc następna synchronizacja to pełna migawka. `packages_installed` zostaje (jego `game_id`
  nigdy nie był zapisywany).

Zmiany w rewizji 2026-11-25:
- usunięte `install_roots`: wszystko leży w stałych podkatalogach `<root>` (ADR 0014);
- usunięte `themes_local` (motywy odłożone, ADR 0008);
- `server.cert_sha256` → `server.spki_sha256` (pin klucza publicznego, T-12), dodane `urls_json`;
- `finalize_steps.needs_admin` → `needs_uac` (bez pomocnika `es-elevate`);
- dodane `variant_id` w `runtime_bindings` i `save_locations`, `local_files` (ADR 0021), `media_choice`, `runtime_packages`, `images` (zamiast LRU `image_cache`: klient trzyma wszystkie grafiki), `client_update`, `packages_installed.auto_installed`, plik `keys.bin`.

Przeniesienie katalogu `<root>` na inny dysk tego samego komputera i konta Windows działa bez zmian. Przeniesienie na inny komputer albo do innego konta Windows: `device.bin` nie da się odszyfrować, więc klient prosi o ponowną rejestrację urządzenia (ADR 0014); gry i baza zostają, a po rejestracji klient weryfikuje pakiety przy pierwszym sprawdzeniu aktualizacji.

Od 8-101: `meta.art_full`, `series_full`, `collections_full` = serwer kazał zacząć od nowa (np. baza przywrócona z kopii). Pierwsza strona strumienia zastępuje wtedy lokalne wpisy poza niewysłanymi i wyborami dla gier `steam:*` (serwer ich nie zna) i kasuje znacznik.
