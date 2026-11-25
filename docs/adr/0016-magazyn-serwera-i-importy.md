# ADR 0016: biblioteka serwera na jego dyskach: przejęcie archiwum GogGui na miejscu, ROM-y indeksowane na miejscu

**Status:** przyjęta (PODSUMOWANIE część 7 pkt 1, części 8 i 9, 2026-11-25). Zastępuje wersję „źródła importu i kopia do własnego magazynu” (część 3 pkt 3 w tym zakresie nieaktualna). Układ magazynu GOG i kolejność kroków przejęcia: **decyzja architekta.**

## Kontekst
`<udział sieciowy>\GOG\` na komputerze użytkownika to udostępniony katalog serwera `<rom_root>\gog` (dysk lokalny serwera, udział `<rom_root>`); serwer ma własny katalog `<server_data>` na tym samym woluminie (macierz dyskowa, część 9); `<udział sieciowy>\ROMS\` to katalog ROM-ów pod `<rom_root>\` (ścieżka ustawiana w panelu). Biblioteka serwera to jego lokalne katalogi. Archiwum GogGui ma układ (AUDYT-GOGGUI §3.1):
```
archive.json  chunks/ab/cd/<md5-skompresowanego>  manifests/depot|dep/ab/cd/<id>.json
products/<pid>/<build>.json|.meta.json  migrations/<pid>.json  exchange/…
```
Chunki to bloby zlib dokładnie jak z CDN GOG, adresowane MD5 skompresowanej postaci. SHA-256 w archiwum nie ma. Serwer ma przejąć archiwum bez kopiowania, przenieść je do swojego katalogu i dalej je aktualizować. ROM-y: indeksowane na miejscu, istniejące pliki niemodyfikowane, okresowo wykrywane nowe (tylko dodawanie).

## Decyzja

### Korzenie biblioteki
- `library_roots`: jeden korzeń `gog` (przed przejęciem `<rom_root>\gog`, po przejęciu `<server_data>\store\gog`) i dowolna liczba korzeni `roms` (np. pod `<rom_root>\`, czytane na miejscu). Ścieżki podaje administrator w panelu lokalnym (ADR 0019). Tylko dyski lokalne serwera (UNC odrzucane: biblioteka nie jest już źródłem z innego komputera, a UNC dokładałby ryzyko NTLM, T-55). Kanonizacja, poza `<server_data>` i katalogami systemowymi, bez zagnieżdżania korzeni (C-18). Dowiązania i reparse pointy wewnątrz korzeni nie są śledzone (T-57).
- `<server_data>` — katalog danych serwera (baza, `secrets.bin`, `tls/`, `store/`, `media/`, `quarantine/`, `tmp/`, `logs/`), poza udziałem `<rom_root>`. `store/gog/` to przeniesiony magazyn GOG; reszta `store/` to dane, które serwer sam wytwarza: EsIndex, EsManifest, chunki emulatorów, rdzeni, BIOS-ów, wydań klienta i małych plików rozpakowanych z SFC, grafiki.

### Lokalizacja chunka (`ChunkLocation`)
Serwer serwuje chunk po SHA-256 z jednej z trzech lokalizacji zapisanych w `chunks`:
- `store`: `<server_data>/store/chunks/<aa>/<bb>/<sha256>`;
- `gog_chunk`: `<gog_root>/chunks/<ab>/<cd>/<md5c>` przez `chunk_md5c` (`md5c`, `csize`, `size` → `sha256`); bajty wysyłane bez zmian (`comp = zlib`);
- `root_file`: zakres obiektu pliku (`file_objects`) (`loc_offset`, `size`, `comp = none`); ROM-y i extras GOG.

### GOG: przejęcie archiwum GogGui z przeniesieniem do magazynu serwera (`gog_adopt`)
**Miejsce (część 9 pkt 1):** archiwum jest **przenoszone** z udostępnianego `<rom_root>\gog` do katalogu serwera `<server_data>\store\gog` **jedną zmianą nazwy katalogu** (`MoveFileExW` bez `MOVEFILE_COPY_ALLOWED`). Oba katalogi są na tym samym woluminie (macierz), więc operacja jest atomowa na NTFS i trwa stały czas niezależnie od liczby plików. Po przeniesieniu udział `<rom_root>` nie zawiera już `gog` (u użytkownika znika `<udział sieciowy>\GOG\`), więc nikt nie zapisze do magazynu GOG przez udział.

**Ten sam wolumin albo odmowa:** przed przeniesieniem serwer porównuje wolumin źródła i celu: `GetVolumePathNameW` dla obu ścieżek oraz `GetFileInformationByHandleEx(FileIdInfo).VolumeSerialNumber` uchwytów katalogu źródłowego i katalogu nadrzędnego celu. Różne woluminy → 409 `conflict`, bez kopiowania. `MoveFileExW` bez `MOVEFILE_COPY_ALLOWED` i tak odmówi przeniesienia między woluminami (druga zapora).

**Układ: zostaje układ chunków po MD5, mapowanie SHA-256 jest w bazie.** Uzasadnienie:
- nazwa po MD5 skompresowanego to klucz, którym GOG adresuje chunk w manifeście i na CDN; serwer i tak potrzebuje mapy `md5c → sha256` do deduplikacji przy kolejnych buildach (ARCHITECTURE §6.4 krok 3), więc nazwy po SHA-256 nic nie dodają;
- zmiana nazw setek tysięcy plików wymagałaby własnego dziennika i niczego nie zmienia w serwowaniu; przeniesienie całego katalogu jedną operacją jest atomowe;
- chunk to blob zlib z CDN, więc serwowanie z tego pliku jest identyczne z serwowaniem z `store`.
- `chunks` i `chunk_md5c` nie przechowują ścieżek bezwzględnych (lokalizacja `gog_chunk` = `<gog_root>` + nazwa z `md5c`), więc przeniesienie zmienia tylko jedną wartość: `library_roots.path`.

**Kolejność kroków (rekomendacja: przeniesienie przed weryfikacją).** Przeniesienie jest tanie i atomowe, a wcześnie zamyka dostęp przez udział i stare ścieżki GogGui, więc długa weryfikacja działa już na danych, do których nikt inny nie pisze, i od razu pod ostateczną ścieżką. Dziennik przejęcia to `gog_adoption.phase` (zapis w bazie **przed** każdym krokiem, z `source_path` i `target_path`):
1. `checked`: `archive.json` = `goggui-depot-archive` v1 (inaczej `unsupported_format`); GogGui nie działa; cel (`<server_data>\store\gog`) nie istnieje, jego katalog nadrzędny istnieje albo jest tworzony; ten sam wolumin.
2. `marked`: zapis atomowy `archive.json` → `{"format":"es-server-gog-store","server_id":"…","version":1}` (kopia `archive.json.goggui`); GogGui odmawia otwarcia.
3. `moving` → `MoveFileExW(source, target, MOVEFILE_WRITE_THROUGH)`. Otwarte pliki w źródle (np. klient SMB, GogGui) → błąd współdzielenia, zadanie wraca do `marked` z komunikatem „zamknij programy korzystające z archiwum”.
4. `moved`: w jednej transakcji `library_roots.path = target_path`; serwer otwiera `<gog_root>/es-server.lock` na wyłączność (bez współdzielenia zapisu i usunięcia) na cały czas działania.
5. `cleaned`: dokończenie faz GogGui `committed`, `cleanup`, `cleanup_failed` według zamrożonej listy (tylko pliki bez odwołań z rekordów `complete`), usunięcie `*.tmp` i `*.gogpart`; `exchange/` pomijany.
6. `indexing` (wznawialne, `adopt_records`): dla każdego chunka z rekordów `complete`: MD5 skompresowanego = nazwa → inflate z limitem → MD5 po dekompresji → SHA-256 → `chunks` (`gog_chunk`) i `chunk_md5c`; żaden chunk nie jest uznany po samym rozmiarze; zły albo brakujący → rekord `incomplete` → `gog_ingest` pobiera go z CDN na to samo miejsce (`tmp` + `fsync` + `rename`). Extras jako `file_objects` i `root_file_paths`.
7. `done`: EsManifest i EsIndex do `store/`, commit wersji `current`, `adopted_at`.

**Odporność na awarię (przy starcie serwera, według `phase`):**
- `checked`/`marked`: powtórzenie kroku (zapis znacznika jest idempotentny);
- `moving`: źródło istnieje i cel nie → przeniesienie nie nastąpiło, ponowienie kroku 3; cel istnieje i źródło nie → przeniesienie się udało, przejście do kroku 4; oba istnieją albo żadne → stan niejednoznaczny, zadanie `failed` i decyzja administratora w panelu (serwer niczego nie usuwa);
- `moved` i dalej: wznowienie od punktu kontrolnego; dane są w jednej kopii pod ostateczną ścieżką.

Po przejęciu serwer jest **jedynym piszącym** w `<gog_root>`: nowe chunki (nazwa po `md5c`; plik o tej nazwie z inną treścią → odrzucenie i alarm, nigdy nadpisanie), manifesty GOG do `manifests/`, extras, a GC usuwa dane zastąpione aktualizacją (zamrożona lista w `gc_runs`). Okresowa pełna weryfikacja `gog_verify` (`gog.verify_interval`, domyślnie 90 dni). Powrót do GogGui nie jest obsługiwany.

**Małe pliki z SFC:** rozpakowywane do `store/chunks` jako osobne chunki zlib (ADR 0003). To jedyne dane GOG poza `store/gog`; są małe i zastępują dostęp do środka kontenera.

### ROM-y: indeksowanie na miejscu (`rom_index`)
- Okresowo (`scan_interval_h` korzenia, domyślnie 24 h) i na żądanie z panelu.
- **Tylko dodawanie:** nowy plik → jeden odczyt: CRC32, SHA-1, SHA-256 pliku, SHA-256 chunków 1 MiB (`root_file`, zakresy pliku), tożsamość gry (ADR 0005), nowa gra albo nowa płyta istniejącej gry, nowa wersja pakietu `rom:<game_id>`.
- Znany plik o tym samym `(size, mtime_ns)` → pominięty (tylko `stat`).
- **Pliki zmienione poza serwerem:** inny `size` albo `mtime_ns` → `changed`, ponowne hashowanie, nowa wersja pakietu, wpis w `audit_log` i informacja w panelu. Zmiana treści bez zmiany `mtime_ns` jest wykrywana przy serwowaniu (niżej) i przez klienta (SHA-256 chunka).
- **Brak pliku:** `missing`; gra zostaje w bibliotece, serwowanie jej chunków zwraca 404, alarm w panelu. Serwer nigdy nie usuwa ani nie zmienia plików w korzeniach ROM-ów.
- **Serwowanie:** chunk `root_file` czytany z pliku pod offsetem. Przed wysłaniem serwer sprawdza `size`/`mtime_ns` pliku (cache 5 s) i SHA-256 zakresu (≤ 1 MiB, strumieniowo); niezgodność → 404, plik → `changed`, zadanie `rom_index`.

### Limity miejsca (T-85)
Progi wolnego miejsca dla woluminu z `<server_data>` (magazyn GOG); poniżej progu `gog_ingest` i przejęcie są wstrzymywane (`insufficient_space`).

## Konsekwencje
- Brak kopii: biblioteka nie zajmuje drugi raz miejsca. Przejęcie wymaga, żeby `<rom_root>\gog` i `<server_data>` były na jednym woluminie; po zmianie dysków serwer odmówi przeniesienia zamiast kopiować.
- Po przejęciu magazyn GOG nie jest w udziale `<rom_root>`, więc ryzyko zapisu przez udział znika (część 9); `<server_data>` nie powinien być udostępniany.
- Weryfikacja SHA-256 zakresu przy każdym serwowaniu ROM-u kosztuje CPU (~ 1 rdzeń na kilka GB/s), mieści się w budżecie 110 MB/s na klienta.
- Znikają: kopiowanie do magazynu, `rom_import`, `import_sources`, `rom_import_files`, `goggui_import`.

## Historia zmian
- 2026-11-25: pierwsza wersja (źródła importu, kopia do magazynu).
- 2026-11-25 (rewizja, części 7–8): biblioteka na lokalnych dyskach serwera; przejęcie archiwum GogGui na miejscu z blokadą drugiego piszącego; ROM-y indeksowane na miejscu, tylko dodawanie, serwowanie zakresów plików; lokalizacje chunków.
- 2026-11-25 (rewizja, część 9): archiwum przenoszone jedną zmianą nazwy do `<server_data>\store\gog`, tylko w obrębie woluminu; dziennik faz przejęcia z przeniesieniem przed weryfikacją; katalog danych serwera `<server_data>`.
