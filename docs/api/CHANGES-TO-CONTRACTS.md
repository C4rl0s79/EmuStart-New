# Proponowane zmiany kontraktów po kroku 2 Etapu 1 (API)

Status: **rozstrzygnięte 2026-11-25** przez właściciela kontraktów (ADR 0013); wynik w tabeli „Status” na końcu pliku. Treść pozycji poniżej to pierwotna propozycja, zostawiona dla śladu decyzji; obowiązują pliki docelowe.

## C-1. `enums.md`: `EventType` + `auth`
Dodaj wartość `auth` (ramka klient → serwer z `access_token`, ADR 0006 „pierwsza wiadomość”):
```
| `EventType` | `hello`, `auth`, `ping`, `pong`, `library_delta`, `library_resync_hint`, `game_changed`, `media_changed`, `job_progress`, `gog_auth_required`, `device_revoked` (na drodze kropka: `library.delta`; mapowanie w tablicy nazw) |
```
Uwaga: kolejność w X-macro ma znaczenie tylko w kodzie. Wartość można dopisać na końcu, jeśli tablica już powstała.

## C-2. `enums.md`: nowe enumy
Dopisz do tabeli:

| Enum | Wartości | Użycie |
|---|---|---|
| `EnrollState` | `pending`, `approved`, `denied`, `expired` | `/devices/enroll*`, `/admin/enroll-requests` |
| `GogAccountState` | `disconnected`, `connected`, `auth_required` | `gog_account.state`, `/admin/gog/status` |
| `ImportRecordState` | `pending`, `importing`, `imported`, `incomplete`, `skipped`, `failed` | `import_records.state` |
| `DatKind` | `no_intro`, `redump`, `mame`, `fbneo`, `libretro_rdb` | `dat_sources.kind` |
| `BiosVerification` | `verified`, `unverified`, `mismatch` | `bios_files.verified` |
| `MediaSource` | `manual`, `gog`, `steam`, `steamgriddb`, `igdb` | `game_media.source` |
| `MediaVariant` | `orig`, `w256`, `w512`, `w1024`, `w1920`, `w3840` | `media_variants.variant`, `GET /media/{sha256}?v=` |
| `GameFlag` (bitmaska) | `has_dlc`, `has_extras`, `multi_disc`, `needs_bios` | `LibraryItem.flags`, `client.library.flags` |
| `RuntimeChoiceSource` | `game`, `system`, `default` | `RuntimeResolution.choice_source` |
| `ServerFeature` | `gog`, `steam`, `emulation`, `goggui_import`, `themes` | `GET /info` (`goggui_import` znika po 1.0) |
| `SecretName` | `igdb_client_id`, `igdb_client_secret`, `steam_web_api_key`, `steamgriddb_api_key`, `github_token` | `/admin/secrets/{name}` |
| `ServerJobAction` | `pause`, `resume`, `cancel`, `retry` | `/admin/jobs/{id}/{action}` |
| `GameChangedField` | `meta`, `description`, `media`, `packages`, `dlcs`, `runtime` | `game.changed.fields` |
| `ResyncReason` | `delta_too_large`, `queue_overflow`, `bulk_change` | `library.resync_hint.reason` |

Dodatkowo stałe liczbowe (nie X-macro enum nazw, ale w `es_api`): `WsCloseCode` = `normal 1000`, `going_away 1001`, `protocol_error 1002`, `unsupported_data 1003`, `policy_violation 1008`, `message_too_big 1009`, `internal_error 1011`, `try_again_later 1013`, `auth_timeout 4000`, `unauthorized 4001`, `device_revoked 4004`, `heartbeat_timeout 4008`, `slow_consumer 4009`.

## C-3. `enums.md`: mapowanie `ErrorCode` → HTTP
Bez nowych wartości. Dopisz pod tabelą mapowanie z `openapi.yaml` (`info.description`, „ErrorCode → HTTP”), żeby serwer i klient używały jednej tablicy w `es_api`. Najważniejsze:
- `chunk_not_in_version` → 404, `version_gone` → 410;
- `gog_auth_required` → 409, `upstream_unavailable` → 502, `insufficient_space` → 507;
- 415 i 416 używają `bad_request`.

## C-4. `ARCHITECTURE.md` §10: budżet odpowiedzi `/updates/check`
Obecnie: „odpowiedź ≤ 64 KB”. Przy 1000 zmienionych pakietach typowy wpis `{"package":"gog:1207664663","index_sha256":"<64>"}` ma około 95 B, a najdłuższy id (`core:` + 64 znaki + `:stable`) około 150 B. To daje 95–150 KB, więc budżet jest niewykonalny.
Propozycja: `| /updates/check | 1000 pakietów ≤ 50 ms na serwerze; żądanie ≤ 256 KiB; odpowiedź ≤ 160 KiB |`. Alternatywa (gorsza): `changed` bez `index_sha256`, co wymusza dodatkowe żądanie indeksu, które i tak następuje.
W `openapi.yaml` opis trasy podaje 128 KiB. Po decyzji ujednolicić do wybranej wartości (rekomendacja 160 KiB).

## C-5. `ARCHITECTURE.md` §11: ładunki zdarzeń
Zamień w tabeli zdarzeń:
- `hello {server_rev}` → `hello {server_id, server_rev, api, heartbeat_s, device_id, user, token_expires_at}`; wysyłane też po odnowieniu tokenu i zmianie praw;
- `library.delta {rev, upserts, deletes}` → `library.delta {from_rev, rev, upserts, deletes}` (wykrywanie luki bez stanu na serwerze);
- `library.resync_hint` → `library.resync_hint {rev, reason}`;
- `job.progress {job_id, kind, done, total}` → `job.progress {job_id, kind, state, done, total, target}`;
- `gog.auth_required` → `gog.auth_required {since, detail}`;
- `device.revoked` → `device.revoked {device_id}`;
- dodaj wiersz `auth {access_token}`, klient → serwer, O(1).

## C-6. `ARCHITECTURE.md` §11: trasy dodane (w openapi `x-es-proposed: true`)

| Trasa | Uzasadnienie |
|---|---|
| `DELETE /admin/enroll-codes/{id}` | unieważnienie wydanego kodu |
| `GET /admin/enroll-requests`, `POST /admin/enroll-requests/{id}/decision` | ADR 0006: „zgłoszenie zatwierdzane przez administratora” nie miało trasy |
| `GET /admin/devices/{id}` | wgląd w `device_installs` i `device_jobs` (ADR 0002: raporty „do wglądu administratora”) |
| `DELETE /admin/gog/account` | odłączenie lub zmiana konta GOG |
| `POST /admin/emulators/{id}/releases/{rid}/reject`, `POST /admin/emulators/cores/{core}/update` | odrzucenie wydania `pending_approval`; nowsza wersja rdzenia z polityką `manual` (6b-9a) |
| `PUT /admin/bios/folder` | folder BIOS-ów na serwerze zamiast wgrywania plików (6b-9b, jak EmustartNXT) |
| `GET/POST /admin/backup`, `PUT /admin/backup/folder` | kopie zapasowe bazy (6b-17) |
| `GET /admin/unused`, `POST /admin/unused/delete` | lista nieużywanych plików i zgoda na pierwsze usuwanie (8-102) |
| `POST /admin/jobs/{id}/{action}` | pauza, wznowienie, anulowanie, ponowienie zadań |
| `GET /admin/secrets`, `DELETE /admin/secrets/{name}` | stan „ustawiony/nieustawiony” bez wartości |
| `PUT /admin/themes/{id}`, `DELETE /admin/themes/{id}` (odłożone, ADR 0008) | brak ścieżki dostarczenia motywu (pytanie Q5) |

Rozwinięcie skrótów z indeksu (bez zmiany znaczenia):
- `/admin/users` = `GET`, `POST`, `PATCH/DELETE /{id}`;
- `/admin/rom-roots` = `GET`, `POST`, `PATCH/DELETE /{id}`;
- `/admin/dats` = `GET`, `POST` (upload), `DELETE /{id}`;
- `/admin/bios` = `GET` (stan plików), `PUT /admin/bios/folder` (6b-9b);
- `/admin/media/{game_id}` = `GET`, `PATCH`, `POST /{kind}` (upload);
- `/admin/descriptions/{game_id}` = `GET`, `PUT`;
- `/admin/extras/{pid}` = `GET`, `PATCH`;
- `/admin/jobs` = `GET`, `POST`, `GET /{id}`;
- `/admin/settings` = `GET`, `PATCH`.

Ręczny skan ROM-ów idzie przez `POST /admin/jobs {kind: rom_scan}`. Osobna trasa `…/scan` nie powstaje.

## C-7. `server-schema.md`: rejestracja urządzeń
```
enroll_codes(id INTEGER PK, code_hash BLOB UNIQUE NOT NULL, user_id → users ON DELETE CASCADE,
             created_by → users, created_at, expires_at, used_at)                 -- id do listy i unieważnienia
enroll_pending(id INTEGER PK, user_id → users ON DELETE CASCADE, device_name, poll_hash BLOB UNIQUE NOT NULL,
               created_at, expires_at, decided_at, allowed, device_id NULL → devices, token_issued_at)
```
Logowanie GOG (`login_id`) trzymane w pamięci procesu. Restart unieważnia rozpoczęte logowanie, więc tabela nie jest potrzebna.

## C-8. `server-schema.md`: `change_log` i tombstone'y
- `change_log`: jeden wiersz na encję. Przy zmianie usuń stary wiersz `(entity, entity_id)` i wstaw nowy z nowym `rev`. Do tego `UNIQUE(entity, entity_id)`. Rozmiar dziennika ≤ liczba encji, `since` kosztuje O(zmienione).
- Gry `deleted = 1` są czyszczone po `library.tombstone_days` (domyślnie 90). Potem `settings['library.min_rev']` = najmniejszy `rev` po czyszczeniu. `since < library.min_rev` → `reset = true` w `GET /library`.
- `ARCHITECTURE.md` §11, wiersz `GET /library`: dopisz „`reset` przy `since` starszym niż horyzont”.

## C-9. `server-schema.md`: idempotentne sesje gry
```
play_sessions(device_id → devices ON DELETE CASCADE, client_session_id INTEGER, user_id, game_id,
              started_at, ended_at, PK(device_id, client_session_id)) WITHOUT ROWID   IDX(user_id, game_id)
```
`user_game_stats` aktualizowane w tej samej transakcji tylko przy nowym wierszu. Klient: `client.play_sessions.id` = `client_session_id`.

## C-10. `server-schema.md`: kolumny typowane enumami
- `gog_account.state` → `GogAccountState`;
- `import_goggui.state` → `ServerJobState`;
- `import_records.state` → `ImportRecordState`;
- `dat_sources.kind` → `DatKind`;
- `bios_files.verified` → `BiosVerification`;
- `game_media.source` → `MediaSource`;
- `media_variants.variant` → `MediaVariant`;
- `device_installs.state` → `InstallState`;
- `device_jobs.kind` → `JobKind`, `device_jobs.state` → `JobState`;
- `jobs.kind` → `ServerJobKind`, `jobs.state` → `ServerJobState`;
- `devices.state` → `DeviceState`;
- `users.role` → `UserRole`.

Wszystkie z `CHECK` generowanym z X-macro.

`device_jobs`: dodaj `rate_bps INTEGER NULL, eta_s INTEGER NULL, error TEXT NULL` (pola `JobReport`).

## C-11. `server-schema.md` i `client-schema.md`: pola `LibraryItem`
- Serwer: `games.flags INTEGER NOT NULL DEFAULT 0` (bitmaska `GameFlag` w kolejności X-macro) i `games.cover_sha256 BLOB NULL` (zdenormalizowana wybrana okładka). Migawka 40 tys. gier czyta wtedy jedną tabelę bez złączeń. Zmiana okładki lub flag podnosi `games.rev` i wpis w `change_log`.
- Klient: `library.flags` = ta sama bitmaska. `meta` zawiera klucze `library_rev` i `server_id` (już przewidziane, doprecyzowanie).

## C-12. `client-schema.md`: drobne doprecyzowania
- `server.cert_sha256` pochodzi z kodu lub QR rejestracji (`enroll_uri.fp`), a nie z `GET /info`.
- `jobs.id` jest wysyłany jako `{job_id}` w `PUT /devices/me/jobs/{job_id}`.

## C-13. ADR 0006 i `ARCHITECTURE.md` §4: polityka praw
Dopisz:
- `admin` ma wszystkie `Permission`.
- Pakiety `gog_*` wymagają prawa pobierania; `rom`, `emulator`, `emu_core`, `bios_set` prawa pobierania **i** emulacji (propozycja odrzucona, Q3).
- `GET /games/{id}/runtime` i `/me/*/emulator` wymagają prawa emulacji (odrzucone, Q3).
- Biblioteka i szczegóły gier są widoczne dla wszystkich kont (pytanie Q3).
- `packages.required_perm` = bitmaska `Permission` liczona z `kind` przy tworzeniu pakietu.
- Prawa sprawdzane per żądanie (cache ≤ 5 s); zmiana praw wysyła ponownie `hello`.

## C-14. ADR 0007: „tylko z sieci prywatnej”
Doprecyzuj zbiór `network: lan`:
- loopback, RFC 1918, link-local, ULA `fc00::/7`;
- **bez** Tailscale `100.64.0.0/10` i `fd7a:115c:a1e0::/48`.

Dotyczy `/admin/gog/*` (poza `status`) i `/admin/secrets*`. Interpretacja do potwierdzenia (Q2).

## C-15. ADR 0006: przebieg rejestracji
Dopisz:
- `POST /devices/enroll` zawsze wymaga `login` i `password`.
- Z `enroll_code` przypisanym do konta urządzenie jest aktywne od razu. Bez kodu powstaje zgłoszenie (10 min), a klient odpytuje `/devices/enroll/poll` z `poll_secret`. `device_token` jest wydawany raz.
- Wszystkie błędy uwierzytelnienia dają jedną odpowiedź 401.
- Kod: 10 znaków Crockford base32.
- Odcisk certyfikatu i adres w `enroll_uri` (`esn-enroll:?host=…&port=…&code=…&fp=…`).

## C-16. `ARCHITECTURE.md` §11 i §3 (ImagePipeline): warianty grafik
`GET /media/{sha256}?v=<MediaVariant>`. Treść pod adresem jest niezmienna. Zmiana parametrów potoku (jakość, format) wymaga nowej nazwy wariantu (nowa wartość enumu), a nie regeneracji w miejscu.

## C-17. `ARCHITECTURE.md` §6.4 i §5: klucze ustawień serwera i jednostki
- `gog.check_interval` wyrażony w **dniach** (1–30, domyślnie 7).
- Pozostałe klucze i zakresy: `openapi.yaml`, schemat `Settings`. Są to: `gog.library_refresh_interval` (h), `emu.check_interval` (h), `media.fetch_concurrency`, `goggui.io_threads_smb`, `goggui.io_threads_local`, `rom.hash_io_threads`, `descriptions.recheck_days`, `library.tombstone_days`, `steam.steam_ids`.
- Limity z §5 (1 gra naraz w `gog_ingest`, 4 połączenia CDN, ≤ 1 żądanie/s do GOG) **nie** są ustawieniami.

## C-18. `ARCHITECTURE.md` §6.6 i ADR 0001: walidacja ścieżek od administratora
Dopisz do §6.6 pkt 1 i do opisu `rom_roots`:
- kanonizacja ścieżki;
- istniejący katalog poza `<server_data>` i katalogami systemowymi;
- brak zagnieżdżenia z innymi korzeniami (409);
- otwarcie tylko do odczytu;
- brak śledzenia dowiązań i reparse pointów wewnątrz.

Tylko te dwie trasy przyjmują ścieżkę z dysku (`ServerAbsPath`).

## C-19. `ARCHITECTURE.md` §6.5: zatwierdzanie wydania emulatora
`approve` wymaga `expected_sha256` równego `emulator_releases.sha256`. Ochrona przed zatwierdzeniem innego pliku niż oglądany. Niezgodność → `hash_mismatch`.

## C-20. ADR 0002 i `ARCHITECTURE.md` §11: semantyka `/updates/check`
- `gone` = pakiet nie istnieje albo nie ma wersji `current`; `forbidden` = brak praw; pakiety bez zmian są pomijane.
- Duplikaty w `items` → 422.
- Limit szybkości: 12/min na urządzenie.

## C-21. ADR 0008: pliki motywu
- Paczka motywu jest płaska: nazwy `^[A-Za-z0-9_-][A-Za-z0-9._-]{0,127}$`, bez podkatalogów, ≤ 256 plików.
- trasa pliku motywu (odłożone, ADR 0008) wyszukuje nazwę w indeksie motywu i nigdy nie składa ścieżki z parametru.
- Typ pliku rozpoznawany po sygnaturze. SVG wykluczone (nie ma go na liście ADR 0008; stary `check_svg` nie jest przenoszony).

## C-22. `ARCHITECTURE.md` §11: biblioteka wspólna dla kont
Dopisz przy `GET /library`: „jedna biblioteka dla wszystkich kont; prawa sprawdzane na trasach pakietów i `runtime`”. Warunek konieczny dla `library.delta` rozsyłanej „wszystkim” bez kosztu per użytkownik.

## C-23. ADR 0002: `game.changed` a wersje pakietów
Dopisz: „Zmiana `index_sha256` pakietu nie wywołuje żadnego zdarzenia, także `game.changed`. `GameDetails` nie zawiera `index_sha256`.”

## C-24. `es-manifest-v1.md` §4: pełne wyrażenia id pakietów
Zastąp przykład kompletną listą:
```
gog_game   ^gog:[0-9]{1,20}$
gog_extras ^gogx:[0-9]{1,20}$
gog_redist ^gogr:[A-Za-z0-9_-]{1,64}$
rom        ^rom:[0-9]{1,20}$
emulator   ^emu:[a-z0-9_]{1,32}:(stable|nightly)$
emu_core   ^core:[a-z0-9_]{1,64}:(stable|nightly)$
bios_set   ^bios:[a-z0-9_]{1,32}$
```
Do potwierdzenia na danych GOG: czy id zależności (`MSVC2017_x64` itp.) nie zawierają kropki ani spacji (Etap 5). Kropka byłaby nieszkodliwa, ale jest wyłączona do czasu sprawdzenia.

## C-25. ADR 0006: format tokenów
- `device_token` = `esd_` + 43 znaki base64url (256 bitów);
- `access_token` = `esa_` + 43 znaki;
- `poll_secret` = 43 znaki.

Prefiksy ułatwiają wykrywanie wycieków w logach i skanerach sekretów. Serwer trzyma tylko SHA-256 tokenów.

## C-26. `ARCHITECTURE.md` §6: niewymienione, a potrzebne
- `PUT /me/games/{id}/favorite` (pole `favorite` jest w `user_game_stats`, ale brak trasy). Nie dodano do `openapi.yaml`. Decyzja właściciela, czy wchodzi w 1.0.
- Steam: posiadane gry wymagają SteamID64. Dodano ustawienie serwera `steam.steam_ids` (Q4).


## Otwarte pytania (do rozstrzygnięcia przez użytkownika)

1. **Q1, rejestracja urządzenia:** czy przy jednorazowym kodzie od administratora trzeba też podać hasło konta? Domyślnie przyjąłem, że tak: login + hasło zawsze, kod tylko pomija zatwierdzanie (C-15).
2. **Q2, „tylko z sieci prywatnej” (ADR 0007):** czy logowanie do GOG i zapis sekretów mają być możliwe także przez Tailscale? Domyślnie przyjąłem, że nie: tylko LAN i loopback (C-14).
3. **Q3, prawa:** czy pobieranie ROM-ów, BIOS-ów i emulatorów wymaga obu praw (pobierania i emulacji), czy wystarczy prawo emulacji? I czy konta bez prawa emulacji mają w ogóle widzieć gry emulowane w bibliotece? Domyślnie przyjąłem: oba prawa, a biblioteka widoczna dla wszystkich (C-13, C-22).
4. **Q4, Steam:** posiadane gry Steam to jedno lub kilka kont Steam na cały serwer (ustawienie `steam.steam_ids`), czy osobne konto Steam dla każdego konta EmuStart?
5. **Q5, motywy:** czy administrator wgrywa motywy przez API (trasa wgrywania, ekran w kliencie), czy kopiuje je ręcznie na serwer? (nieaktualne: motywy odłożone, ADR 0008)

Uwagi dla koordynatora:
- YAML pisałem ręcznie i nie walidowałem go narzędziem, bo nie mam terminala. Po rozdzieleniu plików uruchom lint, np. `redocly lint docs/api/openapi.yaml` albo `spectral lint`.
- Oprócz lintu sprawdź też ręcznie wzorce `RelPath` i `ServerAbsPath`: mają lookaheady ECMA-262, a niektóre walidatory obsługują je różnie.


## Status (rewizja 2026-11-25)

Decyzje użytkownika: `docs/etap0/PODSUMOWANIE.md` części 3–5 oraz decyzja z 2026-11-25 o administracji wyłącznie lokalnej (ADR 0019).

| C | Status | Gdzie / powód |
|---|---|---|
| C-1 | zastosowano | `enums.md` (`EventType` + `auth`, dodatkowo `device_enroll_requested`), `events.md` §4.1 |
| C-2 | zastosowano, z poprawkami | `enums.md`, `openapi.yaml`; `ServerFeature` bez `themes` (ADR 0008), z `gog_adopt` (zamiast `goggui_import`), `client_updates`, `public_access`; `MediaSource` + `launchbox` (ADR 0020); `SecretName` i `ServerJobAction` tylko w panelu lokalnym |
| C-3 | zastosowano | `enums.md` „ErrorCode → HTTP”, `openapi.yaml` `info.description` |
| C-4 | zastosowano (160 KiB) | `ARCHITECTURE.md` §10, `openapi.yaml` `/updates/check`, ADR 0002 |
| C-5 | zastosowano, z poprawkami | `ARCHITECTURE.md` §11, `events.md`: `hello` bez praw, z `zone`; `job.progress` i `gog.auth_required` tylko w kanale panelu lokalnego (decyzja o administracji lokalnej) |
| C-6 | zastąpione decyzją użytkownika | trasy `/admin/*` przeniesione do `admin-local.yaml` (named pipe, ADR 0019); w sieci zostało tylko zatwierdzanie urządzeń (`/devices/pending*`); trasy motywów odrzucone (O-4, ADR 0008); `x-es-proposed` usunięte; dodane `/admin/library-roots*` i `/admin/gog/adopt*` (ADR 0016, część 8) i `…/releases/{rid}/revoke` (T-86) |
| C-7 | zastosowano | `server-schema.md` (`enroll_codes`, `enroll_pending` z `poll_hash`, `zone`, `decided_by`) |
| C-8 | zastosowano | `server-schema.md` (`change_log` UNIQUE, tombstone'y, `library.min_rev`), `ARCHITECTURE.md` §11 |
| C-9 | zastosowano | `server-schema.md` `play_sessions`, `client-schema.md` |
| C-10 | zastosowano, z poprawkami | `server-schema.md` (wszystkie kolumny z komentarzem `-- Enum`); `rom_files`, `rom_variants`, `file_objects`, `root_file_paths` i `library_roots` w nowej postaci (ADR 0016, część 8) |
| C-11 | zastosowano | `server-schema.md` `games.flags`, `games.cover_sha256`; `client-schema.md` |
| C-12 | zastosowano, z poprawką | `client-schema.md`: pin to `spki_sha256` (T-12), nie odcisk certyfikatu |
| C-13 | zastąpione decyzją użytkownika (Q3) | brak praw per konto; jedyna rola `admin` z zakresem z ADR 0019; ADR 0018, `openapi.yaml` „Uprawnienia” |
| C-14 | zastąpione decyzją użytkownika | administracja nie istnieje w sieciowym API (ADR 0019); strefa `private` obejmuje LAN, loopback i Tailscale (O-8), ADR 0007 |
| C-15 | zastosowano, z poprawką | ADR 0006; login + hasło zawsze (Q1); kod 13 znaków (65 bit) zamiast 10, zgodnie z T-01 |
| C-16 | zastosowano | `openapi.yaml` `/media/{sha256}`, `MediaVariant` |
| C-17 | zastosowano, z poprawkami | `openapi.yaml` `Settings` (panel lokalny); usunięte `steam.steam_ids` (Q4: SteamID64 per konto), `goggui.*` i `rom.hash_io_threads` usunięte (wątki I/O per korzeń biblioteki), dodane `gog.adopt_io_threads`, `gog.verify_interval`, `client.check_interval` |
| C-18 | zastosowano, z poprawką (część 8) | ADR 0016, `ARCHITECTURE.md` §6.6, `admin-local.yaml` (`/admin/library-roots`); tylko dyski lokalne serwera, UNC odrzucane |
| C-19 | zastosowano | `admin-local.yaml` `approve` (`expected_sha256`) |
| C-20 | zastosowano, z poprawką | ADR 0002; `forbidden` usunięte (brak praw, Q3) |
| C-21 | odrzucono | motywy odłożone (O-4, ADR 0008) |
| C-22 | zastosowano | `ARCHITECTURE.md` §4, §11, `openapi.yaml` `/library` |
| C-23 | zastosowano | ADR 0002, `events.md` §4.5 |
| C-24 | zastosowano, rozszerzono | `es-manifest-v1.md` §4, `openapi.yaml` `PackageId` (+ `client:windows`, ADR 0015) |
| C-25 | zastosowano | ADR 0006, `openapi.yaml` |
| C-26 | zastosowano, z poprawką | `PUT /me/games/{id}/favorite` dodane; Steam: `users.steam_id64` per konto (Q4) i `user_steam_games`, ustawiane w panelu lokalnym |

Otwarte pytania Q1–Q5 z tego pliku: Q1 = tak (część 5); Q2 nieaktualne (administracja lokalna); Q3 = brak praw (część 5); Q4 = konto Steam per konto EmuStart (część 5); Q5 nieaktualne (motywy odłożone).
