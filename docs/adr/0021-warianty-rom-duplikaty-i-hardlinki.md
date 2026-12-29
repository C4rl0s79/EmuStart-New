# ADR 0021: warianty ROM-ów, duplikaty i hardlinki

**Status:** przyjęta (informacje od użytkownika, 2026-11-25). Potwierdzone przez użytkownika 2026-11-25:
- pakiet per wariant (`rom:<variant_id>`);
- ta sama zawartość w dwóch systemach (np. MAME i FBNeo) to dwie osobne gry dzielące zawartość;
- domyślna kolejność regionów USA, World, Europe, Japan (decyzja użytkownika 2026-12-24, wcześniej Europe, World, USA, Japan); tłumaczenia fanowskie domyślne tylko przy `prefer_translation`.

## Kontekst
- Plików ROM jest znacznie więcej niż gier: gra istnieje w kilku wersjach (regiony, rewizje) i z fanowskimi tłumaczeniami (`[T-En]`). W bibliotece to **jeden wpis gry**, a użytkownik wybiera wersję.
- W `<rom_root>` część plików powtarza się w różnych podkatalogach jako **hardlinki NTFS** (jeden plik, wiele ścieżek), np. ten sam zestaw arcade w folderze MAME i FBNeo albo w kolekcji.
- Stary EmuStart (koncepcje, które przenosimy; kod przeczytany w miejscach wskazanych przez graf):
  - `scanner.py:228–253` (`scan_system`): system skanowany z kilku folderów; ta sama gra = ta sama ścieżka względna (bez rozróżniania wielkości liter), **wygrywa pierwszy folder** (`seen`, linie 248–252);
  - `translations.py:85–131` (`is_pool`, `pool_trans`): kolekcje tłumaczeń, w których ścieżka jest liczona od folderu nadrzędnego, bo tłumaczenie ma często tę samą nazwę pliku co oryginał;
  - `translations.py:49–50, 57, 143–160` (`_T_TAG`, `_T_LABEL`, `base_title`, `mark`): tag `[T-…]` w nazwie, tytuł bazowy, tłumaczenie z oryginałem w bibliotece **chowa się pod oryginałem** (`HIDDEN`);
  - `library.py:284–304` (`HIDE_GROUPS`: beta, demo, pirate, unl, program): warianty ukrywane domyślnie;
  - hardlinków stary skaner jawnie nie rozpoznaje (pole `HardLinks` występuje tylko w wirtualnym systemie plików `vfs.py:83`); duplikaty obsługuje pośrednio, przez deduplikację po ścieżce w systemie i osobne wpisy w osobnych systemach.
- Co zmieniamy i dlaczego: tożsamość zawartości po **FileId** (raz hashowany plik) i **SHA-256** (te same bajty pod różnymi ścieżkami i w różnych plikach), a nie po ścieżce względnej, bo ścieżka nie mówi, czy to ta sama zawartość, i rozjeżdża się przy zmianie nazwy; warianty jako dane (region, rewizja, tagi) zamiast flagi „ukryte”; wybór wariantu per konto.

## Decyzja

### Trzy poziomy: ścieżka → obiekt pliku → zawartość
- **Obiekt pliku** (`file_objects`) = jeden plik NTFS: klucz `(VolumeSerialNumber, FileId)` z `GetFileInformationByHandleEx(FileIdInfo)` (128-bitowy FileId). Hardlinki to jeden obiekt.
- **Ścieżka** (`root_file_paths`) = nazwa w korzeniu biblioteki wskazująca obiekt. Obiekt może mieć wiele ścieżek, w jednym albo wielu korzeniach.
- **Zawartość** = `sha256` obiektu; chunki 1 MiB liczone raz na obiekt (lokalizacja `root_file`). Dwa różne obiekty (zwykłe kopie) o tym samym `sha256` dzielą chunki: serwer serwuje z jednego z nich.
- **Indeksowanie:** dla każdej ścieżki otwarcie uchwytu z `FILE_FLAG_OPEN_REPARSE_POINT` (dowiązania symboliczne i junction są pomijane, T-57) → `FileIdInfo` + `FILE_BASIC_INFO`/`FILE_STANDARD_INFO` (`size`, `mtime`, `NumberOfLinks`). Znany obiekt o tym samym `size`/`mtime_ns` → tylko dopisanie ścieżki, bez czytania danych. Nowy albo zmieniony obiekt → jeden odczyt: CRC32, SHA-1, SHA-256, chunki. Zmiana nazwy albo przeniesienie pliku w obrębie woluminu zachowuje FileId, więc nie wymaga ponownego hashowania.
- **Wykrywanie zmian:** inne `size`/`mtime_ns` przy tym samym FileId → `changed` i ponowne hashowanie; ścieżka wskazuje inny FileId → stara ścieżka znika, nowa jest dopisywana; brak ścieżki → `missing` dla ścieżki, obiekt bez ścieżek → `missing`.

### Warianty i gry
- **Wariant** (`rom_variants`) = jedna wersja gry do uruchomienia: zbiór plików (płyty, `.cue`/`.bin`, `.m3u`) z regionami, językami, rewizją, tagami (`RomVariantTag`), tłumaczeniem (`lang`, autor, wersja) i serialem. Tożsamość wariantu = sumy plików (ADR 0005: `dat_sha1` → `dat_crc32_size` → … → `file_sha256`).
- **Gra** = grupa wariantów w jednym systemie. Grupowanie, w kolejności:
  1. ręczna korekta administratora w panelu (`variant_overrides`, `/admin/variants/{id}/move`) – zawsze wygrywa;
  2. DAT: wspólny `cloneof` / rodzic (No-Intro parent/clone, MAME/FBNeo `cloneof`);
  3. reguła nazwy: ten sam system i ten sam tytuł bazowy po zdjęciu nawiasów z regionem, rewizją, językami i tagiem `[T-…]` (koncepcja `base_title`);
  4. kolekcja tłumaczeń (koncepcja `is_pool`): plik z kolekcji `… [T-En]` trafia do gry o tym samym tytule bazowym jako wariant `translation`.
- **Ta sama zawartość w kilku miejscach – reguła:**
  - **ten sam system** (np. ten sam plik w dwóch podkatalogach systemu albo w kolekcji): **jeden wariant jednej gry**; dodatkowe ścieżki to aliasy (odpowiednik „wygrywa pierwszy folder” ze `scanner.py:248–252`, ale po zawartości, nie po nazwie);
  - **różne systemy** (np. zestaw w folderze MAME i FBNeo): **osobne gry w osobnych systemach**, każda z własnym wariantem i własnym pakietem `rom:`, dzielące tę samą zawartość (te same chunki i `sha256`); system wersji decyduje o emulatorze, BIOS-ach i zapisach. Wyjątek od 8-76: MAME i FBNeo stoją na liście jako jedna gra;
  - różne pliki o tej samej treści (kopie, nie hardlinki): to samo co wyżej, deduplikacja po `sha256`.
- **Domyślny wariant (per konto):** spośród wariantów nieukrytych (bez tagów beta, demo, pirate, unlicensed, program, bad_dump – koncepcja `HIDE_GROUPS`): pierwszy region z `rom_regions` konta (domyślnie `USA`/`World`/`Europe`/`Japan`), potem wariant zweryfikowany w DAT, potem najnowsza rewizja; tłumaczenie fanowskie na pierwszy język z `rom_languages` wygrywa tylko przy `prefer_translation = true`; inaczej tłumaczenia są widoczne, ale nie domyślne (koncepcja „chowa się pod oryginałem”). Zmiana wersji domyślnej na serwerze nie rusza zainstalowanej gry: klient zostaje przy swojej wersji, dopóki konto nie wybierze innej (6b-13).
- **Wybór per konto:** `PUT /me/games/{id}/variant` (`user_variant_choice`), preferencje `PUT /me/preferences`. `GET /games/{id}/runtime?variant=` pozwala zainstalować inny wariant bez zmiany wyboru.

### Pakiet per wariant (wybrany wariant) – uzasadnienie
Rozważone: (a) **pakiet `rom:<variant_id>` per wariant**, (b) jeden pakiet `rom:<game_id>` z jednostkami per wariant i wyborem w `select_units`.
Wybrane (a):
- **instalacja:** każdy wariant to inne pliki; klient instaluje tylko wybrany, może mieć dwa naraz (np. oryginał i tłumaczenie) w osobnych katalogach `<root>/roms/<system>/<game_id>/<variant_id>/`;
- **aktualizacja:** wariant zmienia się niezależnie (nowa rewizja tłumaczenia = nowa wersja jednego pakietu), a `/updates/check` i diff działają bez zmian;
- **zapisy i stany:** zapisy w grze i stany emulatora zależą od wariantu (inne bajty ROM-u, inny serial); katalog zapisów `<root>/saves/gracz_<serwer>_<id>/<rodzina>/<rdzeń|_>/<save_key>/` (ADR 0022), a `save_locations` ma `variant_id` i `serial`. Przyszłe kopiowanie stanów dopasowuje po `(rodzina, rdzeń, sha256 wariantu albo serial)`, nigdy po samej grze;
- **korekta grupowania** zmienia tylko `game_id` wariantu; `variant_id` i pakiet zostają, więc instalacje i zapisy u klientów przeżywają przeniesienie wariantu do innej gry.
Wariant (b) zmusiłby `select_units` do znania wyboru wariantu i mieszałby zapisy różnych wersji w jednym pakiecie.

### Deduplikacja u klienta
- Przed pobraniem pliku klient sprawdza w `ManifestStore`, czy plik o tym samym `sha256` jest już zainstalowany (inny wariant, inny system). Jeśli tak, tworzy **hardlink** (`CreateHardLinkW`; wszystko leży w `<root>`, więc ten sam wolumin), a na FAT/exFAT albo przy błędzie kopiuje lokalnie. Tej samej zawartości nie pobiera dwa razy.
- Pliki ROM-ów u klienta mają atrybut tylko do odczytu; aktualizacja podmienia ścieżkę (`MoveFileExW`), więc drugi link zachowuje starą treść; odinstalowanie usuwa tylko swoją ścieżkę.

### Budżety (cel projektowy)
| Wielkość | Dziś | Cel |
|---|---|---|
| gry (wpisy biblioteki) | ok. 51 tys. | 100 tys. |
| warianty ROM-ów | nieznane | 400 tys. |
| obiekty plików (po FileId) | nieznane | 500 tys. |
| ścieżki (z hardlinkami i aliasami) | nieznane | 1 mln |
- ponowny skan 1 mln ścieżek bez zmian ≤ 60 s na lokalnej macierzy (tylko otwarcie uchwytu i metadane, bez czytania danych);
- pierwsze hashowanie ≥ 100 MB/s, każdy obiekt czytany raz niezależnie od liczby ścieżek;
- indeks: `root_file_paths` ≤ 1 mln wierszy, `file_objects` ≤ 500 tys.; chunki ROM-ów nie są wierszami tabeli `chunks`: położenie (plik, offset) wynika z manifestu wersji pakietu i `rom_files`, więc baza nie rośnie z wolumenem danych.

### Sumy na żądanie (2026-12-22, 6b-10b)
Kolekcja ma kilka TB, więc policzenie sum wszystkich plików trwałoby dni. Pakiet `rom:<variant_id>` powstaje przy pierwszym `GET /packages/rom:<id>/index`: serwer odpowiada `202` z postępem w bajtach, czyta pliki tej wersji raz i publikuje pakiet. Po skanie sam odświeża tylko istniejące pakiety, których pliki się zmieniły. CRC32 i SHA-1 (DAT) nie są tu liczone. Numer usuniętego wariantu nie jest używany ponownie.

## Konsekwencje
- Biblioteka pokazuje jedną pozycję na grę; liczba pakietów `rom:` = liczba wariantów.
- Ten sam zestaw arcade w MAME i FBNeo to dwie gry w dwóch systemach (zgodnie ze starym zachowaniem), ale bez podwójnego hashowania na serwerze i bez podwójnego pobierania u klienta.
- Hardlink może wskazywać plik spoza korzeni na tym samym woluminie; ocena i środki: THREAT-MODEL, status rewizji (część 9 i warianty).

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-12-28 (8-75): wydania pod różnymi tytułami łączy lista `releases.json` razem z bazą LaunchBox. (8-76, decyzja użytkownika) Ten sam zestaw główny w MAME i FBNeo to odtąd jeden kafelek, a nie dwie gry: domyślna jest wersja z FBNeo, wersję z MAME się wybiera. Każda wersja zachowuje własny pakiet, emulator, BIOS-y i zapisy. Ręczna korekta dotyczy całego wydania (`release_fix`) i robi się ją na stronie gry w kliencie, nie w panelu.
