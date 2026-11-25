# Etap 0: audyt emulatorów, BIOS-ów i ROM-ów w EmustartNXT

> Autor: agent code-explorer, 2026-11-25. Tylko odczyt `D:/GIT/EmustartNXT/emustart/`, bez `lumen/` i `lumen/engine/`.
> Kontekst: decyzja D2 (emulatory w 1.0) i D4 (później kopiowanie stanów RetroArch oraz kart PCSX2 i DuckStation) z `PODSUMOWANIE.md`.
> Niezweryfikowane, bo nieprzeczytane w całości: `art.py`, `pads.py`, `uipad.py`, `xinput.py`, `arcade.py`, `savebundles.py`, `savesync.py`, `translations.py`, `cache.py`, `emuprofiles.py`, `igdbseries.py`, `demoscene.py`, `dosmidi.py`, `test_ingame.py`, `test_settings_emulators.py`.
> Ścieżki względem `D:/GIT/EmustartNXT/emustart/emustart/`, chyba że podano inaczej.

## 1. Model danych

### 1.1 Systemy

- `systems.py:24–115`: słownik `SYSTEMS` kluczowany nazwą folderu EmulationStation (`es`), ok. 73 wpisów. Pola: `display`, `plat` (kod platformy), `libretro` (nazwa bazy libretro/No-Intro), `exts`, `kind` (`cart|disc|arcade|mixed`).
- Rozszerzenia: `_CART = "zip,7z"` (15), `_DISC = "m3u,chd,cue,gdi,cdi,iso,rvz,cso,pbp"` (16), listy własne np. `psp` (29–30), `gamecube`/`wii` (51–52).
- `JUNK_EXTS` (118–120) tylko dla nieznanych folderów (`scanner.py:219–221`). Nieznany folder ma `kind="mixed"` (131–132).
- `FAMILIES` (138), `family()` (143). Aliasy `FOLDER_ALIASES` (177), `names()` (264), `match_folder()` (284). Nazwy No-Intro/Redump to słowa kluczowe w kodzie, nie dane z DAT.
- Duplikaty: `x360`/`xbox360` (91–92), `tg16`/`pcengine` (62–65), dwa `amigawhd*` → `AMIGA`.

### 1.2 Gra emulowana

| Pojęcie | Gdzie | Uwagi |
|---|---|---|
| Tabela `games` | `library.py:18–112`: `id`, `es`, `rel`, `name` (z tagami, klucz miniatur), `title`, `files` (`[rel,size,mtime]`), `multidisc`, `set_name`, `parent`, `hidden`, `src`, `trans`, `tbase` | **brak sumy ROM-u** |
| Tożsamość między urządzeniami | `savesync.game_id(es, name)` (`emuchoice.py:85, 113`) | oparta na nazwie; zmiana nazwy (arcade: set → pełna nazwa, `scanner.py:288–294`) zrywa powiązanie |
| Multidisc | `scanner.py:33–41` (`disc_of`), `:61–93` (`_merge_discs`), `:48–54` (`playlist_entries`) | regiony z tym samym numerem płyty rozdzielane po dopisku (76–84) |
| `.m3u` | `launcher.py:307–318`, `emulators.py:90–91` (`_M3U_YES`) | |
| ZIP/7Z | `launcher.py:302–305, 321–355` (`_extract`), `pick_rom` (889), `DISK_EXTS` (882), `emulators.py:86–87` (`ZIP_NATIVE`) | `_extract` bierze `Path(m.filename).name`, więc zip-slip nie występuje |
| CHD, CUE/BIN, GDI | `systems.py`, arkusze w `scanner.py:127–155` | bez parsowania zawartości |
| Regiony i oznaczenia | `library.py:284–304` (`HIDE_GROUPS`: beta, demo, pirate, unl, program) | region to wolny tekst w nazwie |

### 1.3 Emulator, rdzeń, profil

- `emucatalog.py:38–85` (`STANDALONE`, 19 pozycji): duckstation, pcsx2, rpcs3, ppsspp, vita3k, dolphin, cemu, eden, citron, azahar, melonds, ares, snes9x, mgba, flycast, xenia, xemu, shadps4, mame. Pola: `type` (github/dolphin/eden), regex assetu, `dir`, `portable`, `keep`.
- `emulators.py:44–51` (`STANDALONE_PREF`), `emucatalog.py:94–109` (`CORES`), `emulators.py:54–72` (`CORE_PLATS`); pliki `info/<rdzeń>_libretro.info` dają bazy i nazwy (`emulators.py:145–160`).
- Argumenty: `emulators.py:21–41` (`EMU_ARGS`), placeholdery `%ROM%`, `%ROMDIR%`, `%SET%` (7–11, 224–241).
- Profile: `profiles.py:1–25`, `:46` (`paths.APP/"profiles"`), lease 300 s / odnawianie 60 s (44–45); ustawienia per profil `settings/<emulator>/…` (13–17); konto RA `retroachievements.json` (1418–1432).
- Wybór na koncie: `emuchoice.py:1–17, 35–44` (`key_of`: `retroarch#<rdzeń>` albo `standalone:<emulator>`, bez ścieżek i argumentów).

### 1.4 BIOS

- Wymagane pliki: `bios.py:20, 29–40` (`firmwareN_path` z `.info`), Kickstarty `bios.py:78–79`.
- **Brak sum kontrolnych.** `remote.py:933–1009` sprawdza tylko nazwę (`_BIOS_PART`) i rozmiar ≤ 64 MB.
- Lokalizacje: `config.py:30` (`bios_dir`), `remote.py:946–955`. Kopiowanie: `bios.py:49–71` (tylko brakujące, bez nadpisywania, cache nieobecnych 30 min).

## 2. Skanowanie ROM-ów (`scanner.py`)

1. `collect_systems` (319–357): foldery z `config.rom_roots()` (`config.py:93`) dopasowane `match_folder`, w razie braku „nadrzędny + folder”; tłumaczenia `[T-En]` (niezweryfikowane); nieznane foldery pomijane, o ile nie włączono ich ręcznie.
2. `scan_system` (228–316): `_walk` (102–124, głębokość 3, `os.scandir`, bez podążania za dowiązaniami), `_group_files` (156–193), `_merge_discs`; foldery-gry PS3/X360 przez `_folder_games` (194–215, głębokość 8).
3. Deduplikacja po `rel` (237–251), wygrywa pierwszy folder.
4. Arcade: `arcade.lookup` (256–257).
5. UPSERT do `games` (296–305), usuwanie zniknięć paczkami po 500 (306–312).

Rozpoznawanie tylko po rozszerzeniu i nazwie, bez sum i nagłówków. **Skan pełny przy każdym starcie, bez trybu przyrostowego.** `DirEntry.stat()` nie robi dodatkowego zapytania SMB (103–104). Cache pobranej gry po rozmiarze i mtime (`cache.py:80–87`), kopiowanie blokami 4 MB (`cache.py:24`). Brak pomiarów dużych zbiorów.

## 3. Emulatory: źródła, instalacja, aktualizacja

### 3.1 Źródła (`emucatalog.py`, `latest()` ok. 294–348)

| Pozycja | Źródło | Wersja | Weryfikacja |
|---|---|---|---|
| 19 emulatorów | `api.github.com/repos/<repo>/releases` (277–292), opcjonalny `GITHUB_TOKEN` (204–208) | tag lub data | **brak** (`digest` nieczytany; czyta go `clientdist.py:100`) |
| Dolphin | tagi GitHub + `dl.dolphin-emu.org` (307–315) | tag | brak |
| Eden | skrobanie HTML (316–325) | z URL | brak |
| RetroArch | `buildbot.libretro.com/stable/` (327–336) | najwyższa z listingu | brak |
| Rdzenie | `buildbot…/nightly/windows/x86_64/latest/<rdzeń>_libretro.dll.zip` (337–345) | „nightly-RRRRMMDD” z `Last-Modified` | brak |
| capsimg | GitHub (346+) | asset | brak |
| `7zr.exe` | `7-zip.org` (245–253) | – | **brak sumy** |
| `info.zip` | buildbot (170) | – | brak |
| FBNeo DAT | GitHub raw (`arcade.py:141–143`) | 30 dni | brak |

SHA-256 powstaje dopiero na serwerze po pobraniu (`emustore.py:190–195, 241`), więc chroni tylko transfer serwer → komputer.

### 3.2 Magazyn na serwerze (`emustore.py`)

- `emu_store_dir` albo `SERVER/emulators` (50–51); układ `<pozycja>/<wersja>/…` + `.manifest.json` (`{rel: [rozmiar, sha256]}`) + `.archive.zip` (5–9, 117–140).
- Docstring mówi „bieżąca i poprzednia” (14–15), ale `_prune` (258–264) usuwa wszystko poza `keep`; wywołujący niezweryfikowany.
- `needed()` (97–114): systemy z grami i wybory z panelu. Harmonogram raz na dobę (`scheduler` 395, `DAY` 44) i na żądanie (370).
- `HOLD_ITEMS = ("pcsx2",)` (267), `_hold` (270–278): wstrzymanie PCSX2 ze względu na stany z telefonu.

### 3.3 Instalacja na komputerze (`installer.py`)

- `install()` z blokadą (276–282); `_install()` (285–352): manifest, pomijanie plików użytkownika (`keep_file`, 308–309), porównanie rozmiaru i SHA-256 (310–311), wykrycie zablokowanych `.exe`/`.dll` (`Busy`, 314–315), archiwum jednym strumieniem z `Range` (`_fetch_archive` 230–271).
- SHA-256 każdego rozpakowanego pliku (333–335), zapis przez `.emustart-new` + `os.replace` (327, 337).
- `emu_root` (`config.py:21, 62–69`, domyślnie `<program>/Emulatory`), tryb przenośny `portable.txt`/`portable.ini` (345–348).

### 3.4 Wykrywanie (`emulators.py`)

`_binaries` (125–142): `*.exe` do 3 poziomów, bez `update_staging`/`backup`/`old` i instalatorów (93–96). `_scan_root` z cache w pamięci procesu (163–180, `forget_scan()` po instalacji). `options_for` (183–216): argumenty tylko z `EMU_ARGS` i szablonów rdzeni.

## 4. Uruchamianie

| Krok | Miejsce | Uwagi |
|---|---|---|
| Wywołanie | `api.py:1147–1206` → `launcher.Session` → `_play` (`launcher.py:358`) | brak emulatora → `need_install` (`api.py:1161–1170`) |
| argv | `emulators.build_command` (224–241) | `shlex.split(posix=False)`, `%ROM%` w cudzysłowie |
| Start | `unelevated.popen(cmd, cwd, env=sdlpads.env())` (`launcher.py:504, 749`) | lista → `list2cmdline` (`unelevated.py:144`), **bez powłoki** |
| Bez admina | `unelevated.py:100–157` (`CreateProcessWithTokenW`) | |
| RetroArch | `--appendconfig` (`ingame.py:871, 1010`), `--config` (1039) | zmiany cofane po wyjściu (1013–1018) |
| DuckStation / PCSX2 | edycja `settings.ini` / `PCSX2.ini` (`ingame.py:191–228, 443–464`) | tylko na sesję |
| Wymagane ustawienia z serwera | `emupolicy.py:25+` (`DEFAULTS`), format `Sekcja\|Klucz = wartość` (9–11) | |
| Zapisy w profilu | junction (`profiles.py:1–11, 437–458`), `ingame.py:612–632` | |
| Koniec gry | `winutil.close_windows(pid)` (`ingame.py:705–706`), RA `quit_on_close_content` (`emupolicy.py:29`) | |
| Fokus | `winutil.bring_to_front` (75–88: Alt + `keybd_event` + `SetForegroundWindow`), `set_topmost` (125) | |
| Klawisze | `winutil.send_keys` (167–179, `SendInput`) | hotkeys |
| Porty padów RA | `ingame.py:713–731` (`ra_ports`) | odtwarza logikę RetroArcha 1.22, kruche |

Command injection z sieci: nie znaleziono. Brak `shell=True` i `os.system`; `cmd.exe` tylko w ścieżkach GOG (`gogfinal.py:349, 1068`). Argumenty z `EMU_ARGS`; zdalnie nie da się ich zmienić (`remote.py:681–688`); `emuchoice.apply` (94–137) bierze exe i argumenty z lokalnego skanu. Wyjątek: lokalne UI `api.system_set` (`api.py:2011–2027`) przyjmuje dowolne `exe` i `args`, bez sprawdzenia względem `emu_root`.

## 5. Pady

| Moduł | Rola |
|---|---|
| `xinput.py:43–45` | XInput (`xinput1_4` / `1_3` / `9_1_0`) |
| `hidpad.py:30–46, 168–170, 259, 511` | pady HID (PS, Switch, GameSir, Xbox DInput), `LAYOUTS`, `GUIDE`; **layouty skopiowane z Lumena** (`hidpad.py:9` vs `hidLayout.ts`) |
| `sdlpads.py:30–36, 10–12, 146, 189` | `SDL_GAMECONTROLLERCONFIG`, numer SDL-n przez proces `--sdl-probe` |
| `pads.py:59, 81`, `uipad.py:31, 45, 65` | kolejność padów, sterowanie menu (niezweryfikowane) |
| `hotkey.py:30–39` | skróty Select + przycisk (`COMBOS`) |
| `ingame.py:1459–1520` | Dolphin `Hotkeys.ini` (testy `test_emulators.py:502–578`) |

`hotkey.GameMenu` (`hotkey.py:42`) przejmuje pad przy otwartym menu (15–17). Powrót po grze: `on_finished` (`launcher.py:483–484`, `api.py:1200–1205`).

## 6. Grafiki i metadane retro

- Grafiki: `art.py:28` (`KINDS`), `:89–91` (`MIN_FREE` 2 GB, limity rozmiarów). Kolejność źródeł (`art_sources.py:1–13`): libretro po nazwie, libretro po liście plików, SteamGridDB, IGDB, TheGamesDB. `libretro_match` (164–188): dokładnie po `base_key`, dalej prefiks 6 znaków, długość ±12, podobieństwo ≥ 0,9; `MATCH_MIN = 0.8` (31); indeks listingu z TTL 30 dni (138–161); `systems.thumb_name` (165–170).
- Klucze SGDB/IGDB/TGDB importowane z `D:\py\PyLinksWeb\config.json` (`art_sources.py:425–452`) i z zaszyfrowanego `klucze-grafik.emustart` (461–498). **Zależność od innego projektu na dysku.**
- Zdjęcia konsol z Wikimedia Commons z filtrem licencji (`consoles.py:32–34`).
- Metadane: RDB RetroArcha (`metadata.py:118–123`, msgpack `_Msgpack` 33, `parse_rdb` 91, cache 132). Pola `_KEEP` (87–88): name, rom_name, developer, publisher, genre, releaseyear, users, franchise, serial. `rdb_lookup` (170–182): `rom_name`, `name`, `name + " (Disc 1)"`, przybliżenie. **Bez dopasowania po CRC/MD5**, choć RDB je zawiera.
- Serial z RDB służy do nazw zapisów PS1/PS2 (`ingame.py:140–144`).
- Opisy: `fill_launchbox` (452), IGDB (198), Wikipedia (235), `fetch_online` (530), edycje ręczne `set_edits` (295).

## 7. Zapisy (pod przyszłe kopiowanie, poza 1.0)

| Emulator | Katalogi i klucze | Pliki | Kod |
|---|---|---|---|
| RetroArch | `savefile_directory` (`saves`), `savestate_directory` (`states`), nadpisywane przez `--appendconfig` | `<gra>.state`, `.state1..N`, `.state.auto`, SRAM `<gra>.srm` | `ingame.py:765, 796–800, 808–832, 1102–1108`; `emucatalog.py:88–89` |
| DuckStation | `settings.ini` (obok exe w trybie przenośnym, inaczej `Documents\DuckStation`), `[MemoryCards] Directory` (`memcards`), `[Folders] SaveStates` (`savestates`) | `<gra>_1.mcd` / `shared_card_1.mcd`, `<SERIAL>_*.sav` | `ingame.py:1141–1163, 1195–1230, 1275–1277` |
| PCSX2 | `inis\PCSX2.ini` (przenośny) lub `Documents\PCSX2\inis`, `[MemoryCards] Directory` (`memcards`), `[Folders] Savestates` (`sstates`) | `Mcd001.ps2` / `<gra>.ps2`, `<SERIAL> (*).*.p2s`, wersja w `PCSX2 Savestate Version.id` | `ingame.py:1286–1421`; `ps2states.py:3, 29, 34` |

Tożsamości do zachowania w nowym modelu: rodzina emulatora z nazwy exe (`emulators.py:99–106`), rdzeń (`savebundles.core_id`), `game_id(es, name)`, serial z RDB. Wniosek: 1.0 nie może zakładać, że tożsamość gry to nazwa pliku ani że ścieżka emulatora jest stała. Rodzina emulatora, rdzeń, katalog konfiguracji i serial muszą być trzymane osobno.

## 8. Podział serwer / klient w starym systemie

| Funkcja | Serwer | Komputer |
|---|---|---|
| Biblioteka ROM | opcjonalnie `/v1/games/<id>/file` (`remote.py:296–307`) | lokalne `rom_roots` albo kopia z serwera (`cache.copy_game` `cache.py:118`) |
| Skan | `scanner.py` | ten sam kod |
| Emulatory | magazyn, manifesty, archiwa, aktualizacja co dobę (`emustore.py`, `/v1/emulators`) | wykrywanie, instalacja, uruchamianie |
| BIOS | `bios_dir` + foldery `system`, `/v1/bios` | kopiowanie przed grą |
| Wymagane ustawienia | panel → `emupolicy` | nakładane przed grą |
| Profile i zapisy | NAS, `plock`, `savesync` (poza 1.0) | junction, kopie ustawień |
| Metadane | IGDB, SGDB, TGDB, LaunchBox, Wikipedia | RDB z lokalnego RetroArcha |
| Pady, hotkeys | – | wszystko lokalnie |

Dla nowej architektury: na konto trafia klucz wyboru (`emuchoice`), nie ścieżka; klient nie łączy się z GitHubem ani buildbotem, tylko z serwerem (`test_client_never_downloads_emulators_from_internet`); operacje Windows (token, junction, `SendInput`, DLL padów) w warstwie platformowej klienta, bez logiki w QML.

## 9. Co przenieść

**Dane i koncepcje:** tabela systemów (do uporządkowania); `STANDALONE` z regexami i `keep` (każdy wpis do weryfikacji); `CORES`, `CORE_PLATS`; `EMU_ARGS` i placeholdery; `HIDE_GROUPS`, `disc_of`, `_merge_discs`; manifest i archiwum wersji emulatora z SHA-256 u klienta (`emustore.py:5–15`, `installer.py:230–352`); klucz wyboru bez ścieżek (`emuchoice.py:9–13`).

**Testy do odtworzenia w Catch2** (`emustart/tests/`):

| Plik | Przypadki |
|---|---|
| `test_emulators.py` | `test_server_store_builds_versions_with_manifest` (87), `test_client_installs_missing_and_updates_keeping_user_files` (104), `test_client_never_downloads_emulators_from_internet` (150), `test_archive_download_resumes_and_needs_key` (158), `test_two_jobs_at_once_do_not_collide` (181), `test_required_settings_from_server_applied_before_game` (196), `test_all_retroarch_cores_on_server_and_alternatives_on_pc` (242), `test_retroarch_default_pad_and_auto_index` (276), `test_first_run_without_wizard_with_bios` (342), `test_server_lists_bios_folder` (379), hotkeys (395–579); fikstura `emu_server` |
| `test_multidisc.py` | 23, 34, 95, 118 |
| `test_emuchoice.py` | 42, 71, 94 |
| `test_emuprofiles.py` | 23, 42 (tylko Xenia Edge) |
| `test_settings_emulators.py`, `test_ingame.py` | zakres niezweryfikowany |

Fikstury: fałszywe archiwum emulatora (manifest + ZIP), minimalny `.info` z `firmwareN_path` i `database`, ROM-y z tagami (Disc, Beta, Demo).

## 10. Do usunięcia, kompatybilność, przestarzałe

**Kompatybilność wsteczna:** `config.py:79–90` (`LEGACY`), `profiles.py:772–808`, `savemigrate.py`, `ps2states.py` + `emustore.py:267–278` (wstrzymanie PCSX2 przez ArmSX2/Android), `_v1_ok` w `remote.py`, `installer.py:355–366` (`assign`).

**Przestarzałe i ryzykowne:**
- ścieżki spoza projektu: `arcade.py:51` (`D:\emu\dat\Support Files`), `art_sources.py:425` (`D:\py\PyLinksWeb\config.json`);
- duplikaty tabel (`x360`/`xbox360`, `tg16`/`pcengine`, layouty padów w Pythonie i TS);
- `emuprofiles.py:19` (`xenia_edge`) nie pasuje do `xenia` w `emucatalog.py:75`, więc `/v1/emuprofiles` jest praktycznie martwe;
- kruche źródła: Citron (`emucatalog.py:58`), Eden przez HTML (316–325);
- `ra_ports` zależne od RetroArcha 1.22;
- `ZIP_NATIVE` zawiera `fceux`, `mesen`, `project64`, których nie ma w `STANDALONE` (niezweryfikowane).

**Zależności utrudniające odcięcie funkcji spoza 1.0:**
- RetroAchievements (`ingame.py:673–680, 1090–1100, 1250–1260, 1387–1399`; `profiles.py:1418–1449`), klucze RA trafiają do `retroarch.cfg` przy każdej sesji;
- LaunchBox (`metadata.py:452–484`, cykl importów `art_sources ↔ launchbox`);
- Wikipedia (`metadata.py:235–263, 520–529`, `sysinfo.py`);
- demoscena (`amigawhddemos`, `systems.py:81`, `scanner.py:30`);
- MIDI (`dosmidi.py:232, 306`);
- serie IGDB;
- arcade (`scanner.py:256–257`, `arcade.py:21, 95–111`).

## 11. Ryzyka

**Prawne:**
- BIOS-y i Kickstarty Amigi są chronione prawem autorskim, a stary system rozsyła je przez `/v1/bios`. Rekomendacja: 1.0 nie dystrybuuje BIOS-ów, korzysta tylko z plików użytkownika.
- ROM-y bez kontroli legalności.
- Mirrorowanie binariów emulatorów (licencje GPL i inne, regulaminy np. Citron/Forgejo) wymaga przeglądu.
- Miniatury libretro i Wikimedia: licencje zależne od źródła. Klucze SGDB/IGDB/TGDB z innego projektu nie przenosić bez zgody.

**Techniczne:** brak weryfikacji źródeł emulatorów; `7zr.exe` bez sumy; nightly rdzeni bez odtwarzalnej wersji; brak sum BIOS-ów; cache skanu w pamięci procesu; parsowanie HTML; zależność od wersji RetroArcha; skan bez przyrostowości; `SetForegroundWindow` może być blokowane; `_extract` bez kontroli miejsca (`launcher.py:321–333`).

**Bezpieczeństwo:**
- `/v1/bios` i `/v1/emulators` (w tym `/archive`) nie sprawdzają `_games_ok` (`remote.py:319–322, 1269–1272`), tylko `authorized` (277). Do potwierdzenia, czy to zamierzone.
- `/v1/bios?dir=` (981–991) wylicza pliki pod folderami `system` do 4 poziomów.
- `tls.py:216–222`: `CERT_NONE`, zaufanie tylko przez przypięty odcisk (zamierzone).
- `api.system_set` przyjmuje dowolne `exe`/`args` z lokalnego UI.
- `emupolicy` pozwala panelowi wpisać dowolny klucz do konfiguracji emulatora.
- Junction w profilu: TOCTOU niezbadane.
- Przewidywalne nazwy plików tymczasowych (`arcade.py:108, 158`).
- `_binaries` bierze każdy `*.exe` z `emu_root`.

## 12. Pytania do użytkownika

1. Które systemy w 1.0 (wszystkie ok. 73 czy podgrupa)?
2. Które emulatory (19 samodzielnych czy tylko RetroArch z rdzeniami; forki o niestabilnych źródłach)?
3. ROM-y lokalnie, na serwerze z pobieraniem, czy oba?
4. Czy BIOS-y (i Kickstarty) mogą być przesyłane przez sieć?
5. Czy tożsamością gry ma być suma (DAT No-Intro/Redump, CRC z RDB) zamiast nazwy pliku?
6. Czy serwer weryfikuje emulatory (`digest` z GitHuba, podpisy)?
7. Czy zachować `CORES` jako domyślne rdzenie?
8. Czy zachować przekierowanie katalogów zapisów przez junction?
9. Które źródła metadanych retro (RDB, IGDB, SGDB, TGDB) i z jakimi kluczami?
10. Czy arcade (MAME/FBNeo) jest w 1.0?
11. Czy BIOS-y i emulatory mają być dostępne dla każdego zalogowanego urządzenia (brak `_games_ok`)?
12. Czy klient ogranicza uruchamiane pliki do `emu_root` i emulatorów z serwera?
