# ADR 0005: tożsamość gry retro

**Status:** przyjęta (E5, 2026-11-25). Zrewidowana 2026-11-25.

## Kontekst
Stary system identyfikuje grę po nazwie (`savesync.game_id(es, name)`, `emuchoice.py:85, 113`). Zmiana nazwy zrywa powiązania (`scanner.py:288–294`), a RDB nie jest dopasowywany po CRC (`metadata.py:170–182`). W nowym modelu ROM-y są kopiowane do magazynu serwera przez import (ADR 0016), więc serwer czyta każdy plik w całości dokładnie raz.

## Decyzja
- `variant_id` (wersja: region, rewizja, tłumaczenie) i `game_id` (grupa wariantów, ADR 0021) to stałe identyfikatory nadane przy pierwszym zindeksowaniu. Nie zależą od ścieżki, nazwy pliku ani korzenia biblioteki. Tożsamości w `rom_identity` wskazują **wariant**; gra wynika z grupowania.
- **Tożsamości** w `rom_identity` są wyszukiwane w kolejności: `dat_sha1` → `dat_crc32_size` → `arcade_set` (system + nazwa zestawu) → `disc_serial` → `file_sha256` → `name` (znormalizowana, ostatnia deska ratunku).
- **Sumy liczone przy indeksowaniu na miejscu, w jednym odczycie:** CRC32, SHA-1 i SHA-256 pliku plus SHA-256 chunków 1 MiB (zakresy pliku, bez kopii, ADR 0016);
  - dla ZIP: dodatkowo CRC wpisów z katalogu centralnego (bez dekompresji);
  - dla 7z: wpisy przez `es-extract` (ADR 0004);
  - dla CHD: SHA-1 z nagłówka.
- **Indeksowanie przyrostowe, tylko dodawanie:** klucz `(root_id, rel_path, size, mtime_ns)` w `root_file_paths`/`file_objects`; zmiana `size`/`mtime_ns` → ponowne hashowanie (`changed`); brak pliku → `missing`, gra zostaje.
- **Zmiana nazwy w korzeniu:** ten sam `sha256` pod nową ścieżką → ta sama gra, bez nowej wersji pakietu.
- **Wiele płyt:** jeden wariant (koncepcja `disc_of`, `_merge_discs`, `scanner.py:33–93`).
- **Hardlinki:** obiekt pliku po `(VolumeSerialNumber, FileId)`, hashowany raz niezależnie od liczby ścieżek (ADR 0021).
- Ponowne dopasowanie po wgraniu DAT (`dat_load`) działa na sumach w `rom_files`, bez ponownego czytania plików.

## Konsekwencje
- Pierwsze indeksowanie dużych płyt jest kosztowne (pełny odczyt, bez zapisu). Gra jest widoczna po zindeksowaniu pierwszej płyty z tożsamością `name` i podnoszona do silniejszej po zakończeniu.
- Stabilny `game_id` pozwoli później powiązać zapisy między urządzeniami.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): sumy liczone przy imporcie do magazynu zamiast skanu korzeni ROM-ów (ADR 0016); klucz przyrostowy ze źródłem importu.
- 2026-11-25 (rewizja, części 7–8): indeksowanie na miejscu zamiast importu z kopią; tylko dodawanie.
- 2026-11-25 (rewizja): tożsamość wariantu zamiast gry; hardlinki (ADR 0021).
