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
5. `cleaned`: usunięcie `*.tmp` i `*.gogpart`; `exchange/` pomijany. Chunki z niedokończonych list GogGui (`committed`, `cleanup`, `cleanup_failed`) zostają jako sieroty do sprzątania razem z innymi nieużywanymi chunkami (5b-4), gdy serwer zna już wszystkie używane chunki (rewizja 2026-12-10).
6. `indexing`: rekordy archiwum → `adopt_records` (`pending`, `incomplete`, `skipped` dla gier nieposiadanych); `gog_check` w kolejce dla każdej posiadanej gry. Indeks chunków powstaje w zwykłym `gog_ingest` najnowszego buildu: chunk najpierw z pliku w magazynie z pełną weryfikacją (MD5 skompresowanego = nazwa → inflate z limitem → MD5 po dekompresji → SHA-256, nigdy po samym rozmiarze), brakujący, zły albo zmieniony w nowszym buildzie z CDN na to samo miejsce. Archiwalne buildy nie są publikowane osobno. Wymaga połączonego konta GOG i listy gier. Extras zostają na udziale jako osobny korzeń (5b-5) (rewizja 2026-12-10).
7. `done`: `adopted_at`; od tej chwili `gog_ingest` może ruszyć (wcześniej czeka, żeby nie pobierać z CDN gier, które są już w archiwum). EsManifest, EsIndex i wersja `current` powstają w `gog_ingest`.

**Odporność na awarię (przy starcie serwera, według `phase`):**
- `checked`/`marked`: powtórzenie kroku (zapis znacznika jest idempotentny);
- `moving`: źródło istnieje i cel nie → przeniesienie nie nastąpiło, ponowienie kroku 3; cel istnieje i źródło nie → przeniesienie się udało, przejście do kroku 4; oba istnieją albo żadne → stan niejednoznaczny, zadanie `failed` i decyzja administratora w panelu (serwer niczego nie usuwa);
- `moved` i dalej: wznowienie od punktu kontrolnego; dane są w jednej kopii pod ostateczną ścieżką.

Po przejęciu serwer jest **jedynym piszącym** w `<gog_root>`: nowe chunki (nazwa po `md5c`; plik o tej nazwie z inną treścią → odrzucenie i alarm, nigdy nadpisanie), manifesty GOG do `manifests/`, extras, a GC usuwa dane zastąpione aktualizacją (zamrożona lista w `gc_runs`). Weryfikacja archiwum w tle według sekcji „Weryfikacja archiwum GOG w tle” niżej (zastępuje okresową pełną weryfikację co 90 dni). Powrót do GogGui nie jest obsługiwany.

**Małe pliki z SFC:** według sekcji „Kontener małych plików (SFC)” niżej (rewizja 2026-11-30; zastępuje rozpakowywanie do `store/chunks`).

### Weryfikacja archiwum GOG w tle (`gog_verify`, rewizja 2026-11-30)

**Kontekst liczbowy (użytkownik):** archiwum około 3,2 TB, około 1500 plików na 2,5 GB, czyli około 2 mln plików
(średnio około 1,6 MB; po sprzątaniu mikrochunków SFC szacunkowo około 1,5 mln). Macierz dyskowa współdzielona z innymi programami serwera (niektóre potrafią
zająć cały dysk przeglądem biblioteki). Jednorazowa pełna weryfikacja w GogGui (z extras) trwała prawie 3 dni na tym
komputerze, czyli około 12 MB/s i 8 plików/s. Szacunek możliwości macierzy (do potwierdzenia pomiarem): kilka godzin
na pełny odczyt. Hipoteza (niesprawdzona): czas GogGui wynikał z pobierania extras z CDN, zapytań do API GOG,
Pythona i jednego odczytu naraz, a nie z dysku. Macierz ma osobną kopię zapasową (decyzja użytkownika).

**Źródło sum — manifest depotu GOG v2, nie sieć.** Każdy chunk w `depot.items[].chunks[]` i
`depot.smallFilesContainer.chunks[]` ma `compressedMd5`, `compressedSize`, `md5` (po dekompresji) i `size`
(GogGui `depot_archive.py:181–205`). Plik chunka w archiwum nazywa się swoim `compressedMd5`. Extras nie mają
manifestu: ich suma to MD5 pliku z GOG (ETag = MD5, potwierdzone w GogGui 1.6.0) zapisany przy przejęciu i pobraniu.
Weryfikacja nie łączy się z GOG; sprawdzanie aktualizacji to osobne zadanie.

**Trzy warstwy:**
1. **Przy wysyłce (zawsze, bez wstrzymywania).** Pełna kontrola czytanego chunka (MD5 skompresowanych bajtów,
   dekompresja z limitem, MD5 po dekompresji, SHA-256); wynik zapisywany zbiorczo w `chunks.verified_at`. Chunk
   uszkodzony nie trafia do klienta: odpowiedź „spróbuj ponownie”, chunk oznaczony, naprawa z CDN w kolejce.
2. **Przegląd metadanych (codziennie, w oknie nocnym).** Lista katalogów `chunks/<ab>/<cd>/` (rozmiar z samej listy,
   bez otwierania plików) porównana z bazą: brak pliku, rozmiar różny od `compressedSize`, katalog nieczytelny
   (np. `WinError 1392`). Szacunek: minuty.
3. **Weryfikacja treści (ciągła, w tle).** Chunk: MD5 surowych bajtów porównane z nazwą pliku, bez dekompresji
   (dekompresję i SHA-256 sprawdzono przy przejęciu albo pobraniu; plik adresowany treścią o niezmienionych bajtach
   nie może się zepsuć przy rozpakowaniu). Extras: MD5 całego pliku, odczyt ciągły. Kolejność: najpierw nigdy
   niesprawdzone, potem najstarsze `verified_at`; w paczce według ścieżki (bliskie odczyty na dysku). Paczki do
   około 100 ms pracy, zapis `verified_at` w jednej transakcji na paczkę (restart nic nie traci). Cel: pełny cykl
   co 30 dni (`gog.verify_cycle_days`).

**Dzielenie macierzy z innymi programami (bramka):**
- serwowanie klientom nigdy nie jest wstrzymywane; wstrzymywane są warstwy 2 i 3;
- przed każdą paczką: aktywne transfery EmuStart → czekaj;
- opóźnienie własnych odczytów względem wartości bazowej: rośnie → mniej równoległych odczytów aż do pauzy,
  spada → powolny wzrost (AIMD, 1–8 odczytów naraz; więcej niż jeden, bo macierz ma kilka dysków). Działa niezależnie od
  tego, kto obciąża macierz (inne programy serwera, kopia zapasowa);
- liczniki Windows dysku fizycznego (długość kolejki, czas bezczynności): duża kolejka od innych programów → bez startu
  paczki;
- wątek w trybie tła Windows (`THREAD_MODE_BACKGROUND_BEGIN`: niski priorytet I/O i pamięci, bez wypychania pamięci
  podręcznej plików serwowanych klientom);
- limity tempa i okno nocne w ustawieniach; okno nie wystarcza samo (inne programy też pracują w nocy), więc bramka
  opóźnienia działa zawsze.

**Defragmentacja:** bez własnej defragmentacji w locie. `FSCTL_MOVE_FILE` wymaga uprawnień administratora do woluminu
(serwer działa na koncie użytkownika), a ciężkie zapisy na macierz konkurowałyby z klientami i innymi programami. Rozmiary
chunków (pomiar 2026-11-30, MaSzyna): około połowa ≤ 4 KiB, ale około 13% ponad 2 MiB; w próbce 40 gier największe około 20 MiB, więc
fragmentacja dotyczy dużych chunków i extras. Warstwa 3 liczy fragmenty każdego otwieranego pliku (bez uprawnień
administratora) i panel pokazuje statystykę. Opcja (domyślnie wyłączona): przepisanie mocno pofragmentowanego
pliku (duży chunk albo extras) kopią i zmianą nazwy (serwer jest jedynym piszącym; nazwa = treść, więc zamiana
jest bezpieczna). Resztę robi systemowa „Optymalizacja dysków” Windows.

**Po wykryciu problemu:** chunk albo plik extras dostaje stan `corrupt` lub `missing` (kolumna stanu w migracji
schematu ścieżki 3c); gry, których dotyczy, mają w panelu „wymaga naprawy” i zostają w bibliotece; naprawa dociąga
z CDN GOG tylko brakujące dane; build niedostępny już w GOG → alarm w panelu (odtworzenie z kopii zapasowej).
Ręczne „sprawdź tę grę” w panelu.

### Kontener małych plików (SFC, rewizja 2026-11-30)

**Pomiar na archiwum (tylko odczyt, 2026-11-30):** manifest GOG v2 przechowuje mały plik dwa razy — jako osobny
chunk pliku i jako fragment kontenera `smallFilesContainer` (`sfcRef: {offset, size}` w pozycji pliku). GogGui
pobiera i trzyma oba. W losowej próbce 40 gier (405 manifestów, 429 GB, 222 tys. plików chunków) 27,9% plików
chunków to takie mikrochunki (do około 2 KB). W MaSzynie (73 910 plików) wycinek SFC był identyczny z chunkiem
pliku dla 28 249 z 28 249 plików z `sfcRef`. Pliki z `md5` lub `sha256` całego pliku to tylko 1,7% i 0,04%
(integralność opiera się na MD5 chunków).

**Decyzje (użytkownik, 2026-11-30):**
- **Pobieranie (5a):** dla plików z `sfcRef` serwer pobiera tylko chunk SFC, bez osobnych mikrochunków (około 28%
  mniej żądań do CDN niż w GogGui; mikro-żądania są ograniczone opóźnieniem sieci, nie przepustowością).
- **Serwowanie (5a):** mały plik ma w EsManifest własny chunk (`sha256` treści, `comp: none`); serwer wycina go
  z kontenera SFC rozpakowanego raz w pamięci (pamięć podręczna LRU z limitem; SFC ma typowo około 10 MB po
  rozpakowaniu) i weryfikuje SHA-256 wycinka przed wysłaniem. Lokalizacja `sfc_slice` (chunk SFC, offset, rozmiar)
  przychodzi nową wartością `ChunkLocation` i kolumną w migracji etapu 5a. Klient bez zmian. Bez rozpakowywania małych
  plików do `store/chunks`.
- **Sprzątanie archiwum po przejęciu (5b, domyślnie włączone):** mikrochunki, z których korzysta wyłącznie plik
  z `sfcRef`, są usuwane dopiero po sprawdzeniu, że wycinek SFC ma ten sam MD5 i rozmiar co rozpakowany chunk;
  chunk używany także przez plik bez `sfcRef` zostaje. Dziennik usunięć jak w GC (`gc_runs`, zamrożona lista),
  ustępuje klientom przez tę samą bramkę co weryfikacja. Dane nie przepadają (są w SFC); GogGui po przejęciu i tak
  nie wraca do archiwum. Szacunek: około 28% mniej plików do przeglądu, weryfikacji i kopii zapasowej.

**Limit chunka:** największy chunk GOG w próbce ma 20 969 016 B (814 chunków ponad 16 MiB), więc limit `size`
w `es-manifest-v1` i `openapi.yaml` to 32 MiB (`csize ≤ size + size/1000 + 64`).

**Sekrety w meta buildu:** `*.meta.json` buildu zawiera `clientSecret` GOG; serwer nie wysyła go klientom i nie
zapisuje w logach (GogGui: `strip_secrets`, etap 5a).

**Podział prac:** ścieżka 3c — mechanizm zadań w tle z bramką (opóźnienie, liczniki dysku, tryb tła, okna, paczki
z punktami kontrolnymi), wspólny dla `gog_verify`, `rom_index` i GC; pomiar na prawdziwej macierzy narzędziem tylko
do odczytu z listą dozwolonych operacji (odczyty/s i MB/s przy 1, 4 i 8 odczytach naraz) do ustawienia domyślnych
limitów. Etap 5a — pobieranie samego SFC, serwowanie `sfc_slice`, `strip_secrets`. Etap 5b — warstwy 1–3 dla archiwum
GOG, naprawa i sprzątanie mikrochunków SFC.

### ROM-y: indeksowanie na miejscu (`rom_index`)
- Okresowo (`scan_interval_h` korzenia, domyślnie 24 h) i na żądanie z panelu.
- **Tylko dodawanie:** nowy plik → jeden odczyt: CRC32, SHA-1, SHA-256 pliku, SHA-256 chunków 1 MiB (`root_file`, zakresy pliku), tożsamość gry (ADR 0005), nowa gra albo nowa płyta istniejącej gry, nowa wersja pakietu. Od 6b-10b skan czyta tylko listę plików, a sumy powstają przy pierwszym żądaniu pakietu `rom:<variant_id>` (ADR 0021).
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
- 2026-12-10 (rewizja, 5b-5, decyzje użytkownika): extras GOG nie są w magazynie depotów (tam nie ma folderów gier, chunki są wspólne i nazwane MD5), tylko w jednym folderze wybranym przez administratora w panelu (`PUT /admin/gog/extras-folder`), układ `<folder>/<slug>/<plik>` czytelny dla człowieka; bez wyboru faza extras jest pomijana; extras zawsze pobierane od nowa (plik GogGui o tej nazwie zastępowany), inne pliki w folderze nietknięte. Metadane gier (JSON-y i grafiki z folderów GogGui) w bazie/magazynie serwera, nie w folderze extras (5b-6).
- 2026-12-10 (rewizja, 5b-4a/5b-4b): weryfikacja w tle (`gog_verify`) to warstwy 2 i 3 bez warstwy 1 (klient sprawdza SHA-256 każdego chunka; decyzja użytkownika); sieroty (pliki chunków bez wiersza w bazie, np. starsze buildy GogGui) tylko liczone do decyzji po pomiarze; sprzątanie mikrochunków SFC w przeglądzie katalogów: mała sierota (do 64 KiB), której treść po rozpakowaniu ma SHA-256 wycinka `sfc_slice` w bazie, jest usuwana — kryterium SHA-256 zamiast MD5 i bez dziennika `gc_runs` (usuwany jest tylko plik bez wiersza, którego treść serwer ma w kontenerze).
- 2026-12-10 (rewizja, decyzje użytkownika w 5b-2/5b-3): cel przejęcia zawsze `<server_data>\store\gog`; odmowa także przy działającym `GOGManager.exe`; indeksowanie przez `gog_check` → `gog_ingest` najnowszego buildu z chunkami czytanymi z magazynu zamiast osobnego indeksu archiwalnych buildów; w `cleaned` tylko pliki tymczasowe, sieroty w 5b-4; przejmowany jest tylko `_depots`, foldery gier z extras zostają na udziale (5b-5).
- 2026-11-30 (rewizja): weryfikacja archiwum GOG w tle zamiast pełnej co 90 dni — sumy z manifestu depotu GOG v2 (chunk = `compressedMd5` w nazwie pliku), trzy warstwy (przy wysyłce, metadane, treść), bramka dzielenia macierzy z innymi programami serwera, bez własnej defragmentacji; kontener małych plików SFC (pobieranie samego SFC, wycinki `sfc_slice`, sprzątanie mikrochunków po przejęciu), limit chunka 32 MiB.

> **Zmiana 2026-12-21 (5d-5):** przejmowanie archiwum GogGui usunięte decyzją użytkownika — biblioteka GOG zaczyna od zera, magazyn GOG zakłada serwer przy pierwszym POBIERZ (migracja 0017). Opis przejęcia niżej zostaje jako zapis dawnej decyzji.
