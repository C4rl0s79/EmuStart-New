# Etap 0: audyt EmustartNXT pod „EmuStart New”

> Autor: agent code-explorer, 2026-11-25. Tylko odczyt repozytorium `D:/GIT/EmustartNXT`.
> Raport przepisany bez zmian merytorycznych. Uwagi koordynatora są w `PODSUMOWANIE.md`.

## 0. Zakres i ograniczenia audytu

- Przeczytane: `docs/SPECIFICATION.md` (całość), `openwiki/architektura/przeglad-systemu.md`, `architektura/serwer-emustart.md`, `przeplywy/api-v1.md`, `emustart/graphify-out/GRAPH_REPORT.md` (linie 1–936 z 1527), `lumen/graphify-out/GRAPH_REPORT.md` (linie 1–1009 z 1751), `emustart/emustart/gogarchive.py` (1–200, 458–491), `config.py` (76–91), `prefs.ts` (60–108), `emustart/CHANGELOG.md` (3881–3902), `emustart/docs/GOG.md` (wyszukiwania), `goginstall.py` (wyszukiwania), wyniki Grep/Glob po obu drzewach.
- Nieprzeczytane w całości: `README.md`, `AGENTS.md`, `CLAUDE.md` i `CHANGELOG.md` podprojektów, `lumen/docs/INTEGRATION.md`, `docs/SAVE_SYNC_DESIGN.md`, większość źródeł Lumena (`src/main/**`, `src/renderer/**`), `emustart/web/`, Android/Kotlin. Wszystko, czego nie przeczytano, ma oznaczenie „niezweryfikowane”.
- Raporty bezpieczeństwa `CLAUDE-SECURITY-20261111-132710` i `CLAUDE-SECURITY-20261112-010325` **nie zawierają wyników skanu**: tylko `.gitignore` i `.claude-security-run/` (`scan-meta.json`, `target-files.json`). Lista ryzyk poniżej pochodzi z kodu, testów i CHANGELOG-u.
- Kilka wątków z historii projektu **nie występuje w tym repozytorium** (sekcje 6.2 i 7.1). Należą do GogGui (`D:/GIT/GogGui`).

## 1. Mapa systemu

### 1.1 Serwer: `emustart/` (Python)

Punkt wejścia: `emustart/server_main.py` (tryby `--panel`, `--service`, `--install`, `--login-link`; `_server_mode` ok. 75–120).

| Odpowiedzialność | Moduły (`emustart/emustart/…`) |
|---|---|
| Serwer HTTP, routing, reguły dostępu (`_near`, `_v1_ok`, `_local_ui`) | `server.py`, `remote.py` (`/v1`), `public.py` (port publiczny, UPnP, rate-limit), `tls.py` (EC P-256, przypięcie, klucz w DPAPI) |
| Logowanie urządzeń | `enroll.py`, `devices.py`, `accounts.py`, `invites.py`, `keystore.py`, `pinauth.py` |
| Panel serwera i API `/admin` | `srvadmin.py`, `srvapi.py`, `api.py` (klasa `Api`, 242 krawędzie w grafie) |
| Biblioteka, skanowanie, SQLite | `library.py` (WAL, `_migrate_lock` ok. 110–155), `scanner.py`, `systems.py`, `consoles.py`, `arcade.py` |
| Archiwum GOG (tylko odczyt) | `gogarchive.py` (indeks, `ChunkSet`, cache), `gogmeta.py`, `gogfinal.py`, `goginstall.py`, `goginno.py`, `gogexec.py`, `gogsaves.py`, `saverules.py` |
| Grafiki i metadane | `art.py`, `art_sources.py` (SteamGridDB, IGDB, TheGamesDB), `launchbox.py`, `metadata.py`, `logos.py`, `mediastore.py`, `userart.py`, `ownart.py`, `igdbseries.py` |
| Synchronizacja zapisów (poza v1) | `savesync.py`, `savebundles.py`, `saveslots.py`, `savemgr.py`, `savemigrate.py`, `ps2states.py`, `syncclient.py`, `acctbackup.py`, `usercollections.py`, `plock.py` |
| Emulatory, BIOS | `emulators.py`, `emucatalog.py`, `emustore.py`, `bios.py`, `ingame.py`, `hotkey.py`, `midigames.py`, `dosmidi.py`, `demoscene.py` |
| Pady i wejście | `pads.py`, `hidpad.py`, `sdlpads.py`, `xinput.py`, `uipad.py`, `winutil.py` |
| Motywy, klient | `themes.py`, `clientdist.py`, `updater.py`, `netsrc.py`, `libsync.py`, `partial.py` (bloki 1 MB), `profiles.py`, `unelevated.py` (`CreateProcessWithTokenW`) |
| Wiki/metadane zewnętrzne | `sysinfo.py` (Wikipedia/Wikidata), `demoscene.py`, `consoles.py` |
| Diagnostyka pamięci | `memwatch.py` (`server_main.py:117–118`) |
| Konfiguracja | `config.py`, `paths.py` (`use_server_layout`) |

Interfejs EmuStart (`emustart/web/*.js`) to czysty JS przez pywebview albo `POST /api/<metoda>`. `inputCtx` występuje tylko w `emustart/web/app.js` i `lumen/engine/web/app.js`, nie w TS Lumena.

### 1.2 Klient Lumen: `lumen/` (Electron + React + TS)

- `src/main/`: `index.ts`, `deckWindow.ts`, `desktopLayer.ts`, `elevation.ts`, `hangWatch.ts`, `serverActivity.ts`, `updater.ts`, `localMedia.ts`, `art/` (`artwork.ts`, `sgdb.ts`, `animated.ts`, `artSync.ts`), `library/service.ts`, `launchbox/service.ts`, `gog/provider.ts`, `steam/` (`webApi.ts`, `family.ts`, `storeMeta.ts`, `actions.ts`), `xbox/` (`account.ts`, `catalog.ts`), `input/rawhid.ts`, `store/prefs.ts`, `store/settings.ts`, `emustart/engine.ts`, `emustart/ipc.ts`.
- `src/renderer/src/`: `App.tsx`, `tv/TvApp.tsx`, `deck/DeckApp.tsx`, `deck/DeckTab.tsx`, `deck/logoFit.ts`, `screens/Settings.tsx`, `lib/perf.ts`.
- `src/shared/`: `types.ts`, `api.ts`, `deck.ts`, `series.ts`, `look.ts`.
- `lumen/engine/`: kopia `emustart/` (sekcja 5.1), uruchamiana jako `EmuStartEngine.exe` na `127.0.0.1` (`engine.ts:64, 66, 216`).

### 1.3 Przepływy danych

1. Serwer → klient przez `/v1` (HTTPS z przypiętym certyfikatem; porty 8740/8741, publiczny 8742 z UPnP), `serwer-emustart.md:91–97`.
2. Lumen → silnik Python na `127.0.0.1`: `POST /api/<metoda>` z `X-EmuStart: 1`.
3. Lumen → Steam (pliki klienta, `steam://`, Web API `webApi.ts:37`), Xbox (`xbox/account.ts:34–235`, `catalog.ts:123, 136`).
4. Pobieranie gier: `netsrc.py` → `partial.py` (bloki 1 MB, `partial.py:23`), łączenie bloków (`netsrc.py:34`, `COALESCE = 4`).
5. Archiwum GOG tworzy GOG Manager (GogGui). EmuStart je tylko czyta i nie pyta GOG (`gogarchive.py:3–4`).

### 1.4 Protokół klient–serwer (`openwiki/przeplywy/api-v1.md`)

| Obszar | Trasy | Kod |
|---|---|---|
| Info | `GET /v1/info` | `remote.handle` |
| Biblioteka | `GET /v1/library`, `/v1/systems`, `/v1/systems/<es>/games`, `/v1/games/<id>`, `/v1/games/<id>/file/<path>` (Range) | `remote.py` |
| Urządzenia | `POST /v1/enroll/request\|poll\|decide\|pending`, `POST /v1/auth/challenge\|token\|logout` (token 1 h, EC P-256) | `enroll.py` |
| GOG | `GET /v1/gog/…`, `…/builds/<build>/manifest` | `gogarchive.py`, `remote.py` |
| Zapisy (poza v1) | `POST /v1/savesync/…` | `savesync.py` |
| Grafiki | `POST /v1/userart/choices`, `GET /media/…` | `userart.py` |
| Emulatory, BIOS | `/v1/emulators/…`, `/v1/emuprofiles`, `/v1/bios` | `emustore.py`, `bios.py` |
| Serie IGDB | `GET /v1/series`, `/v1/series/progress`, `POST /v1/series` | `igdbseries.py` |
| Motywy | `/v1/themes/…` | `themes.py` |
| Blokady | `POST /v1/lock/take\|renew\|release\|status` | `plock.py` |

Formaty: JSON, błędy 401/403/404 z `error`/`reason` (`api-v1.md:137–146`), pliki binarne strumieniowo, profile jako zstd z `X-Mtime`. **WebSocket: niezweryfikowane** (nie znaleziono w przeczytanych plikach).

### 1.5 Magazyny danych

| Dane | Format | Miejsce |
|---|---|---|
| Biblioteka serwera | SQLite WAL | `server\library.sqlite` (`library.py:145`) |
| Konfiguracja | JSON | `server\config.json` (`paths.py:44`) |
| Indeks archiwum GOG | JSON, klucz `[mtime_ns, rozmiar]` | `DATA/gog/index-cache.json` (`gogarchive.py:463–484`) |
| Reguły zapisów | JSON + `meta.etag` | `saverules.py:113–119` |
| Konta, urządzenia, zaproszenia | JSON | `server\` |
| Prefs Lumena | JSON | `store/prefs.ts:68–89` |
| Klucze urządzenia | Android Keystore / TPM / DPAPI | `tls.py`, `keystore.py` |

Klient Lumen **nie używa SQLite** (spec wymaga SQLite u klienta).

### 1.6 Zewnętrzne API

| Usługa | Hosty | Gdzie |
|---|---|---|
| GOG | serwer: brak zapytań; w kodzie brak `api.gog.com` / `cdn.gog.com` | `gogarchive.py:3–4`; `lumen/src/main/gog/provider.ts` nieprzeczytany |
| Steam | `api.steampowered.com`, `store.steampowered.com`, `steamcommunity.com`, `partner.steamgames.com`, `steamspy.com` | `steam/webApi.ts:3–37`, `family.ts:14–16`, `storeMeta.ts:214–231` |
| Grafiki Steam / SGDB | `shared.steamstatic.com`, `cdn2.steamgriddb.com`, `www.steamgriddb.com/api/v2` | `art/artwork.ts:53`, `userart.py:34`, `art_sources.py:216`, `sgdb.ts:5, 10` |
| IGDB | `api.igdb.com`, `id.twitch.tv`, `images.igdb.com` | `art_sources.py:266, 283` |
| TheGamesDB | `api.thegamesdb.net`, `cdn.thegamesdb.net` | `art_sources.py:363, 399, 412` |
| LaunchBox | `gamesdb.launchbox-app.com`, `images.launchbox-app.com` | `launchbox.py:32–34`, `launchbox/service.ts:20` |
| Wikipedia / Wikidata | `en/pl.wikipedia.org`, `wikidata.org` | `sysinfo.py:127–201` |
| Microsoft / Xbox | `login.microsoftonline.com`, `*.xboxlive.com`, `displaycatalog.mp.microsoft.com`, `catalog.gamepass.com` | `lumen/src/main/xbox/*.ts` |
| RetroAchievements | `retroachievements.org` | `api.py:354` |
| Libretro / emulatory | `buildbot.libretro.com`, `thumbnails.libretro.com`, `dl.dolphin-emu.org`, `api.github.com` | `emucatalog.py:33, 207, 314`, `systems.py:164` |
| Pouet / Demozoo | `api.pouet.net`, `demozoo.org` | `demoscene.py:26–27` |
| GitHub | `api.github.com`, `raw.githubusercontent.com` | `updater.py:46–95`, `saverules.py:34–35`, `lumen/src/main/updater.ts:29–35` |
| Google (portal) | `accounts.google.com`, `oauth2.googleapis.com` | `webportal.py:52–54` |
| Vogons | `vogonswiki.com` | `midigames.py:9` |

## 2. Co przenieść (jako koncepcję, algorytm, format lub testy)

### 2.1 Bezpieczeństwo ścieżek i sekretów

- `safe_rel` (`gogarchive.py:61–83`): odrzuca znaki sterujące, ścieżki bezwzględne, `..`, `:`, `<>"|?*`, nazwy kończące się spacją lub kropką, nazwy zarezerwowane Windows (`_WIN_RESERVED`, 42). `safe_join` (86–95) sprawdza wynik po `resolve()`. Testy: `test_windows_path_aliases_rejected`, `test_normal_paths_still_fine` (`tests/test_security.py:67–72`).
- `SECRET_KEYS` (46–48) i `strip_secrets` (98–105).
- Wyrażenia `PRODUCT_ID`, `BUILD_ID`, `MANIFEST_ID` (39–41), `HEX32` (38), `chunk_path` (152–156).
- Lokalny UI: sprawdzanie `Host` (DNS rebinding), własny nagłówek, CSP (`CHANGELOG.md:3885–3896`); testy `test_panel_needs_local_connection_even_with_forged_host`, `test_ui_api_and_panel_only_from_this_computer` (`test_security.py:22, 137`).
- Klucz serwera tylko lokalnie (`test_security.py:144`), token tylko w nagłówku (102), wrogi nagłówek nie odwołuje urządzeń (91), przypięcie TLS (108), limit prób rejestracji (119); 20 złych kluczy / 10 min → blokada 30 min, max 32 połączenia (`serwer-emustart.md:122–124`).

### 2.2 Archiwum GOG

- Format `goggui-depot-archive` v1: `archive.json` (`gogarchive.py:35–36`, `check_format` 140–150), `chunks/ab/cd/<md5>`, `manifests/depot|dep/…`, `products/<pid>/<build>.json|.meta.json` (6–11).
- Tylko Galaxy content-system v2 (`gogarchive.py:406–407`).
- Hash buildu `content_hash` (202–220): kanoniczny JSON bez `created`, `verified`, `updated`.
- Kompletność buildu: `index_record` (387–457), `chunk_problem` (366–385); deep-check MD5 pliku (378).
- Weryfikacja chunka w pamięci: `chunk_bytes` (810–824), MD5. Spec wymaga SHA-256 (sekcja 6.2).
- `ChunkSet` (258–327): posortowane tablice, `bisect`. Powód: przy milionach chunków słowniki zajmowały gigabajty (`serwer-emustart.md:137–140`). Testy: `tests/test_gog_chunkset.py:17–92`, `test_gog_server.py:388`.
- Cache indeksu: `CACHE_VERSION = 1`, zapis co 25 buildów lub 60 s (458–460), klucz `[mtime_ns, rozmiar]` (`_stamps` 475–484).
- „Pinned build”: `pinned(pid, build, want_hash)` (754), wyjątek `Changed` (750).
- `build_manifest` (794–808).
- Instalacja u klienta: `goginstall.py` (`support_rel` 294–299, `_move_legacy` 700–735 tylko dla starych instalacji), `gogfinal.py` (`resolve`, `apply_script`), `gogexec.py` (`parse_cmd`, `_reg_add`, `_expand`: skrypty GOG jako akcje, bez powłoki; `shell=True` nie występuje), `goginno.py`.
- Testy do odtworzenia: `test_gog_server.py` (22 testy, `CHANGELOG.md:954`), `test_gog_install.py`, `test_gog_script_actions.py`, `test_gog_chunkset.py`, `test_gog_meta.py`, `test_gog_art_refresh.py`, `test_gog_saves.py`, `test_gog_review_fixes.py`. Fikstura: `tests/goghelp.py` (fałszywe archiwum, 70, 147).

### 2.3 Urządzenia, API, protokół

- Tożsamość = konto + urządzenie, klucz EC P-256, challenge/token 1 h (`api-v1.md:43–72`, `enroll.py`).
- Reguły portów (`serwer-emustart.md:91–107`): `_near` (adresy prywatne + Tailscale 100.64.0.0/10), `_v1_ok`, `_local_ui`, `refuse` z doczytaniem treści ≤ 1 MB (`server.py:56`).
- Pobieranie: bloki 1 MB, COALESCE = 4, reconnect, fallback SMB (`netsrc.py`, `partial.py`, testy `test_download_from_server_coalesced`, `test_reader_reconnects_after_close`, `test_size_mismatch_falls_back_to_smb`).
- `plock.py` (jedna gra naraz), `public.py` + UPnP (`test_from_location_rejects_control_url_outside_lan`).

### 2.4 Reguły działania i wydajność

- Atomowa podmiana pliku z ETag i walidacją (`saverules.py:14, 113–119, 151–189`), `write_atomic`, kopie zapasowe (ostatnie 10, `api-v1.md:108`).
- Pomiary: `netsrc.py:34` (4 MB ≈ 1,5× szybciej), `ROADMAP.md:21–22`.
- Stronicowanie dużych list, gzip (`test_three_devices.py:316`).
- `GogService` (74 krawędzie), `_Hub`.

### 2.5 Steam i Lumen (koncepcje)

- `steam/family.ts`, `storeMeta.ts` (`GENRE_PL`, `COOP_CATEGORIES`, `parseAppDetails`), `webApi.ts`.
- Tryb TV `tv/TvApp.tsx`, pad `input/rawhid.ts`, `lib/primary.ts`; dokumentacja `openwiki/architektura/lumen-tryb-tv.md` (nieprzeczytana).
- Animowane okładki `art/animated.ts`; cover flow w `renderer/src/components/` (niezweryfikowane).
- Deck: `deckWindow.ts` (koncepcja osobnego okna).
- Uruchamianie bez podniesienia: `unelevated.py:124` (`CreateProcessWithTokenW`, token Eksploratora). Lumen sam używa `elevation.ts` do podniesienia.

### 2.6 Testy do odtworzenia w Catch2/GTest

| Obszar | Plik | Przypadki |
|---|---|---|
| Ścieżki i sekrety | `tests/test_security.py` | aliasy ścieżek Windows, nazwy zarezerwowane, przypięty certyfikat, klucz w nagłówku, tokeny, limit prób |
| Indeks GOG | `test_gog_server.py` | kompletność buildu, brak sekretów, autoryzacja, przypięcie, 409 |
| ChunkSet | `test_gog_chunkset.py` | duplikaty, rozmiary -1 / 2**70 / "x", wyszukiwanie |
| Instalacja GOG | `test_gog_install.py`, `test_gog_script_actions.py` | instalacja od zera, język/wersja, nie nadpisuj plików gracza, DLC |
| Skrypty GOG | `test_parse_real_gog_scripts` (lumen engine) | prawdziwe skrypty, `dword` z nieznaną zmienną |
| Pobieranie | `test_netsrc.py`, `test_three_devices.py` | coalesce, reconnect, fallback SMB, duże listy |
| Urządzenia | `test_enroll.py`, `test_accounts.py` | kod, zatwierdzenie, odrzucenie, wygaśnięcie |
| Multidisc | `test_multidisc.py` | litery dysków, wyjątki Amiga, nie łącz po tytule |
| Serie IGDB | `test_igdb_series.py` | franczyza, błąd IGDB ≠ brak dopasowania |
| Motywy | `themes.py` (`check_css`, `check_svg`, `contrast`) | walidacja paczek |
| Lumen TS | vitest | `storeMeta`, `settings.ts` (`cleanLangs`, `isValidSteamId64`), `prefs.ts` |

Dane testowe: `tests/goghelp.py`, `test_gog_chunkset.py`, `test_multidisc.py`.

## 3. Czego nie przenosić

| Element | Gdzie | Powód |
|---|---|---|
| Android | `emustart/android/**` | poza v1 |
| Synchronizacja zapisów | `savesync.py`, `savebundles.py`, `saveslots.py`, `savemgr.py`, `ps2states.py`, `syncclient.py`, `savemigrate.py`, `acctbackup.py`, `usercollections.py`, `plock.py`(?) | poza v1 |
| UI przeglądarkowy i pywebview | `emustart/main.py`, `emustart/web/**`, `--browser` | klient Qt/QML |
| Kopia silnika w Lumenie i jej testy | `lumen/engine/**` | duplikat (5.1) |
| Xbox / MS Store / Game Pass | `lumen/src/main/xbox/**` | brak w spec (pytanie 2) |
| Emulatory retro | `emulators.py`, `ingame.py`, `hotkey.py`, `pads.py`, `dosmidi.py`, `midigames.py`, `emucatalog.py`, `emustore.py`, `bios.py` | do decyzji (pytanie 1) |
| Demoscena, arcade, Wikipedia dla systemów | `demoscene.py`, `arcade.py`, `sysinfo.py` | brak w spec |
| LaunchBox, TheGamesDB, RetroAchievements | `launchbox.py`, `art_sources.py`, `api.py:354` | spec wymienia inne źródła (pytanie 5) |
| `vfs.py` (WinFsp) | `api.py:100, 2681` | brak w spec |
| Panel pywebview | `server_main.py --panel`, `srvadmin.py` | do decyzji (pytanie 6) |
| `memwatch.py` | | diagnostyka; w nowym projekcie metryki |
| PyInstaller | `emustart/emustart.spec` | |

## 4. Kompatybilność wsteczna (do usunięcia)

| # | Miejsce | Co robi |
|---|---|---|
| 1 | `config.py:79–90` (`LEGACY`, `_legacy_defaults`), wywołanie `config.py:47` | domyślne ścieżki sprzed 0.37.4 z konkretnego komputera |
| 2 | `paths.py:44–60` (`use_server_layout(migrate=True)`) | przeniesienie `config.json` i `data` do `server\` |
| 3 | `mediastore.py:14, 171–180, 276–280`; `api.py:124`, `srvapi.py:35` | migracja starych grafik |
| 4 | `savemigrate.py` (`CHANGELOG.md:1998`) | zapisy sprzed 0.47 |
| 5 | `profiles.py:772–808` (`_migrate_settings`) | migracja ustawień profili |
| 6 | `srvadmin.py:520–580` | kopiowanie profili do układu 2.0 |
| 7 | `goginstall.py:294–299, 367, 404, 700–735` | pliki `support` w instalacjach sprzed `support_rel` |
| 8 | `goginstall.py:1160–1190` (`_has_compat_registry`) | dopisywanie wpisów rejestru starym instalacjom |
| 9 | `userart.py` ok. 265–271, `api-v1.md:121–135` | klucze `tv\|…` → `desktop\|…` |
| 10 | `prefs.ts:87` (`version < 4`), `:88, 91–108` (`mergeTvArt`, `artTv`) | migracja prefs i scalanie grafik TV |
| 11 | `updater.py:48, 79–95` (`LEGACY_REPO`), `clientdist.py:34–43` | wydania ze starych repozytoriów |
| 12 | `server.py` (`_v1_ok` „od 0.43”), `serwer-emustart.md:103` | rozróżnianie wersji klienta |
| 13 | `api-v1.md:95`, `serwer-emustart.md:85` | flagi funkcji zależne od wersji |
| 14 | `gogarchive.py:149–150` | odmowa archiwum wyższej wersji (rozsądne, zostawić regułę) |
| 15 | `test_security.py:38, 87` | testy starych tras i plików |
| 16 | `lumen/engine/tests/test_old_client_file_in_use_…`, `test_old_copy_returned_at_once_…` | testy zgodności ze starym klientem |
| 17 | `emustart/docs/KONCEPCJA-usuniecie-zgodnosci.md` | istniejący plan usunięcia zgodności (przeczytać przed decyzją) |

## 5. Przestarzałe i podwójne implementacje

### 5.1 Podwójna implementacja

- `lumen/engine/` to kopia `emustart/` (dawniej `git subtree`, `przeglad-systemu.md:106–112`, `lumen/engine/UPSTREAM.md`). Wersje 0.66.1 vs 0.62.0. Różnią się m.in. `paths.py` i `server.py`.
- Te same pliki w obu drzewach: `gogarchive.py`, `memwatch.py`, `unelevated.py`, `vfs.py`. Te same nazwy testów w `emustart/tests/` i `lumen/engine/tests/`.
- Lumen w TS powiela część logiki serwera: `art/artSync.ts`, `library/service.ts`, `steam/*.ts`. W nowym projekcie to naruszenie zasady „bez duplikacji serwer/klient”.

### 5.2 Obejścia Electron/Chromium

- 60 wystąpień API Electron w 8 plikach (`index.ts`, `deckWindow.ts`, `desktopLayer.ts`, `hangWatch.ts`, `core/uiMode.ts`, `input/rawhid.ts`, `xbox/account.ts`, `steam/family.ts`, `emustart/ipc.ts`).
- `localMedia.ts:42` (`http://local`) → w Qt `QQuickImageProvider`.
- Dwa interfejsy o tym samym celu (React Lumena i JS EmuStart) → jeden QML.
- `electron-builder.yml`, `electron.vite.config.ts`, `package.json`; `lib/perf.ts`, `hangWatch.ts`.
- `elevation.ts`: Lumen jako administrator, gry przez `unelevated.py`. W Qt osobny pomocnik UAC.

### 5.3 Martwy kod

- Brak dowodu na martwe moduły w `emustart/emustart/` (każdy z `vfs`, `arcade`, `hidpad`, `midigames`, `launchbox`, `savemigrate`, `sysinfo` ma importującego albo jest uruchamiany ręcznie: `api.py:100, 2681`, `art.py:227`, `metadata.py:324`, `hotkey.py:26`, `remote.py:915`, `CHANGELOG.md:1998`).
- Niezweryfikowane: użycie wszystkich `ACTIONS` z `srvadmin.py:909`.

## 6. Zakres v1.0 a stary kod

### 6.1 Poza v1.0 (w kodzie)

Android, synchronizacja zapisów, zgodność z klientami 0.x, Xbox, emulatory, demoscena/arcade/MIDI, RetroAchievements.

### 6.2 Wymagania spec bez odpowiednika (lub częściowe)

| Wymaganie | Stan w EmustartNXT | Dowód |
|---|---|---|
| SHA-256 | chunki i pliki: MD5; hash buildu: SHA-256 | `gogarchive.py:378, 824`; `docs/GOG.md:72–75` |
| Pauza/wznowienie/anulowanie/restart/prędkość/ETA | częściowo: Range, reconnect, `RateMeter`; restart niezweryfikowany | `partial.py:23` |
| Aktualizacja przez diff manifestów (kroki 1–8) | częściowo: `Changed`, `pinned`, `build_manifest`; diff u klienta niezweryfikowany | `gogarchive.py:750–808` |
| Opisy GOG „Product Description NNNN” | **nie znaleziono** | grep bez trafień |
| Źródła opisów i priorytet | Wikipedia, IGDB, LaunchBox, TheGamesDB; priorytet per gra niezweryfikowany | graf |
| Tokeny urządzeń, TLS z przypięciem | są | `enroll.py`, `tls.py` |
| XSS | CSP, ochrona `Host` | `CHANGELOG.md:3895–3896` |
| Command injection | brak `shell=True` / `os.system` w `emustart/emustart`; Lumen niezweryfikowany | grep |
| Path traversal | jest | `gogarchive.py:61–95` |
| Wersjonowanie API | `/v1/…` bez `/api` | `api-v1.md` |
| WebSocket | **niezweryfikowane** (nie znaleziono) | – |
| SQLite u klienta | Lumen: JSON | `prefs.ts` |
| Lazy loading, cache, limit pobrań grafik | częściowo (`artwork.ts`); limit niezweryfikowany | graf |
| Tryb TV: kursor, mysz, hover | niezweryfikowane | `tv/TvApp.tsx` |
| Motywy | są | `themes.py` |

## 7. Ryzyka migracji

### 7.1 Techniczne

- Archiwum GOG tworzy zewnętrzny GOG Manager (`D:\GIT\GogGui`). Zmiana jego formatu rozbija indeks.
- **Konwersja v1 `main.bin` → v2 nie występuje w tym repo** (grep `main\.bin` bez trafień). Jest w GogGui.
- 40 tys. gier: SQLite WAL, `ChunkSet`, `index-cache.json`; brak pomiarów 40 tys.
- Brak stałej „1 MiB” chunka w repo: rozmiar z manifestu (`csize`, `gogarchive.py:249`). Blok pobierania 1 MB (`partial.py:23`) to coś innego.
- SMB/NAS: `RemoteFs`, `DirFs`, fallback SMB, junction (`profiles.py:437–452, 557`; `savebundles.py:632`).
- Windows API: `CreateProcessWithTokenW`, DPAPI, HKLM `GOG.com\Games` (`goginstall.py:1144–1299`), WinFsp, junction, Harmonogram zadań, `icacls`.
- Brak bezpośrednich zapytań do GOG CDN/API w EmuStart (`gog/provider.ts` niezweryfikowany).
- Limity i zmiany API IGDB, SteamGridDB, TheGamesDB, LaunchBox, Wikipedii: niezweryfikowane.

### 7.2 Bezpieczeństwo

- Naprawione w EmustartNXT, do zachowania jako wymagania: brak haseł i tokenów w kopiach ustawień (`CHANGELOG.md:3886–3890`), DNS rebinding (3891–3894), CSP (3895–3896), spreparowany indeks wznowień na NAS (3897–3898), sekret IGDB w treści zapytania (3899), log bez tytułów cudzych okien (3900–3901).
- Klucze podpisu przenoszone między repozytoriami (`CHANGELOG.md:532, 2572–2579`). W nowym projekcie nowe klucze.
- `tls-key.pem` zaszyfrowany, hasło w DPAPI (`serwer-emustart.md:110–116`).
- `clientSecret` / `clientId` w `.meta.json` (`gogarchive.py:10`, `SECRET_KEYS`).
- `safe_join` przez `resolve()`: wyścig TOCTOU z symlinkami nieanalizowany.
- Lumen jako administrator rozszerza powierzchnię ataku IPC (`127.0.0.1`, `X-EmuStart: 1`).
- `localMedia.ts:42`: w Qt ograniczyć do katalogu grafik.

### 7.3 Dane użytkownika

Pytanie blokujące: czy nowy system czyta istniejące archiwum GOG, `library.sqlite`, `config.json`, prefs Lumena, `index-cache.json`, rejestr `GOG.com\Games`?

### 7.4 Wydajność i pamięć

`ROADMAP.md:21–22` (8 strumieni 54,2 MB/s, 4: 20,7 MB/s), `CHANGELOG.md:263`, `netsrc.py:34`. Brak pomiarów 40 tys. gier i testu pamięci `ChunkSet`.

## 8. Pytania do użytkownika

1. Czy emulatory (RetroArch, PCSX2, DuckStation, Dolphin) są w v1?
2. Czy Xbox / Microsoft Store / Game Pass są w v1?
3. Czy nowy serwer czyta istniejące dane (archiwum GOG, `library.sqlite`, `config.json`, prefs, `index-cache.json`)? Migracja jednorazowa czy żadna?
4. SHA-256: każdego chunka i pliku czy tylko hash buildu?
5. Czy LaunchBox, TheGamesDB, RetroAchievements, Wikipedia, Pouet/Demozoo są w v1?
6. Czy panel serwera jest w v1?
7. Potwierdzić, że synchronizacja zapisów jest poza v1 i nie wpływa na API v1.
8. Czy nowy projekt ma własne klucze podpisu wydań?
9. Czy klient Qt potrzebuje procesu podniesionego (UAC) do instalacji GOG i w jakim zakresie?
10. `/api/v1` (spec) czy `/v1` (stary system)?
