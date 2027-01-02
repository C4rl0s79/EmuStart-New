# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/pl/1.1.0/). Każda zmiana kodu zaczyna się od planu w sekcji
`[Nieopublikowane]` (co się zmienia i czego zmiana NIE dotyka).

## [Nieopublikowane]

### Plan: A4-14 — filtrowanie kategorii i gatunków MAME z `catver.ini` i `mature.ini` (serwer i klient)

- **`libs/api` + `docs/api/openapi.yaml`:** rozszerzenie `GameFlag` o `mature`, `casino`, `mahjong`, `quiz`, `non_arcade` (oraz `kMaxGameFlags = 24`).
- **`server/emu` (`arcade_categories.{hpp,cpp}`, `rom_indexer.{hpp,cpp}`):** parser `catver.ini` i `mature.ini` z folderu `catalog` (`data_dir/catalog` lub obok `es-server.exe`), przypisywanie flag `GameFlag` w `update_hide_flags` na podstawie `arcade_set` oraz uzupełnianie pustych gatunków w `game_meta.genres_json` (bez nadpisywania istniejących z IGDB/LaunchBox).
- **`server/main` (`server.cpp`):** wczytywanie `catver.ini` / `mature.ini` w `rom_index` i wykrywanie zmiany plików w `catalog` (zapis sygnatury w `settings`), żeby po wrzuceniu nowego pliku na serwer flagi przeliczyły się automatycznie.
- **`client/ui` (`SettingsScreen.qml`, `tests/qml/tst_settings.qml`):** dodanie nowych kategorii (`Treści dla dorosłych (18+)`, `Automaty hazardowe i kasyno`, `Mahjong`, `Quizy i teleturnieje`, `Sprzęt, komputery i nie-automaty (MAME)`) do okna „Ukryte rodzaje gier” (`account.hide`) na PC i Androidzie.
- **Nie dotyka:** pobierania z `progettosnaps.net`, logiki zapisów, emulatorów ani `SecretVault`.

### Plan: A4-13 — pobieranie APK ze strony serwera, automatyczna aktualizacja APK i automatyczne przekazanie `SecretVault` między urządzeniami

- **Manifest i sprawdzanie wydań (`libs/manifest`, `server/infra`, `server/emu`):**
  - `manifest::read_client_release` / `parse_client_release` obsługują platformę `android` (rozszerzenie `.apk`) obok `windows` (`.zip`), odrzucając niezgodną platformę.
  - `infra::find_client_release` przyjmuje platformę `"android"` obok `"windows"`.
  - `emu::check_client_release` po pobraniu wydania `windows.json` sprawdza także `android.json` + `^EmuStart-[0-9.]+-android\.apk$` w tym samym wydaniu GitHub (jeśli wydanie nie ma jeszcze APK, nie psuje sprawdzania Windows; `remove_old` nie usuwa pliku drugiej platformy).
- **Strona serwera (`server/http`):**
  - `WebPortal` dodaje trasę `/dl/emustart-android` (MIME `application/vnd.android.package-archive`, wspólnym helperem `download(..., platform)`), pole `android` (rozmiar w bajtach) w `/web/me` oraz sekcję pobierania APK w `portal/index.html` i `portal/portal.js`.
- **Aktualizacja aplikacji na Androidzie (`client/app`, `client/ui`, `client/android`):**
  - `ClientUpdater::download` pod `#ifdef __ANDROID__` pobiera plik `.apk`, weryfikuje SHA-256 i pomija rozpakowywanie `es-extract.exe`.
  - `ClientCore::installProgram` na Androidzie przekazuje pobrany plik `.apk` do `es::ui::install_apk(...)` (`android_bridge` → `MainActivity.installApk`), który przez `FileProvider` i `ACTION_VIEW` uruchamia systemowy instalator APK (z uprawnieniem `REQUEST_INSTALL_PACKAGES` w `AndroidManifest.xml` i ścieżką `update/` w `games_paths.xml`).
- **Narzędzie wydania (`tools/publish_client.py`):**
  - Opcjonalny argument `--apk <ścieżka>` w `pack` (kopiuje jako `EmuStart-<wersja>-android.apk` i podpisuje `android.json` tym samym kluczem Ed25519), aby `release` i `publish` publikowały paczki Windows i Android razem.
- **Automatyczne przekazanie klucza `SecretVault` między urządzeniami użytkownika (parowanie zostaje wyłącznie na stronie WWW):**
  - Usunięcie nieproszonej opcji „Dodaj inne urządzenie” z `SettingsScreen.qml` (`AppState`/`ClientCore`).
  - Nowe trasy `/me/secret-vault/requests`, `/me/secret-vault/grants/{device_id}` i `/me/secret-vault/grant` (`libs/api`, `libs/crypto` X25519 `crypto_box_seal`, `server/http`, `client/app`, `client/ui`): zablokowane urządzenie wysyła tymczasowy klucz publiczny, a odblokowane urządzenie tego samego konta szyfruje dla niego klucz sejfu przez `crypto_box_seal`; po odbiorze nowe urządzenie weryfikuje klucz podwójnie (`open_vault` na paczce z serwera).
- **Nie dotyka:** logiki gier, zapisów, emulatorów ani `self_update` na Windows.

### Plan: A4-12 — ścisła weryfikacja zaproszeń Google i automatyczne przenoszenie kluczy `SecretVault` przez QR/link urządzenia

- **Ścisła weryfikacja zaproszeń w `WebPortal` (`server/http/src/web_portal.cpp`):**
  - `start_google`: weryfikuje nagłówek `Origin`/`Referer` (jeśli przysłany, musi zgadzać się z `https://<host>`), a przy `?zaproszenie=<token>` sprawdza istnienie aktywnego zaproszenia przed przekierowaniem do Google.
  - `google_callback`: dla niepołączonego jeszcze konta wymaga niepustego tokenu z linku (`flow[3]`) i zgodności `token_hash` z zaproszeniem dla `who->email` (stały czas porównania); każdy niezgodny adres lub brakujący/cudzy token jest odrzucany.
- **Automatyczne przenoszenie klucza `SecretVault` przy parowaniu nowego urządzenia:**
  - Nowa trasa klienta `POST /api/v1/me/enroll-codes` (`libs/api`, `server/infra`, `server/app`, `server/http`) pozwala zalogowanemu urządzeniu wygenerować jednorazowy kod parowania z opcjonalną zaszyfrowaną kopią klucza `SecretVault` (`vault_transfer: VaultBox`).
  - Serwer przechowuje wyłącznie zaszyfrowaną paczkę `VaultBox` (w kolumnie `enroll_codes.vault_transfer`) i zwraca ją jednorazowo w `EnrollResponse` po zużyciu kodu; nie zna jednorazowego klucza parującego (`vk` w `esn-enroll:`).
  - `client/app` (`secret_vault`, `enrollment`) szyfruje/odszyfrowuje `vault_transfer` przez XChaCha20-Poly1305 z AAD (`server_id`, `user_id`, `vault_id`), a po rejestracji nowego urządzenia weryfikuje klucz podwójnie (tag transferu + `open_vault` na paczce z serwera) i automatycznie synchronizuje `SecretVault` oraz klucze API bez wpisywania kodu odzyskiwania.
  - `client/ui` (`SettingsScreen.qml`, `ClientCore`) dodaje w sekcji „Konto i serwer” opcję „Dodaj inne urządzenie” z kodem QR (`qrcodegen`), linkiem `esn-enroll:` i kopiowaniem linku.
- **Nie dotyka:** istniejącego mechanizmu kodu odzyskiwania `VaultPanel` (zostaje jako zapasowy) ani logiki zapisów/emulatorów.

### Plan: A4-11 — rozdzielenie przewijania dotykiem od otwierania kategorii i gier

- W `PlatformsTv.qml` (`PathView`), `LibraryTv.qml` (`PathView`) i `LibraryTablet.qml` (`Flickable` platform i `GridView` biblioteki) kliknięcie/dotknięcie nie uruchamia otwarcia kategorii ani gry, gdy widok jest w ruchu (`moving` / `dragging`) lub gdy palec przesunął się podczas gestu (`TapHandler.DragThreshold` + próg przesunięcia).
- Zakres: widoki dotykowe QML (`PlatformsTv.qml`, `LibraryTv.qml`, `LibraryTablet.qml`) oraz test QML `tst_library.qml`. Nawigacja padem i klawiaturą bez zmian.

### Plan: A4-10 — większe i ostrzejsze logo serii w `SeriesTile.qml`

- Zwiększenie pola powierzchni logo serii w `SeriesTile.qml` (z `0.2`/`0.4` do `0.42`/`0.65`, maksymalnej wysokości z `0.52`/`0.8` do `0.68`/`0.86` i szerokości do `0.86`/`0.92`), żeby logo na kafelkach serii (zwłaszcza na telefonie i przy logo z przezroczystym marginesem) było wyraźnie czytelne.
- Uwzględnienie `Screen.devicePixelRatio` w `sourceSize.width`, żeby logo na ekranach o wysokiej gęstości DPI (telefon, tablet) nie było dekodowane w zaniżonej rozdzielczości.
- Zakres: wspólny komponent `SeriesTile.qml` (telefon, tablet, TV i pulpit).

### Plan: A4-9 — automatyczne przeniesienie starszych stanów PCSX2 ze slotu `00` na wolny slot `01..10`

- `promote_zero_p2s_states` w `save_states.{hpp,cpp}` przed uruchomieniem PCSX2 na PC przenosi istniejące pliki `*.00.p2s` (sprzed `A4-7`) na pierwszy wolny slot `01..10`, żeby PCSX2 od razu pokazał je w menu *Load State* bez konieczności ponownego zapisu na Androidzie.
- Zakres: `save_states.{hpp,cpp}`, `launcher.cpp` (tylko `family == "pcsx2"`) oraz testy.

### Plan: A4-8 — każda gra PS2 w ArmSX2 dostaje własną pustą kartę pamięci zamiast kopii karty z urządzenia

- `begin_armsx2_saves` w `device_launch.cpp` przestaje kopiować istniejącą kartę `mcd001.ps2` z urządzenia do folderu gry, gdy gra nie ma jeszcze własnej karty na serwerze: dotychczasowa karta z urządzenia jest jedynie odkładana na czas gry i usuwana z `memcards`, dzięki czemu ArmSX2 zakłada czystą kartę wyłącznie dla tej gry, a po wyjściu oddaje ją do `SaveSync` i przywraca kartę urządzenia.
- Zakres: `device_launch.cpp` oraz `test_device_launch.cpp`. PCSX2 na PC (który ma osobny folder `MemoryCards` per gra) oraz RetroArch (pliki `.srm` per gra) pozostają bez zmian.

### Plan: A4-7 — czytelna nazwa folderu konta (`konto_<login>`) i zgodność slotów stanów PS2 (`00..09` ↔ `01..10`)

- `save_folder` w `save_owner.cpp` wraca do czytelnej nazwy `konto_<login>` (z zamianą `.` na `~`) zamiast `gracz_<id_serwera>_<id_konta>`, z bezpiecznym przeniesieniem istniejących folderów `gracz_*` przy pierwszym połączeniu.
- `device_launch.cpp` mapuje numery slotów stanów `.p2s` przy wymianie z ArmSX2: `00..09` (ArmSX2) ↔ `01..10` (PCSX2 na PC i `SaveSync`), żeby każdy szybki zapis z Androida był widoczny w menu *Load State* PCSX2 po zwykłym uruchomieniu gry przyciskiem GRAJ.
- Zakres: `save_owner.{hpp,cpp}`, `device_launch.cpp` oraz ich testy (`test_save_owner.cpp`, `test_device_launch.cpp`). Inne emulatory, tryb TV/Desktop oraz API serwera pozostają bez zmian.

### Plan: A4-6 — wspólne zapisy i stany gier PS2 z ArmSX2 na Androidzie

- Gry PS2 uruchamiane przez ArmSX2 na Androidzie korzystają z tego samego `SaveSync` (`pcsx2`) co PCSX2 na komputerze: przed grą program pobiera zapisy i stany z serwera, a po wyjściu z emulatora wysyła zmiany.
- Karta pamięci `Mcd001.ps2` (dopasowanie nazwy bez względu na wielkość liter, np. `mcd001.ps2`) w folderze ArmSX2 (`dir.ps2/memcards`) jest na czas gry podmieniana kartą tej gry; dotychczasowa karta z urządzenia jest odkładana i wraca po zakończeniu gry (a po przerwaniu aplikacji — przy kolejnym starcie lub zmianie zapisów). Przy pierwszym uruchomieniu gry bez karty na serwerze i w folderze gracza program kopiuje istniejącą kartę z urządzenia.
- Stany gier `.p2s` (z pominięciem `.backup`) w `dir.ps2/sstates` są wymieniane z folderem `states` gracza; przed kopiowaniem sprawdzana jest zgodność wpisu `PCSX2 Savestate Version.id` w archiwum `.p2s`. Wybrany w oknie „Zapisy” stan trafia dodatkowo jako `*.autosave.p2s`, żeby ArmSX2 wczytał go przy starcie (z opcją „Auto-load last state on boot”).
- Bez wskazanego folderu ArmSX2 gra uruchamia się z komunikatem, że zapisy zostają na urządzeniu. Gdy folder ArmSX2 lub RetroArch zostanie wykryty automatycznie w pamięci urządzenia, program zapamiętuje go w ustawieniach zamiast pokazywać go tylko na ekranie.

Zakres systemowy: wspólne `Launcher::play_on_device`, `saves_idle` i `change_saves` dla rodziny `armsx2`; RetroArch oraz Windows bez zmian.
Poprzednie wersje: EmustartNXT (`lumen/engine/android/.../Saves.kt`).
- przeniesione: podmiana `Mcd001.ps2` na czas gry, odkładanie poprzedniej karty, pomijanie `.backup` w stanach `.p2s`, kopiowanie początkowej karty z urządzenia.
- pominięte: osobne okno konfliktów w Javie (używa wspólnego mechanizmu `SaveSync` w `ClientCore`); `AetherSX2`/`NetherSX2` (na razie w `device_folders` i `Emulators.java` obsługiwany jest `ArmSX2`).
U innych użytkowników: stany `.p2s` o niezgodnej wersji `PCSX2 Savestate Version.id` nie są nadpisywane ani wczytywane.

### Plan: A4-5 — GRAJ działa także wtedy, gdy RetroArch jest nadal otwarty

- Gracz wychodził z gry przyciskiem ekranu głównego, naciskał GRAJ i dostawał czarny ekran, bo RetroArch działał w tle, a program kazał systemowi zacząć go od nowa.
- Ta sama gra: RetroArch wraca do niej w miejscu, w którym została. Inna gra: RetroArch kończy poprzednią i zaczyna nową.
- Ta sama gra zaczyna się od nowa, gdy gracz wybrał szybki zapis z listy albo gdy z innego urządzenia przyszły nowsze zapisy. Inaczej stare zapisy z pamięci RetroArch zastąpiłyby nowe.
- Skróty na Androidzie mają kończyć emulator, nie samą grę.

Zakres systemowy: wspólny start RetroArch, więc wszystkie jego rdzenie na Androidzie. ArmSX2 bez zmian.
Poprzednie wersje: EmustartNXT: `emustart/emustart/launcher.py`.
- przeniesione: nic; wersja na Androida miała tę samą usterkę.
- pominięte: nic.
U innych użytkowników: potrzebny RetroArch, który rozpoznaje drugą grę (sprawdzone na 1.22.2).

### Plan: A4-4 — wybrany emulator pobiera się od razu, a wymiana zapisów nie wchodzi w grę

- Po wybraniu emulatora dla gry albo platformy program od razu pobiera go z serwera. Gdy serwer dopiero go ściąga, program pyta co 5 sekund, do 5 minut. Dotąd emulator przychodził z uruchomieniem gry albo raz na godzinę.
- Jedna blokada obejmuje sprawdzenie, czy trwa gra, i całą wymianę zapisów. Uruchamiana gra czeka na koniec wymiany, a następna wymiana na koniec gry.
- Zmiany w oknie „Zapisy” (numer, kopia, usunięcie, przywrócenie) używają tej samej blokady.
- Po przerwanej grze program najpierw przywraca jej autozapis i numery szybkich zapisów, a dopiero potem wymienia zapisy.
- Paczka, której nie udało się pobrać, jest ponawiana po 5 minutach i nie wstrzymuje pozostałych. Zamykanie programu nie czeka na pozostałe gry.
- Na telefonie i tablecie przejęcie zapisów z RetroArch jest w całości albo wcale, a gra na kilku płytach dostaje zapisy pod nazwą swojej listy płyt. Gra uruchomiona ostatnio nie jest podmieniana w tle, bo RetroArch może być nadal otwarty.

Zakres systemowy: wszystkie emulatory i rdzenie z listy serwera; jedna blokada dla gry, okna „Zapisy”, zaległości i pobierania w tle.
Poprzednie wersje: EmustartNXT: `emustart/emustart/syncclient.py`, `emustart/emustart/installer.py`.
- przeniesione: gra w toku wstrzymuje wymianę zapisów; brakujący emulator przychodzi z serwera poza kolejką grafik.
- pominięte: okno „Pobierz emulatory” z postępem, bo postęp pokazuje pasek zadań.
U innych użytkowników: wybrany emulator zajmuje miejsce na dysku od razu, nie dopiero z pierwszą grą.

### Plan: A4-3 — zapisy z innych urządzeń przychodzą same

- Program co 15 sekund pyta serwer, czy w zapisach gracza coś się zmieniło, i sam pobiera nowsze. Po skończeniu gry na jednym urządzeniu zapis jest na drugim po chwili, bez otwierania gry. Tak samo dzieje się przy starcie i po powrocie połączenia.
- Dotyczy gier, które są na tym urządzeniu. Zapisy pozostałych gier pobiera okno „Zapisy” albo uruchomienie gry.
- Zapisy różne na obu urządzeniach zostają bez zmian. Pytanie o wybór jest przy uruchomieniu gry.
- W trakcie gry program niczego nie podmienia. Gry GOG wymieniają zapisy przy uruchomieniu, bo leżą w folderze gry.
- Serwer dostaje trasę z listą zmian zapisów od podanego numeru. Starszy serwer jej nie zna, wtedy działa wymiana przy uruchamianiu gry, jak dotąd.
- Na telefonie i tablecie okno „Zapisy” najpierw przejmuje zapisy leżące w RetroArch, tak jak uruchomienie gry.

Zakres systemowy: jedna wymiana zapisów dla gry, okna „Zapisy” i pracy w tle, na Windows i Androidzie.
Poprzednie wersje: EmustartNXT: `emustart/emustart/syncclient.py`, `emustart/emustart/api.py`.
- przeniesione: pobieranie nowszych zapisów wszystkich gier z urządzenia jednym pytaniem (`pull_all`), pominięcie konfliktów i gry w toku, wysłanie zaległości przed pobraniem.
- pominięte: nic; dodane pytanie co 15 sekund (EmustartNXT pytał przy starcie i logowaniu).
U innych użytkowników: przez internet to jedno krótkie pytanie na 15 sekund, tylko gdy program działa i ma połączenie.

### Plan: A4-2 — zapisy z innego urządzenia od razu na liście

- Okno „Zapisy” najpierw pobiera zapisy gry z serwera, ze wszystkich miejsc na zapisy, a potem pokazuje listę. Wcześniej pobierało je dopiero uruchomienie gry.
- Gdy zapisy na urządzeniu i na serwerze się różnią, okno niczego nie zmienia. Wybór jest przy uruchomieniu gry, tak jak dotąd.
- Lista działa także przed pobraniem wybranego rdzenia RetroArch.

Zakres systemowy: jedno pobieranie zapisów dla okna i uruchamiania, jedna wymiana zapisów naraz w całym programie.
Poprzednie wersje: EmustartNXT: `emustart/emustart/syncclient.py`, `emustart/emustart/savebundles.py`.
- przeniesione: pobranie nowszych zapisów z serwera, zanim gracz ich użyje.
- pominięte: nic z tego zakresu.
U innych użytkowników: bez połączenia okno pokazuje zapisy z urządzenia, jak dotąd.

### Plan: A4-1 — wspólne zapisy gier z RetroArch na Androidzie

- Gra w RetroArch na Androidzie używa zapisów gracza z EmuStart, tych samych co na komputerze. Wymiana z serwerem jest przed grą i po niej, a przy różnych zapisach na dwóch urządzeniach program pyta, które wybrać.
- Zapisy leżą w folderze EmuStart we wspólnej pamięci (`saves`), a RetroArch dostaje ten folder w pliku ustawień gracza.
- Przy pierwszym uruchomieniu gry program kopiuje jej zapisy z folderu RetroArch. Oryginały zostają bez zmian. Gdy na serwerze są inne zapisy, program pyta.
- Działa wybór szybkiego zapisu, miejsca na zapisy i starszej wersji, tak jak na komputerze. RetroArch zapisuje stan przy wyjściu, a sam go nie wczytuje.
- Zapisy niewysłane bez połączenia idą na serwer po jego powrocie.
- Później: karty pamięci PS1 i PS2 oraz szybkie zapisy PS2 wspólne z komputerem.

Zakres systemowy: jeden folder zapisów dla wszystkich funkcji programu (gra, lista zapisów, zaległości, wersje); Windows bez zmian.
Poprzednie wersje: EmustartNXT: `emustart/emustart/syncclient.py`, `emustart/emustart/savebundles.py`, `emustart/emustart/savesync.py`.
- przeniesione: wymiana przed grą i po niej, pytanie przy konflikcie, zapisy leżące już w RetroArch jako punkt wyjścia, foldery rdzeni nazwane inaczej niż rdzeń, kolejka bez połączenia.
- pominięte: podmiana plików w folderze RetroArch między graczami (każdy gracz ma własny folder), wspólne zapisy różnych rdzeni jednej konsoli (na komputerze też są osobne).
U innych użytkowników: folder RetroArch jest brany z ustawień urządzenia; bez niego gra zaczyna od zapisów z serwera.

### Plan: A3-1 — uruchamianie gier na Androidzie

- „GRAJ” otwiera pobraną grę w emulatorze zainstalowanym w systemie: gry z PS2 w ArmSX2, pozostałe w RetroArch z rdzeniem podanym przez serwer. Gdy na komputerze gra ma osobny emulator, telefon bierze pierwszy rdzeń RetroArch z listy tej gry.
- RetroArch dostaje plik ustawień gracza z EmuStart, który dołącza jego własny plik. Własny plik RetroArch zostaje bez zmian, a po zamknięciu gry wraca EmuStart.
- Plik ustawień gracza, którego nie da się odczytać, zostaje bez zmian, a program podaje błąd.
- Czas gry liczy się do powrotu do programu. Gdy RetroArch wraca od razu, program podaje nazwę rdzenia do pobrania w RetroArch.
- Brak emulatora albo system bez emulatora na Androidzie daje komunikat, co zrobić.
- Później: wspólne zapisy z komputerem, osiągnięcia, archiwa z kilkoma plikami, pozostałe emulatory. Zapisy zostają na razie w folderach emulatora.

Zakres systemowy: jedno miejsce startu gry z konsoli (`Launcher::play_rom`); Windows bez zmian.
Poprzednie wersje: EmustartNXT: `emustart/emustart/launcher.py`, `emustart/emustart/config.py`.
- przeniesione: sposób otwierania RetroArch i ArmSX2, plik gracza z dołączonym plikiem RetroArch, zamykanie RetroArch po grze, wykrywanie braku rdzenia, nazwa rdzenia N64.
- pominięte: ustawienia pada i zapis stanu przy wyjściu (razem z zapisami), pozostałe emulatory, wymiana ustawień z serwerem.
U innych użytkowników: emulator i foldery są szukane na danym urządzeniu, bez stałych ścieżek jednego telefonu.

### Plan: A2-5 — stała wersja platformy Androida przy budowaniu

- Budowanie używa platformy i narzędzi w wersji 36, zamiast najnowszych znalezionych na komputerze, więc doinstalowanie nowszych nie psuje budowania.

Zakres systemowy: jedyne miejsce, w którym wersja platformy zależała od komputera; wersja docelowa i najniższa były już stałe.
Poprzednie wersje: EmustartNXT: `emustart/emustart/config.py`.
- przeniesione: nic.
- pominięte: nic.
U innych użytkowników: ta sama wersja na każdym komputerze; brak platformy 36 daje błąd z jej nazwą.

### Plan: A2-4 — poprawki po przeglądzie A2

- Pliki BIOS dopisywane do folderu emulatora trafiają na nośnik, zanim dostaną właściwą nazwę, i tylko do tego folderu.
- Odnowienie sesji przy zajętym serwerze ponawia się raz, a nie pięć razy, więc inne zapytania programu krócej czekają.
- Powrót programu na ekran: przerwane w tle pobieranie grafik i próba połączenia nie zostawiają po sobie śladu, który ukryłby następny, prawdziwy błąd.
- Folder kart pamięci PS2 jest szukany z pominięciem folderu gier i tylko do pierwszego znalezienia.
- Testy limitu zapytań ustawiają niższy limit, więc nie zależą od szybkości maszyny; limit serwera bez zmian.
- Gdy system odmówi pobierania w tle, program działa dalej, a pobieranie trwa, dopóki jest na ekranie.

Zakres systemowy: wszystkie miejsca wskazane w przeglądzie kroków A2, A2-1, A2-2 i A2-3, bez jednego, które czeka na decyzję użytkownika.
Poprzednie wersje: EmustartNXT: `emustart/emustart/config.py`.
- przeniesione: nic, to poprawki nowego kodu.
- pominięte: nic.
U innych użytkowników: nic nie zależy od konkretnego urządzenia ani folderu.

### Plan: U4 — tablet: widok TV, telefon i tablet w pionie

Decyzja użytkownika 2026-12-30, według zaakceptowanych makiet. Ostatni krok układu pod palec.

- Widok TV na tablecie: pod tytułem dwie linie opisu zaznaczonej gry. Opis dochodzi chwilę po zatrzymaniu listy; miejsce na niego jest stałe, więc okładki nie skaczą.
- Pion: strona gry pokazuje okładkę nad tytułem, a GRAJ albo ZAINSTALUJ ma całą szerokość ekranu.
- Pion: loga działów i platform są większe.
- Bez zmian: telefon w poziomie, komputer, telewizor, Deck.

Zakres systemowy: opis pobiera to samo zapytanie, które otwiera stronę gry, więc strona otwiera się potem od razu z danymi.
Poprzednie wersje: EmustartNXT: `lumen/src/renderer/src/tv/TvGames.tsx`.
- przeniesione: opis pod tytułem zaznaczonej gry.
- pominięte: opis na telefonie, bo zabrałby miejsce okładkom.
U innych użytkowników: układ wynika z rozmiaru i położenia ekranu.

### Plan: U3 — tablet: widok jak na komputerze, od nowa pod palec

Decyzja użytkownika 2026-12-30, według zaakceptowanych makiet. Telefon zostaje tylko z widokiem TV.

- Tablet startuje w nowym widoku: działy z liczbą gier po lewej, u góry szukanie z klawiaturą systemową, filtry i sortowanie, pod nimi platformy działu, niżej siatka okładek.
- Dotknięcie otwiera grę. Przytrzymanie gry otwiera jej menu, przytrzymanie platformy opcje platformy.
- Po lewej na dole: pobieranie, widok TV i ustawienia, a nad nimi postęp zadania albo brak połączenia.
- Zmiana widoku jednym przyciskiem w obu widokach i w Ustawieniach. Wybór zostaje na tym urządzeniu, nie przechodzi na komputer gracza.
- Strona gry, ustawienia i okna są wspólne z krokiem U2.
- Bez zmian: komputer, telewizor, Deck, telefon.

Zakres systemowy: lista działów i platform, filtry, okna i strona gry to te same części co w pozostałych widokach; nowy jest tylko układ biblioteki.
Poprzednie wersje: EmustartNXT: `lumen/src/renderer/src/components/Poster.tsx`.
- przeniesione: nic, tamta wersja nie miała widoku na tablet.
- pominięte: pasek zadań na dole z widoku komputerowego, postęp jest po lewej.
U innych użytkowników: tablet rozpoznaje krótszy bok ekranu, od 600 punktów.

### Plan: U2 — strona gry, ustawienia i okna pod palec

Decyzja użytkownika 2026-12-30, według zaakceptowanych makiet. Dotyczy tylko ekranu dotykowego.

- Strona gry w poziomie: po lewej duża okładka i pod nią GRAJ albo ZAINSTALUJ, po prawej tytuł, wszystkie czynności jako kafelki z ikoną i nazwą, pod nimi opis. Żadna czynność nie trafia pod „Więcej”; gdy jest ich dużo, schodzą do drugiego rzędu.
- Szczegóły gry (wydanie, wydawca, gatunki…) z ramki po prawej przechodzą do jednego przesuwanego rzędu na dole. Dotknięcie wydania otwiera wybór wydania.
- Zamiast logo gry jest tytuł, bo okładka jest obok. W pionie strona nie ma okładki; układ pionowy to krok U4.
- Ustawienia: ten sam górny pasek, działy po lewej, opcje w ramce po prawej, bez przycisków „Dział”. „Wstecz” zamyka od razu.
- Okna: zamknięcie w nagłówku zamiast rzędu przycisków na dole.
- Pisanie: klawiatura systemowa zamiast własnej, z polem u góry ekranu, żeby klawiatura go nie zasłaniała.
- Bez zmian: komputer, telewizor, Deck, panel serwera.

Zakres systemowy: przycisk z ikoną, zamykanie okien i pole tekstowe zmieniają się we wspólnych częściach, więc dotyczą wszystkich okien.
Poprzednie wersje: EmustartNXT: `lumen/src/renderer/src/components/TextField.tsx`.
- przeniesione: nic, tamta wersja nie miała układu pod palec.
- pominięte: własna klawiatura ekranowa na telefonie i tablecie.
U innych użytkowników: układ wynika z rozmiaru ekranu i dostępnych czynności.

### Plan: U1 — biblioteka na telefonie i tablecie, zaprojektowana pod palec

Decyzja użytkownika 2026-12-30, według zaakceptowanych makiet. Dotyczy tylko ekranu dotykowego (`AppState.touch`).

- Górny pasek zamiast przycisków udających pada: wstecz i miejsce po lewej, szukanie, filtry, pobieranie i ustawienia zawsze po prawej.
- Biblioteka: okładki płasko, bez obrotu i odbicia, wybrana na prawie całą wysokość między paskami. Dotknięcie dowolnej okładki otwiera grę.
- Na dole pasek liter (przy sortowaniu po roku: lat) do dotknięcia i przesuwania. Znika, gdy lista nie jest ułożona po literze ani roku.
- Logo gry w rogu nie pokazuje się na ekranie dotykowym: to miejsce zajmuje pasek. Przyciski „Dział” znikają, bo dział zmienia się przez „wstecz”.
- Wybór działu i platformy: ten sam pasek i większe logo.
- Tekst główny: 16 na telefonie, 18 na tablecie zamiast 14. Postęp zadań stoi w górnym pasku, w pionie pod nim.
- Po użyciu pada wracają podpowiedzi jego przycisków zamiast paska liter; po dotknięciu ekranu znikają.
- Bez zmian: komputer, telewizor, Deck. Strona gry, ustawienia, okna i klawiatura: następny krok.

Zakres systemowy: jedna biblioteka TV z dwoma sposobami obsługi; pasek, ikony i pasek liter jako wspólne części dla kolejnych ekranów; grupy liter liczy ta sama reguła, co skok LT/RT.
Poprzednie wersje: EmustartNXT: `lumen/src/renderer/src/tv/letters.ts`, `lumen/src/renderer/src/tv/TvGames.tsx`.
- przeniesione: litera z klucza sortowania, znaki spoza alfabetu pod „#”.
- pominięte: nic; paska liter pod palec poprzednie wersje nie miały.
U innych użytkowników: układ wynika z rozmiaru ekranu i zawartości biblioteki.

### Plan: A2-3 — foldery gier i emulatorów na Androidzie

- Przed pierwszą instalacją program pokazuje foldery i podpowiada znalezione na urządzeniu: gry, RetroArch, ArmSX2. Każdy można zmienić, także na kartę pamięci.
- Te same foldery są w Ustawieniach, w dziale „Miejsce na gry”. Wybór działa palcem i padem.
- Pliki BIOS trafiały tylko do prywatnego folderu programu, którego emulatory nie widzą. Teraz brakujące dopisują się do folderu `system` RetroArcha. Pliki, które już tam są, zostają bez zmian.
- Okno folderów zaczyna od wiersza „Gdzie instalować gry”. Okna na środku ekranu liczyły wysokość dla niskich wierszy, więc przy dotyku ucinały listę; teraz liczą ją z rzeczywistej wysokości wiersza.
- Folder ArmSX2 program na razie tylko zapamiętuje, dla przyszłej synchronizacji zapisów.
- „Przywróć domyślny” dla gier na konsole wracało na Androidzie do prywatnego folderu programu; teraz do wspólnego.
- Bez zmian: Windows.

Zakres systemowy: jedna przeglądarka folderów dla pierwszej instalacji i Ustawień; dopisywanie plików BIOS w jednym miejscu instalacji gry.
Poprzednie wersje: EmustartNXT: `emustart/emustart/bios.py`.
- przeniesione: dopisywanie tylko brakujących plików, szukanie folderu kart pamięci po nazwie emulatora, przeglądarka folderów dla pada, karty SD.
- pominięte: foldery innych emulatorów i uczenie się folderu zapisów po grze, bo należą do synchronizacji zapisów.
U innych użytkowników: podpowiedzi powstają z zawartości danego urządzenia; bez RetroArcha pliki BIOS nigdzie się nie dopisują.

### Plan: A2-2 — „Serwer nie odpowiada” po powrocie do programu

- Objaw: na telefonie, po kilku minutach poza ekranem, program pokazywał brak serwera i pomagało dopiero uruchomienie go od nowa.
- W tle i w uśpieniu system odcina programowi sieć. Program liczył to jako nieudane próby i wydłużał przerwę między nimi do pięciu minut, także po powrocie.
- Powrót programu na ekran łączy z serwerem od razu. Tak samo działa wybudzenie komputera z uśpienia.
- Na telefonie program poza ekranem nie próbuje się łączyć i odkłada grafiki do powrotu. Błąd próby zaczętej w tle nie oznacza już braku serwera. Pobieranie gry działa dalej.
- Kanał zdarzeń zaczynał zawsze od pierwszego adresu i czekał na nim 10 s. Teraz zaczyna od adresu, który działa, a na pozostałe czeka 3 s, jak zwykłe zapytania.
- Gdy serwer zniknął, każde zapytanie z kolejki próbowało po trzy razy, więc program zauważał to dopiero po kilkudziesięciu sekundach. Po pierwszym nieudanym następne próbują raz.
- Po jednym nieudanym zapytaniu część funkcji uznawała serwer za niedostępny przez 5 minut, także po odzyskaniu połączenia.
- Pobieranie grafik przerwane brakiem sieci rusza dalej po odzyskaniu połączenia.
- Instalacja gry na Androidzie kończyła się błędem „niedozwolona ścieżka”, bo sprawdzanie folderu wymagało litery dysku. Poza Windows folder bezwzględny nie ma litery.
- Przy instalacji gry pasek mówi, co się pobiera: pliki BIOS konsol, emulator czy sama gra. Dotąd rozmiar plików BIOS wyglądał jak rozmiar gry.
- Bez zmian: przerwy między próbami, gdy serwer naprawdę jest wyłączony.

Zakres systemowy: jedno miejsce w rdzeniu klienta dla telefonu, tabletu i komputera; przycisk „Połącz teraz” używa tego samego.
Poprzednie wersje: EmustartNXT: `emustart/emustart/remote.py`.
- przeniesione: nic, starszy program łączył się przy każdym zapytaniu osobno.
- pominięte: nic.
U innych użytkowników: nie zależy od adresu serwera ani od sposobu połączenia.

### Plan: A2-1 — „Serwer odpowiedział 429” przy instalacji i innych zapytaniach gracza

- Objaw: na telefonie „ZAINSTALUJ” kończył się odpowiedzią 429, bo grafiki pobierane w tle zużywały limit zapytań serwera na sekundę.
- Czekać po takiej odmowie umiały tylko grafiki. Teraz robi to wspólne wysyłanie: zapytanie odczekuje chwilę i idzie ponownie, najwyżej pięć razy. Obejmuje to otwarcie gry, instalację, części plików, zapisy i ustawienia.
- Grafiki gier i serii dalej ustępują od razu, więc nie zabierają miejsca zapytaniom gracza.
- Bez zmian: limity serwera.

Zakres systemowy: jedna reguła w sesji klienta dla wszystkich zapytań do serwera, zamiast obsługi w każdym miejscu; także w Windows poza domem.
Poprzednie wersje: EmustartNXT: `emustart/emustart/remote.py`.
- przeniesione: nic, starszy serwer ograniczał tylko próby logowania.
- pominięte: nic.
U innych użytkowników: dotyczy każdego urządzenia, które łączy się z serwerem spoza sieci domowej.

### Plan: A2 — Pobieranie gier z konsol na telefon i tablet

- Przycisk „ZAINSTALUJ” na Androidzie pobiera grę z serwera, wznawia przerwane pobieranie i pokazuje kolejkę tak samo jak w Windows. Pobieranie jest wspólne, dochodzą tylko części systemowe.
- **Miejsce na gry.** Gry trafiają do wspólnej pamięci urządzenia, do folderu `EmuStartNew/roms`, bo prywatnego katalogu programu emulatory nie widzą. Przed pierwszą grą program wyjaśnia, po co jest zgoda systemu, i otwiera właściwe ustawienia. Po powrocie gra instaluje się sama; bez zgody nic się nie pobiera.
- **Zgaszony ekran.** Na czas pobierania gry program pokazuje powiadomienie z tytułem i postępem i działa dalej w tle. Gdy system przerwie pracę, pobieranie wznowi się po otwarciu programu.
- Gry komputerowe (GOG, Steam) mówią na Androidzie, że działają tylko w Windows, i nie mają przycisku instalacji.
- Komunikaty o braku miejsca nie wspominają o literze dysku tam, gdzie jej nie ma.
- Bez serwera widać zainstalowane gry, tak jak w Windows.
- Bez zmian: Windows i serwer. Poza krokiem: uruchamianie gier i emulatory dla Androida (A3), zapisy (A4).

Zakres systemowy: jeden domyślny folder gier z konsol dla wszystkich miejsc, które o niego pytają (instalacja, wolne miejsce, ustawienia); reguła gier tylko dla Windows w jednym miejscu, a nie w ekranach.
Poprzednie wersje: EmustartNXT: `emustart/tests/test_android_api.py` oraz kod Androida (`Downloader.kt`, `Prefs.kt`, `MainActivity.kt`).
- przeniesione: gry we wspólnej pamięci i zgoda na dostęp do plików.
- pominięte: prośba o zgodę przy każdym starcie, bo wystarczy przed pierwszą grą; ekran stale włączony, bo zastępuje go praca w tle.
U innych użytkowników: folder wynika z urządzenia, a nie z ustawień jednej osoby; Android 12 lub nowszy.

### Plan: A1-5 — Telefon i tablet nie pobierają emulatorów dla Windows

- Serwer ma jedną listę emulatorów, rdzeni i BIOS-ów, a klient po zalogowaniu pobierał ją całą. Na Androidzie były to programy dla Windows, których nie da się tam uruchomić.
- Klient na Androidzie nie pobiera już niczego na zapas. Przy instalacji gry bierze grę i jej BIOS-y, bez emulatora i rdzenia dla Windows.
- Bez zmian: Windows, serwer i format odpowiedzi. Osobne emulatory dla Androida to następny krok, do osobnej zgody.

Zakres systemowy: jedna reguła dla obu dróg, którymi klient pobiera emulatory: pobierania w tle i instalacji gry.
Poprzednie wersje: EmustartNXT: `emustart/emustart/emucatalog.py`, `emustart/emustart/emustore.py` oraz kod Androida (`Installer.kt`).
- przeniesione: serwer trzyma emulatory dla Windows, a telefon ich nie pobiera.
- pominięte: instalowanie emulatorów na Androidzie, bo należy do następnego kroku.
U innych użytkowników: klient na Androida nie był jeszcze wydany, więc nic się nie zmienia.

### Plan: A1 — Klient na Androidzie: logowanie, biblioteka, dotyk i pad

- **A1-1, logowanie.** Na ekranie „Połącz z biblioteką gier” dochodzi przycisk „SKANUJ KOD QR”: czyta kod, który strona serwera już pokazuje obok linku. Skaner Google Play, bez uprawnienia do aparatu; bez Google Play zostaje wklejenie linku. Zeskanowany tekst trafia do tego samego pola i tej samej kontroli co link wklejony, a połączenie zaczyna się dopiero po naciśnięciu „POŁĄCZ”.
- Dane logowania na telefonie są zapisywane w sposób właściwy dla Androida. Gdy system chwilowo ich nie poda, program prosi o ponowne uruchomienie, zamiast kazać łączyć się od nowa.
- Ekran mieści się na wąskim ekranie (zawijany tytuł), a na telefonie mówi o urządzeniu, nie o komputerze, i podpowiada model zamiast „localhost”.
- **A1-2, grafiki.** Obrazy z serwisów otwiera `es-imgdec`, ten sam co w Windows. Gdy nie da się go uruchomić, program nie zapamiętuje już obrazu jako brakującego (także w Windows); spróbuje w następnej rundzie.
- **A1-3, widok na telefonie.** Telefon używa widoku TV (duże kafelki, nawigacja padem), do którego dochodzi dotyk: wybór i przewijanie palcem, przycisk „wstecz” systemu, miejsce na pasek systemu i wycięcie ekranu. Widok komputerowy nie pasuje do telefonu; czy ma działać na tablecie, do osobnej decyzji.
- Klient pyta serwer o wydanie dla własnego systemu, więc telefon nie dostaje propozycji instalacji wersji dla Windows.
- **Naprawy wspólne, wykryte przy próbach na tablecie (także w Windows).** Ekran ustawień otwiera się od razu: lista systemów nie liczy się już z całej biblioteki przy każdym odczycie. Pobrane okładki pokazują się w trakcie pobierania, nie dopiero po całości; serie i kolekcje pobierają się obok nich. Chwilowe ograniczenie zapytań przez serwer nie kończy pobierania grafik błędem, tylko ponawia porcję. Karta postępu nie zasłania opcji w ustawieniach.
- Przygotowanie projektu dla Androida wymaga modułu Qt z formatem WebP; bez niego grafiki z serwera byłyby puste.
- Klawiatura ekranowa na telefonie i tablecie ma klawisze pod palec, a „Anuluj” jest jednym z nich.
- **A1-4, pad.** Te same przyciski i ta sama nawigacja co w Windows, także przytrzymany drążek. Zdarzenia pada podaje okno Androida; spust zgłaszany jednocześnie jako przycisk i jako oś liczy się raz.
- Bez zmian: wygląd w Windows (poza miejscem na kartę postępu), serwer, format linku. Poza krokiem: pobieranie i uruchamianie gier (A2, A3).

Zakres systemowy: jeden ekran rejestracji, jeden magazyn sekretów (`libs/storage`), jeden dekoder obrazów (`libs/imgdec`) i jedna warstwa wejścia dla obu systemów; na Androidzie zmienia się tylko ich część systemowa. Dotyk w widoku TV jest włączony tylko na telefonie i tablecie; w Windows widok TV zostaje bez zmian.
Poprzednie wersje: EmustartNXT: `emustart/emustart/enroll.py`, `emustart/emustart/qr.py`, `emustart/tests/test_android_api.py` oraz kod Androida (`Bridge.kt`, `DeviceKey.kt`).
- przeniesione: skaner kodów Google Play bez dostępu do aparatu, komunikat zastępczy bez skanera, zapis danych logowania na urządzeniu.
- przeniesione: rozpoznanie pada w oknie Androida i spust liczony raz.
- pominięte: podpis logowania kluczem urządzenia (nowy serwer używa tokenu urządzenia), adres serwera bez odcisku certyfikatu.
U innych użytkowników: Android 12 lub nowszy; bez usług Google działa wklejony link. Nic nie zależy od konkretnego telefonu ani serwera.

### Plan: A0 — Próba klienta na Androidzie

- Klient ma działać także na telefonie i tablecie z Androidem, z tymi samymi ekranami i tym samym kodem C++ co na Windows. Ten krok sprawdza, czy to się da zrobić, i pokazuje, ile zostaje pracy.
- Budowanie dla Androida dostaje własne ustawienie. Budowanie na Windows zostaje bez zmian.
- Części zależne od Windows zostają oddzielone od wspólnych. Na Androidzie funkcja, której jeszcze nie ma, zgłasza zwykły błąd i nie udaje, że zadziałała.
- Próbna aplikacja pokazuje ekran programu bez łączenia z serwerem i bez dostępu do plików w telefonie. Ma własny identyfikator, więc może stać obok starszej aplikacji EmuStart.
- Bez zmian: serwer, panel, działanie klienta na Windows. Logowanie, pobieranie i uruchamianie gier na Androidzie to następne kroki.

Zakres systemowy: wszystkie biblioteki wspólne i klienta budowane dla Androida naraz, a nie wybrane pliki; lista miejsc zależnych od Windows powstaje z wyniku budowania.

Poprzednie wersje: przeczytane `lumen/engine/tests/test_android_api.py` i cała aplikacja Kotlin z `lumen/engine/android` z EmustartNXT.
- przeniesione: osobna aplikacja instalowana z pliku, najniższa wersja systemu dobrana do dostępu do folderu gier
- pominięte: ekran jako strona WWW i druga kopia logiki w Kotlinie, bo te same ekrany i kod są już w kliencie

U innych użytkowników: na razie nic się nie zmienia; aplikacja na Androida nie jest jeszcze wydawana.

### Plan: 8-123 — Wybór w panelu bocznym nie przenosi kursora na gry

- Po kliknięciu albo Enterze na pozycji panelu bocznego kursor sam przeskakiwał na gry. Po każdym wyborze trzeba było wracać do panelu.
- Kursor zostaje teraz w panelu, a gry obok się zmieniają. Do gier przechodzi strzałka w prawo, z panelu do gier i z powrotem (strzałka w lewo) jak dotąd.
- Bez zmian: strzałka w prawo pokazuje zaznaczoną pozycję i przechodzi do gier; menu platformy pod prawym przyciskiem; widok TV, w którym platforma otwiera osobny ekran z grami.

Zakres systemowy: jedna funkcja wyboru dla wszystkich pozycji panelu (kategorie, platformy, sklepy, serie, kolekcje, ulubione). Lista działów w ustawieniach i panel serwera już zostawiają kursor na liście.

Poprzednie wersje: przeczytane `lumen/src/renderer/src/components/PosterGrid.tsx` i `lumen/src/renderer/src/nav/engine.ts` z EmustartNXT (bez panelu bocznego).
- przeniesione: nic
- pominięte: nic

U innych użytkowników: tak samo na każdym komputerze.

### Plan: 8-122 — Teksty o folderach z grami zgodne z działaniem

- Okno „Usunąć folder z listy?” w panelu zapowiadało, że gry z folderu znikną graczom. Serwer tego nie robi: folderu, w którym znalazł gry, nie usuwa z listy. Okno mówi teraz właśnie to.
- Ten sam błędny opis poprawiony w dokumentacji usuwania folderu. Dokumentacja ulubionych mówi, że zastępuje je kolekcja „Ulubione” na koncie.
- Bez zmian: działanie serwera i przyciski.

Zakres systemowy: jedyne okno i jedyny opis usuwania folderu z listy.

Poprzednie wersje: przeczytane `lumen/engine/emustart/config.py` i `srvconfig.py` z EmustartNXT (lista folderów to zwykłe ustawienie, bez okna z opisem).
- przeniesione: nic
- pominięte: nic

U innych użytkowników: ten sam tekst w każdym panelu.

### Plan: 8-121 — Działająca gra rozpoznana także przez skróconą nazwę folderu

- Klient nie pozwala odinstalować ani podmienić gry, która właśnie działa. Nie rozpoznawał jej, gdy program uruchomiono przez skróconą nazwę folderu Windows (np. `PROGRA~1`).
- Nazwa programu jest przed porównaniem rozwijana do pełnej.
- Bez zmian: które gry i kiedy są sprawdzane.

Zakres systemowy: jedna wspólna funkcja, używana we wszystkich dziesięciu miejscach, które pytają, czy gra albo emulator działa.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goglib.py` z EmustartNXT (nie sprawdza działających programów).
- przeniesione: nic
- pominięte: nic

U innych użytkowników: dotyczy zwłaszcza kont z długą nazwą, którym Windows skraca folder tymczasowy.

### Plan: 8-120 — Szybsze wczytywanie grafik

- Zgłoszenie: grafiki w Decku pojawiają się wolniej niż w dawnym programie. Przyczyna: klient odczytywał i rozpakowywał wszystkie grafiki kolejno, na jednym wątku, a po przewinięciu robił to od nowa.
- Grafiki wczytuje do ośmiu wątków naraz (nie więcej niż połowa rdzeni). Grafika, która zniknęła z ekranu, zanim przyszła na nią kolej, jest pomijana.
- Ostatnio pokazane grafiki zostają w pamięci (do 256 MB), więc powrót do nich nie czyta dysku.
- Bez zmian: wygląd, rozmiary i jakość grafik, zasady dla logo SVG, pliki na dysku.

Zakres systemowy: wspólny dostawca grafik, więc zmiana obejmuje Deck, bibliotekę, widok TV, stronę gry, kafelki serii i platform. Panel serwera nie pokazuje grafik gier.

Poprzednie wersje: przeczytane `deck/thumbs.py` z PyLinksDeck (wątki, pamięć 900 kafli, miniatury na dysku).
- przeniesione: wczytywanie wieloma wątkami i pamięć gotowych grafik
- pominięte: osobne miniatury na dysku (drugi zestaw plików dla każdego rozmiaru kafla)

U innych użytkowników: działa tak samo; liczba wątków zależy od procesora.

### Plan: 8-119 — Kopia wyborów gracza przed przyjęciem przywróconej bazy

- Zanim klient przyjmie całość danych od nowa (np. po przywróceniu bazy serwera z kopii), zapisuje wybory gracza do pliku w podfolderze `kopie-wyborow` folderu danych gracza: kolekcje, poprawki serii, własne wybory grafik i wspólne ustawienia. W pliku nie ma haseł, kluczy ani danych urządzenia.
- Gdy kopii nie da się zapisać, klient nie przyjmuje nowych danych: dalej pokazuje dotychczasową listę i podaje powód.
- Każda kopia ma w nazwie datę i godzinę. Program żadnej nie nadpisuje ani nie usuwa.
- Ścieżka kopii jest w szczegółach komunikatu diagnostycznego. Przycisku do wczytania kopii na razie nie ma.
- Przed pobraniem ustawień klient zawsze sprawdza listę gier, żeby kopia powstała, zanim serwer je nadpisze.
- Bez zmian: treść synchronizacji, zmiany jeszcze niewysłane, zapisy gier.

Zakres systemowy: jedno miejsce, w którym zaczyna się pobieranie całości, obejmuje przywróconą bazę, przycięty dziennik i inną bazę serwera; wszystkie strumienie, które zastępują dane gracza (kolekcje, serie, grafiki, ustawienia).

Poprzednie wersje: przeczytane `lumen/engine/emustart/acctbackup.py` z EmustartNXT (kopie kont).
- przeniesione: przywrócenie zaczyna się od kopii obecnego stanu; data w nazwie pliku
- pominięte: kopia zapisów gier (mają własne kopie) i limit liczby kopii

U innych użytkowników: działa na każdym komputerze, dla każdego gracza osobno.

### Plan: 8-118 — Poprawki po przeglądzie kroków 8-106…8-116

- Miejsce na zapisy wybrane na komputerze ze spieszącym się zegarem nie zostaje „niewysłane” i nie nadpisuje potem wyboru z innego urządzenia.
- Odinstalowanie gry, przy której odmówiono zgody Windows, nie usuwa z rejestru wpisów innego programu. Dotyczy gier zainstalowanych przed 8-106.
- Gra z biblioteką, której program nie umie zainstalować, nie jest już stale „niedokończona”.
- Gdy ustawienia gry po aktualizacji nie wejdą w całości, następna próba nie powtarza zrobionych kroków i nie cofa tego, co gracz zmienił w międzyczasie. Plik tylko do odczytu nie blokuje kroku.
- Po braku odpowiedzi serwera panel łączy się od nowa. Wcześniej mógł wziąć spóźnioną odpowiedź za odpowiedź na następne pytanie.
- Usunięcie albo anulowanie przerwanej instalacji usuwa jej pliki także wtedy, gdy na serwerze zmieniła się w tym czasie wersja gry.
- Bez zmian: wygląd, kolejność kroków instalacji, format wymiany danych.

Zakres systemowy: jedno miejsce zapisujące wybór miejsca na zapisy; wszystkie kroki skryptu GOG działające na plikach; wszystkie zapytania panelu; wszystkie rodzaje pakietów przy zmianie wersji w trakcie instalacji.

Poprzednie wersje: przeczytane `lumen/engine/emustart/gogadmin.py` i `lumen/engine/emustart/goginstall.py` z EmustartNXT.
- przeniesione: zapamiętywanie wykonanych kroków, żeby ponowienie ich nie powtarzało
- pominięte: nic

U innych użytkowników: działa od razu; gry zainstalowane wcześniej nie wymagają naprawy.

### Plan: 8-117 — Sprawdzanie okien klienta i panelu na GitHubie

- Test pamięci (ASan) i analiza kodu (clang-tidy) obejmują też okna klienta i panelu. Dotąd obejmowały serwer, biblioteki i część klienta bez okien.
- W oknach wyłączonych jest 10 reguł analizy, które na całym ich kodzie dały same fałszywe alarmy albo uwagi o stylu. Pozostałe działają.
- Bez zmian: program.

Zakres systemowy: oba zadania GitHuba budują teraz cały projekt; wyjątki reguł są w jednym pliku na katalog z oknami.

Poprzednie wersje: przeczytane w EmustartNXT `.github/workflows/lumen.yml`, `.github/workflows/windows.yml`, `lumen/vitest.config.mts` i `lumen/tests/tv.test.ts`.
- przeniesione: sprawdzanie na GitHubie obejmuje też kod okien
- pominięte: budowanie i podpisywanie wydań na GitHubie, bo tu robi to osobny skrypt

U innych użytkowników: bez wpływu na program.

### Plan: 8-116 — Cztery rzadkie błędy klienta

- Kopia gry przerwana zanikiem prądu nie udaje gotowego pliku. Dotyczy eksportu do Batocery i pozostałych kopii gier.
- Miejsce na zapisy wybrane w chwili, gdy przychodzi odpowiedź serwera na poprzedni wybór, nie ginie.
- Gdy połączenie z serwerem skończy się przed startem gry z Decka, Deck przyjmuje następne gry.
- Zmiana listy gier zauważona w trakcie innego odświeżenia dalej pobiera nowe opisy i grafiki.
- Bez zmian: wygląd, istniejące eksporty i zapisy.

Zakres systemowy: jedna funkcja kopiująca pliki gier; jedno miejsce zapisujące wybór miejsca na zapisy; jedno miejsce publikujące listę gier.

Poprzednie wersje: przeczytany `lumen/engine/emustart/partial.py` z EmustartNXT.
- przeniesione: plik gry dostaje docelową nazwę dopiero, gdy jest cały
- pominięte: nic

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-115 — Dokumentacja serwera zgodna z tym, co serwer obsługuje

- Opisy funkcji, których serwer jeszcze nie ma (ulubione na koncie, pliki DAT, przenoszenie wersji gry i podobne), zostają i dostają oznaczenie `x-es-planned: true`.
- Dopisane trzy obsługiwane żądania panelu: usuwanie zakończonych zadań, przeładowanie konfiguracji i ponowne uruchomienie serwera.
- Opis odpytywania o zgodę na urządzenie odpowiada temu, co robi serwer.
- Nowy test porównuje dokumentację z kodem i zatrzymuje zmianę, w której się rozjadą.
- Bez zmian: działanie serwera, panelu i klienta.

Zakres systemowy: test obejmuje wszystkie trasy sieciowe i wszystkie trasy panelu, w obie strony.

Poprzednie wersje: przeczytany `lumen/engine/emustart/srvadmin.py` z EmustartNXT.
- przeniesione: nic
- pominięte: nic

U innych użytkowników: bez wpływu na program.

### Plan: 8-114 — Drobne naprawy panelu, ustawień i grafik

- Przeładowanie konfiguracji w panelu obejmuje też nazwę serwera i zgodę na rejestrację z internetu. Dotąd zmieniało tylko adresy.
- Gdy połączenie panelu z serwerem zerwie się w trakcie czynności, komunikat o tym nie znika po ponownym połączeniu.
- Panel czeka na odpowiedź serwera najwyżej dwie minuty, potem pokazuje błąd.
- Klient nie zapisuje i nie przyjmuje z serwera uszkodzonego wpisu wyboru serii, kolejności serii ani układu Decka.
- Grafika proszona tylko o wysokość jest od razu wczytywana w tym rozmiarze, więc zajmuje mniej pamięci.
- Bez zmian: wygląd ekranów i zapisane wybory graczy.

Zakres systemowy: jedno miejsce stosujące konfigurację przy starcie i przeładowaniu; jedna kontrola wszystkich ustawień zapisanych jako JSON; jeden dostawca grafik dla całego klienta.

Poprzednie wersje: przeczytany `lumen/engine/emustart/srvadmin.py` z EmustartNXT.
- przeniesione: nic
- pominięte: nic

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-113 — Kolejka pobierania pod przyciskiem Y w TV

- W TV przycisk Y otwiera kolejkę pobierania z menu, z biblioteki i ze strony gry. Dotąd była tylko w Ustawieniach, w dziale „Gry”.
- Podpowiedź na dole ekranu pokazuje „Pobieranie” i liczbę zadań, gdy coś czeka albo trwa.
- Zamknięcie kolejki wraca dokładnie tam, skąd była otwarta.
- Bez zmian: Y w wyborze grafik nadal powiększa, a na klawiaturze ekranowej wpisuje spację. Pozycja w Ustawieniach zostaje.

Zakres systemowy: jedna obsługa w oknie głównym dla wszystkich ekranów TV, ta sama lista zadań co na komputerze.

Poprzednie wersje: przeczytany `lumen/src/renderer/src/tv/TvApp.tsx` z EmustartNXT.
- przeniesione: wejście do zadań z każdego ekranu TV
- pominięte: osobne menu, w którym „Zadania” były jedną z pozycji; wystarczy przycisk

U innych użytkowników: działa od razu; na padach PlayStation i Nintendo podpowiedź pokazuje właściwy przycisk.

### Plan: 8-112 — Pewniejsze pobieranie z GOG i sieć

- Wznowiony dodatek GOG nie skleja się z dwóch wersji pliku. Gdy GOG podmienił plik, pobieranie zaczyna się od nowa.
- Plik gry GOG, którego chwilowo nie da się odczytać, nie jest kasowany. Serwer próbuje jeszcze dwa razy, zanim uzna go za uszkodzony.
- Uszkodzona kopia z jednego serwera GOG nie kończy pobierania; program sprawdza pozostałe serwery.
- Rozmiar starszych gier GOG nie jest zaniżany, gdy część opisu się nie pobrała; zostaje wtedy nieznany.
- Suma pliku ROM nie zapisuje się, gdy plik zmienił się w trakcie liczenia.
- Klient ponawia pytanie, gdy serwer zerwie połączenie przed odpowiedzią, np. przy ponownym uruchomieniu. Polecenia zmieniające dane nadal nie są powtarzane.
- Za duża odpowiedź albo przekroczony czas nie są pobierane drugi raz.
- Pytania o adresy sieciowe nie czekają jedno za drugim.
- Bez zmian: limity rozmiaru plików GOG.

Zakres systemowy: przejrzane wszystkie miejsca pobierania z GOG oraz oba moduły sieci, wspólne dla serwera i klienta.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goglib.py` z EmustartNXT.
- przeniesione: nic
- pominięte: nic

U innych użytkowników: rozpoczęte pobieranie dodatku bez zapisanej wersji zaczyna się od nowa.

### Plan: 8-111 — Pełne nazwy na listach opcji

- Długa nazwa na liście opcji zawija się do następnych linii zamiast kończyć się wielokropkiem. Widać więc, czym różnią się wydania gry.
- Dopisek po prawej, np. „wybrana”, jest widoczny także przy długiej nazwie. Dotąd znikał.
- Bez zmian: wygląd krótkich pozycji, kafelki gier i siatka wyboru serii.

Zakres systemowy: jeden wspólny wiersz listy, więc zmiana działa we wszystkich listach opcji klienta, na komputerze i w TV.

Poprzednie wersje: przeczytany `lumen/src/renderer/src/components/GameOptions.tsx` z EmustartNXT.
- przeniesione: nic
- pominięte: nic

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-110 — Płynność serwera, panelu i klienta

- Ponowny skan ROM-ów zapisuje tylko to, co się zmieniło. Serwer krócej wstrzymuje przez to odpowiedzi dla klientów.
- Sprawdzanie gry GOG czyta dysk bez blokowania bazy serwera.
- Panel serwera nie zbiera zaległych odświeżeń, gdy serwer odpowiada wolno.
- Wyszukiwarka na komputerze szuka po chwili bez pisania; Enter i strzałka w dół szukają od razu.
- Podczas przerw w pobieraniu okładek lista gier odświeża się najwyżej co 30 sekund, jak przy pozostałych grafikach.
- Bez zmian: wynik skanu i wyszukiwania.

Zakres systemowy: przejrzane miejsca, w których serwer trzyma bazę podczas pracy z dyskiem, oraz miejsca odświeżające całą listę gier.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goglib.py` z EmustartNXT.
- przeniesione: nic, stary program nie miał wspólnej blokady bazy
- pominięte: nic

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-109 — Ustawienia gry GOG po aktualizacji i zmianie dodatków

- Po aktualizacji gry i po zmianie dodatków program wykonuje nowe kroki przygotowania z nowej wersji: pliki ustawień, wpisy rejestru i kroki administratora. Dotąd wykonywał je tylko przy instalacji.
- Ustawienia w plikach podmienionych przez aktualizację są wpisywane ponownie.
- Pliki zmienione albo usunięte przez gracza zostają bez zmian.
- Biblioteki potrzebne nowej wersji pobierają się przed podmianą plików gry. Gdy się to nie uda, gra zostaje w starej wersji.
- Aktualizacja w tle nie pokazuje okna zgody Windows. Czekające kroki wykona GRAJ albo „Dokończ przygotowanie”.
- Odinstalowanie cofa także kroki dodane po aktualizacji.
- Bez zmian: instalacja gry, zapisy, gry z ROM-ów.

Zakres systemowy: jedno miejsce przed podmianą plików i jedno po niej, wspólne dla aktualizacji na życzenie, aktualizacji w tle i zmiany dodatków; po awarii resztę kończy uruchomienie gry.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goginstall.py` z EmustartNXT.
- przeniesione: nic, dodatki z innej wersji gry i aktualizacja były tam niedostępne
- pominięte: nic

U innych użytkowników: gry zainstalowane wcześniej też to dostają; lista wykonanych kroków powstaje ze starego skryptu tuż przed aktualizacją.

### Plan: 8-108 — Chowanie do zasobnika także w trybie TV

- Gdy Deck jest włączony, pytanie „Wyjść z EmuStart?” ma przyciski: SCHOWAJ DO ZASOBNIKA, ZAMKNIJ PROGRAM i ANULUJ. Dotąd w trybie TV program dało się tylko zamknąć.
- Schowany program w trybie TV pokazuje Deck i ikonę przy zegarze. Otwarty z powrotem wraca na cały ekran, a Deck znika.
- Zamknięcie okna w trybie TV (Alt+F4) też je chowa, tak jak w widoku okna.
- Start razem z Windows w trybie TV zostaje schowany. Dotąd program zajmował od razu cały ekran.
- Bez zmian: bez włączonego Decka program zamyka się jak dotąd, a Deck nie pokazuje się nad otwartym trybem TV.

Zakres systemowy: jedno okno pytania i jedna funkcja chowania dla ustawień, menu trybu TV, zamknięcia okna, menu nad grą i startu z Windows.

Poprzednie wersje: przeczytane `lumen/src/main/index.ts` i `lumen/src/renderer/src/tv/TvApp.tsx` z EmustartNXT.
- przeniesione: wybór między schowaniem a całkowitym zamknięciem
- pominięte: nic

U innych użytkowników: działa tak samo na każdym komputerze; decyduje włączony Deck.

### Plan: 8-107 — Aktualizacja gry na życzenie

- Strona gry GOG ma przycisk „Zaktualizuj”, gdy serwer ma nowszą wersję. Wcześniej przy domyślnym ustawieniu „Pytaj przed instalacją” gry nie dało się zaktualizować.
- Po sprawdzeniu nowych wersji program podaje tytuły czekających gier i mówi, gdzie jest przycisk.
- Aktualizacje w tle ustępują grze i innym zadaniom, a potem same wracają do pracy. Wcześniej GRAJ czekało na koniec wszystkich.
- Działająca gra albo emulator nie są aktualizowane w trakcie działania; program ponawia próbę później.
- Bez zmian: ustawienie „Nowe wersje gier”, emulatory aktualizowane same, gry z ROM-ów.

Zakres systemowy: jedna funkcja aktualizuje gry, emulatory i dodatki, na życzenie i w tle, więc sprawdzenie działającego programu i przerywanie obejmują wszystkie.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goglib.py` i `goginstall.py` z EmustartNXT.
- przeniesione: informacja o nowszej wersji na stronie gry
- pominięte: nic; aktualizacji zainstalowanych gier tam nie było

U innych użytkowników: działa tak samo na każdym komputerze; bez serwera przycisku nie ma.

### Plan: 8-106 — Wznawianie i usuwanie gier

- Wznowiona instalacja używa folderu, w którym ją zaczęto, także po zmianie folderu gier w Ustawieniach. Wcześniej pobierała wszystko od nowa w nowym miejscu, a stare pliki zostawały bez opieki.
- Przerwaną instalację można usunąć przyciskiem „Usuń pobrane pliki”. Pliki gracza, które były w folderze wcześniej, zostają.
- Odinstalowanie działającej gry od razu mówi, że trzeba ją zamknąć, i niczego nie zmienia. Wcześniej usuwało część plików.
- Program rozpoznaje działającą grę i emulator także na ramdysku.
- Ustawienia Windows sprzed instalacji gry GOG są zapamiętywane przed ich zmianą, więc wracają przy odinstalowaniu także po awarii w trakcie instalacji.
- Stan z „Zapisz i wyjdź” w Dolphinie nie ginie, gdy gra nie mogła wystartować z powodu zajętych zapisów.
- Bez zmian: zwykłe odinstalowanie, anulowanie pobierania, przenoszenie materiałów dodatkowych.

Zakres systemowy: gry GOG, ROM-y, emulatory i dodatki mają wspólne wznawianie i usuwanie; zapamiętywanie obejmuje wpisy gracza i całego komputera.

Poprzednie wersje: przeczytane `lumen/engine/emustart/goginstall.py` z EmustartNXT.
- przeniesione: folder zapamiętany od początku instalacji, usuwanie przerwanej instalacji
- pominięte: nic

U innych użytkowników: działa tak samo na każdym komputerze; gdy dysku z zaczętą instalacją już nie ma, gra pobiera się do bieżącego folderu.

### Plan: 8-105 — Poprawki po przeglądzie kroków 8-101 i 8-102

- Grafiki i serie wybrane dla gier ze Steama zostają na komputerze także po pełnej synchronizacji. Serwer nie zna tych gier, więc nie może ich oddać.
- Po przywróceniu bazy z kopii serwer nie usuwa nieużywanych plików, dopóki nie dostanie zgody w panelu.
- Pierwsze usuwanie wymaga zgody na każdym serwerze, który już przechowuje pliki. Wcześniej pytał tylko wtedy, gdy czekały stare wersje, a resztki przerwanych pobrań znikały bez pytania.
- „Ponów” działa dla nieudanego pobierania GOG także po usunięciu jego resztek: pobieranie zaczyna się wtedy od nowa.
- Sprawdzanie nowej wersji programu i liczenie sum plików nie wstrzymują już usuwania.
- Zgoda na usuwanie jest zapisywana w dzienniku zdarzeń serwera.
- Bez zmian: co jest uznawane za nieużywane, okres ochronny starych wersji, kolekcje.

Zakres systemowy: trzy listy wyborów gracza (grafiki, serie, kolekcje; kolekcje gier Steam serwer przechowuje) oraz wszystkie warunki rozpoczęcia usuwania.

Poprzednie wersje: przeczytane `lumen/engine/emustart/libsync.py` i `emustore.py` z EmustartNXT.
- przeniesione: nic nowego
- pominięte: usuwanie bez zgody

U innych użytkowników: nowy, pusty serwer nadal o nic nie pyta; serwer z plikami zapyta raz.

### Plan: 8-104 — Klient po powrocie serwera i przy nieudanym starcie

- Po każdym powrocie połączenia klient nadrabia wszystko: okładki, ustawienia, zapisy, wybory grafik. Wcześniej po krótkiej przerwie wysyłał same zapisy, a okładki i ustawienia czekały do ponownego uruchomienia.
- Gdy program nie może użyć swojego folderu albo bazy danych, pokazuje powód oraz przyciski „SPRÓBUJ PONOWNIE” i „ZAMKNIJ PROGRAM”. Wcześniej pokazywał pustą bibliotekę, a wejście w osiągnięcia zamykało program.
- Zainstalowane gry zostają na liście także wtedy, gdy połączenie zerwie się w połowie pobierania całej biblioteki. Gry usunięte z serwera znikają dopiero po pobraniu całości.
- Bez zmian: praca bez serwera, odstępy między próbami połączenia, sprawdzanie nowych wersji raz na dobę.
- Testy okien idą osobno dla każdego pliku, bo razem przekraczały limit czasu.

Zakres systemowy: jedna ścieżka nadrabiania dla startu i każdego powrotu połączenia; wszystkie błędy, po których program nie ma na czym działać (folder, baza, lista graczy, dane gracza); pełna lista gier przy zmianie serwera i po przywróceniu jego bazy.

Poprzednie wersje: przeczytane `lumen/engine/emustart/libsync.py` z EmustartNXT.
- przeniesione: usuwanie z listy dopiero po pobraniu całości
- pominięte: pobieranie biblioteki osobno dla każdej platformy

U innych użytkowników: działa tak samo na każdym komputerze; nowa instalacja w niedozwolonym folderze od razu mówi dlaczego.

### Plan: 8-103 — Zadania serwera nie stają i nie dublują się

- „Uruchom teraz” i „Skanuj” wznawiają także wstrzymane zadanie. Wcześniej panel pokazywał sukces, a nic się nie działo.
- Zadanie, które czeka na kolejną próbę, po ręcznym zleceniu rusza od razu.
- „Ponów” na starym, nieudanym zadaniu nie tworzy drugiego, gdy takie samo już czeka. Rusza to czekające.
- Zadanie, którego wyniku nie dało się zapisać (np. pełny dysk), rusza ponownie samo, bez restartu serwera.
- Usunięcie folderu albo nowa platforma w trakcie skanu nie powoduje pominięcia innego folderu lub emulatora.
- Wstrzymanie albo zamknięcie serwera pod koniec pobierania gry GOG nie daje już błędu na dobrze pobranej grze, a dodatki pobierają się dalej.
- Bez zmian: kolejność zadań, terminy dobowe, liczba prób.

Zakres systemowy: wszystkie ręczne akcje panelu, które zlecają zadanie; wszystkie zadania wieloetapowe z listą pozycji (foldery ROM-ów, sprawdzanie i pakowanie emulatorów); oba końce pobierania GOG (gra i dodatki).

Poprzednie wersje: przeczytane `lumen/engine/emustart/goglib.py` (kolejka pobierania) i `lumen/engine/emustart/srvadmin.py` (ponowny skan) z EmustartNXT.
- przeniesione: nic nowego
- pominięte: kolejka tylko w pamięci, bo tutaj zadania przetrwają restart

U innych użytkowników: działa tak samo na każdym serwerze. Zadanie będące w połowie w chwili aktualizacji serwera zaczyna swoją listę od nowa.

### Plan: 8-102 — Serwer znowu usuwa nieużywane pliki, za pierwszym razem po zgodzie

- Codzienne usuwanie nieużywanych plików działa. Wcześniej zadanie kończyło się bez pracy, bo za trwający zapis uznawało także zadania zaplanowane na jutro.
- Wstrzymane albo przerwane pobieranie dalej chroni swoje pliki. Usuwanie czeka wtedy na jego koniec.
- Nowa strona panelu „Nieużywane pliki” (dział „Co robi serwer”): lista starych i usuniętych wersji z rozmiarem oraz przycisk usuwania.
- Serwer, na którym takie pliki już się zebrały, nie usuwa niczego przed zgodą na tej stronie. Potem robi to sam raz na dobę.
- Grę usuniętą z serwera można pobrać ponownie także po usunięciu jej plików. Wcześniej kończyło się to błędem.
- W czasie przygotowywania listy serwer odpowiada klientom.
- Bez zmian: okres, przez który stara wersja jeszcze zostaje; foldery z grami; gry na liście.

Zakres systemowy: wspólna reguła „trwa zapis” dla usuwania plików i weryfikacji magazynu GOG; wszystkie rodzaje pakietów (gry i dodatki GOG, emulatory, rdzenie, BIOS, ROM-y).

Poprzednie wersje: przeczytane `lumen/engine/emustart/emustore.py` z EmustartNXT (zostaje bieżąca i poprzednia wersja, reszta znika od razu).
- przeniesione: nic nowego
- pominięte: usuwanie od razu, bo tutaj stara wersja zostaje na czas trwających pobierań

U innych użytkowników: nowy serwer nie pyta o nic i sprząta sam; pytanie widzi tylko serwer, na którym stare wersje już czekały.

### Plan: 8-101 — Pełna synchronizacja po przywróceniu bazy z kopii

- Po przywróceniu bazy serwera z kopii każdy klient pobiera od nowa listę gier, kolekcje, serie i wybrane grafiki. Wcześniej mógł na stałe pominąć część zmian.
- Kolekcje, serie i własne wybory grafik, których serwer po przywróceniu już nie ma, znikają także z klientów. Zmiany jeszcze niewysłane zostają i trafiają na serwer.
- Bez zmian: treść kopii, pytanie przed przywróceniem, format wymiany danych.

Zakres systemowy: wszystkie cztery strumienie zmian z numerem (`change_log`, `art_choice`, `game_series`, `user_collections`); zapisy gier mają to od początku; ustawienia i sejf kluczy nie używają takich numerów.

Poprzednie wersje: przeczytane `lumen/engine/emustart/libsync.py` z EmustartNXT (lista zmian od podanej chwili).
- przeniesione: numer zmiany oparty na zegarze, który po przywróceniu się nie cofa
- pominięte: nic

U innych użytkowników: działa na każdym serwerze; starszy klient też dostanie wszystkie wpisy, ale nie usunie tych, których serwer już nie ma, dopóki nie zostanie zaktualizowany.

### Plan: 8-100 — Zgoda na urządzenia i konta

- Okno nowego urządzenia zaczyna na „ODRZUĆ” i przez chwilę po pojawieniu się nie przyjmuje decyzji. Czeka, aż klawiatura ekranowa się zamknie.
- Zamknięcie jednego okna oddaje sterowanie temu, które jest jeszcze otwarte.
- Zmiana konta w panelu zapisuje się w całości albo wcale.
- Nowa wersja emulatora jest porównywana z ostatnią zatwierdzoną, a nie z tą, która czeka na zgodę.
- Drobne poprawki sprawdzania kont.

Zakres systemowy: wszystkie okna nad ekranem klienta (wyjście, nowa wersja, zapisy, menu gry, zgoda) oddają sterowanie jedną funkcją; obie klawiatury ekranowe liczone w jednym miejscu; reguła wersji dotyczy wszystkich emulatorów.

Poprzednie wersje: przeczytane `lumen/engine/emustart/srvadmin.py` (zgody, konta) i `emustore.py` (wstrzymane wersje emulatorów) z EmustartNXT.
- przeniesione: nowa wersja emulatora porównywana z używaną, nie z wstrzymaną
- pominięte: nic

U innych użytkowników: działa tak samo na każdym komputerze i serwerze; istniejące konta, urządzenia i wydania emulatorów zostają.

### Plan: 8-99 — Cztery poprawki okien

- Po zamknięciu emulatora otwartego bez gry znika napis „Emulator otwarty”. Dotąd zostawał, a na stronach gier zamiast GRAJ był przycisk ANULUJ.
- „Widoczne systemy” zapisane bez połączenia z serwerem nie odkrywają platform, których w tej chwili nie ma na liście.
- Panel: wpisywany adres i port serwera nie cofa się przy odświeżaniu listy co 2 sekundy.
- Panel: usuwanie klucza IGDB zatrzymuje się na pierwszym błędzie i go pokazuje. Zerwane połączenie nie zamyka już panelu.
- Bez zmian: wygląd okien, zapisane ustawienia, klucze i adres serwera.

Zakres systemowy: sprawdzone wszystkie zadania gracza na pierwszym planie, wszystkie miejsca zapisujące ukryte platformy, formularze panelu odświeżane w tle i polecenia panelu złożone z kilku kroków.

Poprzednie wersje: przeczytane `lumen/src/renderer/src/components/GameOptions.tsx` i `lumen/engine/emustart/srvadmin.py` z EmustartNXT; szukane ukrywanie platform, emulator bez gry i usuwanie klucza IGDB.
- przeniesione: nic, brak odpowiednika tych okien (port był tylko pokazywany, a ustawienia emulatora otwierały listę w programie)
- pominięte: nic

U innych użytkowników: działa tak samo na każdym komputerze; zapisane ustawienia zostają.

### Plan: 8-98 — Skan folderów z grami niczego sam nie usuwa

Gdy folder z grami był chwilowo pusty, na przykład przy odłączonym dysku, skan usuwał z listy jego gry razem z wyborami wersji graczy.

- Gra, której plik zniknął, zostaje na liście razem z wybraną wersją i poprawkami. Gdy plik wróci, wszystko działa jak przedtem.
- Gdy gra ma kilka wersji, domyślnie wybierana jest ta, która ma pliki. Pobieranie wersji bez plików dalej mówi, że brakuje ich na serwerze.
- Panel pokazuje przy folderze liczbę brakujących plików. Przycisk „USUŃ Z LISTY BRAKUJĄCE GRY” z potwierdzeniem usuwa z listy gry, których plików naprawdę już nie będzie.
- Plik przeniesiony albo przemianowany w folderze to nadal ta sama gra; wybór gracza przechodzi na nowe miejsce.
- Plik, który zniknął i wrócił bez zmian, znów można pobrać. Dotąd zostawał oznaczony jako brakujący.
- Gra złożona z wielu plików nie traci części listy, gdy jednego z jej podfolderów nie dało się odczytać.
- Bez zmian: pliki na dysku (serwer nigdy ich nie zmienia), rozpoznawanie gier, usuwanie z listy plików, które nie są grami.

Zakres systemowy: usuwanie wersji gier jest w jednym miejscu skanu i obejmuje pełny skan, skan jednego folderu i jednej platformy.

Poprzednie wersje: przeczytane `lumen/engine/emustart/scanner.py` i `library.py` z EmustartNXT.
- przeniesione: nic nowego
- pominięte: usuwanie gier z listy przy każdym skanie

U innych użytkowników: działa tak samo na każdym serwerze; gry usunięte przez wcześniejsze skany wrócą, gdy skan znajdzie ich pliki.

### Plan: 8-97 — Przerwana aktualizacja gry nie psuje plików

Gdy podmiana plików zatrzymała się w połowie, bo plik był zajęty, następna próba zaczynała pobieranie od nowa, nie pamiętając o poprzedniej. Gdy i ona się przerwała, po restarcie program mógł wstawić niepełny plik i uznać grę za zaktualizowaną.

- Zaczęta podmiana jest zawsze kończona przed nową aktualizacją tej samej gry, emulatora albo dodatków.
- Przed dokończeniem program sprawdza sumę kontrolną każdego przygotowanego pliku. Gdy któraś się nie zgadza, niczego nie wstawia, a brakujące i niepełne pliki pobierze następna aktualizacja.
- Aktualizacja podmienia też pliki oznaczone „tylko do odczytu”.
- Resztki po przerwanej aktualizacji są usuwane przed liczeniem wolnego miejsca, więc nie powodują odmowy z powodu braku miejsca.
- Kończenie aktualizacji przy starcie programu pokazuje, co robi i ile już sprawdzono.
- Bez zmian: pliki ustawień gracza i zapisy gry, wznawianie pierwszej instalacji, wybór „Pytaj przed instalacją”.

Zakres systemowy: gry, emulatory, pliki BIOS i dodatki aktualizują się jedną wspólną ścieżką, a kończenie po restarcie i przed nową próbą to teraz ta sama funkcja.

Poprzednie wersje: przeczytane `emustart/updater.py` i `lumen/engine/emustart/clientdist.py` z EmustartNXT.
- przeniesione: nic, tam plików gry nie aktualizowano na miejscu
- pominięte: nic

U innych użytkowników: działa tak samo na każdym komputerze; aktualizacja przerwana w starszej wersji programu zostanie sprawdzona i dokończona albo pobrana od nowa.

### Plan: 8-96 — Nowa wersja programu: szybkie pobieranie i widoczny postęp

Po „Sprawdź nową wersję serwera” panel długo nic nie mówił. Samo sprawdzenie trwa poniżej sekundy; resztę czasu zajmowało ciche pobieranie, zapisywane po 512 bajtów, więc na wolniejszym dysku bardzo wolne.

- Pobierane pliki są odbierane i zapisywane większymi porcjami. Dotyczy każdego pobierania serwera i klienta, nie tylko nowych wersji.
- Pod przyciskiem w panelu widać etap i pasek: szukanie nowej wersji, pobieranie serwera, potem klienta, z numerem wersji i liczbą megabajtów. Na końcu godzina sprawdzenia i wynik.
- Te same nazwy etapów widać na dolnej belce i w zakładce „Zadania”.
- Bez zmian: jedno kliknięcie sprawdza i pobiera, instalacja serwera dalej czeka na zgodę, sprawdzanie podpisu i sumy kontrolnej.

Zakres systemowy: serwer i klient odbierają odpowiedzi jedną wspólną funkcją, więc poprawka jest w jednym miejscu.

Poprzednie wersje: przeczytane `emustart/updater.py`, `emustart/srvadmin.py` i `lumen/engine/emustart/clientdist.py` z EmustartNXT.
- przeniesione: odbiór dużymi porcjami; pasek postępu pobierania w panelu
- pominięte: osobny przycisk „Pobierz” po sprawdzeniu (jedno kliknięcie dalej robi obie rzeczy)

U innych użytkowników: działa tak samo na każdym serwerze; pierwsza aktualizacja do tej wersji pobiera się jeszcze po staremu.

### Plan: 8-95 — Wybór widocznych serii: szukanie, więcej miejsca i odzyskiwanie wyboru

Lista serii była wąską kolumną bez szukania, a „Pokaż wszystkie” i „Ukryj wszystkie” kasowały cały wybór bez pytania i bez powrotu.

- Okno wyboru serii zajmuje prawie cały ekran i ma kilka kolumn, licznik widocznych i pole szukania. Na telewizorze szukanie otwiera klawiaturę ekranową.
- „Pokaż wszystkie” i „Ukryj wszystkie” pytają dwa razy; na start zaznaczone jest „Anuluj”.
- „Zapamiętaj ten wybór” i „Przywróć zapamiętany”. Program sam zapamiętuje też wybór sprzed zmiany wszystkich serii i pozwala ją cofnąć.
- Po „Ukryj wszystkie” i zaznaczeniu wybranych serii nowe serie zostają ukryte. Dotąd zaznaczenie jednej wyłączało tę zasadę, więc każda seria, która doszła później, sama się pokazywała. Okno mówi, co się stanie z nowymi seriami.
- Zapamiętany wybór jest ustawieniem gracza, więc działa na wszystkich jego komputerach i wchodzi do kopii serwera.
- Odpowiedź na `--version` w kliencie i panelu jest zapisywana od razu: czasem ginęła przy zamykaniu programu, co zatrzymywało przygotowanie wydania.
- Bez zmian: co robi ukrycie serii, pozostałe okna wyboru, serie i kolekcje gier.

Zakres systemowy: jedyne miejsce, które zmienia cały wybór serii, to to okno; każda taka zmiana idzie przez jedną funkcję, która najpierw zapamiętuje poprzedni wybór.

Poprzednie wersje: przeczytane `lumen/src/renderer/src/screens/Settings.tsx` z EmustartNXT.

- Wybór widocznych serii: nie było, stary program przypinał grupy i pokazywał stan serii z IGDB.
- Szukanie na liście: brak odpowiednika.

U innych użytkowników: działa od razu, bez ustawień; dotychczasowy wybór zostaje.

### Plan: 8-94 — Lista zadań w panelu nie zamiera po sprawdzeniu wersji

Serwer wpisuje do zadania pobieraną wersję („wersja 0.1.956”), a kontrakt fazy dopuszczał tylko małe litery, cyfry i podkreślnik. Panel odrzucał wtedy całą listę zadań: pokazywał stary stan, a przycisk instalacji nowej wersji pojawiał się dopiero po ponownym otwarciu panelu.

- Faza zadania dopuszcza też spację i kropkę. Zapisane już zadania stają się od razu czytelne, bez zmian w bazie.
- Serwer nie zapisuje fazy spoza kontraktu: zadanie traci najwyżej opis kroku, a lista działa dalej.
- Panel: po zamknięciu okna z pytaniem klawiatura działa także wtedy, gdy tabela w tym czasie się odświeżyła.
- Bez zmian: przebieg zadań, wygląd panelu, sposób pobierania i sprawdzania wydań.

Zakres systemowy: jedna reguła `api::valid_job_phase` dla listy zadań, kanału zdarzeń i zapisu w bazie, więc dotyczy wszystkich rodzajów zadań.

Poprzednie wersje: przeczytane `lumen/src/main/core/jobs.ts` z EmustartNXT.

- Opis kroku przy zadaniu: przeniesiony, jest w panelu od dawna.
- Ograniczenie znaków w opisie: nie było, opis trafiał na ekran bez sprawdzania.

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-93 — Jedno stałe menu biblioteki i pełne tytuły pod plakatami

Menu wchodziło w głąb: „Serie” i „Ulubione” były osobno w każdej kategorii, więc seria z kilku platform wyglądała na niepełną. Na plakatach wydań tej samej gry nie było widać, które jest które.

- Menu ma stały układ: Wszystkie gry, Serie, Kolekcje, Ulubione, PC, Konsole, Komputery, Arcade.
- Na pulpicie menu jest zawsze widoczne. Kategoria pokazuje swoje gry i rozwija pod sobą platformy.
- W TV są te same pozycje. Po wejściu w kategorię pierwszy kafelek to na przykład „Wszystkie konsole”.
- „Serie”, „Kolekcje” i „Ulubione” obejmują całą bibliotekę. Do zawężenia służy nowy filtr „Platforma” w oknie filtrów.
- Nad grami zawsze widać miejsce, na przykład „Serie › Nazwa serii”.
- Na pulpicie pod plakatem jest tytuł gry, do dwóch linii. Za długi jest skracany w środku, więc nazwa wydania na końcu zostaje.

Zmiana nie dotyczy Decka, ukrywania platform i serii ani układu samych serii.

Zakres systemowy: menu pulpitu i TV, okno filtrów, pasek założonych filtrów, eksport ulubionych i loga pozycji menu korzystają z jednego opisu miejsc.

Poprzednie wersje: przeczytane `lumen/src/renderer/src/lib/nav.ts`, `screens/Nav.tsx`, `App.tsx` i `components/Poster.tsx` z EmustartNXT.

- Kolekcje i Ulubione na tym samym poziomie co PC i Konsole: przeniesione.
- Tytuł pod plakatem: przeniesiony.
- Pierwsza pozycja „Wszystkie” w kategorii: przeniesiona, z nazwą kategorii.
- Zakładki u góry i przypinanie: pominięte, menu jest z boku i zawsze widoczne.
- „Ostatnio grane” jako miejsce: pominięte, jest w sortowaniu i w Decku.

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-92 — Panel serwera: osiem działów z zakładkami

Menu panelu miało siedemnaście pozycji, a jedna sprawa bywała w kilku miejscach.

- Menu ma osiem działów: Gracze i urządzenia, Foldery z grami, GOG, Emulatory, Serie i daty gier, Co robi serwer, Kopie zapasowe, Ustawienia.
- Dział z kilkoma stronami ma zakładki u góry. Liczbę próśb o dostęp widać w menu i na zakładce.
- „Gry GOG” i „Nowe wersje GOG” są jedną listą. Ma wyszukiwanie, filtry, pobieranie, naprawę plików i usuwanie z serwera.
- „Ustawienia serwera” są podzielone na trzy zakładki: Serwer, Logowanie Google, Jak często sprawdzać.
- Zakładki działają myszą, klawiszem Tab i strzałkami.

Zmiana nie dotyczy tego, co robią przyciski, ani API serwera.

Zakres systemowy: przejrzane wszystkie strony panelu i wszystkie teksty, które odsyłają do działu po nazwie.

Poprzednie wersje: przeczytany dotychczasowy panel (`admin/ui/qml/AdminMain.qml`, `admin/ui/qml/UpdatesPage.qml`).

- Wszystkie strony i przyciski: przeniesione.
- Osobna tabela gier GOG: pominięta, jej funkcje są na wspólnej liście.

U innych użytkowników: działa od razu, bez ustawień.

### Plan: 8-91 — Wydanie bez serii bierze ją z gry podstawowej

Wydania rocznicowe, dodatki i dema często nie mają serii w danych serwisu. Program szukał jej tylko po pełnym tytule albo po samym jego początku.

- Tytuł jest skracany od końca, część po części, i porównywany z pełnymi tytułami gier o znanej serii. Najdłuższe dopasowanie wygrywa. Do samej pierwszej części tytułu skracane są tylko wydania, np. „Edition” albo „Remastered”.
- Demo liczy się jako ta sama gra: bierze jej serię, ale samo nie tworzy z nią kafelka serii.

Zmiana nie dotyczy gier, które mają serię od serwisu albo od gracza.

Zakres systemowy: reguła jest jedna dla wszystkich platform. Porównany cały układ serii przed zmianą i po niej.

Poprzednie wersje: przeczytane `pylinks/services/series.py` z PyLinksWeb i `emustart/emustart/igdbseries.py` z EmustartNXT.

- Seria gry bazowej dla wydania wskazanego przez serwis: przeniesiona wcześniej, bez zmian.
- Szukanie gry bazowej po tytule: nie było.

U innych użytkowników: działa bez ustawień i bez ponownego pobierania danych.

### Plan: 8-90 — Serie bez podserii, każda gra we własnej serii

Podserie dzieliły duże serie na wiele małych kafelków. Składanki i gry z gośćmi trafiały też do serii swoich gości.

- Podseria z nazwą serii w swojej nazwie znika, a jej gry leżą wprost w serii.
- Podseria o innej nazwie ma własny kafelek na liście serii.
- Seria z dwiema markami w nazwie zostaje podserią w obu. Marka, która nie ma innych gier, nie dostaje osobnego kafelka.
- Składanka i gra z gośćmi są tylko we własnej serii. Druga seria obejmuje grę wtedy, gdy jej nazwa jest w tytule gry.
- Seria z jedną grą nie ma kafelka, więc taka gra trafia do serii nadrzędnej.

Zmiana nie dotyczy kolekcji, serii ustawionych ręcznie, ukrytych serii ani kolejności gier. Dane na serwerze zostają bez zmian.

Zakres systemowy: układ serii powstaje w jednym miejscu klienta, z którego korzystają pulpit, TV, Deck i strona gry. Porównany cały układ serii przed zmianą i po niej.

Poprzednie wersje: przeczytane `deck/series_order.py` z PyLinksDeck, `pylinks/services/series.py` z PyLinksWeb i `emustart/emustart/igdbseries.py` z EmustartNXT.

- Jeden poziom serii bez podserii: przeniesione, poza seriami dwóch marek.
- Marka ważniejsza od serii: pominięte, bo składanki trafiałyby do cudzych serii.
- Jedna seria na grę: pominięte, bo gra dwóch marek należy do obu.

U innych użytkowników: działa bez ustawień i bez ponownego pobierania danych.

### Plan: 8-89 — Logo platformy na plakacie zamiast napisu

Na plakacie gry w serii i kolekcji platforma była podana skrótem, np. „PSX”.

- W tym miejscu jest pasek szerokości plakatu z logo platformy, tym samym co w menu.
- Tak samo na plakacie bez okładki, w każdym widoku biblioteki.
- Platforma bez logo albo z logo jeszcze niepobranym ma dotychczasowy napis.
- Kafelek serii i kolekcji zachowuje nazwę i liczbę gier.

Zmiana dotyczy widoku na pulpicie i w TV. Deck zostaje bez zmian.

Zakres systemowy: plakat gry rysuje jeden wspólny element, używany na pulpicie i w TV, więc zmiana jest w jednym miejscu. Sprawdzone też kafelki serii i menu platform: nie mają skrótu platformy.

Poprzednie wersje: przeczytany w `EmustartNXT` plik `lumen/src/renderer/src/components/Poster.tsx`.

- Oznaczenie platformy na plakacie: brak odpowiednika, plakat pokazywał tylko stan gry i liczbę płyt.

U innych użytkowników: działa bez ustawień, loga pobiera klient tak jak dotąd do menu.

### Plan: 8-88 — Panel serwera: zrozumiałe nazwy, kolory i potwierdzenia

W panelu trudno było odgadnąć, co robi przycisk, a część usuwania działała od pierwszego kliknięcia.

- Działy mają nowe nazwy, a pod nagłówkiem każdego jest jedno zdanie, do czego służy.
- Przyciski, stany, zadania i komunikaty są opisane zwykłym językiem. Znikają słowa „GC”, „build”, „chunk” i „indeksowanie”, a stan urządzenia i rola konta są po polsku.
- Zielony przycisk to główna czynność działu albo wybrana opcja. Usuwanie i odbieranie dostępu ma ciemny przycisk z czerwoną ramką.
- Potwierdzenie jest osobnym oknem, które mówi, co zniknie, a co zostanie. Na początku zaznaczone jest ANULUJ, więc podwójne kliknięcie niczego nie usuwa. Potwierdzenie nie czeka już po przejściu do innego działu.
- Okno pojawia się także tam, gdzie go nie było: przy odbieraniu dostępu urządzeniu, wyłączaniu konta, odłączaniu konta Google, usuwaniu danych Google i pobieraniu wielu gier naraz.
- Ustawienia są zdaniami z jednostką, bez nazw technicznych. Kolumny mieszczą się w oknie.
- To, co serwer sam pobiera z GOG, wybiera się w jednym miejscu, z trzech opcji. Dotąd wyłączenie i włączenie zmieniało „tylko aktualizacje” na „wszystkie gry”.
- Kod dostępu pokazuje nazwę konta zamiast jego numeru.

Zmiana nie dotyczy układu menu (następny krok), działania zadań, uprawnień, nazw poleceń w `es-admin-cli` ani adresów API. Żadna funkcja nie znika.

Zakres systemowy: sprawdzone wszystkie 17 działów panelu, wszystkie przyciski działów i wierszy, wszystkie potwierdzenia, nazwy zadań i faz wspólne z dziennikiem serwera oraz opisy ustawień wspólne z `es-admin-cli`.

Poprzednie wersje: przeczytane w `EmustartNXT` pliki `emustart/web/server.html` i `emustart/web/server.js`.

- Opis pod nagłówkiem działu i pytanie przed usunięciem: przeniesione.
- Oznaczenie przycisku usuwania dopiero po najechaniu myszą: pominięte, tu jest widoczne od razu.
- Edycja grafik i opisów, motywy oraz wymagane ustawienia emulatorów na serwerze: pominięte, nie dotyczą tej zmiany.

U innych użytkowników: działa bez ustawień. Zapisane wartości ustawień się nie zmieniają.

### Plan: 8-87 — Nowa paleta, nowe loga w menu i okno filtrów na środku

Loga kategorii miały ten sam krój i kolor, więc trudno było je odróżnić. Jeden żółty kolor oznaczał naraz przycisk, nagłówek, zaznaczenie i postęp.

- Kolory główne to zielony `#11AC31` i purpurowy `#AC118C`, a akcenty to pomarańczowy `#F98F06` i niebieski `#066CF9`. Leśne tło i kolory tekstu zostają.
- Każdy kolor ma jedną rolę: zielony to główny przycisk i wybrana pozycja, purpurowy to przyciski drugorzędne i otwarty dział, pomarańczowy to ramka fokusu i nagłówki, niebieski to postęp.
- Zaznaczony przycisk ma pomarańczową ramkę na zewnątrz, z odstępem, żeby była widoczna na każdym kolorze.
- Wszystkie dotychczasowe obrazki pozycji menu są usunięte. Zastępuje je 20 log: każda kategoria ma własny krój i kolor, a „Wszystkie”, „Ulubione” i „Serie” mają na belce nazwę kategorii.
- GOG pokazuje w menu swoje prawdziwe logo, to samo co w Decku.
- Kolekcja bez okładki pokazuje logo „Kolekcje”.
- Filtry otwierają się w oknie na środku ekranu i mają większe litery. „Pokazuj gry” jest na górze listy.
- Z filtrów znikają „Ukryte platformy” i „Kolejka pobierania”, bo nie zawężają listy gier. Platformy włącza się w Ustawieniach, w „Widocznych systemach”. Kolejka jest w Ustawieniach w dziale „Gry”, a na pulpicie także w lewym panelu, jak dotąd.
- Klawisz Tab przechodzi przez pola formularzy, a nie tylko przez przyciski: z nazwy gracza na hasło, potem na przyciski. Dotyczy każdego formularza klienta. W oknie nałożonym na ekran Tab nie wychodzi na przyciski pod spodem.
- W widoku TV kursor myszy jest nadal ukryty, ale pojawia się po ruszeniu myszą i znika po 3 sekundach bez ruchu.

Zmiana nie dotyczy układu pozostałych ekranów, działania filtrów i kolejki, znaku programu, tła salonu gier, ilustracji gatunków na kafelkach serii ani log platform.

Zakres systemowy: sprawdzone wszystkie użycia kolorów motywu w kliencie i w panelu serwera, kolory wpisane w teście pada, tokeny marki i wszystkie pozycje menu na obu poziomach. Sprawdzone też wszystkie wejścia do kolejki i do ukrytych platform, wszystkie pola tekstowe klienta i panelu oraz wszystkie okna z przyciskami.

Poprzednie wersje: przeczytane w `EmustartNXT` pliki `lumen/src/renderer/src/styles.css`, `lumen/src/renderer/src/tv/TvFilters.tsx`, `lumen/src/renderer/src/screens/Group.tsx` i `lumen/src/main/art/artSync.ts`.

- Osobne role dla przycisku głównego, zwykłego, włączonego i ostrzeżenia: przeniesione jako zasada, bez kolorów.
- Akcent zmieniający się z grafiką gry: pominięte, paleta jest stała.
- Loga kategorii: nie było, grupy miały grafiki z serwisów.
- Okno filtrów na środku, bez kolejki i ukrytych platform: przeniesione.
- Liczba pasujących gier w oknie i przycisk „Pokaż gry”: pominięte, liczbę pokazuje biblioteka, a okno zamyka B.

U innych użytkowników: działa bez ustawień. Własne loga platform wgrane przez gracza nadal mają pierwszeństwo.

### Plan: 8-86 — Porządki po audycie

- Cofnięcie wersji emulatora zapisuje się w całości albo wcale. Dotąd błąd w połowie mógł zostawić emulator z inną wersją w magazynie, a inną na liście.
- Programy pomocnicze do archiwów i grafik dostają argumenty z jednej wspólnej funkcji. Usunięte są dwie jej kopie, z których jedna źle zapisywała ścieżkę zakończoną ukośnikiem.
- Rozmiary w panelu i na pasku zadań są liczone jak w pozostałych miejscach programu: 1 GB to miliard bajtów.
- Usunięty kod, z którego nic nie korzystało.

Zmiana nie dotyczy zasad zatwierdzania emulatorów ani pobierania plików.

Zakres systemowy: sprawdzone wszystkie miejsca budujące wiersz poleceń, wszystkie miejsca pokazujące rozmiar i wszystkie funkcje używane tylko w testach.

Poprzednie wersje: przeczytany w `EmustartNXT` plik `emustart/emustart/savesync.py`; porządki dotyczą tylko obecnego programu.

- Zasady z poprzednich wersji: brak odpowiednika.

U innych użytkowników: działa bez ustawień. Liczby w panelu są o kilka procent większe niż dotąd, a pliki te same.

### Plan: 8-85 — Zapisy gier osobno dla każdego serwera i gracza

Folder zapisów na komputerze nosił nazwę loginu. Dwa serwery z takim samym loginem dzieliły więc jeden folder i jeden stan synchronizacji.

- Zapisy, stany i ustawienia emulatorów leżą w `saves/gracz_<serwer>_<id gracza>`. Nazwa pochodzi z identyfikatorów serwera i konta, a nie z loginu.
- Dotychczasowy folder jest kopiowany przy pierwszym połączeniu z serwerem i zostaje na dysku jako kopia zapasowa. Postęp widać w zadaniu wysyłania zapisów.
- Stary folder przejmuje tylko jeden gracz. Drugi gracz o tym samym loginie zaczyna od zapisów ze swojego serwera.
- Przerwane kopiowanie zaczyna się od nowa. Nieudane zostawia grę na starym folderze, a program mówi dlaczego.
- Bez połączenia gra używa ostatnio znanego folderu gracza.
- Serwer nie nadaje nowemu kontu numeru, który miało konto usunięte. Dzięki temu nowy gracz nie trafi na folder poprzedniego.
- Kopia powiązań grafik rozpoznaje właściciela po identyfikatorze konta.

Zmiana nie dotyczy zapisów na serwerze, ich historii ani wyglądu ekranów.

Zakres systemowy: sprawdzone wszystkie miejsca z nazwą właściciela zapisów: foldery, stan synchronizacji, wybrany slot, dzienniki zapisów GOG, ostatnie ustawienia emulatorów, ustawienia startowe nowego gracza, zmiana serwera i kopia grafik.

Poprzednie wersje: przeczytane w `EmustartNXT` pliki `emustart/emustart/savesync.py` i `emustart/emustart/savemigrate.py`.

- Osobny folder na konto i kopia przed podmianą: przeniesione wcześniej, tu zmienia się tylko nazwa folderu.
- Łączenie zapisów zgodnych rdzeni z `savemigrate.py`: pominięte, nie dotyczy tej zmiany.
- Rozróżnienie serwerów w nazwie folderu: nie było.

U innych użytkowników: działa bez ustawień. Kopia zajmuje tyle miejsca, ile dotychczasowe zapisy.

### Plan: 8-84 — Klient bez IGDB, własne loga kategorii i serie w każdej kategorii

Serwer pyta IGDB za wszystkich graczy, a klient nadal pytał sam tym samym kluczem. Razem przekraczały limit 4 zapytań na sekundę.

- Klient nie łączy się z IGDB: znika szukanie serii, okładek i teł jego kluczem oraz pole klucza w ustawieniach. Serie, opisy, okładki i tła z IGDB podaje serwer. Gry ze Steama klient nadal rozpoznaje w Wikidacie, która klucza nie wymaga.
- Klucz IGDB zapisany w kliencie i w sejfie jest usuwany przy aktualizacji. Klucz w panelu serwera zostaje. Wybrane wcześniej grafiki z IGDB zostają.
- Kategorie w menu mają loga w formacie log platform: szeroki obrazek z nazwą kategorii. „Ulubione” dostają własne logo.
- Pierwsza pozycja wewnątrz kategorii pokazuje logo „Wszystkie”, a nie powtórzony obrazek kategorii.
- „Serie” są także w PC, Konsolach, Komputerach i Arcade, z seriami gier tej kategorii.
- Ustawienia mają przycisk ponownego szukania serii.

Zmiana nie dotyczy kolejności pozostałych serwisów z grafikami ani listy ukrytych serii.

Zakres systemowy: sprawdzone wszystkie miejsca klienta z IGDB (serie, grafiki, okno wyboru grafik, klucze, sejf) i wszystkie widoki z obrazkami kategorii (TV, pulpit, Deck).

Poprzednie wersje: przeczytane w `EmustartNXT` pliki `emustart/emustart/art_sources.py` i `emustart/emustart/igdbseries.py`.

- Klucz IGDB po stronie serwera i jeden limit zapytań dla grafik i serii: przeniesione.
- Szukanie w IGDB własnym kluczem gracza: pominięte, IGDB pyta tylko serwer.
- Loga kategorii z nazwą i serie wewnątrz kategorii: nie było.

U innych użytkowników: działa bez ustawień. Bez klucza IGDB w panelu serie pochodzą z Wikidaty, a grafiki z pozostałych serwisów.

### Plan: 8-83 — Zadania serwera na żądanie, świeża lista emulatorów i spokojniejsze IGDB

Po aktualizacji serwer czekał z nową listą emulatorów do nocy, a zaplanowanego zadania nie dało się uruchomić z panelu.

- Po zmianie wersji programu serwer od razu sprawdza emulatory i rdzenie. Dotąd czekał na codzienną porę.
- Każde zadanie czekające na swoją godzinę ma w panelu przycisk URUCHOM TERAZ.
- Czas trwania zadania liczy się od jego uruchomienia, a nie od pojawienia się na liście.
- Pobieranie nowej wersji programu pokazuje znaleziony numer i postęp w MB.
- IGDB: odstęp zapytań 350 ms zamiast 300 ms, a po odpowiedzi „za dużo zapytań” serwer czeka minutę i pyta dalej. Taka odpowiedź nie liczy się do nieudanych prób.
- Serwer pobiera z IGDB także tła gier, gdy gra nie ma tła z innego źródła. Klient używa ich jako zapasowych, tak jak okładek.

Zmiana nie dotyczy zatwierdzania nowych wersji emulatorów samodzielnych ani godzin zaplanowanych zadań.

Zakres systemowy: sprawdzone wszystkie rodzaje zadań serwera, wszystkie zadania kolejkowane przy starcie i oba miejsca pytające IGDB.

Poprzednie wersje: przeczytane w `EmustartNXT` pliki `emustart/emustart/srvadmin.py` i `emustart/emustart/art_sources.py`.

- Uruchamianie pracy przyciskiem w panelu: przeniesione, jako jeden przycisk dla wszystkich zadań.
- Wspólny limit zapytań IGDB: przeniesione.
- Sprawdzanie emulatorów po zmianie wersji serwera: nie było.

U innych użytkowników: działa bez ustawień. Bez klucza IGDB serwer nie pobiera teł.

### Plan: 8-82 — Zapisy gier w kopii zapasowej i poprawki po audycie

Audyt całego repozytorium znalazł brak zapisów gier w kopii zapasowej serwera i kilka mniejszych rzeczy.

- Kopia zapasowa: do folderu wybranego w panelu trafiają też pliki zapisów gier, w podfolderze `zapisy-<numer serwera>`. Kopiowane są tylko nowe pliki. Zbędne znikają po 30 dniach. Panel mówi, co jest w kopii i jak ją przywrócić.
- Zgubione zapisy: klient raz po uruchomieniu pyta serwer o wszystkie swoje zapisy i dosyła pliki, których serwer nie ma. Dotąd wysyłał je dopiero po zmianie zapisu. Zgubiony plik nie liczy się dwa razy do limitu konta.
- Wybór grafiki: szukanie najbliższego tytułu nie pyta serwisu, który właśnie odmówił.
- Pobieranie grafik: przerwa zgłoszona w kroku porzuconej rundy jest pamiętana.
- Test pilnuje pełnej listy funkcji serwera dostępnych tylko dla administratora.
- Obie paczki mają plik `LICENCJE.txt` z licencjami użytych bibliotek i nie mają wtyczek Qt dla programistów.
- Usunięte nieużywane funkcje oraz odczyt wyboru źródła opisu, którego nic nie zapisywało. Kolejność źródeł opisu bez zmian.

Zmiana nie dotyczy kolejności serwisów z grafikami ani samej kopii bazy. Tabela `description_choice` zostaje pusta w bazie.

Zakres systemowy: sprawdzone wszystkie foldery danych serwera. Poza kopią zostają gry, emulatory i grafiki, bo serwer pobiera je ponownie, oraz sekrety. Sprawdzone oba miejsca wysyłające zapisy, wszystkie szukania w oknie grafik i obie paczki.

Poprzednie wersje: przeczytany w całości `emustart/emustart/acctbackup.py` z `EmustartNXT`.

- Zapisy w kopii robionej samoczynnie raz dziennie: przeniesione, jako wspólny folder plików zamiast ZIP-a na konto, bo zapisy są już podzielone na niepowtarzające się części.
- Kopia tylko przy zmianie: przeniesione, kopiowane są same nowe pliki.
- Przywracanie konta z panelu i przeglądanie plików konta: pominięte, przywraca się całą bazę i folder zapisów.
- Dosyłanie zgubionych zapisów, plik licencji: nie było.

U innych użytkowników: działa bez ustawień. Bez wybranego folderu zapisy nie są kopiowane, a panel to mówi.

### Plan: 8-81 — Przerwa jednego serwisu z grafikami nie zatrzymuje pozostałych

Zgłoszenie użytkownika: prośba iiDB o przerwę nie może wstrzymywać szukania grafik w innych serwisach. Samo szukanie ma osobną przerwę dla każdego serwisu od 7-36, ale inne części programu nadal czekały.

- Pobieranie plików: odmowa albo awaria jednego serwisu odkłada tylko jego pliki. Dotąd stawały pliki ze wszystkich serwisów do końca rundy.
- Nowe gry i nowe poprawki: gdy runda czeka już tylko na przerwę albo pyta tylko serwis dodatkowy, zaczyna się nowa runda i pyta pozostałe serwisy od razu. Dotąd czekała na koniec starej.
- Serie gier: rozpoznawanie rusza także w czasie przerwy serwisu z grafikami.
- Przerwa jest pamiętana między rundami i osobno dla każdego serwisu. Koniec krótszej przerwy nie kasuje dłuższej. Nowy klucz kasuje wszystkie.
- Wybór grafiki dla gry: gdy jeden serwis prosi o przerwę, a pozostałe nie rozpoznały gry, program szuka najbliższego tytułu w pozostałych. Dotąd kończył na komunikacie o przerwie.

Zakres systemowy: sprawdzone wszystkie miejsca, które obsługują odmowę serwisu: runda grafik, pobieranie plików, wybór grafiki, animowane tła, serie gier, sklep Steam. Animowane tła i sklep Steam mają już osobne przerwy i zostają bez zmian.

Poprzednie wersje: `emustart/art_sources.py`, `emustart/consoles.py` i `emustart/logos.py` starego EmuStartu.

- Ponowienie po odmowie: przeniesione wcześniej, z czasem podanym przez serwis zamiast stałych 10 minut.
- Przerwa osobna dla każdego serwisu: brak odpowiednika. Stary program odkładał całą konsolę.

U innych użytkowników: działa tak samo przy każdym zestawie kluczy, także z jednym serwisem.

### Plan: 8-80 — poprawki po przeglądzie kroków 8-64…8-79

Przegląd całości przed wydaniem. Usterki powstały w tych krokach, więc nie ma ich w żadnym wydaniu. Wyjątkiem jest liczenie miejsca przy wznowionej instalacji, które było błędne już wcześniej.

- Po zakończeniu połączenia z serwerem (np. unieważnione urządzenie) wstrzymane i czekające zadania znikają z kolejki. Wcześniej blokowały ponowne łączenie do restartu programu.
- Eksport do Batocery zatrzymuje się wtedy, zamiast pobierać po numerach gier z poprzedniego serwera.
- Pobieranie opisów Steam rusza po ponownym połączeniu. Wcześniej mogło stanąć do restartu.
- Opisy Steam: zawsze jedno pytanie naraz. Wcześniej co 30 sekund mogła ruszyć następna, równoległa seria pytań.
- melonDS: klawisz pauzy albo przyspieszenia zmieniony w emulatorze zostaje. Wcześniej wracał po zamknięciu.
- ares otwarty bez gry nie używa folderu zapisów ostatniej gry.
- Wznowiona instalacja i eksport liczą tylko brakujące miejsce na dysku, bez części już pobranych.
- Błąd serwera przy planowaniu eksportu jest pokazywany, a nie liczony jako gra bez plików.
- README opisuje funkcje z kroków 8-64…8-79.

Zakres systemowy: sprawdzone wszystkie prace, które przeżywają koniec połączenia: kolejka gier, eksport, opisy Steam, emulatory, grafiki, serie i klucze; wszystkie cztery miejsca sprawdzające wolne miejsce oraz wszystkie ustawienia wpisywane emulatorom na czas gry.

Poprzednie wersje: przeczytany `jobs.ts` z Lumena.

- Zadania po utracie konta: brak odpowiednika, Lumen miał jeden serwer i jedno konto.

U innych użytkowników: działa bez ustawień.

### Plan: 8-79 — Dłuższy limit czasu testów w sprawdzaniu pamięci

Testy uruchamiające cały serwer zajmują w sprawdzaniu pamięci (ASan) 44–54 s przy limicie 60 s. Na wolniejszej maszynie CI trzy z nich przekroczyły limit, choć w programie nie było błędu.

- W budowaniu z ASan limit jednego testu wynosi 180 s. W pozostałych budowaniach zostaje 60 s.

Zakres systemowy: jedno miejsce ustala limit dla wszystkich testów, więc zmiana obejmuje każdy z nich.

Poprzednie wersje: przeczytane `lumen.yml`, `vitest.config.mts` i `conftest.py` z `EmustartNXT`.

- Dłuższy limit jednego testu w CI niż na komputerze (30 s w `lumen.yml`): przeniesione jako osobny limit dla ASan.
- Sprawdzanie pamięci (ASan): nie było.

U innych użytkowników: bez zmian, program się nie zmienia.

### Plan: 8-78 — Skróty pada w pozostałych emulatorach

Select z drugim przyciskiem działał tylko w RetroArchu, DuckStation, PCSX2, Dolphinie, PPSSPP i częściowo w Xenii. W pozostałych emulatorach działało samo wyjście z gry przez Home.

- Zapis i wczytanie stanu, pauza, zrzut ekranu i przyspieszenie: ares, Flycast, melonDS (bez zrzutu), MAME, mGBA, Snes9x (staje sam, gdy otwiera się menu).
- Zapis i wczytanie stanu, pauza i zrzut ekranu: Azahar.
- Pauza, zrzut ekranu i przyspieszenie: Eden i Citron. Pauza i zrzut ekranu: RPCS3 (także nagrywanie), shadPS4 i xemu. Zrzut ekranu: Cemu.
- Menu pod przyciskiem Home pokazuje zapis i wczytanie stanu wszędzie tam, gdzie emulator je ma.
- RPCS3 i xemu mają zapis stanu, ale skrót go nie używa: w pierwszym zapis zamyka grę, w drugim leży na dysku wspólnym dla wszystkich gier.
- Vita3K nie ma ani zapisu stanu, ani pauzy. Zostaje samo menu z wyjściem z gry.
- ares, Flycast i melonDS nie mają tych klawiszy ustawionych, więc program je dopisuje. Klawisz wybrany przez gracza zostaje.

Zakres systemowy: te same przyciski pada, to samo menu i to samo wysyłanie klawiszy co w pozostałych emulatorach. Razem 20 emulatorów z listy.

Poprzednie wersje: przeczytane `ingame.py` i `hotkey.py` z `EmustartNXT/emustart`.

- Select z drugim przyciskiem i wybór numeru zapisu: przeniesione wcześniej, te same przyciski.
- Skróty w RetroArchu, DuckStation, PCSX2, Dolphinie i PPSSPP: przeniesione wcześniej.
- Skróty w pozostałych emulatorach: nie było.

U innych użytkowników: działa bez ustawień. Kto zmienił klawisze w mGBA, Snes9x, MAME, Azaharze, Edenie, Citronie, RPCS3 albo shadPS4, musi przywrócić domyślne, żeby skróty pada działały.

### Plan: 8-77 — Opisy i daty gier Steam pobierane w tle

Opis i data gry ze Steama pojawiały się dopiero po otwarciu jej strony. Do tego czasu gra nie miała właściwego miejsca w serii.

- Program sam pyta sklep Steam o wszystkie zainstalowane gry, po jednej, z przerwą między pytaniami.
- Podczas grania nie pyta. Gdy sklep odmówi, czeka i próbuje później.
- Odpowiedź jest ważna 14 dni. Gra otwarta przez gracza jest pytana od razu, jak dotąd.
- Lista gier odświeża się raz, gdy wszystko jest pobrane.
- Do sklepu trafia tylko numer gry.

Zakres systemowy: to samo pytanie i ten sam zapis co przy otwarciu strony gry. Dotyczy tylko gier ze Steama, bo o pozostałe dba serwer.

Poprzednie wersje: przeczytane `library.py` i `launchbox.py` z `EmustartNXT/emustart`.

- Pobieranie opisów w tle: przeniesione wcześniej, robi to serwer dla swoich gier.
- Gry ze Steama w programie: nie było.

U innych użytkowników: działa bez ustawień i bez klucza. Kto nie ma Steama, niczego nie zauważy.

### Plan: 8-76 — Gra z MAME i FBNeo na jednym kafelku

Kto ma obie kolekcje automatów, widział tę samą grę dwa razy.

- Ta sama gra z MAME i FBNeo stoi na liście raz, na platformie FBNeo.
- Domyślna jest wersja z FBNeo. Wersję z MAME wybiera się w „Wydanie gry”, ma przy nazwie dopisek MAME.
- Każda wersja uruchamia się we własnym emulatorze i ma własne zapisy oraz osobno pamiętany wybór emulatora.
- Gry tylko z MAME stoją jak dotąd na platformie MAME.
- Pliki na serwerze i zainstalowane gry zostają bez zmian. Eksport do Batocery kładzie wersję z MAME w folderze MAME.
- Administrator może rozłączyć taką parę w „Popraw wydania”.

Zakres systemowy: to samo miejsce, które łączy wydania na innych platformach. Automaty porównuje po zestawie głównym, nie po tytule. Neo Geo zostaje osobną platformą.

Poprzednie wersje: przeczytane `arcade.py` i `library.py` z `EmustartNXT/emustart`.

- Klon jako wersja gry głównej: przeniesione wcześniej, zostaje.
- Wspólna lista zestawów z MAME i FBNeo: przeniesione, to po niej rozpoznawana jest ta sama gra.
- Łączenie gier z dwóch platform: nie było.

U innych użytkowników: działa bez ustawień. Bez jednej z kolekcji nic się nie zmienia.

### Plan: 8-75 — Łączenie wydań także po nazwach z LaunchBoxa i ręczne poprawki

Po kroku 8-20 część wydań tej samej gry znów stała na liście osobno, bo własna lista tytułów nie zna wszystkich nazw.

- Wydania łączy własna lista razem z bazą LaunchBox. Baza jest dodatkiem: bez niej działa sama lista.
- Tytuły z różnym numerem w tym samym kraju to dalej osobne części gry.
- Administrator ma na stronie gry „Popraw wydania”. Może tam pokazać wydanie jako osobną grę, połączyć je z inną grą albo wrócić do łączenia automatycznego.
- Poprawka działa u wszystkich graczy i zostaje po skanie oraz po nowej wersji list.
- Gdy gra, do której dołączono wydanie, znika z dysku, wydanie wraca do łączenia automatycznego. „Osobna gra” odłącza też wydania dołączone do niej ręcznie.
- Pliki, zapisy, wybory graczy i zainstalowane gry zostają bez zmian.
- Zwykły gracz tej pozycji nie widzi, a serwer odrzuca jego żądanie.

Zakres systemowy: jedno miejsce liczy wszystkie połączenia, przy starcie serwera, po skanie, po pobraniu bazy LaunchBox i po poprawce. Dotyczy wszystkich platform oprócz automatów, które łączą się po zestawie.

Poprzednie wersje: przeczytane `translations.py`, `library.py` i `launchbox.py` z `EmustartNXT/emustart`.

- Tłumaczenie schowane pod oryginałem: przeniesione wcześniej, zostaje.
- Dodatkowe nazwy z LaunchBoxa: przeniesione, tam służyły tylko do szukania opisu.
- Łączenie wydań pod różnymi tytułami i ręczne poprawki: nie było.

U innych użytkowników: działa bez ustawień. Połączenia z LaunchBoxa pojawiają się, gdy serwer pierwszy raz przeczyta tę bazę.

### Plan: 8-74 — Nowa platforma od razu dostaje emulator

Po dodaniu gier z nowej platformy emulator pobierał się dopiero przy codziennym sprawdzeniu, czyli nawet dobę później.

- Po każdym skanie serwer sprawdza, czy ma emulatory i rdzenie potrzebne grom z biblioteki.
- Gdy czegoś brakuje, od razu odświeża listę rdzeni i pobiera brakujące pozycje.
- Gdy ma wszystko, nic się nie dzieje.
- Zasady wyboru i zgody na aktualizacje zostają bez zmian.

Zakres systemowy: wszystkie platformy i oba rodzaje pozycji, emulatory samodzielne i rdzenie RetroArcha. Jedno miejsce, na końcu skanu, wspólne dla skanu całości, folderu i platformy.

Poprzednie wersje: przeczytany `emustore.py` z `EmustartNXT/emustart`.

- Lista „potrzebne, a jeszcze niepobrane” (`missing`): przeniesione.
- Sprawdzanie raz dziennie i na żądanie z panelu: przeniesione wcześniej, zostaje.
- Pozycja z błędem pomijana do następnego dnia: pominięte, po skanie serwer próbuje ponownie.
- Pobieranie z góry wszystkich rdzeni: pominięte, pobierają się tylko domyślne i wybrane (8-44).

U innych użytkowników: działa samo, także przy pierwszym skanie na nowym serwerze.

### Plan: 8-73 — Z płyty Xboxa pobiera się sama gra

Kopia całej płyty z Xboxa ma na początku prawie 400 MB części wideo, której emulator nie używa. Klient jej nie pobiera.

- Serwer rozpoznaje taki obraz i wysyła go od miejsca, w którym zaczyna się gra.
- Plik na serwerze zostaje bez zmian, więc nadal zgadza się z bazą Redump.
- Obraz samej gry idzie w całości, jak dotąd.
- Gry pobrane wcześniej działają dalej i nie pobierają się od nowa.

Zakres systemowy: jedna reguła rozpoznawania w `libs/catalog` dla serwera i klienta. Obrazy Xbox 360 bez zmian.

Poprzednie wersje: przeczytane `emulators.py` i `cache.py` z `EmustartNXT/emustart`; w `EmustartNXT/lumen` i `Emustart` nie było obsługi płyt pierwszego Xboxa.

- Cały plik podany do xemu (`-dvd_path`), bez pomijania wideo: pominięte, bo taki obraz nie startuje.
- Kopiowanie całego pliku gry na komputer: pominięte dla kopii całej płyty, zostaje dla pozostałych gier.
- Wznawianie przerwanego pobierania: przeniesione wcześniej (8-42), działa też dla części z grą.

U innych użytkowników: działa samo, bez ustawień.

### Plan: 8-72 — Emulator bez gry

Gracz może otworzyć sam emulator, żeby zmienić obraz, dźwięk albo sterowanie. Zmiany zostają w jego ustawieniach.

- Pozycja „Otwórz emulator bez gry” jest w opcjach platformy i w wyborze emulatora na stronie gry.
- Otwiera się emulator, którego użyje gra. RetroArch pokazuje od razu swoje menu.
- Przed otwarciem wczytują się ustawienia gracza, a po zamknięciu wracają do jego kopii, tak jak po grze.
- Czas otwarcia nie liczy się do czasu gry.
- Emulatora, którego nie ma na komputerze, program nie pobiera. Mówi, że pobierze się z pierwszą grą.

Zakres systemowy: wszystkie emulatory jedną drogą, wspólną z uruchamianiem gry.

Poprzednie wersje: `emustart/api.py` (`configure_emulator`), `emustart/launcher.py` (`_configure`), `emustart/ingame.py` (`config_args`), `web/options.js` (`emuSettingsItems`) z EmustartNXT.

- Emulator tej gry bez gry, z ustawieniami gracza: przeniesione, dodatkowo z opcji platformy.
- RetroArch od razu w menu: przeniesione.
- Zmiany po zamknięciu wracają do gracza i na serwer: przeniesione.
- Odmowa, gdy trwa gra albo emulatora nie ma: przeniesione.
- Historia zmian ustawień: już jest (6d-3).
- Wyłącznik shadera: pominięty, shader zmienia się w menu RetroArcha.

U innych użytkowników: nic nie trzeba ustawiać.

### Plan: 8-71 — Eksport ulubionych do Batocery

Ulubione gry z ROM-ów trafiają do folderu `Export\Batocera` w układzie Batocery. Wystarczy skopiować go na jej udział.

- Pozycja „Eksportuj do Batocery” jest w opcjach „Ulubionych”: prawy przycisk albo F2 na pulpicie, X w TV.
- Najpierw widać liczbę gier, ile trzeba pobrać i ile jest miejsca. Eksport rusza dopiero po potwierdzeniu.
- Gry zainstalowane nie zajmują miejsca drugi raz. Brakujące pobierają się prosto do eksportu, bez instalowania.
- Eksportuje się tylko wydanie wybrane przez gracza albo domyślne.
- Gra na kilku płytach dostaje listę `.m3u`, dzięki czemu Batocera pokazuje ją raz.
- Archiwa, których Batocera nie czyta w danym systemie, są rozpakowywane.
- Do folderu `bios` trafiają pliki systemowe eksportowanych konsol, pod nazwami, których szuka Batocera.
- Eksport działa w tle, ustępuje grze i po przerwaniu dokańcza resztę.

Zakres systemowy: wszystkie systemy EmuStartu z jednej tabeli folderów, formatów i plików systemowych. GOG i Steam są pomijane.

Poprzednie wersje: `emustart/launcher.py` i `emustart/emulators.py` z EmustartNXT. Eksport do Batocery: brak odpowiednika, szukane w `EmustartNXT/emustart`, `EmustartNXT/lumen`, `PyLinksWeb` i `Emustart`.

- Lista płyt `.m3u` z nazwą gry: przeniesiona, w eksporcie z nazwami względnymi zamiast pełnych ścieżek.
- Rozpakowanie archiwum, gdy emulator go nie czyta: przeniesione, według formatów Batocery.
- Kopiowanie gry do folderu tymczasowego: pominięte, eksport układa pliki od razu w miejscu docelowym.

U innych użytkowników: nie wymaga Batocery w sieci ani żadnych ustawień. Pliki systemowe są tylko te, które ma serwer.

### Plan: 8-70 — Poprawianie opisu gry

Administrator wskazuje na stronie gry właściwą grę w bazie opisów. Poprawka działa u wszystkich graczy.

- „Popraw opis” pokazuje pasujące gry z tego systemu, z rokiem wydania. Można wpisać inną nazwę.
- Zły opis znika od razu, a nowy pobierają te same zadania serwera co dotąd, z LaunchBoxa albo IGDB.
- Można też podać samą nazwę albo wrócić do dopasowania automatycznego.
- Zwykły gracz tej pozycji nie widzi, a serwer odrzuca jego żądanie.
- Poprawka w trakcie pobierania opisów nie ginie: zadanie zaczyna wtedy od nowa.
- Seria i pobrana wcześniej okładka zostają. Poprawia się je osobno, jak dotąd.

Zakres systemowy: jedna nazwa zastępuje tytuł w obu źródłach opisów, więc poprawia też rok, gatunki, producenta i brakującą okładkę z IGDB. Dotyczy wszystkich gier z ROM-ów.

Poprzednie wersje: `renderer/src/components/LbTitle.tsx` i `renderer/src/components/Details.tsx` z Lumena.

- Nazwa ustawiana przez administratora dla wszystkich urządzeń i powrót do nazwy z biblioteki: przeniesione.
- Pokazanie, do czego gra jest teraz dopasowana: przeniesione.
- Puste pole nigdy nie kasuje nazwy: przeniesione.
- Informacja dla zwykłego gracza, kto ustala nazwy: pominięte, pozycji po prostu nie ma.
- Gry ze sklepów: pominięte, ich opisy przychodzą ze sklepu po numerze gry, a nie po nazwie.
- Nowe: lista gier do wyboru zamiast wpisywania dokładnej nazwy.

U innych użytkowników: działa bez kluczy. Lista pojawia się, gdy serwer pierwszy raz przeczyta bazę LaunchBox.

### Plan: 8-69 — „Zapisz i wyjdź” w Dolphinie

Menu gry na Wii i GameCube dostaje pozycję „Zapisz i wyjdź”. Następne uruchomienie zaczyna się od zapisanego miejsca.

- Program zapisuje stan w bieżącym miejscu emulatora, czeka na gotowy plik i dopiero wtedy zamyka grę.
- Gdy zapis się nie uda, gra działa dalej, a menu to mówi.
- Stan wczytuje się sam tylko raz. Zostaje w emulatorze i da się go wczytać ręcznie.
- Informacja, od czego zacząć, idzie z zapisami gry, więc działa też na innym komputerze gracza.
- W trybie hardcore RetroAchievements pozycji nie ma, bo nie wolno w nim wczytywać stanów.

Zakres systemowy: menu EmuStart otwiera się tylko w emulatorach bez własnego menu, a z nich stany zapisuje jedynie Dolphin. Pozostałe zostają przy własnych menu.

Poprzednie wersje: `emustart/hotkey.py`, `emustart/ingame.py`, `emustart/library.py` i `emustart/launcher.py` z EmustartNXT.

- Zapis, czekanie na plik, zamknięcie gry i komunikat o nieudanym zapisie: przeniesione.
- Jednorazowe wczytanie, także na innym komputerze, i zachowanie stanu po nieudanym starcie: przeniesione.
- Stan z innego emulatora nie jest wczytywany: przeniesione, bo zapisy są osobne dla każdego emulatora.
- Osobna kopia stanu poza miejscami emulatora: pominięte, wystarcza plik w miejscu emulatora.
- Ta sama pozycja dla PCSX2, DuckStation i RetroArcha: pominięte zgodnie z decyzją, mają własne menu.
- Reset gry i przełączanie shadera z menu: pominięte, to osobne funkcje.

U innych użytkowników: działa bez ustawień.

### Plan: 8-68 — GRAJ wstrzymuje pobieranie

Uruchomienie gry nie czeka już na koniec pobierania innej.

- GRAJ zatrzymuje trwające zadanie innej gry, uruchamia wybraną, a po wyjściu z niej zadanie samo rusza od miejsca, w którym stanęło.
- Zadania wstrzymane przez gracza zostają wstrzymane.
- Etap, którego nie da się przerwać, najpierw się kończy. Program mówi, że gra uruchomi się zaraz po nim.
- Nadal nie uruchomi się gra, która sama ma zadanie, ani druga gra naraz.

Zakres systemowy: jedna reguła w kolejce dla biblioteki, telewizora i Decka oraz gier ze wszystkich źródeł. Deck przestaje odmawiać sam.

Poprzednie wersje: `emustart/launcher.py`, `emustart/goglib.py` i `lumen/src/main/core/jobs.ts` z EmustartNXT.

- Żadna z nich nie wstrzymuje pobierania na czas gry: pominięte, nie ma czego przenieść.

U innych użytkowników: działa tak samo, bez ustawień.

### Plan: 8-67 — opis gry pod prawą gałką

W telewizorze opis gry przewija prawa gałka pada, a krzyżak i lewa gałka tylko wybierają przyciski.

- Im mocniej wychylona gałka, tym szybciej. Największą szybkość (wolna, normalna, szybka) wybiera się w ustawieniach wyglądu i zapisuje na koncie gracza.
- Podpowiedź na dole ekranu gry mówi o prawej gałce.
- Gałka działa też na pulpicie. Strzałki klawiatury na pulpicie przewijają opis jak dotąd, a kółko myszy w obu widokach.
- Otwarte okno nad stroną gry nie przewija opisu pod spodem.

Zakres systemowy: strona gry jest jedynym miejscem z opisem gry. Listy i menu dalej przewijają się za zaznaczeniem.

Poprzednie wersje: `emustart/hidpad.py` i `lumen/src/renderer/src/nav/input.ts` z EmustartNXT, `deck/ui/panel.py` z PyLinksDeck.

- Żadna z nich nie używa prawej gałki na swoich ekranach: pominięte, nie ma czego przenieść.

U innych użytkowników: każdy pad z prawą gałką, domyślnie szybkość normalna.

### Plan: 8-66 — kolejka pobierania

Gracz widzi wszystkie zadania gier i steruje nimi: wstrzymanie, wznowienie, anulowanie i zmiana kolejności działają od razu.

- Pobiera pierwsza niewstrzymana gra z listy. Przesunięcie innej przed nią wstrzymuje bieżącą, a po niej wznawia ją od miejsca, w którym stanęła.
- „Anuluj” dla gry jeszcze niezaczętej tylko usuwa ją z listy. Dla zaczętej usuwa też niepełne pliki, tak jak dotychczasowe „Anuluj”.
- Wejście: „Kolejka pobierania” w lewym panelu na pulpicie i w panelu filtrów, który w TV otwiera X.
- Wstrzymana gra nie blokuje uruchamiania innych. Trwająca albo czekająca blokuje jak dotąd.
- Łączenie z serwerem od nowa wymaga pustej kolejki, bo zadanie należy do konta i serwera.
- Kolejka nie przechodzi przez zamknięcie programu. Niedokończone gry są wtedy oznaczone i wznawiane ze swojej strony, jak dotąd.
- Bez zmian: sposób pobierania, sprawdzania i zapisu plików.

Zakres systemowy: jedna lista dla wszystkich zadań gier (instalacja, naprawa, DLC, extras, odinstalowanie) ze wszystkich źródeł. Etapu, którego nie da się przerwać, program nie zrywa, tylko czeka na jego koniec.

Poprzednie wersje: `lumen/src/main/core/jobs.ts` i `lumen/src/renderer/src/components/Jobs.tsx` z EmustartNXT.

- Lista zadań z tytułem i procentem: przeniesione. Szybkość i czas do końca zostają na pasku zadania.
- „Anuluj” przy zadaniu: przeniesione.
- Napis „Nic się teraz nie pobiera ani nie instaluje.”: przeniesione.
- Skrót z liczbą zadań na górnym pasku: przeniesione jako liczba przy „Kolejka pobierania”.
- Stan pobierania gier Steam i lista konfliktów zapisów w tym samym panelu: pominięte, bo Steam pokazuje je sam, a konflikty mają własny ekran.

U innych użytkowników: działa tak samo, bez ustawień.

### Plan: 8-65 — klucze serwisów na nowym komputerze, część 2: ekrany i uzgadnianie

W „Dodatkowe grafiki” dochodzi część „Klucze na innych komputerach”. Domyślnie jest wyłączona.

- **Włączenie:** program pokazuje kod odzyskiwania z przyciskiem kopiowania, a serwer dostaje zaszyfrowaną kopię kluczy.
- **Nowy komputer:** po zalogowaniu program sam widzi, że klucze czekają. Jeden kod przywraca wszystkie.
- **Kilka komputerów:** nowy, zmieniony i usunięty klucz trafia na pozostałe przy połączeniu z serwerem. Zmiany różnych kluczy łączą się same. Gdy ten sam klucz zmieniono w dwóch miejscach, wybiera gracz.
- **Dalej:** nowy kod, wyłączenie na jednym komputerze, usunięcie z serwera po podaniu hasła konta. Klucze na komputerze zostają.
- Bez połączenia i ze starszym serwerem klucze działają jak dotąd.
- Klucze serwisów i logowanie RetroAchievements należą do konta na danym serwerze. Po „Połącz z serwerem od nowa” z innym kontem albo serwerem są odkładane, a po powrocie wracają. O tym, czyje są, decyduje numer serwera i konta, nie nazwa.
- **Grafiki SteamGridDB i TheGamesDB** pobiera już tylko gracz z własnym kluczem, tak jak iiDB. Pobrane wcześniej zostają. Bez klucza gra dostaje grafikę zastępczą, a ROM bez okładki okładkę z IGDB z serwera.
- `POST /me/secret-vault/reset` nie przyjmuje już paczki zastępczej: usunięcie i ponowne włączenie daje to samo.

Zakres systemowy: jedna lista serwisów dla wszystkich kluczy, ten sam ekran na pulpicie i w TV. Klucze RetroAchievements, PIN i logowanie do serwera zostają tylko na komputerze.

Poprzednie wersje: `client/ui/qml/ArtSources.qml` i `client/ui/src/client_core.cpp` z 0.1.904.

- Wpisanie, sprawdzenie i usunięcie klucza osobno dla każdego serwisu: przeniesione bez zmian.
- Napis, że klucz zostaje na tym komputerze: zmienia się tylko po włączeniu przenoszenia.
- Pobieranie bez klucza grafik SteamGridDB i TheGamesDB wybranych na innym komputerze (`client/app/src/art_sources.cpp`): pominięte, zgodnie z projektem użytkownika.

U innych użytkowników: każdy gracz włącza przenoszenie sam i ma własną paczkę.

### Plan: 8-64 — klucze serwisów na nowym komputerze, część 1: zapis i serwer

Cel: gracz po instalacji na nowym komputerze odzyskuje własne klucze serwisów z grafikami bez wpisywania ich od nowa.

- Klient umie zapisać klucze gracza w jednej paczce i odczytać ją na innym komputerze po podaniu kodu odzyskiwania.
- Paczka obejmuje tylko klucze SteamGridDB, iiDB, IGDB i TheGamesDB. Inne dane z komputera do niej nie trafiają.
- Serwer przechowuje jedną paczkę na konto i oddaje ją tylko temu kontu. Zmiana z drugiego komputera nie nadpisuje nowszej paczki.
- Usunięcie paczki z konta wymaga hasła.

Zakres systemowy: jeden mechanizm dla wszystkich serwisów z własnym kluczem. Ekrany, łączenie zmian z kilku komputerów i przeniesienie dotychczasowych kluczy są w następnym kroku; do tego czasu klient działa jak dotąd.

Poprzednie wersje: `client/app/src/art_sources.cpp` i `libs/storage/src/secret_store.cpp` z 0.1.904.

- Klucze zapisane na komputerze gracza, osobno dla każdego konta: przeniesione bez zmian.
- Sprawdzenie klucza przed zapisem: przeniesione bez zmian.

U innych użytkowników: nic się nie zmienia, dopóki gracz sam nie włączy przenoszenia kluczy.

### Plan: 8-63 — poprawki po przeglądzie przed wydaniem

Przegląd całości od wersji 0.1.904 znalazł sześć usterek:

- Panel: lista zadań przestawała się ładować po skanie ROM-ów, bo liczenie sum ma priorytet -1, a panel przyjmował od 0.
- Serwer: suma dużego pliku przepadała, gdy w trakcie liczenia skończył się skan. Zapis używa teraz numeru liczonego pliku.
- Serwer: gra z plikiem zmienionym po skanie nie dawała się pobrać do następnego skanu. Spis plików gry odświeża rozmiar, datę i numer zmienionego pliku, a klient sam ponawia pobranie.
- Klient: po usunięciu folderu grafik okładki nie wracały. Folder powstaje od nowa, a pliki pobierają się ponownie. Folder na niedostępnym dysku nadal nie kasuje spisu.
- Klient: nagłe zamknięcie programu w trakcie pobierania mogło skasować postęp dużego pliku. Pobieranie wraca do ostatniego potwierdzonego miejsca.
- Klient: pliki `firmware`, `flash`, `eeprom`, `nvram`, `nand` i karty pamięci, do których emulator może pisać, nie są łączone w jedną kopię (8-62).

Zakres systemowy: naprawy są we wspólnych funkcjach, więc obejmują wszystkie systemy, gry i rodzaje grafik.

Poprzednie wersje: `server/emu/src/rom_package.cpp` z 0.1.904.

- Odświeżanie rozmiaru i daty zmienionego pliku przy pobieraniu: przeniesione.

U innych użytkowników: działa samo, bez ustawień.

### Plan: 8-62 — jedna kopia każdego pliku systemowego

Decyzja użytkownika: gdy kilka emulatorów albo rdzeni potrzebuje tego samego pliku systemowego, na dysku jest jedna kopia dostępna dla wszystkich.

- Serwer: archiwum systemowe (`.zip`, `.7z`) wystarczy trzymać w jednym miejscu folderu BIOS. Gdy nie ma go tam, gdzie chce rdzeń, serwer bierze plik o tej samej nazwie z innego podfolderu. Pierwszeństwo ma plik we właściwym miejscu.
- Klient: pliki o tej samej treści we wszystkich pakietach BIOS to jeden plik na dysku, widoczny pod każdą nazwą, której szuka emulator (dowiązania NTFS). Dzieje się to po instalacji i aktualizacji pakietu BIOS.
- Kickstarty w folderach zapisów gier na Amigę też stają się dowiązaniami. Stare kopie o tej samej treści są zastępowane.
- Dysk bez dowiązań: kopie zostają, wszystko działa jak dotąd.

Zakres systemowy: wszystkie rdzenie i emulatory, reguła po treści, bez listy nazw. Osobne zostają pliki, do których emulator pisze (`.nvm`, `.ini`, `.cfg`), oraz klucze kopiowane do folderu emulatora, bo emulator może je podmienić. Pliki innych typów o znanej sumie serwer znajduje w innych podfolderach już dziś. Bez sumy o wyborze decydowałaby sama nazwa, a nazwy jak `bios.rom` powtarzają się między konsolami. Folderu BIOS na serwerze program nie zmienia.

Poprzednie wersje: `emustart/bios.py` z EmustartNXT.

- Jeden wspólny folder plików systemowych dla wszystkich emulatorów: przeniesione wcześniej.
- Kopiowanie Kickstartów do folderu zapisów gry: przeniesione wcześniej, teraz jako dowiązania.

U innych użytkowników: działa samo, bez ustawień.

### Plan: 8-61 — pliki systemowe MAME z folderu BIOS serwera

- MAME nie podaje spisu potrzebnych plików systemowych, więc klient nie dostawał żadnego. Serwer bierze ich nazwy z listy gier z automatów: to zestawy, z których gra korzysta, a które nie są jej rodzicem.
- Pliki znalezione w folderze BIOS serwera (`mame`, `mame/bios`, `mame/roms`) trafiają do pakietu `bios:all` jako `mame/bios/<nazwa>`.
- Rdzeń MAME w RetroArchu szuka tam sam. Samodzielny MAME dostaje ten folder w `-rompath`, po folderze gry.
- Plik leżący obok gry działa jak dotąd i ma pierwszeństwo. W panelu to jedna pozycja na folder.

Zakres systemowy: FinalBurn Neo ma w swoim spisie wszystkie potrzebne pliki i dostaje je już z `fbneo`. Starsze rdzenie MAME (2000–2016) chcą innych wersji plików, zostają bez zmian. Skan ROM-ów i folder z grami bez zmian.

Poprzednie wersje: `emustart/scanner.py` (`_arcade_deps`) i `emustart/bios.py` z EmustartNXT.

- Pliki systemowe i rodzic brane sprzed gry, z tego samego folderu: przeniesione wcześniej, bez zmian.
- Lista plików rdzeni z `.info`: przeniesione wcześniej; dla MAME pusta, stąd ta zmiana.

U innych użytkowników: kto trzyma pliki systemowe obok gier, nie zauważy różnicy. Kto trzyma je w folderze BIOS, nie musi ich kopiować.

### Plan: 8-60 — okładki z IGDB dla gier bez okładki

Decyzja użytkownika: obecne okładki zostają. Okładka z IGDB trafia tylko do gier, które żadnej nie mają, i dostają ją też gracze bez własnych kluczy.

- Serwer przy rozpoznawaniu gier bierze z IGDB okładkę gry, która nie ma okładki na serwerze ani wspólnej grafiki znalezionej przez gracza. Wspólna grafika z iiDB się nie liczy, bo bez klucza nie da się jej pobrać.
- Plik czyta izolowany `es-imgdec`, a klient dostaje go tą samą drogą co grafiki GOG (`/me/media-plan`).
- Okładka z IGDB jest najsłabsza: wybór gracza i grafika znaleziona jego kluczem ją zastępują, a komputer z kluczami dalej szuka własnej.
- Gdy serwer obrazów nie odpowiada, gra wraca po dobie. Gdy IGDB okładki nie ma, po 30 dniach.
- Strona gry pokazuje podpis „Okładka: IGDB.com”.

Zakres systemowy: ta sama kolejka, dopasowanie i limity co serie i opisy (8-56, 8-59). Dotyczy gier z ROM-ów na wszystkich platformach; gry GOG i Steam mają okładki sklepu. Tła, loga i dema WHDLoad bez zmian.

Poprzednie wersje: `emustart/art_sources.py` (`Igdb.images`, `Sources.find`) z EmustartNXT.

- IGDB dopiero wtedy, gdy wcześniejsze źródła nie mają okładki: przeniesione.
- Okładka z najlepiej pasującej gry na tej samej platformie: przeniesione, wspólna reguła `libs/catalog`.
- Zrzut ekranu jako tło: pominięte, ADR 0020 tego zabrania.
- TheGamesDB po IGDB: pominięte na serwerze, ten klucz należy do gracza.

U innych użytkowników: działa po wpisaniu klucza IGDB na serwerze; bez niego nic się nie zmienia.

### Plan: 8-59 — opisy z IGDB dla gier bez opisu

- Serwer przy rozpoznawaniu gier pobiera z IGDB streszczenie i fabułę dla gier, które nie mają opisu z GOG ani LaunchBox. Jedno dodatkowe zapytanie na paczkę.
- Gra ze znaną serią, ale bez opisu, też trafia do kolejki. Gdy IGDB opisu nie ma, pytanie wraca po 30 dniach.
- Opis z innego źródła wygrywa zawsze, także dodany później.
- Tekst jest po angielsku; strona gry pokazuje pod nim „Dane: IGDB.com”.

Zakres systemowy: ta sama kolejka i limity co serie (8-56), to samo czyszczenie tekstu co LaunchBox (`text_as_html` wspólne). Dema WHDLoad i gry Steam bez zmian.

Poprzednie wersje: `emustart/metadata.py` (`from_igdb`) z EmustartNXT.

- Opis = streszczenie i fabuła, bez powtórzeń: przeniesione.
- Producent, wydawca, rok i gatunki z IGDB: pominięte, decyzja dotyczyła opisów i grafik.
- Wikipedia jako kolejne źródło: pominięte.

U innych użytkowników: działa po wpisaniu klucza IGDB na serwerze; bez niego nic się nie zmienia.

### Plan: 8-58 — serie i daty gier ze Steama z serwera

Decyzja użytkownika: klient może podać serwerowi numer i tytuł gry ze Steama, a serwer odsyła serię i datę, jeśli ma je z IGDB.

- Nowa trasa `POST /me/series/lookup`: do 100 gier w pytaniu, odpowiedź tylko o te gry. Inni gracze nie widzą cudzych gier ze Steama.
- Nieznane tytuły trafiają na początek kolejki zadania „Dane gier z IGDB”. Dopóki serwer pracuje, klient pyta ponownie co minutę.
- Bez klucza na serwerze tytuły czekają, a klient szuka tak jak dotąd.
- Odpowiedź serwera nie kasuje znanej serii: sama data uzupełnia tylko datę, „brak serii” niczego nie zmienia.
- Kolejka bierze na przemian gry ze Steama i z biblioteki, a po błędzie IGDB czeka na swój termin. Tytuł ma najwyżej 8 nazw rozdzielonych „ / ”.
- Migracja 36: tabela `igdb_titles`, najwyżej 20 000 tytułów, najdawniej pytane ustępują.

Zakres systemowy: wspólne reguły `libs/catalog`, to samo zadanie i ta sama kolejka co ROM-y i GOG. Uruchamianie i instalacja gier Steam bez zmian.

Poprzednie wersje: `emustart/igdbseries.py` (`lookup`) i `emustart/remote.py` (`series_post`) z EmustartNXT.

- Klient dosyła tytuły gier ze Steama, serwer oddaje znane, resztę kolejkuje na początku: przeniesione.
- Klucz po numerze sklepu, tytuł zapasowo: przeniesione.
- Wspólna lista wszystkich gier Steam dla każdego klienta: pominięte, odpowiedź dostaje tylko pytający.

U innych użytkowników: działa po wpisaniu klucza IGDB na serwerze; bez niego nic się nie zmienia.

### Plan: 8-57 — klucz IGDB i postęp rozpoznawania w panelu

- Nowa strona panelu „Serie z IGDB”: pola Client ID i Client Secret, zapis obu naraz, usunięcie po potwierdzeniu. Panel pokazuje tylko, czy klucz jest, nigdy jego wartość.
- „SPRAWDŹ TERAZ” uruchamia rozpoznawanie od razu. Błędny klucz widać w kolumnie „Uwagi”.
- Tabela na tej stronie: stan zadania, sprawdzone gry z paskiem, uwagi, wstrzymanie, wznowienie i anulowanie.
- Podpis „Dane: IGDB.com i Wikidata”.

Zakres systemowy: strona korzysta z istniejących tras sekretów i zadań, serwer się nie zmienia. Zapis klucza Google zostaje w Ustawieniach.

Poprzednie wersje: `web/server.html` i `web/server.js` z EmustartNXT.

- Pola klucza IGDB czyszczone po zapisie: przeniesione.
- Pasek „sprawdzam X z Y” i ostatni błąd: przeniesione do tabeli.
- Liczba gier w seriach: pominięte, wymaga nowej trasy serwera.
- Klucze SteamGridDB i TheGamesDB na serwerze: pominięte, należą do gracza.

U innych użytkowników: jedna nowa pozycja w menu panelu; bez klucza nic się nie zmienia.

### Plan: 8-56 — serwer rozpoznaje serie i daty gier w IGDB

Decyzja użytkownika: IGDB działa po stronie serwera i podaje dane graczom. Ten krok obejmuje serie i daty premier; opisy, okładki, gry ze Steama i ekran w panelu są w następnych.

- Zadanie „Dane gier z IGDB” (rodzaj `description_resolve`, cel `igdb`): do 40 tytułów na raz, najpierw GOG, potem ROM-y. Pracuje raz na dobę, po skanie ROM-ów i od razu po wpisaniu obu części klucza.
- Klucz leży w sejfie serwera (`igdb_client_id`, `igdb_client_secret`). Bez klucza zadanie kończy się od razu i niczego nie pobiera.
- Wynik trafia do wspólnych serii (`/me/series`), więc klient nie wymaga zmian. Gracz bez własnego klucza też go dostaje.
- Rozpoznane wcześniej serie zostają. „Brak serii” jest sprawdzany ponownie po 30 dniach i nigdy nie kasuje znanej serii.
- Awaria IGDB: ponowienie, a paczka idzie na koniec kolejki. Bez odpowiedzi Wikidaty nic nie jest zapisywane, ponowne pytanie po dobie. Zły klucz kończy zadanie z czytelnym błędem.
- Migracja 35: tabela `igdb_search`.

Zakres systemowy: reguły dopasowania i zapis serii nadrzędnych są wspólne z klientem (`libs/catalog`). ADR 0020 dostaje dopisek o kluczu na serwerze.

Poprzednie wersje: `emustart/igdbseries.py` i `emustart/remote.py` z EmustartNXT.

- Serwer sam sprawdza swoje gry, najpierw GOG, potem ROM-y, raz na dobę: przeniesione.
- Paczki po 40 gier, błąd IGDB odkłada paczkę na koniec: przeniesione.
- „Nie znaleziono” sprawdzane ponownie po 30 dniach: przeniesione.
- Klient dosyła tytuły ze Steama: osobny krok.
- Postęp rozpoznawania w panelu: zadanie już pokazuje liczbę gier i czas, ekran z kluczem w osobnym kroku.

U innych użytkowników: bez klucza w panelu nic się nie zmienia.

### Plan: 8-55 — rozpoznawanie gier we wspólnej części programu

Decyzja użytkownika: serwer pobiera dane z IGDB i podaje je graczom. Ten krok tylko to przygotowuje i niczego nie zmienia w działaniu.

- Dopasowanie tytułów, zapytania do IGDB i serie z Wikidaty przechodzą z klienta do `libs/catalog`.
- Klient używa tego samego kodu co dotąd. Dostawcy z kluczem gracza (SteamGridDB, iiDB, TheGamesDB) zostają w kliencie.
- Następny krok: zadanie serwera, które rozpoznaje serie i daty kluczem wpisanym w panelu.

Zakres systemowy: jedna reguła dopasowania dla serwera i klienta zamiast drugiej kopii na serwerze. Baza, kontrakt i ekrany bez zmian.

Poprzednie wersje: `emustart/igdbseries.py` z EmustartNXT.

- Zapytania do IGDB robił serwer jednym zestawem kluczy: przeniesione w następnym kroku.
- Klient dosyłał tylko tytuły, których serwer nie znał (Steam): przeniesione w osobnym kroku.
- Tytuł dopasowany z progiem podobieństwa 0,80, bez modów i forków: jest już w przenoszonym kodzie.

U innych użytkowników: bez zmian.

### Plan: 8-54 — ręczne przesuwanie gier w serii

Decyzja użytkownika: przenieść z PyLinksDecka własną kolejność gier w serii.

- Strona gry, menu „Seria”: „Wcześniej w serii”, „Później w serii” i miejsce gry, np. „3 z 12”. Menu zostaje otwarte.
- Deck, prawy przycisk na grze w zakładce serii: te same polecenia.
- „Przywróć kolejność według dat” jest widoczne tylko wtedy, gdy gracz zmienił kolejność tej serii.
- Kolejność to ustawienie gracza `library.series_order`: idzie na wszystkie jego komputery, a inny gracz ma własną. Nowy gracz zaczyna od dat.
- Gra ukryta przez filtr albo niezainstalowana zachowuje swoje miejsce. Gra, która doszła później, staje za ułożonymi, według daty.
- Wracają testy modelu biblioteki, które przez pomyłkę usunął krok 8-46: 9 dawnych i 2 nowe.

Zakres systemowy: jedno sortowanie w `LibraryModel` obsługuje listę na komputerze, widok TV i Deck. Kafelki serii i ich grafiki bez zmian.

Poprzednie wersje: `deck/series_order.py` i `deck/ui/deck_app.py` z PyLinksDecka.

- Najpierw gry ułożone ręcznie, potem według daty: przeniesione.
- Przesunięcie zapisuje całą kolejność serii: przeniesione; gry niewidoczne zostają na swoim miejscu zamiast trafiać na koniec.
- Przywrócenie kolejności według dat, widoczne tylko po zmianie: przeniesione.
- Gry jednej serii obok siebie w zwykłych zakładkach: pominięte, bo serie mają tu własny widok i własne zakładki.

U innych użytkowników: bez zmian, dopóki sami czegoś nie przesuną.

### Plan: 8-53 — grafiki iiDB tylko z własnym kluczem gracza

Decyzja użytkownika: iiDB wymaga własnego klucza od każdego gracza, także dla grafik wybranych wcześniej na innym komputerze.

- Pliki iiDB pobierają się tylko wtedy, gdy gracz ma klucz, a serwis go przyjmuje. Program pyta o to najwyżej raz na 10 minut. Klucz nie trafia do serwera plików.
- Jedna funkcja `art_files` obsługuje wszystkie pobrania: synchronizację, przeglądarkę grafik i animacje.
- Bez klucza wybór gracza zostaje zapisany, a gra pokazuje grafikę automatyczną. Gdy jedyną była grafika iiDB, komputer szuka zastępczej u innych dostawców i trzyma ją tylko u siebie. Po podaniu klucza wybrana grafika pobiera się od razu.
- Grafiki pobrane wcześniej zostają na dysku i dalej się wyświetlają.

Zakres systemowy: przejrzane wszystkie miejsca, które pobierają pliki od dostawców; są dwa i oba idą przez tę funkcję. SteamGridDB, IGDB, TheGamesDB i Libretro bez zmian. SteamGridDB i TheGamesDB dostaną tę samą zasadę razem z przenoszeniem kluczy na nowy komputer, żeby nowy komputer nie został bez okładek.

Poprzednie wersje: `emustart/art_sources.py` z EmustartNXT i `pylinks/services/art.py` z PyLinksWeb.

- iiDB: brak odpowiednika, żaden ze starych programów z niego nie korzystał.
- Klucz SteamGridDB tylko w zapytaniach do API, nigdy do serwera plików: było już przeniesione, iiDB robi tak samo.

U innych użytkowników: bez klucza iiDB nic się nie zmienia, poza grafikami iiDB wybranymi na innym komputerze tego samego konta.

### Plan: 8-52 — opisy i daty gier Steam

Zgłoszenie użytkownika: gry Steam nie mają opisów ani szczegółów. Decyzja: klient może pobrać je wprost ze sklepu Steam.

- Po otwarciu strony gry Steam klient pyta sklep o opis, studio, wydawcę, gatunki i datę wydania. Wysyła tylko numer gry.
- Odpowiedź zostaje w bazie klienta na 14 dni, więc opis jest też bez internetu. Gdy sklep nie odpowie, strona wygląda jak dotąd.
- Rok wydania trafia do biblioteki, więc gra staje w serii na swoim miejscu zamiast na końcu.
- Gry Steam rozpoznane, zanim gracz podał klucz IGDB, miały serię bez daty i czekały 30 dni na następną próbę. Teraz pytanie do IGDB idzie od razu, gdy klucz jest. Remake dostaje wtedy datę oryginału i staje w serii przed grami wydanymi po oryginale.
- Czyszczenie HTML przeniesione z serwera do wspólnej biblioteki `es_api`, bez zmian w działaniu.
- Małe zapytania klienta do internetu (klucze grafik, logowanie do RetroAchievements, logo platform) mają limit 30 s na całą odpowiedź.

Zakres systemowy: jedyne miejsce, w którym strona gry nie pochodzi z serwera, to gry Steam (`ClientCore::viewOf`). Gry GOG i ROM-y bez zmian.

Poprzednie wersje: `lumen/src/main/steam/storeMeta.ts` z EmustartNXT.

- Opis, studio, wydawca, gatunki, data: przeniesione.
- Pobieranie po otwarciu strony, pamięć 14 dni, stary opis przy braku sieci, przerwa po przekroczeniu limitu: przeniesione.
- Kolejność w serii według daty oryginału (`pylinks/services/series.py`, `deck/series_order.py`): była już przeniesiona, teraz obejmuje też gry Steam.
- Ręczne przesuwanie gry w serii (`move_in_series`): nieprzeniesione, czeka na decyzję.
- Oceny graczy ze Steama i SteamSpy, ocena krytyków, wiek, tryby gry, strona gry: pominięte, strona gry ich nie pokazuje.
- Pobieranie z wyprzedzeniem dla całej listy: pominięte, zgoda dotyczy otwartej gry.

U innych użytkowników: bez konta i klucza. Bez Steama na komputerze nic się nie zmienia.

### Plan: 8-51 — kafelki serii bez powtórzeń

Zgłoszenie użytkownika: gry „Tales of” powinny stać razem. Decyzja: kafelek, który cały stoi już wewnątrz większego, nie pojawia się drugi raz na górze listy.

- Kafelek z góry listy znika z niej tylko wtedy, gdy większy ma wszystkie jego gry i pokazuje kafelek o tej samej nazwie. W większym zostaje bez zmian.
- Związek zapisany w źródle przy innej pisowni nazwy nie wkłada już dużej marki pod mniejszą od niej serię, a ujednolicenie pisowni nie zamyka pętli.
- Seria z jedną grą idzie do swojej marki także wtedy, gdy inne wydania tej gry mają serię zgadniętą z tytułu. Bez tego gra nie byłaby na żadnej liście serii.

Zakres systemowy: porównane całe drzewo serii przed i po na kopii prawdziwej biblioteki. Żadna gra nie znikła z serii, zmieniły się tylko kafelki powtórzone i zapętlone oraz te, do których doszły gry spoza list.

Poprzednie wersje: `deck/series_order.py` i `deck/library.py` z PyLinksDeck.

- Jedna seria na grę, najpierw franczyza: pominięte, bo tutaj serie mają poziomy i gra może być w kilku.
- Kolejność według premiery oryginału: przeniesiona wcześniej, bez zmian.
- Ręczne przesuwanie gier w serii: pominięte, poza zakresem tej poprawki.

U innych użytkowników: reguły nie zawierają żadnych nazw. Bez zmian w ustawieniach i bazie.

### Plan: 8-50 — skan ROM-ów nie blokuje serwera i pokazuje postęp

Zgłoszenie użytkownika: indeksowanie ROM-ów widać tylko w oknie konsoli serwera, w panelu nie ma postępu.

- Przyczyna: zapis skanu trzymał bazę, z której panel czyta postęp, a serwer odpowiada klientom. Dwa zapytania przeglądały przy każdej grze wszystkie wersje jej platformy, więc czas rósł z kwadratem liczby plików. Pomiar w wersji Release na 20 tysiącach plików: ponowny skan z 18,5 s do 1,0 s, pierwszy z 10,5 s do 1,8 s.
- Oba zapytania zaczynają teraz od pliku. Wynik skanu się nie zmienia. Pilnuje tego test budżetu czasu.
- Pasek i czas do końca: sumą jest liczba plików z poprzedniego skanu. Przy pierwszym skanie i po jej przekroczeniu widać samą liczbę znalezionych plików.
- W panelu nazwa zadania nie pokazuje wewnętrznych numerów wersji i folderów.

Zakres systemowy: sprawdzone plany wszystkich zapytań skanu na kopii prawdziwej bazy; wadliwe były te dwa.

Poprzednie wersje: `emustart/scanner.py` starego EmuStartu.

- Postęp liczony platformami („Skanuję … 3 z 40”): pominięte, bo platformy różnią się wielkością tysiąckrotnie; pliki dają uczciwszy pasek.
- Skan bez blokowania reszty programu: przeniesione, do ułamka dawnego czasu blokady.

U innych użytkowników: zysk rośnie z wielkością kolekcji. Bez zmian w ustawieniach i bazie.

### Plan: 8-49 — aktualizacje GOG bez pobierania i skan folderu ROM-ów

Zgłoszenia użytkownika: kilka gier GOG jest w całości na serwerze, ale stale widnieją na liście do aktualizacji i nie ma ich w kliencie; pomagała tylko aktualizacja z zakładki „Gry GOG”. Osobno: jak przeskanować bibliotekę po dodaniu folderu z nową platformą.

- Zakładka „Aktualizacje” pomijała gry, których plan ma 0 B do pobrania. To wykonanie planu udostępnia grę klientom, więc takie gry dostają z powrotem przycisk i wchodzą do „POBIERZ”. Stan nazywa się „do udostępnienia (0 B)”.
- W zbiorczym pobieraniu gra, której serwer już nie zna, nie zatrzymuje następnych.
- W „Bibliotece” folder ROM-ów ma przycisk „SKANUJ”. Obejmuje cały folder, także nowe platformy. „SKANUJ ROM-Y” w „Platformach” widać dopiero wtedy, gdy platforma ma już gry.

Zakres systemowy: pomijanie gier z 0 B było tylko w tej jednej zakładce. Zakładka „Gry GOG” i automatyczne pobieranie działają na podstawie nowej wersji gry, nie liczby bajtów.

Poprzednie wersje: `app.py` z GogGui oraz `emustart/srvapi.py` i `emustart/srvadmin.py` starego EmuStartu.

- Aktualizacja bez brakujących danych kończy się zapisem nowej wersji: przeniesione, wraca do zakładki „Aktualizacje”.
- `rescan`, czyli skan wszystkich folderów na żądanie: przeniesione jako skan wybranego folderu.
- Drugi skan w trakcie pierwszego jest odrzucany: przeniesione, zamiast odmowy zostaje to samo zadanie.

U innych użytkowników: działa tak samo dla każdej biblioteki, bez zmian w ustawieniach i bazie.

### Plan: 8-48 — MSX i PSP z kompletem plików systemowych

Zgłoszenie użytkownika: gry z MSX i MSX2 się nie uruchamiają. Rdzeń blueMSX czyta całe foldery `Machines` i `Databases`, a serwer wysyłał z nich tylko dwa pliki wymienione w opisie rdzenia. Próba bez okna: z dwoma plikami nie wczytuje się żadna z trzech gier, z pełnymi folderami wczytują się wszystkie.

- `cores.json` podaje przy rdzeniu foldery, które muszą trafić do gracza w całości: `Machines` i `Databases` dla blueMSX, `PPSSPP` dla rdzenia PSP.
- Foldery idą w tym samym pakiecie plików systemowych co dotąd.
- W panelu taki folder to jeden wiersz z łącznym rozmiarem. Brakujący folder ma stan „BRAKUJE”.

Zakres systemowy: sprawdzone opisy wszystkich 43 rdzeni z katalogu. Całych folderów wymagają te dwa, pozostałe wymieniają swoje pliki po nazwie.

Poprzednie wersje: `emustart/bios.py` starego EmuStartu.

- Pobieranie plików wymienionych w opisie rdzenia: przeniesione wcześniej, z tą samą luką.
- Całe foldery: brak odpowiednika. Stary program korzystał z folderu `system`, który użytkownik uzupełniał sam.

U innych użytkowników: pliki systemowe pochodzą wyłącznie z ich własnego folderu. Program niczego nie pobiera z internetu.

### Plan: 8-47 — Wii na pełnym ekranie i z padem

Zgłoszenie użytkownika: gry z Wii nie startują na pełnym ekranie i nie reagują na pada. Przyczyny są dwie: program nie włączał Dolphinowi pełnego ekranu, a pada ustawiał tylko dla GameCube.

- Dolphin startuje na pełnym ekranie. To samo dotyczy pozostałych emulatorów, którym brakowało tej opcji: RPCS3, Flycast, Eden i Citron.
- Pad działa jako pilot Wii z Nunchukiem, do czterech graczy, w kolejności z listy padów.
  - A i B to A i B (B także pod prawym spustem), 1 i 2 to X i Y, − i + to Select i Start, Home to wciśnięta lewa gałka.
  - Lewa gałka to gałka Nunchuka, LB to C, lewy spust to Z.
  - Prawa gałka przesuwa wskaźnik, jej wciśnięcie wraca nim na środek, RB potrząsa pilotem.
- Sterowanie zmienione przez gracza w Dolphinie zostaje, podobnie jak prawdziwy pilot Wii. Zmieniane są tylko przypisania, które Dolphin wpisał sam.
- Pad gracza 1 wraca także po grze uruchomionej bez pada, również na GameCube.

Zakres systemowy: sprawdzona cała lista 21 emulatorów. Szesnaście miało już pełny ekran. Pady pozostałych emulatorów bez zmian.

Poprzednie wersje: `emustart/emulators.py`, `emustart/emupolicy.py` i `emustart/ingame.py` starego EmuStartu.

- Start Dolphina samym `-b -e`, bez pełnego ekranu: pominięty, to była ta sama usterka.
- `remap_pads` przestawiał numer pada tylko w `GCPadNew.ini`: przeniesiony wcześniej, teraz obejmuje też `WiimoteNew.ini`.
- Pilot Wii: brak odpowiednika, stary program go nie ustawiał.

U innych użytkowników: działa z każdym padem XInput i SDL. Bez pada zostaje przypisanie, które poda Dolphin.

### Plan: 8-46 — biblioteka w dwóch poziomach

Dalszy ciąg pracy z Codeksem według planu użytkownika `plan-library-navigation.md`. Dziś kategorie, sklepy i wszystkie systemy są na jednej długiej liście.

- Najpierw sześć pozycji: Wszystkie, PC, Konsole, Komputery, Arcade i Kolekcje. Dopiero w środku konkretne listy: „Wszystkie”, „Ulubione”, a dalej Serie, Steam, GOG, FBNeo, MAME, dostępne systemy albo kolekcje gracza.
- „Wstecz” cofa o jeden poziom i wraca na tę samą pozycję. Powrót z gry i z ustawień zachowuje kategorię, filtr i zaznaczenie.
- Liczby przy pozycjach liczą się tymi samymi warunkami co lista gier.
- Gry Neo Geo zostają w Arcade bez osobnej pozycji; gry bez rozpoznanego systemu są w „Wszystkie”.
- Zmiana gracza zaczyna od pierwszego poziomu.
- Przy wyborze emulatora jest napisane, że wybór w grze ma pierwszeństwo przed platformą i że stany zapisu mogą nie pasować do innego rdzenia.
- Bez zmian: Deck i jego zakładki, dane konta, ulubione i kolekcje.

Zakres systemowy: ekran na komputerze i na TV ze wspólnym modelem, wszystkie źródła gier i wszystkie platformy.

Poprzednie wersje: `web/app.js` starego EmuStartu (`refreshState`, `groupCards`, `openSystem`, `openGroup`), `deck/profiles.py` z PyLinksDeck i `pylinks/api.py` z PyLinksWeb.

- Zaznaczenie po odświeżeniu wraca po identyfikatorze, nie po numerze: przeniesione.
- Powrót z gier na tę samą platformę i z gier grupy na listę grup: przeniesione, także poziom wyżej.
- Gdy otwarta pozycja zniknie, program nie otwiera przypadkowego sąsiada: przeniesione, wraca do „Wszystkie” tej samej kategorii.
- Karty serii i kolekcji na końcu listy, tylko na telefonie i ukryte, gdy puste: pominięte. Według planu użytkownika serie są pod „Wszystkie”, a kolekcje są osobną kategorią widoczną zawsze.
- Jedna lista wszystkich platform: pominięta, zastępuje ją podział na kategorie.
- Zakładki PyLinksDeck (najpierw kolekcje, potem platformy według liczby gier): dotyczą Decka, który zostaje bez zmian.
- PyLinksWeb: brak odpowiednika. Kolekcje i lista platform w `pylinks/api.py` służą tam do tworzenia skrótów, nie do przeglądania gier.

U innych użytkowników: pokazują się tylko systemy, które są w ich bibliotece.

### Plan: 8-45 — cofnięcie aktualizacji emulatora działa zawsze, nie tylko przez dobę

Nowa wersja emulatora może nie wczytać starych szybkich zapisów. Dziś da się ją cofnąć tylko przez 24 godziny, a później wycofanie zostawia serwer bez tego emulatora.

- Serwer trzyma jedną poprzednią wersję każdego emulatora samodzielnego do następnej aktualizacji.
- Przycisk w panelu mówi, do czego wraca („COFNIJ DO …”), i dalej wymaga potwierdzenia.
- Gdy nie ma do czego wrócić, przycisku nie ma, a serwer odmawia wycofania.
- Bez zmian: rdzenie i sam RetroArch, które zmieniają się co noc, oraz gry GOG (tylko najnowsza wersja). Szybkie zapisy zrobione w nowszej wersji mogą nie działać po cofnięciu.

Zakres systemowy: wszystkie emulatory samodzielne z katalogu, wspólna reguła w magazynie serwera dla listy w panelu i dla samego cofnięcia.

Poprzednie wersje: `emustart/emustore.py` (EmustartNXT). Przeniesione: zostaje bieżąca i jedna poprzednia wersja. Pominięte: zatrzymywanie tylko PCSX2 i tylko wtedy, gdy są zapisy z telefonu, bo zgoda obejmuje tu wszystkie emulatory ze stanami zapisu.

U innych użytkowników: poprzednia wersja pojawia się po pierwszej aktualizacji po wdrożeniu; do tego czasu przycisku nie ma.

### Plan: 8-44 — wszystkie pasujące rdzenie RetroArcha do wyboru, pobierane dopiero po wybraniu

Dalszy ciąg pracy z Codeksem z 2026-12-27. Dziś lista rdzeni jest wpisana w program, a serwer pobiera także te, których nikt nie używa.

- Serwer raz dziennie bierze listę rdzeni i ich opisy od twórców RetroArcha i dopasowuje je do platform. Bez sieci zostaje poprzednia lista.
- Rdzeń, którego serwer nie ma, widać z dopiskiem „do pobrania”. Wybranie go w grze albo na platformie zleca pobranie od razu; stan i błąd widać na liście.
- Dopóki rdzeń się pobiera, w grze da się wybrać inny.
- Serwer pobiera sam tylko rdzenie domyślne, wybrane przez kogoś i już zainstalowane.
- Nowe wersje wszystkich rdzeni, także FBNeo i eksperymentalnych, wchodzą same. MAME i pozostałe emulatory samodzielne ze stanami zapisu dalej czekają na zgodę w panelu; pierwsza wersja nigdy nie czeka.
- W grze widać wszystkie rdzenie jej platformy, także te, które według opisu nie znają rozszerzenia pliku gry.
- Ucięta lista (o ponad jedną piątą krótsza) jest odrzucana, a nowy rdzeń nie zmienia domyślnego.
- Baza serwera: migracja 34.

Zakres systemowy: wszystkie platformy, do których pasuje rdzeń RetroArcha, także te z własnym emulatorem; tam rdzenie są do wyboru, a domyślny zostaje emulator. Arcade, MSU-1, 64DD i WHDLoad zachowują ręcznie sprawdzoną listę.

Poprzednie wersje: `emustart/emucatalog.py` i `emustart/emuchoice.py` (EmustartNXT). Przeniesione: kolejność domyślnych rdzeni i wybór na platformę oraz grę. Pominięte: stała lista rdzeni jako jedyne źródło.

U innych użytkowników: lista zależy tylko od platform danego serwera; pierwszy start bez internetu używa listy wbudowanej.

### Plan: 8-43 — pobrane gry i wybrane grafiki zostają po ponownym połączeniu z serwerem

Dalszy ciąg pracy z Codeksem z 2026-12-27. Dziś ponowna rejestracja komputera kasuje wiedzę o tym, które gry z ROM-ów są pobrane, choć pliki dalej leżą na dysku.

- Pobrane gry, ich powiązania z emulatorem i położenia zapisów zostają po ponownej rejestracji. Program zapamiętuje, z którego serwera pochodzi gra.
- Przerwana instalacja kończy się przy następnym połączeniu; dawna instalacja bez powiązania odzyskuje je sama, jeżeli ma komplet plików.
- Brak pliku gry nie zasłania jej ekranu. Miejsce zajęte przez grę z innego serwera: ekran podaje powód, a „Odinstaluj” usuwa tylko tamtą grę.
- Zainstalowane gry widać i da się uruchomić zawsze, także gdy serwer zamilknie zaraz po ponownej rejestracji komputera albo zmianie gracza. Do potwierdzenia gracza zapisy i czas gry zostają na komputerze i nie trafiają na cudze konto.
- Gra pobrana przed tą wersją dostaje serwer gracza; gdy gracze na komputerze mają różne serwery, jej pochodzenie zostaje nieustalone zamiast zgadywanego.
- Grafiki: program nie zgłasza serwerowi wszystkiego od nowa przy każdym starcie, tylko po zmianie urządzenia albo utracie danych. Odłączony dysk nie kasuje listy grafik. Poprzednia grafika zostaje widoczna, dopóki nowa się nie pobierze.
- Kopia wybranych grafik leży obok danych gracza i wraca po utracie bazy; nie zawiera ustawień ani kluczy.
- Przygotowanie emulatorów pokazuje nazwę pakietu, etap, miejsce w kolejce i prawdziwy błąd; błąd sieci nie kończy się już jako sukces.
- Baza klienta: migracja 18.

Zakres systemowy: wszystkie gry z ROM-ów na wszystkich platformach, wszystkie grafiki i wszyscy gracze na komputerze; gry GOG i Steam trzymają stan osobno i się nie zmieniają.

Poprzednie wersje: `emustart/cache.py` (EmustartNXT). Przeniesione: o pobranej grze decydują pliki na dysku. Pominięte: porównywanie daty pliku, bo tu każdy plik ma zapisany rozmiar i sumę.

U innych użytkowników: działa tak samo przy jednym i wielu serwerach oraz graczach; nic nie zależy od nazw folderów ani dysków.

### Plan: 8-42 — gra z ROM-u pobiera się od razu, bez przygotowywania na serwerze

Ustalenie użytkownika z 2026-12-26: paczki, chunki i manifesty ma tylko GOG. Pozostałe platformy dostają gotowe pliki, a kliknięcie „Pobierz” nie uruchamia liczenia sum całego obrazu. Kod powstał w pracy z Codeksem 2026-12-27; ten krok przenosi z niego samo pobieranie.

- Serwer podaje listę plików wersji gry (`?rom=files`) i wysyła je kawałkami (`?rom=<wersja>` z `Range`). Nic nie jest przedtem pakowane ani liczone.
- Klient pobiera po 4 MB i po przerwie wznawia od ostatniego sprawdzonego kawałka. Gotowy plik jest porównywany z sumą z serwera, gdy serwer już ją zna.
- Plik zmieniony od ostatniego skanu nie zostanie wysłany w połowie stary, w połowie nowy: gracz dostaje po polsku informację, że potrzebny jest skan gier.
- Sumy plików liczą się w tle po skanie, z niskim priorytetem i tylko dla plików nowych lub zmienionych. Panel pokazuje ilość danych i czas do końca. Przerwane liczenie zaczyna się od nieskończonego pliku.
- Gra SNES z muzyką MSU-1 rozpakowuje się na komputerze gracza w całości, także dla RetroArcha.
- Bez zmian: gry GOG, emulatory, rdzenie i BIOS-y; starszy klient z nowym serwerem i nowy klient ze starszym serwerem działają po staremu.
- Ograniczenie: gra już pobrana nie wymienia się sama, gdy na serwerze podmieniono jej plik; trzeba ją odinstalować i pobrać ponownie.

Zakres systemowy: wszystkie gry z ROM-ów na wszystkich platformach, także wielopłytowe i z folderów.

Poprzednie wersje: `emustart/cache.py` i `emustart/partial.py` (EmustartNXT). Przeniesione: gotowe pliki bez pakowania, plik częściowy i wznawianie. Pominięte: pobieranie jednego pliku kilkoma strumieniami naraz, do dodania, gdy pomiar pokaże zysk.

U innych użytkowników: nie zależy od platformy, dysku ani rozmiaru biblioteki; pierwsze liczenie sum trwa tym dłużej, im większa biblioteka, ale gry można w tym czasie pobierać.

### Plan: 8-41 — wybór języków i dodatków nie zamyka programu

Zgłoszenie użytkownika 2026-12-27: przy instalacji gry z GOG zaznaczenie drugiego albo trzeciego języka zamyka albo zawiesza klienta.

Przyczyna: przy każdej zmianie wyboru ekran prosi o nowy rozmiar gry i podaje listę zaznaczonych dodatków (DLC). Lista trafiała do wątku poleceń jako żywy obiekt ekranu i dopiero tam była czytana, w tym samym czasie, w którym ekran na niej pracował. To samo dotyczyło naciśnięcia „Zainstaluj”.

- Lista jest zamieniana na zwykły tekst od razu, w wątku ekranu. Wątek poleceń przyjmuje tylko gotową listę, więc żywego obiektu nie da się tam już podać.
- Bez zmian: brak listy znaczy „wszystkie dodatki”, pusta lista znaczy „żaden”.
- Test: trzy przypadki (brak, pusta, wybrane) podane z ekranu, sprawdzony typ po drugiej stronie.

Zakres systemowy: wszystkie gry z językami lub dodatkami, na pulpicie i w TV. Przejrzane zostały wszystkie polecenia ekranu w kliencie i w panelu serwera; żywy obiekt przyjmowały tylko te dwa.

Poprzednie wersje: `web/app.js` starego EmuStartu wysyłał wybór jako tekst JSON, więc problem tam nie występował. Pominięte: nie ma czego przenosić.

U innych użytkowników: usterka zależy od szybkości komputera i liczby dodatków, nie od konkretnej gry, więc mogła wystąpić u każdego.

### Plan: 8-35…8-39 — poprawki po audycie użyteczności i audycie współbieżności klienta

Dwa audyty użytkownika z 2026-12-25: użyteczność dla osób nietechnicznych (UX-01…23) i współbieżność klienta (CORE-01…11). Każdy punkt jest sprawdzany w kodzie przed zmianą. CORE-01 i CORE-04 naprawił krok 8-33. Opcje na ekranie gry zostają tam, gdzie są (decyzja użytkownika), więc UX-11 nie wchodzi.

- **8-35, właściwa gra i bezpieczne potwierdzenia** (CORE-05, 06, 07, 10; UX-10, 12, 13, 14, 16). Strona gry przyjmuje tylko dane swojej gry; spóźniona odpowiedź o innej grze jest pomijana. Nieudane wczytanie pokazuje błąd i „Spróbuj ponownie”. Odświeżenie danych nie zamyka otwartego okna wyboru. Pasek zadania podaje nazwę gry. Szybkie powtórne kliknięcie ulubionych liczy się od ostatniego wyboru, a drugie GRAJ albo ZAINSTALUJ nie tworzy drugiego zadania. Wykorzystanie gry z dysku, przywrócenie zapisów i ustawień oraz usuwanie wymagają potwierdzenia, a zaznaczony na start jest „Anuluj”. Przed pytaniem Windows o uprawnienia program mówi, po co ono jest. Testy rdzenia klienta nie pytają Windows o uprawnienia i nie zmieniają rejestru.
- **8-36, sieć poza wątkiem poleceń** (CORE-02, 03, 08, 09, 11). Kolekcje, ustawienia, grafiki, serie i ponowne łączenie czekają na serwer w osobnych wątkach z własnym połączeniem z bazą. Zmiana lokalna zapisuje się od razu, a wysyłka idzie obok. Wynik poprzedniej sesji nie zmienia nowej. Test ze sztucznie wolnym serwerem mierzy czas reakcji.
- **8-37, biblioteka, ustawienia i błędy** (UX-06, 07, 08, 09, 18, 19, 20, 21). Pusta biblioteka podaje powód i jedno działanie. „Resetuj widok” przywraca wszystkie gry. Okładka pokazuje, czy gra jest gotowa. Folder gier ma pełną ścieżkę, wolne miejsce, powrót do domyślnego i błąd na miejscu. Ustawienie pokazuje opis przed zmianą. Z widoku TV można wrócić myszą. Ważne komunikaty mają historię i kopiowanie szczegółów.
- **8-38, od strony serwera do pierwszej gry** (UX-01, 02, 03, 04, 05). Strona serwera prowadzi: pobierz, rozpakuj, uruchom, połącz. Połączenie pokazuje etapy i da się je anulować. Przed instalacją widać rozmiar pobierania, potrzebne miejsce i dysk.
- **8-39, zapisy, Deck i dostępność** (UX-15, 17, 22, 23). Stan synchronizacji zapisów na karcie gry, prostsze nazwy, opis przycisków dla czytników ekranu, jasna informacja o działaniu w tle.

Po tych krokach cała różnica od ostatniej wersji przechodzi code review, a potwierdzone usterki są poprawiane. Dopiero potem powstaje wydanie, z którego serwer i klient aktualizują się same. Krok 8-34 idzie po nim.

Zakres systemowy: wszystkie ekrany klienta na pulpicie, w TV i w Decku oraz wszystkie polecenia `ClientCore`; GOG, Steam i emulatory. Wspólne komponenty (`OptionsDialog`, `ActionButton`, `MoreMenu`, `JobBar`) są zmieniane raz dla wszystkich widoków.

Poprzednie wersje: `web/app.js`, `web/options.js` i `launcher.py` starego EmuStartu. Przeniesione: osobny wątek zadań (8-33), nazwa gry przy postępie, potwierdzenie przed usunięciem. Pominięte: cofanie w ciemno po kliknięciu poza okno, bo pad nie ma takiego gestu.

U innych użytkowników: wolne łącze, mały dysk, brak pada i brak kont w serwisach grafik to zwykłe warunki, dla których te punkty powstały. Nic nie zależy od konkretnego komputera ani serwera.

### Plan: 8-40 — gry z Xboxa z kopii całej płyty

Zgłoszenie użytkownika 2026-12-26: gry z Xboxa nadal nie działają. Komunikat o brakującym pliku usuwa 8-34, ale próba na żywo pokazała drugą przyczynę: konsola startuje i prosi o włożenie płyty.

Przyczyna: kopia całej płyty (tak zapisuje je Redump) ma przed grą część wideo. xemu szuka gry na początku pliku i jej nie znajduje.

- Przed startem program sprawdza zawartość obrazu. Przy kopii całej płyty podaje emulatorowi miejsce, w którym zaczyna się gra. Obraz samej gry działa jak dotąd.
- Plik gry zostaje bez zmian: bez przerabiania i bez drugiej kopii na dysku.
- Test: oba rodzaje obrazu, nieznany plik i gotowe polecenie startu.

Zakres systemowy: wszystkie gry z pierwszego Xboxa, niezależnie od nazwy pliku i sposobu pobrania. Xenia (Xbox 360) sama rozpoznaje oba rodzaje obrazu.

Poprzednie wersje: `emulators.py` starego EmuStartu podawał xemu samą ścieżkę, więc takie obrazy też tam nie ruszały. Pominięte: nie ma czego przenosić.

U innych użytkowników: decyduje zawartość pliku, a nie nazwa ani folder.

### Plan: 8-34 — emulatory gotowe do gry bez ustawiania plików systemowych

Zgłoszenie użytkownika 2026-12-25: gra z pierwszego Xboxa otwiera xemu z pustą listą plików systemowych. Program ma być dla osób, które nie wiedzą, czym jest BIOS.

Przyczyna: serwer dobiera pliki systemowe tylko dla rdzeni RetroArcha, DuckStation i PCSX2. Dla pozostałych samodzielnych emulatorów nie ma listy potrzebnych plików, więc panel nie pokazuje braku, a klient niczego nie wpisuje do ich ustawień.

- Katalog emulatorów dostaje listę potrzebnych plików systemowych z sumami kontrolnymi. Obejmuje każdy samodzielny emulator, który bez nich nie uruchomi gry.
- Serwer szuka ich w folderze BIOS-ów po sumie, także pod inną nazwą, i wysyła razem z resztą.
- xemu: ustawienia w folderze EmuStartu zamiast w profilu Windows, wpisane trzy pliki, bez ekranu powitalnego. Pusty dysk konsoli z oficjalnego wydania projektu xemu, osobny dla każdego gracza, bo są na nim zapisy gier.
- Pliki, które emulator musi sam zainstalować (oprogramowanie PS3 i PS Vita), klient instaluje przed pierwszą grą, z widocznym postępem.
- Każdy emulator samodzielny z własną listą dostaje osobny pakiet, który powstaje tylko wtedy, gdy na serwerze są gry z tej konsoli. Bez nich duże oprogramowanie PS3 i PS Vita nie jest pobierane.
- Eden i Citron (Switch): plik kluczy z folderu BIOS-ów trafia do emulatora przed pierwszą grą.
- Poprawka po przeglądzie kodu: przerwana instalacja oprogramowania konsoli zaczyna się od nowa przy następnej grze, zamiast uchodzić za gotową.
- Brak pliku: gra się nie uruchamia, a strona gry mówi zwykłym językiem, czego brakuje i że dodaje to administrator serwera. Panel pokazuje brakujące pliki z nazwą i platformą.
- Testy: każdy emulator z katalogu ma opis potrzeb albo jawny wpis, że niczego nie potrzebuje; zła suma jest odrzucana; ustawienia xemu po przygotowaniu; komunikat przy braku.
- Nie wchodzi: pobieranie BIOS-ów z internetu. Są objęte prawami autorskimi i dostarcza je administrator.

Zakres systemowy: wszystkie 20 emulatorów z katalogu, panel (lista BIOS-ów), pakiet BIOS-ów, uruchamianie gry na pulpicie, TV i Decku.

Poprzednie wersje: `emulators.py` starego EmuStartu znał tylko argumenty startu xemu, a `ingame.py` przygotowywał pliki systemowe jedynie dla DuckStation i PCSX2. Przeniesione: oba te przypadki, już działają. Dodane: reszta emulatorów, bo stary program też ich nie obsługiwał.

U innych użytkowników: lista i sumy są takie same dla każdego, nic nie zależy od nazw folderów jednego serwera. Bez plików widać, czego brakuje, zamiast pustego okna emulatora.

### Plan: 8-33 — długie zadanie nie blokuje programu

Zgłoszenie użytkownika 2026-12-25: w trakcie instalacji gry nie dało się zmienić widoku na TV. Zmiana zadziałała dopiero po końcu instalacji.

Przyczyna: instalacja, naprawa, usuwanie i uruchomiona gra działają w tym samym wątku co krótkie polecenia. Ustawienia, otwarcie strony innej gry, ulubione i wybór emulatora czekają w kolejce do ich końca.

- Długie zadania dostają własny wątek, własne połączenie z bazą oraz własny instalator i uruchamianie gier. Wątek krótkich poleceń zostaje zawsze wolny.
- Zadania nadal idą po jednym. Kolejne czeka w kolejce zadań i nie blokuje reszty programu.
- Ustawienie działa na ekranie od razu po wyborze, zanim zostanie zapisane. Odrzucona wartość wraca do poprzedniej.
- Do kolejki zadań trafia też wszystko, co zmienia te same pliki: zapisy gry, przywracanie ustawień emulatora, wysyłanie zapisów i pobieranie emulatorów w tle.
- Zmiana gracza, aktualizacja programu i zamknięcie czekają na bezpieczne przerwanie zadania, jak dotąd.
- Osobna usterka z tego samego zgłoszenia: samo przejście na widok TV zatrzymało okno na 3,3 s. Najpierw pomiar na bibliotece 35 tysięcy gier, potem naprawa przyczyny.
  Wynik pomiaru: samo zbudowanie widoku TV trwa 13 ms, więc widok nie jest przyczyną. Zaległe zmiany ustawienia po zakończeniu instalacji wykonywały się jedna po drugiej, każda z przełączeniem pełnego ekranu; po tej zmianie nic się nie odkłada.
  Ten sam pomiar pokazał drugą przyczynę zacięć: układanie serii 34 tysięcy gier zajmuje oknu 0,28 s po każdej porcji rozpoznanych serii (84 ze 131 zacięć w dzienniku). Dla bibliotek powyżej 2000 gier liczy się teraz w tle.
- Testy: w trakcie trwającego zadania działa zmiana ustawienia, otwarcie innej gry i ulubione; dwa zadania nie nakładają się; zamknięcie w trakcie niczego nie gubi.
- Nie wchodzi: dwa pobierania naraz i lista kolejki na ekranie.

Zakres systemowy: wszystkie zadania klienta uruchamiane przez `runJob` (instalacja, przejęcie, DLC, extras, sprawdzanie, naprawa, usuwanie, gra) i wszystkie polecenia ekranów; pulpit, TV i Deck; GOG, Steam i emulatory.

Poprzednie wersje: `goglib.py` i `launcher.py` starego EmuStartu miały osobny wątek zadań i osobny wątek gry, a `library.py` otwierał połączenie z bazą dla każdego wątku. Przeniesione: osobny wątek i osobne połączenie. Pominięte: osobny wątek dla każdej drobnej operacji, bo krótkie polecenia zostają w jednej kolejności.

U innych użytkowników: przy wolnym łączu instalacja trwa godzinami, więc blokada była tam jeszcze bardziej dokuczliwa. Zmiana nie zależy od szybkości sieci ani dysku.

### Plan: 8-32 — sortowanie i filtry biblioteki

- Sortowanie: dochodzą „Ostatnio grane”, „Najdłużej grane” i „Największe”. Gry bez tych danych stoją na końcu, według tytułu.
- Filtry: dochodzą region i producent, a w „Pokazuj gry” także „Grane” i „Niegrane”. Przy każdej wartości stoi liczba gier. Producenci są od największej liczby gier, reszta według nazwy.
- Filtry są pamiętane osobno dla każdej platformy i każdego gracza, także po zamknięciu programu. Sortowanie i „Pokazuj gry” zostają wspólne dla całej biblioteki, jak dotąd.
- Serwer dosyła w bibliotece region, producenta i rozmiar gry. Dane już ma, niczego nie pobiera. Zmiana danych gry podnosi jej numer zmiany, więc klient dostaje tylko różnice.
- Rozmiar gry z ROM-em to największa z jej wersji. Czas gry i data ostatniej gry pochodzą z gier uruchomionych na tym komputerze.
- Zakres systemowy: jedna lista gier (`LibraryModel`) dla pulpitu, TV, serii, kolekcji i Decka oraz jedno menu filtrów `LibraryFilter.qml`; wszystkie platformy, GOG i Steam.
- Poprzednie wersje: `options.js` starego EmuStartu. Przeniesione: region, producent, grane i niegrane, sortowanie według ostatniej gry, czasu i rozmiaru, pamięć osobno dla platformy, liczby przy wartościach. Pominięte: „tylko przypięte”, bo są ulubione i kolekcje.
- U innych użytkowników: filtr bez żadnej wartości na danej platformie nie jest pokazywany, więc biblioteka bez opisów nie ma pustych list.
- Po wybraniu wartości podświetlenie zostaje na zmienionym filtrze, zamiast wracać na górę listy.
- Rozmiar gry GOG to obecna wersja pakietu na serwerze, liczona jak w panelu. Zmiana albo wycofanie wersji odświeża grę na liście.
- Teksty z zewnętrznych opisów (tytuł, producent, wydawca, gatunki) są przed wysłaniem czyszczone ze znaków, których klient nie przyjmuje. Jedna taka nazwa zatrzymałaby całą listę.
- Po aktualizacji serwera każdy klient raz pobiera listę gier od nowa. Serwer i klienty trzeba zaktualizować razem: starszy klient nie przyjmie nowej listy.
- Gry ze Steama uruchomione z EmuStartu też liczą się jako grane, z czasem gry.
- Nie wchodzi: czas gry z innych komputerów gracza, rozmiar instalatorów GOG, których serwer jeszcze nie pobrał.

### Plan: 8-31 — ustawienia platformy

Zgłoszenie użytkownika 2026-12-25: emulator całej platformy dało się zmienić tylko ze strony gry, a strona gry ma zmieniać wyłącznie tę grę.

- Opcje platformy otwierane z samej platformy: w TV przyciskiem z paska podpowiedzi na liście platform, na pulpicie prawym przyciskiem myszy na platformie. Pozycje: „Emulator” i „Ukryj platformę”.
- Ustawienia → Emulatory → „Emulatory platform”: lista wszystkich platform z wybranym emulatorem.
- Ze strony gry znika „Emulator systemu”. Zostaje „Emulator”, tylko dla tej gry i ważniejszy od wyboru platformy.
- Panel serwera, nowy dział „Platformy”: domyślny emulator każdej platformy dla wszystkich graczy, z powrotem do kolejności z katalogu. Wybór ma własną tabelę, bo kolejność z katalogu jest wpisywana od nowa przy każdym starcie serwera.
- Wybór dla gry, wybór dla platformy i ukrycie platformy są osobne dla każdego gracza; panel ustawia tylko wartość dla graczy bez własnego wyboru.
- Kolejność ważności: wybór gracza dla gry, wybór gracza dla platformy, domyślny z panelu, katalog.
- Serwer pobiera emulator wybrany w panelu, jeśli jeszcze go nie ma. Do tego czasu gry używają dotychczasowego.
- Serwer podaje jednym zapytaniem platformy konta, dostępne emulatory i obecny wybór. Zapis używa istniejącego adresu.
- „Automatycznie” przywraca wybór serwera. Wybór zostaje na koncie gracza, więc działa na wszystkich jego komputerach.
- Ten sam dział: skanowanie ROM-ów jednej platformy, która ma już gry. Pierwszą grę nowej platformy znajduje pełny skan. Czyta tylko foldery tej platformy, a gry pozostałych zostawia bez zmian, także przy usuwaniu wpisów po zniknięciu pliku.
- Folder platformy, którego nie da się odczytać, nie jest traktowany jak pusty: skan, także pełny, niczego wtedy nie usuwa z listy. Niedostępny folder biblioteki nie przerywa skanu pozostałych.
- Nie wchodzi: zmiana wyboru bez połączenia z serwerem.

Zakres systemowy: wszystkie platformy z grami emulowanymi, pulpit, TV i ustawienia; GOG i Steam nie mają emulatora, więc dostają tylko ukrywanie.

Poprzednie wersje (EmustartNXT: `options.js`, `app.js`, `api.py`, `emuchoice.py`):
- opcje systemu na liście platform: przeniesione, z widocznym przyciskiem zamiast przytrzymania A;
- emulator systemu w opcjach i w Ustawieniach: przeniesione;
- zalecany emulator i rdzeń systemu ustawiany w panelu serwera (`srvapi.py`, `libsync.py`): przeniesione;
- wybór zapisany na koncie, wspólny dla komputerów gracza: przeniesione wcześniej;
- ukrywanie systemu z listy: przeniesione, przywracanie jak dotąd w Ustawieniach;
- pobieranie brakującego emulatora: pominięte, emulatory instalują się same z serwera;
- logo, poświata i nazwa systemu zmieniane przez administratora: pominięte, to osobny zakres grafik platform.

U innych użytkowników: lista pokazuje platformy i emulatory z ich serwera; bez zmiany wyboru wszystko działa jak dotąd.

### Plan: 8-30 — gry Xbox 360 ze sklepu (zaakceptowane 2026-12-25)

Gry pobrane ze sklepu leżą w folderach nazwanych numerem (`58410968/000D0000/<plik bez rozszerzenia>`), więc biblioteka pokazuje numer.

- Skan serwera czyta tytuł z nagłówka pliku gry. Znaki ™, ® i © znikają z tytułu; wersja próbna dostaje dopisek „(Demo)” i podlega filtrowi dem.
- Folder z samymi dodatkami albo aktualizacjami nie jest grą i nie trafia na listę.
- Do emulatora idzie plik gry, a nie pierwszy z brzegu dodatek z tego samego folderu.
- Gra ze sklepu i z płyty o tym samym tytule to jedna gra z dwiema wersjami, jak na innych systemach.
- Ustawienia → Emulatory: „Pełna wersja gier Xbox 360 ze sklepu”, domyślnie wyłączona. Włączona dodaje Xenii `--license_mask=1`. Wybór jest gracza i działa na
  wszystkich jego komputerach.
- Select + R3 robi zrzut ekranu w Xenii. Home otwiera menu EmuStart; zapisów stanu ani pauzy Xenia nie udostępnia.
- Nie wchodzi: instalowanie dodatków i aktualizacji w Xenii, ikona z nagłówka jako okładka, język gry i inne opcje Xenii.
- Skutek uboczny: gra dostaje nowy klucz z tytułu, więc ulubione i czas gry zapisane pod numerem zostają pod starym wpisem.

Zakres systemowy: jedna reguła rozpoznawania plików sklepu dla skanu i dla wyboru pliku startowego. W pozostałych systemach nie ma gier z numerem zamiast tytułu.

Poprzednie wersje: `scanner.py` i `launcher.py` pokazywały nazwę folderu i oddawały emulatorowi cały folder; brak odpowiednika, więc nic do przeniesienia.

U innych użytkowników: działa po skanie, bez ustawień i bez internetu; foldery z własną nazwą zostają bez zmian.

Sprawdzenie: testy skanu, wyboru pliku i startu Xenii.

### Plan: 8-29 — dokumenty wewnętrzne poza repozytorium (zlecone 2026-12-25)

- Katalog `docs/security` znika z repozytorium i trafia do `.gitignore`; dokumenty są przechowywane lokalnie. README traci odnośnik.
- Bez zmian: kod, testy i działanie programu. Numery wymagań w komentarzach zostają.
- Zakres systemowy: jedyny katalog z takimi dokumentami; pozostałe odwołania to nazwy w komentarzach, nie odnośniki do plików.
- Poprzednie wersje (EmustartNXT, `README.md`): krótki dział dla użytkownika o jego danych pominięty, bo to nie dokument wewnętrzny;
  opis w nagłówku `secure.py` pominięty, bo to komentarz do kodu. Dokumentów wewnętrznych tam nie było: brak odpowiednika.
- U innych użytkowników: nic się nie zmienia.

### Plan: 6d-4 — wzmocnienie PIN-u gracza (zlecone 2026-12-25)

- Wzmocnienie ochrony PIN-u; szczegóły celowo poza repozytorium. Usunięcie PIN-u wymaga podania obecnego.
- Bez zmian: PIN jest blokadą na ekranie, nie ochroną plików. Zapomniany PIN: usunięcie gracza i dodanie od nowa.
- Zakres systemowy: jedna wspólna funkcja dla obu miejsc, które przyjmują PIN, w widoku pulpitu i TV.
- Poprzednie wersje (`pinauth.py`, `profiles.py`): zasady przeniesione, skrót scrypt pominięty, bo PIN leży już zaszyfrowany kluczem Windows.
- U innych użytkowników: działa bez ustawień; istniejące PIN-y zostają.
- Sprawdzenie: testy rdzenia i ekranu ustawień.

### Plan: 8-28 — kafelki na całą szerokość i animacje bez czarnego mignięcia (zgłoszone 2026-12-25)

- Siatka na pulpicie dzieli całą szerokość między kolumny. Kafelki gier i serii rosną, zamiast zostawiać pusty pas po prawej.
- Okładka i tło zostają pod animacją, aż ta całkiem je zasłoni. Dotąd obraz znikał od razu, a animacja wchodziła przez ćwierć sekundy.
- Odświeżenie listy w tle nie uruchamia już animacji od nowa (8-25).

Nie wchodzi: ręczna zmiana wielkości kafelków. Animacja, która sama kończy się ciemnością, dalej tak się kończy.

Zakres systemowy: wspólny kafelek okładki (pulpit, TV), tło gry (TV i szczegóły) i pasek Decka, czyli każde miejsce z animacją nad
obrazem; siatka pulpitu dla gier, serii i kolekcji. Karuzela TV i wybór grafik już wypełniają swoje pole.

Poprzednie wersje: `igdbseries.py` nie dotyczy widoku (brak odpowiednika); widok starego klienta nie był sprawdzany.

U innych użytkowników: szerokość liczona z okna, działa na każdym ekranie.

### Plan: 8-27 — jedna seria mimo różnej pisowni nazwy (zgłoszone 2026-12-25)

Serwisy podają tę samą serię jako „X”, „The X”, „x” albo „X video games”, więc powstawały dwa kafelki albo grupa w grupie o tej samej
nazwie. Zostaje jedna pisownia, najczęstsza w bibliotece gracza.

Zakres systemowy: wspólne budowanie drzewa serii, z którego korzystają pulpit, TV i Deck. Zapisane dane serii się nie zmieniają.

Poprzednie wersje: `igdbseries.py` brał nazwę serii wprost z IGDB, bez świata i marki; łączenie pisowni to brak odpowiednika.

U innych użytkowników: działa bez ustawień.

### Plan: 8-26 — więcej gier rozpoznanych w seriach (zaakceptowane 2026-12-25)

- Gdy nie ma dokładnie tego samego tytułu, wystarcza podobny (80%), ale tylko na tej samej platformie i z tymi samymi liczbami w tytule.
- Szukane są też tytuły pozostałych wydań tej samej gry i sam początek tytułu, przed podtytułem.
- Platformy, których program dotąd nie znał z numeru IGDB, dostają swój numer.
- Gry nieznalezione wcześniej są po aktualizacji szukane jeszcze raz. Gry znane, ale bez serii, nie.

Zakres systemowy: jedno miejsce rozpoznawania serii dla wszystkich platform. Na losowym 1000 nierozpoznanych gier z całej biblioteki reguła
znajduje 152 (około 15%).

Poprzednie wersje: z `igdbseries.py` przeniesione: próg 0,80, nazwy alternatywne, zgodna platforma, szukanie po początku tytułu; z
`art_sources.py` przeniesiona miara podobieństwa. Pominięte: zgodność bez platformy i przy innych liczbach w tytule, bo na próbce
dawała błędne gry.

U innych użytkowników: potrzebny klucz IGDB, jak dotąd.

### Plan: 8-25 — przewinięta lista nie wraca sama na górę (zgłoszone i zaakceptowane 2026-12-25)

Pobieranie grafik i serii w tle co chwilę wczytywało całą bibliotekę od nowa. Widok gubił wtedy przewinięcie i wracał do zaznaczonej gry.

- Te same gry na liście: zmieniają się tylko dane kafelków (okładka), lista się nie przeładowuje. Dotyczy pulpitu, TV, Decka i listy platform.
- Lista rzeczywiście się zmieniła (nowa gra, zmiana serii, ukrycie systemu): widok wraca do tego samego miejsca i tej samej zaznaczonej gry.
- Zmiana filtra, szukania, sortowania i wejście do serii zaczynają od góry jak dotąd.

Zakres systemowy: wspólny model biblioteki i lista platform, czyli wszystkie widoki, które z nich korzystają. Pozostałe listy (ustawienia,
zapisy, gracze, Deck) mają za model liczbę wierszy albo własną listę i praca w tle ich nie przewija.

Poprzednie wersje: `app_state.cpp` miał już takie porównanie tylko dla Decka; jest przeniesione do modelu wspólnego. W starym serwerze
(`igdbseries.py`) brak odpowiednika, bo nie ma on listy gier; widok starego klienta nie był sprawdzany.

U innych użytkowników: działa bez ustawień.

### Plan: 6c-5 — zapisy gier GOG osobno dla gracza i na wszystkich jego komputerach

Ostatni krok zaakceptowanego planu 6c. Gra GOG zapisuje tam, gdzie chce: we własnym folderze, w Dokumentach albo w AppData. Zapisy domowników
mieszają się więc na jednym komputerze i nie trafiają na inne.

| Element | Zasada |
|---|---|
| Spis miejsc | `client/ui/data/gog_saves.json` z ludusavi-manifest (MIT), 7614 gier z zapisami; dołączony do klienta, w bibliotece testowej obejmuje 487 z 572 gier GOG |
| Dopasowanie | Tylko po numerze produktu GOG. Kilka wpisów: ten o tytule gry, inaczej gra jest traktowana jak bez reguły |
| Przed grą | Ten sam gracz co ostatnio: wymiana z serwerem i podmiana tylko wtedy, gdy serwer ma nowsze. Inny gracz: pliki poprzedniego do jego paczki, potem wchodzą pliki tego |
| Po grze | Zmienione pliki do paczki gracza i na serwer. Pliki zostają też na swoim miejscu, bo grę można uruchomić poza EmuStart |
| Pierwszy raz | Pliki, które już są na komputerze, należą do pierwszego gracza. Gdy ma on zapisy na serwerze, decyduje gracz, a po świeżej instalacji wygrywa serwer |
| Ustawienia gry | Zostają na komputerze (rozdzielczość i karta graficzna zależą od niego) |
| Bez reguły, tylko rejestr | Zapisy zostają na komputerze, a program to mówi |
| Własne miejsce | Gracz może wskazać folder zapisów gry, której nie ma w spisie; dotyczy tylko tego komputera |

Paczka gry ma podfolder na każdą regułę (skrót jej tekstu), więc drugi komputer odtwarza pliki w swoich folderach, także przy Dokumentach na
innym dysku. Wersje, konflikty, kopie i zaległości obsługuje istniejąca wymiana zapisów (`SaveSync`).

Bezpieczeństwo:
- Spis jest częścią podpisanego programu, a nie odpowiedzią serwera. Serwer wskazujący foldery mógłby czytać dowolne pliki gracza albo wstawić
  program do Autostartu. Z tego powodu nie ma poprawek reguł na serwerze, które wymieniał plan 6c; poprawki przychodzą z nową wersją klienta.
- Reguła obejmująca cały folder systemowy jest pomijana. Dowiązania nie są śledzone.
- Plik z serwera wchodzi tylko pod regułę tej gry i nigdy jako program, skrypt ani biblioteka (`.exe`, `.dll`, `.bat`, `.lnk` i podobne).
- Najwyżej 1000 plików i 1 GiB na grę; większy zbiór zostaje na komputerze z komunikatem.
- Treść zapisu wczytuje gra, więc błąd w samej grze przejęty serwer mógłby wykorzystać. Program temu nie zapobiegnie.

Po przeglądzie bezpieczeństwa:
- Usunięciem przez gracza jest tylko zniknięcie pliku ze zbioru, w którym zostały inne jego pliki. Nie jest nim ponowna instalacja,
  aktualizacja, inny folder, odłączony dysk ani zmiana wielkości liter w nazwie.
- Aktualizacja, zmiana DLC i odinstalowanie najpierw zabierają zapisy z folderu gry, a gdy się nie da, robią kopię.
- Gdy zapisów poprzedniego gracza nie da się zabrać, gra nie startuje dla następnego.
- Wskazany folder zapisów należy do komputera, nie do gracza. Generator spisu zachowuje stare reguły obok poprawionych.

Poprzednie wersje (EmustartNXT `gogsaves.py`, `saverules.py`): przeniesione dopasowanie po numerze, rozwijanie symboli, ochrona folderów
systemowych, limit rozmiaru, zasada pustego folderu i zwycięstwo serwera po świeżej instalacji. Inaczej: spis w kliencie zamiast
pobierania co tydzień przez serwer, własne miejsce to wybór folderu zamiast wpisywania wzorca. Pominięte: synchronizacja ustawień gry
(tam domyślnie włączona), poprawki na serwerze oraz ekran przywracania kopii; kopie i wersje na serwerze powstają, ale przywraca się je ręcznie. Tam zapisy nie były rozdzielone między graczy.

Zakres systemowy: jedna reguła dla wszystkich gier GOG, ten sam mechanizm paczek co przy emulatorach. Steam ma własną chmurę.
U innych użytkowników: bez ustawień, spis jest w programie. Foldery bierze z Windows, nie z założonych ścieżek.

### Plan: 8-24 — klient zamyka się porządnie i nie gubi pracy w toku (zaakceptowany 2026-12-25)

Ustalenia z audytu całego repozytorium, każde sprawdzone w kodzie przed poprawką.

| Ustalenie | Zmiana |
|---|---|
| F-04: przy wyjściu wątki klienta i panelu ucinał koniec procesu | klient, panel i okno serwera zatrzymują je przed wyjściem z `main` |
| F-04a: pobieranie emulatorów w tle nie znało prośby o koniec | osobna flaga zamykania wstrzymuje je przy najbliższym kawałku pliku |
| F-04b: rozpoznawanie serii trzymało zamykanie do 30 s | zapytania w toku są przerywane, jak przy grafikach |
| F-04c: nowe zadanie kasowało prośbę o koniec | flagi zamykania nikt nie zeruje, a zadanie po niej się nie zaczyna |
| Przegląd: gra albo nowa wersja programu mogła wystartować już po prośbie o koniec | sprawdzenie w jednym miejscu, przez które idzie każda gra, i przed podmianą programu |
| F-05: odświeżenie biblioteki na chwilę pokazywało pustą listę | jedna wymiana zawartości zamiast dwóch |
| F-01: wysyłka przerwana limitem czasu zostawiała zapis wskazujący na zwolnioną pamięć | połączenie jest zamykane, a zapis kończy się przed wyjściem z funkcji |
| F-08: nowy wybór DLC i dziennik podmiany szły w dwóch transakcjach | jedna transakcja |
| F-15: nowa instalacja nie ponawiała, gdy serwer w trakcie wycofał wersję | ta sama reguła co przy aktualizacji, w jednym miejscu dla gier i emulatorów |

Zamykanie wstrzymuje pobieranie, a nie anuluje: anulowanie usuwa pobrane pliki. Dotyczy to też zmiany gracza w trakcie pobierania.
Klient czeka na wątek najwyżej 5 s. Gdy gra działa albo serwer nie odpowiada, kończy się jak dotąd, a zapisy dośle następny start.

Poprzednie wersje (Lumen `index.ts`, silnik `goginstall.py`): przeniesione dwie zasady, czyli zatrzymanie pracy przed wyjściem oraz
wznawianie przerwanej instalacji.

Zakres systemowy: wszystkie trzy programy z oknem (klient, panel, serwer z panelem), wszystkie zadania klienta idące przez `runJob`,
pobieranie nowej wersji programu i oba miejsca instalujące pakiety.
U innych użytkowników: bez nowych ustawień i bez zmian w bazie.

### Plan: 8-23 — serwer nie blokuje bazy na czas sieci i dysku, szybciej się zamyka (zaakceptowany 2026-12-25)

Ustalenia z audytu całego repozytorium, każde sprawdzone w kodzie przed poprawką.

| Ustalenie | Zmiana |
|---|---|
| F-03: plan pobierania gry GOG czekał na wątki z siecią, trzymając blokadę bazy | `check_game` oddaje blokadę na cały odczyt planu; zagnieżdżone `DbLock::unlocked` nic nie robi |
| F-04d, F-04e: zamykanie serwera nie przerywało zapytań do GOG, a żądania czekające na swoją kolej nie widziały przerwania | `Server::stop` przerywa trzech klientów GOG; zadania wracają do kolejki bez błędu i bez przesunięcia punktu kontrolnego |
| Przegląd: przerwane pobieranie kawałków ponawiało każdy z nich trzy razy z odstępem | przy zamykaniu bez ponowień; język nie jest wtedy uznawany za wycofany |
| F-02: zmiana biblioteki mogła wyjść do klienta przed `hello` | kolejka połączenia przyjmuje ramki dopiero od `hello`; wcześniejsze zmiany obejmuje jego `server_rev` |
| F-09a: sprzątanie magazynu przeglądało dysk i pytało bazę o każdy plik pod jedną blokadą | przegląd dysku bez blokady, sprawdzanie i usuwanie paczkami po 1000 plików |
| F-09b: każda paczka sprzątania czytała wszystkie wycinki SFC | bez nowych wersji pakietów odczyt jest pomijany |

Odświeżenie tokenu GOG ma osobnego klienta, którego zamykanie nie przerywa: urwana odpowiedź mogłaby zgubić nowy token i wylogować konto.

Bez zmian: F-07 (plik ROM, który wrócił na dysk, jest liczony od nowa i dopiero wtedy ma stan `ok`; przywrócenie `ok` bez liczenia
przepuściłoby plik wcześniej oznaczony jako zmieniony) i F-14 (pojedynczą nieudaną grę sprawdza okresowe sprawdzenie).

Poprzednie wersje (EmustartNXT `gogarchive.py`, `server.py`): brak odpowiednika. Praca szła w wątkach `daemon`, które system ucinał przy
wyjściu, a jednej wspólnej blokady bazy nie było.

Zakres systemowy: sprawdzone wszystkie miejsca w `server/gog`, które czekają na wątki robocze, i wszyscy klienci HTTP serwera. Klient logowania
Google zostaje: działa w żądaniu, nie w zadaniu, i ma własny limit czasu.
U innych użytkowników: bez nowych ustawień i bez zmian w bazie.

### Plan: 6c-4 — zapisy pozostałych emulatorów osobno dla gracza i gry

Krok zaakceptowanego planu 6c. Naprawia też utratę zapisów: mGBA, melonDS i ares domyślnie zapisują obok pliku gry, a grę z archiwum klient
rozpakowuje do folderu roboczego i po wyjściu kasuje razem z zapisem.

Różnica wobec tabeli planu 6c: tam pliki gry miały być wybierane po numerze gry albo płyty. Tutaj do paczki trafia to, co gra dodała albo
zmieniła, więc nie trzeba czytać numerów z obrazów płyt ani zgadywać nazw.

| Emulator | Sposób |
|---|---|
| mGBA, melonDS, ares, Snes9x | Własny folder zapisów i stanów na czas gry |
| PPSSPP, Dolphin, Flycast, RPCS3, Vita3K, Xenia | Wspólny folder: przed grą wchodzą zapisy tej gry i gracza, po grze wracają do jego paczki |
| xemu i pozostałe | Zapisy zostają w emulatorze, wspólne dla graczy; program to mówi |

Poprzednie wersje (EmustartNXT `savebundles.py`): przeniesione są foldery zapisów każdego emulatora i kopia przed podmianą. Pominięte jest
rozpoznawanie po numerze gry, wspólne grupy zapisów różnych rdzeni i nauczone nazwy, bo wymiana na czas gry ich nie potrzebuje.

- Zapis innej gry albo gracza o tej samej nazwie nie ginie: przed podmianą idzie do `data/zapisy-emulatorow`. Tam trafia też zapis usunięty w grze.
- Po awarii zapisy przerwanej gry są zabierane, zanim klient wymieni cokolwiek z serwerem.
- Zapis sprzed tej zmiany zostaje w emulatorze, dopóki gra go nie zmieni; wtedy przechodzi do gracza, który gra.
- Flycast: tylko karty pamięci jednej gry. Karty wspólne dla wszystkich gier zostają w emulatorze.
- Xenia: zapisy leżą pod numerem profilu emulatora, więc na drugim komputerze z innym profilem gra ich nie zobaczy.

Nie obejmuje: ekranu „Zapisy” (sloty, lista stanów) dla tych emulatorów, przenoszenia dotychczasowych zapisów mGBA, melonDS, ares
i Snes9x (leżą obok pliku gry albo w folderze emulatora; pliki zostają, ale gra zaczyna od nowego folderu), gier GOG (6c-5).
Jedyny zapis usunięty w grze wróci z serwera przy następnym uruchomieniu.
Zakres systemowy: wszystkie rodziny emulatorów z programu; każda ma folder na grę, wymianę na czas gry albo jawny komunikat.
U innych użytkowników: bez ustawiania czegokolwiek; ścieżki są liczone od folderu programu.

### Plan: 6d — kilku graczy na jednym komputerze, jeden gracz na wielu (zaakceptowany 2026-12-25)

Wymóg użytkownika 2026-12-25: każdy użytkownik ma swoje ustawienia, grafiki, ustawienia emulatorów i zapisy. Jeden użytkownik może mieć
wiele urządzeń, a z jednego urządzenia może korzystać wielu użytkowników.

Stan obecny: zapisy, wybrane grafiki, kolekcje, serie, wybór emulatora i wersji należą do konta i wędrują między urządzeniami. Wspólne dla
wszystkich na komputerze są ustawienia emulatorów, układ Decka, ukryte gry i serie oraz wygląd. Komputer pamięta jedno konto, a zmiana konta
to ponowne łączenie z serwerem.

Poprzednie wersje (EmustartNXT `profiles.py`, `ingame.py`): do przeniesienia są ustawienia emulatorów osobno dla gracza, lista wartości
zależnych od komputera (ścieżki, karta graficzna, dźwięk), usuwanie haseł i tokenów z kopii, wykrywanie zmian zrobionych w samym
emulatorze, historia 10 zmian z cofnięciem i PIN gracza. Pominięte: dowiązania folderów i blokada profilu, bo zapisy mają już foldery kont.

| Krok | Zakres |
|---|---|
| 6d-1 | Kilka kont na jednym komputerze: wybór gracza przy starcie i w menu (pulpit, TV), dodanie i usunięcie konta, opcjonalny PIN. Gry, emulatory i pobrane pliki grafik są wspólne, reszta osobna |
| 6d-2 | Ustawienia klienta dzielą się na konto (wygląd, ukryte gry i serie, układ Decka) i urządzenie (foldery, pady, limity pobierania). Część konta przechowuje serwer |
| 6d-3 | Ustawienia emulatorów na konto: przed grą wczytane, po grze zapisane i wysłane. Wartości zależne od komputera zostają na nim, hasła i tokeny nie są wysyłane. Historia z cofnięciem |

Start nowego gracza na komputerze: kopia wyborów grafik, wyglądu, układu Decka i ustawień emulatorów pierwszego gracza; późniejsze zmiany są
osobne. Kto ma już własne na serwerze, dostaje swoje. Zapisy, hasła, konto RetroAchievements, ukryte gry, kolekcje i poprawki serii zaczynają
się od zera. Bez hardlinków: emulator pisze w istniejącym pliku i zmieniłby ustawienia obu graczom, a pliki grafik są wspólne po sumie SHA-256.

Szczegóły 6d-1:
- Zmiana gracza uruchamia program od nowa, więc żaden ekran ani zadanie w tle nie trzyma danych poprzedniego. Trwające zadanie w tle dokończy się po powrocie.
- Pytanie „Kto gra?” pojawia się przy więcej niż jednym graczu albo przy PIN-ie. Start razem z Windows wczytuje ostatniego gracza bez PIN-u.
- PIN (4–8 cyfr) chroni przed pomyłką, nie przed kimś z dostępem do plików. Zapomniany: usunięcie gracza z komputera i dodanie od nowa.
- Usunięcie gracza wykonuje się przy ponownym starcie, zanim program otworzy czyjekolwiek dane. PIN-u, którego nie da się odczytać, nie
  uznaje się za brak PIN-u.
- Połączenie gracza z innym kontem czyści jego niewysłane sesje i ustawienia, żeby nie trafiły na cudze konto.
- Klucze serwisów grafik są osobiste: nowy gracz wpisuje własne. Skopiowane grafiki widzi od razu.
- Ustawienia emulatorów są wspólne do kroku 6d-3.

Szczegóły 6d-2:
- Na serwer idą (`/me/settings`): animacje, wygląd serii, ukryte platformy, rodzaje gier i serie, sortowanie, filtr „pokaż”, układ Decka
  i tryb hardcore. Zmiana bez połączenia czeka i idzie przy następnym.
- Osobne dla gracza na każdym komputerze, bo zależą od ekranu: widok (pulpit albo TV), wielkość logo i okładek, włączony Deck.
- Wspólne dla komputera: foldery, kolejność padów, sprawdzanie aktualizacji.
- Drugi włączony komputer zobaczy zmianę przy następnym połączeniu, nie od razu.

Szczegóły 6d-3:
- Kopia ustawień gracza leży obok jego zapisów (`saves/<konto>/<emulator>/_/ustawienia`) i wędruje na serwer tak samo jak one: dosyłanie
  zaległości, kopie przed podmianą i 10 poprzednich wersji. Dwa urządzenia zmienione naraz: wygrywa nowsza zmiana, starsza zostaje w historii.
- Przed grą ustawienia gracza wchodzą do emulatora, po grze wracają do kopii. Ustawienia zmienione w samym emulatorze dostaje ten, kto grał ostatnio.
- W kopii nie ma wartości komputera (ścieżki, karta graficzna, dźwięk, okno) ani haseł i tokenów. Przy wczytaniu zostają te z komputera.
- Gracz bez własnych ustawień zaczyna od kopii pierwszego gracza, a gdy jej nie ma, od tego, co jest w emulatorze.
- Lista plików i wartości komputera dla RetroArch, DuckStation, PCSX2, Dolphin, PPSSPP, RPCS3 i Vita3K pochodzi ze starej wersji. Nowe są ares,
  Flycast, melonDS, mGBA, Snes9x, xemu i Xenia: same pliki ustawień i ogólna reguła (ścieżki, hasła, karta i dźwięk zostają na komputerze).
- Ustawienia → Emulatory: poprzednie wersje ustawień każdego emulatora i przywrócenie wybranej. Przywrócenie też da się cofnąć.
- Kopiowane są tylko pliki tekstowe, które umiemy przefiltrować, do 1 MB. Reszta (np. presety shaderów RetroArcha, tekstury) zostaje
  na komputerze, wspólna dla graczy.
- Plik z serwera nie ustawi ścieżki, adresu, wtyczki ani hasła (T-74). Uszkodzony plik jest pomijany.
- Ustawienia z gry przerwanej awarią należą do gracza, który grał, a nie do poprzedniego.
- Różnica wobec starej wersji: plik, którego gracz nie ma, znika z emulatora na czas jego gry (np. ustawienia jednej gry zrobione przez innego
  gracza). Stara wersja go zostawiała, więc przechodził na drugiego gracza. Podmienione pliki mają kopię w `data/ustawienia-emulatorow`.

Zakres systemowy: każda tabela, plik i klucz ustawień klienta dostaje jednego właściciela, konto albo urządzenie; żadnego „wspólnego przez
przypadek”.
U innych użytkowników: jedno konto na komputerze działa bez dodatkowego pytania przy starcie.

### Plan: 6c-3b — obrazki przy zapisach i zapisy Amigi bez plików systemowych

Zgłoszenie użytkownika: przy zapisach z RetroArch nie widać zrzutu ekranu. Przyczyna: klient włączał obrazki stanów, ale nie zapis stanu przy
wyjściu, więc bez ręcznego zapisu nie było czego pokazać. Przy okazji: gra z Amigi wysyłała jako zapis pliki systemowe WHDLoad.

Poprzednie wersje (EmustartNXT `ingame.py`, `savebundles.py`, `savemgr.py`): przeniesione są zapis stanu przy każdym wyjściu z RetroArch
z obrazkiem, brak samoczynnego wczytania, zrzut z wnętrza stanu PCSX2 i DuckStation oraz zapisy Amigi tylko z `WHDSaves`. Pominięte jest
rozpoznawanie podfolderu gry w `WHDSaves`, bo tutaj każda gra ma własny folder.

- RetroArch przy wyjściu zapisuje stan „Automatyczny” z obrazkiem. Gra dalej startuje od początku, chyba że gracz wybierze zapis.
- Stany PS1 i PS2 pokazują obrazek, który emulator trzyma w środku pliku. Nowy format DuckStation (zstd) też, czego stara wersja nie umiała.
- Pliki systemowe WHDLoad nie są wysyłane ani pobierane. Na dysku zostają; w starych paczkach na serwerze są pomijane.

Czego nie zmienia: numerowanych stanów, slotów, kosza, serwera. Zapisy sprzed zmiany i rdzenie bez obsługi stanów dalej nie mają obrazka.
Zakres systemowy: wszystkie rdzenie RetroArch przez wspólne ustawienia oraz wszystkie rodziny emulatorów z listą stanów (RetroArch, PCSX2,
DuckStation); jedno miejsce odczytu obrazka i jedno miejsce wyłączania plików z paczki.
U innych użytkowników: bez ustawiania czegokolwiek; po każdej grze wysyła się dodatkowo jeden stan.

### Plan: 8-22 — gry zainstalowane przez Steam i loga GOG i Steam w Decku

Życzenie użytkownika 2026-12-25: pokazać to, co Steam już zainstalował, i uruchamiać te gry. Instalowanie i usuwanie zostaje w Steamie.
Deck ma pokazywać prawdziwe loga GOG i Steam.

Poprzednie wersje (Lumen, przeczytane `local.ts`, `manifests.ts`, `actions.ts`, `registry.ts` i `steam.test.ts`; PyLinksWeb `scan_pc.py`):
przeniesione są biblioteki z `libraryfolders.vdf` w obu formatach, manifesty, pomijanie narzędzi, uruchamianie przez
`steam://rungameid` i numer uruchomionej gry z rejestru. Pominięte zgodnie z zakresem: konto i klucz Steam Web API, gry niezainstalowane,
kolekcje i skróty Steama, postęp pobierania, instalacja i usuwanie, czas gry. Pominięte są też zapasowe wpisy HKLM i dodatkowe foldery
z `scan_pc.py`: Steam uruchomiony choć raz ma wpis użytkownika, a wszystkie jego dyski są w `libraryfolders.vdf`.

- Klient czyta listę z plików Steama przy starcie i co 30 sekund, bez konta i bez zapisu w folderze Steama. Gry są w bibliotece,
  w „PC”, w kategorii Steam i w Decku.
- GRAJ przekazuje grę Steamowi i czeka na jej koniec, więc Deck i okno wracają jak po innych grach.
- Grafiki, serie i kolekcje działają jak dla pozostałych gier, po numerze Steam.
- Logo GOG pochodzi z zestawu znaków firm i pobiera się tak jak loga platform. W wyborze platform zostaje dotychczasowa ilustracja GOG.

Czego nie zmienia: serwera, gier GOG i emulowanych. Programy kupione w Steamie, które nie są grami, też są na liście, bo pliki Steama ich
nie odróżniają.
Zakres systemowy: sprawdzone wszystkie miejsca czytające lokalną bibliotekę: lista, wyszukiwanie, Deck, grafiki, serie, praca bez serwera
i wymiana całej biblioteki przez serwer, która nie może usunąć gier Steam.
U innych użytkowników: folder Steama z rejestru, dowolna liczba dysków; bez Steama nic się nie pokazuje.

### Plan: 8-21 — kategorie PC, Konsole, Komputery i Arcade

Życzenie użytkownika 2026-12-25: obok „Wszystkie”, „Serie” i „Kolekcje” mają dojść PC (GOG, Steam), konsole, komputery retro i Arcade
(FBNeo, MAME).

Poprzednie wersje (EmustartNXT `systems.py`, `catalog.py`; PyLinksWeb): rodzaj systemu był tam tylko do rozpoznawania automatów,
wyboru kategorii brak odpowiednika.

- Cztery pozycje w liście platform, po „Kolekcjach”, na pulpicie i w TV. Otwierają gry wszystkich platform danego rodzaju, a filtry,
  szukanie i sortowanie działają w nich jak w „Wszystkie”. Pozycja bez gier się nie pokazuje.
- Rodzaj platformy pochodzi z `server/data/systems.json`, wbudowanego w klienta. Neo Geo jest w Arcade.
- Ukryte platformy i rodzaje gier nie wchodzą do kategorii ani do liczników.
- Każda kategoria ma własną ilustrację w stylu pozostałych.

Czego nie zmienia: osobnych platform, serii i kolekcji. Deck nie dostaje kategorii, bo powtarzałyby gry z jego zakładek.
Zakres systemowy: wszystkie 75 platform z katalogu oraz oba ekrany wyboru; nowa platforma w katalogu trafia do kategorii sama.
U innych użytkowników: działa od razu, także bez połączenia z serwerem.

### Plan: 8-20 — wydania jednej gry scala własna lista tytułów

Życzenie użytkownika 2026-12-25: ta sama gra pod różnymi tytułami to jeden tytuł z wyborem wersji, bez LaunchBox i bez szukania plików
przez użytkownika. Pliki na dysku zostają; zmienia się tylko lista gier i domyślna wersja.

Poprzednie wersje (EmustartNXT, przeczytane `library.py` z `HIDE_GROUPS`, `arcade.py`, `launchbox.py`): ukrywanie rodzajów i klony z
automatów już przeniesione; listy tytułów regionalnych brak odpowiednika.

Zmiany:

- `tools/gen_releases.py` tworzy `server/data/releases.json` z danych No-Intro (kartridże), Wikidanych i jednorazowo z list Retool
  (płyty). Licencje pozwalają na rozpowszechnianie; opis i licencja Retool leżą obok pliku. Lista jest częścią serwera.
- Serwer scala wydania po tej liście, przy starcie i po każdym skanie. LaunchBox daje już tylko opisy.
- Beta, prototyp, demo i hack nie łączą dwóch gier. Pod tytułem zwykłej gry są jej wersją, nigdy domyślną, gdy jest zwykłe wydanie.
- Przy tym samym regionie i języku pierwotne wydanie jest przed tańszym wznowieniem.
- Dema i programy z oznaczeniem w tytule, bez nawiasu, są rozpoznawane.
- Prototypy są domyślnie ukryte, jak bety i dema. Kto zapisał własny wybór, ma go dalej.

Czego nie zmienia: automatów, GOG, plików, zapisów i ręcznie wybranych wersji.
Zakres systemowy: wszystkie systemy konsol i komputerów z listy oraz każde miejsce, które wybiera domyślną wersję.
U innych użytkowników: działa od razu po aktualizacji serwera, bez pobierania i ustawień.

### Plan: 8-18 — opisy i łączenie wydań od razu po aktualizacji serwera

Po aktualizacji serwera 2026-12-25 łączenie wydań tej samej gry (8-11) nie zadziałało: robi je import LaunchBox, a ten
czekał na swój dobowy termin. Nowe reguły importu działałyby więc dopiero do 24 godzin po aktualizacji.

1. Zadanie LaunchBox staje w kolejce przy każdym starcie serwera, tak jak sprawdzanie nowych wersji. Bez zmian w bazie,
   grach i regułach kończy się od razu; paczka nadal pobiera się najwyżej raz na 7 dni.

Zakres systemowy: sprawdzone wszystkie zadania dobowe serwera: skan ROM-ów ma już własny wyzwalacz po zmianie reguł,
wydania programu ruszają przy starcie, a sprzątanie, sprawdzanie magazynu i emulatorów nie zależą od wersji serwera.

Poprzednie wersje (EmustartNXT `launchbox.py`): brak odpowiednika, tam bazę budował osobny krok uruchamiany ręcznie.

U innych użytkowników: tak samo, bez ustawień.

### Plan: 8-17 — szybka kopia bazy przed aktualizacją

Zgłoszenie użytkownika 2026-12-25: pierwszy start nowej wersji serwera zapowiada 37 minut na kopię bazy 988 MB.

Przyczyna: `VACUUM INTO` czyta strony w kolejności kluczy, czyli losowo po pliku. Gdy baza nie jest jeszcze w pamięci
systemu, dysk talerzowy daje ok. 0,4 MB/s. Logi: ta sama kopia trwała 25 minut rano i poniżej minuty wieczorem.
Serwer wczytuje bazę po kolei dopiero po aktualizacji.

1. Wczytanie pliku bazy i dziennika po kolei tuż przed kopiowaniem, w jednym wspólnym miejscu (`copy_database`).
2. Okno pokazuje wtedy „wczytywanie bazy”, a po nim jak dotąd postęp kopii i czas do końca.

Zakres systemowy: `copy_database` to jedyne miejsce kopiujące bazę: przed aktualizacją, raz na dobę i na żądanie;
`read_through` przeniesione z `server.cpp`, używają go też sprawdzanie po nagłym wyłączeniu i start serwera.

Poprzednie wersje (EmustartNXT `mediastore.py`, `launchbox.py`): brak odpowiednika, tam `VACUUM` działał w miejscu, bez
kopii przed aktualizacją.

U innych użytkowników: na dysku SSD i przy małej bazie bez zauważalnej różnicy; mało pamięci to najwyżej dawna szybkość.

### Plan: 8-16 — Deck: serie, animowane okładki i start z Windows

Krok 5, ostatni z przyjętej koncepcji Decka (8-14).

1. Serie w „Grupach”: każda seria z co najmniej jedną zainstalowaną grą, na początku ukryta. Gracz zaznacza te, które chce
   mieć na pasku, niezależnie od serii ukrytych w programie. Skład serii pochodzi z całej biblioteki, a zakładka
   pokazuje z niej zainstalowane gry od najstarszej,
   także bez połączenia z serwerem, gdy program ma w widoku tylko zainstalowane gry.
2. Zakładka serii to samo przezroczyste logo, a bez niego nazwa. Ilustracja serii jest przyciemnionym tłem panelu; wyłącza
   się ją w menu Decka, niezależnie od widoków programu.
3. Animowane okładki ruszają się w otwartym panelu, także gdy okno programu jest schowane; stoją po zwinięciu, w trakcie
   gry i na wierszach poza widokiem. Osobny wyłącznik w menu. Przy „Wypełnij, utnij brzegi” okładka się nie rusza:
   odtwarzacz pokazuje animację zawsze w całości.
4. „Uruchamiaj z Windows” w menu i w Ustawieniach → Deck. Program startuje schowany; okno pokazuje się, gdy trzeba
   zarejestrować urządzenie albo Deck jest wyłączony. Wyłączenie Decka usuwa wpis.
5. Po przeglądzie kodu: jedna zakładka na nazwę serii, także gdy seria należy do kilku światów; kliknięcie innego wiersza
   w trakcie zmiany nazwy zapisuje ją właściwej zakładce; wpis autostartu przejmuje tylko program z włączonym Deckiem i
   nie wtedy, gdy dysk tamtej kopii jest odłączony; układ Decka może mieć 1 MiB zamiast 64 KiB.

Zakres systemowy: serie używają tych samych zakładek, ustawień i okna „Grupy…” co kolekcje i platformy; animacje mają jeden
warunek w `ArtMotion` dla wszystkich widoków; tabela serii i logo to ten sam kod co w bibliotece, bez drugiego zgadywania.

Poprzednie wersje (PyLinksDeck `autostart.py`, `deck_app.py`, `series_order.py`; Lumen `index.ts` `setAutostart`,
`refreshAutostartPath`, `--deck`):
- wpis `Run` konta, start schowany, wpis idący za przeniesionym programem, stan z Menedżera zadań: przeniesione;
- Harmonogram zadań dla programu z prawami administratora: brak odpowiednika, klient ich nie wymaga;
- kolejność serii według premier: przeniesiona; własna kolejność gier w serii: pominięta, osobny krok.

U innych użytkowników: nic nie włącza się samo; wpis dotyczy tylko konta i folderu, z którego uruchomiono program.

### Plan: 8-15 — Deck: okno „Grupy…”, menu i wygląd zakładek

Krok 4 przyjętej koncepcji Decka (8-14).

1. Prawy przycisk na pasku, w panelu i na ikonie przy zegarze otwiera jedno wspólne menu.
2. „Grupy…”: kolejność zakładek (przeciąganie albo Wyżej/Niżej), widoczność, własna nazwa, Wszystkie/Żadna. Zmiany działają
   od razu. Nowa zakładka dochodzi na końcu; ustawienia zakładki bez zainstalowanych gier zostają na później.
3. Wygląd osobno dla zakładki: kafel 2:3 albo kwadrat, liczba kafli w wierszu, okładka rozciągnięta, wypełniająca albo cała;
   jednym poleceniem można go przenieść na wszystkie zakładki.
4. Wspólne: podpisy, logo zamiast nazw, szybkość przewijania, krycie tła, zwijanie po zjechaniu myszą, „zawsze na wierzchu”
   (z przerwą, gdy jakaś gra albo film zajmuje cały ekran). Dla ekranu: szerokość i wysokość paska oraz panelu.
5. Logo, które na zakładce wyszłoby niższe niż 11 px, zastępuje nazwa.

Zakres systemowy: jedno menu budowane z danych służy paskowi, panelowi i ikonie; zakładki kolekcji i platform mają te same
ustawienia i ten sam zapis (`deck.layout`), więc serie z kroku 5 dostaną je bez dodatkowego kodu.

Poprzednie wersje (PyLinksDeck: `deck_app.py` `_menu`, `groups_dialog.py`, `profiles.py`; Lumen: `deckWindow.ts` `menu`,
`logoFit.ts`, `deck.ts` `syncGroups`):
- grupy, kształt, kolumny, dopasowanie, „zastosuj do wszystkich”, przewijanie, podpisy, logotypy, wymiary, krycie,
  chowanie, „zawsze na wierzchu”, „ustaw od nowa”: przeniesione z PyLinksDeck;
- otwarcie i zamknięcie programu w tym samym menu, najmniejsze czytelne logo, dopisywanie nowych zakładek: przeniesione z Lumena;
- przyciski OK/Anuluj w „Grupach”: pominięte, zmianę widać od razu na pasku i da się ją cofnąć;
- grzbiet platformy: pominięty, osobny krok; katalog PyLinksWeb, czyszczenie miniatur, odświeżanie biblioteki: brak
  odpowiednika, EmuStart robi to sam; start z Windows i animacje: krok 5.

U innych użytkowników: bez zmian w ustawieniach Deck wygląda jak dotąd; wymiary są częścią ich ekranu, nie pikselami.

### Plan: 8-14 — Deck na pulpicie

Koncepcja przyjęta przez użytkownika 2026-12-25: pasek zakładek na pulpicie z zainstalowanymi grami, zachowanie jak
w PyLinksDeck, dane i uruchamianie wprost z klienta EmuStart. Ta część daje wersję do wypróbowania (kroki 1–3).

1. Deck jest częścią programu klienta i ma dwa osobne okna: pasek u góry pulpitu i panel z grami pod nim. Leżą nad tapetą,
   pod oknami innych programów, bez zabierania fokusu, poza Alt+Tab. Co 3 sekundy i po restarcie Explorera program
   sprawdza, czy pulpit ich nie zasłonił.
2. Zakładki powstają same: kolekcje, potem platformy, tylko z zainstalowanymi grami (także przy połączeniu z serwerem).
   Najechanie otwiera panel, wyjazd myszy go zwija; kółko na pasku zmienia zakładkę, Ctrl+kółko w panelu liczbę kolumn,
   przeciągnięcie dolnej krawędzi wysokość. Kolumny są pamiętane dla zakładki, wysokość dla ekranu.
3. Podwójne kliknięcie uruchamia grę tak samo jak „Graj”: ten sam zapis, wersja i emulator. Pasek pokazuje, co się
   dzieje, z postępem i czasem do końca. Główne okno pojawia się tylko przy pytaniu albo błędzie. Drugie podwójne
   kliknięcie w trakcie nie uruchamia gry drugi raz.
- Włącznik: Ustawienia → Deck, domyślnie wyłączony. Przy włączonym Decku zamknięcie głównego okna chowa je do ikony
  przy zegarze; stamtąd można otworzyć program i ustawienia, wyłączyć Deck albo zamknąć całość.
- W trybie TV Deck się nie pokazuje, bo tam program zajmuje cały ekran i ukrywa kursor.
- Potem (kroki 4–5): okno „Grupy…”, menu i wygląd zakładek, wymiary paska, serie wybrane przez gracza, animacje, start
  razem z Windows.

Zakres systemowy: jeden model i jedno okno obsługują wszystkie platformy i kolekcje; start gry idzie przez wspólne
`ClientCore::play`; zamykanie programu dostaje jedno miejsce, bo schowane okno nie może zatrzymać wyjścia ani aktualizacji.
Serwer, API i widoki biblioteki zostają bez zmian.

Poprzednie wersje (PyLinksDeck: `winshell.py`, `dock.py`, `panel.py`, `tiles.py`, `deck_app.py`, `profiles.py`, `launch_fx.py`,
`launcher.py`, `autostart.py`, `single.py`, `spine.py`, `series_order.py`; Lumen: `deckWindow.ts`, `desktopLayer.ts`, `deck.ts`,
`DeckApp.tsx`, `deckPlay.ts`):
- dwa okna, warstwa nad pulpitem, wymiary, kółko, Ctrl+kółko, przeciąganie, efekt startu: przeniesione z PyLinksDeck;
- kliknięcie otwartej zakładki zwija panel, ochrona przed podwójnym startem, okno tylko przy pytaniu, ikona przy zegarze:
  przeniesione z Lumena;
- jedno okno zmieniające rozmiar i kopia danych przesyłana między programami: pominięte, to było źródło błędów;
- gry w trakcie pobierania w Decku: pominięte, użytkownik chce tylko zainstalowane;
- foldery PyLinksWeb i pliki .lnk: pominięte, EmuStart ma własną listę gier;
- grzbiet platformy na kaflu, ręczna kolejność w serii: pominięte teraz, osobny krok.

U innych użytkowników: Deck jest wyłączony, dopóki ktoś go nie włączy; zakładki i wymiary wynikają z ich gier i ekranu.

### Plan: 8-13 — strona gry w układzie Lumena

Zgłoszenie użytkownika 2026-12-25 ze zrzutem strony gry z Lumena: ten układ jest bardziej funkcjonalny, a logo, przyciski
i ramka ze szczegółami mają stać jeszcze wyżej, zaraz przy górnej krawędzi. Ulubione to sama gwiazdka.

- Z lewej od góry: logo gry (bez logo jej tytuł), wiersz ze stanem, GRAJ albo ZAINSTALUJ, wszystkie czynności jako
  mniejsze przyciski w zawijanym rzędzie, a zaraz pod nimi opis w przyciemnionej ramce. Panel „Więcej…” ze strony gry znika.
- Z prawej od góry: ramka ze szczegółami. Dochodzą system, wersja (także gdy gra ma tylko jeden plik), wariant i emulator.
- Gwiazdka dopisuje grę do kolekcji „Ulubione” albo ją z niej usuwa; to samo robi X na padzie. Kolekcja jest zapisana
  na koncie, więc widać ją na każdym urządzeniu i w Kolekcjach.
- Okładka znika ze strony gry, tak jak na zrzucie: miejsce dostają tło, przyciski i opis.
- Po zamknięciu okna fokus wraca na przycisk, który je otworzył.

Zakres systemowy: jedna strona `GameDetails` pokazuje każdą grę na pulpicie i w TV, więc zmiana obejmuje wszystkie gry
i oba widoki; kafelki w bibliotece, serwer i API zostają bez zmian.

Poprzednie wersje (Lumen: `screens/Details.tsx`, `components/GameOptions.tsx`, `store/prefs.ts`):
- układ, logo z tytułem zapasowym, czynności w rzędzie, ulubione pod X: przeniesione;
- lista ulubionych w pliku jednego komputera: przeniesione jako kolekcja na koncie;
- liczba graczy, ocena, czas gry, ostatnie granie, rozmiar: pominięte, nasz serwer nie podaje ich klientowi;
- nazwa w LaunchBox do poprawienia ręcznie: pominięte, to osobna funkcja.

U innych użytkowników: bez logo widać tytuł, bez tła salon gier; ulubione działają od razu, bez ustawiania.

### Plan: 8-12 — wygląd kafelka serii do wyboru w każdym widoku

Kafelek serii ma dwie postacie: ilustracja z logo (jak dotąd) albo samo logo bez tła. Bez logo w obu jest nazwa serii.
Ustawienia → Wygląd dostają dwa wiersze: „Kafelki serii na pulpicie” i „Kafelki serii w telewizorze”. Domyślnie oba
pokazują ilustrację. Deck dostanie własne ustawienie razem z ekranem, domyślnie samo logo.

Zakres systemowy: jeden komponent `SeriesTile` rysuje wszystkie serie w obu widokach, więc zmiana obejmuje każdą serię;
kafelki gier, platform i kolekcji użytkownika zostają bez zmian.

Poprzednie wersje (Lumen: `tv/GroupArt.tsx`, `deck/DeckTab.tsx`; w EmustartNXT i PyLinksWeb brak kafelków serii):
- logo grupy, a bez logo jej nazwa: przeniesione jako postać „samo logo”;
- własne logo i tło grupy z pliku: pominięte tutaj, należy do 7-40 (własna grafika z pliku);
- wybór między ilustracją a logo: brak odpowiednika, nowe.

U innych użytkowników: bez ilustracji na serwerze kafelek ma ciemne pole z nazwą lub logo, jak dotąd; „samo logo” działa
bez żadnych plików z serwera.

### Plan: 8-11 — wydania w innych językach to wersje jednej gry

Zgłoszenie użytkownika 2026-12-24: wydanie niemieckie albo japońskie pod innym tytułem stoi na liście jako osobna gra, a powinno być
wersją do wyboru w tej samej grze. Pomiar na kopii bazy serwera (ten sam system i ten sam opis z LaunchBox): 2887 gier w 6329
pozycjach, czyli 3442 pozycje za dużo. Numer w tytule sam nie rozstrzyga: to samo wydanie bywa w jednym kraju „II”, a w innym bez numeru
(351 takich gier), ale bywają też dwie części pod jednym opisem.

Poprzednie wersje (EmustartNXT, przeczytane `catalog.variants`, `library.list_games`, `launchbox.py`):

- tłumaczenia i klony z automatów jako wersje jednej gry: już przeniesione;
- „inne nazwy” z LaunchBox tylko do opisów: już przeniesione, tu dostają drugie zastosowanie;
- tytuły regionalne były tam osobnymi grami, więc tego łączenia nie ma skąd przenieść.

Zmiany:

- Dopasowanie do LaunchBox zapisuje numer pozycji. Gry jednego systemu z tym samym numerem to wydania jednej gry. Wyjątek: różne liczby
  w tytule przy tym samym regionie (albo bez regionu) to dwie części, więc zostają osobno. Pomiar tej reguły: 2771 z 2887 gier
  połączonych w całości, 17 częściowo, 99 osobno; lista krótsza o 3278 pozycji.
- Serwer liczy grupy od nowa po każdym skanie i po każdym pobraniu opisów. Na liście zostaje jedna gra, według ustalonej kolejności
  wydań: USA, Europa, Japonia; pozostałe wydania są jej wersjami. Format listy gier się nie zmienia.
- Nowy adres `GET /library/releases` mówi klientowi, które gry zostały dołączone i do której.
- Klient pokazuje grupę jako jedną pozycję: na listach, w seriach, kolekcjach, wyszukiwaniu i licznikach. W wyborze wersji są wydania
  wszystkich gier grupy. Gra jest zainstalowana, gdy zainstalowane jest którekolwiek wydanie; szukanie znajduje ją po każdym tytule.
- Pliki, zapisy i czas gry nie są przenoszone. Gra zainstalowana albo dodana do kolekcji pod dawnym tytułem jest pokazana przy grze
  głównej.

Dlaczego nie sklejenie w bazie: przegląd planu (Antigravity i sprawdzenie w kodzie) pokazał, że przepięcie `game_ext_ids` zmienia klucz
gry, zostawia duplikaty u klientów i nie da się cofnąć. Zapisy są przypisane do pliku wydania, więc nie nadpisują się ani dziś, ani po tej
zmianie. Zapis z jednego wydania nie pojawia się w drugim; tak jest też dziś.
Czego nie zmienia: gier z GOG i z automatów, plików na dysku, danych graczy.
Zakres systemowy: wszystkie systemy konsol i komputerów z opisami LaunchBox oraz każde miejsce klienta, które pokazuje albo liczy gry.
U innych użytkowników: działa po pierwszym pobraniu opisów. Starszy klient też dostaje krótszą listę, ale nie
rozpozna, że gra pod dawnym tytułem jest już zainstalowana, dopóki się nie zaktualizuje.

### Plan: 8-10 — podgrupa tylko tam, gdzie coś ją odróżnia

Zgłoszenie użytkownika 2026-12-24: w serii stoi podgrupa, a obok niej gry, które do niej należą. Pomiar prawdziwym kodem na całej
bibliotece: 304 serie z podgrupami, z tego 36 z jedyną podgrupą, obok której są same gry nieznane serwisowi.

Przyczyny:

- Gra nieznana serwisowi dostaje serię z tytułu, ale bez podgrupy.
- Takie gry brały potem udział w zgadywaniu podgrup dla innych i psuły wynik: wspólna część wychodziła bez podgrupy.

Zmiany w `GroupTree`:

- Podgrupy zgaduje się tylko z gier, których serię podał serwis.
- Jedyna podgrupa zostaje, gdy choć jedna gra obok niej ma serię od serwisu albo gracza. Inaczej jej gry stoją razem z resztą.

Poprzednie wersje: `emustart/igdbseries.py` nie robiło podgrup na liście (grupa była tylko w oknie „Seria”), więc tego błędu tam nie
było. Miało też próg podobieństwa tytułów 0,80 zamiast równości; to osobny krok, najpierw pomiar.
Czego nie zmienia: serii z kilkoma podgrupami i podgrup potwierdzonych przez serwis.
Zakres systemowy: jedno miejsce budowy drzewa serii, więc wszystkie serie, w TV i na komputerze.
U innych użytkowników: tak samo; liczone z danych przy każdym wczytaniu, bez migracji.

### Plan: 7-44 — logo tylko alfabetem łacińskim

Decyzja użytkownika 2026-12-24. Automat brał pierwsze logo z listy bez patrzenia na język; u użytkownika jest tak wybranych
5850 logo ze SteamGridDB.

- SteamGridDB podaje język grafiki. Automat pomija logo w językach pisanych innym alfabetem i bierze następne z listy. Gdy innych
  nie ma, gra zostaje bez logo z tego serwisu. Logo bez podanego języka przechodzi.
- Migracja 12 bazy klienta: automatyczne logo ze SteamGridDB są wybierane jeszcze raz. Wybory gracza zostają.
- Okno grafik dalej pokazuje wszystkie logo, więc gracz może wskazać dowolne.

Czego nie zmienia: okładek i teł; inne serwisy nie podają języka, więc ich logo nie są sprawdzane.
Zakres systemowy: jedno miejsce automatycznego wyboru (`ArtSync`), więc dotyczy logo gier i serii, w bibliotece i przyszłym decku.
U innych użytkowników: tak samo; konto z logo wybranym wcześniej na innym komputerze dostanie nowe po jego aktualizacji.

### Plan: 8-9 — logo serii z pierwszej gry

Decyzja użytkownika 2026-12-24, zastępuje 8-8: seria bez gry o swojej nazwie bierze logo pierwszej gry. Pomiar na 1863 seriach:
982 mają grę o nazwie serii, w dalszych 646 nazwa serii stoi w tytule najwcześniejszej pasującej gry, 235 zostaje bez wzoru.

- Kolejność: gra o nazwie serii, potem najwcześniejsza gra z tą nazwą w tytule (całe słowa), spośród gier, które mają już logo.
- Gra bez nazwy serii w tytule nie daje logo, bo pokazywałoby inną nazwę. Taka seria ma ozdobny napis, jak dotąd.
- Test okna grafik dostaje własną grę: korzystał z tytułu zapamiętanego przez inny test i padał na GitHubie.

Czego nie zmienia: ilustracji kafelków, grafik gier i kolekcji gracza.
Zakres systemowy: jedno miejsce wyboru logo (`LibraryModel::seriesLogo`), dla TV, komputera i podserii.
U innych użytkowników: tak samo; logo pojawiają się w miarę pobierania grafik.

### Plan: 7-43 — serwis bez danego rodzaju grafik jest pomijany od razu

Uwaga użytkownika 2026-12-24. IGDB nie ma logo, Libretro ma same okładki, a animacje mają tylko SteamGridDB i iiDB. Program
wysyłał takie zapytanie do kolejki serwisu i dostawał pustą listę, a przy IGDB kosztowało to 0,3 s z limitu.

- Każdy serwis podaje, jakie rodzaje ma i czy ma animacje. Automat i okno grafik nie pytają o resztę ani nie rozpoznają gry
  w serwisie, który nie ma niczego z brakujących rodzajów.
- Okno: na zakładce serwisu bez danego rodzaju jest zdanie, że serwis go nie ma.

Zakres systemowy: jedna reguła `offers`, używana przez automat (`ArtSync`) i okno (`ArtBrowser`), dla wszystkich serwisów.
U innych użytkowników: tak samo.

### Plan: 8-8 — seria bez logo jednej ze swoich części

Zgłoszenie użytkownika 2026-12-24: kafelki serii dalej pokazują logo jednej części. Pomiar na 2102 seriach: 141 brało logo gry,
której tytuł tylko zaczyna się od nazwy serii.

- Logo daje wyłącznie gra o tytule równym nazwie serii. Bez takiej gry kafelek ma ozdobny napis z nazwą, jak serie bez logo.
- Ogólne logo dla wszystkich serii (także do przyszłego decka) zostaje osobnym krokiem, po pobraniu wszystkich grafik.

Zakres systemowy: jedno miejsce wyboru logo (`LibraryModel::seriesLogo`), dla TV, komputera i podserii.
U innych użytkowników: tak samo.

### Plan: 7-42 — znaleziona grafika kończy szukanie dla gry

Reguła użytkownika 2026-12-24: automat bierze grafiki z pierwszego serwisu, a gdy tam ich nie ma, z następnego; po znalezieniu
przechodzi do następnego tytułu. Dotąd pytał kolejne serwisy, dopóki brakowało choć tła albo logo.

- Gra z okładką kończy szukanie po serwisie, który właśnie odpowiedział. Pierwszy serwis pytany jest zawsze, także o samo tło
  i logo gry, która okładkę już ma.
- Bez okładki szukanie idzie dalej po liście, jak dotąd.
- Koszt, zmierzony na 967 grach z okładką z SteamGridDB sprawdzonych wszędzie: dalsze serwisy dołożyły im 49 teł i 10 logo.
  Te można wybrać ręcznie w oknie grafik.

Zakres systemowy: reguła w `ArtSync`, dla wszystkich gier i serwisów. Wybór ręczny bez zmian.
U innych użytkowników: tak samo; pierwszym serwisem jest pierwszy, do którego mają klucz.

### Plan: 7-41 — najwolniejszy serwis nie wyznacza czasu szukania grafik

Zgłoszenie użytkownika 2026-12-24: program podaje 59 h, wcześniej 32 h. Pomiar w działającym kliencie: iiDB kończy ok. 14 gier na
minutę, a licznik zalicza grę dopiero po nim. IGDB przyjmuje 200 zapytań na minutę, ale czekające na swoją kolej zajmują
wszystkie miejsca, więc SteamGridDB stoi.

- IGDB dostaje swój odstęp (0,3 s) do wspólnej kolejki, a serwis z odstępem najwyżej dwa zapytania naraz. Gra, która na niego
  czeka, odchodzi na bok i nie zajmuje miejsca innym.
- iiDB jest serwisem dodatkowym: licznik i czas dotyczą pozostałych, a po nich widać osobny etap „Szukanie dodatkowych grafik
  w iiDB”. Pierwszeństwo serwisów się nie zmienia.

Zakres systemowy: reguła w `ArtSync`, dla wszystkich gier i serwisów.
U innych użytkowników: tak samo; bez klucza iiDB drugiego etapu nie ma.

### Plan: 7-39 — okno grafik: wszystkie serwisy naraz, obecne grafiki, pamiętana wielkość miniatur

Polecenie użytkownika 2026-12-24: uzupełnić okno o to, co ma PyLinksWeb (`web/app.js`, `pylinks/api.py`, `services/art.py`).
Zachowania PyLinksWeb i decyzje:

- Wyniki wszystkich serwisów na jednej liście (`_all_candidates`) → tu: źródło „Wszystkie”, domyślne. Lista tytułów też jest
  ze wszystkich serwisów, więc nie kończy się na ok. 10 pozycjach SteamGridDB. TheGamesDB ma miesięczną pulę zapytań, więc
  nie jest pytane przy pisaniu.
- Pasek obecnie używanych grafik (`renderSteamCurrent`) → tu: małe podglądy okładki, tła i logo obok pola szukania.
- Pamiętana wielkość miniatur (`pk_thumb_size`) → tu: ustawienie klienta.
- Własna grafika z adresu lub pliku i adres sklepu Steam (`_own_image_candidate`, `_steam_cdn_candidates`) → osobny krok
  7-40, bo plik musi trafić na serwer.
- Pominięte: pasek postępu miniatur (każdy kafelek pokazuje swój stan), „Odśwież” i „Pokaż więcej” (lista doczytuje się sama).

Gdy żaden serwis nie rozpozna gry na pewno, okno pokazuje najbliższy tytuł ze wszystkich, jak dotąd. Wskazanie tytułu
zapamiętuje grę w każdym serwisie, który ją ma, i usuwa stare wskazania w pozostałych.

Zakres systemowy: jedno okno dla wszystkich gier, platform i rodzajów grafik; każdy serwis z kluczem idzie tą samą drogą.
U innych użytkowników: przy jednym serwisie okno wygląda jak dotąd.

### Plan: 7-38 — gra wskazana w serwisie grafik zostaje zapamiętana, lista tytułów bez ucinania

Zgłoszenie użytkownika 2026-12-24. Wybrane grafiki się zapisują, ale gra wskazana w serwisie nie: przy każdym otwarciu okno
szuka od nowa po tytule i pokazuje pierwszą z listy, często obcą. Lista tytułów kończy się na 8 i znika po wyborze.

- Wskazanie tytułu z listy albo wybór grafiki po szukaniu zapamiętuje grę w tym serwisie (baza klienta, migracja 11).
- Korzystają z tego: okno grafik, automatyczne szukanie brakujących i animowane tła.
- Wybór tytułu jak w PyLinksWeb (`web/app.js`: `loadSuggest`, `pickSuggest`): pisanie pokazuje pod polem listę tytułów
  z rokiem, a grafiki wczytują się dopiero po wskazaniu tytułu. Dotąd pisanie od razu wczytywało grafiki pierwszego.
  Enter w polu wczytuje najbliższy tytuł; w TV „Gotowe” na klawiaturze ekranowej pokazuje listę. Powrót do pola pokazuje listę znowu.
- Lista ma wszystkie tytuły z odpowiedzi serwisu (najwyżej 24). SteamGridDB podaje ok. 10 na hasło, więc pod listą jest
  podpowiedź, żeby wpisać dokładniejszy tytuł.
- Pozostałe różnice względem PyLinksWeb, poza tą zmianą: własna grafika z adresu lub pliku, adres sklepu Steam zamiast
  tytułu, podgląd obecnie używanych grafik w oknie, pamiętana wielkość miniatur, wyniki serwisów na jednej liście.
- Bez zmian: grafiki już wybrane. Zapamiętana gra nie przechodzi na inne urządzenia konta.

Zakres systemowy: jedna tabela dla wszystkich gier i serwisów; wszystkie trzy miejsca, które szukają gry po tytule.
U innych użytkowników: tak samo, bez ustawień.

### Plan: 7-37 — wolny serwis grafik na końcu automatycznego szukania

Decyzja użytkownika 2026-12-24. Po 7-36 SteamGridDB sprawdza 271 gier na minutę, ale IGDB i Libretro stoją za iiDB, które
wystarcza na 19. iiDB dało dotąd ok. 2% grafik, IGDB i Libretro razem ok. 23%.

- Automatyczne szukanie pyta serwis z odstępem między zapytaniami (dziś tylko iiDB) po wszystkich pozostałych.
- Skutek: gdy grafikę ma i iiDB, i inny serwis, wygrywa ten drugi. Grafiki już wybrane się nie zmieniają.
- Przeglądarka grafik i wybór ręczny bez zmian.

Zakres systemowy: reguła w `ArtSync` według cechy serwisu, dla wszystkich gier i rodzajów grafik.
U innych użytkowników: tak samo; bez klucza iiDB nic się nie zmienia.

### Plan: 7-36 — limit jednego serwisu grafik nie zatrzymuje pozostałych

Pomiar po 7-35 (5 minut): 460 zapytań na minutę zamiast 133, ale iiDB przyjmuje ok. 60 na minutę i odrzuciło 78 z 379. Każda
odmowa wstrzymywała też pozostałe serwisy.

- iiDB: najwyżej jedno zapytanie na sekundę, więc bez stałych odmów.
- Po „za dużo zapytań” czeka tylko ten serwis, przez podany przez niego czas; gry, które go nie potrzebują, idą dalej.
- Gra czekająca na zajęty serwis odchodzi na bok i nie wstrzymuje następnych. Bez tego całą kolejkę prowadził najwolniejszy
  serwis (ok. 45 gier na minutę), choć prawie wszystkie grafiki dają pozostałe. Pierwszeństwo serwisów bez zmian.
- Analiza kodu: czas pliku zapisu czytany jedną wspólną funkcją (fałszywy alarm analizatora o `last_write_time`).

Zakres systemowy: reguła w `ArtSync`, wspólna dla wszystkich serwisów; odstęp jest cechą serwisu.
U innych użytkowników: tak samo, limity należą do serwisów, a nie do komputera.

### Plan: 7-35 — szukanie i pobieranie grafik równolegle

Zgłoszenie użytkownika 2026-12-24: szukanie brakujących grafik skończy się według programu za 32 godziny. Pomiar z 30 minut: 3994
zapytania jedno po drugim, prawie cały czas to czekanie na odpowiedzi serwisów, własne przerwy to ok. 7 s.

- Do 12 gier szukanych naraz i do 6 plików pobieranych naraz, jednocześnie. Baza zostaje w jednym wątku.
- Odstępy między zapytaniami do jednego serwisu zostają (100 ms, IGDB 300 ms); odpowiedź „za dużo zapytań” nadal zatrzymuje kolejkę
  na czas podany przez serwis.
- Zamknięcie programu i utrata serwera przerywają trwające zapytania.
- Nie obejmuje: utrzymywania połączeń (osobna zmiana, gdy to nie wystarczy) i rozpoznawania serii.

Zakres systemowy: wspólna kolejka `ArtSync`, więc dotyczy wszystkich serwisów, rodzajów grafik i gier.
U innych użytkowników: bez ustawień; wolniejsze łącze ogranicza limit czasu jednego zapytania, jak dotąd.

### Plan: 7-34 — pisanie i szukanie z pada w TV

Zgłoszenie użytkownika 2026-12-24: w trybie TV nie da się wpisać tytułu przy szukaniu.

- Klawiatura ekranowa (jak w EmustartNXT): A wpisuje, X usuwa, Y spacja, LT wielkie litery, START gotowe, B anuluje. Są polskie litery
  i znaki potrzebne w adresach i kluczach. Prawdziwa klawiatura nadal pisze bezpośrednio.
- W TV otwiera ją A na każdym polu tekstowym: szukanie grafik, nowa kolekcja i seria, klucze serwisów, RetroAchievements, rejestracja.
- W filtrach biblioteki TV dochodzi „Szukaj tytułu” (dotąd tylko na pulpicie).
- Nie obejmuje: podpowiedzi słów i wklejania ze schowka.

Zakres systemowy: jedno wspólne pole `FormField`, więc wszystkie ekrany dostają klawiaturę bez zmian u siebie.
U innych użytkowników: działa z każdym padem, bo korzysta z tych samych akcji co reszta programu.

### Plan: 7-33 — hero bez mgły

Zgłoszenie użytkownika 2026-12-24: tło gry jest za „mgłą”, o którą nikt nie prosił; przejście ma iść od dolnej krawędzi w dół.

- Pliki: serwer brał z GOG `backgroundImage`, czyli tło strony sklepu z wtopioną białą mgłą (zmierzone: 569 z 569). Bierze teraz
  czyste `galaxyBackgroundImage`; dawne pole tylko dla gier, które czystego nie mają.
- Grom GOG hero od dostawcy zastępuje tło sklepu, tak jak logo. Wybór gracza nadal wygrywa.
- Rysowanie: nic nie leży na obrazie. Przejście zaczyna się pod dolną krawędzią, z jej własnych kolorów do koloru tła.
  Przyciemniony zostaje tylko pas pod tytułem i podpowiedziami w TV, bo wysokie tła (16:9) sięgają aż tam.
- Nie obejmuje: karty gry, gdzie na obrazie leży opis i lekkie przyciemnienie trzyma jego czytelność.

Zakres systemowy: jeden komponent hero dla biblioteki TV i karty gry, jedna reguła pierwszeństwa dla wszystkich gier GOG.
U innych użytkowników: tak samo; serwer podmieni tła przy zwykłym sprawdzaniu GOG, klient pobierze hero w tle.

### Plan: 7-32 — gry, które serwis ma, a program ich nie znajduje

Zgłoszenie użytkownika 2026-12-24: gra GOG ma logo ze sklepu, choć na SteamGridDB są jej wszystkie grafiki.

- Zmierzone na bibliotece użytkownika (SteamGridDB): bez trafienia 153 z 564 przeszukanych gier GOG i 2888 z 5528 gier z emulatorów.
- Przyczyny w regule wyboru: kilka wpisów o tym samym tytule = brak wyboru; rok różny o więcej niż 2 lata = brak wyboru, a GOG podaje
  lata wznowień; dopisek wydania („Gold”, „GOTY”, „Director's Cut”) = inny tytuł.
- Nowa reguła: z wpisów o tym samym tytule wygrywa najbliższy rok, przy równym pierwszy na liście serwisu. Grom GOG rok pomaga tylko
  wybrać, a nie odrzuca. Gdy pełny tytuł nic nie daje, pytanie idzie jeszcze raz bez dopisku wydania.
- Gry bez trafienia są pytane od nowa (migracja 10 bazy klienta), zamiast po 30 dniach.
- Nie obejmuje: tytułów zapisanych zupełnie inaczej niż w serwisie i logo serii (osobny plan po pobraniu grafik).

Zakres systemowy: jedna reguła dla wszystkich dostawców grafik oraz opisów i serii z IGDB; gry z emulatorów zachowują sprawdzanie roku.
U innych użytkowników: tak samo; ponowne pytania rozkładają się w tle i nie zatrzymują programu.

### Plan: 7-31 — wybrana grafika pobiera się przed automatycznymi

Zgłoszenie użytkownika 2026-12-24: po wyborze okładki, tła i logo na ekranie nic się nie zmienia.

- Przyczyna: wybór zapisuje się od razu, ale plik trafia do wspólnej kolejki pobierania ułożonej alfabetycznie. Przy zgłoszeniu stało
  przed nim ponad 600 grafik znalezionych automatycznie, czyli około 6 minut czekania bez żadnej informacji.
- Pliki wybrane ręcznie idą na początek kolejki. Reszta bez zmian.
- Nie obejmuje: animacji (mają osobną kolejkę, w której są tylko wybory gracza).

Zakres systemowy: jedna kolejka plików dla wszystkich gier, rodzajów grafik i dostawców, więc zmiana jest w jednym miejscu.
U innych użytkowników: tak samo; im większa biblioteka, tym dłużej trwało czekanie.

### Plan: 6c-3 — ekran „Zapisy” (szczegóły zaakceptowanego planu 6c)

- **Slot to osobny folder.** Slot 1 zostaje tam, gdzie dziś; sloty 2–4 w `saves/konto_…/.sloty/<n>/…` z tym samym układem. Emulator
  dostaje folder aktywnego slotu przy starcie, więc zmiana slotu nie przenosi plików i nie ma czego przerwać w połowie (EmustartNXT
  przenosił pliki w trzech krokach ze znacznikiem w bazie).
- **Aktywny slot jest wspólny dla urządzeń konta:** serwer pamięta go przy grze, wygrywa późniejszy wybór. Bez połączenia działa ostatni
  znany, a wybór idzie po powrocie połączenia.
- **Synchronizacja 6c-2 obejmuje wszystkie sloty:** przed grą i po grze aktywny, w tle zmienione.
- **Ekran:** „Więcej → Zapisy” w szczegółach gry z emulatora, pulpit i TV. U góry 4 sloty (liczba stanów, data), niżej stany aktywnego
  slotu od najnowszego: numer, data, miniatura. Pod stanem: wczytaj, zmień numer, kopiuj jako nowy numer, kopiuj albo przenieś do slotu,
  usuń. Osobno kosz i poprzednie wersje.
- **Wczytaj** uruchamia grę od wybranego stanu. W trybie hardcore RetroAchievements jest niedostępne.
- **Kosz:** `.kosz` na tym urządzeniu, 10 ostatnich stanów na slot. Na innym urządzeniu usunięty stan odzyskuje się z poprzednich wersji.
- **Poprzednie wersje:** lista z serwera (data, urządzenie). Przywrócenie robi z niej nową bieżącą wersję, a obecna zostaje w historii.
- Zmiany plików są zablokowane, gdy działa emulator.
- Nie obejmuje: miniatur stanów PCSX2 i DuckStation (obraz jest w środku pliku stanu; zostaje numer i data), stanów innych rdzeni tego
  samego systemu, zmiany nazw slotów, kosza wspólnego dla urządzeń.

Zakres systemowy: jeden ekran i jeden zestaw operacji dla każdej gry i rodziny emulatorów z 6c-2; numerowanie stanów to ta sama funkcja,
której używa sumowanie stanów przy synchronizacji.
U innych użytkowników: ścieżki z folderu programu i konta; bez serwera działają sloty i kosz, poprzednie wersje wymagają połączenia.

### Plan: 6c-2 — synchronizacja zapisów w kliencie (szczegóły zaakceptowanego planu 6c)

- Przed grą klient porównuje folder zapisów z serwerem i pobiera nowsze; po grze wysyła zmiany. Ta sama reguła działa w obu miejscach
  i przy zaległościach po powrocie połączenia. Pasek zadania pokazuje, co się dzieje, także w TV.
- Klient pamięta ostatnią wspólną wersję (spis plików ze skrótami, baza klienta). Zmianę rozpoznaje treść, nie czas pliku.
- Zmiana po jednej stronie: pobranie albo wysłanie. Zapisy zmienione po obu stronach: przed startem gry pytanie „z tego komputera czy z
  serwera” z datami i nazwą urządzenia; gra rusza dopiero po wyborze. Po grze i w tle klient nie pyta, tylko czeka do następnego startu.
- Stany zmienione po obu stronach sumują się: ten sam numer z inną treścią zostaje przy nowszym, starszy dostaje wolny numer. Stan
  usunięty po jednej stronie, a niezmieniony po drugiej, zostaje usunięty.
- Pusty folder nigdy nie kasuje zapisów na serwerze.
- Pobranie: pliki obok, sprawdzenie SHA-256, kopia dotychczasowych w `saves/konto_…/.kopie` (5 ostatnich na grę), dopiero potem podmiana.
- Bez połączenia gra rusza na plikach lokalnych, a zmiana czeka. Zapisy gier granych przed tą wersją też zostaną wysłane w tle.
- Emulatory z osobnym folderem na grę: RetroArch, DuckStation, PCSX2. Wszystko w slocie 1; sloty i ekran „Zapisy” w 6c-3.
- Po recenzji bezpieczeństwa: serwer z przywróconej starszej bazy nie cofa zapisów po cichu; kopia, która jest
  jedynym egzemplarzem zapisu, ma osobny limit; paczka zapisów nie może nadpisać stanów; pliki trafiają na nośnik
  przed podmianą; foldery za dowiązaniem są pomijane; nieudana wysyłka jest pokazywana.
- Poprawka 6c-1: serwer zrywał połączenie przy każdym żądaniu z treścią ponad 1 MiB, zanim sprawdził limit trasy.
- Nie obejmuje: pozostałych emulatorów (6c-4), gier GOG (6c-5), wspólnych zapisów różnych rdzeni tego samego systemu, pobierania z
  wyprzedzeniem gier, których gracz tu nie uruchomił.

Zakres systemowy: jedna funkcja dla każdej gry, emulatora i rodzaju paczki; serwer i klient sprawdzają nazwy plików tym samym kodem.
U innych użytkowników: ścieżki liczone z folderu programu i konta; starszy serwer bez zapisów = gra działa jak dotąd.

### Plan: 6c-1 — zapisy gier na serwerze (szczegóły zaakceptowanego planu 6c)

- Paczka zapisów: konto, gra (`save_key`), rodzina emulatora, rdzeń, slot 1–4 i rodzaj (zapisy albo stany). Wersja paczki to lista
  plików (nazwa, rozmiar, czas, skróty kawałków). Serwer trzyma bieżącą i 10 poprzednich.
- Treść idzie w kawałkach do 4 MiB pod ich SHA-256, osobno dla każdego konta. Zmieniony jeden stan nie wysyła pozostałych, a
  poprzednie wersje nie powielają plików. Przerwana wysyłka zaczyna od brakujących kawałków.
- Nowa wersja tylko wtedy, gdy klient podał numer bieżącej; inaczej odmowa (409) i nic się nie zmienia. Ta sama treść nie tworzy wersji,
  nawet z innym czasem pliku. Plik brakujący albo ucięty na serwerze klient wysyła jeszcze raz.
- Pusta lista zapisów jest odrzucana; pusta lista stanów jest dozwolona, bo gracz mógł je usunąć.
- Limity: plik i paczka 1 GiB, 1000 plików, 20 GiB na konto razem ze spisami. Nieużywane kawałki znikają po dobie. Gdy konto jest
  pełne, serwer usuwa jego najstarsze poprzednie wersje; bieżących nigdy. Na dysku zostaje co najmniej 2 GiB wolnego miejsca.
- Numer wersji rośnie z zegarem serwera, więc po zaniku prądu albo przywróceniu bazy z kopii klient nie pomyli dwóch różnych wersji.
- Usunięcie pliku na jednym urządzeniu rozpozna klient (6c-2) z porównania z ostatnią wspólną wersją; serwer nie prowadzi listy usunięć.
- Nie obejmuje: zapisów w kopii bazy (jest w niej tylko ich spis) i klienta.

Zakres systemowy: jeden mechanizm dla wszystkich gier i emulatorów; serwer nie zna ich formatów ani nazw folderów.
U innych użytkowników: protokół bez ścieżek i pojęć Windows; każde konto ma osobne pliki i limit.

### Plan: 8-7 — ukrywanie serii w ustawieniach klienta

Prośba użytkownika 2026-12-24: w opcjach klienta ukrywanie serii: wszystkie, żadne albo wybrane.

- Ustawienia → Biblioteka → „Widoczne serie”: lista wszystkich serii z wierszami „Pokaż wszystkie” i „Ukryj wszystkie” na górze.
  Każdą serię można przełączyć osobno. LT/RT skacze do kolejnej litery, LB/RB o dziesięć wierszy.
- „Ukryj wszystkie” dotyczy też serii, które dojdą później; pozycja „Serie” znika wtedy z panelu i z listy platform.
- Ukryta seria znika tylko z widoku „Serie”. Jej gry zostają w „Wszystkie”, na swoich platformach i w kolekcjach.
- Wybór jest zapisany na tym komputerze, jak widoczne systemy.
- Gdy ukryta zostaje pozycja panelu, która jest właśnie otwarta, biblioteka wraca do „Wszystkie” (dotyczy też systemów).
- Bez zmian: podserii wewnątrz serii nie da się ukryć osobno, a serwer nie wie o ukrywaniu.

Zakres systemowy: jedna reguła dla wszystkich serii w obu widokach (TV i pulpit) i dla liczby w panelu.
U innych użytkowników: domyślnie wszystkie serie są widoczne; lista powstaje z ich własnej biblioteki.

### Plan: 8-6 — kafelki serii jak platformy, z własną ilustracją i logo

Zgłoszenie: kafelek serii wygląda jak okładka gry, więc trudno odróżnić serię od gry. Uzgodnione z użytkownikiem 2026-12-24:
kafelek poziomy 20:9 jak logo systemu, ilustracja zrobiona dla każdej serii w ComfyUI, na niej prawdziwe logo z gry.

- Nowy kafelek serii: ilustracja na całe pole, przyciemniony dół, logo na środku dolnej części. Bez logo ozdobny napis z nazwą.
  Działa w TV i na komputerze, także dla podserii wewnątrz serii. Karuzela i siatka dostają odstępy do szerokich kafelków.
- Logo pochodzi z gry, której tytuł zaczyna się od nazwy serii (najbliższy tytuł). Gdy takiej nie ma, zostaje napis z nazwą,
  a nie logo przypadkowej gry.
- Seria spoza paczki dostaje ilustrację ogólną według gatunku swoich gier; te kilka ilustracji jest w samym programie.
- Paczka ilustracji (ok. 1860 serii, ok. 140 MB) leży w osobnym wydaniu na GitHubie. Adres, rozmiar i suma SHA-256 są
  wpisane w serwer. Serwer pobiera ją raz w tle, klient bierze z serwera tylko obrazy, które pokazuje, i trzyma je u siebie.
- Do paczki na GitHubie nie trafiają ilustracje ze znakami firmowymi. Serwer czyta też ilustracje z własnego folderu
  właściciela i daje im pierwszeństwo przed paczką, więc prywatne obrazy zostają na jego serwerze.
- Bez zmian: kolekcje i gry zostają przy okładkach.
- Publikacja paczki na GitHubie dopiero po osobnej zgodzie użytkownika; do tego czasu działają ilustracje ogólne.

Zakres systemowy: wszystkie serie i podserie w obu widokach biblioteki, nie wybrane tytuły.
U innych użytkowników: ilustracje zależą od nazwy serii, nie od czyjejś biblioteki; brak internetu albo paczki daje ilustrację ogólną.

### Plan: 8-5b — zamknięcie serwera nie czeka na pobieranie z internetu

Wykryte przez testy na GitHubie: sześć testów serwera przekroczyło minutę. Zamykany serwer czekał, aż skończy się pobieranie listy
gier z automatów, opisów LaunchBox, emulatorów albo wydań programu, a przy wolnym łączu to wiele minut.

- `PublicHttpsClient::cancel()` przerywa trwające żądania i odrzuca następne. Serwer woła je przy zamykaniu dla `emu_http`.
- Zadanie przerwane zamykaniem wraca do kolejki bez błędu i bez opóźnienia, rusza przy następnym starcie.
  Przegląd: przerwana pozycja emulatora i niepełna lista automatów też nie są uznawane za załatwione.
- Testy serwera nie łączą się z internetem (`ServerOptions::internet`): dotąd każdy start testowego serwera pytał GitHuba i LaunchBox.
- Bez zmian: pobieranie z GOG idzie małymi paczkami, więc zamykanie czeka najwyżej na jedną.

Zakres systemowy: wszystkie zadania serwera, które pobierają przez `emu_http` (cztery rodzaje).
U innych użytkowników: najbardziej skorzystają wolne łącza i pierwsze uruchomienie, gdy pobierane są całe listy.

### Plan: 8-5 — Home w PSP otwiera menu, powrót z menu na tę samą pozycję

Zgłoszenia: w PSP przycisk Home od razu zamyka emulator, także przy przypisywaniu przycisków; po wyjściu z menu (Start)
zaznaczona jest pierwsza gra z listy.

- PPSSPP: opcja `--escape-exit` zamienia każdą pauzę w wyjście z programu, na każdym ekranie. Zastępuje ją
  `--pause-menu-exit`: Home otwiera menu pauzy, a emulator zamyka dopiero pozycja „Wyjdź”.
- PPSSPP sam obsługuje Home padów Xbox, więc nie dostaje wtedy dodatkowo klawisza Esc (menu od razu by się zamknęło,
  a w ustawieniach Esc przerywa przypisywanie). Domyślnie robi to tylko pierwszy pad, dopisujemy pozostałe trzy.
- Biblioteka na bieżąco pamięta zaznaczoną pozycję, nie tylko ostatnio otwartą grę: także kafelek serii i kolekcji.
  Wybór platform w TV pamięta zaznaczoną platformę, a pole szukania na komputerze wpisany tekst.
- Bez zmian: pozostałe emulatory (Home otwiera ich własne menu albo menu EmuStart).

Zakres systemowy: argumenty i klawisz menu wszystkich rodzin emulatorów; każde wyjście z listy gier i z listy platform.
U innych użytkowników: przypisania Home zmienione przez gracza zostają; pad PS5 w PPSSPP dalej otwiera menu przez Esc.

### Plan: 8-4 — zaznaczenie nie znika, gdy lista się skróci

Zgłoszenie: w oknie grafik po wyjściu z pola „Szukaj” nie widać zaznaczenia i nie da się nic wybrać.

Przyczyna: lista pamięta numer zaznaczonej pozycji także wtedy, gdy jej treść zastąpi krótsza. Numer spoza listy
nie wskazuje niczego, więc nie ma ramki, a A nic nie robi.

- Wspólny pomocnik list (`SmoothWheel`) wraca na pierwszą pozycję, gdy zaznaczenie wypadło poza listę.
- Karuzela gier w TV nie korzysta z tego pomocnika, więc dostaje tę samą regułę u siebie.
- Testy: okno grafik, biblioteka na komputerze (szukanie i filtr), karuzela TV.
- Bez zmian: zaznaczenie, które nadal istnieje, zostaje; listy menu, wybór platform i tabele panelu już to mają.

Zakres systemowy: wszystkie przewijane listy klienta z zaznaczeniem, nie samo okno grafik.
U innych użytkowników: błąd nie zależy od komputera ani pada; wystarczy krótsza lista.

### Plan: 8-3 — aktualizacja serwera z panelu (zaakceptowany 2026-12-24)

Po 8-2 klient aktualizuje się na każdym serwerze sam, ale program serwera każdy właściciel podmieniał ręcznie.

Zakres systemowy: jeden mechanizm podmiany i cofania dla obu programów (klient z 8-1, serwer teraz) i jedno zadanie sprawdzające wydania.
U innych użytkowników: serwer bierze paczkę z publicznego wydania na GitHubie, bez plików autora i bez ustawień.

| Część | Co robi |
|---|---|
| Wydanie | paczka serwera dostaje własny podpisany opis `serwer.json`; ten sam klucz |
| Sprawdzanie | `client_release_check` pobiera też nowszy serwer do `<dane>/server-release`; przy każdym starcie i raz na dobę |
| Panel | Ustawienia: wersja serwera, „SPRAWDŹ NOWĄ WERSJĘ” i „ZAINSTALUJ …”; pasek na każdej stronie, gdy nowa czeka. Po kliknięciu serwer sprawdza podpis i SHA-256, rozpakowuje, kończy bieżący krok zadania i zamyka się |
| Podmiana | ten sam `es-launcher`: kopie plików, podmiana, start z tymi samymi argumentami. Serwer, który nie wstanie, jest cofany; czeka się bez limitu, bo kopia bazy przed jej zmianą trwa długo |
| Baza | launcher jej nie kopiuje (bywa duża). Kopię przed zmianą układu robi serwer jak dotąd. Gdy po cofnięciu baza jest nowsza od programu, serwer sam przywraca tę kopię, a nowszą bazę zostawia obok; przy zwykłym starcie z nowszą bazą pyta |

Nie obejmuje: instalacji bez pytania, aktualizacji serwera ze strony www ani z klienta, usługi Windows.

### Plan: 8-2 — wydania klienta z GitHuba na każdym serwerze (uwaga użytkownika 2026-12-24)

W 8-1 nowe wersje trafiały tylko na serwer, na który wgrał je komputer budujący. Na serwerach innych osób nie pojawiłyby się nigdy.

Zakres systemowy: każdy serwer EmuStart, bez ustawień i bez dostępu do komputera budującego. Klienci dalej pobierają program tylko ze
swojego serwera. Obejmuje wszystkie wydania klienta; to samo wydanie na GitHubie ma też paczkę serwera dla nowych osób.

| Część | Co robi |
|---|---|
| Serwer | zadanie `client_release_check` raz na dobę i przy starcie bez wydania: najnowsze wydanie z publicznego repozytorium programu, podpis tym samym kluczem co klient, pobranie ZIP-a, SHA-256, dopiero potem opis. Starszej wersji nie przyjmuje |
| Zgodność | podpisany opis podaje najstarszy serwer, z którym klient działa (`server_min`: ostatnia zmiana kontraktu `libs/api`, liczona sama przy pakowaniu). Starszy serwer nie bierze takiego klienta i pisze o tym w logu |
| Wspólny kod | odczyt i podpis opisu w `libs/manifest`, używany przez serwer i klienta |
| Wydanie | `publish_client.py release`: wydanie na GitHubie z ZIP-em klienta, opisem i ZIP-em serwera. Podpis dalej na komputerze budującym, klucz nie trafia do GitHuba. `publish` zostaje do serwera bez internetu |

Nie obejmuje: aktualizacji samego serwera z panelu (osobny plan 8-3), budowania wydań na GitHubie, innych systemów niż Windows.

README napisane od nowa według obecnego stanu: co działa, co jest w planach, instalacja serwera i klienta, aktualizacje.

### Plan: 8-1 — aktualizacja klienta z serwera EmuStart (decyzja użytkownika 2026-12-24)

Klient aktualizuje się sam z serwera, a nowy komputer pobiera program ze strony serwera, jak w EmustartNXT. Bez GitHuba: wydanie
trafia na serwer prosto z komputera, na którym powstało (zmienione w 8-2). Zmienia ADR 0015 w tej części; podpis i cofanie zostają.

Zakres systemowy: jedno wydanie dla każdego klienta i dla strony. Protokół podaje system (`windows`), więc wydania na inne systemy
dojdą bez zmiany tras.

| Część | Co robi |
|---|---|
| Wydanie | `tools/publish_client.py`: numer wersji z liczby commitów, budowa, ZIP z całym klientem, opis z SHA-256 i podpisem Ed25519, zapis do `<dane serwera>/clients` (opis jako ostatni) |
| Serwer | `GET /client/release` (podpisany opis) i `GET /client/file` (ZIP kawałkami); strona daje ten sam plik |
| Klient | sprawdza po połączeniu i co dobę; „Nowa wersja” w bibliotece i ustawieniach, na pulpicie i w TV; pobranie z postępem po kliknięciu; podpis sprawdza własnym kluczem, starszej wersji nie przyjmuje |
| Podmiana | `es-launcher` czeka na zamknięcie klienta, podmienia pliki, uruchamia nowego. Gdy nowy nie wstanie, wracają stare pliki i kopia bazy klienta. Przerwana podmiana cofa się przy następnym starcie |

Klucz prywatny leży poza repozytorium, na komputerze wydającym. Serwer jest dostępny z internetu, więc bez podpisu włamanie na niego
dawałoby uruchomienie dowolnego programu u każdego gracza.

Po przeglądzie bezpieczeństwa: z jednego folderu działa jeden klient (drugie uruchomienie pokazuje otwarte okno), bo podmiana i cofanie
ruszają wspólną bazę. Gdy nie da się przywrócić wszystkich plików, klient nie startuje, tylko mówi, co zrobić.

Nie obejmuje: aktualizacji samego serwera, pobierania samych różnic (cały ZIP), aktualizacji bez pytania, wydań na inne systemy
(Linux później, próby w WSL). Pierwszy raz klienta i serwer trzeba jeszcze podmienić ręcznie.

### Plan: 6c — zapisy gier: synchronizacja, sloty, przegląd stanów i kosz (zaakceptowany 2026-12-24, po 8-1)

Prośba użytkownika z 2026-12-23 i 2026-12-24. Zmienia wcześniejszą decyzję, że synchronizacja jest poza pierwszą wersją (ADR 0022).
Wzór: EmustartNXT (`savesync`, `syncclient`, `savebundles`, `saveslots`, `saverules`, `ps2states`).

Zakres systemowy: jeden mechanizm paczek zapisów dla wszystkich gier i emulatorów. Rodzina emulatora podaje tylko listę plików gry.

| Krok | Zakres |
|---|---|
| 6c-1 | Serwer: paczki zapisów na konto, grę, slot i rodzaj; aktualna wersja i 10 poprzednich; odmowa, gdy klient nie zaczynał od bieżącej; limity rozmiaru. Protokół bez ścieżek i pojęć Windows, pod Androida, iOS i macOS |
| 6c-2 | Klient: pobranie przed grą, wysłanie po grze, zaległości po powrocie połączenia, postęp na ekranie także w TV. Konflikt rozstrzyga gracz, druga wersja zostaje w kopii. Najpierw RetroArch, DuckStation i PCSX2, bo mają już folder na grę |
| 6c-3 | Ekran „Zapisy” w szczegółach gry (pulpit i TV): 4 sloty „przejść”, lista stanów z miniaturą i datą, wczytanie, zmiana numeru, kopiowanie i przenoszenie między slotami, usunięcie do kosza i przywrócenie, poprzednie wersje z serwera |
| 6c-4 | Pozostałe emulatory: wspólny folder, więc pliki gry wybierane po numerze gry albo płyty. Emulator, dla którego nie da się tego zrobić pewnie, jest pomijany z komunikatem, a nie zgadywany |
| 6c-5 | Gry GOG: reguły miejsc zapisu z ludusavi-manifest (MIT) po numerze produktu, poprawki na serwerze i u gracza |

Zasady z ADR 0022 bez zmian: pusty folder nie kasuje zapisów na serwerze, stany się sumują, przed podmianą powstaje kopia, bez
połączenia gra rusza na plikach lokalnych. Stany zależą od wersji emulatora: niezgodny jest oznaczony, nie usuwany.

Nie obejmuje: aplikacji na inne systemy, przenoszenia zapisów z EmustartNXT, gier ze Steam (ma własną chmurę).

### Plan: 7-30 — ostatnio wybrana grafika wygrywa (zgłoszenie użytkownika 2026-12-24)

Dotąd nieruchoma i animowana były osobnymi wyborami, a animowana zawsze zasłaniała nieruchomą. Po wybraniu nieruchomej trzeba było
ręcznie usuwać animację pod innym filtrem. Zastępuje to zdanie „statyczna i animowana to osobne wybory” z 7-12.

Zakres systemowy: wspólny zapis wyboru (`ArtSync::choose`), czyli okładki i tła wszystkich gier, na serwerze i na innych urządzeniach
konta, a nie jeden ekran.

- Wybór nieruchomej usuwa wybraną animację tej samej grafiki, w jednym zapisie na serwerze.
- Wybór animowanej zasłania nieruchomą. Wcześniej wybrana nieruchoma zostaje pod spodem na czas przygotowania i przy wyłączonych
  animacjach.
- „Przywróć domyślną” usuwa oba wybory, niezależnie od filtra.
- Znika komunikat o usuwaniu animacji.
- Nie obejmuje: gier, które już mają oba wybory (2 na komputerze użytkownika); wystarczy wybrać grafikę jeszcze raz.

### Plan: 7-29 — animacje, których nie dało się otworzyć (zgłoszenie użytkownika 2026-12-24)

Pomiar: dzienniki wskazują 11 różnych plików. Pięć to tła po ok. 600 klatek odrzucone 2026-12-23, przed zmianą limitów z 7-17. Sześć nie
otwiera się nadal: 3 pliki PNG są urwane już u dostawcy (62 z 80, 45 z 91 i 39 z 66 klatek), 2 mają 1800 i 3423 klatki przy limicie
1000, a 1 ma 73 MB przy limicie pobierania 64 MB.

Zakres systemowy: wspólny dekoder `es-imgdec` i wspólne pobieranie, czyli wszystkie animacje (okładki i tła, wybór grafik i biblioteka)
w każdym formacie, a nie sześć wymienionych plików.

- Plik urwany albo uszkodzony w środku gra tyle, ile da się odczytać, od 2 klatek wzwyż. Mniej = błąd jak dotąd.
  Wyjątek: WebP urwany w połowie biblioteka może odrzucić w całości (nie sprawdzone; w dziennikach takiego nie było).
- Wynik ponad 128 MB nadal odpada w całości; najdłuższe zmierzone pliki dają 22–32 MB.
- Animacja ponad limit klatek albo pikseli gra swój początek zamiast odpaść. Limit klatek 1000 → 2000; limit pikseli bez zmian.
- Limit pobierania i wejścia animacji 64 → 96 MB. Limity pamięci i czasu dekodera, izolacja procesu i limity obrazów nieruchomych bez zmian.
- Odtwarzacz z 7-28: wątki dekodujące klatki dostają wydajne rdzenie, jeżeli procesor ma dwa rodzaje.

### Plan: 7-28 — płynne okno przy wielu animacjach (zgłoszenie użytkownika 2026-12-24)

Objaw: przy kilkunastu animowanych plakatach naraz okno odświeża się raz na sekundę i przestaje reagować.
Przyczyna: `AnimatedImage` z Qt dekoduje klatki w wątku okna. Pomiar na 65 animacjach z dysku (próba 14): klatka 480×720 to 2–4,5 ms,
co 33–65 ms, czyli 3–13% rdzenia na jedną grafikę; dziennik pokazał zacięcia okna po 550–880 ms, jedno po drugim.

Zakres systemowy: wspólny odtwarzacz dla wszystkich miejsc z `AnimatedImage` (kafelki i podgląd w wyborze grafik, okładki na pulpicie i w
karuzeli TV, karta gry, tła), a nie sam ekran wyboru grafik.

- Nowy element `MotionView` (C++): klatki dekodowane w puli wątków w tle (połowa rdzeni, najwyżej 8), okno tylko
  podmienia gotowy obraz. Dla jednej grafiki czeka najwyżej jedna klatka, więc pamięć nie rośnie.
- Gdy procesor nie nadąża, zwalniają animacje, a nie okno. Klatki nie są nadrabiane.
- Stoją: przy przewijaniu, poza ekranem, niewidoczne, w trakcie gry i w nieaktywnym oknie. Kafelki i podgląd w wyborze grafik dotąd nie
  stawały w trakcie gry i w nieaktywnym oknie.
- Sprawdzenie: test, że okno odpowiada przy wielu animacjach, i pomiar przed oraz po na prawdziwych plikach.
- Nie obejmuje: dekodowania na karcie graficznej (karty nie dekodują WebP) i zmiany formatu przygotowanych plików.

### Plan: 7-27 — podgrupy wewnątrz serii

Zgłoszenie i akceptacja użytkownika 2026-12-24. Węższa seria albo świat, które gra ma obok swojej serii, były
pomijane, jeśli dostawca nie zapisał, że jedno należy do drugiego.

- Seria dzieli się na węższe serie i światy swoich gier (mniej różnych tytułów w całej bibliotece; większy świat z tej
  samej rodziny też, gdy obejmuje mniej niż połowę serii). Najpierw
  najszersza z nich, w niej następne. Podgrupa musi leżeć w serii co najmniej w połowie albo mieć z nią wspólną
  nadrzędną, żeby kilka gier łączących dwie obce serie nie robiło z jednej części drugiej. Podgrupa z jedną grą dalej nie jest osobnym poziomem (7-22).
- Seria nie trafia już pod mniejszą od siebie markę (dotąd bywało odwrotnie: duża marka pod jedną ze swoich serii).
- Seria trafia do szerszej, gdy według danych dostawcy wszystkie jej gry też tam należą, szersza ma co najmniej 1,5 raza więcej tytułów,
  a jej nazwa zawiera się w nazwie węższej.
- Gra dostaje też serie i światy wspólne dla gier o tym samym tytule, początku tytułu albo o tytule równym dalszej
  części jej tytułu („Marka - Tytuł - Opis”), ale tylko spokrewnione z jej obecną serią albo światem.
- Bez zmian: serie wpisane przez gracza nie dostają nowych grup, dema Amigi nie są zgadywane, nic nie trafia do bazy
  ani na serwer.
- Zakres systemowy: jedno drzewo (`GroupTree::build_series`) dla wszystkich serii i systemów, w TV i na pulpicie.
  Wynik na całej bibliotece: serie z podgrupami 175 → 226, budowa drzewa 0,16–0,23 s w wydaniu.

### Plan: 7-26 — LT/RT przeskakuje do następnej litery

Zgłoszenie użytkownika 2026-12-24: LB/RB zmienia platformę, więc LT/RT ma przeskakiwać litery w oglądanym systemie.

- `LibraryModel::jump(wiersz, naprzód)`: pierwszy wiersz następnej albo poprzedniej litery. Litera z tytułu do
  sortowania, bez znaków diakrytycznych; cyfry i znaki to jedna grupa. Na końcu listy zawija się jak karuzela.
- Lista ułożona po roku (sortowanie „najnowsze/najstarsze”, wnętrze serii) skacze o rok, bo litery są tam wymieszane.
- TV: skok bez przewijania karuzeli, podpowiedź „LT RT Litera” (przy liście po roku „Rok”). Pulpit: to samo w siatce
  gier, z klawiatury − i +.
- Kolejność listy bez rozróżniania wielkości liter. Dziś w „Wszystkie” alfabet leci dwa razy (najpierw tytuły wielką
  literą, potem małą), a w GOG jedna gra na M stoi po Z.
- Zakres systemowy: wspólny model, więc wszystkie systemy, „Wszystkie”, serie i kolekcje w obu widokach. Wybór grafik
  zachowuje LT/RT jako rozmiar. Bez zmian: wybór platformy, ustawienia, przytrzymanie spustu (jeden skok na naciśnięcie).

### Plan: 7-25 — brakujące serie w całej bibliotece (przyjęte 2026-12-24)

Zgłoszenie użytkownika 2026-12-24: w seriach brakuje gier, zauważone przy automatach.

Zakres systemowy: wszystkie systemy i cała biblioteka (36 661 gier). Sprawdzono dotąd 23 500: serię ma 8 596 (37%).

Pomiar, gdzie giną gry (23 100 sprawdzonych): 26% nierozpoznanych w IGDB, 30% rozpoznanych, ale bez serii w IGDB,
7% tylko z marką. Kolejka idzie alfabetycznie; brakuje jeszcze gier od O do Z.

- Tytuł z dwiema nazwami („A / B”, 93 gry) szuka w IGDB każdej nazwy osobno. Dziś szuka całości i prawie nigdy nie
  trafia. To samo dotyczy doboru grafik: SteamGridDB, iiDB i IGDB nie znalazły żadnej z 8 sprawdzonych takich gier.
  Zapamiętane „nie znaleziono” dla tych tytułów są kasowane.
- Gra bez serii dostaje ją od innych gier w bibliotece, w tej kolejności:
  1. ten sam tytuł na innym systemie (trafność 99,1%),
  2. ten sam początek tytułu co co najmniej dwie różne gry ze wspólną serią (98,0%),
  3. początek tytułu równy nazwie znanej serii (92,9%).
  Trafność zmierzona na grach o znanej serii. Razem 96,5%.
  Wynik na całej bibliotece: w seriach widać 11 501 gier zamiast 9 068, w tym 408 automatów zamiast 285.
- Reguły liczy klient przy budowaniu listy. Wynik nie trafia do bazy ani na serwer; wybór gracza ma pierwszeństwo.
- Bez list tytułów w kodzie.
- Bez zmian: rozpoznawanie kolekcji, ręczne serie, zasada „jeden tytuł na kilku platformach to nie seria”.
- Poza zakresem: 721 rodzin (2 306 gier) z numerem albo podtytułem, których IGDB nie zna jako serii. Tu trafności nie da się zmierzyć.


### Plan: 7-24 — mniejsze litery w TV, strona gry bez pustych miejsc, procesor serwera

Zgłoszenia użytkownika 2026-12-24: litery w TV za duże (na 16:9 też), puste miejsce nad tytułem gry, za szerokie marginesy
okładki; serwer zajmuje 30% procesora, choć nic nie robi; zadania w kolejce bez terminu wykonania.

Przyczyny:
- Skala TV liczyła się z samej wysokości ekranu, więc na ekranach 16:10 i 3:2 wszystko było za duże.
- Pulsujący kwadrat w panelu odświeżał całe okno z częstotliwością ekranu, także gdy zadania tylko czekały. Na komputerze
  bez sprawnej karty graficznej rysuje to procesor (pomiar: 159% rdzenia, bez animacji 0%).
- Zdarzenie `job.progress` nie niosło terminu, więc zadanie zaplanowane na później panel opisywał jako „w kolejce”.

Zmiany:
- Wszystkie ekrany TV: skala z mniejszej wartości (szerokość / 1920, wysokość / 1080), tekst 18 px zamiast 24 px przy 1080p
  (tyle, co w oknie na pulpicie).
- Tytuły w TV: strona gry 30 zamiast 52, lista gier 28 zamiast 40, podpisy platform 26 zamiast 38.
- Strona gry (TV i okno): tytuł zaczyna się na wysokości góry okładki; ramka okładki ma szerokość obrazka, odstęp do
  tekstu jest mniejszy.
- Panel: wskaźnik miga raz na 0,6 s bez płynnego przejścia i tylko wtedy, gdy zadanie trwa. Klient: pasek zadania bez liczb
  przesuwa się 10 razy na sekundę.
- Panel: każde czekające zadanie ma podane, kiedy ruszy: data i godzina albo „po trwającym zadaniu” z szacowanym czasem.
  Na pasku pracy i w tabeli Zadania. `job.progress` ma nowe pole `next_run_at`.
- Bez zmian: okno na pulpicie poza stroną gry, ustawienie wielkości liter w programie.

### Plan: 7-23 — zanik prądu, zajęty dysk, nazwa serii na kafelku

Prośba użytkownika (2026-12-24): nazwa serii na jej kafelku i zabezpieczenie serwera przed zanikami prądu.

- Kafelek serii i kolekcji (pulpit i TV): na okładce nazwa grupy i pod nią liczba gier. Kafelki gier bez zmian.
- Znacznik pracy w `<server_data>`: powstaje przy starcie, znika przy porządnym zamknięciu. Został = serwer wyłączono nagle.
  Plik jest otwarty na wyłączność, więc drugi serwer na tych samych danych nie ruszy i powie dlaczego.
- Po nagłym wyłączeniu baza jest sprawdzana przed użyciem (z postępem w oknie serwera). Po zwykłym zamknięciu bez sprawdzania.
- Uszkodzona baza: serwer pokazuje datę najnowszej sprawnej kopii i pyta, czy ją przywrócić; bez zgody nie rusza niczego i się zamyka.
  Uszkodzone pliki zostają obok pod inną nazwą. Zanik prądu w trakcie przywracania: następny start je kończy.
- Zmiany z klientów i z panelu trafiają na nośnik w ok. sekundę (dotąd do 30 s), w osobnym wątku, bez czekania klientów.
- Dziennik bazy powyżej 256 MB wątek w tle opróżnia do końca. Przy ciągłych zapisach rósł dotąd do 1 GB, a wtedy przenosił go
  zapis pod blokadą bazy i czekali wszyscy. Granica 1 GB zostaje na wypadek awarii wątku.
- Diagnostyka: zapis dziennika na nośnik dłuższy niż sekunda trafia do pliku diagnostyki.
- Pliki gier GOG zapisane w ostatnich 10 minutach przed nagłym wyłączeniem są sprawdzane w pierwszej kolejności, uszkodzone pobierane ponownie.
- Diagnostyka: przy zapytaniach HTTP adres pytającego (tylko w pliku diagnostyki, włączanym ręcznie).
- Nie obejmuje: kopii szukanych poza folderem lokalnym serwera, wstrzymywania innych zadań na zajętym dysku (robi to już
  weryfikacja GOG), klienta.

### Plan: 7-22 — seria to co najmniej dwie różne gry, platforma na kafelkach

Zgłoszenie użytkownika (2026-12-24): jedna gra wydana na kilku platformach nie jest serią; w widoku serii ma być widać platformę gry.
Dotyczy całej biblioteki, w kodzie nie ma tytułów ani wyjątków.

- Grupa jest serią, gdy ma co najmniej dwie różne gry (dotąd: dwie pozycje biblioteki). Ta sama gra liczy się raz: ten sam tytuł
  (bez różnic w zapisie) albo ta sama data premiery ze źródła serii i te same numery w tytule (wydania regionalne pod inną nazwą).
- Grupa z jedną grą na kilku platformach: jej pozycje stoją poziom wyżej, a na samej górze grupa znika. Gry zostają w swoich systemach.
- Przy szukaniu liczy się cała seria, nie same trafienia, więc seria nie znika, gdy pasuje tylko jedna jej gra.
- W seriach i kolekcjach każdy kafelek (pulpit i TV) ma u dołu nazwę platformy, a kafelek grupy liczbę gier.
- Nie obejmuje: zmiany danych na serwerze i ponownego rozpoznawania; reguła działa przy wyświetlaniu.

### Plan: 7-21 — wersje emulatorów czekające na zgodę widoczne na górze

Zgłoszenie użytkownika (2026-12-24): log mówi, że nowa wersja rdzenia FBNeo czeka na zatwierdzenie, a panel tego nie pokazuje;
pozycje do zatwierdzenia mają być zawsze na górze listy.

- Przyczyna: przy rdzeniach aktualizowanych ręcznie serwer pisał „czeka” tylko do logu. Teraz zapamiętuje tę wersję i podaje ją panelowi.
- Panel: taki rdzeń ma stan „czeka na zgodę: wersja” i przycisk ZATWIERDŹ (dotąd „gotowy” i AKTUALIZUJ).
- Pozycje czekające na zgodę zawsze na górze listy emulatorów, także po sortowaniu kolumną.
- Nie obejmuje: ODRZUĆ dla rdzeni (bez zgody zostaje obecna wersja), innych sekcji panelu.

### Plan: 7-20 — zaznaczenie zawsze widoczne, szybsze małe zapisy

Zgłoszenie użytkownika (2026-12-24): zaznaczenie wychodzi poza ekran, a lista się nie przewija, w kilku miejscach.

- Siatka gier na pulpicie: przewijanie za zaznaczeniem było wyłączone (od początku, 4f-1).
- Lista źródeł na pulpicie i menu panelu serwera: przewijanie ze stałą prędkością Qt nie nadążało za przytrzymanym klawiszem.
- Źródła grafik: formularz nie przewijał się za polem. Jedna wspólna funkcja z oknem wyboru języków i dodatków.
- Pozostałe listy (menu, ustawienia, wybór grafik) sprawdza ten sam test z przytrzymanym klawiszem.
- Odstęp między ostatnią platformą a „Ustawienia (F10)”.
- Z pomiarów 7-18: każdy zapis do serwera czekał ok. 45 ms na potwierdzenie pakietu; `no_delay` na połączeniach klienta i serwera.
- Licznik szukania grafik i serii obejmuje gry już sprawdzone (liczył od zera po każdym starcie klienta).
- Nieudany zapis wyborów na serwer nie przerywa szukania na godzinę: wynik jest w bazie klienta i idzie z następnym.
- Serwer: suma SHA-256 pobranej paczki emulatora bez blokady bazy (244 MB = 21 s bez odpowiedzi dla klientów).
- Diagnostyka: wpis, gdy ktoś trzyma bazę ponad sekundę. Przyczyna postoju z 10:52 jeszcze nieustalona.

### Plan: 7-19 — postęp startu serwera w oknie

Zgłoszenie użytkownika (2026-12-24): po zaniku prądu dyski były zajęte, kopia bazy przed zmianą wersji trwała kilkanaście minut zamiast
43 s, a okno serwera nie pokazywało, że coś się dzieje.

- Przy starcie odświeżana co sekundę linia w konsoli: kopia bazy (MB z ilu, ile zostało), sprawdzanie i pakowanie kopii, wczytywanie bazy.
- Linia jest tylko w konsoli; log w pliku bez zmian.
- Nie obejmuje: przyczyny pustego okna na serwerze użytkownika (nieustalona; ta sama wersja lokalnie wypisuje komunikat od razu).

### Plan: 7-18 — tryb diagnostyczny klienta i serwera (zaakceptowany 2026-12-24)

Prośba użytkownika: rozbudowane logi obu programów do śledzenia na żywo przy instalacji, graniu i pobieraniu obrazów.

- Ten sam program, bez osobnej wersji: tryb włącza pusty plik `diagnostyka.txt` obok programu, sprawdzany przy starcie. Bez pliku nic
  się nie zmienia i nic nie jest dopisywane.
- Klient, `data/logs/diagnostyka.log`: start, każde zapytanie do serwera i do internetu (host, ścieżka, kod, rozmiar, czas, prędkość),
  praca `es-imgdec` (rozmiary, czas), zadania z paska (start, etapy, koniec), zacięcia okna od 200 ms z nazwą zadania, co minutę pamięć
  i procesor, ostrzeżenia interfejsu. Do 20 MB, potem jeden poprzedni plik `.1`.
- Serwer, w dotychczasowym logu: każde zapytanie (metoda, ścieżka, kod, rozmiar, czas przygotowania i wysyłania), co minutę pamięć i
  procesor.
- Prywatność: bez nagłówków, treści i części adresu po `?`; ścieżki z kodami jednorazowymi są zasłonięte.
- Nie obejmuje: przełącznika w ustawieniach i wysyłania logów gdziekolwiek.
- Po przeglądzie bezpieczeństwa: pomiary serwera idą do osobnego `srv_data/logs/diagnostyka.log` z tym samym limitem 20 MB co u klienta
  (zapytania przysyła też internet), wpis ma najwyżej 1000 bajtów i jedną linię.
- Razem z tym decyzja użytkownika (2026-12-24, zmienia 7-12): animowane są tylko okładki i tła; **logo jest zawsze nieruchome**, z
  przezroczystością. Wybór grafik nie pokazuje animowanych logo i żadne nie są pobierane.

### Plan: 7-17 — szybsze przygotowanie animacji na wydajnych rdzeniach (zaakceptowany 2026-12-24)

Decyzja użytkownika: podział na rdzenie, tylko wydajne, bez oszczędnych. Powód: jeden plik (ok. 600 klatek) przygotowuje się 7–19 s na
jednym rdzeniu, pobranie trwa poniżej sekundy.

- `es-imgdec` zmniejsza i zapisuje klatki animacji w kilku wątkach (odcinki kolejnych klatek, potem złożone w jeden plik). Odczyt źródła
  zostaje po kolei. Czasy klatek, pętla, przezroczystość i limity (klatki, piksele, pamięć 1 GB, czas) bez zmian.
- Wydajne rdzenie wskazuje Windows (klasa wydajności), nic nie jest wpisane na stałe. Proces dostaje tylko te rdzenie; gdy wszystkie są
  jednakowe, używa wszystkich. Niższy priorytet, żeby okno programu zostało płynne.
- Skutek uboczny: plik może być nieco większy (każdy odcinek zaczyna się pełną klatką).
- Izolacja bez zmian: ten sam proces bez sieci i plików, bez procesów potomnych.
- Sprawdzenie: test zgodności klatek i czasów z oryginałem, test wyboru rdzeni, pomiar czasu i rozmiaru przed i po.
- Nie obejmuje: zwykłych obrazów (trwają ułamek sekundy) i odtwarzania.
- Wynik pomiaru (8 wydajnych rdzeni, tło 1920×620 → 1280 px): 600 klatek 19,0 → 5,6 s, 385 klatek 11,5 → 3,3 s; plik większy o 0–10 %,
  odchyłka od oryginału bez zmian. Resztę czasu zajmuje odczyt źródła, który idzie po kolei.

### Plan: 7-12 — animacje w bibliotece (zaakceptowany 2026-12-24, ze zmianą użytkownika)

Zmiana użytkownika: gdy obok siebie leży kilka animowanych okładek, ruszają się **wszystkie widoczne**, nie tylko zaznaczona. Zastępuje
to zdanie z ADR 0020 „tylko dla zaznaczonej pozycji”. Wcześniejsze decyzje zostają: tło animowane gra od razu, gdy jest dostępne
(2026-12-14); statyczna i animowana to osobne wybory.

- Co się rusza: wszystkie widoczne okładki z wybraną animacją (pulpit, karuzela TV, karta gry) oraz tło (TV i karta gry) i logo (TV)
  zaznaczonej gry. Przy przewijaniu i poza ekranem stoją. Do czasu przygotowania i przy braku animacji widać grafikę statyczną.
- Skąd: animacja wybrana przez gracza. Bez wyboru samo **tło** jest szukane w SteamGridDB, potem iiDB (gdy jest klucz); tło statyczne
  wybrane ręcznie wyłącza to szukanie dla tej gry. Okładki i loga ruszają się tylko po wyborze gracza.
- Pobieranie: dopiero dla gier, przy których gracz się zatrzymał, najwyżej dwie naraz. Przygotowane pliki w `data/images/ruch`, limit 2 GB;
  najdawniej oglądane znikają pierwsze, wybrane przez gracza na końcu. Bez internetu grają te, które są na dysku. Pasek zadań pokazuje,
  ile animacji jest w przygotowaniu.
- Pauza (także pobierania): gdy działa gra albo okno programu jest nieaktywne. Dekodowanie nadal tylko w `es-imgdec`.
- Ustawienia → Wygląd: „Animacje” włączone / wyłączone, domyślnie włączone; wyłączone także nie pobiera.
- Pomiar przed scaleniem: pamięć i procesor przy kilku animowanych okładkach naraz.
- Po przeglądzie bezpieczeństwa: włączenie gry, nieaktywne okno i wyłącznik przerywają też zaczęte przygotowanie (najpóźniej po bieżącym
  pobraniu albo dekodowaniu); prośba serwisu o przerwę i odrzucony klucz wstrzymują szukanie teł we wszystkich grach; pliki `.tmp` po
  przerwanym zapisie są usuwane; limit dysku znosi nieczytelne wpisy.
- Nie obejmuje: grafik platform w przeglądarce grafik (osobny krok) i samodzielnego szukania animowanych okładek i logo.

### Plan: 7-16 — RetroAchievements (zaakceptowany 2026-12-24, po padach 6b-22, przed animacjami 7-12)

Pytanie użytkownika 2026-12-24. Etap 0 (D3) odłożył je poza 1.0, w nowym programie nie ma nic poza usuwaniem kluczy `cheevos_*` z ustawień.

- Sprawdzone w EmustartNXT (`api.py` ra_login, `profiles.py`, `ingame.py` apply_cheevos): logowanie w programie, hasło idzie tylko do
  retroachievements.org, zapisany jest token; konto osobno dla gracza; przed grą program wpisuje je do RetroArch, DuckStation i PCSX2;
  tryb hardcore jako przełącznik; przejęcie konta zalogowanego już w emulatorze.
- Zakres: to samo w nowym kliencie, dodatkowo Dolphin. Token w `keys.bin` klienta, nigdy na serwerze ani w logach, usuwany z ustawień
  emulatora po grze. Wylogowanie. Ekran w ustawieniach, pulpit i TV.
- Hardcore domyślnie wyłączony, bo blokuje wczytywanie stanów; po włączeniu menu gry nie pokazuje „Wczytaj stan”.
- Sprawdzone przed kodem (2026-12-24): serwis wymaga nagłówka z nazwą i wersją programu, a token każe traktować jak hasło; hasło idzie w
  treści zapytania, nie w adresie. Gra jest rozpoznawana po sumie pliku: tłumaczenie albo wydanie spoza listy serwisu nie ma osiągnięć,
  program tego nie obchodzi. Hardcore zależy od wersji emulatora; nieuznana daje tylko osiągnięcia zwykłe. Dolphin:
  `User/Config/RetroAchievements.ini` (`Enabled`, `Username`, `ApiToken`, `HardcoreEnabled`, domyślnie włączony, więc zapisujemy zawsze).
- Kroki: (1) logowanie, przechowanie i wpisanie konta do emulatora na czas gry; PCSX2 trzyma token w osobnym `secrets.ini`, więc dziennik
  przywracania obsługuje kilka plików; (2) dział „Osiągnięcia” w ustawieniach.
- Po przeglądzie bezpieczeństwa (2026-12-24): wspólne sprzątanie konta przy każdym wyjściu z gry, także po nieudanym starcie; błąd w jednym
  pliku nie zatrzymuje przywracania pozostałych; po ponownym starcie klienta nic nie jest przywracane, dopóki działa emulator z folderu
  EmuStart (ponawia następna gra, start klienta albo wylogowanie). Zostaje: dwa klienty naraz i gra uruchomiona, gdy poprzedni emulator
  jeszcze działa.
- Bez konta w EmuStart program nie zmienia konta wpisanego w emulatorze. Z kontem: własne wpisy gracza wracają po grze.
- Nie obejmuje: listy osiągnięć gry w oknie EmuStart i kont kilku graczy naraz.

### Plan: 7-15 — program dla różnych komputerów i graczy (zaakceptowany 2026-12-24 ze zmianą użytkownika)

Uwaga użytkownika 2026-12-24: program nie może być dopasowany do jednej konfiguracji. Przegląd kodu nie znalazł ścieżek, adresów, nazwisk
ani modeli sprzętu z jednej instalacji. Zostały założenia w wartościach domyślnych.

- (1a) Wersja gry emulowanej, decyzja użytkownika 2026-12-24: domyślna kolejność USA, Europa, Japonia, taka sama dla każdego gracza
  i niezależna od kraju w Windows. Wydania „World” stoją zaraz za USA. Ta sama kolejność dla okładek Libretro (dziś własna). Zmienia
  ADR 0021 (było Europe, World, USA, Japan).
- (1b) Gdy domyślna wersja nie ma języka, który gracz zna, a jest tłumaczenie fanowskie (`T-En` itp.) na taki język, klient pyta przed
  pierwszą instalacją albo uruchomieniem: oryginał (np. po japońsku) czy z tłumaczeniem. Wybór zapisuje się na koncie, więc pytanie pada
  raz; zmiana dalej w „Więcej…”, „Wersja gry”. Reguła patrzy na języki, nie na listę tytułów ani samą Japonię.
- (1c) Języki gracza: domyślnie z Windows i angielski na końcu, zapisane na koncie, zmiana w ustawieniach klienta (pulpit i TV) razem
  z kolejnością regionów. Decydują o zaznaczonym języku instalacji GOG, języku opisu i pytaniu z (1b). Dziś stałe pl/en bez ekranu,
  instalacja GOG zaznacza angielski, opisy GOG są tylko pl/en.
  Ustalenia do (1b) i (1c), 2026-12-24: wersje „(Japan)” mają w bazie sam region, więc język bierze się z regionu, a gdy regionu nie da
  się przełożyć na język, pytania nie ma. Pytanie tylko z połączeniem z serwerem. Wartość startowa serwera i opisów to angielski (było
  pl, en); klient przy pierwszym połączeniu konta zapisuje języki z Windows. Opisy GOG: angielski i języki kont spośród pl, de, fr, ru,
  zh, bo tylko te GOG naprawdę tłumaczy (sprawdzone 2026-12-24); nowy język w ustawieniach = opisy pobrane przy następnym sprawdzeniu.
  Naprawa po drodze: „WZNÓW INSTALACJĘ” zachowuje języki i DLC wybrane na początku (dotąd wracał wybór domyślny).
  Skutek uboczny: zmiana języków albo kolejności regionów zmienia domyślną wersję także gier już zainstalowanych, bez wyboru na koncie.
- (2) Pierwsze uruchomienie serwera: wybór adresu sieciowego i portu w panelu. Dziś nasłuch `127.0.0.1:8443`, zmiana tylko w pliku.
  Ustalenia do (2), 2026-12-24: panel, Ustawienia: adres wybierany z adresów tego komputera, port wpisywany. Zmienia tylko pierwszy
  nasłuch prywatny i dopisuje adres do `hosts`; reszta pliku bez zmian. Nasłuch publiczny dalej wyłącznie w pliku (ADR 0007, T-62).
  Serwer przełącza się od razu; gdy nowy adres nie działa, wraca stary nasłuch i stary plik (dziś nieudane przeładowanie zostawia serwer
  bez nasłuchu, więc ta sama naprawa obejmuje PRZEŁADUJ KONFIGURACJĘ). Urządzenia zarejestrowane wcześniej znają tylko stary adres:
  panel mówi o tym i prosi o drugie naciśnięcie. Gdy serwer słucha tylko na `127.0.0.1`, panel pokazuje to przy kodach rejestracji.
  W Ustawieniach to jeden wiersz rozwijany przyciskiem ZMIEŃ ADRES SERWERA, żeby nie zabierał miejsca tabeli.
  Nie obejmuje: reguły zapory Windows i przekierowania portu na routerze (6b-16).
- (3) Pady: plan 6b-22; do tego podpowiedzi z nazwami przycisków podłączonego pada (Xbox, PlayStation, Nintendo).
  Szczegóły (2026-12-24): nazwy według pada, na którym ostatnio naciśnięto przycisk; pad nieznanego rodzaju = nazwy Xbox. Działanie
  zależy od miejsca przycisku, nie od litery: dolny przycisk zatwierdza, więc na padzie Nintendo podpowiedź pokazuje „B”.
- (4) Interfejs w innych językach: osobna decyzja, bo obejmuje wszystkie teksty klienta i panelu.
- Test: czysty komputer bez danych, Windows w innym języku i kraju, pad inny niż XInput.
- Nie obejmuje: innych systemów niż Windows.

### Plan: spacja w polu szukania gier

- Błąd: na pulpicie spacja w polu „Szukaj gry…” działała jak Enter i przenosiła na listę gier. Teraz wpisuje spację; na listę
  przechodzi Enter albo strzałka w dół, jak dotąd.
- Pozostałe pola tekstowe (wspólne `FormField`) dostają klawisz przed skrótami ekranu, więc błędu nie mają; pilnuje tego test.

### Plan: 7-10 — grafiki z TheGamesDB

Trzeci z brakujących dostawców (kolejność użytkownika z 2026-12-23).

- Sprawdzone w EmustartNXT (`art_sources.py`, `Tgdb`): numery platform, rezerwa 100 zapytań z miesięcznej puli (ok. 1000) i przednia
  okładka przenosimy. Dopasowania „podobna nazwa” nie: automat bierze tylko pewne.
- Okładka (przód pudełka), tło (`fanart`) i logo (`clearlogo`), tylko statyczne. Zrzut ekranu i ekran tytułowy nie są tłem.
- Ostatni w kolejności, po Libretro: pyta tylko o gry, którym nadal czegoś brakuje. Jedna gra to najwyżej dwa zapytania.
- Automat najpierw pyta o stan puli (to zapytanie jej nie zużywa) i kończy przy 100 pozostałych, żeby zostało na ręczny wybór.
- Skutek: przy puli 1000 automat obsłuży ok. 450 gier miesięcznie.
- API przyjmuje klucz tylko w adresie, więc adresu tych zapytań nigdzie nie zapisujemy. Pliki pobieramy bez klucza z `cdn.thegamesdb.net`.
- Automat pomija platformy bez znanego numeru (m.in. ZX Spectrum, Atari ST, Neo Geo, Xbox, Switch) oraz dema WHDLoad. Ręczne
  wyszukiwanie działa także dla nich, bez filtra platformy.

### Plan: 7-8 — grafiki z iiDB

Drugi z brakujących dostawców (kolejność użytkownika z 2026-12-23). W starych programach go nie było, więc nie ma czego przenosić.

- Okładki, tła i logo, statyczne i animowane. Miejsce w kolejności: po SteamGridDB, przed IGDB i Libretro.
- Klucz gracza wpisywany w Ustawieniach → Źródła grafik, sprawdzany przed zapisem (`GET /me/access`), wysyłany wyłącznie do
  `iidb-api.iisu.network` w nagłówku. Z odpowiedzi nie czytamy ani nie zapisujemy danych konta.
- Automat bierze tylko pewne dopasowanie: ten sam tytuł, a przy kilku grach zgodny rok. W oknie wyboru działa wyszukiwanie i strony.
- Pliki pobieramy bez klucza i tylko z `assets.iisu.network`. Ten adres znamy z dokumentacji; bez prawdziwego klucza nie jest sprawdzony.
- Limit: `Retry-After` jak u innych dostawców. Autorstwo: nazwa serwisu w oknie wyboru i odnośnik w ustawieniach.
- Poza zakresem: ikony, banery, dźwięki, grafiki platform i kolekcje iiDB (kolekcje oceniane razem z 7-7c).

### Plan: 7-7b — widoki „Serie” i „Kolekcje” (krok 3, zaakceptowany 2026-12-24)

**Wygląd i obsługa:**
- „Serie” i „Kolekcje” to dwie pozycje obok platform: w panelu bocznym na komputerze i w karuzeli platform w TV. Pozycja bez zawartości
  jest ukryta.
- Wejście pokazuje kafle: serie najwyższego poziomu albo kolekcje. Seria otwiera serie pod sobą i własne gry, B albo Esc wraca o poziom.
  Nad listą widać, gdzie jesteś. Gry od najstarszej, wszystkie platformy razem.
- Seria z jedną grą w bibliotece jest pomijana, a poziom, w którym jest tylko jedna seria i żadnej gry, przechodzi od razu niżej.
- Liczą się gry widoczne w bibliotece: ukryte platformy, dema i filtry działają tak samo jak na listach platform.
- Kafel ma okładkę pierwszej gry z okładką, nazwę i liczbę gier, a bez okładki naszą grafikę serii (ComfyUI, bez napisów).
- Okno gry, „Więcej…”: „Kolekcje…” (lista z zaznaczaniem i pole nowej nazwy) oraz „Seria…” (przenieś do innej serii, wyjmij z serii,
  przywróć automatyczną). Poprawka gracza ma pierwszeństwo przed automatem.
- Wszystko działa padem. Nazwę nowej kolekcji wpisuje się z klawiatury, klawiatury ekranowej nie ma.

**Kolekcje na serwerze** (zasada ze starego EmuStart: ta sama nazwa na dwóch urządzeniach to jedna kolekcja, pusta znika):
- Zapis pojedynczego faktu „gra należy / nie należy do kolekcji X” z numerem zmiany, osobno dla konta. Dwa urządzenia zmieniające tę samą
  kolekcję nie kasują sobie zmian. Nowa tabela (migracja 27), `GET/PUT /me/collections`, kopia i kolejka wysyłki w bazie klienta.
- Zmiana działa bez połączenia i wysyła się przy najbliższej synchronizacji. Limity: 500 kolekcji i 100 000 wpisów na konto, nazwa do
  120 znaków.

- Wykonane 2026-12-24. Przy okazji: tło zastępcze w TV także wtedy, gdy pliku tła nie da się wczytać. LB/RB w menu z boku ekranu
  przeskakuje o 10 pozycji.
- Po przeglądzie bezpieczeństwa: rejestracja na inne konto usuwa z klienta kolekcje poprzedniego (inaczej trafiłyby na nowe); limit 500
  liczy tylko niepuste kolekcje, a klient mówi o jego przekroczeniu; synchronizacja kolekcji, serii i wyborów grafik kończy się najwyżej
  po 1000 stron.

**Nie obejmuje:** zmiany nazwy kolekcji, własnej grafiki i kolejności gier w kolekcji, przenoszenia całych serii pod inną serię,
importu kolekcji ze starego EmuStart. Klient i serwer trzeba podmienić razem.

### Plan: 7-7c, kroki 1 i 2 — serwer i rozpoznawanie serii (zlecone 2026-12-23)

Widoki „Serie” i „Kolekcje” oraz ręczne poprawki w oknie gry to krok 3, poza tym zakresem: po tych krokach serii jeszcze nie widać.

**Krok 1, format i serwer:**
- Jeden wpis = gra albo seria (`series:<nazwa>`). Ma listę serii nadrzędnych, a gra dodatkowo listę światów i marek. Najwyżej 8 nazw na
  listę i 800 bajtów na wpis. Serii najwyżej 20 000 na konto i tyle samo wspólnych.
- Tabela `game_series` powstaje od nowa (migracja 26). Żaden klient jeszcze do niej nie zapisywał, więc nic nie ginie.
- Zmienia się kontrakt `/me/series`: klient i serwer podmieniamy razem.

**Krok 2, klient:**
- IGDB: wszystkie serie gry z co najmniej dwiema grami; seria, która zawiera inną serię tej gry, staje się jej poziomem wyżej. Do tego związki
  `collection_relations`, najwyżej 5 poziomów. Tytuły: najpierw dokładne nazwy (także inne nazwy z IGDB) wielu gier
  w jednym zapytaniu, potem szukanie dla reszty, do 4 zapytań naraz. Zapytanie zbiorcze IGDB nie obsługuje szukania (sprawdzone na żywo).
- Wikidata, nowa usługa `query-next.wikidata.org`, bez klucza: świat i marka gry oraz ich poziomy wyżej; seria tylko wtedy, gdy nie ma jej IGDB.
  Łączenie wyłącznie po identyfikatorze gry w IGDB albo numerze Steam. Numerów GOG Wikidata nie ma, sprawdzone na żywo.
- „X universe” i „universe of X” to ta sama grupa co „X”. Firmy, listy i pojedyncze gry nie są poziomem
  (świat o nazwie wydawcy co najmniej 20 gier, np. „Ubisoft universe”, to firma).
- Paczki po 100 gier w osobnym wątku, pasek z postępem, wznawianie po przerwie, wynik na serwer. Grafiki pobierają się
  w tym samym czasie (serie całej biblioteki to ponad godzina), a pasek pokazuje obie prace.
- Błąd IGDB: paczka nie jest zapisywana i wraca za godzinę. Błąd samej Wikidaty: wynik IGDB zostaje, a gra wraca po dobie.
  „Brak serii” jest sprawdzany ponownie po 30 dniach.
- Dema WHDLoad są pomijane (tytuł dema bywa taki sam jak tytuł gry). Bez klucza IGDB rozpoznawane są tylko gry Steam.

**Poprawki po przeglądzie bezpieczeństwa (2026-12-23):**
- Wynik niepełny (bez klucza IGDB albo gdy Wikidata nie odpowiada) nie nadpisuje znanego, a „brak serii” z takiego wyniku nie jest
  zapisywany ani wysyłany. Gra tylko czeka na ponowienie.
- Seria może mieć najwyżej 32 poziomy i serie nad sobą łącznie. Dłuższy łańcuch, np. z serwera, jest ucinany i nie zawiesza programu.
- Pełny limit wspólnych serii na serwerze usuwa 100 najdawniej zapisanych, zamiast po cichu odrzucać nowe. Poprawki konta zostają.
- Nieudana paczka idzie na koniec kolejki, więc nie zatrzymuje pozostałych gier.
- Zamknięcie programu i zmiana klucza czekają na trwające zapytanie najwyżej ok. 30 s (było 60 s).
- Odpowiedź serwera bez postępu kończy pobieranie serii błędem zamiast pętlą.

### Plan: 7-7c — serie na kilku poziomach, dla wszystkich gier (zaakceptowany 2026-12-23)

Prośba użytkownika z 2026-12-23: automatyczne grupowanie na kilku poziomach. Jedna reguła dla wszystkich gier i platform; D&D jest tylko
przykładem. W kodzie nie ma nazw marek ani listy wyjątków, poziomy wynikają wyłącznie z danych.

- Źródła: IGDB (oficjalne API, klucz gracza) podaje serie i związki seria → seria nadrzędna (`collection_relations`). Wikidata (bez klucza,
  licencja CC0) podaje serię (P179), uniwersum (P1434), markę (P8345) i związki między nimi (P361), a gry mają tam identyfikatory IGDB,
  Steam i GOG.
- Zmierzone na całej bibliotece (37 454 pozycje, dopasowanie po samym tytule): Wikidata daje grupę dla 6733 gier, a dwa poziomy lub
  więcej dla 2327. Pokrycie IGDB nie jest jeszcze zmierzone. Reszta gier zostaje bez serii, nic nie jest zgadywane z tytułu.
- Poziomy: marka albo uniwersum → seria nadrzędna → seria → gry, tyle, ile znają źródła. Gra może być w kilku miejscach. Poziom z jedną
  pozycją jest pomijany. Pętle w danych są przerywane.
- Uniwersum bierzemy z samej gry, nie z jej serii, bo jedna seria bywa w kilku uniwersach.
- Ta sama gra na różnych platformach trafia do tej samej serii.
- Gracz może przenieść grę albo kolekcję, a automat nie zmienia jego poprawek.
- Zmiana schematu: seria dostaje opcjonalną serię nadrzędną (serwer, API i klient).
- Po badaniu źródeł z 2026-12-23 wybór zostaje: IGDB główne, Wikidata uzupełnia. RAWG, ScreenScraper i Giant Bomb odpadają.
- Powtórzone nazwy serii i marki tej samej gry są łączone w jedną pozycję.
- Gry z podserii IGDB zwykle ma już w serii nadrzędnej, a spin-offów przeważnie nie, więc spin-offy dołączamy przez związki serii.
- Wikidata: od razu nowa wersja usługi zapytań, bo obecna działa do czerwca 2027.
- Bez sum kontrolnych i bez Playmatch (uwaga użytkownika z 2026-12-23): ROM-y mają już nazwy No-Intro i Redump, więc suma dałaby tylko
  tę samą nazwę. Gry GOG łączymy po numerze produktu, ROM-y po nazwie z pliku, platformie i nazwach alternatywnych z IGDB.

### Plan: 7-9 — okładki z Libretro, bez klucza

Kolejność ustalona przez użytkownika 2026-12-23: brakujący dostawcy przed kolekcjami, najpierw Libretro, potem iiDB i TheGamesDB.

- Sprawdzone w EmustartNXT (`art_sources.py`): lista plików z `thumbnails.libretro.com` zapamiętana na 30 dni i dopasowanie po tytule bez
  dopisków. Ten adres jest dziś pusty (404), także dla pojedynczych plików. Oficjalny zbiór działa na GitHubie (`libretro-thumbnails`),
  z którego korzystał też PyLinksWeb: jedno zapytanie na platformę, potem pliki z `raw.githubusercontent.com`.
- Tylko `Named_Boxarts` jako okładka. Zrzut ekranu nigdy nie jest tłem. Libretro jest ostatni: po SteamGridDB i IGDB.
- Dopasowanie: ta sama platforma i ten sam tytuł. Z kilku wydań: World, USA, Europa, potem reszta; wersje próbne i kolejne płyty na końcu.
  Dopasowania „podobna nazwa” z EmustartNXT nie przenosimy: automat ma brać tylko pewne. Ręcznie można wyszukać inny tytuł.
- Zmierzone na bibliotece użytkownika: PS2 97 %, GBA 94 %, PS1 93 %, SNES 88 %, C64 87 %, Mega Drive 86 %, NES 71 %, arcade 66 %,
  Amiga WHDLoad 63 % gier ma okładkę.
- GitHub pozwala na 60 zapytań na godzinę bez konta. Po wyczerpaniu Libretro czeka do następnej rundy, a pozostali dostawcy pracują dalej.
- Działa bez żadnego klucza, także w oknie wyboru grafik.
- Okładka w kafelku jest widoczna w całości, w swoich proporcjach, bez przycinania do 3:4: pudełka bywają poziome i kwadratowe.
- Bez okładek: dema WHDLoad (tytuł dema bywa taki jak tytuł gry), Game Pocket Computer i platformy, których zbiór nie ma.
- Nie używamy gamesdatabase.org: regulamin zabrania dostępu programem bez pisemnej zgody, a serwis nie ma API (sprawdzone 2026-12-23).

### Plan: 6b-22 — pady ustawiane raz, dla wszystkich emulatorów (decyzja o kolejności graczy: 2026-12-23)

Pomysł użytkownika 2026-12-23: jak w Batocerze, pad konfiguruje się w EmuStart, a program wpisuje ustawienia do emulatorów przy starcie gry.

- Stan dziś: PCSX2, DuckStation i Dolphin dostają tylko pierwszego pada XInput, a PCSX2 ma wyłączone SDL (6b-21). Pad PS5 nie działa tam
  w grach. Home i skróty z Select są czytane tylko przez XInput.
- Sprawdzone w EmustartNXT (`pads.py`, `hidpad.py`, `sdlpads.py`, `ingame.py`): kolejność graczy i pady HID w emulatorach. Pad XInput był tam
  zapamiętany po numerze miejsca w Windows, a nie po modelu.
- O numerze gracza decyduje lista gracza, nigdy kolejność podłączenia ani numer nadany przez Windows. Gra pierwszy podłączony z listy.
  Nowy pad trafia na koniec listy. Kolejność jest ustalana przy starcie gry.
- Decyzja użytkownika 2026-12-23: żaden model nie ma pierwszeństwa. Z programu będą korzystać inni, z zupełnie innymi padami, więc kod
  i ustawienia domyślne nie zawierają nazw modeli; o miejscu na liście decyduje wyłącznie gracz.
- Przykłady do testów, nie reguły w kodzie: Xbox Series tylko XInput; PS5 tylko SDL; GameSir przez odbiornik tylko XInput. GameSir w innych trybach zgłasza się jako
  Switch Pro Controller albo pad PS4 i jest wtedy traktowany jak pad tego typu, osobna pozycja na liście.
- Każdy pad trafia do emulatora raz, właściwym źródłem (XInput albo SDL). Puste wpisy odbiornika są pomijane.
- Kroki: (1) pady SDL działają w grach razem z Home i skrótami; (2) ekran „Pady” z kolejnością graczy; (3) własne mapowanie przycisków
  i wyłącznik dla pojedynczej gry. Emulatory: RetroArch, PCSX2, DuckStation, Dolphin; pozostałe później.
- Ustalenia do kroku 1 (2026-12-24, sprawdzone w plikach zainstalowanych emulatorów i w EmustartNXT):
  - PCSX2 i DuckStation nazywają pady SDL `SDL-n`; przyciski w PCSX2 to `FaceSouth` itd., w DuckStation `A` itd.
  - Emulator dostaje przy starcie listę dozwolonych padów SDL (`SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT`, VID/PID pada gracza),
    więc nie widzi atrap odbiornika. Do potwierdzenia na prawdziwym padzie: że numer jest wtedy zawsze `SDL-0`.
  - Przepinane są tylko przypisania wpisane przez EmuStart. Sterowanie ustawione przez gracza w emulatorze zostaje.
  - Home i Select czytane także z pada SDL, tylko w trakcie gry.
- Krok 2, ekran „Pady” (2026-12-24). W Ustawieniach dział „Pady”: lista padów, które były podłączone, w kolejności graczy, z dopiskiem
  „Gracz 1” albo „niepodłączony”. A ustawia pada na początku, lewo i prawo przesuwają go o jedno miejsce. Zapis tylko na tym komputerze.
  - Pad jest rozpoznawany po rodzaju (XInput albo SDL), modelu i numerze seryjnym, jeśli go podaje. Dwóch jednakowych padów bez numeru
    nie da się odróżnić; dostają „#1” i „#2” według miejsca w Windows.
  - (2a) Gracze z listy: PCSX2 i DuckStation 1–2, Dolphin 1–4. Pad gracza, który odszedł, jest w emulatorze odpinany, żeby jeden pad nie
    sterował dwoma graczami. Sterowanie gracza 1 ustawione własnoręcznie w emulatorze = EmuStart nie rusza tam żadnego pada.
  - (2b) RetroArch: numer portu na czas gry, liczony jak w EmustartNXT z listy DirectInput (`ra_ports`).
  - Ograniczenie: dwa pady SDL różnych modeli w jednej grze. Ich numerów w emulatorze nie znamy przed startem, więc gra ten, który jest
    wyżej na liście. Pady XInput i drugi pad SDL tego samego modelu działają razem z nim.
- Test: wszystkie kolejności podłączania trzech padów dają tego samego gracza 1, dla każdej kolejności na liście, także z padem nieznanego modelu.
- Nie obejmuje: gier z GOG i Steam (same czytają pada) ani zmiany kolejności w trakcie gry.

### Plan: 7-7k — własne grafiki dla GOG i „Wszystkie”

Zgłoszenie użytkownika 2026-12-23: GOG nie ma grafiki, a brakujące grafiki miały powstać w ComfyUI. Plan logo platform zostawił tę lukę
(„GOG i »Wszystkie« bez logo: nazwa”). Zakres zawężony przez użytkownika: tylko GOG, „Wszystkie” i ewentualnie serie.

- Sprawdzone w EmustartNXT: GOG też nie miał pliku logo.
- GOG i „Wszystkie” dostają ilustracje z ComfyUI w kolorach marki, bez tła, tak jak pozostałe logo w karuzeli. Nazwa jest pod spodem,
  więc na ilustracji nie ma napisów ani znaku GOG (zasada z `docs/brand-guidelines.md`: model nie rysuje logo).
- Ilustracja dla serii powstaje teraz, a trafi do programu razem z widokiem serii (7-7b).
- Pliki leżą w programie, więc działają bez internetu. Własne logo gracza z `data/logos` nadal wygrywa.
- Prompty i ziarna zapisane w `docs/brand-guidelines.md`.
- Nie obejmuje: okładek gier (są w trakcie pobierania), logo Pico i Game Pocket Computer ani zmian w istniejących logo.

### Plan: 7-7j — hero widoczne w całości

Zgłoszenie użytkownika 2026-12-23: hero jest kadrowane, a nikt o to nie prosił.

- Przyczyna: 5c-19 i 7-7g rozciągały hero na cały ekran z obcięciem boków (`PreserveAspectCrop`) i nie zapisały tego jako decyzji. Tła
  mają zwykle 2000×512–523, więc na ekranie 16:9 znikała ponad połowa obrazu.
- Sprawdzone w EmustartNXT (`tv.css`, wstęga okładek): hero w górnej połowie ekranu na całą szerokość, „żeby prawie nic nie uciąć”.
- Biblioteka TV i karta gry: hero na całą szerokość ekranu, od góry, w swoich proporcjach, bez obcinania; dół obrazu przechodzi w kolor
  tła. Obraz wyższy niż ekran jest pomniejszany w całości.
- Przyciemnienie dopasowane do nowego położenia obrazu, żeby tekst i okładki były czytelne.
- Bez zmian: nasza grafika zastępcza (salon gier), okładki, logo, okno wyboru grafik, pobieranie i wielkość plików.

### Plan: 6b-21b — Home otwiera menu gry

Prośba użytkownika 2026-12-23: menu w grze ma być pod przyciskiem Home (logo Xbox).

- Sprawdzone w EmustartNXT: kod otwierał menu przez Select + A; użytkownik używał Home, a Select + A miało
  sens tylko dla padów SDL z niedziałającym Home. Home zastępuje Select + A we wszystkich emulatorach; pozostałe skróty bez zmian.
- Home otwiera i zamyka menu emulatora albo menu EmuStart. W RetroArchu otwiera jego menu poleceniem przyjmowanym tylko z tego
  komputera (EmustartNXT używał tego samego kanału, ale na wszystkich adresach).
- Nie obejmuje: gier GOG (nie mają menu EmuStart) ani padów PS i Switch przez HID.

### Plan: 6b-21 — pad i skróty w emulatorach, wybór emulatora, program do sprawdzania pada

Zgłoszenia użytkownika 2026-12-23: z emulatora PlayStation nie da się wyjść, skróty nie działają albo są inne niż w starym EmuStart, brak
wyboru emulatora, PCSX2 widzi kilka padów przy jednym.

- Przyczyna: klient sam tworzy plik ustawień PCSX2 i DuckStation, więc emulator nie wpisuje swoich domyślnych przycisków ani skrótów.
  Dodatkowe pady to atrapy tworzone przez odbiornik USB; widać je przez SDL, a przez XInput jest jeden pad.
- Sprawdzone w EmustartNXT (`hotkey.py`, `ingame.py`, `xinput.py`, `winutil.py`): przytrzymany Select + A menu, Y zapis w kolejnym slocie,
  X zapis w bieżącym, góra/dół wybór slotu (potem przez 3 s A wczytuje, Y zapisuje, B anuluje), RB przyspieszenie, R3 zrzut, L3 nagrywanie.
  RetroArch robi to sam. Emulator z własnym menu pauzy dostaje je, pozostałe menu EmuStart z wyjściem z gry.
- PCSX2, DuckStation, Dolphin: brakujące przypisania pada (XInput) i skrótów są dopisywane przed grą; własne przypisania gracza zostają.
- Klawisze trafiają do emulatora tylko wtedy, gdy jego okno jest aktywne. Wyjście: zamknięcie okna, po 15 s zakończenie procesu.
- Karta gry → Więcej: „Emulator tej gry” i „Emulator całego systemu” (serwer ma to od 6b).
- `es-padtest.exe` obok klienta: lista padów z XInput i SDL, przyciski i gałki na żywo, ostrzeżenia po polsku, raport do pliku.
- Różnice wobec EmustartNXT: skróty i menu tylko dla padów XInput (pady PS i Switch przez HID jeszcze nie), bez „Quicksave i wyjdź”
  (przyjdzie ze slotami zapisów), PPSSPP bez dopisywania skrótów, dopóki nie ma własnego `controls.ini`.
- Przy okazji: skan ROM-ów po zmianie reguł (i opisy nowych gier) czekał do następnego dnia, bo w kolejce był już jutrzejszy skan. Teraz
  ten wpis rusza od razu; reguły skanu rev 3, żeby serwery nadrobiły pominięty skan.
- Nie obejmuje: kolejności padów dla kilku graczy ani przypisań pilota Wii.

### Plan: 6b-20 — ukrywanie dem, bet i hacków, filtry i sortowanie

Prośba użytkownika 2026-12-23.

- Sprawdzone w EmustartNXT (`library.py` `HIDE_GROUPS`, `visible_counts`): grupy beta, demo, pirackie z hackami, bez licencji i programy,
  rozpoznawane po nawiasach w nazwie; liczniki systemów liczone po ukryciu. Klony z automatów są już wersjami jednej gry, więc osobny
  przełącznik nie jest potrzebny.
- Serwer: po skanie gra dostaje oznaczenie tylko wtedy, gdy mają je wszystkie jej wersje. Lista gier niesie też gatunki i liczbę graczy
  (z bazy LaunchBox); migracja 0025, reguły skanu rev 2, ponowny import LaunchBox z już pobranej paczki.
- Klient: Ustawienia → Biblioteka → „Ukryte rodzaje gier”. Domyślnie ukryte: dema, bety, programy, wersje pirackie z hackami i uszkodzone
  kopie; prototypy i gry bez licencji zostają. Osobny system „Amiga WHDLoad — dema” nie jest ukrywany.
- Panel „Filtry” (przycisk na pulpicie, X na padzie): gatunek, dekada, liczba graczy, sortowanie, „Pokazuj”. Przy wartościach jest liczba gier.
- Przy okazji (zgłoszenie 2026-12-23): wybór grafiki nie zamyka okna grafik. Wybrana jest oznaczona i od razu można zmienić tło i logo.
- Serwer i klient trzeba podmienić razem: stary klient odrzuca nowe oznaczenia.
- Nie obejmuje: ukrywania pojedynczych gier ani zapamiętywania filtrów po zamknięciu programu.

### Plan: 7-11 — opisy gier z ROM-ów z bazy LaunchBox

Zgłoszenie użytkownika 2026-12-23: gry z ROM-ów nie mają opisów.

- Sprawdzone w EmustartNXT (`launchbox.py`, `metadata.py`): publiczna paczka `Metadata.zip` bez klucza, odświeżana co 7 dni, dopasowanie po
  platformie i tytule bez oznaczeń, przedimka i interpunkcji oraz po nazwach alternatywnych.
- Serwer pobiera paczkę po kawałku (ok. 110 MB, wznawialne, z postępem) i zapisuje opis, studio, wydawcę, gatunki, datę i rok. Rusza samo po
  skanie folderów ROM-ów i raz na dobę; bez nowej paczki i nowych gier kończy od razu. Zapisuje tylko zmiany.
- Kolejność źródeł opisu: własny, GOG, Steam, LaunchBox, IGDB, plik lokalny (ADR 0020). Pod opisem jest podane źródło.
- Różnice względem starej wersji: tylko dokładne dopasowanie, bez zgadywania po podobieństwie nazw; niepewna gra zostaje bez opisu. Bez grafik.
- Poprawione nazwy platform Sufami Turbo i SuperGrafx, przez które ich gry nigdy by się nie dopasowały.
- Klient sprzed tej zmiany nie otworzy karty gry z takim opisem: serwer i klient trzeba podmienić razem.
- Nie obejmuje: tłumaczenia opisów, liczby graczy (przyjdzie z filtrami) ani dem Amigi (nie ma ich w tej bazie).

### Plan: 6b-19 — wybór wersji gry z ROM-u i samodzielny skan folderów

Zgłoszenie użytkownika 2026-12-23: nie ma gdzie wybrać wersji ROM-u ani gier i dem Amigi jako WHDLoad, choć EmustartNXT to miał.

- Sprawdzone w EmustartNXT (`catalog.variants`, `translations.py`, `set_variant`, `web/options.js`): opcja „Wersja” w menu gry, wybór zapisany
  w profilu gracza, „oryginał” cofa wybór. Serwer umiał to od 6b-10, brakowało ekranu w kliencie.
- „Więcej…” → „Wersja gry”: wszystkie wersje z regionem, językami i oznaczeniami; pierwsza pozycja oddaje wybór serwerowi. Wybór jest na
  koncie, więc działa na każdym urządzeniu. Wybrana wersja jest też pod okładką.
- Różnica: wersje z oznaczeniami (beta, demo itd.) są na końcu listy, nie znikają; zainstalowana inna wersja zostaje na dysku.
- WHDLoad: foldery były przeskanowane przed poprawką rozpoznawania i nic nie uruchomiło skanu ponownie. Serwer skanuje foldery ROM-ów raz na
  dobę (ADR 0016 przewidywał to od początku) i od razu po starcie, gdy zmieniły się reguły rozpoznawania.
- Nie obejmuje: osobnego odstępu skanu dla każdego folderu ani wyboru emulatora dla gry (następne kroki).

### Plan: 7-7i — animowane grafiki ruszają się na liście wyboru

- Zgłoszenie użytkownika 2026-12-23: przy filtrze „Animowane” okładki stały, bo ruszał się tylko zaznaczony kafelek.
- Ruszają się wszystkie widoczne kafelki; w trakcie przewijania i poza ekranem stoją.
- Animacja, do której serwis podaje nieruchomą miniaturę, jest pobierana w całości.
- Animowane tła o 600 klatkach się otwierają: łączny limit pikseli 2048 Mpx zamiast 512 (czas i pamięć procesu bez zmian).
- Lista z miniaturami zostaje do wyjścia z wyboru grafik: powrót do okładek, teł, logo albo serwisu nie wczytuje od nowa.
- Kafelek dostaje mniejszą animację (720 px), do trzech przygotowywanych naraz; powiększenie zaczyna od niej.
- Tryb TV: po powrocie z karty gry od razu widać tło i logo tej gry, a nie na chwilę pierwszej z listy.
- Nie obejmuje: animacji w bibliotece i na karcie gry (7-12).

### Plan: 7-7h — dekoder obrazów startuje pewnie w kilku procesach naraz

- Przyczyna niestabilnego testu w CI (#208, #210): kilka procesów naraz zakładało ten sam profil AppContainer.
- Profil i uprawnienia pliku przygotowuje jeden proces naraz, a istniejący profil nie jest zakładany ponownie.
- Nie obejmuje: zmian w samej izolacji dekodera.

### Plan: 7-7g — nowy układ ustawień i karty gry

Decyzja użytkownika 2026-12-23 po obejrzeniu projektu: opcje nie mieszczą się na ekranie TV, litery i przyciski są za duże.

- Ustawienia: działy po lewej, opcje po prawej, wyjaśnienie obok; LB/RB przełącza dział. Lista się przewija.
- Karta gry: jedna główna akcja i „Więcej…” (na padzie X) z resztą czynności. Tłem jest hero gry, a bez hero rozmyty salon gier.
- Tryb TV: tekst 24 px zamiast 28 px, cichsze podpowiedzi pada. Bungee tylko w tytułach i na głównej akcji (brandbook §3).
- To samo tło na platformach, w ustawieniach i przy grach bez własnego tła.
- Nie obejmuje: przełączników ukrywania dem, bet itd. (następny krok, wymaga zmiany serwera) i kolekcji.

### Plan: 7-7f — każde zadanie ma pasek postępu

Zgłoszenie użytkownika ze zrzutem: „Sprawdzanie plików gry…” bez paska i liczb. Przyczyna: instalator liczył sumy plików już obecnych na
dysku bez zgłaszania postępu i bez sprawdzania ANULUJ; tak samo NAPRAW i wznowienie instalacji.

- Sprawdzanie plików pokazuje bajty i czas do końca, a ANULUJ i wstrzymanie działają także w środku dużego pliku.
- Anulowanie przyłączania gry nigdy nie usuwa plików, które były w folderze wcześniej.
- Etapy, których czasu nie da się policzyć (konfiguracja gry, biblioteki, rozpakowanie), mają przesuwający się pasek.
- Góra/dół na padzie i klawiaturze idzie do przycisku widocznego wyżej albo niżej (ustawienia, karta gry, źródła i wybór grafik),
  a nie do następnego w kolejności.
- Zatwierdzona ikona (`emustart-app-icon.svg`) w plikach programów, oknach i na pasku zadań.
- Nie obejmuje: procentu dla rozpakowywania archiwów i odinstalowania.

### Plan: 7-7e — postęp zadań widoczny w trybie TV

Zgłoszenie użytkownika ze zrzutem: pasek z pulpitu („Szukanie brakujących grafik: 370 z 33761”) nie miał odpowiednika w TV.

- Biblioteka, wybór platformy i ustawienia w TV: w prawym górnym rogu nazwa zadania, postęp i czas do końca; wynik albo błąd przez 15 s.
- Szczegóły gry w TV pokazują też zadania w tle.
- Ten sam element `JobBar` co na pulpicie. Nie obejmuje: listy kilku zadań naraz.

### Plan: 7-7d — wybór grafiki jednym naciśnięciem

Zgłoszenie użytkownika: ponowne pokazywanie grafiki na pełnym ekranie to zbędny krok.

- A, Enter albo kliknięcie grafiki od razu ją wybiera i zamyka okno; okno otwiera się z zaznaczoną pierwszą grafiką.
- Pełny ekran z powiększaniem tylko na życzenie: Y, F3 albo prawy przycisk myszy.
- Klient i panel bez dodatkowego czarnego okna konsoli (zamknięcie go zamykało program). Serwer zostaje programem konsolowym.
- Nie obejmuje: zmiany sposobu zapisu wyboru.

### Plan: 7-7c — BIOS-y nie są grami

Zgłoszenie użytkownika. Sprawdzone: stary EmuStart zawsze ukrywał BIOS-y automatów (przeniesione w 6b-10c), a BIOS-y konsol przełącznikiem
„programy”; nowa wersja stosowała te grupy tylko przy wyborze wariantu, nie na liście gier.

- Pliki z `[BIOS]` albo `(BIOS)` w nazwie nie trafiają do biblioteki; dotychczasowe wpisy znikają przy najbliższym skanie ROM-ów.
- Pliki zostają na dysku, a BIOS-y dla emulatorów nadal pochodzą z osobnego folderu.
- Nie obejmuje: przełączników dla dem, bet, prototypów, programów i pirackich kopii (czeka na decyzję o ustawieniach domyślnych).

### Plan: 7-7b — mniejsze przyciski i więcej miejsca na grafiki

Zgłoszenie użytkownika ze zrzutem: przyciski i lista tytułów zajmowały ponad pół okna grafik.

- `ActionButton` i `FormField` są niższe i węższe w całym kliencie i panelu; tekst przycisku w TV ma ok. 24 px przy 1080p.
- Okno grafik: na górze szukanie działające w trakcie pisania i filtr nieruchome / animowane; podobne tytuły dopiero po wpisaniu tekstu; WRÓĆ w nagłówku (w TV sam przycisk B).
- Okno grafik w TV bez paska przycisków: LB/RB rodzaj grafiki, LT/RT wielkość (spusty są nowe w obsłudze pada), X opcje.
- Źródła grafik: przycisk OTWÓRZ W PRZEGLĄDARCE (strona z kluczem, dla IGDB konsola Twitcha) także w TV.
- Nie obejmuje: zmiany kolorów poza oknem grafik.

### Plan: 7-7a — grafiki od razu po kliknięciu, platformy w kolorach i w karuzeli

Zgłoszenie użytkownika. Sprawdzone: PyLinksWeb skraca tytuł bez trafień i zawsze pokazuje grafiki najlepszego wyniku; EmuStart czekał
na wybór z listy. Logo platform były z zestawu jednobarwnego, stara wersja używała kolorowego Carbon.

- „GRAFIKI…” od razu wczytuje grafiki najbliższego tytułu; pod spodem lista innych gier do poprawienia. Pobieranie w tle nadal tylko przy pewnym dopasowaniu.
- Logo platform w kolorach, bez kart, na ciemnym tle: zestaw Carbon z rozjaśnionymi czarnymi napisami, brakujące z Canvas w kolorze marki.
- Własne logo gracza: `data/logos/<id platformy>.png` albo `.svg`, także `gog.png` i `steam.png`.
- Po przeglądzie bezpieczeństwa: SVG rysowany tylko, gdy to logo z listy programu; jedno wadliwe logo nie wstrzymuje pozostałych; limit długości nazw serii.
- Wybór platformy w TV to karuzela z odbiciami, z tego samego mechanizmu co gry.
- Nie obejmuje: widoku pulpitu, wyboru innego logo platformy.

### Plan: 7-7 — IGDB, serie i kolekcje

Decyzja użytkownika 2026-12-23. Baza LaunchBox nie zawiera serii (sprawdzone wszystkie pola `Metadata.xml`, 194 225 gier), więc serie
pochodzą z IGDB, jak w PyLinksWeb (`services/series.py`) i EmustartNXT (`igdbseries.py`).

Przeniesione z EmustartNXT w całości:
- **Seria = najwęższa kolekcja IGDB z co najmniej dwiema grami, franczyza = tylko grupa nad serią.** Zgłoszenie z 2026-11-16: franczyza
  jako seria łączyła niezależne gry („Dungeons & Dragons”).
- Gry GOG i Steam rozpoznawane po numerze w sklepie; po tytule tylko pozostałe, z platformą, nazwami alternatywnymi, bez modów i forków.
- Edycja bierze serię gry bazowej, remake i port są układane według daty oryginału. „Nie znaleziono” jest sprawdzane ponownie po 30 dniach.
- Błąd sieci albo limit nigdy nie zapisuje się jako „brak serii”.

Inaczej niż w EmustartNXT:
- Pyta klient swoim kluczem (klucze są tylko u klienta). Wynik trafia na serwer, więc inne urządzenia, też Deck, mają serie bez klucza.
- Token Twitcha tylko w pamięci, sekret tylko w treści zapytania do `id.twitch.tv`. Limit 4 zapytań na sekundę wspólny dla serii i grafik.

Kroki:
1. **7-7:** klucz IGDB (identyfikator i sekret) w źródłach grafik; IGDB jako dostawca okładek i teł, za SteamGridDB; rozpoznawanie serii w tle
   z postępem; zapis na serwerze: wynik wspólny i ręczna poprawka konta, która wygrywa.
2. **7-7b:** kolekcje konta (nazwa, gry z różnych platform), synchronizowane między urządzeniami. „Serie” i „Kolekcje” obok platform na
   pulpicie i w TV, obsługa padem; w oknie gry „KOLEKCJE…” i poprawa serii. Kafelki z grafiką z ComfyUI w stylu programu.

Nie obejmuje: zgadywania serii z tytułu, wspólnych kolekcji kilku kont, kolejności fabularnej.

### Plan: 7-6 — logo ze SteamGridDB dla GOG i przeglądarka grafik

Sprawdzone w PyLinksWeb (`web/app.js`, `services/art.py`): „pokaż więcej” dopisuje kolejną stronę bez powtórek, suwak zmienia wielkość
miniatur, podpowiedzi tytułów pomagają, gdy automat nie trafił. Klik od razu wybiera grafikę: nie ma dużego podglądu, a zapisana animacja
jest pokazywana jako pierwsza klatka.

- Logo: gra GOG dostaje logo ze SteamGridDB, gdy gracz ma klucz. Logo sklepu zostaje, gdy dostawca go nie ma. Okładka i tło bez zmian.
- Ekran „GRAFIKI…” w oknie gry (pulpit i pad): okładka, tło, logo; statyczne albo animowane; siatka, która sama dociąga kolejne strony, i zmiana wielkości
  miniatur; własny tytuł do wyszukania i wybór gry z wyników.
- Podgląd na cały ekran z powiększeniem. **Animacje odtwarzają się w podglądzie.** Wybór zapisuje się dopiero przyciskiem.
- Wybrana animacja jest zapamiętana, ale w bibliotece zagra dopiero po 7-12. „PRZYWRÓĆ DOMYŚLNĄ” usuwa wybór gracza. Każde otwarcie pyta dostawcę na nowo, więc nowe grafiki są widoczne.
- Wszystkie pliki, także miniatury, przechodzą przez `es-imgdec`. Podgląd trzyma pliki w `data/images/podglad`, czyszczonym przy starcie.
- Po przeglądzie bezpieczeństwa: ta sama animacja nie jest pobierana dwa razy naraz, nieaktualne zadania są pomijane, przyczyny błędów trafiają
  do `grafiki.log`, katalog podglądu ma limit 512 MB, a `es-extract` nie dziedziczy potoków innych procesów.
- Nie obejmuje: innych dostawców (IGDB to krok 7-7, iiDB 7-8), grafik platform, animacji w samej bibliotece i karuzeli (7-12).

### Plan: 7-5 — brakujące grafiki ze SteamGridDB

Z EmustartNXT (`art_sources.py`) przeniesione: wyszukiwanie po tytule, wymiary okładek, usuwanie tagów i przestawianie przedimków. Nie
przeniesione: próg podobieństwa 0,8, bo mylił części serii. Tytuł musi być ten sam po ujednoliceniu, a rok (gdy znany) zgodny do 2 lat;
kilka gier o tym samym tytule bez roku = brak wyboru. Gry Steam są rozpoznawane po numerze.

- Klient po zapisaniu klucza szuka brakujących okładek, teł i logo, po jednym zapytaniu, po grafikach sklepu i emulatorach. Grafika
  sklepu zostaje. Postęp jest na pasku zadań, praca wznawia się po przerwaniu, limit dostawcy jest przestrzegany.
- Wybór trafia na serwer, więc drugi komputer pobiera te same pliki bez klucza i bez szukania. Plik przechodzi przez `es-imgdec`.
- Brak wyniku jest pamiętany 30 dni, nieudane pobranie dzień. Migracja 3 bazy klienta.
- Po przeglądzie bezpieczeństwa: usunięcie klucza od razu kończy pracę z nim, awaria serwisu nie blokuje plików na dobę, cała odpowiedź
  ma limit czasu, a błędy są w `data/logs/grafiki.log`.
- Nie obejmuje: animacji i ręcznego wyboru w oknie gry (7-11), kolejnych dostawców (7-6…7-9), szukania według platformy (SteamGridDB jej
  nie podaje, więc gra o identycznym tytule z innej platformy może dostać jej grafikę).

### Plan: 7-4 — klucze API na komputerze gracza

EmustartNXT trzymał klucze w `config.json` na serwerze jako zwykły tekst; to nie jest przenoszone.

- Ustawienia → „Źródła grafik…”: klucz jest najpierw sprawdzany u dostawcy, a potem zapisywany w `data/keys.bin` (DPAPI). Odrzucony
  klucz nie zastępuje działającego. Serwer kluczy nie dostaje. Na początek SteamGridDB, następni dostawcy razem ze swoim krokiem.
- Sejf serwera i zapis atomowy przeniesione do `libs/storage`, wspólne z klientem. Plik kluczy przeniesiony z innego komputera jest
  odkładany jako `keys.bin.old1` (kolejne: 2, 3…), bo nie da się go odczytać. „Usuń klucz” kasuje też odłożone pliki.
- Po przeglądzie bezpieczeństwa 7-2…7-4: serwer przyjmuje wybór grafiki tylko dla platformy ze swojej listy, klatka APNG poza płótnem
  odpada przed dekodowaniem, a wynik dekodera ponad 128 MB od razu kończy proces zamiast czekać na limit czasu.

### Plan: 7-3 — serwer pamięta wybór grafik

EmustartNXT trzymał pobrane pliki i klucze na serwerze; decyzja z 2026-12-23 to zmienia, więc przenoszona jest tylko zasada „ręczny wybór
nie jest nadpisywany”.

- `GET/PUT /me/art-choices`: gra albo platforma, rodzaj (`cover`, `hero`, `logo`), statyczna/animowana, dostawca i `ref`. Wybór
  automatyczny jest wspólny, ręczny należy do konta. Klient pobiera tylko zmiany od ostatniego numeru.
- Usunięte z kontraktu, nigdy niewdrożone: `/me/secrets`, `/me/games/{id}/media/search`, `/me/games/{id}/media/{kind}`,
  `/me/media-choices`. Migracja 0022 usuwa pustą tabelę `user_secrets`.
- Klient zacznie z tego korzystać w 7-5.

### Plan: 7-2 — animowane grafiki w `es-imgdec`, ten sam dekoder u klienta

Sprawdzone: EmustartNXT zapisywał pliki od dostawców bez ponownego kodowania, więc nie ma czego przenieść; układ biblioteki i procesu
jest jak w `libs/archive`.

- `libs/imgdec`: `ImageDecoder` i `es-imgdec` przeniesione z serwera, wspólne; `es-imgdec.exe` trafia też do paczki klienta.
- `--animated`: WebP, GIF i APNG → animowany WebP z czasami klatek, pętlą, proporcjami i przezroczystością. Klatki do 10 ms trwają 100 ms.
- Animacja i obraz statyczny się nie zastępują (`unsupported`, `static`). GIF z jedną klatką to zwykły obraz.
- Limity animacji: 64 MB wejścia, płótno 16 Mpx, 1000 klatek, 512 Mpx łącznie, godzina odtwarzania.
- Nowa zależność: `giflib`. APNG bez łatanej libpng: każda klatka jest składana do zwykłego PNG.

### Plan: 7-1 — zintegrowane grafiki i metadane: decyzja i kroki

Zlecenie użytkownika 2026-12-23 (klucze API tylko u klienta, serwer pamięta najwyżej wybór). Sprawdzone: ADR 0020 i kod (`MediaStore`,
`MediaSync`, `es-imgdec` bez animacji; `/me/secrets` i `launchbox_sync` istnieją tylko w kontrakcie), warunki siedmiu dostawców oraz EmustartNXT
(`art_sources.py`, `launchbox.py`: normalizacja tytułów, próg podobieństwa 0,8, numery części, rezerwa puli TheGamesDB, spis plików Libretro).

- Rewizja ADR 0020, kroki 7-0…7-13 w `docs/plan/ETAPY.md`, architektura i model zagrożeń. Bez zmian w kodzie.
- Każdy krok ma własny plan i PR.

### Plan: 7-0 — wybór platformy w trybie TV z logami platform

Zgłoszenie użytkownika 2026-12-23: z listy gier nie da się wyjść poziom wyżej. Stare wersje (przeczytane): EmustartNXT `logos.py`
pobiera logo z motywów ES-DE, a platforma bez własnego logo dostaje logo nadrzędnej (WHDLoad → Amiga, MSU-1 → SNES).

- Nowy ekran TV „Platformy”: siatka widocznych systemów z logo, nazwą i liczbą gier. B w liście gier otwiera platformy, A pokazuje gry
  wybranej, B na platformach pyta o wyjście. LB/RB działa jak dotąd.
- Logo pobiera klient z jednej ustalonej wersji zestawu Canvas (raw.githubusercontent.com) i sprawdza z SHA-256 zapisanym w programie.
  Pliki nie leżą w repozytorium: LICENSE zestawu mówi CC0, README CC BY-NC-SA. Bez internetu widać nazwy.
- Pico, Game Pocket Computer, GOG i „Wszystkie” bez logo: nazwa.
- Poza zakresem: wybór innego logo platformy przez użytkownika (dalsza część etapu 7); widok pulpitu.

### Plan: folder jednego systemu dodany jako biblioteka ROM-ów (2026-12-23)

Zgłoszenie: `…\WHDLoad\Games` i `…\WHDLoad\Demos` dodane w panelu mają policzone pliki, ale 0 gier. Skan (jak w EmustartNXT,
`scanner.py`) rozpoznawał systemy tylko po podfolderach dodanego folderu.

- Gdy żaden podfolder nie jest systemem, sprawdzana jest nazwa samego folderu, a potem „nadrzędny + folder”. Dotyczy każdego systemu.
- Bez zmian: foldery z podfolderami systemów, klucze gier i wersji.
### Plan: 6b-18 — gry już obecne na dysku, filtr zainstalowanych, foldery docelowe

Zgłoszenie użytkownika 2026-12-23. Stare wersje (przeczytane): EmustartNXT trzyma bezwzględny `install_dir` każdej gry, folder gier
z ustawień; gier obecnych na dysku nie rozpoznaje.

- Gry na dysku: foldery z `goggame-<pid>.info` bez wpisu w bazie klienta są widoczne jako znalezione. PRZYŁĄCZ sprawdza pliki
  z manifestem serwera i pobiera tylko brakujące albo inne. DLC i język odczytane z plików gry.
- Instalacja do istniejącego folderu nie pobiera plików o zgodnej treści. Anulowanie nie usuwa plików, które były tam wcześniej
  (dotąd usuwało cały plan).
- Aktualność: `buildId` z plików gry porównany z wersją na serwerze jeszcze przed przyłączeniem; po nim zwykłe sprawdzanie aktualizacji.
- Filtr listy: wszystkie / zainstalowane / niezainstalowane (pulpit i TV), razem z wyborem systemu.
- Ustawienia: które systemy są widoczne w bibliotece (nowe systemy widoczne domyślnie). TV bez górnego paska nazw systemów.
- TV na całym ekranie (F11 przełącza w obu widokach); wyjście z programu: B w bibliotece TV i przycisk w Ustawieniach.
- TV: przytrzymany kierunek (krzyżak i drążek) przewija coraz szybciej, do ok. 30 gier na sekundę; tło i logo po 350 ms bez ruchu
  (ustalenie z Lumena). Animowane plakaty (Etap 7) ruszą tak samo dopiero po zatrzymaniu.
- Ustawienia: folder gier GOG i folder ROM-ów (podkatalogi platform tworzy klient), także na innym dysku. Zmiana dotyczy nowych
  instalacji; zainstalowane zostają na miejscu. Zmienia ADR 0014 („jeden katalog”).
- Poza zakresem: przenoszenie zainstalowanych gier między folderami; gry bez `goggame-*.info`; ROM-y już obecne na dysku.

### Plan: 6b-17 — kopie zapasowe bazy serwera

Zgoda użytkownika 2026-12-23. EmustartNXT (`acctbackup.py`, przeczytany): codzienny ZIP danych konta, 14 ostatnich, kopia przed
odtworzeniem. Tutaj cała baza, bo konta, biblioteka i stan pobrań są w jednym pliku.

- Kopia raz na dobę, na żądanie z panelu i przed każdą zmianą układu bazy. Serwer nie jest zatrzymywany (`VACUUM INTO`).
- ZIP `emustart-RRRRMMDD-GGMMSSZ.zip` (czas UTC): `server.sqlite` i `es-server.json`. Baza sprawdzona (`quick_check`), archiwum odczytane
  ponownie. Dopiero potem kasowana jest najstarsza; zostaje 7.
- Folder wybierany w panelu (np. folder synchronizowany z chmurą). Niedostępny: kopia czeka w `<server_data>\backup` i trafia tam później.
- Nieudana kopia przed zmianą układu bazy zatrzymuje start z komunikatem.
- Panel: sekcja „Kopie” z ostatnią kopią, błędem i przyciskiem.
- Poza zakresem: sekrety i klucz TLS (szyfrowane dla tego komputera), gry, emulatory, grafiki; odtwarzanie z panelu (opis ręczny
  w ARCHITECTURE); zapisy gier dojdą z ich synchronizacją.

### Plan: zamykanie serwera przy otwartych połączeniach publicznych

Test TLS zawisał co kilkanaście przebiegów. Przyczyna (stos zawieszonego procesu): `TlsServer::Impl` niszczył licznik strefy publicznej
przed pętlą zdarzeń, a ramki otwartych połączeń, niszczone razem z pętlą, oddawały w nim jeszcze miejsce. Serwer mógł się nie zamknąć,
gdy ktoś był połączony przez port publiczny.

- Pętla zdarzeń stoi za wszystkim, z czego korzystają połączenia. Test: zamknięcie serwera przy otwartych połączeniach.

### Plan: grafiki powyżej limitu serwera (2026-12-23)

Zgłoszenie użytkownika: po połączeniu na nowo 211 gier GOG bez okładki. Serwer wydaje urządzeniu 600 grafik na minutę
(`openapi.yaml`), a klient brał odmowę 429 za brak grafiki i kończył bez komunikatu po ok. 1200 z 1986.

- Klient: 429 przerywa porcję; pobrane grafiki są widoczne od razu, po 5 s klient wraca do odrzuconej pozycji.
- Bez zmian: limit serwera, API, pomijanie grafik, których serwer naprawdę nie ma.

### Plan: połączenie klienta z serwerem od nowa (2026-12-23)

Zgłoszenie użytkownika: „Klucz serwera nie zgadza się z kodem rejestracji” i brak miejsca na nowy link. Klient pamięta poprzedni
serwer, a ekran rejestracji otwierał się tylko bez pliku urządzenia albo po unieważnieniu.

- Ustawienia klienta: „POŁĄCZ Z SERWEREM OD NOWA” otwiera ekran rejestracji; dotychczasowe połączenie zostaje do udanej
  rejestracji, można wrócić bez zmian. EmustartNXT miał do tego wylogowanie (`api.py`), które najpierw kasowało klucz.
- Inny klucz serwera: komunikat w bibliotece mówi, co zrobić. Samo połączenie nadal jest odrzucane.
- Panel: plik Google typu „Aplikacja komputerowa” odrzucany, bo strona wymaga typu „Aplikacja internetowa”.
- Bez zmian: serwer, API, format pliku urządzenia, zainstalowane gry.

### Plan: 6b-16 — strona serwera, logowanie Google i dostęp z internetu na porcie starego EmuStarta

Poprzednie wersje (EmustartNXT, przeczytane w całości): `webportal.py`, `invites.py`, `public.py`, `upnp.py`, `enroll.py`,
`accounts.py`, `clientdist.py`, `web/portal/*`; w części `remote.py` (link logowania, adresy). Zgoda użytkownika 2026-12-23: przenieść
całość i utwardzić.

Części (osobne PR, w tej kolejności):
1. **Logowanie samym kodem.** `enrollDevice` przyjmuje kod bez loginu i hasła (konto wynika z kodu, jednorazowy, z terminem).
   Login i hasło nadal razem; bez kodu wymagane jak dotąd. Klient: puste pola loginu i hasła przy linku z kodem.
2. **Tunel i port publiczny.** `public.tunnel_host` w `es-server.json`. Adres gościa z `CF-Connecting-IP` tylko od połączenia
   z loopbacka na nasłuchu publicznym i tylko przy `Host` = `tunnel_host`; limity i blokady liczone na ten adres. Ruch tunelu zawsze
   w strefie publicznej. Przekierowanie portu na routerze (UPnP, odnawiane), adres zewnętrzny, wykrycie CGNAT, stan w panelu.
3. **Strona.** Logowanie Google (kod + PKCE S256, `state`, `nonce`), zaproszenia na adres (30 dni, w bazie sam skrót).
   Kolejność ustalona z użytkownikiem 2026-12-23: Google → przy nowym adresie założenie konta (nazwa i hasło) → dopiero wtedy link
   i QR (10 min, jednorazowe), które potwierdzają urządzenie. Bez zalogowania i konta z hasłem strona nie wyda kodu. Do tego zmiana
   hasła, wylogowanie, pobieranie klienta Windows; zaproszenia i stan w panelu.
4. **Klient.** Adres tunelu jako ostatnia droga, ze zwykłym certyfikatem CA zamiast przypiętego klucza.

Utwardzenia względem poprzedniej wersji:
- ciasteczka `__Host-` (Secure, HttpOnly, SameSite=Lax), w pamięci serwera tylko skrót sesji; POST wymaga nagłówka strony i `Origin`
  równego `https://<tunnel_host>`,
- ustawienie hasła tylko do 10 min po logowaniu Google; wyłączenie konta albo odłączenie Google kończy sesje od razu,
- trasy strony tylko pod `tunnel_host`; panel administracyjny nadal nigdy przez sieć (ADR 0007),
- UPnP rozmawia wyłącznie z prywatnymi adresami IPv4 sieci lokalnej, z limitem rozmiaru odpowiedzi,
- kody, tokeny i dane Google nigdy w logu; zaproszenia, połączenia kont i wydane kody w dzienniku działań.

Czego nie zmieniam: EmuStart Android i Lumen na stronie (nie ma ich wersji dla tego serwera), administracja tylko lokalnie,
konfiguracja serwera użytkownika (osobna zgoda). Przed scaleniem części 2–4: przegląd bezpieczeństwa.

**Wykonanie (2026-12-23):** części 1, 3, 4 i z części 2 obsługa tunelu. Link dla urządzenia zawiera wszystkie adresy serwera, a klient
po złym kluczu pod jednym adresem próbuje następnych, nic tam nie wysyłając. Zostaje z części 2: przekierowanie portu (UPnP), adres
zewnętrzny, CGNAT i ich stan w panelu. Pobieranie klienta ze strony działa, gdy w `<server_data>/clients` leży
`EmuStart-windows.zip`. Niesprawdzone z prawdziwym Google i tunelem.

Przegląd bezpieczeństwa (2026-12-23): bez obejścia logowania ani przejęcia konta. Naprawione: obca strona mogła zablokować adres
domownika, powolne Google zatrzymywało nasłuchy, przeładowanie konfiguracji mogło zakleszczyć serwer (błąd sprzed tej zmiany),
logowanie dało się zapchać, link działał po odłączeniu konta, zmiana zaproszenia w trakcie zakładania konta była pomijana.

### Plan: postęp przygotowania emulatorów w sztukach (2026-12-23)

Zgłoszenie użytkownika: pasek „Pobieranie emulatora: 0,0 MB z 0,0 MB”. `emu_ingest` liczy pozycje, panel pokazywał je jako bajty.
Panel: „6 z 64”, nazwa zadania „Przygotowanie emulatorów” (pobiera `emu_check`); poprawiony `events.md`. Bez zmian w serwerze.

### Plan: „Do pobrania” bez nieposiadanych DLC (2026-12-23)

Zgłoszenie użytkownika: gra „aktualna” ma niezerowe „do pobrania” (np. Baldur's Gate: EE 1,6 GB). `gog_check` liczył
wszystkie depoty buildu, a pobieranie tylko grę i posiadane DLC. Wspólna reguła `owned_depots` dla pobierania i planu v1/v2.
Bez zmian w tym, co jest pobierane; stare liczby poprawia następne sprawdzenie gry.

### Plan: dane Google OAuth z pliku JSON (2026-12-23)

Życzenie użytkownika. Panel, „Ustawienia”: przycisk wczytuje plik klienta OAuth z Google Cloud (`installed` albo `web`),
zapisuje `google_client_id` i `google_client_secret` w `SecretStore`, a potem niszczy plik (zera, usunięcie z pominięciem
Kosza). Plik zostaje, gdy jest nieprawidłowy albo serwer nie potwierdził obu zapisów. Bez zmian API i serwera; logowania przez
Google nadal nie ma.

### Plan: 6b-15 — BIOS-y w dowolnym podfolderze i pobieranie RetroArcha (2026-12-23)

Zgłoszenie użytkownika: panel nie widzi BIOS-ów PS2 leżących w `system\ps2_bios`; RetroArch: „odpowiedź za duża”.

- BIOS PS2 jest rozpoznawany po zawartości (wpis `RESET` w ROMDIR, 4–8 MiB) w całym folderze, do 4 poziomów. Razem z nim
  idą pliki o tej samej nazwie (`.nvm`, `.mec`…). `pcsx2/bios` ma nadal pierwszeństwo; klient dostaje ten sam układ co dotąd.
- Pozostałe pliki z `.info`: gdy brak ich pod podaną ścieżką, szukane są po nazwie, ale tylko ze zgodną sumą MD5.
- Panel pokazuje miejsce, w którym plik naprawdę leży.
- `PublicHttpsClient`: odpowiedź na HEAD nie ma treści, więc `Content-Length` nie podlega limitowi i nie jest wyczekiwana.
  Dotyczyło RetroArcha i wszystkich rdzeni (wersja z daty pliku na buildbocie).
- Bez zmian: API, baza, format pakietu, klient.

### Plan: audyt całego repozytorium (2026-12-23)

Pełny przegląd po Etapie 6, raport w `docs/security/AUDYT-2026-12-23.md`. Potwierdzone błędy naprawiane u źródła, większe
zmiany zachowania po decyzji użytkownika. Poprawki w tej gałęzi:

- **A-01:** gra GOG z osobnymi depotami dla wersji Windows (pole `os`) kończyła się błędem „ścieżka powtórzona”, bo wszystkie
  depoty trafiały do jednej jednostki. `parse_meta` bierze tylko depoty wspólne i dla Windows 10.
- **A-02:** język zapisany przez GOG jako `zh_Hans` odrzucał całą grę („język spoza BCP 47”). `parse_meta` zamienia `_` na `-`.
- **A-03:** po awarii klient kończył przerwane aktualizacje po kolei i stawał na pierwszej nieudanej; zajęty plik jednej gry
  wstrzymywał pozostałe. `recover()` przechodzi przez wszystkie i zwraca pierwszy błąd.
- **A-04:** pierwszy kontakt z wyłączonym serwerem trwał do 3 rund po 10 s na adres. Do pierwszej odpowiedzi w danym
  uruchomieniu klient robi jedną rundę; potem ponawia jak dotąd.
- **A-05:** nieznana nazwa języka w wydaniu GOG v1 też odrzucała całą grę. Trafia teraz do indeksu jako `und-<nazwa>`.
- **A-06:** usuwanie wycofanych emulatorów stawało na pierwszym zajętym pakiecie, jak w A-03.

**Wykonanie (2026-12-23):** A-01…A-06 naprawione, raport w `docs/security/AUDYT-2026-12-23.md`.

**Nie zmieniam:** formatu manifestu, API ani schematu bazy.

### Plan: 5d-27 — cała baza chunków w pamięci serwera (2026-12-23)

Pomiar po 5d-25: przez ok. 5 minut transakcje trwały 0,0–0,2 s, potem znów 3–6 s. Zwolnienie przyszło po zapisaniu ok.
14 GB danych, gdy system zwolnił strony bazy ze swojej pamięci.

- Przyczyna: wczytanie bazy przy starcie (5d-20) nie obejmowało tabeli `chunk_md5c` i dwóch indeksów `chunks`, bo SQLite
  wybierał inny indeks. Każdy rekord czytał brakujące strony z dysku. Na bazie próbnej: 2000–3600 odczytów na 1000
  rekordów, po zmianie 0.
- Lista zapytań jest wspólna z testem, który sprawdza, czy obejmuje każdy indeks tabel chunków.

- Granica dziennika z 5d-25 podniesiona z 256 MiB do 1 GiB: przy małych plikach wypełniał się co ok. minutę i jedna
  paczka czekała wtedy 16–17 s.

**Nie zmieniam:** schematu, limitu pamięci (2 GiB) ani zapisu.

**Wykonanie (2026-12-23):** jak w planie. Na działającym serwerze transakcja paczki z ok. 900 małymi chunkami: z ok. 21 s
do 0,1–0,2 s. Nowej granicy dziennika na serwerze jeszcze nie sprawdzono.

### Plan: 5d-26 — pasek postępu extras w bajtach (2026-12-23)

Zgłoszenie użytkownika: pobieranie extras „długo nie zaczyna”. Pasek liczył ukończone pliki, więc przy dużym pliku stał na
zerze do jego końca. Postęp idzie teraz w bajtach co 16 MB, a panel pokazuje MB/GB i szacowany czas.

**Nie zmieniam:** sposobu pobierania, listy i folderu extras.

### Plan: 5d-25 — zapis do bazy nie wstrzymuje pobierania (2026-12-23)

Pomiar po 5d-24 na działającym serwerze: z 241 s paczek 91 s to transakcja rekordów chunków, a 72 s część bez pomiaru.

- Przenoszenie dziennika WAL do pliku bazy robi osobny wątek co 30 s, zamiast zatwierdzania co 1000 stron w wątku
  pobierania. Granica dziennika 256 MiB zostaje, gdy wątek nie nadąża.
- Linia paczki w logu dostaje czas „male pliki w bazie”.

**Nie zmieniam:** trybu WAL, `synchronous`, schematu ani bazy klienta. Trwałość po zaniku zasilania bez zmian.

### Plan: 5d-24 — kontener małych plików GOG czytany raz (2026-12-23)

Zgłoszenie użytkownika: przy grach z tysiącami małych plików pobieranie spada do 1–3 MB/s, a dysk z grami mocno pracuje.
Log serwera: paczki po kilkanaście chunków trwają 7–8 s przy poniżej 1 s zmierzonych etapów.

- Przyczyna w kodzie: każda paczka (do 1024 plików) czyta z dysku i rozpakowuje od nowa cały kontener małych plików (do
  256 MiB), choć zrobiła to poprzednia. Ostatni rozpakowany kontener zostaje w pamięci do końca pobierania gry.
- Linia paczki w logu dostaje czas „kontenery”, bo tej części pomiar dotąd nie obejmował.

**Nie zmieniam:** układu magazynu, bazy, sprawdzania sum ani zapisu chunków.

**Wykonanie (2026-12-23):** jak w planie; `ctest -L fast` 807/807. Nowy test usuwa plik kontenera po pierwszej paczce: na
starym kodzie pobieranie się zatrzymuje, na nowym kończy. Zysku na prawdziwym serwerze jeszcze nie zmierzono.

### Plan: 6b-14 — bez serwera tylko zainstalowane gry (2026-12-22)

Decyzja użytkownika: bez połączenia klient ma pokazywać tylko gry zainstalowane na tym komputerze, a Deck zawsze.

- `LibraryCache::all(installed_only)`: jedno zapytanie dla pulpitu i TV, później także dla Decka (Etap 7).
- Utrata i powrót połączenia przełączają listę same; komunikat na pulpicie i w TV mówi, dlaczego lista jest krótsza.
- System, który zniknął z listy, wraca do „Wszystkie”; zaznaczenie zawsze zgadza się z filtrem.

**Nie zmieniam:** zapisanej kopii biblioteki, API, schematu baz. Decka jeszcze nie ma: reguła jest w specyfikacji.

**Wykonanie (2026-12-22):** jak w planie; `ctest -L fast` 806/806. Nowy test `es_ui.core` zatrzymuje i uruchamia ponownie
prawdziwy es-server i sprawdza listę gier w rdzeniu klienta; widoki sprawdzają testy QML, nie działające okno klienta.

### Plan: 6b-13 — audyt Etapu 6 (2026-12-22)

Poprawki potwierdzonych usterek (raport: `docs/security/PRZEGLAD-ETAP6.md`):

- **Granie bez serwera (ADR 0018):** każde otwarcie gry wymagało serwera, więc zainstalowana gra — GOG i z ROM-u — nie
  startowała bez połączenia. Klient zapamiętuje ostatnie dane otwartej gry i używa ich tylko przy błędzie sieci.
- **Domyślna wersja to najnowsza rewizja (ADR 0021):** przy tym samym regionie i języku wygrywał plik dodany wcześniej.
- **Zainstalowana wersja gry zostaje:** lepsza wersja dodana do kolekcji zmieniała wersję domyślną, więc zainstalowana gra
  wyglądała na niezainstalowaną i miała puste zapisy. Wybór konta nadal ma pierwszeństwo.
- **Klient nie zacina się bez serwera:** pytanie wyłączonego serwera trwa ok. 30 s na adres, a klient ponawiał je co 30 s
  na wątku, który obsługuje GRAJ. Teraz pamięta brak odpowiedzi (5 minut), próby rzadsze (30 s → 5 min), reszta po
  połączeniu.
- **Odinstalowanie usuwa wszystkie wersje ROM-u tej gry**, także tę, której serwer już nie wskazuje.
- Wydanie emulatora z innym skrótem niż zapisany trafia do dziennika zdarzeń (R6-05).
- Usunięty nieużywany parser DAT (`dat_index`, wypisany w 6b-5); model zagrożeń bez prawa `can_emulate` (decyzja Q3).

**Nie zmieniam:** kontraktu API, schematu baz, instalacji gier bez serwera.

**Wykonanie (2026-12-22):** jak w planie; `ctest -L fast` 805/805. Granie bez serwera sprawdzone testem z zatrzymanym
es-server i programem udającym grę lub emulator, nie z prawdziwym emulatorem ani w działającym oknie klienta.

### Plan: 6b-12 — adaptery emulatorów i sesja gry (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New (`ingame.py`):

- `first_run`: DuckStation i PCSX2 bez kreatora pierwszego uruchomienia, z BIOS-em z serwera — **przenoszę**.
- `redirect_session`: foldery zapisów tylko na czas gry, po awarii przywracane — **przenoszę** z dziennikiem w
  `<root>/data/sessions` (T-76). Osobnych nazw kart pamięci nie trzeba: folder jest osobny dla każdej gry i wersji.
- RetroArch gra na kopii `retroarch.cfg`, a zmiany gracza z menu wracają do oryginału — **przenoszę**; tak samo tryb
  klawiatury dla komputerów (Amiga, C64…), skróty pada i osobną kartę pamięci na grę (Flycast, LRPS2).
- Tryb przenośny: NXT znał DuckStation, PCSX2 i Dolphina; tu ADR 0014 wymaga go wszędzie, więc dochodzą Xenia, mGBA,
  Cemu, Vita3K, Eden, Citron, Azahar i shadPS4.
- Pierwszy start Dolphina bez pytania o statystyki (NXT tego nie miał).
- Menu EmuStart w grze, wznawianie ze stanu, podgląd stanów, pady HID, RetroAchievements i synchronizacja zapisów to
  osobne funkcje, nie część uruchamiania: zostają poza 6b.

Zmiany: `emu_session`; ustawienia z serwera tylko z listy kluczy, które klient sam zna (T-74); `launch_profile.keyboard`;
`save_locations` wskazuje miejsce, w którym emulator naprawdę zapisuje.

Zapisy pod przyszłą synchronizację (prośba użytkownika, ADR 0022): folder zależy od konta i trwałego klucza wersji gry
(`launch_profile.save_key`) zamiast id z bazy serwera, które zmienia się po przebudowie bazy albo ponownym pojawieniu się
pliku. Straż szybkich zapisów RetroArcha z NXT (`saveslots.Guard`). Sama synchronizacja zostaje poza 1.0.

**Nie zmieniam:** uruchamiania gier GOG, doboru emulatora na serwerze.

**Testy:** edycja ini, cofnięcie po grze i po awarii, zmiany gracza w RetroArchu, pierwszy start, ścieżka spoza klienta.

**Wykonanie (2026-12-22):** zgodnie z planem, `ctest -L fast` 803/803. Niesprawdzone z prawdziwymi emulatorami.

### Plan: 6b-11c — uruchamianie gier z ROM-ów (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New (`launcher.py`):

- NXT rozpakowuje ZIP, gdy emulator go nie czyta albo w środku jest kilka plików (muzyka MSU-1) — **przenoszę**, także
  dla 7z. Rozpakowuje `es-extract` (osobny proces, limity), ten sam co na serwerze: przenoszę go do `libs/archive`.
- NXT wybiera ROM po rozszerzeniach systemu — **przenoszę**; serwer podaje je w `launch_profile.exts`.
- Kilka dyskietek w archiwum albo kilka płyt → playlista `.m3u`, a gdy emulator jej nie zna, pierwsza płyta — **przenoszę**.
- NXT szuka programu emulatora na dysku; tu tylko wśród plików zainstalowanego pakietu (T-71), z tymi samymi wyjątkami.
- NXT kopiuje Kickstarty dla WHDLoad do folderu zapisów — **przenoszę**.
- Granie w trakcie pobierania (dysk strumieniowy), adaptery ustawień per emulator, stany zapisu i synchronizacja — 6b-12
  i później.

Zmiany: przed startem dociągane są brakujące pakiety zestawu; zapisy w `<root>/saves/<rodzina>/<rdzeń>/<gra>/<wersja>`;
sesja gry jak dla gier GOG; znacznik trybu przenośnego według rodziny emulatora (PCSX2: `portable.ini`).

**Nie zmieniam:** uruchamiania gier GOG, serwerowej części poza polem `exts`.

**Testy:** wybór programu, płyt i ROM-u, archiwa (jeden plik, z muzyką, dyskietki, bez gry), start przeciw serwerowi
testowemu z programem udającym emulator.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 798/798. Nie uruchamiane z prawdziwym RetroArchem ani innym
emulatorem; Kickstarty bez próby z prawdziwą grą WHDLoad. Rozpakowana gra jest usuwana po zakończeniu, więc duże archiwum
rozpakowuje się przy każdym starcie.

### Plan: 6b-11b — emulatory i gry z ROM-ów na kliencie (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New (11b):

- NXT `installer.py`: emulator systemu instalowany przed pierwszą grą. Tu wszystkie w tle po starcie klienta, BIOS-y
  pierwsze (ADR 0018), a brakujące także przed grą.
- NXT: rdzenie i `capsimg.dll` w katalogu RetroArcha. Tu stałe katalogi `cores/<kanał>` i `bios/all` (ADR 0014);
  ścieżki poda RetroArchowi konfiguracja startu (11c).
- NXT `keep_file`: ustawienia i zapisy użytkownika nienadpisywane — jest, przez flagę `keep` w pakiecie.
- NXT: działający emulator podmieniany później — tu gra blokuje aktualizacje klienta, więc przypadek dotyczy tylko
  emulatora uruchomionego ręcznie; wtedy aktualizacja się nie udaje i jest ponawiana za godzinę.

Zmiany: `RuntimeProvisioner`; instalacja gry z ROM-u z czekaniem na przygotowanie plików przez serwer (202); praca w tle
ustępuje poleceniom gracza i nie blokuje przycisków; brak miejsca pomija pakiet i mówi, ile brakuje; powód odmowy serwera
na ekranie gry.

**Nie zmieniam:** uruchamiania gier z ROM-ów (11c), protokołu.

**Testy:** instalacja przeciw prawdziwemu serwerowi, wstrzymanie i dokończenie, wycofane pakiety, usunięcie gry.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 794/794. Bez próby na prawdziwych paczkach RetroArcha
u klienta i bez oglądania paska pracy w tle w działającym kliencie.

### Plan: 6b-11a — serwer mówi, czym uruchomić grę (2026-12-22)

6b-11 idzie w trzech częściach: **11a** odpowiedź serwera, **11b** instalacja emulatorów, rdzeni, BIOS-ów i ROM-ów na
kliencie, **11c** uruchamianie („Graj”).

Różnice EmustartNXT ↔ EmuStart-New (11a):

- NXT `emulators.options_for`: lista emulatorów i rdzeni systemu, samodzielne przed rdzeniami. Tu `GET
  /games/{id}/runtime` zwracał tylko klucz domyślny, niezgodnie z `openapi.yaml` — **przenoszę**, pełne
  `RuntimeResolution`.
- NXT `emuchoice`: wybór emulatora na koncie dla systemu i gry. Trasy były w kontrakcie bez obsługi — **przenoszę**.
- NXT bierze pierwszy zainstalowany emulator. Tu wybrany albo domyślny, a gdy serwer go nie ma — 409 z nazwą: inny
  emulator miałby inne zapisy (ADR 0004).
- `GET /runtime/packages`: systemy i liczba gier były zawsze puste (klucz bez kanału), więc kolejność instalacji z ADR
  0018 nie działała — **naprawiam**.

**Nie zmieniam:** klienta (11b, 11c), schematu bazy.

**Testy:** DTO w obie strony, wybór gra > system > domyślny, brak wersji na serwerze, zestaw z automatu, trasy 200/204/404/
409/422, kolejność pakietów.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 792/792. MAME (zawsze czeka na zgodę administratora): dopóki
wersja nie jest zatwierdzona, gry z folderu `mame` odpowiadają 409 z nazwą emulatora.

### Plan: 6b-10c — nazwy gier z automatów (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New:

- NXT `arcade.py` ma indeks zestawów (pełna nazwa, rodzic, BIOS, urządzenie); tu tytułem jest nazwa pliku, np. `sf2` —
  **przenoszę**.
- NXT czyta listę z `mame.exe -listxml` na komputerze użytkownika. Serwer nie uruchamia pobranych emulatorów, więc bierze
  tę samą listę z oficjalnego wydania MAME (`mameNNNNlx.zip`, skrót SHA-256 z GitHuba) i DAT FinalBurn Neo, jak NXT.
- NXT pokazuje klony jako wersje gry rodzica z etykietą `nazwa · zestaw`, domyślny jest rodzic; ukrywa BIOS-y i
  urządzenia — **przenoszę**.
- NXT dołącza do gry pliki rodzica i BIOS-u (`_arcade_deps`) — **przenoszę**: trafiają do pakietu `rom:` obok gry.
- Gatunki, lata, producent, liczba graczy (`catver.ini`) — Etap 7, razem z opisami.

**Zmieniam:** migracja 0020 (`arcade_sets`), zadanie `dat_load` (po skanie, gdy są gry z automatów; co 30 dni, po
niepełnym pobraniu po dobie), skan ROM-ów, wybór domyślnej wersji.

**Nie zmieniam:** plików ROM-ów, rozpoznawania z DAT dla konsol, klienta.

**Testy:** obie listy, granica bloku odczytu, awaria jednej i obu list, terminy, skan przed i po wczytaniu listy, klony,
ukryty BIOS, pliki zależne, domyślna wersja, brak zmian przy kolejnym skanie.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 791/791. Prawdziwe listy: MAME 0.289 (326 MB, 50 368 zestawów)
i FinalBurn Neo (9 269) czytają się poprawnie. Nie sprawdzone na działającym serwerze z prawdziwą kolekcją. Plików
rodzica i BIOS-u serwer szuka tylko w tym samym korzeniu ROM-ów.

### Plan: 6b-10b — wersje gry z ROM-ów i pakiety `rom:` (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New:
- NXT `catalog.variants` daje pod grą listę wersji i tłumaczeń z etykietą; tu szczegóły gry ich nie mają — **przenoszę**
  (nazwa, regiony, języki, tagi, tłumaczenie, płyty, rozmiar, ukryta, domyślna, wybór konta).
- NXT chowa wersje z grup `HIDE_GROUPS` według ustawienia profilu; tu ta sama reguła co przy wyborze domyślnej wersji.
- NXT wysyła plik ROM-u wprost z dysku serwera. Tu pakiet `rom:<wersja>`, też bez kopiowania plików (ADR 0021).
- Etykieta wersji arcade (klony z MAME) — 6b-10c.

**Zmieniam:**
- `GET /games/{id}`: `variants` i `me.variant_id` dla gier z ROM-ów.
- `GET /packages/rom:<id>/index`: pakiet powstaje przy pierwszym żądaniu (sumy całej kolekcji liczyłyby się dniami).
  Do tego czasu `202` z postępem w bajtach; potem zwykły indeks. Zadanie `rom_index` z celem `variant:<id>`, paczki po
  ok. 2 s, przed innymi zadaniami.
- Położenie chunka wynika z manifestu wersji i plików wersji w bazie, bez wierszy w `chunks` (ADR 0021). Zmieniony plik →
  404 i nowa wersja pakietu przy następnym żądaniu; po skanie serwer sam odświeża pakiety zmienionych gier.
- Numer usuniętej wersji nie jest używany drugi raz, więc `rom:<id>` nie wskaże innej gry.

**Nie zmieniam:** schematu bazy, plików ROM-ów (tylko odczyt), klienta poza odczytem nowych pól (instalacja: 6b-11),
odpowiedzi `/games/{id}/runtime` (6b-11), rozpoznawania z DAT (CRC32 i SHA-1 nie są liczone).

**Testy:** pakiet z kilku plików i chunków, hardlink, brak przygotowania drugi raz, zmieniony plik, zniknięty plik,
błąd z przerwą przed ponowieniem, numer wersji po usunięciu, trasy 202/200/404, lista wersji i ukryte, DTO.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 787/787. Nie sprawdzone na działającym serwerze z dużym obrazem
płyty: pierwsze pobranie gry czeka, aż serwer raz przeczyta jej pliki.

### Plan: 6b-10a — gry z ROM-ów widoczne dla klientów (2026-12-22)

Różnice EmustartNXT ↔ EmuStart-New (cały 6b-10):
- NXT: klient dostaje bibliotekę po skanie (`libsync`). Tu gry z ROM-ów są w bazie, ale bez klucza platformy i bez wpisu
  w dzienniku zmian, więc klient ich nie widzi — **10a**.
- NXT `catalog.regions` czyta regiony z nazwy. Tu `regions_json` i `languages_json` są zawsze puste, więc domyślna wersja
  nie zależy od regionu konta — **10a**.
- NXT `catalog.variants` (wersje i tłumaczenia pod grą, ukryte grupy) i wysyłka plików; tu brak wariantów w szczegółach
  gry i pakietów `rom:` — **10b**.
- NXT `arcade.py` (pełne nazwy, rodzic, ukryte BIOS-y i urządzenia z MAME / DAT FBNeo); tu nazwa zestawu — **10c**.
- Grafiki, gatunki, lata (NXT `metadata`, `art`) — Etap 7.

**Zmieniam (10a):**
- Klucz `emu:<system>:<16 znaków szesnastkowych>` (SHA-256 nazwy bazowej): stały między serwerami i po ponownym skanie.
  Sama nazwa z DAT nie mieści się w kluczu (długość, znaki spoza ASCII).
- Skan zapisuje klucz i dziennik zmian w tej samej transakcji: gra nowa, przywrócona, zniknięta. Gra, która wróciła na
  dysk, odzyskuje stary wiersz (wybory kont).
- Regiony i języki wersji z nawiasów nazwy (`(USA, Europe)`, `(En,Fr,De)`).
- Trasy `/games/{id}/runtime` i `/me/games/{id}/variant` przyjmują i zwracają klucz gry, nie numer z bazy.

**Nie zmieniam:** schematu bazy, plików ROM-ów, klienta (instalacja i „Graj” w 6b-11), gier GOG.

**Testy:** migawka i delta po skanie, bez zmian przy powtórnym skanie, usunięcie i powrót gry z tym samym kluczem;
regiony i języki; domyślna wersja według regionu; format klucza; trasy z kluczem.

**Wykonanie (2026-12-22):** jak w planie. `ctest -L fast`: 783/783. Klient sprzed tej zmiany odrzuca stronę biblioteki
z nowym kluczem, więc serwer i klienta trzeba zaktualizować razem.

### Plan: plan aktualizacji pobranych gier GOG v1 (2026-12-22)

Zgłoszenie: pobrane gry ze starszym formatem buildu (v1) mają w „Aktualizacjach” stan „aktualna” i jednocześnie pełny
rozmiar „do pobrania”. Przyczyna (od 70837d5, 2026-12-18): `gog_check` pytał o nieistniejące kolumny `gog_products.state`
i `ingested_build_id`, błąd zapytania był pomijany, więc każde sprawdzenie po pobraniu nadpisywało plan pełnym rozmiarem.

**Zmieniam:** `gog_check` rozpoznaje pobrany build v1 po `current_build_id` i braku stanu `new`; błąd bazy ponawia zadanie.

**Nie zmieniam:** pobierania (planu nie używa), gier v2, schematu bazy. Zapisane błędne liczby poprawia najbliższe
sprawdzenie gry (synchronizacja albo termin okresowy).

**Test:** pobranie gry v1, potem `gog_check`: 0 do pobrania; po `reingest` znów pełny rozmiar.

**Wykonanie (2026-12-22):** jak w planie; test na starym kodzie odtwarza błąd, z poprawką przechodzi. `ctest -L fast`: 778/778.

### Plan: 6b-9b — BIOS-y: folder na serwerze, pakiet dla klientów, stan w panelu
Wzór: EmustartNXT `bios.py`, `remote._bios_get`, ustawienie `bios_dir`.

**Różnice NXT ↔ EmuStart-New (przenoszę wszystkie poza oznaczonymi):**
- NXT: folder BIOS-ów w ustawieniach serwera, układ jak `system` RetroArcha (RetroBat, Batocera). Tu: kontrakt zakładał wgrywanie pojedynczych plików. Przechodzę na folder; trasy wgrywania i usuwania znikają z kontraktu.
- NXT: lista plików rdzenia z `firmwareN_path` w `info/<rdzeń>_libretro.info`; DuckStation bierze listę rdzenia `swanstation`, PCSX2 cały folder `pcsx2/bios`. Tu tak samo, a `.info` czytane z pakietu RetroArcha w magazynie.
- NXT: plik najwyżej 64 MiB, ścieżka względna do 4 segmentów, bez `..`. Tu tak samo.
- NXT: klient pyta o każdy plik przed grą. Tu jeden pakiet `bios:all` w tym samym układzie folderów (ADR 0018: każdy klient ma wszystkie BIOS-y).
- NXT szuka też w folderach `system` RetroArchów na serwerze. **Nie przenoszę:** nowy serwer nie ma zainstalowanego RetroArcha.
- Kickstarty dla WHDLoad kopiuje klient: 6b-11.
- Nowe (plan 6b): panel pokazuje, czego brakuje, i sprawdza MD5 podane w `.info`. Plik ze złą sumą jest wydawany jak w NXT, tylko oznaczony (inne zrzuty też bywają dobre).

**Zmieniam:** `bios_store` (lista, folder w `settings`), pakowanie na końcu `emu_ingest`, trasy `GET /admin/bios` i `PUT /admin/bios/folder`, strona „BIOS” w panelu.

**Nie zmieniam:** klienta, schematu bazy (tabele `bios_files` i `bios_requirements` zostają nieużywane), plików w folderze BIOS-ów (tylko odczyt).

**Testy:** lista z `.info` (wymagany, MD5), brak folderu, brak pliku, zła suma, PCSX2, pakiet i powtórzenie bez zmian, znikający folder nie kasuje pakietu, trasy, strona QML.

**Wykonanie (2026-12-22):** jak w planie. Na stronie „Emulatory” pełny powód wstrzymania zaznaczonej pozycji jest nad tabelą (przyciski zasłaniały ostrzeżenie o szybkich zapisach). `ctest -L fast`: 780 testów. Raz, bez powtórzenia, test „TLS: strefa publiczna - limit polaczen” przekroczył 60 s; 264 kolejne uruchomienia (także 14 naraz) przeszły poniżej 0,6 s, przyczyna nieustalona.

### Plan: 6b-9a — panel: emulatory i zatwierdzanie wersji
Stan: `admin-local.yaml` opisuje trasy `/admin/emulators…` i `/admin/bios…`, serwer nie obsługuje żadnej, panel nie ma strony. BIOS-y osobno w 6b-9b.

**Zmieniam:**
- Serwer: `adminListEmulators`, `adminPatchEmulator`, `adminListEmulatorReleases`, `adminApprove/Reject/RevokeEmulatorRelease` według kontraktu (zgoda z `expected_sha256`, kolejka `emu_ingest`, wycofanie razem z wersją pakietu, wpis w `audit_log`).
- Panel: strona „Emulatory” — wersja, stan, rozmiar, źródło, powód wstrzymania; „Sprawdź teraz”, „Zatwierdź”, „Odrzuć”, „Wycofaj”; postęp i czas zadania jak na stronie GOG.
- Rdzenie na tej samej liście tylko do odczytu; nowa wersja FBNeo czekająca na zgodę — sposób zatwierdzania do ustalenia w kontrakcie przed kodem (kontrakt zna tylko wydania emulatorów).

**Nie zmieniam:** BIOS-ów (6b-9b), klienta (6b-10/11), reguł ADR 0017.

**Testy:** każda trasa (sukces, zły skrót, zły stan, brak wydania), wycofanie przywraca poprzednią wersję, test QML strony.

**Wykonanie (2026-12-22), różnice względem planu:**
- Jedna lista emulatorów i rdzeni (`AdminEmulatorItem`): wersja, rozmiar, źródło, wydanie bieżące i czekające z powodem.
- Bez `PATCH` polityki i bez historii wydań: polityki są w `emulators.json` (nadpisywane przy starcie), a panel historii nie pokazuje. Obie trasy usunięte z kontraktu.
- FBNeo i inne rdzenie `manual`: `POST /admin/emulators/cores/{core}/update` → `emu_check` z celem `core:<nazwa>` pobiera nowszą wersję mimo polityki. Lista nie wie z góry, czy nowsza wersja istnieje.
- Wersja odrzucona albo wycofana nie jest pobierana ponownie; serwer czeka na następną.
- `emu_check` można uruchomić z panelu („Sprawdź teraz”).

### Plan: 6b-8c — rozpakowanie wydań i pakiety `emu:` / `core:`
Wzór: EmustartNXT `emustore._build`, `_prune`, `_hold`, `emucatalog.unpack`, `keep_file`.

**Zmieniam:**
- Pierwsza wersja emulatora (brak wcześniejszej w kanale) jest zatwierdzana automatycznie, poza MAME (decyzja użytkownika 2026-12-22); kolejne według ADR 0017. Dopisek w ADR 0004 i 0017.
- Pobieranie do pliku `.part` i zmiana nazwy po sprawdzeniu: przerwane pobranie rdzenia nie uchodzi za kompletne.
- Zadanie `emu_ingest` (po `emu_check`, jedna pozycja na krok, postęp i czas w logu): `es-extract` → folder roboczy → chunki, manifest i indeks w magazynie → wersja `current`. Pakiety `emu:<id>:<kanał>` i `core:<nazwa>:<kanał>`.
- Zawartość jak w NXT: rdzeń = tylko `<rdzeń>_libretro.dll`; emulator bez jedynego folderu nadrzędnego; RetroArch z plikami `info/` z `info.zip`; `capsimg.dll` jako osobny pakiet, gdy w bibliotece jest Amiga.
- Pliki użytkownika (`keep` z katalogu i wspólna lista NXT) z flagą `keep`, plik trybu przenośnego w pakiecie.
- Rdzenie bez nowej tabeli: wersja i SHA-256 paczki w indeksie pakietu. Rdzeń z polityką `manual` (FBNeo) po pierwszej wersji czeka.
- Po udanym spakowaniu pobrana paczka i folder roboczy są usuwane; stare wersje usuwa istniejące GC.

**Różnice względem NXT (świadome):** kolejne wersje PCSX2 czekają na zgodę zawsze (reguła `manual`), a nie tylko przy zmianie formatu stanów; poprzednia wersja żyje przez okres łaski magazynu, nie bezterminowo; harmonogram raz na dobę, bez cogodzinnego ponawiania braków.

**Nie zmieniam:** klienta (6b-10/11), panelu zatwierdzania (6b-9), formatu manifestu, schematu bazy.

**Testy:** pierwsza i druga wersja, MAME; rdzeń, capsimg, folder nadrzędny, `keep`, tryb przenośny; powtórzenie bez zmian; przerwane pobranie; uszkodzona paczka nie zmienia wersji `current`.

**Wykonanie (2026-12-22):** jak w planie. Kompresja chunków (`deflate_chunk`) przeniesiona z GOG do `es_manifest` (wspólna). Wersja oczekująca, zastąpiona nowszą, przechodzi w `retired`, a jej paczka znika z dysku. `ctest -L fast` 777/777, clang-tidy czysty. Prawdziwe paczki przez `es-extract`: RetroArch nightly (18 221 wpisów, 31 s), MAME 0.289 `.exe` (12 s), PCSX2 2.8.2 (4 s), capsimg 5.1.2 `.tar.xz`.

### Plan: systemy Switch, 3DS i PS4 w `systems.json` (2026-12-22)

Decyzja użytkownika (2026-12-22, po uwadze z 6b-8b): katalog nie miał tych systemów (EmustartNXT też nie — miał tylko
preferencje emulatorów), więc Eden, Citron, Azahar i shadPS4 nigdy nie byłyby potrzebne. `systems.json` rev 2:
`switch` (NSW; aliasy `nsw`, `nintendoswitch`; `nsp,xci,nro,nso,nca`), `n3ds` (3DS; aliasy `3ds`, `nintendo3ds`;
`3ds,cci,cxi,app,3dsx,zcci,zcxi,zip,7z`), `ps4` (PS4; alias `playstation4`; `pkg,folder`) — nazwy folderów jak
ES-DE. Emulatory z `plats` (6b-8b) dobierają się same. W korzeniach ROM-ów użytkownika tych systemów dziś nie ma.

### Plan: 6b-8b — serwer wykrywa i pobiera wydania emulatorów i rdzeni (`emu_check`) (2026-12-22)

Część planu 6b (zaakceptowany 2026-12-21). Różnice EmustartNXT (`emucatalog.latest`, `emustore.needed/_build/update`)
↔ EmuStart-New:
- NXT: zakres = systemy biblioteki → `plan()` (emulator samodzielny według `STANDALONE_PREF`, inaczej RetroArch + rdzeń;
  Amiga + capsimg) + rdzenie alternatywne + wszystkie rdzenie buildbota. Tu: brak — rodzaj `emu_check` jest, obsługi
  nie ma, serwer nie pobiera nic. Decyzja 2026-12-21: tylko potrzebne (bez „wszystkich rdzeni buildbota”).
- NXT `latest()`: GitHub `releases/latest` (pre-release dla PCSX2 — decyzja: tylko release), tagi kroczące → data;
  Dolphin z tagów + CDN; Eden ze strony; RetroArch buildbot stable; rdzenie nightly (wersja = data pliku z HEAD).
  Decyzja: RetroArch i rdzenie nightly.
- NXT `_build`: pobranie, rozpakowanie (`strip_root`, SFX MAME), info.zip RetroArcha, pliki `keep`, `portable`,
  wersje trzymane („hold”), sprzątanie starych.
Zakres 6b-8b (serwer, bez pakowania — to 6b-8c):
- `needed_items(db, catalog)`: systemy z `rom_variants` → `system_defaults` (wybór o najwyższym priorytecie: emulator
  samodzielny albo rdzeń) + wszystkie rdzenie z `cores.json` dla tych systemów (alternatywy); RetroArch, gdy potrzebny
  jakikolwiek rdzeń.
- `ReleaseSource`: najnowsze wydanie pozycji wg `source_type` — `github_release` (`releases/latest`, zasób wg
  `asset_regex`, `digest` SHA-256 z API), `buildbot_nightly` (RetroArch: `RetroArch.7z`; rdzeń:
  `<rdzeń>_libretro.dll.zip`, wersja = data `Last-Modified`), `dolphin_cdn`, `eden_page`. Klient HTTPS z allowlistą
  hostów ADR 0004 (+ dopisek 2026-12-21).
- Zadanie `emu_check` (ręczne i okresowe co `emu.check_interval` godzin): dla pozycji z nową wersją — pobranie zasobu do
  magazynu (`send_to_file`, limit rozmiaru), SHA-256 (zgodność z `digest` GitHuba albo `tofu_pinned`),
  `evaluate_release` + `record_emulator_release` (ta sama wersja, inny skrót → `rejected`). Log jak GOG.
Czego NIE dotyka: rozpakowania i pakietów `emu:`/`core:` (6b-8c), klienta, panelu (6b-9).

**Wykonanie (2026-12-22):**
- Wybór emulatora samodzielnego jak NXT `STANDALONE_PREF`: `plats` w `emulators.json` → `system_defaults` (`emu:<id>`,
  priorytet przed rdzeniami) — ta sama tabela dla pobierania na serwerze i uruchamiania gry (`resolve_game_runtime`).
- `release_source`: `needed_items`, odczyt GitHub / Dolphin / Eden / buildbot (RetroArch nightly w
  `nightly/windows/x86_64/`, rdzenie w `.../latest/` — sprawdzone 2026-12-22).
- `emu_check` (`check_item`, jedna pozycja na krok, sieć bez blokady bazy, log `es-server: emulator …`), zadanie
  okresowe raz na dobę (jak `gc`; `emu.check_interval` — do podpięcia w 6b-9), paczki w `<data_dir>\emu\downloads`.
- Allowlista: jedna lista `emu_allowed_hosts` (sprawdzanie i klient HTTPS) + `release-assets.githubusercontent.com`.
- Rdzenie: wersja i paczka bez wpisu w bazie (tabela wydań tylko dla emulatorów) — wpis w 6b-8c razem z pakietami.
- Testy: `ctest -L fast` 769/769 (nowe: odczyt źródeł, `needed_items` na prawdziwych katalogach, `check_item` z
  atrapą sieci — digest, ponowna kontrola bez pobierania, zły skrót odrzucony, rdzeń); clang-tidy bez uwag.
- Zauważone poza zakresem: `systems.json` nie ma systemów Switch, 3DS i PS4 (NXT je miał) — Eden, Citron, Azahar,
  shadPS4 nie będą potrzebne, dopóki ich nie dodamy (do decyzji przy 6b-10).

### Plan: 5d-23 — baza serwera na osobnej macierzy (`db_dir`) (2026-12-22)

Propozycja użytkownika (2026-12-22): `E:\ES_DB` na serwerze to fizycznie inny RAID — baza ma tam pracować, żeby nie
dzieliła głowic z zapisem chunków. Decyzja: na stałe, bez kopiowania z powrotem (dwie kopie bazy = ryzyko rozjazdu).
- `es-server.json`: opcjonalne `db_dir` (ścieżka bezwzględna); brak = baza w `data_dir` jak dotąd. Reszta (`secrets.bin`,
  `tls`, `store`, `media`, `logs`) zostaje w `data_dir`.
- `Server::start`: pierwszy start z `db_dir`, gdy bazy tam nie ma, a jest w `data_dir` — przeniesienie (`server.sqlite`,
  `-wal`, `-shm`): kopie pod nazwą tymczasową, sprawdzenie rozmiaru, zmiana nazwy, usunięcie starych; komunikat
  w oknie i logu. Przerwanie przed końcem zostawia starą bazę.
Czego NIE dotyka: schematu, klienta, położenia pozostałych danych serwera.

**Wykonanie (2026-12-22):** testy `es_srv_main` 11/11 (nowe: `db_dir` w konfiguracji; przeniesienie istniejącej bazy z
zachowaniem `server_id`, bez plików tymczasowych, drugi start bez przenoszenia).

**Poprawki po przeglądzie (2026-12-22):** (1) `server.sqlite` dostawał nazwę docelową przed `-wal` — przerwanie między
nimi gubiło transakcje z dziennika (następny start widział gotową bazę bez WAL). Teraz `-wal` pierwszy, `server.sqlite`
ostatni; `-shm` nie jest przenoszony (SQLite odtwarza go z `-wal`). (2) Kopie zapisane na nośnik przed usunięciem starych.
(3) `run_clang_tidy.py` wypisuje w UTF-8: polska litera w uwadze kończyła skrypt wyjątkiem i ukrywała uwagę w CI.

### Plan: 5d-22 — pomiar czasu bazy w paczce pobierania (2026-12-22)

Gra z chunkami 2–8 KB po 5d-21: zapis pliku chunka spadł, ale „zapis w bazie” 10–21 ms na chunk i ~5 s niezmierzone
na paczkę (~450 chunków). Bez zmiany działania: linia `paczka` dostaje „transakcja” (sam zapis rekordów) i
„sprawdzenie w bazie” (zapytania przed pobraniem, czy chunk już jest).

### Plan: 5d-24 — limit czasu HTTPS liczony od ostatnich danych, nie od początku pobierania (2026-12-22)

Zgłoszenie: CI #172 (ASan) — „chunk ponad 16 MiB przez domyślne opcje sesji”: `odpowiedź: przekroczony czas`.
Przyczyna: jeden limit na połączenie, TLS, żądanie i całą treść. Klient ma 10 s (chunk 17 MiB wymaga ponad 14 Mb/s —
słabe Wi-Fi nie zainstaluje gry), klient publiczny 30 s (RetroArch ~250 MB z 6b-8b wymaga ok. 70 Mb/s), serwer 30 s
wspólne dla odczytu żądania, obsługi i wysyłki pliku.
Zmiana:
- `libs/net`: wspólne `read_response` dla `HttpsClient` i `PublicHttpsClient` — limit odnawiany po każdej porcji danych
  (brak danych przez `timeout` = błąd). Połączenie, TLS i wysłanie żądania: limit jak dotąd.
- `server/http`: limit wysyłki odnawiany przed odpowiedzią i przed każdym 1 MiB pliku.
Skutek uboczny: strona, która wysyła po trochu, może trzymać połączenie dłużej — ogranicza ją limit rozmiaru treści,
a na serwerze limit połączeń na adres.
Czego NIE dotyka: wartości limitów, ponowień, kanału zdarzeń (WebSocket ma własne limity).

**Wykonanie (2026-12-22):** `ctest -L fast` 767/767 (nowy: odpowiedź 2,4 s przy limicie 1,5 s przechodzi; cisza serwera
nadal kończy się błędem — istniejący test NET-001), clang-tidy bez uwag. Bez osobnego testu: klient publiczny (ten sam
`read_response`) i wolny odbiorca po stronie serwera.

### Plan: 5d-21 — chunk GOG zapisywany bez wymuszenia na nośnik (2026-12-22)

Log 2026-12-22 14:01–14:04: gra z chunkami 25–60 KB — 1–4 MB/s (paczka ~1000 chunków, 20–60 MB): zapis pliku chunka
z `FlushFileBuffers` + `MOVEFILE_WRITE_THROUGH` 26–58 ms na chunk (16 wątków na jednej macierzy HDD), rekord w bazie
7–9 ms (kolejka na dysku). Decyzja użytkownika: wariant A.
- `write_file_atomic` z `Durability::cached` (bez wymuszeń); `ContentStore::write_gog_chunk` — `cached`,
  `write_gog_file` (manifesty, stan pobierania) i reszta zapisów — jak dotąd z wymuszeniem.
- Bezpieczeństwo: nazwa = MD5, zlib z Adler-32, SHA-256 przy odczycie i w weryfikacji magazynu — chunk uszkodzony przy
  zaniku zasilania jest wykrywany i pobierany ponownie.
### Plan: 5d-20 — baza wczytana przed panelem i zadaniami (2026-12-22)

Prośba użytkownika (2026-12-22): po starcie panel administratora był przez chwilę pusty (pierwsze zapytania czytały
stronę po stronie z macierzy HDD, na którą już zapisywało pobieranie); panel ma się otworzyć dopiero, gdy wszystko jest
wczytane, a okno serwera ma o tym mówić.
- `Server::start`, po otwarciu bazy, przed usługami, wątkiem zadań i panelem: `warm_database` — plik bazy i dziennik WAL
  czytane po kolei (pamięć systemu), przegląd tabel chunków i indeksu `chunk_md5c_sha256` oraz `gog_products`
  (pamięć podręczna SQLite). W oknie i logu: „wczytuje baze danych (N MB) — czekaj, panel administratora uruchomi sie
  po wczytaniu” i „baza danych wczytana w X s”.
Czego NIE dotyka: schematu, kolejności migracji, klienta.

**Wykonanie (2026-12-22):** testy serwera 9/9 (nowy: komunikaty w kolejności przy starcie).
### Plan: 5d-19 — mniej pracy procesora przy skrótach plików, log innych zadań (2026-12-22)

Log po 5d-18 (i5-4570, 4 rdzenie bez SHA-NI): weryfikacja chunków na wątek spadła z 59 do 33 MB/s, ~2 rdzenie; każdy
bajt dwa razy rozpakowany i trzy razy przez SHA-256 (przy pobraniu i ponownie przy skrótach plików); 15 min przerwy
w logu bez żadnej linii (inne zadanie, prawdopodobnie dzienna synchronizacja). Decyzja użytkownika: punkty 1 i 3.
1. `hash_files`: plik z jednego chunka — skrót pliku = skrót chunka, bez odczytu; pozostałe chunki przez
   `ContentStore::read_chunk_data_trusted` (chunk GOG: tylko dekompresja i rozmiar, bez ponownego SHA-256 — sprawdzony
   przy zapisie; zła treść daje zły skrót pliku, który odrzuca klient i weryfikacja magazynu).
3. `JobExecutor`: linia w logu na koniec zadania, błąd albo krok ≥ 10 s (rodzaj, cel, faza, czas); pobieranie GOG
   bez zmian (własne linie).
Następny krok, jeśli to nie wystarczy: skrót pliku z danych w pamięci przy pobieraniu (bez drugiego odczytu).

**Wykonanie (2026-12-22):** `ctest -L fast` 764/764 (istniejące testy skrótów plików — także wielu chunków i okien —
bez zmian wyników).

### Plan: 5d-18 — pamięć podręczna bazy serwera 2 GiB (2026-12-22)

Log po 5d-17 (WAL, 1,4 h): zapis rekordów chunków nadal 30% czasu paczki, 42,5 ms na chunk; ten sam zapis na kopii
bazy (ramdysk) 0,2 ms. Baza 354 MB (1,08 mln chunków, trzy indeksy z losowym kluczem), pamięć podręczna 64 MiB —
hipoteza: każdy rekord czyta kilka stron z macierzy HDD, z której zapis chunków (~60 MB/s) wypycha bazę z pamięci
systemu. Decyzja użytkownika (24 GB RAM, nic innego na maszynie): `Server::start` — `cache_size` 2 GiB (limit, rośnie z
użyciem). Klient bez zmian (64 MiB z `open_and_migrate`).

### Plan: 5d-17 — baza serwera w trybie WAL (2026-12-22)

Log z nocy (12,6 h, 1485 GB, 240 gier): 33 MB/s na zegarze; zapis rekordów chunków 26% czasu paczki (24 ms na
chunk mimo jednej transakcji, 5d-13). Przyczyna: `Server::start` otwiera bazę przez `Database::open` + `migrate`
(od Etapu 3c-5a), z pominięciem `open_and_migrate` — baza użytkownika w trybie DELETE (nagłówek: wersja zapisu 1,
plik `server.sqlite-journal`), `synchronous=FULL`, pamięć podręczna ~2 MiB; ustawienia z 5d-14 nigdy nie działały na
serwerze. ARCHITECTURE i `open_and_migrate` zakładały WAL.
- `Server::start` → `infra::open_and_migrate` (tożsamość i wersja przed zmianą pliku, WAL, `synchronous=NORMAL`,
  64 MiB). Pierwszy start przełącza istniejącą bazę na WAL (trwale, w pliku).
- Test: po starcie nagłówek bazy w trybie WAL.
Skutek uboczny: plik bazy czytany z innego komputera (udział sieciowy) przy działającym serwerze nie widzi ostatnich
zmian (pliki `-wal`/`-shm`); kopia zapasowa — przy zatrzymanym serwerze.
Czego NIE dotyka: schematu, migracji, klienta (już WAL).
### Plan: limit testu wydajności ChunkSet 1 s → 2 s (2026-12-21)

Przy okazji (CI #164, ASan): testy klienta zapisywały pliki pod stałą nazwą w `%TEMP%` (`es-inno-lzma.exe`,
`es-inno-raw.exe`, `es-inno-bad.exe`, `es-exec-test`, `es-elevated-test`, `es-args-root`) — przypadki testowe ctest
idą równolegle w osobnych procesach i nadpisywały sobie pliki („plik używany przez inny proces”). Nazwy z losowym
sufiksem na proces.
Decyzja użytkownika (audyt 5d): test `Wydajnosc: ChunkSet kontra tabela SQLite` (1 mln wyszukiwań ≤ 1 s) dwa razy
losowo zatrzymał CI (1,01 s na runnerze; komputer deweloperski 0,34 s, ADR 0003). Limit 2 s. Czego NIE dotyka:
kodu ChunkSet, pozostałych limitów.
### Plan: 5d-16 — język z plikiem niedostępnym na CDN pomijany, gra gotowa (2026-12-21)

Log po 5d-15: Divinity 2 — `chunk 6b3d78…: HTTP 403 z gog-cdn.gcdn.co` we wszystkich rundach; chunk tylko w depocie
`de-DE` (`CharacterTemplates.dv2`). Serwer archiwizuje wszystkie języki (GogGui pobierał tylko wybrane, więc tego
depotu nie dotykał) — gra nigdy by się nie dokończyła. Decyzja użytkownika 2026-12-21: pominąć ten język, gra gotowa;
nadal archiwizować wszystkie języki.
- `Fetched::gone`: chunk, na który CDN we wszystkich rundach odpowiadał 403/404.
- `GogIngest::skip_language`: depoty jednego języka z tym chunkiem pomijane w tej wersji gry, o ile produkt ma inny
  język; depot wspólny (`*`), zależność albo jedyny język → bez pominięcia (ponowienie jak dotąd). Lista w punkcie
  kontrolnym `skipped_units`; paczka liczona jeszcze raz bez tych plików.
- `files.bin`: rekord rodzaju 2 (pominięty) — pozycje plików bez zmian; publikacja pomija jednostkę, log
  `wersja bez jezyka <kod>`.
Czego NIE dotyka: liczby połączeń, języków pozostałych depotów, ponownej próby pominiętego języka (przy nowej wersji gry
pobieranie zaczyna od nowa, więc spróbuje go znowu).

### Plan: 5d-15 — ponowienie chunka przy odmowie CDN i powód w logu (2026-12-21)

Zgłoszenie użytkownika (2026-12-21): pobieranie Divinity 2 przerwane komunikatem „GOG nie odpowiada albo odmówił
pobrania pliku” (16 połączeń od 5d-11). Przyczyna w kodzie: jedno nieudane zapytanie o chunk (inny kod niż 200 albo
błąd sieci) przerywa całą paczkę bez ponowienia, a kod HTTP i błąd są odrzucane — w logu nic (etap `chunks` nie
miał linii przy porażce).
- `ensure`: do `kChunkAttempts` = 3 rund po wszystkich adresach CDN, odstęp 0,5 s × runda; host spoza listy
  dozwolonych — bez ponawiania. Komunikat błędu: `chunk <md5>: HTTP <kod> z <host>` albo `sieć (<host>): <błąd>`.
- Porażka kroku `chunks` (ponowienie / błąd) — linia `etap chunks … — ponowienie: …` w logu.
Czego NIE dotyka: liczby połączeń (decyzja po logu z kodami), opóźnień ponowienia zadania (`job_retry_delay_ms`).
### Plan: 6b-8a — kontrakty pobierania emulatorów: enumy, migracja 0019, katalog NXT (2026-12-21)

Pierwsza część 6b-8 (ADR 0013: zmiana enumów i migracja osobno). Różnice EmustartNXT `emucatalog.py` ↔ EmuStart-New:
- emulatory: NXT 19 samodzielnych + RetroArch; tu 15 — brak Eden, Citron, Azahar, Xenia, shadPS4 (capsimg — w 6b-8c
  jako dodatek RetroArcha, `core:capsimg`);
- źródła: NXT GitHub (także pre-release PCSX2), Dolphin (tagi + CDN), Eden (strona), buildbot stable RetroArch,
  buildbot nightly rdzenie; tu tylko `github_release` i `buildbot_stable` (Dolphin błędnie jako GitHub — repo nie ma
  paczek).
Zmiana:
- `EmulatorFamily` + `eden`, `citron`, `azahar`, `xenia`, `shadps4`; `ReleaseSourceType` + `buildbot_nightly`,
  `dolphin_cdn`, `eden_page` (OpenAPI, `enums.md`).
- Migracja 0019: przebudowa `emulators` (CHECK z nową listą).
- `emulators.json` rev 2: 5 nowych pozycji (źródła i `keep` z NXT), RetroArch `buildbot_nightly`, Dolphin
  `dolphin_cdn`. ADR 0004: dopisek z decyzją 2026-12-21.

Czego NIE dotyka: pobierania (6b-8b/c), klienta (rozpoznaje rodziny po nazwie), `cores.json`.

**Wykonanie (2026-12-21):** `ctest -L fast` 760/760 + nowy test migracji 0019 (dane zostają, nowe rodziny i źródła
przechodzą CHECK, MAME nadal tylko ręcznie), katalog 20 emulatorów, linty bez uwag.
### Plan: 6b — pozostałe podetapy emulacji (2026-12-21, zaakceptowany)

Stan (inwentaryzacja 2026-12-21): serwer ma katalogi `systems/emulators/cores.json` (15 emulatorów), indeks ROM-ów
(szybki skan), `ReleaseVerifier`, `BiosStore`, API runtime (6b-6); klient ma `EmuConfig`/`EmuLauncher` (6b-7). Brakuje:
obsługi zadań `emu_check`/`emu_ingest` (rodzaje są, handlerów nie ma — serwer nie pobiera żadnego emulatora), pakietów
emulatorów i rdzeni, instalacji w kliencie, gier ROM w bibliotece klienta i ekranów w panelu. Wzorzec do przeniesienia
w całości: EmustartNXT `emucatalog.py`, `emustore.py`, `installer.py`, `bios.py`, `emuchoice.py`, `emupolicy.py` —
przed każdym podetapem pełna lista różnic NXT ↔ EmuStart-New w CHANGELOG.

Podetapy (każdy: osobny PR, testy, scalenie po zielonym CI):
- **6b-8 serwer: pobieranie emulatorów i rdzeni.** Źródła jak NXT `latest()`: GitHub Releases (także pre-release i tagi
  kroczące `latest`/`continuous` z datą), Dolphin (tagi GitHuba + CDN), Eden (strona wydań), RetroArch (buildbot
  stable), rdzenie (buildbot nightly, wersja = data pliku), capsimg. Katalog uzupełniony o Eden, Citron, Azahar, Xenia,
  shadPS4, capsimg. Rozpakowanie `es-extract`, `ReleaseVerifier` (ta sama wersja, inny skrót → `rejected`), pakiet
  w magazynie treści (`emu:<id>`, `core:<nazwa>`), pliki użytkownika (`keep`) nie w pakiecie, stare wersje sprzątane,
  wstrzymanie wersji (NXT `_hold`). Zakres pobierania jak NXT `needed`: tylko emulatory i rdzenie systemów obecnych
  w korzeniach ROM-ów (+ rdzenie zapasowe). Zadanie okresowe `emu.check_interval`; log etapów jak GOG.
- **6b-9 panel: Emulatory i BIOS.** Lista emulatorów i rdzeni (wersja, stan, rozmiar, źródło), „Sprawdź”, „Pobierz”,
  „Wstrzymaj wersję”; BIOS-y: wymagane per system, obecne / brak / zła suma.
- **6b-10 serwer: gry ROM w bibliotece klientów.** Gry z indeksu z platformą z `systems.json`, wariant domyślny
  (region, język), wybór wariantu per konto, grafiki i opisy później (Etap 7).
- **6b-11 klient: instalacja emulatorów i uruchamianie gier ROM.** `RuntimeProvisioner` (jak NXT `installer.plan_for`):
  emulator, rdzeń i BIOS z serwera, tryb przenośny, pliki użytkownika zachowane, kontrola miejsca, plik zablokowany
  (emulator działa) → czeka; „Graj” → `/games/{id}/runtime` → instalacja → `EmuLauncher` (`.m3u`, nakładka
  konfiguracji cofana po wyjściu); reguły stanów zapisu (ADR 0017).
- **6b-12 adaptery i sesja:** RetroArch, DuckStation, PCSX2 (potem reszta) — `save_locations`, `EmuSession`.

Decyzje użytkownika (2026-12-21): serwer pobiera tylko emulatory i rdzenie potrzebne systemom z korzeni ROM-ów (jak
NXT `needed`); emulatory samodzielne — wyłącznie wydania release (bez pre-release; NXT brał pre-release PCSX2);
RetroArch i rdzenie — nightly z buildbota (nie stable); katalog uzupełniony o pozycje z NXT (pełny port); kolejność
podetapów jak wyżej, realizacja bez czekania, zatrzymanie tylko przy decyzjach.

Czego NIE dotyka: GOG, Steam (6a), grafik i opisów gier ROM (Etap 7), formatu magazynu treści.
### Plan: audyt Etapu 5d (PR #140–#157) — poprawki (2026-12-21)

Audyt kamienia milowego 5d: synchronizacja (fazy, wznawianie, 8 wątków `DbLock::parallel`, odświeżanie tokenu
— jedno naraz), pobieranie (paczki, skróty w tle, okna, zapis paczki, `secure_link` bez blokady bazy), weryfikacja
czekająca na pobieranie, harmonogram i czyszczenie historii, log w plikach (kolejność zniszczenia, wątki), panel
(sortowanie, `shown`), migracje 0017–0018.
- Potwierdzone, naprawione: `GogStore::reingest` (naprawa ręczna i po weryfikacji magazynu) zostawiał plan
  „0 do pobrania” z `finish_ingest` — Aktualizacje pokazywały naprawianą grę jako „na dysku (0 B)”. Teraz plan
  nieznany (NULL) do następnego sprawdzenia, w tej samej transakcji.
- Do decyzji użytkownika (bez zmian): test wydajności `ChunkSet kontra SQLite` (limit 1,0 s, w CI 1,01 s) —
  dwa losowe niepowodzenia CI 2026-12-21; wstrzymane pobieranie (`paused`) zatrzymuje też weryfikację magazynu
  (jak `gc`).

**Wykonanie (2026-12-21):** `ctest -L fast` 760/760 (test 5d-10 rozszerzony o naprawę), clang-tidy i linty bez uwag.
### Plan: 5d-14 — pamięć podręczna SQLite i szybsze skróty plików przy pobieraniu GOG (2026-12-21)

Pomiar po 5d-13 (log 19:36–20:35, 156 GB, 28 gier): paczki 58 MB/s, na zegarze nadal 44 MB/s — czekanie na skróty
poprzedniej paczki urosło do 386 s (~11%), zapis w bazie nadal 15% czasu paczki (13,9 ms na rekord w jednej
transakcji). Decyzja użytkownika: oba punkty.
- `open_and_migrate`: `PRAGMA cache_size = -65536` (64 MiB zamiast ~2 MiB) — strony tabel chunków w pamięci zamiast
  czytania z macierzy HDD zajętej zapisem.
- `hash_files`: okno chunków N+1 czytane w tle, gdy liczą się skróty okna N; pliki jednego okna liczone równolegle
  (każdy plik po kolei); okno 32 zamiast 64 — ta sama pamięć przy dwóch oknach.

Czego NIE dotyka: wyniku skrótów (`files.bin` bez zmian), kolejności paczek, liczby wątków odczytu.

**Wykonanie (2026-12-21):** `ctest -L fast` 761/761 (nowy test: plik ze 100 chunkami w kilku oknach — skrót całego
pliku; istniejący test ~2100 plików w wielu oknach bez zmian), clang-tidy i linty bez uwag. Efekt — w logu po wdrożeniu.

### Plan: 5d-13 — rekordy chunków paczki w jednej transakcji (2026-12-21)

Pomiar 5d-12 (log serwera, 6 paczek, 142 s): pobieranie równoległe 70%, **zapis w bazie 23%** (30–42 ms na chunk,
osobna transakcja na każdy), `secure_link` 2%, czekanie na blokadę bazy 0%. W tym czasie 16 wątków stoi.
- `ContentStore::record_gog_chunks(span, verified_at)`: cała paczka w jednej transakcji, zapytania przygotowane raz;
  `record_gog_chunk` = paczka z jednego chunka (jedna reguła zapisu).
- Pobieranie v2 (`ensure`) i v1: zapis paczki zamiast pętli po chunkach.

Czego NIE dotyka: treści rekordów, kolejności (najpierw plik chunka na dysku, potem rekord), weryfikacji.

**Wykonanie (2026-12-21):** `ctest -L fast` 760/760 (nowy test: paczka trzech chunków, powtórny zapis, pusta lista),
clang-tidy `content_store.cpp`, linty bez uwag. Efekt na prędkości — do zobaczenia w logu (`zapis w bazie`).

### Plan: 5d-12 — rozbicie czasu paczki pobierania w logu (2026-12-21)

Pomiar po 5d-11 (16 połączeń): ~55 MB/s przy łączu 870 Mb/s (~108 MB/s); wątki zajęte tylko w 60–73% w dużych
paczkach, w małych 3–37% — stały narzut kilku sekund na paczkę (np. 8 chunków, 24 MB w 4,2 s). Przed zmianą trzeba
wiedzieć, gdzie: linia `paczka` dostaje czasy zegarowe — `link` (secure_link do GOG), `rownolegle` (pobieranie),
`czekanie na baze` (powrót blokady bazy po fazie równoległej, gdy inne zadania jej używają), `zapis w bazie`
(rekordy chunków). Bez zmiany działania.

### Plan: 5d-11 — 16 połączeń pobierania GOG i log etapów gry (2026-12-21)

Pomiar z logu serwera (2026-12-21, 73 min, 150 GB, 26 gier): średnio 42 MB/s; czas wątków — sieć ~79%,
weryfikacja ~14%, zapis ~8%; gry z chunkami ~200–400 KB (Atlantis 1–3) tylko 9–15 MB/s, z chunkami ~5–7 MB
47–59 MB/s — przy małych chunkach połączenia czekają na odpowiedź CDN; między grami ~12 min (25 przejść, do 268 s),
bez opisu w logu. Decyzja użytkownika: A i B.
- A: `GogIngest::kParallel` 8 → 16 (połączenia CDN jednej gry, także limit klienta CDN); odczyt chunków do skrótów
  plików bez zmiany — osobne `kHashWorkers = 8`.
- B: linia w logu dla każdego kroku pobierania poza paczkami — `etap start|v1|extras|finish|grafiki <s>`, z
  „gra gotowa” / „ponowienie: …” / „błąd: …”; grafiki gry na początku pobierania mierzone osobno.

Czego NIE dotyka: formatu paczek, weryfikacji, synchronizacji (`GogSync::kWorkers`), zapisu na dysk.

**Wykonanie (2026-12-21):** `ctest -L fast` 757/757, clang-tidy `gog_ingest.cpp` i linty bez uwag. Nie sprawdzono:
reakcji CDN GOG na 16 połączeń (do zobaczenia w logu po wdrożeniu).
### Plan: 5d-10 — „Do pobrania” po pobraniu gry (2026-12-21)

Zgłoszenie użytkownika (2026-12-21, zrzut Aktualizacji): pobrane gry („aktualna”, właściwy build) dalej pokazują
„Do pobrania” sprzed pobrania (np. 21,2 GB). Przyczyna: plan (`plan_download_bytes`, `plan_reused_bytes`) zapisuje
tylko sprawdzenie / synchronizacja (`GogStore::set_plan`); koniec pobierania (`GogStore::finish_ingest`) go nie
zmienia, więc liczby są stare aż do następnej synchronizacji.
- `finish_ingest` (wspólny koniec każdego pobrania: ręczne, „POBIERZ (N)”, automatyczne): plan = 0 do pobrania,
  całość ponownie użyta.
- Migracja 0018: to samo jednorazowo dla gier już pobranych (bieżący build `ingested`).

Czego NIE dotyka: wyliczania planu przy synchronizacji, panelu (wiersz bierze liczby z serwera), planów innych gier
(chunki współdzielone z właśnie pobraną grą — przeliczenie przy następnej synchronizacji).

**Wykonanie (2026-12-21):** `ctest -L fast` 758/758 (nowe: plan po pobraniu 0 / całość; migracja 0018 zmienia tylko
gry z pobranym bieżącym buildem). Nie sprawdzono migracji na bazie użytkownika.

### Plan: 5d-8 — log serwera w plikach (2026-12-21)

Prośba użytkownika (2026-12-21): serwer na innej maszynie, okno konsoli widać tylko przez KVM (bez kopiowania
tekstu) — komunikaty serwera mają trafiać do pliku. Nowy plik przy każdym starcie i co 24 h pracy; stare pliki
zostają. Dziś `std::cerr` (pomiar pobierania, błędy GOG, zatrzymywanie) idzie tylko do konsoli.
- `LogTee` (`server/main`): kopia `std::cerr` do `<server_data>\logs\es-server_RRRR-MM-DD_GG-MM-SS.log`, każda
  linia z datą i godziną (czas lokalny); konsola bez zmian. Po 24 h pracy następna linia idzie do nowego pliku.
  Zapis pod blokadą (komunikaty z wielu wątków), plik opróżniany po każdej linii.
- Linie startowe (wersja, `server_id`, nasłuch) także do pliku; linia stanu z animacją — tylko w konsoli.
- Nie da się otworzyć pliku → jeden komunikat w konsoli, serwer działa dalej bez logu.

Czego NIE dotyka: komunikatów panelu (`es-server-ui.log`), formatu komunikatów, usuwania starych logów (zostają
wszystkie — decyzja użytkownika).

**Wykonanie (2026-12-21):** `ctest -L fast` 757/757 (nowy test `LogTee`: konsola bez zmian, czas na początku linii,
nowy plik po 24 h, stary zostaje, `note` tylko do pliku, przywrócenie bufora); clang-tidy `log_file.cpp` i linty bez
uwag. Próba na procesie (release, `--headless`, dane w katalogu tymczasowym): plik
`logs\es-server_2026-12-21_15-49-26.log` z liniami startowymi i komunikatem `std::cerr`. Nie sprawdzono zmiany pliku
po 24 h na działającym serwerze (tylko test z zegarem).
### Plan: 5d-9 — jednostki i opisy ustawień w panelu (2026-12-21)

Prośba użytkownika (2026-12-21): w Ustawieniach nie widać, czy liczba to dni, czy godziny (`gog.check_interval` w
dniach, `gog.library_refresh_interval` w godzinach itd.; panel pokazuje tylko klucz, wartość i zakres).
- `api::SettingSpec`: pola `unit` (dni / godziny / liczba / tryb) i `text` (krótki opis po polsku) — jedno źródło
  w `libs/api`, obok zakresów.
- Panel, Ustawienia: kolumny „Opis” i „Jednostka”; `es-admin-cli settings`: jednostka przy wartości.

Czego NIE dotyka: kluczy, zakresów, wartości domyślnych, kontraktu HTTP (`Settings` bez zmian).

**Wykonanie (2026-12-21):** `ctest -L fast` 752/752 (nowe: każde ustawienie ma jednostkę i opis), linty bez uwag. Nie
sprawdzono wyglądu kolumn w uruchomionym panelu.

### Plan: 5d-7 — harmonogram i kolejność GOG, sortowanie tabel panelu (2026-12-21)

Zgłoszenia użytkownika (2026-12-21): po synchronizacji „następne okresowe sprawdzanie za 5 minut”; po starcie
serwera od razu odświeżanie listy i sprawdzanie magazynu, które czyta wszystkie chunki; pobieranie gier w losowej
kolejności; brak sortowania tabel. Przyczyny (kod na `main`, baza użytkownika — kopia):
1. `ContentStore::record_gog_chunk` zapisuje chunk bez `verified_at`, choć ingest sprawdził MD5 i rozmiar przy
   pobraniu (59 169 z 66 889 chunków z NULL) → `gog_verify` czyta z dysku wszystko, co właśnie pobrano.
2. Faza `plan` synchronizacji (5d-1) sprawdza buildy wszystkich gier, ale nie przesuwa `next_check_at` → okresowe
   `gog_check` sprawdzają gry jeszcze raz według starych terminów.
3. `gog_verify` ustępuje tylko wysyłce do klientów i opóźnieniu dysku, nie pobieraniu GOG (HDD: oba spowalniają).
4. „Wyczyść zakończone” (`JobStore::purge_finished`) kasuje historię, z której harmonogram liczy ostatnie
   wykonanie (`last_finished`) → po starcie `gog_library_refresh`, `gog_verify` i `gc` od razu.
5. `DataTable` nie sortuje.
6. Kolejka pobierania GOG idzie po numerze produktu (`owned_games`, `waiting_new`: `ORDER BY product_id`).

Zmiana:
1. `record_gog_chunk(chunk, verified_at)` — każdy wywołujący (CDN v2, plik z magazynu, v1 `main.bin`) sprawdził
   treść, więc podaje „teraz”.
2. Po sprawdzeniu gry w fazie `plan` następne sprawdzenie = teraz + `gog.check_interval` (ta sama reguła co ręczne
   „sprawdź”, jedna funkcja `next_check_after`).
3. `gog_verify` czeka (jak przy wysyłce), gdy trwa `gog_ingest` (`JobStore::any_active`, jak `gc`).
4. `purge_finished` zostawia ostatnie zakończone zadanie każdego rodzaju bez celu (`target = ''`: zadania okresowe).
5. `DataTable`: klik w nagłówek sortuje rosnąco / malejąco (strzałka w nagłówku); kolumna może podać `sortBy`
   (liczba, np. bajty zamiast tekstu „1.2 GB”). Aktualizacje: „POBIERZ (N)” w kolejności widocznej w tabeli.
6. `owned_games` i `waiting_new` po tytule (bez wielkości liter, potem numer); punkt kontrolny faz `plan`/`media` —
   pozycja ostatniej gry w tej kolejności; gry jednej paczki trafiają do kolejki w kolejności tytułów.

7. (zgłoszenie 2026-12-21 po wdrożeniu) GOG podaje teraz meta buildu Cyberpunka na `gog-cdn-cp77.gcdn.co` (nie
   `*.gog.com`) → „niepoprawny adres meta buildu”, a faza `plan` synchronizacji nie liczy planu (host spoza listy CDN).
   Wspólna `v2_meta_url` (`gog_cdn`): sprawdza tylko ścieżkę `/content-system/v2/meta/ab/cd/<skrót>`, host
   dowolny — plik i tak pobierany ze stałego `gog-cdn-fastly.gog.com` (jak GogGui); używają jej pobieranie i
   synchronizacja; zdublowana stała `kGogMetaBase` usunięta.

Czego NIE dotyka: formatu magazynu, sposobu weryfikacji chunków, okresów harmonogramu, zadań z celem (np.
`gog_check` gry) przy czyszczeniu — te znikają jak dotąd.

**Wykonanie (2026-12-21):** przy pkt 2 wyszła druga przyczyna: `library_done` → `reslot` nadawał nowym grom
(pierwsza synchronizacja) termin slotu w ciągu tygodnia i nadpisywał przesunięcie — sloty nowych gier nadawane teraz na
początku fazy `plan`. Pkt 6: `owned_games_by_title` usunięte (po zmianie identyczne z `owned_games`). `ctest -L fast`
755/755 (nowe: czyszczenie zostawia ostatnie zadania okresowe; synchronizacja przesuwa termin o 7 dni; kolejność
tytułów; weryfikacja czeka na pobieranie; QML: sortowanie nagłówkiem i rozmiar po bajtach; zmienione: test
weryfikacji — chunki sprawdzone przy pobraniu wracają po `gog.verify_interval`, test zdarzeń i panelu — czyszczenie
zostawia ostatnie `gc`). Linty i clang-format bez uwag. Nie sprawdzono na bazie użytkownika: chunki pobrane przed
zmianą (59 169 z `verified_at` NULL) przejdą jednorazową weryfikację przy najbliższym `gog_verify`.
### Plan: 5d-6 — szybsze pobieranie GOG na macierzy HDD (2026-12-21)

Zgłoszenie użytkownika: przy łączu 1 Gb/s pobieranie gry GOG zaczyna od ponad 70 MB/s, spada do 40, potem do ok.
20 MB/s; magazyn leży na macierzy 4 × HDD 7200 rpm (striping). Przyczyny widoczne w kodzie (`main`, nie zmierzone):
- `write_file_atomic` przy każdym chunku: `FlushFileBuffers` i `MoveFileEx(WRITE_THROUGH)` — dwa wymuszone zapisy na
  talerze na chunk (chunk to osobny plik, zwykle ≤ 1 MiB).
- Od drugiej paczki (≤ 1 GB) skróty SHA-256 plików poprzedniej paczki liczą się w tle (`pending_`, `hash_files`):
  ponowny odczyt całej paczki z dysku w 8 wątkach w tym samym czasie, co zapis następnej — to pasuje do spadku po
  pierwszej paczce.
- Połączenia nie są przyczyną: keep-alive na CDN działa od 5a (8 połączeń jednej gry, TLS tylko przy zmianie gry).

Krok 1 (zaakceptowany 2026-12-21) — pomiar, bez zmiany działania: po każdej paczce jedna linia w oknie serwera
(`es-server: GOG <gra>: paczka …`) — chunki, MB, czas paczki, MB/s, suma czasów wątków na sieć, weryfikację i zapis,
oraz czas liczenia skrótów poprzedniej paczki i czy nachodził na pobieranie.

Krok 2 (do akceptacji po pomiarze) — warianty:
- A: zapis chunka GOG bez wymuszeń (zwykły zapis i zmiana nazwy). Bezpieczne, bo nazwa chunka to jego MD5, a odczyt
  chunka go sprawdza; uszkodzony po zaniku prądu chunk wychodzi przy weryfikacji magazynu i jest pobierany ponownie.
- B: skróty SHA-256 plików liczone z danych w pamięci przy pobieraniu (bez ponownego odczytu z dysku).

Czego NIE dotyka: formatu magazynu, liczby połączeń, klienta, zapisu innych plików (`write_file_atomic` dla
certyfikatów, `archive.json`, treści serwera zostaje z wymuszeniem).

### Plan: 5d-5 — usunięcie przejmowania archiwum GogGui (2026-12-21)

Decyzja użytkownika (2026-12-21): magazyn GogGui nie będzie przejmowany — biblioteka GOG zaczyna od zera, gry
pobiera serwer. Kod przejęcia (5b-2, 5b-3) jest martwy i komplikuje magazyn, panel i API.
- Serwer: moduł `server/gog_adopt` (przejęcie, kopia i statystyki archiwum z narzędziami), `GogAdoptionStore`,
  trasy `/admin/gog/adopt`, zadanie `gog_adopt`, bramka `GogIngest::set_gate` (wstrzymywała pobieranie w trakcie
  przejęcia), anulowanie dziennika przejęcia w `JobStore`, `adopt` w `AdminDispatcher`.
- API: `ServerJobKind::gog_adopt`, `ReleaseSourceType::gog_adopt`, `ServerFeature::gog_adopt`, enumy
  `GogAdoptPhase` i `ImportRecordState`, DTO `GogAdoptRequest/Counts/Status`, pole `LibraryRoot.adopted`, ustawienie
  `gog.adopt_io_threads`.
- Baza: migracja 0017 — `DROP TABLE adopt_records, gog_adoption`, `library_roots.adopted_at`, zadania `gog_adopt` i
  ustawienie `gog.adopt_io_threads` usunięte.
- Panel: przycisk „PRZEJMIJ” i stan przejęcia w Bibliotece, `AdminClient::start_gog_adopt/gog_adopt_status`.
- `es-server.lock` w magazynie GOG zakładał tylko przejęty magazyn; magazyn zakładany przy POBIERZ go nie miał — bez
  zmian w zachowaniu.

Czego NIE dotyka: magazynu GOG i pobierania (poza usunięciem bramki), formatu `archive.json` magazynu serwera,
dokumentów historycznych `docs/etap0` i ADR (zostają jako zapis decyzji z dopiskiem).

**Wykonanie (2026-12-21):** `ctest -L fast` 750/750 (usunięte testy przejęcia; `openapi_enums` zgodne z
`openapi.yaml` i `enums.md` po usunięciu enumów), QML 55/55, linty bez uwag. Migracja 0017 sprawdzona tylko testami
na bazie w pamięci, nie na bazie serwera użytkownika.
### Decyzja: Steam bez instalacji i usuwania gier (2026-12-21)

Decyzja użytkownika (2026-12-21): pełne wsparcie Steam znika, chyba że gry dałoby się instalować i usuwać z programu
bez okna Steam. Sprawdzone: nie da się — `steam://install/<appid>` i `steam://uninstall/<appid>` zawsze otwierają
okno Steam; ciche pobieranie ma tylko SteamCMD, które wymaga osobnego logowania (hasło, Steam Guard), wylogowuje
działający klient Steam i trzyma gry poza biblioteką Steam. Zostaje wariant okrojony (Etap 6a w
`docs/plan/ETAPY.md`): klient pokazuje gry zainstalowane w Steam na tym komputerze i uruchamia je przez
`steam://rungameid/<appid>` (jak PyLinksWeb); instalacja i odinstalowanie — w Steam. Wypisane: posiadane gry per
konto, metadane, grafiki i opisy Steam po stronie serwera. Kod Steam jeszcze nie powstał, więc nic nie jest usuwane
z kodu; `GameSource::steam` i pole SteamID64 kont zostają do decyzji przy realizacji 6a.
Rozważone i odrzucone (2026-12-21): archiwum gier Steam na serwerze (logowanie kodem QR jak SteamKit2/DepotDownloader,
pobieranie depotów, instalacja przez dopisanie `appmanifest`) — brak miejsca na gry Steam; zostaje wariant okrojony.

### Plan: 5d-4 — okno serwera pokazuje, co serwer robi (2026-12-21)

Zgłoszenie użytkownika: po zamknięciu panelu serwer długo pokazuje tylko „zatrzymywanie” i nie wiadomo, czy
pracuje. Przyczyna: zamknięcie czeka na koniec bieżącego kroku zadania (np. paczka pobierania GOG do 1 GB), a okno
serwera nic o tym nie mówi. Decyzja użytkownika: bez przerywania paczek; serwer ma mówić, co robi, z animacją.
- `ActivityBoard` w `JobExecutor`: rodzaj, cel, faza i postęp bieżącego kroku (z `JobContext::set_progress`);
  `Server::activity_text()`.
- Okno serwera (konsola): linia stanu z obracającą się kreską `|/-\` co 250 ms — „Pobieranie gry GOG 1207664663 —
  dane 37%”, „bezczynny”; przy zamykaniu „zatrzymywanie — czekam na koniec kroku: …”, na końcu „zatrzymany”.
- Opisy rodzajów i faz zadań w jednym miejscu (`es/api/job_text.hpp`), używane przez panel i okno serwera.

Czego NIE dotyka: długości kroków zadań, panelu poza źródłem opisów, logów (linia stanu tylko na konsoli; przy
wyjściu do pliku lub potoku jej nie ma).

**Wykonanie (2026-12-21):** `ctest -L fast` 764/765 (nowy test `activity`; jedyny błąd: przejęcie GogGui tylko
lokalnie — ramdysk), QML 56/56, linty bez uwag. Nie sprawdzono na żywo wyglądu linii w oknie serwera.
### Plan: 5d-2 — grafika GOG pobierana raz (2026-12-21)

Zgłoszenie użytkownika: czy grafiki GOG nie są pobierane dwa razy. Są: synchronizacja zapisuje grafiki
niepobranej gry (`prefetch_media`, `gog_media`), a przy pierwszym pobraniu gry `GogLibrary::fetch_image` widzi ten
sam adres, ale gra nie ma jeszcze grafiki domyślnej — i pobiera oraz dekoduje ją ponownie (`add` tylko nie
duplikował treści w magazynie).
- `GogStore::media_ref` (adres, `media.id`, skrót) zamiast `media_url`; przy tym samym adresie gra dostaje zapisaną
  grafikę przez `MediaStore::link` (domyślna), okładka — jej skrót, bez sieci i `es-imgdec`.

Czego NIE dotyka: grafik z innym adresem (nowa wersja grafiki w GOG — pobierana jak dotąd), grafik ręcznych,
klienta.

**Wykonanie (2026-12-21):** test `GogLibrary` (synchronizacja → pierwsze pobranie gry: 3 pobrania grafik, nie 6),
`ctest -L fast` 763/764 (jedyny błąd: przejęcie GogGui tylko lokalnie — katalog tymczasowy na innym dysku).
### Plan: 5d-3 — „wyłącz auto-pobieranie” naprawdę wyłącza (2026-12-21)

Zgłoszenie użytkownika: po „WYŁĄCZ AUTO-POBIERANIE” przycisk znika, a gry dalej dostają zadania pobierania;
anulowana kolejka zaraz się zapełnia. Przyczyna: ręczne POBIERZ (także zbiorcze „POBIERZ (N)”) zapisuje grze
wybór `always`, a `GogSync::auto_ingest` stawiał ten wybór przed trybem `gog.auto_download` — każde sprawdzenie
(okresowe, synchronizacja) i `apply_auto_download` kolejkowały pobranie mimo trybu 0.
- `auto_ingest`: tryb 0 zwraca `false` zawsze (także dla `always`); ręczne POBIERZ dalej pobiera (droga
  `kDownloadCheckPriority` i bezpośrednie `gog_ingest`).
- Aktualizacje: przycisk jest przełącznikiem „WYŁĄCZ / WŁĄCZ AUTO-POBIERANIE” zamiast znikać.

Czego NIE dotyka: trybów 1 i 2 (wybór `always`/`never` działa jak dotąd), naprawy uszkodzonych chunków przez
`gog_verify`, zadań już trwających (anulowanie kolejki działa i się nie zapełnia).

### Plan: 5d-1 — synchronizacja GOG jak w GogGui, dwa przyciski w Aktualizacjach (2026-12-21)

Zgłoszenie użytkownika: synchronizacja ~950 pozycji trwa kilkadziesiąt minut (GogGui: kilka), same grafiki ~30
min; po „Pobierz” rusza sprawdzanie magazynu (pustego) zamiast pobierania; okno Aktualizacji długo puste;
„Wykonaj plan (583)” nie zna rozmiarów. Przyczyny (kod na `main`):
- `server.cpp`: klient HTTPS GOG z `min_interval` 1 s na host (T-51), grafiki 250 ms; `GogSync::library_refresh`
  pobiera dane gier po jednej (paczki po 10), grafiki po jednej i ustępuje każdemu innemu zadaniu (`kMediaYieldMs`).
- Synchronizacja nie pobiera buildów ani manifestów: robi to osobne `gog_check` na grę (1 zapytanie/s), więc plan
  aktualizacji powstaje dopiero po drugim, długim przebiegu.
- `UpdatesPage.qml`: przycisk „POBIERZ” woła `gogVerify` (weryfikacja magazynu), nie pobieranie — błąd scalony w
  PR #140; „Sprawdź wszystkie gry” najpierw kolejkuje `gog_verify` także przy pustym magazynie.

Zmiana (wzór: GogGui `_sync_all_worker`, 8 wątków `_GOG_FETCH_WORKERS`):
- `DbLock::parallel`: praca dla wielu gier w 8 wątkach; każdy bierze blokadę bazy, a sieć (jak dotąd) idzie bez
  niej (`DbLock::unlocked`), więc zapytania biegną równolegle, a zapisy do bazy po kolei.
- Synchronizacja („SPRAWDŹ AKTUALIZACJE”): lista gier → dane gier → buildy i plan pobierania (manifesty, rozmiar
  do pobrania i ponownie użyty — ta sama funkcja co `gog_check`) → grafiki; każda faza w paczkach, 8 wątków, bez
  ustępowania innym zadaniom poza granicą paczki. Bez sztucznych odstępów między zapytaniami (T-51 zastąpione
  zachowaniem GogGui); 429/5xx od GOG → ponowienie paczki z opóźnieniem zadania.
- „POBIERZ” = pobranie wszystkich gier z planu (albo jednej z wiersza) z już policzonego buildu, bez ponownego
  sprawdzenia.
- Panel: w Aktualizacjach tylko „SPRAWDŹ AKTUALIZACJE”, „POBIERZ (N)”, „PRZERWIJ”, auto-pobieranie; znikają
  „WYKONAJ PLAN”, „SPRAWDŹ WSZYSTKIE GRY”, „WERYFIKUJ MAGAZYN”, „SPRAWDŹ” w wierszu; na stronie GOG znikają
  „SYNCHRONIZUJ LISTĘ” i „SPRAWDŹ BUILDY”; w Grach GOG „SPRAWDŹ BUILD”. Ręczne „sprawdź wszystko” nie kolejkuje
  już weryfikacji magazynu (zostaje okresowa).

Czego NIE dotyka: pobierania chunków (`gog_ingest`), formatu magazynu, klienta, harmonogramu okresowego (poza tym,
że synchronizacja ustawia następne sprawdzenia), przejmowania magazynu GogGui (osobny PR: usunięcie).

**Wykonanie (2026-12-21):** `ctest -L fast` 764/764 (nowe: `DbLock::parallel` — każdy element raz, praca pod
blokadą po kolei, sieć równolegle; zmienione: synchronizacja kończy fazą `plan`, grafiki bez ustępowania innym
zadaniom, akcje gry z buildem znanym z synchronizacji), testy QML 56/56 (nowe przyciski Aktualizacji i GOG), linty
bez uwag, clang-tidy na `gog_sync.cpp` bez uwag (`server.cpp:152` — uwaga istniejąca na `main`). Nie sprawdzono:
czasu synchronizacji na prawdziwym koncie GOG (~950 produktów) ani reakcji GOG na 8 równoległych zapytań (429).
### Plan: 6b-5 — indeksowanie ROM-ów bez sum kontrolnych (2026-12-21)

Decyzja użytkownika (2026-12-21): ROM-y w korzeniach są już sprawdzone narzędziem do DAT (RomManager), a EmustartNXT
i stary EmuStart rozpoznawały wersje, płyty, duplikaty i tłumaczenia po nazwach, bez sum i bez DAT. Czytanie ~7 TB
na sumy nic tu nie daje.
- `rom_index`: jeden korzeń na krok zadania — szybki skan (listing katalogów, gry, systemy, hardlinki), bez fazy sum
  kontrolnych; `hash_root_batch` usunięte. Obiekty zostają `changed` bez sum.
- Sumy jednego pliku — przy jego pierwszym pobraniu przez klienta (część „serwowanie ROM-ów” etapu 6b, jeszcze
  niezrobiona). DatIndex/RDB wypisane z planu 6b (`docs/plan/ETAPY.md`).
- Panel: znika faza „sumy kontrolne” w postępie indeksowania.

Czego NIE dotyka: reguł rozpoznawania gier i systemów (6b-4), hardlinków, `hash_file_once` (zostaje do serwowania),
GOG, klienta. Ryzyko: plik zmieniony bez zmiany daty i rozmiaru nie zostanie wykryty przy skanie.

**Wykonanie (2026-12-21):** `ctest -L fast` 763/764 — jedyny błąd to `AdminClient: przejecie archiwum GogGui` tylko
lokalnie (katalog tymczasowy na innym dysku niż dane serwera; przejęcie wymaga jednego woluminu), w CI przechodzi;
test skanu: bez sum, hardlink jednym obiektem; QML 56/56; linty bez uwag. Nie sprawdzono na `E:\EMU_ROMS`.

### Plan: 6b-4 — szybki skan ROM-ów jak w EmustartNXT, sumy w tle, zamykanie serwera (2026-12-20)

Zgłoszenie użytkownika: indeksowanie `ROMS\ROMS` (44 447 plików, ~7 TB) trwa 2 dni, panel pokazuje „0,0 MB z
0,0 MB”, inne zadania (GOG) stoją w kolejce, nie widać znalezionych systemów, a serwer po zamknięciu panelu nie
kończy pracy. Przyczyny (kod na `main`):
- `server.cpp` `rom_index`: cały korzeń w jednym kroku zadania; krok czyta każdy plik w całości (CRC32, SHA-1,
  SHA-256). Pętla zadań wykonuje jeden krok naraz, więc wszystko inne czeka, a `Server::stop` czeka na koniec kroku
  (`job_thread.join()`) — stąd serwer, który „stoi i się nie zamyka”.
- `rom_indexer.cpp`: postęp to liczba plików; `admin_state.cpp` `in_bytes` pokazuje ją jako MB.
- Nic nie zamienia plików w gry i systemy: reguły z NXT są przeniesione (`rom_rules.cpp`: foldery, płyty, tłumaczenia,
  WHDLoad, tagi), ale nikt ich nie woła; `seed_catalogs` (`systems.json`) też nie jest wołane przy starcie.

Zmiana (wzór: EmustartNXT `scanner.py`, `translations.py`, `systems.py`):
1. **Szybki skan bez czytania plików.** Katalogi czytane `GetFileInformationByHandleEx(FileIdExtdDirectoryInfo)`
   na uchwycie katalogu: nazwa, rozmiar, data, atrybuty i 128-bitowy FileId w jednym wywołaniu na paczkę wpisów,
   bez otwierania plików. Hardlinki = ten sam (numer woluminu, FileId) — jeden `file_objects`, wiele ścieżek, także
   między korzeniami (ROMS, 1G1R, No-Intro…). Dowiązania i junction pomijane jak dotąd.
2. **Gry i systemy z NXT:** system z nazwy folderu (`match_folder`, też „folder nadrzędny + folder” dla WHDLoad),
   kolekcje tłumaczeń `[T-En] Collection\<system>`; gra z plików systemu: `.m3u`/`.cue`/`.gdi` pochłaniają wskazane
   pliki, płyty „(Disc N)” bez `.m3u` łączone w jedną grę, systemy z grami-katalogami (PS3, X360, Vita) — katalog =
   gra; tytuł i tagi (`split_title`), WHDLoad (`whd_title`); tłumaczenia (`[T-…]`, kolekcje) jako warianty
   chowane pod oryginałem; ta sama ścieżka względna w kilku korzeniach liczy się raz (pierwszy korzeń wygrywa, jak
   NXT `rom_roots`); ten sam plik (hardlink) w kilku korzeniach — jeden obiekt. Zapis: `games` (`source = emu`),
   `rom_variants`, `rom_files`; gra, której pliki zniknęły, jest usuwana z biblioteki (jak NXT), pliki na dysku
   nietknięte. `systems.json` wgrywane do bazy przy starcie serwera.
3. **Sumy kontrolne osobno, w tle** (`rom_hash`): paczki ~2 s, ustępują innym zadaniom (`other_due`), wznawiane
   od punktu kontrolnego, postęp w bajtach z ETA; obiekty bez sum mają `sha256 = NULL` do czasu policzenia.
4. **Każde zadanie ROM w paczkach** (`JobOutcome::more` + punkt kontrolny): skan i sumy nie blokują GOG ani
   zamknięcia serwera; zamknięcie czeka najwyżej na bieżącą paczkę.
5. **Panel:** postęp skanu w plikach („katalogi”, nie MB), sum w bajtach; w „Bibliotece” kolumny „Gier” i
   „Systemy” (nazwy) dla każdego korzenia oraz lista folderów nierozpoznanych.

Do decyzji (pytanie do użytkownika): arcade (MAME/FBNeo) — NXT brał nazwy setów z `mame.exe -listxml` użytkownika;
serwer nie ma MAME. Propozycja: na razie nazwa setu jako tytuł, nazwy z MAME/DAT w kroku DatIndex.

Testy: skan drzewa z hardlinkiem w dwóch korzeniach (jeden obiekt), `.cue`+`.bin`, `.m3u`, płyty bez `.m3u`,
gra-katalog, tłumaczenie z kolekcji ukryte pod oryginałem, ta sama ścieżka w dwóch korzeniach, nierozpoznany folder,
zniknięcie gry; zadanie w paczkach ustępuje innemu i wznawia się; `Server::stop` w trakcie skanu kończy się w ≤ 1
paczce; postęp w plikach i bajtach.

Czego NIE dotyka: zawartości katalogów ROM-ów (tylko odczyt), rozpoznawania z baz DAT/RDB (DatIndex, osobny krok),
uruchamiania emulatorów w kliencie, GOG, wyboru wariantu przez konto, grafik gier emu.

### Plan: przyciski „Przeładuj konfigurację” i „Restart serwera” w panelu admina (2026-12-18)

1. **Endpointy IPC admina (`server/app`, `server/http`, `server/main`, `admin`):**
   - `POST /admin/server/reload`: wywołuje callback przeładowania konfiguracji w `Server` (ponowne wczytanie `es-server.json`, walidacja i bezpieczne przeładowanie nasłuchów `TlsServer` / `hosts` bez zatrzymywania wątku zadań `JobExecutor`).
   - `POST /admin/server/restart`: zwraca `202 Accepted` i sygnalizuje czyste zamknięcie (`Server::stop()` + zapis bazy + zamknięcie okna) z automatycznym ponownym uruchomieniem `es-server.exe` z tymi samymi argumentami (`CreateProcessW` w `server/main/main.cpp`).
   - Metody `AdminClient::reload_server()` i `AdminClient::restart_server()` oraz `AdminState::reloadServer()` i `AdminState::restartServer()`.
2. **UI panelu admina (`admin/ui/qml/AdminMain.qml`):**
   - W zakładce `Ustawienia` (nad tabelą ustawień): przyciski `PRZEŁADUJ KONFIGURACJĘ` oraz `RESTART SERWERA` (z potwierdzeniem drugim kliknięciem `POTWIERDŹ RESTART`).
3. **Testy regresji (`tests/qml/tst_admin.qml`, `server/http/tests/test_http.cpp`):** weryfikacja przycisków w QML i tras `/admin/server/reload` oraz `/admin/server/restart`.

**Czego NIE dotyka:** Etapu 6a (Steam), formatu bazy SQLite, klienta `es-client.exe` ani istniejących zadań `JobExecutor`.

### Plan: poprawka `sizeText(0) → "0 B"` i pomijanie w `WYKONAJ PLAN` gier z `0 B` do pobrania (2026-12-18)

1. **`AdminState::sizeText(0)` (`admin/ui/src/admin_state.cpp`):**
   - Dla `bytes == 0` zwraca `"0 B"` zamiast `"1 MB"`, dzięki czemu gry obecne w 100% na dysku pokazują w kolumnie `DO POBRANIA` wartość `0 B` zamiast fałszywego `1 MB`.
   - Dodanie surowej liczby `downloadRaw` (`g.download_bytes.value_or(-1)`) do modelu `goggames` w `admin_state.cpp`.
2. **`UpdatesPage.qml` (`admin/ui/qml/UpdatesPage.qml`):**
   - `WYKONAJ PLAN` oraz filtr `TYLKO Z AKTUALIZACJĄ` nie traktują gier z `downloadRaw === 0` (wszystkie chunki obecne w magazynie) jako wymagających pobierania.
3. **Testy regresji (`tests/qml/tst_admin.qml`):** weryfikacja `AdminState.sizeText(0) === "0 B"` oraz filtrowania `UpdatesPage`.

**Czego NIE dotyka:** Etapu 6a (Steam), formatu bazy SQLite, logiki pobierania chunków w `GogIngest` ani klienta `es-client.exe`.

### Plan: wyliczanie planu aktualizacji (`DO POBRANIA`, `PONOWNIE UŻYTE`, `ROZMIAR`) dla gier GOG Generation 1 (2026-12-18)

1. **Obsługa buildów GOG V1 w `GogSync::check()` (`server/gog/src/gog_sync.cpp`):**
   - Dotychczas `GogSync::check()` wyliczał `plan_download_bytes`, `plan_reused_bytes` i `plan_total_bytes` wyłącznie dla `picked->generation == 2`, przez co wszystkie gry GOG Generation 1 (4-cyfrowy `build_id`, np. `4431`, `9211`, `1261`) wyświetlały `—` w tabeli `Aktualizacje`.
   - Dla `picked->generation == 1` pobieramy `repository.json` z `picked->link` przez `cdn_transport_`, parsujemy przez istniejące `parse_v1_repository` + `parse_meta` + `parse_v1_manifest` (wspólny kod `gog_cdn`), sumujemy rozmiar plików `V1File::size` (deduplikując po ścieżce) i zapisujemy `plan_download_bytes`, `plan_reused_bytes`, `plan_total_bytes` (gdy gra jest już pobrana z tym samym `build_id`: `reused = total, dl = 0`; w przeciwnym razie `dl = total, reused = 0`).
2. **Testy regresji (`server/gog/tests/test_gog_sync.cpp`):** test wyliczania planu aktualizacji dla buildu GOG Generation 1.

**Czego NIE dotyka:** Etapu 6a (Steam), logiki pobierania/konwersji V1 w `gog_ingest.cpp`, formatu bazy SQLite ani panelu QML.

### Plan: wbudowanie panelu admina w `es-server.exe` (jedna aplikacja, tryb `--headless`) (2026-12-17)

1. **Jedna aplikacja `es-server.exe` (`server/main/CMakeLists.txt`, `server/main/main.cpp`, `server/main/include/es/srv/main/server.hpp`, `server/main/src/server.cpp`):**
   - Gdy build obejmuje Qt6 (`TARGET es_admin_ui`), `es-server.exe` domyślnie uruchamia serwer w wątku w tle (z synchronizacją gotowości potoku przed startem UI, tak aby połączenie panelu nastąpiło w < 0,1 s) i otwiera w tym samym procesie okno panelu `AdminMain.qml` (z zapisem logów Qt/wyjątków do `es-server-ui.log`).
   - Flaga `--headless` uruchamia serwer bez okna GUI (dla testów, CI i uruchomienia w tle/usłudze); buildy bez Qt (np. Linux/serwerowe CI) działają w trybie headless bez zmian.
   - Zamknięcie okna panelu sygnalizuje `stop` serwerowi i czeka na czyste zakończenie wątku serwera (zapis bazy i zamknięcie połączeń).
2. **Widoczność zadań housekeeping i testy regresji (`server/main/tests/`, `cmake/EsPackage.cmake`):**
   - W oknie panelu (`JobBar` / `Zadania`) widoczne są bieżące zadania housekeeping (`gc`, `gog_verify`, `gog_library_refresh`, `gog_check`, `rom_index`).
   - Naprawa ucinania napisów w `ActionButton.qml` (`Math.ceil(label.implicitWidth + size * 2.4)` — usunięcie błędu zaokrąglenia ułamkowego `elide`) oraz szersza karta `GogPage.qml` (`960 px`).
   - Zbiorcze `JobStore::enqueue_batch` (1 transakcja SQLite zamiast ~1800 osobnych commitów przy `SPRAWDŹ WSZYSTKIE GRY`, czas < 10 ms) oraz opóźnienie wyświetlania `Czekam na serwer…` o 400 ms w `AdminState` (brak migania przy natychmiastowych akcjach).
   - Pakowanie (`cmake/EsPackage.cmake`): wdrożenie Qt DLL/pluginów/`qt.conf` także dla `es-server.exe`.
   - Testy regresji: start/stop serwera z callbackiem gotowości (`--headless` + brak regresji w `es_srv_*`, `es_admin`, `qml.ui`).

**Czego NIE dotyka:** Etapu 6a (Steam), kontraktu HTTP/OpenAPI dla klientów, formatu bazy SQLite ani istniejącego `es-admin-cli.exe`.

### Plan: jedno spójne sprawdzanie magazynu i aktualizacji GOG (2026-12-17)

1. **Jedno sprawdzanie w zakładce Aktualizacje (`server/gog`, `server/infra`, `admin/ui`):**
   - `GogSync::sync(gog_check)` sprawdza stan weryfikacji magazynu (`gog_verify.scanned_at`):
     - jeśli magazyn GOG nie był jeszcze nigdy zweryfikowany (`scanned_at IS NULL`), kolejkuje najpierw `gog_verify` (z wyższym priorytetem, żeby wykonało się jako pierwsze), a po nim alfabetycznie `gog_check` dla wszystkich posiadanych gier,
     - przy kolejnych uruchomieniach (`scanned_at IS NOT NULL`) pomija pełny skan 4 TB dysku i robi wyłącznie szybkie sprawdzenie po manifestach GOG (nowo pobierane chunki są już weryfikowane sumą kontrolną przy atomowym zapisie w `gog_ingest`).
   - Usunięcie osobnego przycisku `SPRAWDŹ MAGAZYN` z zakładki `GOG` (jedna spójna funkcja sprawdzania w zakładce `Aktualizacje`); raportowanie postępu w `GogVerify::scan()` od razu na starcie (`0 z 256`) oraz co ~1 s wewnątrz podkatalogu podczas weryfikacji plików (plus równoległe 4 wątki dla `micro_content`), żeby pasek postępu w `JobBar` przesuwał się na żywo.
2. **Wyliczanie planu aktualizacji z manifestów podczas `gog_check` (`server/infra`, `server/gog`, `libs/api`, `admin`):**
   - Nowa migracja SQLite: kolumny `plan_download_bytes`, `plan_reused_bytes`, `plan_total_bytes` (opcjonalne) w `gog_products` oraz opcjonalne pola `download_bytes`, `reused_bytes` w DTO `GogGame` (`libs/api`).
   - Podczas `gog_check` (kolejno tytułami A→Z; równolegle w obrębie depotów/chunków tej samej gry przez transport `gog_cdn` bez blokady `allowed_hosts` z `gog_http`): pobranie lekkiego manifestu/repozytorium buildu i porównanie listy chunków z tabelą `chunk_md5c` w SQLite oraz fizyczną obecnością pliku w magazynie GOG (`chunks/<ab>/<cd>/<md5c>`) → zapis `plan_download_bytes`, `plan_reused_bytes`, `plan_total_bytes`.
   - Wyświetlanie tych wartości w kolumnach `DO POBRANIA`, `PONOWNIE UŻYTE`, `ROZMIAR` w `UpdatesPage.qml` (oraz sumaryczny rozmiar planu w nagłówku), a także wyraźnego paska postępu i etapu (`gog_verify` / `gog_check`, w tym `progressText`) oraz przycisku `WERYFIKUJ MAGAZYN` w trakcie sprawdzania.
3. **Testy regresji:** testy `GogSync` (pierwsze uruchomienie kolejkuje `gog_verify` przed `gog_check`, drugie pomija `gog_verify`; wyliczanie `plan_download_bytes`/`plan_reused_bytes` z manifestu) oraz testy `dto` i `tst_admin.qml`.

**Czego NIE dotyka:** Etapu 6a (Steam), logiki emulacji 6b, istniejącego atomowego zapisu i weryfikacji SHA-256/MD5 chunków w `ContentStore`/`GogIngest` ani formatu plików w magazynie.

### Plan: /global-code-audit — systemowe naprawy współbieżności, kontraktów 6b-6, UI i pakowania (2026-12-17)

1. **Współbieżność i cykl życia zadań na serwerze (`GCA-01`, `GCA-06`, `GCA-07`, `GCA-08`, `GCA-09`):**
   - `ContentStore::lease_stored` (dzierżawa `chunk.sha256` i `sfc_parts` pod `DbLock` przed `DbLock::unlocked` w `PackageService::chunk` oraz dla `GogIngest::chunks()` w `std::async`); weryfikacja stanu `running` przed publikacją w `GogIngest` oraz obsługa aktywnego `pending_` przy `GogSync::game_action(..., remove)`.
   - Licznik generacji w `GogAuth`, zapobiegający nadpisaniu `disconnect()`/`finish()` przez kończące się `access_token()`.
   - Strażniki stanu `running` w `JobStore::set_progress`/`set_checkpoint`, obsługa usuniętego zadania w `JobExecutor::run_one` i `EventHub::jobs_tick`, spójność `gog_adoption` przy anulowaniu `gog_adopt`.
   - Overlapped `PipeClient` + `stop_event` w `PipeClient::Events::Impl::~Impl()`, usuwający ryzyko zakleszczenia `reader.join()`.
2. **Zadanie `rom_index`, `RuntimeService` i trasy HTTP `6b-6` (`GCA-05`, `GCA-10`, `GCA-03`):**
   - Dodanie `rom_index` do `AdminConfig::runnable_jobs`, odrzucenie pustego `target`, uwalnianie `DbLock` na etap I/O/hashing w `rom_indexer` oraz zapis `library_roots.last_scan_at`.
   - Respektowanie preferencji konta, ukrytych tagów i resetu `variant_id: null` w `RuntimeService`; dostosowanie 5 tras HTTP `6b-6` do ścisłej walidacji i schematów `RuntimeSet` / `AccountPreferences`.
3. **UI Admin i Klient (`GCA-02`, `GCA-11`..`GCA-16`):**
   - Naprawa stanu `not_ingested` i czyszczenia błędów w `UpdatesPage.qml`, akcja `POBIERZ` dla `update_available`/`failed` w `AdminMain.qml`, nawigacja klawiaturą w `UpdatesPage` i polach Google OAuth, `SmoothWheel::stop()` / `DataTable::resetScroll()`, `elide: Text.ElideRight` w nagłówkach `DataTable.qml` i szersze kolumny `UpdatesPage.qml`, dialog `"variant"` w `GameDetails.qml`.
   - W `AdminState` / `AdminClient` / `dto.cpp`: blokada rekurencji `connectTo -> refresh -> connectTo` (`0xc00000fd`), ograniczenie odświeżania `goggames`/`gogextras` przy `gog_check`, limit `parse_job_page` 16 MiB, `valid_job_detail` ≤ 4096 B, drukowalne `valid_job_phase` ≤ 128 B oraz kod `502` z polem/powodem przy błędzie kontraktu.
   - W `GogStore` / `GogSync`: alfabetyczne kolejkowanie `gog_check` (`owned_games_by_title`) i zwracanie ostatniego `build_id` z `gog_builds_seen` w `/api/v1/admin/gog/games` dla gier bez `current_build_id`.
4. **Pakowanie i `es-extract` (`GCA-17`, `GCA-18`):**
   - Dodanie `es-extract`, `server/data/*.json` oraz `qt.conf` (`Plugins = plugins`, `QmlImports = qml` dla `serwer` i `klient`) do `EsPackage.cmake` / `server/main/CMakeLists.txt`; zastąpienie własnego `safe_join` przez `es::common::safe_rel` oraz `wmain` na Windows w `server/helpers/extract/main.cpp`.
5. **Testy regresji i re-audyt Fazy 8** dla wszystkich powyższych obszarów.

**Czego NIE dotyka:** Etapu 6a (Steam), wzorca `GameKey` z `docs/api/openapi.yaml` (`emu:*` odłożone na Etap 6b-8 zgodnie z planem), pełnego flow WebPortal/OAuth Google ani istniejących sekretów DPAPI.

### Plan: płynne przewijanie list, czyszczenie kolejki zadań, zakładka Aktualizacje (układ GogGui) i przesuwanie harmonogramu (2026-12-17)

Pakiet poprawek UX i harmonogramu (dodany do PR #133 na prośbę użytkownika):
1. **Płynne przewijanie list w całym UI (`client/ui/qml/SmoothWheel.qml`, `admin/ui/qml/DataTable.qml`, `AdminMain.qml`, `LibraryDesktop.qml`, `GameDetails.qml`, `OptionsDialog.qml`):**
   - Wspólny komponent `SmoothWheel.qml` w module `EmuStart` (`WheelHandler` + płynna animacja `contentY`).
   - Aktualizacja `DataTable.qml` przez wewnętrzny `ListModel` (diffowanie w miejscu zamiast destrukcyjnego `view.model = rows` co 2 s) + `cacheBuffer: 480`, `boundsBehavior: Flickable.StopAtBounds`.
2. **Szybkie `ANULUJ` i czyszczenie kolejki zadań (`server/infra`, `server/app`, `server/http`, `admin`):**
   - `JobStore::purge_finished()` i `JobStore::cancel_queued(now, kind)` + `DELETE /api/v1/admin/jobs` (`cancel_queued=1`, `kind=...`).
   - Optymistyczne usuwanie anulowanego zadania w `AdminState::jobAction(..., "cancel")` + domyślny filtr aktywnych zadań w `Zadania` oraz `WYCZYŚĆ ZAKOŃCZONE I ANULOWANE` i `ANULUJ KOLEJKĘ`.
3. **Zakładka „Aktualizacje” (układ `PLAN AKTUALIZACJI ARCHIWUM` z GogGui) i przesuwanie harmonogramu (`admin/ui/qml/UpdatesPage.qml`, `server/gog/src/gog_sync.cpp`):**
   - Ręczne sprawdzenie aktualizacji (`GogSync::sync` / `game_action(check)`) przesuwa `next_check` o pełny ustawiony interwał `gog.check_interval` dni.
   - Osobna zakładka **Aktualizacje** (na końcu `root.sections`, indeks 10) z filtrami, tabelą i przyciskami `WYKONAJ PLAN`, `SPRAWDŹ WSZYSTKIE GRY`, `PRZERWIJ`.

**Czego NIE dotyka:** Etapu 6a (Steam), logiki emulacji 6b, istniejących sekretów DPAPI ani indeksów sekcji `0..9` w `AdminMain.qml`.

**Wykonanie (2026-12-17):** Dodano wspólny komponent `SmoothWheel` (jako `WheelHandler`, bez ostrzeżeń kotwiczenia wewnątrz `Flickable`) i przyrostowy `ListModel` w `DataTable`, endpoint `DELETE /api/v1/admin/jobs` (`JobStore::cancel_queued` / `purge_finished`, `AdminService::purge_jobs`, `AdminClient::purge_jobs`, optymistyczne anulowanie w `AdminState::jobAction`), zakładkę `Aktualizacje` (`UpdatesPage.qml` w układzie `PLAN AKTUALIZACJI ARCHIWUM` z GogGui, unikalne `objectName` w `AdminMain.qml`) oraz przesuwanie `next_check` o pełny interwał `gog.check_interval` dni po ręcznym sprawdzeniu. Testy po ostatniej edycji: `es_srv_` (`-LE perf`) 339/339 PASS, `es_admin` 10/10 PASS, `qml.ui` (Release) PASS, `lint.` 11/11 PASS, `api.openapi_enums` 2/2 PASS.

### Plan: Zaproszenia + WebPortal Google OAuth — część 1: sekrety Google w DPAPI i pola w `es-admin` (2026-12-17)

Rozszerzenie ADR 0006 (powrót do wygodnego modelu zaproszeń z `EmuStartNXT` z pełnym zabezpieczeniem sekretów DPAPI):
1. `docs/adr/0006-uwierzytelnianie-urzadzen-i-tls.md`: dopisanie ścieżki zaproszeń Google OAuth + WebPortal obok loginu/hasła.
2. `libs/api/include/es/api/enums.hpp`: dodanie `google_client_id` i `google_client_secret` do `ES_SECRET_NAME` (korzystają z istniejącego `SecretStore` / DPAPI i `PUT /admin/secrets/{name}`, wartości nigdy nie wracają w API).
3. `admin/ui/include/es/admin/ui/admin_state.hpp`, `admin/ui/src/admin_state.cpp`, `admin/ui/qml/AdminMain.qml`:
   - W zakładce **Ustawienia**: sekcja **Autoryzacja Google (DPAPI)** z polami na `Google Client ID`, `Google Client Secret` (maskowane pole hasłowe) i przyciskami zapisu/usunięcia oraz wskaźnikiem statusu (`skonfigurowano` / `brak`).
4. Testy: `es_api`, `es_srv_http` (sprawdzenie, że `google_client_id` / `google_client_secret` działają przez `/admin/secrets` bez wycieku wartości) oraz kompilacja `es-admin`.

**Czego NIE dotyka:** Etapu 6a (Steam), istniejących sekretów GOG/IGDB/SteamGridDB, logiki emulacji 6b.

**Wykonanie (2026-12-17):** Zaktualizowano `docs/adr/0006-uwierzytelnianie-urzadzen-i-tls.md`, dodano `google_client_id` i `google_client_secret` do `ES_SECRET_NAME` (korzystają z `SecretStore` DPAPI i `/admin/secrets` bez odsyłania wartości), dodano `secrets()`/`set_secret()`/`delete_secret()` w `AdminClient` i `AdminState` oraz sekcję **AUTORYZACJA GOOGLE (DPAPI)** w `admin/ui/qml/AdminMain.qml` (z `ButtonRow`). Zweryfikowano: kompilacja Release `es-server` i `es-admin`, `ctest -R lint.` (11/11 PASS). Nie sprawdzono: pełnego flow Google OAuth (część 2: `InviteService` + `WebPortal`).

### Plan: domyślny start `es-server` bez pliku `es-server.json` (2026-12-17)

`es-server.exe` uruchomiony pierwszy raz bez pliku `es-server.json` nie może kończyć działania błędem — ma wystartować z bezpieczną konfiguracją domyślną (`127.0.0.1:8443`, `data_dir` w podkatalogu `srv_data` obok pliku konfiguracyjnego) i czekać na konfigurację z `es-admin` po lokalnym pipe:
1. `server/main/include/es/srv/main/config.hpp` i `src/config.cpp`: dodać `load_or_init_config(file)` (gdy plik nie istnieje, tworzy domyślny `es-server.json` i zwraca `ServerConfig`; gdy istnieje, deleguje do `load_config`).
2. `server/main/main.cpp`: wywołać `load_or_init_config(config)` przy starcie.
3. Podpięcie `ServerJobKind::rom_index` w `server/main/src/server.cpp` (`emu::index_rom_root`) oraz automatyczne kolejkowanie `rom_index` przy dodaniu katalogu `roms` w `AdminService::create_library_root`.
4. `server/gog_adopt/src/gog_adopt.cpp`: pomijanie katalogu `chunks` w `cleanup()` (4 TB małych plików chunków nie zawiera `.tmp`/`.gogpart`) oraz wczesna weryfikacja synchronizacji listy gier GOG.
5. Test jednostkowy w `server/main/tests/test_config.cpp` (lub `test_server.cpp`) dla `load_or_init_config`.

**Czego NIE dotyka:** `parse_config` / `load_config` (istniejące kontrakty walidacji pozostają bez zmian), Etapu 6a, klienta.

**Wykonanie (2026-12-17):** Dodano `load_or_init_config` w `server/main/src/config.cpp` (wywoływane z `server/main/main.cpp`), podpięto `ServerJobKind::rom_index` -> `emu::index_rom_root` w `server/main/src/server.cpp` oraz automatyczne kolejkowanie `rom_index` w `AdminService::create_library_root` dla katalogów `roms`. Zweryfikowano: kompilacja Release `es-server`, `ctest -R es_srv_main` (7/7 PASS). Nie sprawdzono: E2E skanowania `Z:\ROMS\` na działającym serwerze (czeka na zakończenie bieżącego zadania GOG).

### Plan: 6b-7 — klient emulacji: EmuLauncher, EmuConfig, .m3u, tryb przenośny, polityka i deduplikacja ROM-ów (2026-12-17)

Siódmy podetap Etapu 6b (ADR 0004, ADR 0017, ADR 0018, ADR 0021; port z `EmuStartNXT/emulators.py`, `emupolicy.py`, `launcher.py`):
1. **`EmuConfig` i polityka (`client/app/include/es/cli/app/emu_config.hpp`, `src/emu_config.cpp`):**
   - Identyfikacja rodziny emulatora (`emu_family`), `zip_native`, `supports_m3u`, szablony argumentów `EMU_ARGS` (19 emulatorów, placeholdery `%ROM%`, `%ROMDIR%`, `%SET%`).
   - Domyślna polityka (`default_emu_policy`) + blokada auto-updaterów (T-25: `CheckForUpdates=false` itp. w INI / `retroarch.cfg`).
   - Tryb przenośny (`ensure_portable_mode`: `portable.txt`) i przekierowanie zapisów/stanów bez junctionów (RetroArch `--appendconfig` z `savefile_directory`/`savestate_directory`/`system_directory`; INI dla DuckStation/PCSX2/Dolphin).
   - Generowanie playlisty `.m3u` dla gier wielopłytowych (`write_m3u_playlist`) oraz deduplikacja ROM-ów na NTFS przez `CreateHardLinkW` z fallbackiem na kopię (`link_or_copy_rom`).
2. **`EmuLauncher` (`client/app/include/es/cli/app/emu_launcher.hpp`, `src/emu_launcher.cpp`):**
   - Budowa `EmuLaunchSpec` (exe, lista argumentów, katalog roboczy, ścieżki zapisów do rejestracji w `save_locations`) dla RetroArch (z rdzeniem `-L <core> --appendconfig <cfg>`) i emulatorów standalone.
   - Zapis wpisu w tabeli `save_locations` bazy klienta (`record_emu_save_location`).
3. **Testy (`client/app/tests/test_emu_launcher.cpp`):**
   - Szablony argumentów (`%ROM%`, `%ROMDIR%`, `%SET%`), `emu_family`, `zip_native`, `supports_m3u`.
   - Generowanie `--appendconfig` dla RetroArch i aktualizacja sekcji INI dla DuckStation/PCSX2/Dolphin (bez junctionów, z wyłączonym auto-updaterem).
   - Generowanie `.m3u` i deduplikacja hardlinkiem NTFS (`link_or_copy_rom`).
   - Zapis `save_locations` w bazie klienta.

**Czego NIE dotyka:** Etapu 6a (Steam), UI QML i panelu `es-admin` (`6b-8`), istniejącego uruchamiania gier GOG (`launcher.cpp`).

**Wykonanie 6b-7 (2026-12-17):** Zaimplementowano `emu_config.hpp/cpp` (19 szablonów `EMU_ARGS`, `emu_family`, `emu_zip_native`, `emu_supports_m3u`, `default_emu_policy` z wyłączeniem auto-updaterów T-25, `ensure_portable_mode`, `write_retroarch_appendconfig`, `apply_ini_overrides`, `write_m3u_playlist`, `link_or_copy_rom`) oraz `emu_launcher.hpp/cpp` (`prepare_emu_launch` z sanityzacją `game_id` dla `.m3u` i `record_emu_save_location`). Zweryfikowano: kompilacja `es_cli_app_tests`, `ctest -R 6b-7` (2/2 PASS). Nie sprawdzono: uruchomienia prawdziwych binarek emulatorów na dysku użytkownika (wymaga gotowej instalacji).

### Plan: 6b-6 — API runtime, wariantów ROM i preferencji konta (2026-12-17)

Szósty podetap Etapu 6b (ADR 0018, ADR 0021):
1. **`RuntimeService` (`server/emu/include/es/srv/emu/runtime_service.hpp`, `src/runtime_service.cpp`):**
   - `list_runtime_packages(db)` — wszystkie pakiety `bios_set`, `emulator`, `emu_core` w wersji `current` (kolejność: BIOS-y, potem emulatory i rdzenie, ADR 0018).
   - `get_user_prefs` / `put_user_prefs` na tabeli `user_prefs` (domyślne regiony `Europe → World → USA → Japan`).
   - `set_game_variant_choice` na tabeli `user_variant_choice` oraz `resolve_game_runtime` (wybór wariantu wg żądania / wyboru konta / preferencji + pakiety `rom:`, `emu:`, `core:`, `bios:`).
2. **Podpięcie 5 tras HTTP w `server/http/src/http.cpp`:**
   - `GET /runtime/packages`, `GET /games/{id}/runtime`, `PUT /me/games/{id}/variant`, `GET /me/preferences`, `PUT /me/preferences`.
3. **Testy (`server/emu/tests/test_runtime_service.cpp`):**
   - Kolejność `list_runtime_packages`, zapis/odczyt `user_prefs`, wybór wariantu i `resolve_game_runtime`.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML (`6b-7`, `6b-8`), istniejących tras GOG.

**Wykonanie 6b-6 (2026-12-17):** Zaimplementowano `runtime_service.hpp/cpp` (`list_runtime_packages`, `get_user_emu_prefs`, `put_user_emu_prefs`, `set_game_variant_choice`, `resolve_game_runtime`), podpięto 5 tras w `server/http/src/http.cpp` i przekazano `&db` w `server/main/src/server.cpp`. Zweryfikowano: kompilacja `es_srv_emu_tests`, `es_srv_http_tests`, `es-server`, `ctest -R es_srv_emu` (12/12 PASS) i `ctest -R es_srv_http` (37/37 PASS). Nie sprawdzono: testu E2E przez TLS z prawdziwym klientem (zaplanowane po 6b-7/6b-8).

### Plan: 6b-5 — weryfikacja wydań emulatorów, reguły stanów zapisu i `BiosStore` (2026-12-16)

Piąty podetap Etapu 6b (ADR 0004, ADR 0017):
1. **Weryfikator wydań i `SavestateRules` (`server/emu/include/es/srv/emu/release_verifier.hpp`, `src/release_verifier.cpp`):**
   - Allowlista hostów (T-28), detekcja skoku wersji głównej (`version_jump`, T-25), reguły zgodności stanów zapisu (`none`, `core_info_version`, `source_constant`: `equal`/`min_version`/`major_minor` jak w `ps2states.py`, `manual` wymuszone dla MAME/FBNeo).
   - Zapis wydania w `emulator_releases` z przypiętym SHA-256 (podmieniony hash tej samej wersji → `rejected`, T-26) oraz natychmiastowe wycofanie `revoke_release` (T-86).
2. **`BiosStore` i parser `.info` (`server/emu/include/es/srv/emu/bios_store.hpp`, `src/bios_store.cpp`):**
   - Port `firmwareN_path` z `EmuStartNXT/bios.py` (z blokadą `..` i ścieżek bezwzględnych) oraz odczyt `display_version`.
   - Rejestracja i listowanie plików BIOS w tabeli `bios_files` (SHA-256, rozmiar).
3. **Testy (`server/emu/tests/test_release_bios.cpp`):**
   - Allowlista hostów, `version_jump`, wszystkie reguły `SavestateRules`, podmiana SHA-256 → `rejected`, `revoke_release`, parser `.info` i `BiosStore`.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, endpointów HTTP (`6b-6`).

**Wykonanie 6b-5 (2026-12-16):**
- Zaimplementowano `server/emu/src/release_verifier.cpp` (`is_allowed_emu_host` T-28, `is_version_jump` T-25, `evaluate_release` dla `SavestateRules` wg ADR 0017 / `ps2states.py`, `record_emulator_release` z przypiętym SHA-256 przez `es::crypto::ct_equal` T-26, `revoke_emulator_release` T-86).
- Zaimplementowano `server/emu/src/bios_store.cpp` (`parse_core_info` port z `EmuStartNXT/bios.py` z blokadą `..`, `register_bios_file` i `list_bios_for_system` na tabeli `bios_files`).
- Dodano testy `server/emu/tests/test_release_bios.cpp`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -R es_srv_emu` (11/11 PASS), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: `clang-tidy` oraz build Release/ASan/Linux (sprawdza CI GitHub Actions).

### Plan: Poprawki po code review 6b-1…6b-4 (2026-12-16)

Domknięcie wszystkich 5 znalezisk z pełnego code review na `main` (`6c4f636`):
1. **#1 (HIGH) — `server/emu/src/archive_extractor.cpp`:** współbieżny odczyt `stdout`/`stderr` w osobnych wątkach podczas `WaitForSingleObject` (eliminacja deadlocka potoku 4 KiB dla dużych archiwów) + test regresji z ZIP 200 plików (>10 KiB JSON).
2. **#2 (MEDIUM) — `server/helpers/extract/main.cpp`:** odrzucanie nazw urządzeń Windows (`CON`/`PRN`/`AUX`/`NUL`/`COM1..9`/`LPT1..9`) oraz segmentów zakończonych `.` lub spacją w `safe_join` + test regresji.
3. **#3 (MEDIUM) — `server/emu/src/rom_indexer.cpp`:** transakcje partiami (co 1000 plików) oraz oznaczanie znikniętych ścieżek i osieroconych `file_objects` jako `missing` + test regresji.
4. **#4 (MEDIUM) — `server/emu/src/dat_index.cpp`:** granica białego znaku w `xml_attr` oraz deduplikacja `dat_sources` po `(system_id, sha256)` + test regresji.
5. **#5 (LOW) — `server/emu/src/catalogs.cpp`:** indeksowanie `libretro_db`/`launchbox_platform` w `by_key` przy ładowaniu `systems.json` dla szybszego `match_folder`.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, modułów GOG, schematu bazy.

**Wykonanie (2026-12-16):**
- Zrealizowano wszystkie 5 poprawek (#1 deadlock potoku w `ArchiveExtractor`, #2 nazwy urządzeń i końcowe kropki/spacje w `safe_join`, #3 transakcje partiami + oznaczanie `missing` w `RomIndexer`, #4 granica atrybutu XML + deduplikacja `dat_sources`, #5 indeksowanie `libretro_db`/`launchbox_platform` w `by_key`).
- Dodano testy regresji w `test_extract.cpp`, `test_rom_indexer.cpp`, `test_dat_index.cpp`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -R es_srv_emu` (9/9 PASS), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: pełny `clang-tidy` oraz build Release/ASan/Linux (sprawdza CI GitHub Actions).

### Plan: 6b-4 — parser DAT (No-Intro / Redump / MAME XML) i `RomIdentity` (2026-12-16)

Czwarty podetap Etapu 6b (ADR 0005):
1. **Parser Logiqx XML DAT (`server/emu/include/es/srv/emu/dat_index.hpp`, `src/dat_index.cpp`):**
   - Obsługa `<game>` / `<machine>` (`name`, `cloneof`), `<serial>`, `<rom>` (`size`, `crc`, `sha1`) dla No-Intro, Redump i MAME/FBNeo.
   - Ładowanie do tabel `dat_sources` i `dat_entries` (z SHA-256 pliku DAT).
2. **Rozstrzyganie tożsamości (`resolve_rom_identity`):**
   - Kolejność wg ADR 0005: `dat_sha1` → `dat_crc32_size` → `arcade_set` → `disc_serial` → `file_sha256` → `name`, wyłącznie na sumach w bazie bez ponownego czytania plików.
3. **Testy (`server/emu/tests/test_dat_index.cpp`):**
   - Parsowanie XML No-Intro/Redump/MAME, ładowanie do SQLite, priorytet wszystkich 6 metod `RomIdentityMethod`.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, pobierania emulatorów (`6b-5`).

**Wykonanie 6b-4 (2026-12-16):**
- Zaimplementowano parser Logiqx XML DAT (`parse_logiqx_dat`) oraz `load_dat_to_db` i `resolve_rom_identity` (`dat_sha1` → `dat_crc32_size` → `arcade_set` → `disc_serial` → `file_sha256` → `name`) w `server/emu/src/dat_index.cpp`.
- Dodano test `server/emu/tests/test_dat_index.cpp` sprawdzający parsowanie XML i wszystkie 6 metod priorytetu `RomIdentityMethod`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (744/744), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: `clang-tidy` (sprawdza CI GitHub Actions) oraz build Release/ASan/Linux.

### Plan: 6b-3 — reguły ROM (EmuStartNXT) i indekser plików NTFS `FileIdInfo` (2026-12-16)

Trzeci podetap Etapu 6b (ADR 0005, 0016, 0021):
1. **Reguły nazw, folderów, płyt i tłumaczeń (`server/emu/include/es/srv/emu/rom_rules.hpp`, `src/rom_rules.cpp`):**
   - Port `match_folder` / `_fold` / `FOLDER_ALIASES` / `OTHER_NAMES` oraz `whd_title` z `EmuStartNXT/systems.py` (obsługa struktur `ROMS`, `REDUMP`, `No-Intro`, `1G1R (Retool)`, `[T-En]Collection`).
   - Port `disc_of`, `merge_discs`, `playlist_entries` z `EmuStartNXT/scanner.py`.
   - Port `base_title`, `translation_lang`, `is_translation`, `is_translation_pool`, `strip_pool_tag` z `EmuStartNXT/translations.py` oraz `HIDE_GROUPS` z `EmuStartNXT/library.py` mapowane na maskę `RomVariantTag`.
2. **Indekser plików NTFS (`server/emu/include/es/srv/emu/rom_indexer.hpp`, `src/rom_indexer.cpp`):**
   - Odczyt tylko do odczytu z `FILE_FLAG_OPEN_REPARSE_POINT` (pomijanie symlinków/junction, T-57) i `GetFileInformationByHandleEx(FileIdInfo)` (128-bitowy `FileId` + `VolumeSerialNumber`).
   - Jednoprzebiegowe liczenie CRC32, SHA-1, SHA-256 pliku oraz SHA-256 chunków 1 MiB.
   - Zapis do `file_objects` i `root_file_paths` (hardlinki hashowane raz, przyrostowo po `(size, mtime_ns)`).
3. **Testy (`server/emu/tests/test_rom_indexer.cpp`):**
   - Dopasowanie folderów No-Intro/Redump/1G1R/WHDLoad, łączenie płyt, tłumaczenia i `HIDE_GROUPS`, hardlinki NTFS (`CreateHardLinkW`) i skan przyrostowy.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, parsera DAT/RDB (`6b-4`), pobierania emulatorów (`6b-5`).

**Wykonanie 6b-3 (2026-12-16):**
- Zaimplementowano `server/emu/src/rom_rules.cpp`: port `match_folder`/`fold_folder_name`/`FOLDER_ALIASES` i `whd_title` z `EmuStartNXT/systems.py`, `disc_of`/`merge_discs`/`playlist_entries` z `scanner.py`, `base_title`/`translation_lang`/`is_translation_pool`/`strip_pool_tag` z `translations.py` oraz `detect_variant_tags` (`HIDE_GROUPS` z `library.py` → `RomVariantTag`).
- Zaimplementowano `server/emu/src/rom_indexer.cpp`: odczyt NTFS `FileIdInfo` z `FILE_FLAG_OPEN_REPARSE_POINT` (pomijanie symlinków/junction, T-57), jednoprzebiegowe CRC32/SHA-1/SHA-256 + chunki 1 MiB, przyrostowy zapis do `file_objects` i `root_file_paths`.
- Dodano testy `server/emu/tests/test_rom_indexer.cpp` (nazwy z `Z:\ROMS\`, płyty, tłumaczenia, `HIDE_GROUPS`, hardlinki NTFS).
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (743/743), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: `clang-tidy` (sprawdza CI GitHub Actions) oraz build Release/ASan/Linux.

### Plan: 6b-2 — izolowany ekstraktor archiwów `es-extract` na `libarchive` (2026-12-16)

Drugi podetap Etapu 6b (ADR 0004 T-27): zastąpienie zewnętrznego `7zr.exe` własnym, izolowanym procesem `es-extract` opartym na `libarchive`.
1. **Zależność `libarchive`:** dodanie `libarchive` do `vcpkg.json` oraz `find_package(LibArchive REQUIRED)` w `server/CMakeLists.txt`.
2. **Proces `es-extract` (`server/helpers/extract/main.cpp`):**
   - Tryby: `--version` (zgodność z dotychczasowym stubem), `list <archiwum>` (wypisuje JSON wpisów z rozmiarem i CRC), `extract <archiwum> <katalog_docelowy>` (z opcjonalnymi limitami `--max-bytes`, `--max-files`, `--max-ratio`).
   - Zabezpieczenia T-27: własny zapis przez `safe_join` (blokada path traversal `..` i ścieżek bezwzględnych), odrzucanie symlinków, hardlinków, urządzeń i wpisów szyfrowanych, limity łącznego rozmiaru rozpakowanych danych, liczby plików i współczynnika kompresji (ochrona przed zip-bomb).
3. **Wrapper serwera (`server/emu/include/es/srv/emu/archive_extractor.hpp`, `src/archive_extractor.cpp`):**
   - Uruchamianie `es-extract` w izolowanym procesie (Windows Job Object z limitem pamięci i `KILL_ON_JOB_CLOSE`, `CREATE_NO_WINDOW`, timeout).
4. **Testy (`server/emu/tests/test_extract.cpp`):**
   - Poprawne rozpakowanie i listowanie archiwum ZIP, odrzucenie path traversal (`../evil.txt`), odrzucenie symlinków, przekroczenie limitu rozmiaru (`--max-bytes`) i liczby plików (`--max-files`).

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, indeksowania ROM-ów (`6b-3`), pobierania emulatorów (`6b-5`).

**Wykonanie 6b-2 (2026-12-16):**
- Dodano `libarchive` do `vcpkg.json` oraz `find_package(Threads REQUIRED)` / `find_package(LibArchive REQUIRED)` w `CMakeLists.txt` i `server/CMakeLists.txt`.
- Zaimplementowano `es-extract` (`server/helpers/extract/main.cpp`) na `libarchive`: tryby `--version`, `list`, `extract`, `safe_join`, odrzucanie symlinków/hardlinków/urządzeń/szyfrowanych wpisów, limity `--max-bytes`, `--max-files`, `--max-ratio`.
- Dodano wrapper `ArchiveExtractor` (`server/emu/src/archive_extractor.cpp`) uruchamiający `es-extract` w Windows Job Object (limit pamięci 512 MiB, `KILL_ON_JOB_CLOSE`, `CREATE_NO_WINDOW`, timeout) oraz testy `server/emu/tests/test_extract.cpp`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (740/740), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: `clang-tidy` (nowa zależność `libarchive` — sprawdza CI GitHub Actions) oraz build Release/ASan/Linux.

### Plan: 6b-1 — katalogi emulacji (systems.json, emulators.json, cores.json) i moduł `server/emu` (2026-12-16)

Pierwszy podetap Etapu 6b (Etap 6a Steam odłożony decyzją użytkownika). Schemat bazy (`systems`, `emulators`, `cores`, `system_defaults`) istnieje już w `schema_0001.cpp`, więc migracja SQLite nie jest wymagana.
1. **Dane katalogów (`server/data/`):**
   - `systems.json` — przeniesienie systemów z `EmuStartNXT` (`systems.py`) z deduplikacją `x360`→`xbox360` i `tg16`→`pcengine` (aliasy) oraz zachowaniem osobnych `amigawhdgames`/`amigawhddemos` (ADR 0004).
   - `emulators.json` — przeniesienie 15 rodzin z `EmulatorFamily` (`emucatalog.py`, `emulators.py`: źródła GitHub/buildbot, `keep`, `portable`, `args`, reguły `savestate` wg ADR 0017; MAME/FBNeo wymuszone `manual`).
   - `cores.json` — domyślne rdzenie libretro per system (`CORES` z `emucatalog.py`).
2. **Moduł `server/emu` (`es_srv_emu` + `es_srv_emu_tests`):**
   - Loadery JSON z walidacją (spójność z `es::api::EmulatorFamily`, `SavestateRuleKind`, wymuszenie `manual` dla MAME/FBNeo, referencje system→rdzeń).
   - Idempotentne zasilanie tabel `systems`, `emulators`, `cores`, `system_defaults` w SQLite.
3. **Testy jednostkowe (`test_catalogs.cpp`):** ładowanie prawdziwych plików `server/data/*.json`, aliasy i deduplikacja, odrzucenie błędnej polityki MAME/FBNeo, idempotentny seed bazy.

**Czego NIE dotyka:** Etapu 6a (Steam), klienta Qt/QML, `es-extract`, indeksowania ROM-ów, istniejących modułów GOG.

**Wykonanie 6b-1 (2026-12-16):**
- Utworzono `server/data/systems.json` (72 systemy z aliasami `x360`→`xbox360`, `tg16`→`pcengine`, `arcade`→`mame`, osobne `amigawhdgames`/`amigawhddemos`), `server/data/emulators.json` (15 rodzin `EmulatorFamily`, MAME wymuszone `manual`), `server/data/cores.json` (43 rdzenie libretro, FBNeo wymuszone `manual`).
- Utworzono moduł `server/emu` (`es_srv_emu` + `es_srv_emu_tests`): loadery JSON z walidacją oraz idempotentne `seed_catalogs` do tabel `systems`, `emulators`, `cores`, `system_defaults`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (738/738), `clang-format`, 5 lintów Python.
- Nie sprawdzone lokalnie: `clang-tidy` (nowy katalog `server/emu` wymaga rekonfiguracji presetu tidy — sprawdza CI GitHub Actions) oraz build Release/ASan/Linux.

### Plan: Audyt zamknięcia Etapu 5 — poprawki niekompletnych napraw (2026-12-16)

Audyt spójności i integracji po zamknięciu kroków 5c-38…5c-43 wykrył 3 analogiczne miejsca wymagające domknięcia u źródła:
1. **`client/app/src/gog_windows.cpp` (`WindowsRegistry::write_user`):** `std::stoul(v.data)` dla `RegType::dword` bez ochrony przed wyjątkiem (niekompletna naprawa z 5c-39) — zamiana na `std::from_chars`.
2. **`client/app/src/package_installer.cpp` (`replay_journal` / `uninstall`):** `fs::remove(target, ec)` przy `st.op == "remove"` nie zdejmował `FILE_ATTRIBUTE_READONLY` (niekompletna naprawa z 5c-43) — konsolidacja we wspólnym helperze `remove_file_clear_ro`.
3. **`server/gog/src/gog_ingest.cpp` (wznawianie v1):** `std::stoull` bez sprawdzenia `npos` i bez ochrony przed wyjątkiem przy uszkodzonym pliku stanu — zamiana na `std::from_chars`.

**Czego NIE dotyka:** API, bazy danych, UI, formatu manifestów, pozostałych modułów.

**Wykonanie (2026-12-16):**
- Zrealizowano wszystkie 3 poprawki z audytu zamknięcia Etapu 5 (`gog_windows.cpp`, `package_installer.cpp`, `gog_ingest.cpp`) oraz test regresji `update` z `FILE_ATTRIBUTE_READONLY` w `test_package_installer.cpp`.
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (736/736), `clang-format`, `clang-tidy` na 3 zmienionych plikach `.cpp`, 5 lintów Python.
- Nie sprawdzone lokalnie: build Release/ASan/Linux (sprawdza CI GitHub Actions).

### Plan: 5c-43 — 4 przypadki rozpoznawcze z zamknięcia 5c-38…5c-42 (2026-12-16)

Wszystkie 4 punkty z listy „Najpierw test, naprawa tylko gdy pokaże błąd” zostały potwierdzone w kodzie i dostają test + naprawę u źródła:
1. **`attrib +r` a odinstalowanie (`package_installer.cpp`):** przed `fs::remove` zdejmujemy `FILE_ATTRIBUTE_READONLY`, żeby pliki oznaczone `attrib +r` nie blokowały odinstalowania.
2. **„Napraw” po finalizacji przerwanej przed `done` (`game_actions.cpp`):** wspólny helper `gog_install_info` dla `install()` i `repair()`, żeby `repair` przekazywał pełne `GogInstallInfo` (`app`, `title`, `language`, `exe`, `arguments`, `working_dir`).
3. **`installSDB` przed `removesdb.cmd` (`gog_finalizer.cpp`):** pętla `admins` (w tym `removesdb.cmd`) wykonuje się przed `sdbs` (`installSDB`).
4. **`.info` bez limitu rozmiaru (`launcher.cpp`):** odczyt `goggame-*.info` ograniczony do `kMaxScriptBytes` (1 MiB); większe pliki są pomijane.

**Czego NIE dotyka:** serwera, UI, formatu manifestów, bazy danych, pozostałych akcji `GogFinalizer`.

**Wykonanie 5c-43 (2026-12-16):**
- Zrealizowano wszystkie 4 naprawy: zdejmowanie `FILE_ATTRIBUTE_READONLY` przed `fs::remove` w `PackageInstaller::uninstall`, pełne `GogInstallInfo` w `GameActions::repair`, kolejność `admins` przed `sdbs` w `GogFinalizer::finalize_into`, limit `kMaxScriptBytes` (1 MiB) przy odczycie `goggame-*.info` w `Launcher::tasks`.
- Dodano 4 testy regresji (`test_package_installer.cpp`, `test_game_actions.cpp`, `test_gog_finalizer.cpp`, `test_launcher.cpp`).
- Sprawdzone lokalnie: build `windows-msvc-debug`, `ctest -L fast` (735/735), `clang-format`, `clang-tidy` na 4 zmienionych plikach `.cpp`, 5 lintów Python (`check_secret_compare`, `check_sql_concat`, `check_qml_text`, `check_qml_buttons`, `check_path_utf8`).
- Nie sprawdzone lokalnie: build Release/ASan/Linux oraz testy na prawdziwych danych gier GOG (sprawdza CI GitHub Actions).

### Plan: 5c-38…5c-42 — długi sprzed 5c-35 z przeglądów Antigravity i audytu Copilota (2026-12-15)

Źródła: drugi raport `antigravity-advisor` (Antigravity) i audyt Copilota (AUD-01…06); każde ustalenie sprawdzone w kodzie.
Decyzje użytkownika 2026-12-15: `.lnk` z `Is64bit` akceptowane; zadanie startowe do wyboru w GUI (Wiedźmin 3:
`bin\x64` i `bin\x64_dx12`); jedna sesja UAC przy „Graj” i odinstalowaniu; limit 10 min dla ukrytych programów
administratora. Kolejność: od danych innych gier (5c-38). Każdy krok osobny PR z testami.

| krok | problem (źródło) | naprawa |
|---|---|---|
| 5c-38 | odinstalowanie usuwa całe drzewo klucza HKLM `[-klucz]` (wspólny klucz wydawcy innej gry) | klucz usuwany tylko pusty (bez wartości i podkluczy), w es-elevate `RegDeleteKeyEx`, nie z pliku `.reg` |
| 5c-38 | cofanie `setRegistry` w HKLM usuwa wartość zamiast przywrócić poprzednią | poprzednie wartości HKLM zapamiętane przed importem, przywracane |
| 5c-38 | `WindowsRegistry::read` w HKLM zawsze w widoku 32-bit (`key_exists` wg `wow64`) | widok wg `wow64` |
| 5c-38 | polecenie `reg` przyjmuje `drop_keys` także przy zapisie | `drop_keys` tylko przy usuwaniu |
| 5c-39 | `CancelIoEx` bez czekania na zakończenie (potok sesji) | `GetOverlappedResult(…, TRUE)`, potem zamknięcie |
| 5c-39 | potok sesji z domyślnym DACL | jawny DACL: bieżący użytkownik, Administratorzy, SYSTEM |
| 5c-39 | `launch_elevated` z ukrytym oknem czeka bez limitu | 10 min dla ukrytych, potem błąd kroku (widoczne okna bez zmian) |
| 5c-39 | wyjątki przy uszkodzonej bazie / odpowiedzi es-elevate (`to_number`, `stoi`, `json::parse`) | odczyt bez wyjątków, błąd kroku |
| 5c-39 | „Graj” i odinstalowanie: kilka okien UAC | jedna sesja jak instalacja (5c-23) |
| 5c-40 | AUD-01: `Server::stop` wraca przed końcem hashowania GOG (bez UAF — `std::async` czeka w destruktorze) | `stop` jawnie czeka (`join_pending`) |
| 5c-40 | AUD-04: zamykanie potoku panelu: `sleep` + `join` bez limitu | I/O nakładane i zdarzenie zamknięcia, bez `sleep` |
| 5c-40 | AUD-05: każde przekroczenie czasu DNS zostawia odłączony wątek | ograniczone wątki DNS z właścicielem w `HttpsClient` |
| 5c-40 | AUD-03: pełna kolejka panelu gubi ramkę końcową zadania | najpierw wypadają ramki postępu |
| 5c-41 | AUD-02: przerwane przenoszenie extras zostawia pliki w dwóch miejscach | przy błędzie przeniesione pliki wracają |
| 5c-41 | AUD-06: pliki bez wiersza w bazie zostają w `store/` | GC usuwa pliki bez wiersza starsze niż trwające zapisy |
| 5c-42 | „Graj” bierze pierwsze zadanie, finalizacja wpisuje do HKLM `EXE` zadanie `primary` (wbrew 5c-32) | jedna reguła dla obu |
| 5c-42 | brak wyboru zadania startowego (Wiedźmin 3: DX11/DX12) | lista wariantów w szczegółach gry (pad), wybór zapamiętany na grę, „Graj” go używa |
| 5c-42 | `.lnk` z warunkiem `Is64bit` pomijane | akceptowane (system 64-bit) |

Najpierw test, naprawa tylko gdy pokaże błąd: `attrib +r` a odinstalowanie; „Napraw” po finalizacji przerwanej przed
`done`; `installSDB` przed `removesdb.cmd`; `.info` bez limitu rozmiaru.

**Czego NIE dotyka:** model zaufania UAC (`root` od klienta), UI poza wyborem zadania i komunikatami, narzędzia w
Pythonie, wartość HKLM `EXE` po zmianie wyboru w GUI (zostaje reguła domyślna).

**Wykonanie 5c-38 (2026-12-16):** gałąź `etap5/debt-fixes`. Usunięto `[-klucz]` z `reg_file`; usuwanie pustych kluczy
HKLM przeniesione do `drop_empty_hklm_keys` (`RegQueryInfoKeyW` + `RegDeleteKeyExW` bez rekurencji, widok wg `wow64`,
od najgłębszych podkluczy). Krok `hklm` zapisuje w `undo_json` poprzednie wartości (`prev`) i przy odinstalowaniu
przywraca je zamiast usuwać. `WindowsRegistry::read` ujednolicone z `key_exists` (widok wg `wow64`). `es-elevate`
odrzuca `drop_keys` przy `remove == false`. Lokalnie: build Debug, testy fast 727/727, `clang-tidy` na 4 zmienionych
plikach `.cpp` (0 ostrzeżeń), linty sekretów/SQL/QML. **Niesprawdzone:** `drop_empty_hklm_keys` i `WindowsRegistry::read`
na prawdziwym rejestrze HKLM Windows z podniesieniem UAC na żywo.

**Wykonanie 5c-39 (2026-12-16):** gałąź `etap5/5c-39-uac`. W `ElevatedSession::open` dodano jawny DACL na potoku
sesji (SYSTEM, Administratorzy, bieżący użytkownik) oraz `GetOverlappedResult(..., TRUE)` po `CancelIoEx`. W
`launch_elevated` dodano limit 10 min dla ukrytych okien (`SW_HIDE`) z zakończeniem procesu i błędem kroku. Usunięto
rzucające konwersje `to_number`, `std::stoi` i `json::parse(...).as_array()` w `gog_elevated.cpp` i `gog_finalizer.cpp`.
W `GameActions::play` (ponowienie zaległego HKLM) i `GameActions::uninstall` otwierana jest jedna sesja UAC. Lokalnie:
build Debug, testy fast 728/728, `clang-tidy` na 5 zmienionych plikach `.cpp` (0 ostrzeżeń), linty sekretów/SQL/QML.
**Niesprawdzone:** jawny DACL potoku sesji z prawdziwym `es-elevate.exe` oraz limit 10 min w `launch_elevated` na żywo.

**Wykonanie 5c-40 (2026-12-16):** gałąź `etap5/5c-40-server`. AUD-01: `Server::stop` jawnie woła `GogIngest::join_pending()`.
AUD-03: `PanelSink::deliver` przy pełnej kolejce najpierw wyrzuca najstarszą ramkę `job_progress`, zachowując ramki końcowe.
AUD-04: `PipeServer` używa I/O nakładanego (`FILE_FLAG_OVERLAPPED`) i zdarzenia `stop_event`, bez pętli `sleep` i bez
`FlushFileBuffers` przy zatrzymywaniu. AUD-05: `HttpsClient` ma ograniczoną pulę wątków DNS (`DnsPool`, maks. 4 wątki,
`join()` w destruktorze) zamiast `std::thread::detach()`. Lokalnie: build Debug, testy fast 728/728 (w tym `es_srv_admin_ipc_tests`
75/75), `clang-tidy` na 3 zmienionych plikach `.cpp` (0 ostrzeżeń), linty sekretów/SQL/QML. **Niesprawdzone:** przeciążenie
kolejki `PanelSink` (>1024 ramek) i jednoczesne przekroczenie czasu >4 zapytań DNS na żywo.

**Wykonanie 5c-41 (2026-12-16):** gałąź `etap5/5c-41-data`. AUD-02: `PackageInstaller::relocate` zapamiętuje
przeniesione pliki i przy błędzie `fs::rename` lub aktualizacji bazy cofa je z powrotem do starego katalogu. AUD-06:
`ContentStore::gc_finish` po udanym przebiegu GC usuwa z `store/chunks/` pliki bez wiersza w tabeli `chunks` starsze
niż 1 h (`older_than_hour` przez `GetFileAttributesExW`, bez ruszania trwających zapisów). Lokalnie: build Debug,
testy fast 730/730 (w tym nowe testy AUD-02 i AUD-06), `clang-tidy` na 2 zmienionych plikach `.cpp` (0 ostrzeżeń),
linty sekretów/SQL/QML/path_utf8. **Niesprawdzone:** zachowanie na prawdziwym dużym magazynie serwera z równoległym
pobieraniem GOG.

**Wykonanie 5c-42 (2026-12-16):** gałąź `etap5/5c-42-launch-task`. Ujednolicono wybór domyślnego zadania w
`GameActions::install` (HKLM `EXE`) i `GameActions::play` (`tasks->front()`, jedna reguła z `play_tasks_of`). W
`Launcher` dodano `task_key`, `selected_task` i `select_task` (zapis per gra w tabeli `settings`), a w `lnk_task`
zaakceptowano wpisy z `check == Is64bit`. W szczegółach gry (`GameDetails.qml`, `ClientCore`, `AppState`) dodano
przycisk `WARIANT…` (pad i klawiatura, okno `OptionsDialog`) dla gier z wieloma zadaniami startowymi; „Graj” używa
zapisanego wariantu, HKLM `EXE` zostaje wg reguły domyślnej. Lokalnie: build Debug, testy fast 731/731 (w tym `qml.ui`
i nowe testy 5c-42), `clang-tidy` na `launcher.cpp` i `game_actions.cpp` (0 ostrzeżeń; `client/ui/src/*.cpp` pominięte —
preset tidy bez Qt), linty sekretów/SQL/QML/path_utf8. **Niesprawdzone:** wybór wariantu DX11/DX12 na żywo na
zainstalowanej grze (np. Wiedźmin 3) w GUI.

### Plan: 5c-35e — poprawki z niezależnego przeglądu 5c-35 (2026-12-15)

Przegląd `antigravity-advisor` (tylko odczyt) gałęzi `etap5/install-sdb`; ustalenia sprawdzone w kodzie przed zmianą.

| ustalenie | przyczyna | zmiana |
|---|---|---|
| linia `.cmd` pusta po rozwinięciu `%X%` → `toks.front()` na pustym wektorze | pusta linia odrzucana przed `expand_line` | pusta po rozwinięciu = pominięta; test |
| cofanie `regsvr32` wyrejestrowuje też biblioteki systemowe (`%windir%\system32\x.dll`) | `undo_of` bez sprawdzenia katalogu (port luki NXT) | odwrotność tylko dla pliku w katalogu gry (`root` także dla kroków z `.cmd`); test |
| cofanie reguły zapory usuwa każdą regułę o tej nazwie | `delete rule name=…` | `delete rule name=… program="<plik gry>"`; test |
| słownik LZMA z pliku bez limitu (do 4 GiB) | `dict_size` wprost z `galaxy_*.exe` | słownik ≤ `kMaxInnoHeader` (wynik i tak nie większy); test |
| samotny surogat UTF-16 w nagłówku Inno → wyjątek konwersji | `fs::path::u8string` rzuca | surogat bez pary → U+FFFD; test |
| skrypt `.bat` widzi `%1` w cudzysłowie także dla `-x` (`if "%1"=="-x"` przestaje działać) | 4d37c98: cudzysłów dla każdego elementu | cudzysłów tylko dla pustych i ze spacją/`&|<>^(),;=` (ścieżka skryptu zawsze); `/v:off`; test |
| krok administratora `.bat`/`.cmd` inaczej niż start gry (`cmd /c` bez `/d /s`, `%` w ścieżce nie sprawdzany) | dwie implementacje | jedna funkcja `infra::script_args` dla obu; `"`, `%`, nowa linia w ścieżce lub argumentach → odrzucone |
| kroki `.cmd` (regsvr32, netsh, sdbinst -u) z plikiem spoza katalogu gry (także UNC) wykonywane jako administrator | brak sprawdzenia z NXT `gogfinal.py` (`_inside(f, app)`) | krok pominięty z wpisem w dzienniku (NXT: błąd); `check_admin_op` wymaga pliku w `root` bez dowiązań |
| katalog roboczy kroku `exec` spoza gry (podłożona DLL) | `cwd` niesprawdzany | `cwd` tylko w `root` bez dowiązań, inaczej katalog programu |
| nazwa reguły zapory zakończona `\` psuje cudzysłów netsh | brak `\` w liście znaków | `\` w nazwie odrzucany |
| `{drive:{drive:…}}` — rekurencja bez limitu | `expand` woła sam siebie | głębokość ≤ 8 |
| `SET a=%a%%a%…` — wykładniczy wzrost; `%x:~1,2147483647%` przepełnia `long` | brak limitu, 32-bit `long` | linia po rozwinięciu ≤ 16 KiB (inaczej skrypt nieobsługiwany); `int64_t` |
| `REG_BINARY` o nieparzystej długości z `galaxy_*.exe` odrzucany | parzystość sprawdzana dla każdego pola | parzystość tylko dla napisów |
| `GOGGAME.SDB` odrzucany dopiero w es-elevate | porównanie rozszerzenia z wielkością liter | `lower` jak w planerze |
| wpis `Layers` z `galaxy_*.exe` bez `.exe` / spoza allowlisty psuje cały pakiet HKLM | brak `check_reg_value` w tej gałęzi | wpis sprawdzany, zły pominięty z notatką |
| `\0` w argumencie skryptu | nie było na liście | odrzucany |
| pulpit: powrót ze szczegółów zeruje filtr systemu do „Wszystkie” (TV przywraca) | `sidebar` przy tworzeniu ustawia indeks 0 i filtr | indeks z bieżącego filtra, zmiana filtra dopiero po inicjalizacji; test QML |

Drugi przebieg (Antigravity) zgłosił też problemy w kodzie sprzed tej gałęzi (5c-23, 5c-32: `drop_keys` przy zapisie,
DACL i `CancelIoEx` potoku, `launch_elevated` bez limitu, wyjątki z `to_number`/`stoi`/`parse`, widok 32-bit przy odczycie
HKLM, `[-klucz]` całego drzewa, cofanie `setRegistry` bez `prev`, „Napraw” z niepełnym `GogInstallInfo`, kilka okien
UAC przy „Graj”/odinstalowaniu, zadanie `EXE` w HKLM vs zadanie startowe, `.info` bez limitu) — osobny krok po decyzji
użytkownika, wypisane w PR.

**Czego NIE dotyka:** model zaufania sesji UAC (`root` od klienta, TOCTOU junction w `exec` — ten sam użytkownik, UAC
nie jest granicą bezpieczeństwa; opisane w PR), `start_elevated` (śledzi tylko główny proces — z planu 5c-37), koszt
czytania `galaxy_*.exe` przy liście zadań `.lnk`, forma `-conf=plik` w `args_in_root`.

**Wykonanie 5c-35…5c-37 i 5c-35e (2026-12-15):** gałąź `etap5/install-sdb`, PR #116. Lokalnie: testy fast 726/726,
QML 54/54, clang-tidy na zmienionych plikach (bez `client_core.cpp` — preset tidy bez Qt), linty sekretów/SQL/QML. Odczyt
59 instalatorów `galaxy_*.exe` z archiwum zgodny z NXT (2 celowe nadzbiory: `{{GUID}`, `{drive:{app}}`). 5c-37 (UAC przy
starcie) i 5c-36 sprawdzone na żywo przez użytkownika. Przeglądy: `antigravity-advisor` (dwa raporty; ustalenia
sprawdzone w kodzie przed zmianą, potwierdzone poprawione w 5c-35e, kod sprzed gałęzi wypisany wyżej), CodeQL `main`
0 alertów; zadanie Copilota w chmurze odrzucone (403). **Niesprawdzone:** świeża instalacja gry z `galaxy_*.exe`, `.lnk`,
`delRegistry` (Dragon Age), `installSDB` i krokami `.cmd` na żywo; cofanie reguły zapory z `program=`; `/v:off` przy
`DelayedExpansion` w rejestrze; katalog roboczy gry DOSBox z `args_in_root` na prawdziwej grze.

### Plan: 5c-37 — gra wymagająca administratora startuje z oknem UAC (2026-12-15)

Zgłoszenie: Wing Commander Prophecy po 5c-35 — „The requested operation requires elevation”. Sprawdzone na kopii
pliku z wpisem w `Layers` (HKCU): flagi trybu starszego Windows (`WIN95`, `WIN98`, `WINXPSP3`) dają w
`CreateProcess` błąd 740, `HIGHDPIAWARE` nie; bez `WIN98` gra pada (0xc0000005). Skrót GOG pokazuje wtedy UAC.
Decyzja użytkownika 2026-12-15: „UAC przy starcie”. Zmiana u źródła, we wspólnym `GameProcess::start`: przy
`ERROR_ELEVATION_REQUIRED` start przez `ShellExecuteEx` „runas” z katalogiem roboczym; koniec gry = koniec
procesu (bez Job Object). Obejmuje też gry z manifestem `requireAdministrator`.
**Czego NIE dotyka:** gier bez wymogu podniesienia (Job Object jak dotąd), wyboru zadania startowego, flag zapisywanych
przy instalacji (5c-35). Ograniczenie: procesy potomne gry z podniesieniem nie są śledzone.

### Plan: 5c-36 — powrót ze szczegółów gry bez przewijania biblioteki od początku (2026-12-15)

Zgłoszenie: po wyjściu ze szczegółów gry Cover Flow przewija się od pierwszej gry do ostatnio wybranej.
Przyczyna: ekran biblioteki powstaje na nowo (Loader), a przywrócenie pozycji ustawia `currentIndex` z animacją
(`highlightMoveDuration`), więc PathView przejeżdża przez wszystkie gry; to samo przy zmianie systemu (LB/RB).
Widok desktopowy: zaznacza przywróconą grę, ale nie przewija do niej siatki (gra poza ekranem).
Zmiana: w obu widokach jedna funkcja „skok do wiersza” bez animacji (TV: na czas skoku `highlightMoveDuration`
= 0; desktop: `positionViewAtIndex`), używana przy przywracaniu i zmianie systemu/filtra.
**Czego NIE dotyka:** nawigacji lewo/prawo (animacja zostaje), modelu biblioteki, Loadera w `Main.qml`.

### Plan: 5c-35 — zgodność instalacji GOG z GOG Galaxy i EmustartNXT: SDB, flagi zgodności, Execute (2026-12-15)

Zgłoszenie: Wing Commander Prophecy (klasyczny) pada zaraz po animacji 3dfx; ta sama gra z instalatora GOG
działa. Porównanie z instalacją GOG (`goglog.ini`, rejestr): pliki identyczne, różnica to baza zgodności
(`installSDB`) **i** flagi zgodności `AppCompatFlags\Layers` (`WIN98 HIGHDPIAWARE`). Dopiero oba naraz uruchamiają grę.

**Źródła wiedzy (tylko odczyt):** EmustartNXT `gogfinal.py` (akcje skryptu, `Execute`, zadania startowe),
`gogexec.py` (parser `.cmd`), `gogadmin.py` (kroki administratora i ich sprawdzanie), `goginno.py` (rejestr
z nagłówka Inno `galaxy_*.exe`); GogGui `app.py` (`supportData`, `setIni` — podzbiór NXT, nic nowego);
PyLinksWeb `export.py` (tylko wybór zadania startowego, jak 5c-32).

**Przegląd biblioteki** (archiwum GOG, 2055 `.info`, 481 `.script`): `setRegistry` 1354, `supportData` 313,
`savePath` 239, `setIni` 155, `Execute` 107, `installSDB` 39, `delRegistry` 15, `saveToFile` 4, `deleteData` 3,
`createShortcut` 2; `compatibilityFlags` w ok. 300 zadaniach (45 gier); zadania `.lnk` 7, `.bat` 4;
`Execute`: `gameux.cmd` 30, `galaxy_*.exe` 24, `firewall.cmd` 16, `directplay.cmd` 8, `setres.exe` 5,
`regs.cmd` 5, `add_reg.cmd` 2, `ac3.cmd` 2, `clean.bat` 2, `{cmd}` 2, `removesdb.cmd`/`rmsdb.bat` 3,
po 1: `physx…msi`, `wmfdist.exe`, `vegastimeorder.exe`, `regvs.cmd`, `regvideodll.exe`.

**Lista różnic i co z nią robimy:**

| Co | GOG / NXT | U nas teraz | Zmiana |
|---|---|---|---|
| `installSDB` | `sdbinst -q`, cofane `-u -g GUID` (NXT) | pomijane | krok UAC w sesji #107, cofany przy odinstalowaniu |
| flagi `compatibilityFlags` z `.info` | instalator GOG: `AppCompatFlags\Layers` | brak | wpis w `Layers` (HKCU od razu, HKLM w sesji UAC), cofany |
| flagi z `galaxy_*.exe` (Inno) | NXT: wpisy rejestru z nagłówka Inno | brak | port `goginno` (tylko odczyt nagłówka, bez uruchamiania) |
| `.cmd`: `REG ADD`, `netsh` (zapora), `regsvr32`, `DISM DirectPlay`, `sdbinst -u` | NXT: własne kroki, cofane | pomijane | port parsera i kroków administratora |
| `gameux.cmd` | NXT: pomijany | pomijany | bez zmian (Eksplorator gier Windows) |
| inny `.exe`/`.cmd` z `runAsAdmin` | NXT: uruchamiany w kroku administratora, tylko z katalogu gry | pomijany | krok `exec` w sesji UAC, te same sprawdzenia co NXT |
| `.exe`/`.cmd` bez `runAsAdmin` (`clean.bat`) | NXT: uruchamiany od razu | pomijany | uruchamiany bez UAC, tylko z katalogu gry |
| `attrib +r` (`{sys}`) | NXT: plik gry tylko do odczytu | pomijany | port |
| `delRegistry` | NXT: wartość HKCU/HKLM usuwana, przywracana przy cofnięciu | pomijany | port |
| zadania `.lnk` | NXT: cel z wpisów rejestru `galaxy_*.exe` | pomijane | port |
| zadania `.bat`/`.cmd` | NXT: uruchamiane (`cmd /c`) | tylko `.exe` | `cmd.exe /c` z pełnej ścieżki, argumenty bez znaków cmd |

**5c-35d (2026-12-15), uzupełnienie:** odczyt nagłówka Inno wymaga dekodera LZMA1 — nowa zależność vcpkg `liblzma`
(xz, biblioteka bazowa: `es_cli_app` budowane też bez Qt). Sprawdzone na archiwum: 59 plików `galaxy_*.exe`, wszystkie
z nagłówkiem Inno 5.5.0 (u); 57 ma wpisy do odtworzenia (klucze gier, `Layers`, `DirectDraw\Compatibility`). Filtr jak
NXT `game_registry`: bez wpisów GOG.com i deinstalatora, bez `Tasks`, bez `Check` innego niż `Is32bit`/`Is64bit`, bez
symboli Inno, których nie znamy (`{code:…}`, `{uninstallexe}`, `{group}`); język instalacji gry. Wpisy `Layers` przez
ten sam filtr flag co `compatibilityFlags` (bez `RUNASADMIN`, decyzja 2026-12-15), reszta przez `setRegistry`.
| `deleteData`, `createShortcut` | NXT: pomijane | pomijane | bez zmian, widoczne w dzienniku |

**Uzupełnienie 2 (2026-12-15):** skrypty `.bat`/`.cmd` — każdy element w cudzysłowie, odrzucane tylko `"`, `%` i nowa
linia (decyzja użytkownika; `&` w ścieżce działa). Poprzedni EmuStart uruchamiał gry GOG tylko jako `.exe` bez powłoki
(`gogfinal.start`), więc reguła niczego mu nie odbiera. Różnica znaleziona przy tym przeglądzie: EmuStart i NXT
`_args_in_root` — zadanie bez `workingDir`, a plik z argumentów (DOSBox: `-conf x.conf`) leży w katalogu gry, nie obok
programu → katalog roboczy = katalog gry; u nas brak (gra DOSBox nie znajdzie `.conf`). Port do `Launcher::play`.

**Czego NIE dotyka:** redist (`gogr:`), `supportData`/`setIni`/`setRegistry`/`saveToFile`/`savePath` (już są),
wybór zadania 5c-32, serwer, UI poza komunikatem kroku. Bez DOSBox „Uruchom z diagnostyką” (osobny krok).

**Ryzyko (ADR 0010):** baza SDB i flagi w HKLM działają systemowo; `exec` uruchamia program producenta
z prawami administratora (jak GOG Galaxy). Zabezpieczenia jak w NXT: tylko pliki z katalogu gry, bez dowiązań,
pełne ścieżki programów systemowych, argumenty `.cmd` bez `&|<>^%"`.

### Plan: 5c-23 — jedno okno UAC na całą instalację gry GOG (2026-12-15)

Prośba użytkownika: jedno UAC na początku instalacji dla wszystkich pakietów zamiast osobnego okna dla każdego
redist i importu HKLM; wybrany wariant b (okno od razu po ZAINSTALUJ/NAPRAW) po przedstawieniu ryzyka. Zmienia
ADR 0010 (brak programu EmuStart z podniesieniem) — aktualizacja ADR i przegląd bezpieczeństwa w tym PR.

- `es-elevate.exe` (bez Qt, obok `es-client.exe`): uruchamiany raz z UAC (`runas`) na początku instalacji albo
  naprawy gry GOG; łączy się z potokiem nazwanym klienta (losowa nazwa, `PIPE_REJECT_REMOTE_CLIENTS`) i przyjmuje
  polecenia **tylko** od procesu-rodzica (`GetNamedPipeServerProcessId` = PID z argumentu, obraz procesu =
  `es-client.exe` z katalogu `es-elevate`). Kończy się z zamknięciem potoku (koniec instalacji albo klienta).
- Dwa polecenia, każde sprawdzane w procesie z podniesieniem tak jak dziś w kliencie:
  - `redist`: `id` z tablicy klienta (argumenty z tablicy, nie z polecenia) + ścieżka instalatora →
    `run_redist_checked` (podpis Authenticode z allowlisty albo znany SHA-256, uchwyt bez współdzielenia zapisu);
  - `reg`: wartości HKLM (nie plik) → `check_reg_value`/`allowed_subkey` każdej wartości i klucza → plik `.reg`
    tworzony przez `es-elevate` (ta sama procedura `CREATE_NEW` + uchwyt tylko do odczytu) → `reg.exe import`.
  Inne polecenia, zła wartość albo nieznany redist = odmowa (wpis w logu).
- Klient: `GameActions` otwiera sesję podniesienia na czas instalacji/naprawy gry GOG; `GogFinalizer` wysyła
  import HKLM i redist do sesji (`set_reg_importer`, `set_redist_runner`). Odmowa w oknie UAC: jak dziś — gra
  działa, kroki `pending`, bez kolejnych okien w tej instalacji. Bez sesji (np. odinstalowanie): jak dziś, jedno
  UAC na krok.
- Kod pliku `.reg` wydzielony z `GogFinalizer::import_hklm` do wspólnej funkcji (klient i `es-elevate`).
- Paczka: `es-elevate.exe` w komponencie `klient`; test dymny CI: `--version`.
- Testy: obsługa poleceń (zła operacja, wartość spoza allowlisty, nieznany redist, binarne dane), kodowanie
  wartości w obie strony, finalizator z importerem sesji (bez okna UAC per krok), instalacja gry z redist i HKLM
  = jedno otwarcie sesji.

Czego NIE dotyka: odinstalowania (jedno UAC jak dziś), listy dozwolonych kluczy i redist, pobierania, serwera.
Ryzyko (ADR 0010): przez czas instalacji proces z podniesieniem wykonuje kroki z allowlisty bez kolejnego okna;
kod wstrzyknięty do `es-client.exe` mógłby to wykorzystać (zapis HKLM pod `Software\<wydawca>`, podpisane redist).

Zmiany po własnym przeglądzie bezpieczeństwa: `redist` przyjmuje tylko `id` (prosty znakowo, z tablicy) — instalator
wybiera `es-elevate` z `<folder klienta>/redist/<id>/`, nie ścieżkę od klienta; `es-elevate` nie zapisuje w
folderze klienta (plik `.reg` w `%SystemRoot%\Temp`, bez własnego dziennika) — folder można zamienić na
dowiązanie do katalogu systemowego; `SECURITY_IDENTIFICATION` przy łączeniu z potokiem; klient sprawdza, że po
drugiej stronie jest uruchomiony przez niego `es-elevate`. ADR 0010: dopisane ryzyko podmiany plików w folderze
klienta przed oknem UAC.

Poprawka po próbie użytkownika (2026-12-15, dwa okna UAC przy NAPRAW CK2): `es-elevate` uruchamiał `reg.exe` i
redist czasownikiem „runas”, choć sam ma podniesienie — `launch_elevated` w procesie z podniesieniem uruchamia
zwykle (bez „runas”). Klient zapisuje stan sesji (aktywna/odmowa/błąd z przyczyną) w `data/logs/es-elevate.log`,
żeby odróżnić drugie okno od powrotu do starego trybu po błędzie sesji.

Druga próba (2026-12-15): jedno okno UAC, ale `es-elevate.log`: „es-elevate nie połączył się z klientem” — klient
nadawał potokowi nazwę base64url, `es-elevate` przyjmuje tylko szesnastkową i kończył się od razu (naprawa CK2 nie
miała już kroków z podniesieniem, więc nie było drugiego okna). Jedna para funkcji `new_pipe_token`/
`valid_pipe_token` dla obu stron i test, że nazwa klienta przechodzi sprawdzenie.

**Wykonanie (2026-12-15):** `ctest -L fast` 691/691 (polecenia: allowlista HKLM, drzewa systemowe, `id` ze
ścieżką, nieznany redist, odpowiedzi spoza kontraktu; finalizator z sesją bez własnego UAC, odmowa = `pending`,
bez sesji jak dawniej; instalacja i naprawa = jedno otwarcie sesji), clang-tidy na nowych źródłach i linty bez
uwag, `es-elevate --version`, paczka klienta zawiera `es-elevate.exe`. Nie sprawdzono: prawdziwego okna UAC i
potoku z podniesieniem (test na żywo po stronie użytkownika), przeglądu przez osobnego recenzenta bezpieczeństwa.
GRAJ nadal ponawia czekające wpisy HKLM własnym oknem UAC (poza zakresem).

### Plan: 5c-32 — zadanie startowe gry GOG jak w GOG Galaxy (2026-12-15)

Zgłoszenie użytkownika: Wing Commander Prophecy 30th nie startuje, bez żadnego komunikatu (sesja ~12 s). Przyczyna:
`Launcher::tasks` brał tylko zadania z `category == "game"`. Zadanie główne tej gry to `Launcher.exe`
(`category: "launcher"`, `isPrimary`), a dwa zadania gry (`prophecy.exe`, `Secret Ops\secretops.exe`) są ukryte
(`isHidden`). Klient uruchamiał więc ukryty `prophecy.exe` bez launchera. Reguła działała już w EmustartNXT
(`gogfinal.pick_play_task`, 2026-11-16) i nie została przeniesiona.

- `Launcher::tasks` (jedno miejsce wyboru: GRAJ i wartość `exe` w `GOG.com\Games\<pid>` przy finalizacji) wybiera
  zadanie tak jak EmustartNXT:
  - brane są zadania `FileTask` z plikiem `.exe`, najpierw widoczne;
  - najpierw zadanie gry, potem zadanie główne;
  - ukryte zadanie gry tylko wtedy, gdy obok jest widoczny launcher i jest to jedyny plik gry (Wiedźmin 3,
    Cyberpunk: REDprelauncher). Przy kilku wariantach (np. Prophecy i Secret Ops) zostaje launcher.
  Na liście jest najpierw wybrane zadanie, potem pozostałe widoczne; ukryte nie trafiają na listę.
- Testy: launcher z dwoma ukrytymi grami → `Launcher.exe`; launcher z jedną ukrytą grą → gra; widoczna gra przed
  launcherem; dokument (`.txt`) pominięty.

Czego NIE dotyka: wyboru zadania w interfejsie (lista dalej niewidoczna, GRAJ bierze pierwsze), skrótów `.lnk` z
`galaxy_*.exe`, akcji `Execute`/`installSDB` (osobny plan, na bazie PR #107), sesji UAC, serwera.

**Wykonanie (2026-12-15):** `ctest -L fast` 706/706 (nowy test: WCP 30th → `Launcher.exe`, Wiedźmin 3 →
ukryta gra, widoczna gra przed launcherem, dokument i `URLTask` pominięte), clang-tidy na `launcher.cpp` bez uwag,
linty bez uwag. Nie sprawdzono: startu WCP 30th na żywo (gra jest odinstalowana z klienta testowego) ani innych
gier z launcherem w bibliotece.

### Plan: 5c-31 — niestabilne testy pakietów: GC w fiksturze, test równoległego zapisu (2026-12-15)

Przyczyna (CI PR #113: „Pula pobierania” — `put_manifest: brak chunka`, „Bitmapa chunków” — timeout): fikstura
testów klienta uruchamia pełny serwer, który od razu planuje GC (pierwszy przebieg na świeżej bazie), a sama
zapisuje chunki do magazynu poza systemem zadań. GC nie widzi zadania zapisu (`kStoreWriters`), więc zamraża świeże
chunki bez manifestu i je usuwa. Produkcja jest chroniona (każdy zapis magazynu to zadanie z `kStoreWriters`).
1. `ServerOptions::schedule_maintenance` (domyślnie tak); fikstura klienta wyłącza harmonogram GC i `gog_verify`
   (testy GC uruchamiają je jawnie).
2. Zgłoszenie P1-1 (równoległy `WriteFile` z `OVERLAPPED` na uchwycie bez `FILE_FLAG_OVERLAPPED`): test
   deterministyczny — 8 wątków, 256 bloków w losowej kolejności offsetów, porównanie całego pliku. Kod zapisu
   zmieniany tylko, jeśli test pokaże błąd (dokumentacja `WriteFile`: na uchwycie synchronicznym zapis zaczyna się
   pod offsetem z `OVERLAPPED`, operacje na uchwycie są szeregowane).
3. Znalezione przy (1): panel (`AdminClient::start_job`) przyjmował przy nowym zadaniu 201, a serwer zgodnie z
   `admin-local.yaml` zwraca 202. Przycisk „uruchom GC” / „weryfikuj magazyn GOG” działał tylko wtedy, gdy
   harmonogram już miał to zadanie w kolejce (200); po zakończeniu dziennego przebiegu panel zgłaszał błąd. Klient
   przyjmuje 202 i 200; test zdarzeń panelu oczekiwał 201 (maskowane przez harmonogram). Pozostałe trasy panelu
   sprawdzone z kontraktem: zgodne.
Czego NIE dotyka: reguł GC, ochrony zadań zapisu, logiki pobierania.

**Wykonanie (2026-12-15):** P1-1 nie potwierdzone: nowy test (8 wątków, 256 bloków po 4099 B w losowej kolejności)
przechodzi 50/50; ten sam test z zapisem przez wspólny wskaźnik pliku (`SetFilePointerEx` + `WriteFile` bez
`OVERLAPPED`) pada 20/20, więc wykrywa opisany błąd. Kod zapisu bez zmian. `ctest -L fast` 705/705; testy pakietów,
panelu i `OffsetFile` po 10 powtórzeń bez błędu; clang-tidy bez uwag, linty OK. Niesprawdzone: przycisk w
prawdziwym panelu (tylko test klienta panelu); czy w CI niestabilność znika (przyczyna z logu CI i kodu, nie
odtworzona lokalnie przed poprawką).

### Plan: 5c-29 — gra rozpoznawana kluczem platformy, nie numerem serwera (2026-12-15)

Przyczyna: API i klient używały `games.id` serwera, ważnego tylko w jednej bazie. Po zmianie serwera klient miał
grafiki pod numerami nadanymi teraz innym grom (logo Ultimy na WC Prophecy). Poprzednie projekty używały numerów
platformy: GogGui/EmustartNXT numer produktu GOG, SteamLaunch `steam:<appid>`, EmustartNXT `savesync.game_id`
(system + nazwa) dla emulatorów. Decyzja użytkownika 2026-12-15: klucz platformy.
1. `api::GameKey` (tekst) i `valid_game_key`: `gog:<1–20 cyfr>`, `steam:<1–20 cyfr>`; `emu:<system>:<nazwa z DAT>`
   dochodzi w Etapie 6 (indeksowanie ROM-ów). Jedna reguła dla serwera i klienta.
2. Kontrakt (`openapi.yaml`, DTO): `LibraryItem.id`, `GameDetails.id`, `LibraryPage.deletes`,
   `MediaPlanItem.game_id`, `DeviceMediaItem.game_id`, `PlaySession.game_id`, wybory grafik i trasy
   `/games/{key}`, `/me/games/{key}/…` przyjmują i zwracają klucz.
3. Serwer: `games.id` zostaje wewnętrznym kluczem złączeń; klucz = `games.source` + `game_ext_ids.ext_id` tego
   źródła. Tłumaczenie klucz → numer na wejściu tras, numer → klucz w odpowiedziach (jedno miejsce w `GameStore`).
4. Klient: tabele `library`, `images`, `media_choice`, `runtime_bindings`, `save_locations`, `play_sessions`,
   `packages_installed.game_id` z kluczem tekstowym; QML dostaje klucz jako tekst.
5. Bez zgodności wstecznej: nowa wersja schematu klienta zakłada bazę od nowa (ponowna rejestracja).

Czego NIE dotyka: numerów wariantów ROM-ów i pakietów (`gog:<pid>` bez zmian), logiki pobierania GOG, panelu
lokalnego (już używa numerów produktu GOG).

Korekty w trakcie: (a) tłumaczenie klucz ↔ numer w zapytaniach `LibraryStore`, `MediaStore`, `AccountStore` i w
`GameService::resolve` (zamiast `GameStore`), bo tam powstają odpowiedzi; (b) `packages_installed.game_id` zostaje —
nigdy nie był zapisywany, a przebudowa tabeli z kaskadą `installed_units` groziła utratą instalacji; (c) zamiast bazy
od nowa migracja 2 `klucze_gier` tworzy od nowa tylko tabele gier i usuwa `library_rev` (pełna migawka), bez ponownej
rejestracji; (d) znaleziony błąd kolejności: `ensure_game` zapisywał grę i numer GOG w dwóch transakcjach — delta
między nimi pominęłaby grę bez klucza na zawsze; teraz `save_game(game, ext_id)` robi to w jednej.

**Wykonanie (2026-12-15):** klucz w DTO (`valid_game_key`), `openapi.yaml` (`GameKey`, `GameIdPath`), `events.md`,
`client-schema.md`; serwer: biblioteka, delta zdarzeń, `GET /games/{key}` (numer wewnętrzny → 422), plan i raport
grafik, sesje gry (nieznany klucz: sesja przyjęta bez zapisu); klient: migracja 2, `LibraryCache`, `PlayLog`,
`MediaSync`, `GameActions::view`, `Launcher::play`, UI i QML z kluczem tekstowym. Testy: klucz gry (poprawne i
odrzucone), ta sama gra na dwóch serwerach z różnymi numerami ma ten sam klucz, gra bez numeru nie wychodzi,
migracja 2 zostawia instalacje, numer wewnętrzny w trasie → 422. `ctest -L fast` 704/704, `tst_admin` 21/21,
clang-tidy bez uwag (pliki Qt UI poza bazą tidy, jak wcześniej), linty OK. Niesprawdzone: migracja na prawdziwej
bazie klienta i synchronizacja z serwerem testowym po wdrożeniu; trasy `/games/{key}/runtime` i `/me/games/{key}/…`
nie mają jeszcze obsługi w serwerze (tylko kontrakt); gry Steam nie mają jeszcze źródła numerów (Etap 5d/6).
CI: test wydajności `ctest -L perf` padł (fikstura bez numerów platformy → 0 gier); poprawiony, lokalnie 7/7.

### Plan: 5c-30 — ostrzeżenia QML: undefined w panelu i oknie opcji (2026-12-15)

Przyczyna (zgłoszenie 2026-12-15, konsola): `AdminMain.qml` dawał tabeli `columns` = undefined dla sekcji bez
tabeli (`DataTable.qml:14`, `reduce` z 5c-27); `OptionsDialog.qml:227` liczył `primaryLang` jako `on && atLeastOne`,
a sekcje DLC i extras nie mają `atLeastOne` (undefined do bool). Naprawa u źródła: mapa kolumn zwraca `[]`,
porównanie `=== true`. Przeszukane wszystkie QML klienta i panelu: innych takich wyrażeń brak. Testy QML
(`tst_actions`, `tst_admin`) kończą się błędem przy ostrzeżeniu z „undefined” (`failOnWarning`).
Czego NIE dotyka: wyglądu, układu tabel, logiki wyboru opcji.

**Wykonanie (2026-12-15):** bez poprawek test QML klienta pada, z poprawkami przechodzi; `tst_admin` 21/21 ze
strażnikiem. Niesprawdzone: czy `tst_admin` otwiera sekcję bez tabeli (strażnik panelu może nie złapać powrotu błędu).

### Plan: 5c-28 — nazwy plików GOG w standardowym zapisie Unicode (NFC) (2026-12-15)

GOG podaje część nazw w rozłożonym zapisie (NFD), np. mapa Heroes III: HotA `Le Mai\xCC\x82tre des Morts` („i” +
osobny daszek). Manifest przyjmuje tylko NFC, więc całe pobieranie gry kończyło się błędem. Decyzja użytkownika
(2026-12-15): zamieniać na standardowy zapis.
1. `manifest::to_nfc` (Windows `NormalizeString`) obok `is_nfc`.
2. `gog::gog_rel` = NFC + `common::safe_rel`: jedna reguła dla każdej ścieżki od GOG (pliki v1 i v2, katalog gry,
   `target` zależności, nazwy plików extras z adresu CDN).
3. Dwa pliki, które po zamianie mają tę samą nazwę: błąd „ścieżka powtórzona” (istniejąca reguła manifestu), bez
   nadpisania.

Czego NIE dotyka: reguły NFC manifestu (klient dalej dostaje tylko NFC), `common::safe_rel` (używany też przez
klienta i skrypty), nazw już pobranych gier.

**Wykonanie (2026-12-15):** fast 701/701 (nowe: `to_nfc`, `gog_rel`), clang-tidy zmienionych plików bez uwag. Nie
sprawdzono: pełne pobranie Heroes III: HotA po wdrożeniu (do sprawdzenia na serwerze testowym).

### Plan: 5c-27 — panel: lista nie skacze przy odświeżaniu, bieżące pobieranie zawsze widoczne (2026-12-15)

Zgłoszenie: (1) gdy w tabeli jest zaznaczony wiersz, co 2 s widok wraca do niego — nie da się przewinąć listy;
(2) nowe zadania w kolejce wypychają trwające pobieranie z dolnej belki (zrzut: belka pokazuje trzy zadania
„w kolejce”, pobieranie Control 17,9 z 26,5 GB nie jest widoczne).

Przyczyny: (1) `DataTable` po każdej nowej liście przewija do zaznaczonego wiersza (`positionViewAtIndex`); dawniej
lista przychodziła rzadko, od 5c-25 widoczna sekcja odświeża się co 2 s. Zaznaczenie trzyma się numeru wiersza:
nowe zadanie na górze listy przesuwa je na inne zadanie (PAUZA/ANULUJ trafiłyby w inne). (2) Belka bierze pierwsze
trzy aktywne zadania w kolejności listy (najnowsze najpierw), bez względu na to, które trwa.

Zmiany (wspólne mechanizmy, wszystkie sekcje naraz):
- `DataTable` (jedyna tabela panelu): odświeżenie zostawia miejsce przewinięcia; widok przewija się do wiersza tylko
  przy wyborze klawiszami; zaznaczenie trzyma się klucza wiersza (`id`, ustawienie `key`, gra `productId`, extras
  `productId`+`extraId`), nie numeru. `applySection` nie podmienia listy, gdy przyszła ta sama.
- Dolna belka w dwóch połowach: lewa — kolejka (najpierw trwające, potem wstrzymane i ponawiane, potem w kolejce;
  bez zadania z prawej); prawa, od środka do prawej krawędzi, cała wysokość belki — bieżące zadanie (trwające;
  pobieranie gry przed innymi): logo gry, nazwa, faza, duży pasek, ilość, prędkość, czas do końca.
- Logo: nowa trasa panelu `GET /admin/gog/games/{product_id}/logo` (bajty obrazu z magazynu grafik serwera, 404 gdy
  gra nie ma grafik — wtedy tytuł) i dostawca obrazów panelu (`image://gog`).
- Grafiki przy synchronizacji (prośba 2026-12-15: „logo powinno pojawić się od razu … najlepiej przy
  synchronizacji”): `gog_library_refresh` dostaje fazę `media` — posiadane gry jeszcze niepobrane dostają grafiki
  GOG (okładka, tło, logo) od razu, paczkami po 10, wznawialnie (`media_after`). Grafiki są w magazynie i w
  `gog_media` (klucz: produkt GOG); przy pierwszym pobraniu gry `fetch_image` wiąże je z grą (gra bez domyślnej
  grafiki tego rodzaju dostaje ją, `add` nie duplikuje treści).

Czego NIE dotyka: klienta (biblioteka ma własny model, bez odświeżania co 2 s; gry nadal pojawiają się u klientów
dopiero po pobraniu na serwer — synchronizacja nie tworzy gier w bibliotece), harmonogramu zadań serwera. Opisy
gier zostają przy pierwszym pobraniu: zapisują się do gry w bibliotece, a utworzenie jej wcześniej pokazałoby ją
klientom — osobna decyzja.

**Wykonanie (2026-12-15):** `DataTable` — `view.model` ustawiany w `onRowsChanged` z zachowaniem `contentY`,
zaznaczenie po kluczu (`keyOf`), przewinięcie do wiersza tylko przy zmianie wyboru; bez `currentIndex`. `AdminState`:
`rebuildActivity` sortuje (trwa, wstrzymane/ponawiane, kolejka), bieżące (`current`) bez linii po lewej; logo przez
`AdminWorker::logo` → `GogLogoProvider` (`image://gog/<id>#n`, rejestrowany w `AdminState::create`). Serwer:
`MediaStore::gog_logo`, `MediaService::gog_logo`, trasa w `AdminDispatcher` (`media` w konstruktorze),
`GogLibrary::prefetch_media`, `fetch_image(pid, optional<game_id>, …)`, `GogSync::library_media`/`library_done`.
Kontrakt: `admin-local.yaml` (`adminGetGogGameLogo`), `events.md` (fazy `media`). Testy: QML `tst_admin` 21/21
(nowe: przewinięcie zostaje po odświeżeniu, zaznaczenie po kluczu przy nowym zadaniu na górze, bieżące pobieranie
w prawej połowie z tytułem zamiast logo; trzy stare zaktualizowane do podziału belki); serwer: grafiki przed
pobraniem i wiązanie przy pobraniu, faza `media` synchronizacji na 12 grach (dwie paczki, brak gier u klientów),
trasa logo (200 z typem, 404, 422). Szybkie testy 692/692, lintery, clang-tidy bez nowych uwag.
Niesprawdzone: wygląd belki na żywo (panel na serwerze testowym po wdrożeniu), wczytanie logo przez dostawcę obrazów
w uruchomionym panelu (test sprawdza tylko tytuł zamiast logo), synchronizacja na prawdziwym koncie GOG (czas fazy
`media` przy setkach gier: jedno zapytanie v2 i do trzech grafik na grę, ograniczone tempem klienta HTTPS).

Dopisane po wdrożeniu (pytanie „ile czekać na logo”): pobieranie gry zaczyna od `prefetch_media` (raz na grę
w uruchomieniu serwera, także po wznowieniu), więc logo bieżącego pobierania jest w magazynie od pierwszego kroku,
nawet gdy synchronizacja jeszcze go nie pobrała; panel bez logo ponawia prośbę co 30 s. Test: logo po pierwszym
kroku `gog_ingest`, gra w bibliotece dopiero po pobraniu, potem logo związane z grą. Szybkie testy 693/693.
Po wdrożeniu: ręczna synchronizacja (priorytet 1) w fazie `media` blokowała pobieranie gier na ok. 10 min (583 gry,
ok. 1 gra/s; zadania wykonują się po kolei). Pierwsza poprawka (priorytet −1) łamała kontrakt (`priority` 0–100):
panel odrzucał listę zadań i padał (przepełnienie stosu przy wyjątku parsowania w wątku roboczym; stos zebrany
z wersji debug podłączonej do serwera testowego). Ostatecznie: faza `media` przed każdą paczką sprawdza
`JobStore::other_due` i gdy czeka inne zadanie, odkłada się o `kMediaYieldMs` (30 s) — priorytet bez zmian.
Test: z czekającym innym zadaniem żadna grafika nie powstaje, po 30 s faza kończy pracę.
Pozostałe ryzyko: panel pada na odpowiedzi spoza kontraktu (zamiast komunikatu) — osobna naprawa.

Po wdrożeniu 2 (plan, 2026-12-15): (1) logo na belce nigdy się nie pokazywało — w `AdminMain.qml` `visible: status
=== Image.Ready` czytało `status` jako id paska stanu okna, nie stan obrazu; teraz `gameLogo.status`, test z
wczytanym obrazem. (2) GOG nie podaje logo w v2 dla ok. 28% gier (161 z 576, np. Agarest). Jak GogGui: gdy v2 nie
ma `logo`, logo produktu `api.gog.com/products/{id}` → `images.logo2x` (inaczej `logo`), adres
`//images-N.gog-statics.com/…` sprowadzony do `https://images.gog-statics.com/…` i sprawdzony tą samą regułą.
Jedna funkcja `GogLibrary::images_of` dla synchronizacji i pobierania. Czego NIE dotyka: klient (logo produktu
to obraz z tłem, nie przezroczysty — w kliencie wygląda jak plakietka), gry, które już mają logo z v2.
(3) Gra pomijana przez fazę grafik i `gog_check`, gdy ma logo (`GogStore::has_logo`; dotąd: jakąkolwiek grafikę) —
161 gier bez logo dostaje je przy najbliższej synchronizacji. (4) Tabele panelu: wolne miejsce okna dla pierwszej
kolumny (`DataTable.firstExtra`), tytuły bez ucinania na szerokim oknie. (5) Błąd kanonicznej postaci manifestu
pokazuje tekst z bajtami `\xHH` (np. ścieżka pliku Heroes III: HotA), bez zmiany reguły NFC.
Panel pokazuje tę nazwę pliku w uwagach zadania (zamiast ogólnego „nie udało się odczytać listy plików”); pierwsza
kolumna zostawia 340 px na przyciski wiersza.
**Wykonanie (2026-12-15):** fast 694/694, `tst_admin` 21/21, linty i clang-tidy zmienionych plików bez uwag. Nie
sprawdzono: ręcznie logo produktu w kliencie (wygląd plakietki), która ścieżka HotA łamie NFC (po wdrożeniu).

### Plan: 5c-26 — audyt po naprawach: ścieżki UTF-8, ponowna rejestracja klienta (2026-12-15)

Audyt całego repozytorium po 5c-20…5c-25 (zlecenie użytkownika: duplikacja, kolejność wykonania, cykl życia,
integracja napraw). Potwierdzone problemy i naprawa u źródła:

1. **Ścieżka ↔ UTF-8 dwiema drogami (P1).** Siedem lokalnych kopii poprawnej konwersji (`utf8_of`, `utf8_name`,
   `utf8`, `from_utf8`, `path_of`, `utf8_path`, jedna nieużywana) i ponad 30 miejsc z `path::string()`,
   `fs::path(std::string)` albo ręcznym `std::u8string(…)`. Na Windows `string()` / `path(std::string)` idą przez
   stronę kodową ANSI: polskie znaki zniekształcone, inne — wyjątek. Skutek potwierdzony testem: ekran gry
   sprawdzał pliki extras pod złą nazwą; extras z polskimi znakami wyglądały na usunięte ręcznie (5c-17) i klient
   kasował ich wpis razem z plikami. Także: nazwy plików extras w oknie wyboru, katalog `extras/<Gra>` przy
   odinstalowaniu gry, katalogi gier (`games/<install_dir>`) w instalatorze, komunikaty błędów serwera i
   przejęcia archiwum. Naprawa: jedna para `es::common::utf8_of` / `es::common::path_of` (`es/common/path.hpp`),
   wszystkie kopie usunięte, wszystkie miejsca przez nią; lint `tools/check_path_utf8.py` w CTest
   (`lint.path_utf8`) — `string()` i ręczna konwersja to błąd. Niejawnego `ścieżka / std::string` lint nie widzi.
2. **Ponowna rejestracja klienta zostawiała bibliotekę starego serwera (P2).** `since` starego serwera mieści się
   w dzienniku nowego (`min_rev ≤ since ≤ server_rev`), więc zamiast pełnej migawki przychodziła delta z innej
   bazy: stare gry zostawały, część nowych nie przychodziła; `hello` tego nie łapie, bo porównuje serwer z nowym
   urządzeniem. Naprawa: `LibraryCache::forget()` (wspólne czyszczenie z `apply`) przed zapisem nowego urządzenia.
3. **Ponowna rejestracja dublowała timery klienta (P2).** `openSession` tworzył przy każdym wywołaniu nowe timery
   harmonogramu i zgłoszeń urządzeń; po unieważnieniu stare działały dalej z unieważnionym tokenem. Naprawa:
   timery raz w `start`, sesja je uruchamia, jedno `endSession` (zamiast dwóch kopii) zatrzymuje wszystko,
   także porcje grafik w kolejce; `admin_` od nowa dla nowego urządzenia.

Sprawdzone bez zmian: współbieżność serwera (pętla zadań pod `db_mutex`, paczka skrótów GOG w tle przez
`std::async` z własnymi danymi, wątki weryfikacji, DNS z limitem czasu), wątek zdarzeń panelu, wszystkie odczyty
`chunk_md5c` po 5c-22/5c-24 (każdy z rozmiarem swojego pliku). Dwa mechanizmy odświeżania panelu (`showSection`
z 5c-25 i `liveRefresh` z 5c-11) zostają: pierwszy odświeża widoczną sekcję, drugi sekcje zależne od zadania
(np. tytuły gier w zadaniach) i od razu po końcu zadania.

4. **Strona kodowa procesu UTF-8 (decyzja użytkownika 2026-12-15).** Lint nie widzi niejawnego
   `ścieżka / std::string` ani konwersji w bibliotekach zewnętrznych (np. `fopen`, funkcje `…A` Win32). Manifest
   aplikacji `activeCodePage=UTF-8` (Windows 10 1903+) dla każdego programu projektu — klient, serwer, panel,
   pomocnicze, testy — dodawany jednym przejściem po wszystkich celach (`cmake/EsUtf8Manifest.cmake`), więc nowy
   program (np. `es-elevate`) dostaje go sam. Test: w procesie testu `GetACP() == CP_UTF8` i `path(std::string)`
   z polskimi znakami równe `path_of`. `utf8_of`/`path_of` i lint zostają (jawny zamiar, działa też bez manifestu).
5. Zgłoszenie 2026-12-15 (logo Ultima: Savage Empire przy Wing Commander Prophecy): po rejestracji na nowym
   serwerze klient zostawiał grafiki starego (`images` pod numerem gry), a nowy serwer nadaje te numery innym
   grom. `LibraryCache::forget` czyści też `images`, `media_choice`, `runtime_bindings`, `save_locations`
   (wszystko pod numerami gier serwera); instalacje (`packages_installed`, klucz: pakiet) i pliki grafik zostają.
   Nie dotyka: `play_sessions` niewysłanych do starego serwera (decyzja użytkownika); grafiki usuniętej przez
   serwer z gry przy tym samym serwerze (plan grafik tylko dodaje — pozostałe ryzyko). Test: `forget` czyści
   `images` i `media_choice`. Szybkie testy 692/692.

Czego NIE dotyka: formatu bazy i protokołu, PR #107 (sesja UAC — osobny przegląd), danych już zapisanych
na dysku pod zniekształconą nazwą (projekt przed przejściem; bez kompatybilności wstecznej).

**Wykonanie (2026-12-15):** pełny build debug, szybkie testy 691/691, w tym nowe: `forget`, extras z polskimi
znakami (bez poprawki test nie przechodzi — wpis i plik znikają), lint `path_utf8` + selftest. clang-tidy na 22
zmienionych plikach: bez nowych uwag (dwie stare w `admin/src/cli.cpp`, linie 37 i 128). Niesprawdzone:
ponowna rejestracja klienta na żywo (timery, czysta biblioteka), gra z polskimi znakami w `install_dir` na żywo,
`client_core.cpp` poza bazą clang-tidy (jak w CI). Uwaga z audytu: build przyrostowy po przełączeniu gałęzi
zostawił uszkodzone `es_manifest.lib` i `es_qml_tests.exe` (bez importów DLL) — czyste przebudowanie celu pomogło.
Punkt 4 (manifest UTF-8): pełny build debug — wszystkie 29 przebudowanych programów ma `activeCodePage`;
szybkie testy 692/692, nowy test potwierdza `GetACP() == CP_UTF8` w procesie testu i `path(std::string)` jako
UTF-8. Niesprawdzone: paczka release i klient/serwer/panel uruchomione z nowym manifestem na żywo; `es-admin.exe`
w buildzie debug nieprzebudowany (plik zablokowany przez otwarty panel).

### Plan: 5c-25 — kopiowanie linku rejestracji w panelu (2026-12-15)

Zgłoszenie: w panelu nie da się skopiować nowego kodu ani linku rejestracji, a klient przyjmuje tylko pełny link
(z odciskiem klucza serwera). Zmiana: tekst kodu i linku do zaznaczenia myszą (`TextEdit` tylko do odczytu) i
przycisk „KOPIUJ LINK” (schowek przez niewidoczny `TextEdit`, bez kodu C++); po nowym kodzie napis wraca do
„KOPIUJ LINK”.

Czego NIE dotyka: tworzenia kodów, ekranu rejestracji w kliencie, innych tabel panelu.

Dopisane (zgłoszenie: lista urządzeń się nie odświeża, a przycisk „Odśwież” miał zniknąć): na żywo odświeżały się
tylko sekcje zależne od zadań (`job.progress`) i zgłoszenia (zdarzenie), a przycisk zostawiono „jako zapasowy”
(5c z 2026-12-10). Urządzenia po rejestracji klienta, stan kodów, konta, ustawienia i katalogi zmieniają się poza
panelem i bez zdarzenia — wymagały przycisku. Zmiana dla wszystkich sekcji naraz: otwarta sekcja odświeża się sama
co 2 s (cicho, pomijane przy trwającym wywołaniu; po zerwaniu połączenia to samo wywołanie łączy ponownie),
przycisk „Odśwież” usunięty. Klient: przycisku odświeżania nie ma (sprawdzone grep). Test QML: zmiana sekcji
zgłasza ją do odświeżania, w oknie nie ma „Odśwież”.

Dopisane (zgłoszenie: przyciski GOG w panelu ucięte za oknem; zawijanie zrobiono w 5e-11 tylko na ekranie gry w
kliencie): w panelu było sześć ręcznych odmian przycisku (`Rectangle` + `Text` + `MouseArea`) i rzędy `Row`, które
nie zawijają; w kliencie `Row` z przyciskami w oknie wyboru i zatwierdzaniu urządzenia. Nowy lint
`tools/check_qml_buttons.py` przed zmianą: 14 miejsc. Zmiana dla wszystkich naraz: jeden przycisk `ActionButton`
(moduł EmuStart, używany też przez panel; `marked` dla zaznaczenia z nawigacji rodzica, wysokość jako
`implicitHeight`) i jeden rząd `ButtonRow` (Flow — zawija). Panel: przyciski GOG, logowanie GOG, URUCHOM GC,
KOPIUJ LINK, filtr extras, formularze kont i katalogów, akcje wierszy tabeli. Klient: ekran gry, okno wyboru,
zatwierdzanie urządzenia. Jedyny wyjątek, opisany w kodzie: akcje wiersza tabeli w jednej linii wiersza (stała
wysokość, przy prawej krawędzi, nie wychodzą za okno). Lint w CTest (`lint.qml_buttons`) pilnuje, żeby nie wróciło.
Test QML: wąskie okno — przyciski GOG w kilku liniach, żaden poza stroną. Czego NIE dotyka: pól tekstowych,
pozycji list (nawigacja sekcji, tabele), paska podpowiedzi pada i zakładek systemów w trybie TV (to nie przyciski).
### Plan: 5c-24 — weryfikacja magazynu GOG bez pętli pobierania (2026-12-15)

Zgłoszenie: zadania serwera — Neverwinter Nights Diamond, Enhanced Edition i NWN2 Complete pobierane od nowa co
~75 s (ponad 100 razy), w dzienniku „zły chunk usunięty, gry do ponownego pobrania: 3”. Przyczyna: GOG kompresuje
tę samą treść różnie w różnych grach — jeden SHA-256 ma wtedy kilka plików md5c o różnych rozmiarach
(`chunk_md5c`, w magazynie testowym 164 takie treści). `gog_verify_batch` brał rozmiar z `chunks` (jednej
postaci), więc drugi plik zawsze miał „zły rozmiar”: chunk usunięty, gry do ponownego pobrania, po pobraniu to
samo od nowa. Zmiana: każdy plik md5c sprawdzany z własnym rozmiarem (`chunk_md5c.csize`). Test: dwie kompresje
tej samej treści, weryfikacja bez złych chunków i bez zadań pobierania.

Czego NIE dotyka: wysyłania chunków (wybiera md5c o rozmiarze z `chunks`), naprawy prawdziwie złych chunków,
licznika `bad_total` (zostaje zawyżony z pętli), GC.

**Wykonanie (2026-12-15):** `ctest -L fast` 687/687; nowy test nie przechodzi bez poprawki i przechodzi z nią;
clang-tidy i linty bez uwag. Na magazynie testowym (przed usunięciem na prośbę użytkownika): wszystkie 40 259
chunków GOG mają plik md5c w postaci z `chunks` (wysyłanie), 536 manifestów 38 aktualnych wersji zgodnych z
magazynem, bez brakujących chunków. Nie sprawdzono: pełnego przebiegu weryfikacji na żywym serwerze po poprawce
(serwer testowy usunięty, nowy zaczyna od pustego magazynu).

### Plan: 5c-22 — manifest opisuje chunk tak, jak serwer go wyśle (2026-12-15)

Zgłoszenie: Dying Light „chunk pliku DW/SpeechEn.pak: size_mismatch”. Przyczyna: magazyn trzyma treść o danym
SHA-256 raz (`chunks`, `ON CONFLICT DO NOTHING`), a manifest jednostki opisywał chunk według źródła — wycinek SFC
jako `none` (22 B), choć ta sama treść była już zapisana jako chunk GOG `zlib` (14 B). Serwer wysyła postać
zapisaną, klient porównuje z `csize` z manifestu i odrzuca. Na serwerze testowym: 8 manifestów, 239 chunków.
Dotyczy wszystkich gier.

- `ContentStore::match_stored(files)`: `csize` i `comp` każdego chunka z wiersza `chunks` (brak wiersza =
  `missing`); wołają oba miejsca budujące manifesty (`gog_ingest`: jednostki gry/DLC/redist i extras).
- `put_manifest` odrzuca chunk o `size`/`csize`/`comp` innym niż w magazynie (`invalid`) — błąd nie trafi do paczki.
- Testy: magazyn (opis niezgodny odrzucony, `match_stored` bierze postać zapisaną), ingest (wycinek SFC, którego
  treść jest już chunkiem GOG `zlib`).
- Migracja 0014: aktualny build każdej pobranej gry wraca do `new` (jak `GogStore::reingest`), więc istniejące
  paczki są przebudowywane (chunki już są, pobierane są tylko manifesty CDN). Dopisane po próbie na serwerze
  testowym: POBIERZ dla gry z pobranym buildem robi tylko extras, więc same poprawione manifesty nie wystarczyły.
- Serwer testowy: POBIERZ dla 4 gier z niezgodnymi manifestami, potem WZNÓW w kliencie.

Czego NIE dotyka: formatu manifestu i klienta (weryfikacja chunków bez zmian), pobierania z CDN GOG, magazynu
chunków, extras poza opisem chunków, UAC (5c-23).

**Wykonanie (2026-12-15):** `ctest -L fast` 686/686 (magazyn: opis niezgodny odrzucony, `match_stored`; ingest:
wycinek SFC z treścią już zapisaną jako `zlib`; migracja 0014), clang-tidy na zmienionych źródłach i linty bez
uwag. Serwer testowy (kopia bazy `server.before-5c22.sqlite`): po migracji 12 buildów `new`, POBIERZ dla 4 gier
(Dying Light i trzy inne) zakończone, w aktualnych wersjach 0 niezgodnych opisów (przed: 239 w 8 manifestach).
Nie sprawdzono: instalacji Dying Light do końca w kliencie (WZNÓW — po stronie użytkownika); pozostałe 8 gier
przebuduje się przy najbliższym sprawdzeniu GOG.

### Plan: 5c-21 — odbicia bez ucięcia, żywe odbicia, rozmiar logo do wyboru (2026-12-14)

Zgłoszenia użytkownika do 5c-19 („odbicia nie powinny być ucięte”, „jak będą animowane okładki, odbicia też”,
„logo większe, wersja z wyborem 3 rozmiarów”), lista zaakceptowana 2026-12-14.

Zmienia:
1. Odbicie: zanika maską przezroczystości (`MultiEffect`), a nie zamalowaniem kolorem tła — na zdjęciu hero kolor
   odcinał się prostokątem i odbicie wyglądało na ucięte; wyższe (do 45% okładki).
2. Odbicie to żywa kopia kafelka (`ShaderEffectSource`), więc odbije też przyszłe animowane okładki; przy
   przewijaniu kopia stoi (wydajność). Bez GPU (renderowanie programowe) odbicia nie ma.
3. Logo większe; tymczasowe ustawienie „Logo gry (TV)”: małe / średnie / duże (domyślnie średnie), do wyboru
   przez użytkownika — potem zostaje jeden rozmiar, a opcja znika.

Czego NIE dotyka: odtwarzania animowanych grafik (okładki, hero) — serwer i klient nie mają jeszcze ścieżki dla
grafik animowanych (GOG daje statyczne); osobny krok po decyzji o wariancie animacji hero.

Przy okazji (znalezione przy wdrożeniu):
- Maska `MultiEffect` jest domyślnie progowa — pierwsza wersja urywała odbicie linią (zrzut użytkownika 23:36);
  `maskSpreadAtMin: 1` daje płynne zanikanie.
- Dostawca obrazów: sama szerokość dekodowania (tło hero) skalowała do 0×0 i tło się nie wczytywało; drugi wymiar
  z proporcji. Samosprawdzenie w `tst_main.cpp`.
- Skan importów QML do paczki zależy teraz od plików QML `es_ui` — wcześniej nowy import (`QtQuick.Effects`) nie
  trafiał do paczki przy przyrostowym buildzie i klient z paczki nie startował.

**Wykonanie (2026-12-14):** `ctest -L fast` 683/683 (QML: domyślny rozmiar logo, ustawienie małe/średnie/duże;
dostawca obrazów: 400×200 przy szerokości 100 → 100×50), klient release z paczki startuje (bez błędu QML i
wczytywania tła). Nie sprawdzono: wyglądu odbić po poprawce maski (do oceny przez użytkownika na ekranie),
odbić przy renderowaniu programowym (celowo wyłączone).

### Plan: 5c-20 — grafiki zgodne z dyskiem klienta (2026-12-14)

Zgłoszenie użytkownika („żeby pobierał hero i logo”): jedna gra (Worlds of Ultima) bez tła, logo i okładki u
klienta, choć serwer je ma. Przyczyna: serwer pamięta w `device_media`, co urządzenie ma, i tego nie wysyła; wpis
rozjechał się z dyskiem klienta. Plan zaakceptowany 2026-12-14. Reguła dla wszystkich gier i rodzajów grafik.

Zmienia:
1. `DELETE /devices/me/media`: serwer zapomina listę urządzenia.
2. Klient raz na uruchomienie woła go przed planem: plan obejmuje wszystko, pliki obecne na dysku tylko się
   zgłaszają (bez pobierania), brakujące pobierają się ponownie.
3. Test: baza klienta odtworzona od zera, serwer z wpisem „ma” — po `forget` grafika wraca.

Czego NIE dotyka: wyboru grafik, rodzajów, kodowania, pobierania grafik z GOG przez serwer.

**Wykonanie (2026-12-14):** `ctest -L fast` 683/683 (nowy test na prawdziwym es-server: baza klienta odtworzona,
bez `forget` 0 grafik, po `forget` grafika wraca; drugi `forget` nic nie pobiera), test zgodności OpenAPI z trasami,
clang-tidy, linty. Nie sprawdzono: zachowania przy bardzo dużej bibliotece (plan ≤ 5000 pozycji na stronę, pętla
rund jak dotąd).

### Plan: 5c-19 — biblioteka TV: tło hero, logo, niższy cover flow, odbicia (2026-12-14)

Zgłoszenie użytkownika (zrzut trybu TV), plan zaakceptowany 2026-12-14.

Zmienia:
1. Logo bieżącej gry w lewym górnym rogu (lokalna grafika `logo`); brak logo = puste miejsce.
2. Tło hero: grafika `background` bieżącej gry na cały ekran, przyciemniona ku dołowi; nowa pojawia się po
   wczytaniu na poprzedniej (bez migania); brak tła = obecne tło.
3. Cover flow z tytułem nisko, tuż nad podpowiedziami; okładki stoją na jednej linii (skala od dolnej krawędzi).
4. Linia „system · rok” biała.
5. Odbicia pod okładkami: lustrzana okładka zanikająca w dół, bez shaderów (działa przy renderowaniu programowym).
6. Migracja 0013: opisy GOG do ponownego pobrania przy najbliższym sprawdzeniu gry. W 5c-17 błędnie zapisano, że
   przeliczą się same — serwer pobiera opis ponownie dopiero, gdy zapisany się zestarzeje (sprawdzone na Dying
   Light po wdrożeniu serwera 5c-17).

Klient: `MediaSync::images(kind)` (okładki, tła, loga z jednej funkcji), role `hero`/`logo` w modelu biblioteki.

Czego NIE dotyka: widoku pulpitu (siatka), ekranu szczegółów gry, wyboru grafik przez użytkownika, pobierania
grafik.

**Wykonanie (2026-12-14):** build debug, `ctest -L fast` 682/682 (QML: logo i tło bieżącej gry, gra bez grafik =
puste, cover flow nad tytułem i niżej niż 20% ekranu, biała linia systemu; migracja 13 w testach infra), clang-tidy
zmienionych plików C++ (bez plików UI spoza bazy tidy), linty. Klient release wdrożony do `build\es-klient`. Nie
sprawdzono testem: płynności przejścia tła i wyglądu odbić (do oceny na ekranie).

### Plan: 5c-18 — paczka do uruchomienia bez zależności (2026-12-14)

Zgłoszenie użytkownika: `es-client.exe` nie startuje („nie znaleziono Qt6Guid.dll”) — build nie dokładał bibliotek Qt;
u użytkowników program ma działać bez instalowania czegokolwiek. Plan zaakceptowany 2026-12-14.

Zmienia:
1. `cmake/EsPackage.cmake`: `cmake --install <build> --prefix <dir>` składa `klient/` (es-client, es-launcher) i
   `serwer/` (es-server, es-imgdec, es-admin, es-admin-cli) z bibliotekami Qt (DLL, wtyczki, moduły QML — mechanizm
   Qt `qt_deploy_*`) i bibliotekami uruchomieniowymi Visual C++ obok programów. Zależności vcpkg są statyczne.
2. CI (job klienta, Release): składa paczkę i uruchamia z niej klienta (offscreen), panel i serwer (`--version`) ze
   ścieżką bez Qt; brak biblioteki = czerwone CI. Paczka jako ZIP w artefaktach CI.
3. Lokalnie `build\es-klient` odświeżany tym samym krokiem zamiast kopiowania exe.

Czego NIE dotyka: instalatora z kreatorem (MSI/setup.exe), podpisu cyfrowego, automatycznych aktualizacji klienta,
przejścia ze starego EmuStart, narzędzi deweloperskich (`es-gog-archive-*`, `es-extract`).

**Wykonanie (2026-12-14):** lokalnie build release z klientem, `cmake --install` → `klient/` 89 MB, `serwer/` 121 MB.
Ze ścieżką tylko `System32`: `es-server`, `es-admin`, `es-client --version` = 0, pełny start klienta (wtyczka
`windows`, renderowanie programowe) działa po 10 s. Pierwsza próba z `offscreen` padła — paczka ma tylko wtyczkę
`windows` (wystarcza użytkownikom), więc test CI używa `windows`. UCRT (`api-ms-win-*`) nie jest kopiowany (jest w
Windows 10/11). `build\es-klient` odświeżony z paczki. Nie sprawdzono: pełnego startu okna `es-admin` z paczki, startu
na komputerze bez Visual Studio i bez Qt (tylko ścieżka bez nich), Windows starszego niż 10.

### Plan: 5c-17 — ekran gry: pełny opis, szczegóły, jasne języki, extras zgodne z dyskiem (2026-12-14)

Zgłoszenia użytkownika (zrzuty Dying Light, Beyond, gra z samymi extras), plan zaakceptowany 2026-12-14. Wszystkie
reguły globalne, dla każdej gry; tytuły tylko jako przykłady.

Zmienia:
1. Opis: klient ucinał po 10 liniach (`maximumLineCount: 10` — reguła „~8–10 linii” z `ui-ux-pro-max-extras` to
   minimum, nie maksimum), serwer robił z każdego `<br>` akapit. Teraz `<br>` = nowa linia, `<br><br>` = akapit
   (`sanitize_description`; zapisane opisy przeliczą się przy następnym sprawdzeniu gry), a klient pokazuje cały opis
   w wolnym miejscu, przewijany góra/dół (pad, strzałki, kółko), z paskiem i podpowiedzią; fokus zostaje na
   przyciskach.
2. Języki (decyzja użytkownika: kilka, gdy pliki się nie wykluczają): nagłówek „Języki gry — zainstalują się wszystkie
   zaznaczone; GŁÓWNY trafia do ustawień gry”, pierwszy zaznaczony oznaczony „· GŁÓWNY”.
3. Pod okładką: studio, wydawca, data wydania (po polsku), gatunki — z metadanych, które serwer już ma; brakujące
   pola pominięte. Gatunki jak z GOG (bez tłumaczenia).
4. Anulowanie instalacji usuwa też puste katalogi, które zostały po plikach planu (do katalogu gry włącznie);
   katalogi z czymkolwiek innym zostają.
5. Gra niezainstalowana z extras na dysku: USUŃ EXTRAS (okno „Usunięcie extras”) zamiast ODINSTALUJ.
6. Extras zgodne z dyskiem: przy wejściu w grę klient sprawdza pliki; brakujące pokazane jako niewybrane i dociągane
   po zaznaczeniu (aktualizacja/zmiana wyboru liczy plik usunięty ręcznie jako brakujący — dotyczy też gier); gdy
   brak wszystkich, klient zapomina wpis i extras są znów do pobrania.
7. (zgłoszenie z 2026-12-14, tryb TV) Okładki migały przy każdym ruchu: rozmiar dekodowania zależał od ramki fokusu,
   więc zmiana fokusu wczytywała obraz od nowa i na chwilę pokazywała sam tytuł. Teraz zależy od rozmiaru kafelka
   (dotyczy też siatki na pulpicie).

Czego NIE dotyka: reguły języka głównego (pierwszy zaznaczony), wykrywania usuniętych plików gry przy wejściu w
grę (do tego NAPRAW), tłumaczenia gatunków, serwera poza `<br>` w opisie.

**Wykonanie (2026-12-14):** wszystkie 6 punktów. Lokalnie: build debug, `ctest -L fast` 682/682 (w tym nowe testy
opisu `<br>`, QML: przewijanie, szczegóły pod okładką, USUŃ EXTRAS, GŁÓWNY; klient: anulowanie z pustymi
katalogami, extras usunięte ręcznie częściowo i w całości), ASan dla testów klienta i opisu, clang-tidy dla
zmienionych plików C++ (bez `client_core.cpp`, którego nie ma w bazie tidy), linty. Nie sprawdzono: wyglądu na
prawdziwym ekranie i padzie, nowego opisu Dying Light na serwerze testowym (wymaga nowego serwera i ponownego
sprawdzenia gry).

### Plan: 5c-16 — gry, w których można zainstalować tylko jeden język (2026-12-14)

Decyzja użytkownika: gdy pliki języków gry się wykluczają, okno instalacji pozwala wybrać tylko jeden język i mówi to
wprost. Analiza indeksów serwera testowego (pl/en): Wiedźmin 3, Dying Light, Beyond, NWN:EE — 0 plików wspólnych z
różną treścią; NWN 2 (41), NWN Diamond (54), Lure of the Temptress (5) — języki się wykluczają.

Zmienia:
- `es_manifest::languages_exclusive`: dwie jednostki z jednym, różnym językiem mają ten sam plik (`fold`) z różną
  treścią, bez `goggame-*.info`.
- Serwer (`GogIngest::finish`): depoty samej gry z jednym językiem → `release.source.single_language: true` (spec).
  Gry pobrane wcześniej dostaną znacznik przy następnym pobraniu albo NAPRAW.
- Klient: `GameView::single_language`, `chosen_selection` zostawia jeden język; okno: sekcja języka `single`
  (zaznaczenie odznacza pozostałe), nagłówek „Język gry — można wybrać tylko jeden (pliki języków tej gry się
  wykluczają)”.

Czego NIE dotyka: scalania jednostek, DLC, gier już zainstalowanych.

**Wykonanie (2026-12-14):** jak w planie. Testy: `languages_exclusive` (W3 bez wykluczeń, `goggame-*.info` pominięte, NWN
Diamond `chitin.key`, depot wielu języków nieporównywany), `chosen_selection` z jednym językiem, QML: wybór polskiego
odznacza angielski, nagłówek „można wybrać tylko jeden”. Debug fast 680/680, QML, ASan manifest/gog/klient, clang-tidy,
linty. Na żywo: NAPRAW Lure of the Temptress i NWN Diamond → `single_language: true` w indeksie. Nie sprawdzono: okna w
prawdziwym kliencie; testu ingestu z dwoma depotami językowymi (reguła sprawdzona w bibliotece i na żywo).

### Plan: 5c-15 — scalanie depotów DLC w kilku językach (2026-12-14)

Próba na żywo (Dying Light, ZAINSTALUJ z dwoma językami): „scalanie jednostek: ambiguous_path”. GOG ma osobny depot
każdego DLC na każdy język, każdy z własnym `goggame-<dlc>.info`; DLC miało jeden priorytet bez względu na język, więc
dwa języki = remis z różną treścią. Przy trzech językach remis był też między dwoma dodatkowymi.

Zmienia (`merge_units`, spec §6): w obrębie gry i każdego DLC bez języka < języki dodatkowe w kolejności wyboru
(wcześniejszy wyżej) < język główny; DLC nadal nad bazą, w kolejności `product_id`. Symulacja na indeksie Dying Light
(1, 2, 3, 5 języków): 0 kolizji (wcześniej 21 przy 2, 42 przy 3).

Czego NIE dotyka: wyboru jednostek, serwera, formatu indeksu, remisu bez języków (nadal `ambiguous_path`).

**Wykonanie (2026-12-14):** jak w planie. Test: trzy depoty jednego DLC (de/en/pl) — wygrywa główny, potem kolejność
wyboru. Debug fast 679/679, ASan `es_manifest`, clang-tidy `plan.cpp`. Klient testowy podmieniony; ZAINSTALUJ Dying Light
na żywo jeszcze niesprawdzone.

### Plan: ETAPY.md — opis extras zgodny z 5c-12 (2026-12-14)

Zmienia: dwa zdania w wierszu Etapu 5 (`docs/plan/ETAPY.md`) o klasyfikatorze extras — po decyzji użytkownika nic nie
jest wykluczane z automatu, stare wersje gry czekają na decyzję. Czego NIE dotyka: kodu.

**Wykonanie (2026-12-14):** jak w planie (tylko dokument).

### Plan: 5c-14 — extras, których GOG nie wydaje (2026-12-14)

Próba na żywo (Dying Light): GOG wymienia 5 extras bez pliku (rozmiar 0, także na stronie sklepu), a `downlink`
tych pozycji odmawia. Serwer traktował każdą odmowę jako chwilową awarię GOG: zadanie ponawiało próbę bez końca i
nie publikowało 8 pobranych extras. Decyzja użytkownika: reszta extras pobierana dalej, taka pozycja oznaczona i
nieponawiana aż do następnego ręcznego pobrania.

Zmienia:
- `GogApi::downlink`: odpowiedź 4xx (poza 401 i 429) → `not_found` („GOG nie wydaje pliku”); 5xx i 429 bez zmian
  (ponowienie).
- Migracja 0012: `gog_extras.unavailable` (0/1). Zapis listy z GOG go nie zmienia.
- Pobieranie extras: `not_found` → pozycja `unavailable = 1`, następny plik; publikacja pobranych bez zmian.
- Lista plików do pobrania i sprawdzenie zmian w `GogSync` pomijają pozycje `unavailable` (bez ponownego
  pobierania przy każdym sprawdzeniu).
- Ręczne POBIERZ i NAPRAW gry (`game_action`) zerują `unavailable` gry; POBIERZ/POMIŃ pozycji w panelu zeruje ją
  dla pozycji.
- Panel, zakładka „Extras GOG”: stan „GOG nie udostępnia pliku (ponowię przy ręcznym pobraniu)”; pole
  `unavailable` w `GogExtraItem` (API i OpenAPI).

Czego NIE dotyka: reguły „czeka na decyzję”, pobierania gry, klienta, decyzji administratora.

**Wykonanie (2026-12-14):** jak w planie; schemat w `docs/db/server-schema.md`. Testy: ingest z pozycją bez strony
`downlink` (fake GOG 404): oznaczona, reszta opublikowana, drugi przebieg bez zapytania; sync: oznaczona pozycja nie
kolejkuje pobrania, ręczne POBIERZ zeruje znacznik i kolejkuje. Debug fast 678/678, ASan api/infra/gog/app, clang-tidy
zmienionych plików serwera, linty OK. Na żywo (serwer testowy, Dying Light): 8 extras pobranych i opublikowanych,
5 pustych pozycji `unavailable = 1`, zadanie zakończone. Nie sprawdzono: kodu odpowiedzi GOG dla pustych pozycji
(token konta; przyjęte każde 4xx poza 401/429), wyglądu stanu w panelu (QML bez zmian, tekst z `admin_state`).

### Plan: 5c-13 — meta buildu z ponad 1024 wpisami depotów (2026-12-14)

Próba na żywo (Dying Light, 21 DLC, wybór użytkownika): pobieranie kończy się „meta buildu”, bo meta ma 1107 wpisów
`depots` (wszystkie DLC ze sklepu × języki), a `parse_meta` przyjmował najwyżej `manifest::kMaxUnits` (1024 —
limit jednostek indeksu pakietu). Do pakietu trafia 767 wpisów (433 manifesty). Zmienia: osobny limit wpisów
`kMaxMetaDepots` = 8192 w `parse_meta` i `parse_v1_repository` (v1 też wymienia wszystkie DLC; meta i tak ≤ 16 MB);
limit jednostek indeksu bez zmian. Test: 1107 wpisów przyjęte, ponad limit odrzucone.

Czego NIE dotyka: limitu jednostek indeksu, wyboru depotów, klienta.

### Plan: 5c-12 — extras: wszystko pobierane, stare wersje gier czekają na decyzję w panelu (2026-12-14, decyzje użytkownika)

Użytkownik: serwer ma sam pobierać wszystkie extras gry i jej posiadanych DLC; reguły pomijania z 5a-8 (instalatory,
łatki, paczki językowe, `game add-ons` > 1 GB, plik `.exe` z CDN → „pomiń”) były założeniem bez uzgodnienia. Stare
wersje gier w extras (W3: GOTY Classic, Next-gen ~140 GB; Cyberpunk: „Legacy 1.63” 116 GB) nie są ani pobierane,
ani pomijane — czekają na decyzję administratora. Działa automatycznie dla wszystkich gier przy każdej synchronizacji.

Zmienia:
- `ExtrasDecision`: `exclude_auto` → `pending` (czeka na decyzję); migracja przebudowuje `gog_extras` (CHECK), stare
  `exclude_auto` → `include` albo `pending` według nowych reguł. Bez zgodności wstecznej.
- Reguła `pending` (domena, jedno miejsce): nazwa wygląda na wersję gry (numer wersji `1.63`/`v2.1`, słowa Legacy,
  Classic, Next-gen, Part N/część N, Original, DOS, Floppy) ALBO rozmiar ≥ 25% rozmiaru gry (build Windows). Reszta
  `include` — także exe, łatki, paczki językowe, duże pliki. Usunięte: reguła rozmiaru 1 GB i przestawianie pliku
  `.exe` z CDN na „pomiń”. Klasa zostaje tylko jako etykieta.
- Decyzja administratora (`include_admin`/`exclude_admin`) zostaje na stałe; serwer nie wraca jej do `pending`.
  Plik pobrany przed POMIŃ zostaje na dysku, serwer przestaje go udostępniać (`gogx` bez tej pozycji).
- Synchronizacja: pobieranie uruchamia też brak pliku pozycji `include*` i zmiana extras posiadanych DLC — zaległe
  extras w już pobranych grach dociągają się same.
- API administratora: lista extras czekających (wszystkie gry, z grą, nazwą, rozmiarem) i decyzja POBIERZ/POMIŃ dla
  pozycji. Panel, sekcja GOG: „Extras czekające na decyzję: N, X GB” i lista z szybkim filtrem „tylko czekające”
  (domyślnie włączony, gdy N > 0), przy pozycji POBIERZ / POMIŃ.
- Testy: reguła na nazwach z W3, Cyberpunk, NWN:EE; migracja; decyzja administratora nie nadpisywana; sync
  dociąga brakujące; panel (QML) filtr i przyciski. Przed scaleniem: lista „czeka” dla całej biblioteki pokazana
  użytkownikowi (sprawdzenie progu 25%).

Czego NIE dotyka: wyboru extras w kliencie, depotów, DLC, folderu extras.

**Wykonanie (2026-12-14):** jak w planie; dodatkowo: numer wersji łatki („Patch 1.1”, „Update 1.04”) nie oznacza
starej wersji gry; usunięte `executable_file` i `reclassify_extra` (nieużywane po zmianie); niezrobiona trasa
`/admin/extras/{product_id}` ze specyfikacji zastąpiona `GET /admin/gog/extras` i
`PUT /admin/gog/games/{id}/extras/{extra}`. Panel: zakładka „Extras GOG”, przełącznik „tylko czekające” (też
klawisz F) z liczbą i rozmiarem czekających. Debug fast 678/678, QML (w tym nowy test filtra), ASan (domain, infra,
gog, app, http, api), clang-tidy plików serwera bez uwag (`admin_state.cpp` poza bazą kompilacji tidy), linty OK.
Na żywo (serwer testowy, 11 pobranych gier, migracja 0011 na kopii bazy): 62 pozycje pobierane (13,2 GB), 42 czekają
(149,5 GB): W3 GOTY Classic z łatkami językowymi i Next-gen (wszystkie), oraz pomyłki w stronę „czeka”: komiks
W3 „Reason of State - Part 1” (słowo Part 1), NWN HD Art Pack 1.0 (numer wersji), soundtrack Tyrian 2000 (130 MB ≥ 25%
małej gry). Cyberpunk nie jest pobrany na serwerze testowym — reguła sprawdzona tylko testem. Nie sprawdzano panelu
na żywo (tylko test QML) ani listy dla całej biblioteki (decyzje liczy pobieranie gry).

### Plan: 5c-11 — extras posiadanych DLC przy grze (2026-12-14)

Użytkownik: NWN:EE „nie widzi większości extras” (zrzut z GOG: Artbook i HD Art Pack przy grze, ścieżki dźwiękowe
przy 4 posiadanych DLC-soundtrackach). `GogIngest::extras` brał `bonus_content` tylko z produktu gry. Zmienia:
lista extras = gra + posiadane DLC tej gry (`products/<gra>?expand=expanded_dlcs` ∩ posiadane DLC), każde z
własnego `products/<id>?expand=downloads` (adresy `downlink` sprawdzane dla swojego produktu); powtórzone nazwy
plików już rozróżnia prefiks `extra_file_`. Test: soundtrack DLC trafia do `gogx` gry, nieposiadane DLC nie.

Czego NIE dotyka: klasyfikacji extras (HD Art Pack > 1 GB jako „wersja gry” — osobna decyzja), klienta, depotów.

**Wykonanie (2026-12-14):** jak w planie. Na żywo (serwer testowy): NAPRAW NWN:EE → 10 extras jak w GOG (artbook,
2× HD Art Pack, 7 ścieżek dźwiękowych z 4 DLC), wcześniej 3. Debug fast zielone (QML po pełnym przebudowaniu
3/3), ASan es_srv_gog 68/68, clang-tidy `gog_ingest.cpp` bez uwag, linty OK.

### Plan: 5c-10 — okno wyboru: DLC i extras w kolumnie (2026-12-14, prośba użytkownika)

Użytkownik: „extras i dlc powinny być wyświetlane w kolumnie a nie obok siebie bo trudniej to rozczytać”.
Zmienia: w `OptionsDialog` pola sekcji bez `atLeastOne` (DLC, extras, extras do usunięcia, gra) jedno pod
drugim na całą szerokość, tekst od lewej, rozmiar w tym samym wierszu; języki zostają obok siebie. Nawigacja
góra/dół idzie po pozycjach listy (rzędy według położenia już to dają). Testy QML dostosowane do nowej kolejności.

Czego NIE dotyka: logiki wyboru, serwera, ekranu gry.

**Wykonanie (2026-12-14):** jak w planie; `ActionButton` dostał `alignLeft` (tekst od lewej, przycinany
wielokropkiem) i `implicitWidth` zamiast stałej szerokości. Testy QML: pozycje extras jedna pod drugą, języki w
jednym rzędzie, nawigacja po liście w kolumnie. Debug fast zielone, QML 3/3, lint QML OK. Klient testowy podmieniony
do obejrzenia przez użytkownika; wyglądu w trybie TV nie sprawdzano.

### Plan: 5c-9 — DLC przypięte do pakietu sklepu pobierane z grą (2026-12-14)

Próba DLC na serwerze testowym: indeksy Wiedźmina 3 i NWN:EE mają jednostki tylko gry, choć konto ma 21 i 11
posiadanych DLC. Biblioteka zapisuje im `base_product_id` = pakiet sklepu (Free DLC Program, Digital Deluxe),
a `GogIngest` brał tylko DLC z `base_product_id` = gra. Zmienia: `GogStore::owned_dlcs()` zwraca wszystkie
posiadane DLC; depot jest brany, gdy jego produkt to gra albo posiadane DLC — depoty pochodzą wyłącznie z meta
buildu tej gry, więc obce DLC się nie dostaną. Test: DLC przypięte do pakietu trafia do indeksu (istniejący test `GogIngest`, DLC 20 przepięte na pakiet 99).

Czego NIE dotyka: synchronizacji biblioteki (`base_product_id` zostaje jak w API GOG), klienta, panelu.

**Wykonanie (2026-12-14):** jak w planie. Debug fast 674/674, ASan es_srv_gog 67/67 i es_srv_infra 125/125,
clang-tidy `gog_store.cpp` bez uwag, linty OK. Na żywo: patrz opis PR (NAPRAW NWN:EE na serwerze testowym).

### Plan: 5c-8 — DLC w kliencie: wybór przy instalacji, zmiana w zainstalowanej grze, długie listy (2026-12-14)

Użytkownik chciał sprawdzić, czy klient poprawnie pobiera DLC i jak wyświetla długie listy DLC. Kod pokazał, że
klient DLC w ogóle nie instaluje (`default_selection`: „bez DLC”, okno instalacji ma tylko języki i extras), indeks
gry nie ma nazw DLC (tylko `product_id` jednostek), a okno wyboru (`OptionsDialog`) przy długiej liście ucina
pozycje i przyciski (stała wysokość z `clip`, bez przewijania). Decyzje użytkownika (2026-12-14): domyślnie
**wszystkie posiadane DLC**; w tym kroku także **zmiana DLC w zainstalowanej grze**.

Zmienia:
- serwer (`GogIngest`): indeks gry dostaje `release.source.dlc_names` = {product_id DLC → nazwa z meta buildu}
  (tylko DLC obecne w jednostkach); `docs/spec/es-manifest-v1.md`. Gry pobrane wcześniej dostaną nazwy po
  NAPRAW w panelu (ponowne opublikowanie; chunki są już w magazynie);
- klient (`game_actions`): `default_selection` = wszystkie DLC indeksu; `chosen_selection(index, languages, dlcs)`;
  `GameView::dlcs` (id, nazwa, rozmiar dla Windows, zaznaczone — z zapisu przy zainstalowanej grze);
  `install(…, dlcs)`; nowe `choose_dlcs(game, dlcs)` = `reselect` (brakujące pliki DLC dociągnięte, odznaczone
  usunięte przez dziennik, wybór zapisany); skrypt finalizacji GOG nadal tylko gry (DLC bez własnych skryptów);
- UI klienta: w oknie instalacji sekcja „DLC (N)”; przycisk „DLC…” przy zainstalowanej grze GOG z DLC
  (ZAPISZ WYBÓR, uwaga: odznaczone DLC zostaną usunięte z dysku); `OptionsDialog`: sekcje w przewijanym obszarze
  z paskiem przewijania, fokus zawsze w widoku, przycisk WSZYSTKIE/ŻADNE w sekcjach z wieloma pozycjami,
  przyciski okna zawsze widoczne;
- testy: wybór domyślny z DLC, `choose_dlcs` dodaje i usuwa pliki DLC, nazwy DLC w indeksie, QML: sekcja DLC,
  przewijanie długiej listy.

Czego NIE dotyka: serwera poza nazwami DLC w indeksie, panelu, kolejności i pobierania GOG, skryptów finalizacji
DLC, extras (poza wspólnym oknem).

**Wykonanie (2026-12-14):** jak w planie. `OptionsDialog`: lista sekcji w `Flickable` (tytuł, suma i przyciski
stałe), pasek przewijania, przewijanie za fokusem, nawigacja góra/dół po widocznych liniach pól (Flow łamie długą
listę), WSZYSTKIE/ŻADNE przy sekcjach z ponad 3 polami (bez sekcji języków). Okno instalacji i DLC można potwierdzić
bez zaznaczeń (`allowEmpty`) — wcześniej okno z samymi extras bez zaznaczeń chowało ZAINSTALUJ. WZNÓW INSTALACJĘ
podaje DLC „wszystkie” (jak języki: domyślny wybór). Testy: `GogIngest` (nazwy DLC w indeksie, bez nieposiadanych),
`GameActions` 5c-8 (lista po nazwie z rozmiarem, instalacja z wybranymi DLC, `choose_dlcs` dociąga i usuwa pliki,
domyślnie wszystkie), wybór domyślny/gracza w `chosen_selection`, QML: 40 DLC (przewijanie, fokus w widoku,
WSZYSTKIE/ŻADNE, instalacja bez DLC) i zmiana DLC zainstalowanej gry. Debug fast 670/670, QML 3/3, ASan es_cli_app
50/50 i es_srv_gog 67/67, clang-tidy zmienionych źródeł bez uwag, linty OK. Niesprawdzone: prawdziwa gra z DLC na
żywo (następny krok z użytkownikiem; gry pobrane wcześniej dostaną nazwy DLC po NAPRAW w panelu), wygląd w trybie TV.

### Plan: przegląd #2 — ponowienia żądań, DNS, wyjątki, manifest instalacji, harmonogram aktualizacji (2026-12-14)

Weryfikacja zgłoszeń przeglądu #2 (commit 7458abb) na aktualnym kodzie: wszystkie potwierdzone, FILE-004
częściowo. Zmienia:
- NET-001 (`HttpsClient::send`): błąd po wysłaniu żądania (zapis albo czekanie na odpowiedź) ponawiany tylko dla
  GET, HEAD i PUT; POST i DELETE zwracają od razu błąd „serwer mógł przyjąć żądanie” (np. `enroll`/`poll` R3-06:
  token wydany raz nie przepada przez ponowienie z kodem już użytym; sesja gry nie zapisuje się dwa razy). Błędy
  przed wysłaniem (adres, połączenie, TLS) ponawiane jak dotąd;
- NET-002: ustalanie adresu z nazwy z limitem `timeout` (osobny wątek; adres IP bez DNS); `HttpsOptions::resolve`
  do testów;
- NET-003: wyjątek w trakcie żądania zamieniany na `NetErrc::protocol` zamiast wyjścia poza `NetResult`;
- FILE-001: `OffsetFile::open_existing` odrzuca plik z więcej niż jednym dowiązaniem twardym (T-40);
- FILE-002/004: `save_manifest` — unikalny plik tymczasowy, `FlushFileBuffers`, sprawdzone zamknięcie,
  `MoveFileExW(REPLACE_EXISTING | WRITE_THROUGH)`; gdy manifest już jest (ta sama treść), plik tymczasowy usunięty;
- FILE-003: `load_manifest` odrzuca plik ponad limit dokumentu przed odczytem;
- UPDATE-002: nieudana aktualizacja pakietu → następne sprawdzenie najpóźniej za 1 h;
- UPDATE-001: przyczyny nieudanych aktualizacji (po `common::redact`, do 200 znaków) w `last_result` i w
  komunikacie klienta.

Czego NIE dotyka: protokołu wydawania tokenu urządzenia (R3-06), przypięcia SPKI, istniejących zabezpieczeń,
progów testów, blokady jednej kopii klienta, serwera.

**Wykonanie (2026-12-14):** jak w planie. Testy regresyjne: NET-001 (serwer odbiera żądanie i milczy: GET
ponowiony 3×, POST raz, bez ponowienia, z komunikatem „mógł przyjąć”; POST bez połączenia nadal ponawiany),
NET-002/003 (atrapa DNS zawieszona → `timeout` w limicie; atrapa rzucająca → `protocol`), FILE-001
(`CreateHardLinkW` → odmowa), FILE-002/003/004 (4 wątki × 25 zapisów i odczytów tego samego manifestu bez błędu i
bez plików `.tmp`; limit odczytu; uszkodzony manifest zastąpiony), UPDATE-001/002 (zablokowany plik gry: przyczyna
w `last_result`, następny termin za 1 h przy interwale tygodniowym). W trakcie: podmiana istniejącego manifestu
dawała czytelnikom chwilowe błędy, więc manifest tego samego rozmiaru nie jest podmieniany (nazwa = SHA-256
treści). Rozmiar pliku przez `GetFileAttributesExW` (fałszywy alarm clang-tidy przy `fs::file_size`). Debug: build,
szybkie testy 674/674; ASan es_net 17/17, es_cli_infra 10/10, es_cli_app 50/50; clang-tidy na zmienionych
źródłach bez uwag; linty OK. Niesprawdzone: osobny test `enroll` (pokrywa go test POST `HttpsClient`), prawdziwy
zawieszony DNS i utrata zasilania; komunikat z przyczyną w oknie klienta (`client_core`) tylko skompilowany.

### Plan: 5e-15 — lista gier GOG: pasek przewijania i wyszukiwanie po tytule (2026-12-14, prośba użytkownika)

Użytkownik: „dodaj pasek przewijania i pole wyszukiwania po tytule w liście gier, bo przy tylu tytułach przewijanie do
konkretnej gry trwa za długo” (ok. 900 pozycji).

Zmienia (tylko panel):
- `DataTable`: pionowy pasek przewijania (widoczny, gdy lista nie mieści się na ekranie; przeciągany myszą, klik w tor
  przewija o stronę); dostają go wszystkie tabele panelu;
- sekcja Gry GOG: pole „Szukaj tytułu…” nad listą, filtr bez rozróżniania wielkości liter i polskich znaków
  diakrytycznych; każde wpisane słowo w dowolnym miejscu tytułu; licznik w nagłówku pokazuje „znalezione z wszystkich”; strzałka w dół
  z pola przechodzi do listy, strzałka w górę z pierwszego wiersza wraca do pola, Esc czyści pole;
- test QML: filtr, pasek przewijania.

Czego NIE dotyka: serwera, klienta, sortowania, innych sekcji poza paskiem przewijania.

**Wykonanie (2026-12-14):** QML 38/38 (nowy `test_game_search_and_scrollbar`: filtr bez wielkości liter i polskich
znaków, słowa w dowolnym miejscu, pusty wynik, pasek widoczny przy 61 wierszach), szybkie testy zielone, lint tekstów
QML czysty. Panel uruchomiony przy serwerze testowym; przeciągania paska i klawiszy pola wyszukiwania na żywo nie
sprawdziłem.

### Plan: 5e-14 — paski postępu, rozmiary i szybkość pobierania w panelu (2026-12-14, prośba użytkownika)

Użytkownik: „brak pasków postępu lub jakiegokolwiek wyglądu, że coś jest robione, wygląda, jakby się zawiesiło”.
Serwer (5c-7) podaje postęp pobierania GOG w bajtach co sekundę; panel pokazuje go jako surowe liczby bez paska.

Zmienia (tylko panel):
- pasek pracy na dole: pod każdym zadaniem z znanym postępem pasek; pobieranie w bajtach jako „dane: 1,2 GB z 10,0 GB”
  i średnia szybkość od początku fazy („, 45 MB/s”), potem szacunek czasu;
- zakładka Zadania: kolumna Postęp z paskiem (`DataTable`: kolumna z `bar`), te same rozmiary;
- test QML: rozmiary, ułamek paska, kolumna z paskiem.

Czego NIE dotyka: serwera, klienta, innych zadań niż liczone w bajtach (dalej liczby).

**Wykonanie (2026-12-14):** plan dopisany razem z kodem, nie przed nim (pośpiech przy zgłoszeniu użytkownika). Debug:
szybkie testy zielone; QML 37/37 (rozszerzony `test_jobs_human_text`); lint tekstów QML czysty. Panel z paskami
uruchomiony przy serwerze testowym; wyglądu pasków przy prawdziwym pobieraniu nie widziałem.

### Plan: 5c-7 — pobieranie GOG: jedna gra naraz, 8 plików, utrzymane połączenia, postęp w danych (2026-12-14)

Wymagania użytkownika po próbie na koncie z dużą biblioteką: „pobieranie powinno robić pojedynczo dla każdej gry,
a nie równocześnie wszystko; możemy pobierać 8 plików jednej gry równocześnie, pozostałe gry czekają w kolejce, żadnych
race condition i przeskakiwania kolejki”; „20 MB/s to bardzo wolno, w GogGui dochodziło do 80 MB/s”; „dodaj
utrzymanie połączenia, dla każdej pojedynczej gry, a nowe połączenie dla innej gry”; „brak pasków postępu, wygląda
jakby się zawiesiło”. Pomiar na serwerze testowym: 20 MB/s łącznie przy dwóch grach naraz, proces < 1 rdzeń.

Przyczyny w kodzie:
- `JobStore::requeue` po każdej paczce (256 MB) ustawia `next_run_at = teraz`, więc zadanie wraca na koniec kolejki
  i dwie gry pobierają się na zmianę;
- chunki paczki pobierane grupami po 4 (`kParallel`), każda grupa czeka na najwolniejszy chunk;
- każdy chunk to nowe połączenie TCP + TLS (klient HTTPS bez utrzymania połączeń);
- postęp zapisywany raz na paczkę i liczony w plikach, więc długo stoi, a szacunek czasu jest zły (pliki mają różne
  rozmiary); faza `start` (meta i manifesty, w Cyberpunku dziesiątki MB) ma 0 z 0.

Zmienia:
- `JobStore::requeue` bez opóźnienia zostawia zadaniu miejsce w kolejce (`next_run_at` bez zmian): rozpoczęte
  pobieranie gry trwa do końca, następne czekają (kolejność: priorytet, termin, numer);
- `GogIngest`: chunki v2 i pliki v1 przez 8 stałych wątków roboczych (`kParallel = 8`) biorących kolejny element,
  gdy skończą poprzedni; limit połączeń klienta CDN = 8;
- `PublicHttpsClient`: opcja `keep_alive` (tylko klient CDN GOG) — połączenie po odpowiedzi z keep-alive wraca do puli
  i jest użyte ponownie do tego samego hosta; `PublicRequest::connection_group` (pobieranie: produkt gry) — żądanie
  innej grupy zamyka połączenia z puli, więc każda gra ma własne połączenia; GET na połączeniu z puli, które serwer
  zdążył zamknąć, ponawiany raz na nowym połączeniu; allowlista i sprawdzenie adresu IP bez zmian (przy nowym
  połączeniu);
- postęp fazy `chunks` w bajtach (suma `compressedSize` chunków, które trzeba pobrać z GOG) i co ok. 1 s także w środku
  paczki (`DbLock::relocked`: krótka blokada bazy z wątku zadania na zapis postępu); faza `start`: manifesty depotów
  (gotowe z wszystkich); `docs/api/events.md` §4.7.

Czego NIE dotyka: kolejności zadań o różnym priorytecie, zadań innych niż pobieranie (dostają tę samą kolejkę FIFO),
klienta, wyglądu panelu (paski postępu i bajty w panelu: osobny krok 5e-14), weryfikacji chunków.

**Uzupełnienie po pomiarze na żywo (2026-12-14):** (1) restart serwera stawiał przerwane pobieranie za grami
dodanymi później (NWN2 przy 17 z 18 GB za Neverwinter Nights Diamond): `recover_running` zachowuje teraz `next_run_at`
jak `requeue` (test); (2) pomiar co sekundę: 80–90 MB/s w trakcie paczki, 2–3 s zera między paczkami po 256 MB,
średnio ~35 MB/s; paczka 1 GB / 1024 pliki (przerwa ok. 1/5 czasu). Wersja release zużywa ok. 0,6 rdzenia przy tej
szybkości, debug ponad 4.
(3) przy paczce 1 GB przerwa urosła do 16–26 s: po pobraniu serwer na jednym wątku czytał z dysku i rozpakowywał
chunki, żeby policzyć SHA-256 pliku (~235 MB/s, 1 rdzeń; w Kingdom Come paczka to często jeden plik `.pak` kilku GB).
Chunki są teraz rozpakowywane równolegle (`kParallel` wątków, okno 64 chunków), a skrót pliku liczony po kolei.
Pomiar po zmianie: 150 s bez przerwy, średnio 86 MB/s.
(4) pomiar 5 min: na granicy paczki z jednym plikiem ~16 GB nadal 36 s przerwy (odczyt całego pliku do SHA-256),
średnio 68 MB/s. **Plan (decyzja użytkownika 2026-12-14, wariant „sprawdzanie w tle”):** skróty plików paczki
liczone w tle, gdy pobiera się następna paczka (`pending_`: jedna paczka naraz; przed jej zapisem do `files.bin`
następna czeka na poprzednią, kolejność zapisów zostaje); ostatnia paczka gry liczona od razu; zadanie innej gry
albo inna faza najpierw czeka na zaległe liczenie; błąd liczenia w tle = ponowienie paczki (jej chunki są już
w magazynie, nie pobierają się drugi raz); restart serwera gubi tylko niezapisaną paczkę (to samo). Bez przypinania
wątków do rdzeni: rozkład zostawiony systemowi.
Wykonanie: `hash_files` (własne kopie danych) w `std::async`, `pending_` + `join_pending`; nowy test 3 paczek
(2100 plików, chunki na przemian a/b/c — skróty w `files.bin` we właściwej kolejności); 669 szybkich testów, ASan
`es_srv_gog`, clang-tidy `gog_ingest.cpp` bez uwag. Wersja release na serwerze testowym; pomiar na żywo czeka na
kolejne pobieranie (Kingdom Come skończył się przed wdrożeniem).

**Wykonanie (2026-12-14):** debug: 667 szybkich testów zielonych (nowe: kolejka FIFO w `test_job_store`,
`DbLock::relocked`, keep-alive w `test_public_https`: jedno połączenie na grupę, nowe dla innej grupy, zamknięte przez
serwer ponowione); ASan: `es_net`, `es_srv_gog`, `es_srv_infra`, `es_srv_app` zielone; clang-tidy na zmienionych
plikach `.cpp` bez uwag; linty czyste. Serwer testowy z nową wersją uruchomiony; szybkości pobierania po zmianie nie
zmierzyłem (użytkownik anulował pobierania; przed zmianą 20 MB/s przy dwóch grach naraz). Postęp w bajtach panel
pokaże jako liczby do czasu kroku 5e-14.

### Plan: 5e-13 — zakładka Zadania i pasek pracy w panelu po ludzku (2026-12-14, prośba użytkownika)

Użytkownik: „zmień te napisy w zadaniach na coś, co może zrozumieć człowiek”. Tabela Zadania pokazuje surowe nazwy
z serwera (`gog_ingest`, `retry_wait`, same liczby), gry jako numery GOG, a przyczyny błędu wcale; pasek pracy
pisze „Pobieranie gry GOG 1719198803 — błąd, ponowię za chwilę”.

Zmienia (tylko panel, `admin_state.cpp` + `AdminMain.qml`):
- wiersz zadania dostaje pola do wyświetlenia: „Zadanie” (rodzaj po polsku i tytuł gry z listy Gry GOG, numer tylko
  gdy tytułu nie ma), „Stan” po polsku, „Postęp” z fazą, „Uwagi” z przyczyną błędu zrozumiałą bez znajomości kodu
  (np. „GOG nie odpowiada albo odmówił pobrania pliku”, „nie udało się zapisać na dysku serwera”); hashe i numery
  techniczne z treści błędu usunięte;
- pasek pracy: tytuł gry zamiast numeru, przy ponawianiu krótka przyczyna;
- testy QML: tabela i pasek z tytułem, stanem i uwagą; nieznany błąd bez hashy.

- sekcja Gry GOG: „błąd: …” tym samym zdaniem dla człowieka (np. zamiast „niepoprawny adres meta buildu”).

Czego NIE dotyka: treści błędów zapisywanych przez serwer (zostają techniczne dla logów i diagnozy), API, klienta.

**Wykonanie (2026-12-14):** debug: 664 szybkie testy zielone; testy QML 37/37 (nowy `test_jobs_human_text`); lint
sekretów, SQL i tekstów QML czyste. clang-tidy nie obejmuje panelu (baza kompilacji tidy bez Qt), ASan nie
uruchomiony (panel poza presetem ASan). Panel z nową wersją uruchomiony przy serwerze testowym; wyglądu tabeli na
żywo nie sprawdziłem.

### Plan: 5c-6 — Cyberpunk 2077 i Kingdom Come: host meta gry i chunki DLC (2026-12-14)

Na drugim koncie testowym Cyberpunk 2077 kończy się „błąd: niepoprawny adres meta buildu”. GOG podaje dla tej gry
meta na własnym hoście `gog-cdn-fastly-cp77.gog.com`, a serwer przyjmuje tylko `cdn.gog.com` i `gog-cdn-fastly.gog.com`.
Ten sam plik (ta sama ścieżka z hashem) jest na `gog-cdn-fastly.gog.com` (sprawdzone: 200, ten sam rozmiar).

Zmienia:
- `gog_ingest.cpp`: link meta v2 przyjęty, gdy jest `https://`, host to `gog.com` albo jego poddomena, a ścieżka to
  `/content-system/v2/meta/<hash>`; meta pobierana zawsze ze stałego `gog-cdn-fastly.gog.com` (nie z hosta z linku),
  więc serwer nadal nie łączy się z adresem podanym w odpowiedzi.
- Test: host `gog-cdn-fastly-cp77.gog.com` przyjęty, a pobranie idzie na stały host; `evil.example`,
  `gog.com.evil.example` i ścieżka v1 nadal odrzucone.

Druga usterka z tego konta: Kingdom Come: Deliverance staje na „GOG niedostępny: chunk …”. Brakujący chunk należy do
DLC 1201995925 (sprawdzone w manifeście depotu), a serwer pobiera chunki DLC z adresem `secure_link` podpisanym dla gry
głównej. Na starym koncie nie było gier z posiadanymi DLC, więc ścieżka nie była sprawdzona na żywo.

Zmienia też:
- `GogIngest::chunks`: chunki grupowane według produktu depotu (gra, każde DLC osobno, zależności); `ensure` pobiera
  `secure_link` produktu, do którego należy depot.
- Atrapa w testach: chunk tylko z DLC 20 leży pod adresem DLC 20 z jego własnym `secure_link`.
- `server.cpp`: allowlista klienta CDN `*.gog.com` zamiast dwóch nazw. Po pierwszej poprawce Cyberpunk nadal stawał:
  tymczasowe logowanie na serwerze testowym pokazało, że `secure_link` DLC 1256837418 (Phantom Liberty) podaje hosty
  `gog-cdn-fastly-cp77.gog.com` i `gog-cdn-cp77.gcdn.co`, a klient odrzucał je przed połączeniem (259 z 259 prób).
  Adresy pochodzą z odpowiedzi `content-system.gog.com` (TLS); `*.gcdn.co` nie jest dopuszczone (wspólna domena
  dostawcy CDN), wystarcza host fastly pod `gog.com`.

Czego NIE dotyka: meta v1 i chunków v1 (osobna ścieżka), manifestów depotów (stały host), zależności (open_link),
klienta.

**Wykonanie (2026-12-14):** debug: 664 szybkie testy zielone; ASan: 66 testów `es_srv_gog` zielone; clang-tidy na
`gog_ingest.cpp` bez uwag; lint sekretów, SQL i tekstów QML czyste. Nowe testy na starym kodzie: 16 z 66 testów
`es_srv_gog` czerwonych. Na żywo sprawdzone tylko przyczyny (host meta Cyberpunka i właściciel brakującego chunka
Kingdom Come); pełne pobranie obu gier po poprawce nie sprawdzone (Kingdom Come to ok. 92 GB). Allowlista:
debug zbudowany, serwer testowy uruchomiony; pobierania po tej zmianie nie sprawdzone (użytkownik wyłączył serwer i
prosi, by na razie nic nie pobierać). Hosty DLC Kingdom Come nie sprawdzone. Brak testu jednostkowego listy hostów
(konfiguracja w `server.cpp`; dopasowanie `*.` ma testy w `libs/net`).

### Plan: 5e-12 — szczegóły gry bez wczytywania manifestu instalacji (2026-12-14)

Zgłoszenie z próby na żywo: opis Crusader Kings II wczytuje się długo, innych gier szybko. Pomiar (klient debug):
`GameActions::view` 1,09 s, z czego 1,06 s to `PackageInstaller::installed` — parsowanie 4,3 MB manifestu instalacji
tylko po to, żeby wiedzieć, że gra jest zainstalowana. Te same szczegóły wczytuje każde zadanie (GRAJ, NAPRAW…).

- `view`: stan pakietu gry ze wpisu w bazie (`state_of`), bez manifestu.
- Test: bez zmian zachowania (istniejące testy stanu w `test_game_actions.cpp`).

Czego NIE dotyka: extras (mały manifest, potrzebna lista plików), instalacji, GRAJ i NAPRAW (wczytują manifest raz,
gdy go potrzebują).

**Wykonanie (2026-12-14):** debug 663/663, clang-tidy czysty. Różnica w zachowaniu: wpis `installed` bez pliku
manifestu (uszkodzone dane klienta) pokazuje grę jako zainstalowaną zamiast niezainstalowanej — błąd zgłosi GRAJ /
NAPRAW. Niesprawdzone: czas na żywo po zmianie (oczekiwane kilkanaście ms jak dla innych gier).

### Plan: 5e-11 — okna instalacji i odinstalowania zamiast wyboru na ekranie gry (2026-12-14, decyzja użytkownika)

Decyzja użytkownika: wybór języków i extras (później też DLC) nie należy do ekranu gry, na którym będą kolejne akcje
(np. pobieranie grafik). ZAINSTALUJ otwiera okno wyboru, ODINSTALUJ okno z tym, co usunąć (gra, poszczególne extras,
wszystko). Domyślne zaznaczenie jak w poprzednim EmuStart: wszystko poza starymi wersjami gry — stare wersje,
łatki i instalatory pomija już klasyfikator serwera, więc w kliencie domyślnie zaznaczone są wszystkie pliki extras.

- Nowy `OptionsDialog.qml`: okno z sekcjami pól do zaznaczenia (✓ i rozmiar), sumą i przyciskami potwierdź /
  ANULUJ; pad i klawiatura (góra/dół między sekcjami, lewo/prawo w sekcji, Enter zaznacza, B zamyka).
- Ekran gry: tylko akcje (GRAJ, ZAINSTALUJ / WZNÓW, NAPRAW, ODINSTALUJ, EXTRAS…, OTWÓRZ EXTRAS, WRÓĆ DO
  BIBLIOTEKI). Znikają: rząd języków, „Z EXTRAS”, POBIERZ / WYBIERZ / USUŃ EXTRAS i pytanie „zostawić extras?”.
- Okno instalacji: sekcje Języki (gdy kilka) i Extras (gdy są na serwerze, a nie na dysku); EXTRAS… otwiera to samo
  okno tylko z extras (pobranie albo zmiana wybranych plików).
- Okno odinstalowania: Gra (gdy zainstalowana) i każdy plik extras na dysku, domyślnie wszystko; ODINSTALUJ jest też
  przy samych extras bez gry. Nowe `GameActions::remove(game, usuń grę, pliki extras do usunięcia)`: zostawione
  extras przy usuwanej grze wracają do `extras/<gra>` (jak dotąd).
- Rząd akcji zawija się (Flow) zamiast wychodzić poza okno — próba na żywo: WRÓĆ DO BIBLIOTEKI był ucięty za
  krawędzią przy wąskim oknie i w trybie TV (pełne skalowanie ekranu zostaje na ostateczny wygląd).
- Testy: `GameActions::remove` (gra bez części extras, same extras, wszystko); QML: oba okna z samej klawiatury.

Czego NIE dotyka: serwera, logiki wyboru plików z 5e-9, DLC (sekcja dojdzie razem z pobieraniem DLC przez serwer),
NAPRAW i GRAJ.

**Wykonanie (2026-12-14):** debug 663/663 (nowy test `GameActions::remove`: gra z zostawionym plikiem extras, same
extras, wszystko), QML 36/36 (trzy stare testy wyboru na ekranie gry zastąpione dwoma testami okien: instalacja z
językami i extras, B zamyka, gra bez wyboru instaluje się od razu; EXTRAS… ze stanem z dysku, ODINSTALUJ z
zostawionym extras, same extras bez gry), ASan `GameActions`, clang-tidy i linty czyste. Niesprawdzone: wygląd na
żywo w trybie TV i przy długiej liście extras (okno bez przewijania), próba na żywo w kliencie. Zawijanie rzędu
akcji: nowa asercja (wąskie okno, WRÓĆ w granicach) pada na starym `Row`, QML 36/36.

### Plan: 5c-5 — błąd uruchomienia jako administrator to nie odmowa UAC (2026-12-14)

Próba na żywo (CK2): każdy redist kończy się oknem Windows „Niepoprawna funkcja” z ścieżką instalatora, a klient
zapisuje „czeka na zgodę w oknie UAC” i nic nie mówi graczowi. Przyczyna prawie na pewno: folder klienta leży na
ramdysku ImDisk (E:), nieobecnym w menedżerze woluminów (`mountvol` go nie wymienia), więc Windows nie uruchamia z niego
programu jako administrator (`ShellExecuteEx` „runas” → `ERROR_INVALID_FUNCTION`). Wpisy HKLM działały, bo `reg.exe`
leży w System32. Błąd klienta: każde niepowodzenie `ShellExecuteEx` traktowane jak odmowa w UAC, a nieudany redist
graczowi niewidoczny.

- `launch_elevated`: `SEE_MASK_FLAG_NO_UI` (bez okna błędu Windows), kod błędu w `ElevatedRun::error`.
- Redist: odmowa tylko dla `ERROR_CANCELLED`; inny błąd → `failed` z treścią błędu Windows; `RedistResult::failure`
  i komunikat dla gracza („Biblioteka X nie zainstalowała się: … NAPRAW spróbuje ponownie”), przy
  `ERROR_INVALID_FUNCTION` z podpowiedzią o dysku (np. ramdysk).
- Wpisy HKLM (`reg.exe`): błąd uruchomienia inny niż odmowa → błąd zamiast „odmowa w oknie UAC”.
- Testy: atrapy rozróżniają odmowę i błąd uruchomienia; komunikat dla gracza przy nieudanym redist.

Czego NIE dotyka: obejścia dla ramdysku (kopiowanie instalatora na dysk systemowy) — folder klienta na zwykłym dysku
wystarcza; allowlisty i podpisów redist; serwera.

**Wykonanie (2026-12-14):** debug 662/662, ASan `GameActions` i `GogFinalizer`, clang-tidy i linty czyste. Nowe
asercje (komunikat dla gracza o nieudanym redist; błąd uruchomienia `reg.exe` ≠ odmowa) padają na starym kodzie.
Niesprawdzone: na żywo — czy redist z folderu klienta na zwykłym dysku (D:) instaluje się po zgodzie w UAC; przyczyna
(ramdysk spoza menedżera woluminów) wnioskowana z braku E: w `mountvol` i z działającego `reg.exe` z System32,
nie potwierdzona próbą.

### Plan: 5e-10 — widoczny przycisk powrotu w szczegółach gry (2026-12-14)

Zgłoszenie użytkownika: ze szczegółów gry do biblioteki wraca tylko Esc / B, bez widocznego przycisku — błąd.

- `GameDetails.qml`: przycisk WRÓĆ DO BIBLIOTEKI na końcu rzędu akcji w każdym stanie (także podczas wczytywania,
  bez pakietu i w trakcie zadania); poza pytaniami i listą extras, które mają własne ANULUJ / NIE….
- Test QML: przycisk widoczny w każdym stanie, Enter na nim zamyka szczegóły.

Czego NIE dotyka: Esc / B (działają jak dotąd), innych ekranów, C++.

**Wykonanie (2026-12-14):** QML 37/37; nowa asercja pada na starym `GameDetails.qml` (brak przycisku), lint QML czysty.
Niesprawdzone: wygląd na żywo w trybie TV (długość rzędu przycisków przy wielu akcjach extras).

### Plan: 5e-9 — wybór plików extras w kliencie i USUŃ EXTRAS (2026-12-14, decyzja użytkownika)

Część extras GOG to całe stare wersje gier; gracz musi móc je pominąć. Decyzja użytkownika: wybór tylko w
kliencie, serwer zostaje przy automatycznych regułach. Zgłoszenie z próby na żywo: extras zainstalowane bez gry
nie mają przycisku usunięcia.

- `manifest::Selection::skipped_files` (ścieżki pominięte; nowa pozycja z serwera domyślnie wybrana), zapis w
  `selection_json`. `resolve()` pomija te pliki — ta sama reguła dla instalacji, aktualizacji i planu.
- `PackageInstaller::available_files` (pełna lista pakietu z serwera) i `reselect` (zmiana wyboru zainstalowanego
  pakietu ścieżką aktualizacji: dociąga zaznaczone, usuwa odznaczone przez dziennik); `PackageStore::set_selection`.
- `GameActions`: `GameView::extras_files` (ścieżka, rozmiar, wybrany), `install_extras` / `install(…)` z listą
  pominiętych, `choose_extras`, `remove_extras`.
- UI szczegółów gry: lista plików extras (✓ nazwa i MB, suma wybranych) w miejscu wyboru języków — po POBIERZ
  EXTRAS, po włączeniu „Z EXTRAS” i po nowym WYBIERZ EXTRAS (zmiana zainstalowanych; odznaczone pliki usuwane,
  co mówi tekst nad przyciskiem ZAPISZ WYBÓR). USUŃ EXTRAS z potwierdzeniem, także bez zainstalowanej gry.
- Testy: instalacja z pominiętym plikiem, zmiana wyboru (dociągnięcie i usunięcie), usunięcie extras bez gry;
  test QML wyboru z samej klawiatury.

Czego NIE dotyka: serwera i panelu, klasyfikatora extras, wyboru języków, plików gry (`gog:`).

**Wykonanie (2026-12-14):** debug 662/662 (nowy test `GameActions`: pominięty plik nie trafia na dysk, zmiana
wyboru dociąga i usuwa, wybór zapamiętany, USUŃ EXTRAS bez gry), QML 37/37 (nowy test: POBIERZ z odznaczonym
plikiem, „Z EXTRAS” → GOTOWE → ZAINSTALUJ z pominiętymi, WYBIERZ ze stanem z dysku, B zamyka listę, USUŃ z
potwierdzeniem — sama klawiatura), ASan `GameActions` i `Aktualizacja`, clang-tidy i linty czyste. Niesprawdzone:
próba na żywo w prawdziwym kliencie; awaria w trakcie zmiany wyboru (ścieżka dziennika jak przy aktualizacji, bez
osobnego testu); duża liczba plików extras na liście (Flow bez przewijania — wystarcza dla zwykłych kilku–kilkunastu).

### Plan: 5e-8 — wygasły token kanału zdarzeń to nie unieważnione urządzenie (2026-12-14)

Próba na żywo: po ok. godzinie pracy klient pokazał „Urządzenie zostało unieważnione”, choć na serwerze urządzenie
było aktywne. Serwer zamyka kanał zdarzeń kodem 4001 (`unauthorized`) także po wygaśnięciu tokenu dostępu (+60 s
łaski), a klient traktował 4001 jak 4003 (`device_revoked`): ekran rejestracji i zatrzymanie pętli. Specyfikacja
(`docs/api/events.md`, kody zamknięcia): 4001 → `POST /auth/token`, potem ponowne połączenie; dopiero 401 z
`/auth/token` → ekran rejestracji.

- `pump_event`: 4001 → nowy `ClientErrc::token_expired`; 4003 → `rejected` (jak dotąd).
- `ClientCore`: przy `token_expired` wymuszone `Session::refresh`; 401 → ekran rejestracji z dotychczasowym
  komunikatem, inny błąd albo sukces → zwykłe ponowne połączenie (`hello` dogania bibliotekę).
- Test: wylogowanie tokenu kanału daje `token_expired`, a po odświeżeniu tokenu nowe połączenie działa.

Czego NIE dotyka: serwera, protokołu, ramki `auth` (odnowienie bez rozłączania — nadal niezaimplementowane w
kliencie, więc raz na okres ważności tokenu kanał łączy się ponownie).

**Wykonanie (2026-12-14):** debug 661/661, ASan testu kanału zdarzeń, clang-tidy i linty czyste. Nowa asercja
(`token_expired` po wylogowaniu tokenu) pada na starym kodzie (dostawała `rejected`). Niesprawdzone na żywo:
ponowne połączenie klienta po prawdziwym wygaśnięciu tokenu (wymaga godziny pracy).

### Plan: 5c-4 — pliki wsparcia GOG `app/…` w katalogu gry (2026-12-14)

Próba na żywo: Beneath a Steel Sky instaluje się, ale ScummVM kończy pracę od razu („Unrecognized game target
'beneath'”). Pełny `beneath.ini` (z `gameid=sky`) to plik wsparcia `app/beneath.ini`; klient kładł go w
`__support/app/`, a skrypt `setIni` tworzył w katalogu gry nowy plik tylko z pięcioma kluczami. W paczkach GOG
plik wsparcia ze ścieżką `app/…` należy do katalogu gry (tak umieszcza go Galaxy i gogdl); pozostałe zostają w
`__support/`.

- `PackageInstaller` (rozkład pakietu): plik wsparcia `app/<ścieżka>` → `<ścieżka>` w katalogu gry; gdy zwykły
  plik pakietu ma tę samą ścieżkę, wsparcie zostaje w `__support/app/` (nie nadpisuje pliku gry).
- NAPRAW pomija pliki wsparcia (jak `keep`): skrypt gry je zmienia (`setIni`), więc różnica to nie uszkodzenie.
  Usuwanie i aktualizacja bez zmian.
- `GogFinalizer` bez zmian: `supportData` ze źródłem `{supportDir}\app\…` już szuka pliku w katalogu gry.
- Testy: rozkład pliku `app/…`, kolizja ze zwykłym plikiem, `supportData` z takim źródłem.

Czego NIE dotyka: serwera, formatu manifestu, allowlisty akcji skryptu, plików wsparcia spoza `app/`.

**Wykonanie (2026-12-14):** debug 661/661, ASan `GameActions` 5/5, clang-tidy i linty czyste. Nowe asercje w teście
instalacji padają na starym instalatorze (`gameid=sky` brak, plik w `__support/app/`). Ręczne uruchomienie ScummVM
z gry zainstalowanej przed poprawką: „Unrecognized game target 'beneath'”. Próba na żywo po poprawce (użytkownik,
serwer testowy): ponowna instalacja z UAC, gra uruchamia się w ScummVM.

### Plan: 5e-7 — grafiki pobierane też przy starcie klienta (2026-12-14)

Próba na żywo: klient z biblioteką zsynchronizowaną przed 5e-4 nie pobrał żadnej okładki. `syncMedia()` ruszało
tylko przy zmianie rewizji biblioteki, a pierwsza publikacja przy starcie odbywa się, zanim powstaje `MediaSync`,
więc przy niezmienionej bibliotece pobieranie nie startowało nigdy.

- `ClientCore::openSession`: po synchronizacji biblioteki wymuszona publikacja (pierwsza, sprzed sesji, nie ma
  okładek, a rewizja zwykle się nie zmienia — okładki nie pokazywały się nigdy po restarcie) i jawne `syncMedia()`
  (plan to jedno zapytanie; pusty plan = bez zadania w pasku).
- Pasek zadań (zgłoszenie użytkownika z konsoli klienta): funkcja `left()` w `JobBar.qml` (5e-1) zasłaniała stałą
  właściwość `Item.left`, więc wiązanie tekstu rzucało `TypeError` i pasek był pusty w trakcie każdego zadania.
  Nazwa `etaText()`. Do tego jednostka postępu: sygnał `jobProgress` niesie `unit` (`bytes` / `items`),
  `AppState.jobUnit`; „Pobieranie grafik: 25 z 300” zamiast „0,0 z 0,0 MB”.
- Test QML `tst_jobbar.qml` (bajty, sztuki, czas do końca, komunikat po zadaniu) przez `AppState.setJobProgress` /
  `setJobFinished` (te same sloty, do których podłączony jest rdzeń).

Czego NIE dotyka: serwera, `MediaSync`, reguły planu, układu UI.

**Wykonanie (2026-12-14):** próba na żywo (serwer testowy, klient na ramdysku): przed poprawką brak okładek i
pusty pasek, po poprawce okładki czterech gier widoczne od startu. `tst_jobbar` pada na starym `JobBar.qml`
(3 porażki), przechodzi na nowym (QML 36/36). Niesprawdzone na żywo: tekst paska w trakcie zadania (pokazany
tylko testem).

### Plan: 5e-6 — pobieranie grafik w porcjach, bez blokowania klienta (2026-12-14)

Pierwsza synchronizacja grafik dużej biblioteki (5e-4) szła jednym wywołaniem na wątku roboczym klienta, więc
ZAINSTALUJ, GRAJ czy ustawienia czekały do końca pobierania.

- `MediaSync`: `plan()` (lista pozycji) i `fetch(pozycje)` (pobranie, zapis, raport) jako osobne kroki; `sync()`
  zostaje i składa się z nich (testy, jedno miejsce reguły).
- `ClientCore`: plan raz, potem porcje po 25 grafik, każda w osobnym przebiegu pętli zdarzeń wątku roboczego
  (`QTimer::singleShot(0)`), więc polecenia z UI wchodzą między porcje. Postęp i ETA jak dotąd; po porcjach
  ponowny plan (powyżej 5000 pozycji), koniec przy pustym planie albo rundzie bez postępu.
- Test: `fetch` porcjami daje ten sam wynik co `sync` (pliki, wiersze, raport).

Czego NIE dotyka: serwera, formatu plików i bazy, UI.

**Wykonanie (2026-12-14):** zrobione; debug 661/661, testy `MediaSync` także w ASan, linty czyste. Niesprawdzone:
czy polecenie z UI rzeczywiście wchodzi między porcje w prawdziwym kliencie (brak testu pętli zdarzeń
`ClientCore`) i zachowanie paska zadania, gdy w trakcie pobierania grafik rusza instalacja (oba zadania pokazują
się na zmianę w jednym pasku).

### Plan: poprawki z przeglądu zgłoszeń (2026-12-14, decyzja użytkownika)

- AUTH-001: rejestracja po weryfikacji hasła (bez blokady bazy) sprawdza też, że hash hasła się nie zmienił;
  test: zmiana hasła w trakcie `verify` → 401.
- AUTH-002: bez zmiany protokołu (token urządzenia wydawany raz, R3-06 — decyzja użytkownika). Klient, który dostał
  „zatwierdzone” bez tokenu, mówi graczowi dokładnie, co się stało i co zrobić (nowy kod błędu
  `ClientErrc::token_lost`, osobny komunikat w UI).
- PROC-001: błąd `ResumeThread` kończy proces gry i zwraca błąd uruchomienia.
- PROC-002: `GameProcess::wait` odróżnia limit czasu od błędu Windows (błąd z kodem zamiast `false`), więc pętla
  launchera nie kręci się bez końca na 100% CPU.
- WIN-001: `data_dir` z pliku konfiguracji zamieniany na ścieżkę jako UTF-8 (`std::u8string`, jak reszta serwera);
  test z polskimi znakami.
- SEC-001: bez zmiany zachowania; komentarz przy `safe_join`, że sprawdzenie jest tylko leksykalne (pliki gier
  chroni `no_reparse` w instalatorze, R4-07).
- DOC-001: README (stan etapów) i nieaktualny komentarz w `CMakeLists.txt`.

Czego NIE dotyka: protokołu rejestracji, wyścigu sprawdzenie–zapis przy junction (wymaga uchwytów z
`FILE_FLAG_OPEN_REPARSE_POINT`, osobny krok), zamian ścieżek po stronie klienta.

**Wykonanie (2026-12-14):** zrobione; debug 660/660, ASan dla serwera (app, main) i `cli_infra` 42/42, clang-tidy
i linty czyste. Testy AUTH-001 i WIN-001 sprawdzone też na kodzie sprzed poprawki: tam padają. Bez testu:
PROC-001/002 (błędu `ResumeThread` i portu zakończenia nie da się wywołać w teście bez podmiany API Windows) i
komunikat AUTH-002 w oknie rejestracji.

### Plan: 5e-5 — extras w kliencie (2026-12-14, decyzje użytkownika z 2026-12-12)

Serwer już podaje extras jako pakiet `gogx:<pid>`: pliki `extras/<nazwa>` czytane wprost z folderu extras
(`root_file`, chunki po 1 MiB, ADR 0016), więc wznawianie i brak kopii w magazynie są spełnione bez nowej trasy
z Range (świadome odejście od wariantu z pytania: ta sama właściwość, zero nowego kodu serwera). Pakiet istnieje
tylko dla extras pobranych przez serwer — to lista pokazywana graczowi (decyzja użytkownika).

- `PackageInstaller::relocate(id, rel_dir)` + `PackageStore::set_rel_dir`: przeniesienie plików pakietu (ten sam
  wolumin) i zapis nowego katalogu; ścieżki sprawdzone przed ruszeniem czegokolwiek (R4-07).
- `GameActions`: `GameView` zna extras (`gogx:<pid>`, rozmiar, czy zainstalowane, katalog); `install_extras`
  do katalogu gry (`games/<Gra>/extras/…`), a dla gry niezainstalowanej do `extras/<Gra>/extras/…`; instalacja gry
  z opcją „z extras” i przeniesienie wcześniej pobranych extras do katalogu gry; `uninstall(game, keep_extras)`:
  zostawione extras wracają do `extras/<Gra>`, inaczej są usuwane.
- UI (`GameDetails`): przełącznik „Z EXTRAS” przy ZAINSTALUJ, akcja „POBIERZ EXTRAS” / „OTWÓRZ EXTRAS” także dla
  gry niezainstalowanej, przy ODINSTALUJ pytanie „Zostawić extras?”. Postęp i ETA w pasku zadania jak przy grze.

Czego NIE dotyka: serwera, rozpakowywania archiwów (zostają jak są), wyboru pojedynczych plików extras, extras
gier spoza GOG.

**Wykonanie (2026-12-14):** zrobione; debug 658/658 (nowe: cykl extras przed grą → przeniesienie → zostawienie →
usunięcie, instalacja z extras; QML: przełącznik, pytanie przy ODINSTALUJ), testy klienta w ASan, clang-tidy i linty
czyste. Różnica wobec pytania: gra niezainstalowana trzyma pliki w `extras/<Gra>/extras/…` (manifest serwera ma
przedrostek `extras/`). Niesprawdzone: prawdziwe extras z serwera testowego (duże pliki, wznawianie po przerwie),
OTWÓRZ EXTRAS w Eksploratorze i wygląd przycisków w GUI.

### Plan: 5e-4 — klient: lokalna kopia grafik i okładki w bibliotece (2026-12-14, decyzja użytkownika)

- `app::MediaSync`: plan `GET /me/media-plan` w rundach, każda grafika `GET /media/{sha256}?v=`, bajty sprawdzone
  z ETag (SHA-256 wariantu), zapis atomowy do `<root>/data/images/<sha256>` (nazwa = identyfikator grafiki), wiersz
  w `images`, raport `PUT /devices/me/media`. Grafika już zapisana tylko raportowana. Brak wariantu albo zły hash
  pomija pozycję (runda bez pobrań kończy synchronizację), błąd sieci przerywa.
- `ClientCore`: po wysłaniu biblioteki pobiera grafiki jako zadanie z postępem i ETA („Pobieranie grafik”),
  potem wysyła bibliotekę ponownie z okładkami z `images` (wybór konta wygrywa z `cover_sha256` serwera).
- `EsImageProvider` (`image://es/<sha256>`, tylko 64 znaki hex, R4-11) czyta plik bez bazy i skaluje do
  `sourceSize`; `LibraryModel` dostaje rolę `cover`; `CoverTile` pokazuje obraz, a bez niego tytuł.
- Miniatury: decyzja użytkownika — bez es-imgdec u klienta; okładki GOG są małe, więc siatka skaluje `orig`
  (ADR 0020 zaktualizowany).

Czego NIE dotyka: pobierania od dostawców bez serwera (później), teł, logo i ikon w UI (pobierane, jeszcze nie
pokazywane), usuwania starych plików po zmianie grafiki, extras.

**Wykonanie (2026-12-14):** zrobione; debug 656/656, test `MediaSync` także w ASan, linty czyste. Niesprawdzone:
clang-tidy nowych plików (brak w bazie tidy, sprawdzi CI), wygląd okładek w prawdziwym kliencie (bez uruchomienia
GUI) i czas pierwszej synchronizacji dużej biblioteki (zadanie idzie na wątku roboczym klienta, więc polecenia z UI
czekają na koniec pobierania grafik).

### Plan: 5e-3 — serwer: plan lokalnej kopii grafik i raport urządzenia (2026-12-12, decyzja użytkownika)

Klient nie pokazywał okładek, bo nie pobierał grafik; `GET /me/media-plan` i `PUT /devices/me/media` były tylko w
`openapi.yaml`.

- `libs/api`: `MediaPlanPage`, `DeviceMediaReport` (parsowanie i JSON), `parse_media_plan_query` (tylko `limit`).
- `MediaStore::plan`: wybór konta albo grafika domyślna okładki, tła, logo i ikony, bez tych, które urządzenie ma
  w tej wersji; zawsze wariant `orig`, źródło `server`, bez kursora (klient pyta ponownie po raporcie).
  `MediaStore::report`: `device_media`.
- `http`: obsługa obu tras (`no-store`, 204).
- Testy: DTO (odrzucenia: pierwsze źródło nie `server`, `ref` spoza wzorca), plan → raport → pusty plan → zmiana
  wyboru konta.

Czego NIE dotyka: klienta (5e-4), pobierania awaryjnego od dostawców (później, decyzja użytkownika), wariantów
`w1920`/`w3840`.

**Wykonanie (2026-12-12):** zrobione; debug 655/655, clang-tidy i linty czyste.

### Plan: 5e-2 — stare biblioteki redist: `.msi`, PhysX, XNA (2026-12-12, decyzja użytkownika)

Decyzja użytkownika: stare gry potrzebują starych bibliotek; ryzyko DLL obok starego instalatora (T-33,
PRZEGLAD-ETAP5C pkt 2) zaakceptowane. PhysX i XNA były pomijane (brak w tablicy), a ich paczki to często `.msi`.

- `redist_installer`: dokładnie jeden plik `.exe` albo `.msi`.
- `run_redist_checked`: `.msi` — ten sam uchwyt, SHA-256 i podpis pliku, potem `msiexec.exe` z katalogu
  systemowego: `/i "<plik>" /qn /norestart`.
- Tablica: `physx` (`-s` dla `.exe`), `xna` (tylko `.msi`).
- ADR 0010 i PRZEGLAD-ETAP5C: decyzja o T-33 zapisana.
- Testy: wybór `.msi`, niepodpisany `.msi` odrzucony przed UAC.

Czego NIE dotyka: allowlisty wydawców, zasady „nieznany = pominięty”.

**Wykonanie (2026-12-12):** zrobione; testy `[gog]` 14/14, debug zielony, clang-tidy czysty. **Niesprawdzone:** prawdziwy `.msi` PhysX/XNA przez `msiexec` z UAC (czy msiexec otworzy pakiet przy naszym uchwycie tylko do odczytu) i argument `-s` starego `.exe` PhysX.

### Plan: 5e-1 — czas do końca w pasku zadania (2026-12-12, decyzja użytkownika)

Wymóg „każde zadanie: co robi, postęp, ETA” — pasek klienta pokazywał tylko MB.

- `app::Eta` (bez Qt): tempo z ostatnich 15 s, nullopt przy < 2 s danych, cofniętym postępie i nieznanej całości.
- `AppState::jobEta` (sekundy, −1 = nieznany), liczony przy każdym `jobProgress`, zerowany przy zmianie etapu.
- Pasek: „Instalacja: 3,2 z 120,0 MB · zostało ok. 4 min”.
- Test `Eta`.

Czego NIE dotyka: panelu (ma własne ETA zadań serwera), serwera.

**Wykonanie (2026-12-12):** zrobione; debug 653/653, ASan 650/650. Wyglądu paska nie sprawdzano na ekranie.

### Plan: 5d — przegląd bezpieczeństwa Etapu 5c (2026-12-12, zaakceptowany w planie bez nadzoru)

- `docs/security/PRZEGLAD-ETAP5C.md`: R5-09 (po ADR 0010) i R5-10 z dowodami, powierzchnia ataku 5c, znaleziska.
- Poprawki drobne i zgodne z dotychczasowym projektem robione od razu; ryzyka wymagające decyzji — do użytkownika.

Czego NIE dotyka: projektu finalizacji i redist (zmiany wymagające decyzji czekają).

**Wykonanie (2026-12-12):** przegląd zrobiony. Naprawione: `Software\Khronos` (warstwy Vulkan, sterowniki
OpenCL) zakazany w kluczach HKLM/HKCU skryptów (test). Do decyzji: DLL podłożona obok starego instalatora redist
w katalogu użytkownika (T-33).

### Plan: 5c-3 — wybór języków przy instalacji, widoczna konfiguracja gry, NAPRAW (2026-12-12, zaakceptowany w planie bez nadzoru)

Instalacja gry GOG brała zawsze angielski (`default_selection`, shortcut do 5c-3); po pobraniu plików pasek stał
na 100% bez słowa o konfiguracji gry i bibliotekach; nie było sposobu na ponowienie czekających wpisów rejestru i
bibliotek poza GRAJ i ponowną instalacją.

- `GameView::languages`: języki pakietu (domyślny pierwszy), puste przy jednym języku albo zainstalowanej grze.
  `GameActions::install(game, options, languages)`: wybrane języki (tylko z pakietu; pusty wybór = domyślny), język
  główny = pierwszy wybrany.
- `InstallOptions::stage`: nazwa etapu po plikach („Konfiguracja gry”, „Biblioteka MSVC2017”); pasek zadania pokazuje
  ją zamiast stojącego 100%.
- `GameActions::repair` (NAPRAW, gra GOG zainstalowana): biblioteki niezainstalowane albo czekające na UAC, czekające
  wpisy HKLM, sprawdzenie plików; komunikat dla gracza (pliki w porządku albo liczba uszkodzonych z radą „odinstaluj i
  zainstaluj ponownie”).
- UI: przy więcej niż jednym języku rząd przełączników języków nad ZAINSTALUJ (góra/dół między rzędami, Enter
  przełącza, ostatniego nie da się odznaczyć); NAPRAW obok ODINSTALUJ.
- Testy: wybór języka w instalacji, NAPRAW (komunikat, ponowne okno UAC), QML: przełączniki języków klawiaturą, NAPRAW.

Czego NIE dotyka: extras (dystrybucja extras do klienta nie istnieje — decyzja użytkownika), ponownego pobrania
uszkodzonych plików (NAPRAW tylko je wskazuje), ETA (pasek ma liczby MB; czas do końca — osobny krok), serwera.

**Wykonanie (2026-12-12):** wszystkie punkty zrobione. Testy: wybór języków (`index_languages`,
`chosen_selection`), etap „Konfiguracja gry”, NAPRAW (trzecie okno UAC, „pliki w porządku”, potem 1 uszkodzony
plik), QML: przełączniki języków samą klawiaturą i NAPRAW. Debug 652/652, ASan 649/649, clang-tidy i linty czyste.
Wyglądu nie sprawdzano na ekranie (TV i pulpit); nazwy języków z `Qt.locale(kod).nativeLanguageName`.

### Plan: niestabilne testy CI bez obniżania progów (2026-12-12, zaakceptowany w planie bez nadzoru)

Przegląd 12 nieudanych pierwszych prób CI z 2026-12-08…12: fikstura klienta `put_chunk: database is locked` (6),
`ChunkSet` 1,25 s przy budżecie 1 s (3), es-imgdec AppContainer pod ASan (2, bez treści błędu), panel (2, już
naprawione wcześniej).

- Testy klienta: jedno pomocnicze `open_server_db` z `busy_timeout` 60 s dla drugiego połączenia z bazą działającego
  serwera (produkcja bez zmian: 5 s).
- `ChunkSet`: najlepsza z 3 prób wyszukiwania; budżet 1 s bez zmian.
- es-imgdec: test wypisuje treść błędu uruchomienia (przyczyna do ustalenia przy kolejnym wystąpieniu).

Czego NIE dotyka: kodu produkcyjnego, progów i budżetów.

**Wykonanie (2026-12-12):** zrobione; debug 652/652, `ChunkSet` Release lokalnie 363 ms. es-imgdec — tylko
diagnostyka, przyczyna nieustalona.

### Plan: 5c-1g — panel łączy się z serwerem na ramdysku (2026-12-12, zaakceptowany w planie bez nadzoru)

Test ręczny 5c-1: panel odrzucał serwer uruchomiony z ramdysku ImDisk („pipe należy do innego procesu niż serwer”).
`QueryFullProcessImageNameW` zwraca dla takiego procesu `\Device\ImDisk0\…`, a panel oczekuje `E:\…`.

- `PipeClient::connect`: porównanie w postaci NT — obraz procesu przez `PROCESS_NAME_NATIVE`, oczekiwany plik przez
  `GetFinalPathNameByHandleW(VOLUME_NAME_NT)`; brak pliku serwera = odrzucenie.
- `current_process_image` (testy): `GetModuleFileNameW`, ścieżka Win32 także na ramdysku.
- Test: istniejący obcy plik jest odrzucany.

Czego NIE dotyka: strony serwera (kontrola wywołującego), protokołu, panelu.

**Wykonanie (2026-12-12):** zrobione; testy `admin_ipc` 13/13 uruchomione z ramdysku E: (prawdziwy proces z
`\Device\ImDisk0`), debug i ASan szybkie testy zielone, clang-tidy czysty. Panel z prawdziwym serwerem na E: nie
sprawdzany ręcznie.

### Plan: 5c-1f — test dwóch gier z tą samą zależnością `gogr:*` (2026-12-12, zaakceptowany w planie bez nadzoru)

Niezrobione w 5c-1: dwie gry wymagające tego samego redist.

- `publish` w fiksturze testów przyjmuje pakiet, katalog i zależności (domyślnie jak dotąd `gog:7`).
- Test: redist uruchamiany raz na komputer, pliki zależności zostają do odinstalowania ostatniej gry.

Czego NIE dotyka: kodu produkcyjnego.

**Wykonanie (2026-12-12):** zrobione; test przechodzi bez zmian w kodzie.

### Plan: 5c-1e — gracz widzi, że wpisy czekają na zgodę UAC (2026-12-12, zaakceptowany w planie bez nadzoru)

Po odmowie w oknie UAC instalacja kończyła się jak zwykły sukces, bez słowa o brakujących wpisach rejestru.

- `InstallOptions::notice`: komunikat dla gracza po udanej operacji. `GameActions::install` zgłasza wpisy HKLM i
  redist czekające na zgodę; pasek zadania pokazuje komunikat po instalacji (zawinięty, bez przedrostka „Błąd:”,
  który zostaje dla błędów).
- GRAJ ponawia okno UAC dla czekających wpisów HKLM przed startem gry; odmowa ani błąd nie blokują gry. Redist
  czekający na zgodę — przy ponownej instalacji gry (jak w 5c-2).
- Test: komunikat po odmowie i drugie okno UAC przy GRAJ.

Czego NIE dotyka: serwera, kroków finalizacji, wyglądu poza paskiem zadania.

**Wykonanie (2026-12-12):** zrobione; debug 651/651. Wyglądu paska z długim komunikatem nie sprawdzano na ekranie.

### Plan: 5c-1d — dziennik finalizacji także przy błędzie (2026-12-12, zaakceptowany w planie bez nadzoru)

Test ręczny 5c-1: przy błędzie `reg.exe` dziennik `finalize-gog-<pid>.log` był pusty, bo ścieżki błędu wracały
przed zapisem.

- `GogFinalizer::finalize` = opakowanie `finalize_into`: przy błędzie dopisuje „błąd: <opis>” i zapisuje dziennik.
- Test: błędny skrypt zostawia w dzienniku przyczynę.

Czego NIE dotyka: kroków finalizacji, UI, serwera.

**Wykonanie (2026-12-12):** zrobione; test `[gog]` 14/14.

### Plan: 5c-2 — instalatory redist GOG z UAC po sprawdzeniu podpisu (2026-12-12, zaakceptowany)

Decyzje użytkownika z 2026-12-12: plan zaakceptowany; redist nieznany klientowi albo z podpisem, który nie przejdzie
sprawdzenia, jest pomijany i zapisywany w dzienniku (gra instaluje się dalej). ADR 0010 opisuje zasady.

- `gog_redist` (czysta logika): tablica cichych argumentów po id zależności (`MSVC2005`…`MSVC2022`, `DirectX`,
  `OpenAL`, `DotNet…`), wybór instalatora (dokładnie jeden `.exe` w katalogu zależności), kody sukcesu (0, 3010,
  1638), allowlista podpisujących (Microsoft Corporation, NVIDIA Corporation), tablica SHA-256 (na razie pusta).
- Windows: plik otwarty jednym uchwytem z `FILE_SHARE_READ` od sprawdzenia do końca instalatora; SHA-256 i
  `WinVerifyTrust` z tego uchwytu, podmiot podpisującego z łańcucha; potem `ShellExecuteExW` „runas” z oknem
  widocznym (instalator, który mimo argumentów pokaże okno, nie zawiśnie niewidoczny).
- `GogFinalizer::run_redist`: raz na komputer (wiersz `redist` w `finalize_steps` zależności: done | pending |
  rejected | failed), odmowa UAC = pending i ponowienie przy kolejnej instalacji, dziennik
  `finalize-gogr-<id>.log`. `GameActions::install` uruchamia redist zależności po instalacji plików gry.
- Odinstalowanie gry nie usuwa redist z systemu (pliki w `redist/<id>` jak dotąd, licznik użyć).
- ADR 0010, `docs/db/client-schema.md`, model zagrożeń (T-30…T-33 dotyczą redist).

Czego NIE dotyka: serwera, UI (stan „czeka na UAC” to krok 3 planu), HKLM, skryptów gier.

**Wykonanie (2026-12-12):** wszystkie punkty zrobione; PhysX i XNA poza tablicą (argumenty niepewne) — pomijane z
wpisem w dzienniku. Testy: tablica, wybór instalatora, kody, allowlista; `run_redist` z atrapą (odmowa UAC →
ponowienie, potem raz na komputer, nieznany i odrzucony pominięte); prawdziwe `run_redist_checked` na pliku bez
podpisu → odrzucony przed UAC. Debug 651/651, ASan 648/648, clang-tidy i linty czyste. **Niesprawdzone:** prawdziwy
instalator Microsoftu z oknem UAC (czeka na użytkownika) i to, czy GOG trzyma w paczce zależności dokładnie jeden
`.exe`.

### Plan: 5c-1c — POBIERZ zakłada magazyn GOG, panel mówi, kiedy gry się pobierają (2026-12-12)

Zgłoszenie użytkownika: „serwer sam nie pobiera gier, najpierw musiałem synchronizować listę i po skończeniu nic
nie robi”. Na świeżym serwerze (bez przejęcia archiwum GogGui) nie ma magazynu GOG, więc POBIERZ zwracało 409 bez
opisu, a zaplanowane sprawdzenia niczego nie pobierały. Decyzje użytkownika z 2026-12-12: serwer nie musi pobierać
sam zaraz po synchronizacji, jeśli panel jasno to opisze; nowe gry czekają na swój termin sprawdzenia; przejęcie
archiwum GogGui jest jednorazowe przy instalacji, a przejęte archiwum jest jedynym magazynem.

- `GogIngest::prepare_store`: zakłada pusty magazyn (`create_store`), gdy go nie ma, przejęcie nie trwa i katalog
  magazynu jest ustawiony. `GogSync::game_action` (POBIERZ) woła go przed sprawdzeniem gotowości.
- 409 z akcji na grze ma opis: brak magazynu (trwa przejęcie albo nie da się go utworzyć), gra niepobrana
  (NAPRAW), trwa pobieranie (USUŃ).
- Panel: „Pobieranie automatyczne” mówi, kiedy pobierają się nowe gry z listy (przy zaplanowanym sprawdzeniu albo
  od razu przyciskiem POBIERZ); „Magazyn” bez magazynu: „brak — powstanie przy pierwszym POBIERZ albo przy
  przejęciu archiwum GogGui”.

Czego NIE dotyka: przejęcia GogGui (nadal wymaga braku magazynu; robione raz przy instalacji), harmonogramu
sprawdzeń (sloty zostają), klienta.

**Wykonanie (2026-12-12):** wszystkie punkty zrobione. Dodatkowo `GET gog/verify` bez magazynu zwraca 404 „brak
magazynu GOG” (zwracało 200 ze starym stanem, więc panel nigdy nie widział braku). Testy: `prepare_store` (blokada
na czas przejęcia, istniejący magazyn zostaje, brak katalogu), `game_action` (tylko POBIERZ zakłada magazyn);
debug 647/647. Test ręczny na serwerze testowym bez znacznika magazynu: `GET gog/verify` → 404, NAPRAW → 409 z
opisem, POBIERZ (Tyrian 2000) → 202, magazyn założony, gra pobrana. Wyglądu panelu nie sprawdzano na ekranie.

### Plan: 5c-1b — odinstalowanie kasuje klucze rejestru utworzone przez instalację (2026-12-12)

Decyzja użytkownika z 2026-12-12 („tak kasuj klucze”) zastępuje „bez kasowania kluczy” z ADR 0010: po
odinstalowaniu gry zostawały puste klucze (np. `HKLM\SOFTWARE\WOW6432Node\GOG.com\Games\<pid>`).

- `RegistryAccess`: `key_exists` (HKCU; HKLM w widoku `WOW6432Node` albo natywnym) i `remove_user_key` (HKCU,
  z podkluczami).
- HKCU: krok, który pierwszy zapisuje do nieistniejącego klucza, zapamiętuje `new_key`; cofnięcie kasuje ten klucz
  z całą zawartością (także tym, co gra zapisała później).
- HKLM: tuż przed `reg.exe import` lista kluczy (w każdym widoku), których jeszcze nie ma, trafia do kroku `hklm`;
  cofnięcie dopisuje do tego samego pliku `.reg` linie `[-klucz]` — nadal jedno okno UAC.
- Klucze istniejące przed instalacją (np. wspólny klucz wydawcy) tracą tylko wartości instalacji, jak dotąd. Klucze
  nadrzędne utworzone po drodze (np. `GOG.com\Games` przy pierwszej grze) zostają puste.
- ADR 0010, `docs/db/client-schema.md`, T-34: opis kasowania.

Czego NIE dotyka: serwera, UI, plików gry, kluczy spoza listy kroków finalizacji.

**Wykonanie (2026-12-12):** wszystkie punkty zrobione. Kasowany klucz HKLM musi być kluczem jednej z wartości
kroku i przejść allowlistę (lokalna baza nie wskaże innego klucza); `[-klucz]` na końcu pliku, po usunięciu
wartości. Testy: nowy przypadek (klucz HKCU utworzony przez instalację skasowany raz razem z wartością zapisaną
później przez grę, klucz istniejący zostaje; `[-…]` dla obu widoków HKLM tylko dla nowego klucza), `reg_file` z
`drop_keys`; debug 645/645. Test ręczny (Beneath a Steel Sky, prawdziwy rejestr): instalacja zapisała oba klucze
`GOG.com\Games\1207658695` jako nowe, odinstalowanie skasowało je jednym UAC; `GOG.com\Games` zostaje.

### Plan: 5c-1a — poprawki z testu na prawdziwej grze GOG (2026-12-12)

Test ręczny (Beneath a Steel Sky, serwer testowy z nowym kontem GOG): po zgodzie w UAC `reg.exe import` kończył
się kodem 1. Przyczyna: klient trzymał plik `.reg` uchwytem z prawem zapisu i `FILE_SHARE_READ`, a `reg.exe` nie
otwiera pliku, do którego ktoś ma otwarty zapis (potwierdzone na kluczu testowym HKCU: „Error opening the file”).

- `GogFinalizer::import_hklm`: zapis pliku (`CREATE_NEW`) i zamknięcie, potem ponowne otwarcie tylko do odczytu z
  `FILE_SHARE_READ` (bez zapisu i usuwania przez innych), porównanie treści przez ten uchwyt i trzymanie go do końca
  `reg.exe`. Ochrona z ADR 0010 zostaje: `reg.exe` czyta treść porównaną z tego samego, niezmiennego pliku.
- Test: atrapa UAC otwiera plik tak jak `reg.exe` (`GENERIC_READ`, `FILE_SHARE_READ`), więc ten błąd wraca jako
  czerwony test.
- ADR 0010: opis uchwytu poprawiony.

Dalsze błędy z tego samego testu:
- Instalacja z pustym wyborem pomijała wszystkie jednostki językowe: z Beneath a Steel Sky instalował się sam
  ScummVM (bez danych gry i `goggame-*.info`, więc `EXE` w rejestrze pusty). Błąd sprzed 5c-1. `GameActions`
  wybiera angielski, bez niego pierwszy język z indeksu (`default_selection`); pytanie o języki dojdzie w UI w 5c-3.
  `PackageInstaller::requires_of` → `index_of` (zależności i języki z jednego indeksu).
- Akcje skryptu mają pole `languages` (np. `guioptions=lang_English` tylko dla `en-US`); klient wykonywał wszystkie
  warianty językowe. `plan_script` dostaje język instalacji i pomija akcje innych języków (`*`, ten sam kod albo
  język bez regionu pasują; bez wyboru — angielski). Język trafia też do `LANGUAGE` w rejestrze.
- Ścieżka katalogu klienta z Qt ma `/` (`E:/…\games\…` w `PATH` gry): `ClientRoot::open` zamienia na `\`
  (`make_preferred`), u źródła dla wszystkich użytkowników ścieżki.

Czego NIE dotyka: serwera (osobny krok: magazyn GOG przy ręcznym POBIERZ i opis w panelu), UI, puste klucze HKLM po
odinstalowaniu zostają (ADR 0010: bez kasowania kluczy).

**Wykonanie (2026-12-12):** wszystkie punkty zrobione. Testy: nowy test uchwytu (czerwony na starym kodzie, 3/3),
`default_selection`, filtr języków skryptu; debug 644/644. Test ręczny na serwerze testowym z nowym kontem GOG
(Beneath a Steel Sky): instalacja → 40 plików z danymi gry, skrypt (`saves`, 5× `setIni` w `beneath.ini` ze
ścieżkami gry), jedno okno UAC, 12 wartości HKLM w obu widokach (`PATH`, `EXE` = `ScummVM\scummvm.exe`,
`LAUNCHCOMMAND`, `LANGUAGE` = english); odinstalowanie → katalog gry usunięty, wartości HKLM usunięte drugim UAC
(puste klucze zostają). Pułapki z testu: kopia klienta sprzed przebudowy (ninja przerywa po pierwszym błędzie
linkera — sprawdzać datę pliku), `es_cli_app.lib` uszkodzony przy `-j 4` (wyścig linkera, `-j 1` przechodzi).

### Plan: 5c-1 — finalizacja gier GOG w kliencie (skrypty, rejestr, pliki wsparcia, zależności) (2026-12-12, zaakceptowany)

Decyzje użytkownika z 2026-12-12:
- **Rejestr:** każdy klucz `Software\…` ze skryptu gry z blokadą drzew systemowych (`Microsoft`, `Classes`,
  `Policies`, `Wow6432Node\Microsoft` i podobne). HKCU bez UAC, HKLM jednym UAC. Rewizja ADR 0010.
- **Pliki:** także w folderach użytkownika (Dokumenty, AppData, LocalAppData, Zapisane gry).

Krok 5c (ETAPY.md) podzielony na trzy części, każda w osobnym PR:
- **5c-1:** ta część.
- **5c-2:** redist przez UAC. Podpis Authenticode z allowlisty wydawców albo SHA-256 z tablicy, uchwyt bez
  współdzielenia zapisu.
- **5c-3:** w UI wybór zadania startowego i widoczna finalizacja, z postępem i zapowiedzią okna UAC.

Wzorzec: sprawdzona finalizacja starego projektu (`gogfinal.py`). Tu przepisana w C++ z allowlistą akcji
(ADR 0010, ARCHITECTURE §6.1 kroki 5–6).

- **Pliki wsparcia:** pliki z flagą `support` trafiają do `<katalog gry>/__support/<ścieżka>`. To
  `{supportDir}` skryptów. Dziś klient kładzie je obok plików gry.
- **Zależności:** pakiety z `requires` (`gogr:*`) instalowane tym samym mechanizmem do `<root>/redist/<id>/`,
  raz na komputer. Licznik użyć: odinstalowanie ostatniej gry usuwa pakiet. W 5c-1 tylko pliki, bez uruchamiania.
- **`GogFinalizer`** (`client/app`) czyta `goggame-<pid>.script` przez parser z limitami (rozmiar, liczba akcji,
  długości). Akcje z allowlisty:
  - `supportData`: kopia pliku albo folderu, albo pusty folder;
  - `setIni`;
  - `setRegistry`;
  - `savePath`: folder zapisów, odinstalowanie go nie rusza.
  - Warunki `onlyOnce`, `onLanguageChange` i `onVersionChange` działają jak w starym projekcie. Symbole
    `{app}`, `{supportDir}`, `{productID}`, `{languageName}` i foldery użytkownika rozwijane są z listy znanych.
    Nieznany symbol albo akcja (np. `execute`) jest pomijana z wpisem w dzienniku, nigdy nie uruchamia programu.
- **Gdzie wolno pisać:**
  - pliki tylko w katalogu gry i w folderach użytkownika: Dokumenty, AppData, LocalAppData, Zapisane gry
    (ścieżka po `safe_join`, bez `..` i punktów ponownej analizy);
  - rejestr według decyzji niżej;
  - HKCU bez UAC;
  - HKLM: jeden plik `.reg` na grę (z widokiem `WOW6432Node` dla 32-bitowej gry), utworzony z `CREATE_NEW` w
    losowym katalogu `<root>/data/tmp/`, z trzymanym uchwytem. Plik jest sprawdzany bajt w bajt tuż przed
    `reg.exe import` z UAC, a po imporcie klient porównuje wpisy;
  - wartości instalatora GOG w `HKLM\SOFTWARE\GOG.com\Games\<pid>` (`PATH`, `EXE`, `WORKINGDIR`,
    `LANGUAGE`, …) z tym samym plikiem, bo szukają ich łatki i GOGDOSConfig.
- **Kroki i cofanie:** `finalize_steps` (`kind`, `args_json`, `undo_json`, `needs_uac`, `state`).
  - Gra jest `installed` dopiero po finalizacji.
  - Odmowa UAC daje stan `finalize_pending` z możliwością ponowienia, a gra działa bez kroków HKLM, jak w starym
    projekcie.
  - Odinstalowanie cofa kroki w odwrotnej kolejności. HKLM cofa się jednym UAC (`reg.exe import` pliku z
    usunięciami tych samych wartości). Zapisy gracza i `savePath` zostają.
  - Dziennik w `<root>/data/logs/`.
- **Testy (`fast`, bez prawdziwego rejestru: atrapa rejestru i atrapa „uruchom z UAC”):**
  - każda akcja i warunek;
  - symbole i nieznany symbol;
  - ścieżki z `..`, bezwzględne, UNC, `CON`, poza dozwolonymi folderami;
  - generator `.reg` (pid z `\`, `..`, długie wartości, znaki sterujące, typy `REG_SZ`/`REG_DWORD`/
    `REG_EXPAND_SZ`/`REG_BINARY`, cudzysłowy);
  - plik `.reg` zmieniony przed importem i inne wpisy po imporcie;
  - odmowa UAC;
  - odinstalowanie cofa kroki;
  - zależność instalowana raz i usuwana z ostatnią grą;
  - pliki `support` w `__support`.
  - Ręcznie: jedna gra DOS z makiety (instalacja klientem z serwera makiety).
- **Dokumenty:** ADR 0010, czyli allowlista rejestru według decyzji, nowa rewizja z datą; `client-schema.md`
  (stan `finalize_pending`); THREAT-MODEL T-34.

Czego NIE dotyka: uruchamiania redist (5c-2), UI wyboru zadania (5c-3), serwera i formatu pakietów, gier już
zainstalowanych (nie są finalizowane wstecz; zrobi to NAPRAW w UI z 5c-3).

**Wykonanie (2026-12-12):**
- `gog_script` (czysta logika): skrypt na kroki, symbole jak w Inno Setup (`{supportDir}` = `<gra>/__support`),
  warunki `onlyOnce`/`onLanguageChange`/`onVersionChange`, klucze `Software\…` z blokadą drzew systemowych, typy
  `REG_SZ`/`REG_EXPAND_SZ`/`REG_DWORD`/`REG_BINARY`, generator `.reg`, wartości instalatora GOG, `ini_set`.
  Ścieżki: katalog gry albo foldery użytkownika; reszta pod folderem przez `safe_rel` (bez `..`, `CON`, strumieni
  NTFS). Dodatkowo `saveToFile` (tylko katalog gry), zgodnie ze starym `gogfinal.py`.
- `GogFinalizer`: kroki w `finalize_steps` (`hklm` = `pending|done`, `done`, `requires`), pliki tylko utworzone przez
  finalizację trafiają do cofnięcia, HKCU z poprzednią wartością, HKLM jednym `reg.exe import` (plik `CREATE_NEW` w
  losowym katalogu, uchwyt bez współdzielenia zapisu, odczyt kontrolny przed startem, porównanie po imporcie),
  punkty ponownej analizy odrzucane, dziennik `<root>/data/logs/finalize-<pakiet>.log`.
  `WindowsRegistry`, `run_elevated` (`runas`), `system_folders` (`SHGetKnownFolderPath`) w `gog_windows.cpp`.
- `PackageInstaller`: pliki `support` przenoszone do `__support/` w `resolve()` (instalacja i aktualizacja),
  `requires_of`. `GameActions`: zależności do `redist/<id>` przed grą, finalizacja po plikach, deinstalacja cofa
  kroki i usuwa nieużywane zależności. `ClientCore` tworzy finalizator.
- Testy: `test_gog_script` (5 przypadków), `test_gog_finalizer` (3, atrapa rejestru i UAC), `test_game_actions`
  (plik wsparcia, skrypt, odmowa UAC, deinstalacja). Debug 642/642, ASan 639/639, clang-tidy i linty czyste.
- Nie zrobione w tym kroku: test ręczny z grą DOS (zapis prawdziwego HKLM i okno UAC na komputerze użytkownika —
  po jego zgodzie); test dwóch gier z prawdziwym pakietem `gogr:*` (licznik sprawdzony na poziomie bazy); test
  podmiany pliku `.reg` przed importem.

### Plan: akcje na pojedynczej grze GOG — POBIERZ, SPRAWDŹ BUILD, NAPRAW, USUŃ Z MAGAZYNU (2026-12-12, zaakceptowany)

Decyzja użytkownika z 2026-12-12: wszystkie cztery przyciski w sekcji „Gry GOG”, przy każdej grze.

- **Wybór dla gry:** nowa kolumna `gog_products.download_choice` w migracji. Wartości: `NULL` = według
  trybu, `always` = POBIERZ, `never` = USUŃ. Reguła z PR #58 dostaje trzeci argument:
  `auto_ingest(mode, downloaded, choice)`. `always` → tak, `never` → nie, inaczej tryb. Konsumenci bez zmian:
  `gog_check` i `apply_auto_download`. Dzięki temu pobrana ręcznie gra dostaje też aktualizacje, a usunięta nie
  wraca sama przy trybie „wszystkie”.
- **API** (`admin-local.yaml`): `POST /admin/gog/games/{product_id}/{action}`, gdzie `action` to `download`,
  `check`, `repair` albo `delete`. Odpowiedź 202 z `JobsCreated`; `delete` daje 204. Gra spoza posiadanych
  daje 404. Konto GOG niepołączone daje `gog_auth_required` (nie dotyczy `delete`). Brak magazynu GOG daje 409.
- **POBIERZ:** `choice = always`. Gdy gra ma build `new`, od razu `gog_ingest`; inaczej `gog_check` z
  priorytetem, które po znalezieniu buildu kolejkuje pobranie według reguły.
- **SPRAWDŹ BUILD:** `gog_check` tej gry. Używa istniejącego `GogSync::sync` z `product_ids = [pid]`.
- **NAPRAW:** tylko gra pobrana (inaczej 409). `reingest(pid)` i `gog_ingest`, tak jak naprawa z `gog_verify`.
  Ingest sprawdza każdy chunk z dysku i brakujące lub złe pobiera z CDN. Działa niezależnie od trybu.
- **USUŃ Z MAGAZYNU** (w panelu z potwierdzeniem, jak USUŃ korzeń):
  - `choice = never`;
  - zadania `gog_ingest`/`gog_check` tej gry w kolejce zostają anulowane;
  - wersje pakietu `gog:<pid>` przechodzą w `retiring` z okresem łaski (decyzja: trwające pobieranie u klienta
    może się dokończyć), a pakiet traci `current`;
  - `current_build_id = NULL`, a pobrany build przestaje być `ingested`, więc gra jest znowu „nie pobrana”;
  - pliki usuwa zwykły GC po okresie łaski (decyzja: bez osobnego zlecenia GC). Chunki wspólne z innymi
    grami zostają.
  - W panelu stan „nie pobrana (wykluczona)”.
- **Panel, sekcja „Gry GOG”:** przyciski zależne od stanu:
  - POBIERZ przy grze niepobranej;
  - SPRAWDŹ BUILD zawsze;
  - NAPRAW i USUŃ przy pobranej.
  - Wynik w notce i w pasku pracy.
- **Testy:**
  - serwer: każda akcja, reguła z `choice`, usunięcie (wersje wycofane, gra niepobrana, przy trybie
    „wszystkie” nie wraca);
  - HTTP: kody 202/204/404/409;
  - QML: przyciski według stanu, potwierdzenie usunięcia.
- **Próba na makiecie:** NAPRAW i USUŃ na jednej z 3 pobranych gier, POBIERZ tej samej. Tryb makiety „nic”,
  więc pobierze się tylko ta gra.

Czego NIE dotyka: gier zainstalowanych już u klientów. Po usunięciu z magazynu zostają na ich dyskach, ale bez
aktualizacji i bez możliwości ponownej instalacji. Nie dotyka też extras, archiwum źródłowego poza magazynem ani
harmonogramu sprawdzania.

**Wykonanie (2026-12-12):**

- Migracja 0010 dodaje `gog_products.download_choice`. `GogSync::auto_ingest(mode, downloaded, choice)`: wybór gry
  wygrywa z trybem.
- `GogSync::game_action(pid, akcja)` i trasa `POST /admin/gog/games/{product_id}/{action}`.
  - SPRAWDŹ BUILD kolejkuje `gog_check` bezpośrednio, nie przez `sync()`. Efekt ten sam, bez osobnego żądania.
  - `delete` przy trwającym (`running`) `gog_ingest` gry daje 409: pobieranie mogłoby zatwierdzić wersję już
    po usunięciu. Najpierw trzeba je anulować w „Zadaniach”.
- Nowe funkcje magazynu:
  - `ContentStore::retire_package`: `current` przechodzi w `retiring` z łaską 24 h, pakiet bez `current`.
    `revoke_now` się nie nadaje, bo przywraca poprzednią wersję.
  - `GogStore::set_choice`, `GogStore::forget_ingest`.
  - `JobStore::active(kind, target)`.
- Nowy stan gry `excluded` („usunięta z magazynu”).
- Panel:
  - przyciski według stanu;
  - USUŃ Z MAGAZYNU z potwierdzeniem (drugie naciśnięcie);
  - w czasie pobierania tylko SPRAWDŹ BUILD.
  - W tabeli „Gry GOG” przyciski są tylko w zaznaczonym wierszu (`DataTable.actionsOnCurrentRow`). Przy
    wszystkich wierszach zasłaniały kolumnę „Stan”.
- Testy:
  - `GogSync` (każda akcja, wybór gry, usunięcie: wersja wycofana z łaską, gra `excluded` i niepobierana przy
    trybie „wszystkie”, 409 przy trwającym pobieraniu);
  - HTTP (422/404/409/413/202/204);
  - QML (przyciski i potwierdzenie).
  - Testy migracji mają literał najnowszej wersji, podniesiony do 10.
- Znalezione na makiecie:
  - Ponowne pobranie usuniętej gry kończyło się błędem „wersja nie jest w stanie staging”. Ten sam build daje
    ten sam indeks, a `stage_version` zwraca istniejącą wersję `retiring`. Teraz `commit_version` przywraca
    wersję `retiring` do `current`, bo jej pliki są w magazynie do końca okresu łaski. Naprawia też powrót do
    poprzedniego buildu w okresie łaski. `revoked`/`retired` dalej dają `invalid`.
  - `DataTable`:
    - po odświeżeniu listy widok skakał na górę (nowy model zerował `ListView`); teraz wybrany wiersz zostaje
      w widoku;
    - przewijanie miało prędkość 400 px/s, więc skok o setki gier trwał ponad minutę; teraz trwa stałe 120 ms.
    - Dotyczy wszystkich tabel panelu.
- Próba na makiecie (Jill of the Jungle, tryb „nic”):
  - NAPRAW → `gog_ingest` zakończony, build `ingested`;
  - USUŃ (z potwierdzeniem) → wersja `retiring` z łaską 24 h, pakiet bez `current`, stan „usunięta z
    magazynu”;
  - POBIERZ → `gog_check`, potem `gog_ingest`, gra znów „pobrana” (11 MB).

### Plan: ustawienie „Pobieraj automatycznie” dla gier GOG (2026-12-12, zaakceptowany)

Decyzja użytkownika z 2026-12-11: po przejęciu archiwum administrator wybiera, co serwer pobiera sam. Dziś
`gog_check` kolejkuje `gog_ingest` dla każdej posiadanej gry z nowym buildem (także nigdy niepobranej) albo ze
zmienioną listą extras.

- **Ustawienie** `gog.auto_download` w `kSettings`: 0 = nic, 1 = tylko aktualizacje pobranych, 2 = wszystkie
  posiadane (domyślnie 2). Na makiecie użytkownik ustawi 1.
  - Opis w `openapi.yaml` (`Settings` i `SettingsPatch`).
- **Jedna reguła** `GogSync::auto_ingest(mode, downloaded)`: wszystkie → tak; tylko aktualizacje → tylko gra już
  pobrana (`current_build_id` ustawiony); nic → nie. Konsumenci:
  - `gog_check` przy nowym buildzie i przy zmianie extras;
  - nowe `GogSync::apply_auto_download()`, wołane po udanej zmianie tego ustawienia (`PATCH /admin/settings`).
    Kolejkuje gry, które czekają z nowym buildem (`state = 'new'`) i według nowej reguły powinny się pobrać.
    Dzięki temu zmiana z „nic” na „wszystkie” działa od razu, a nie dopiero przy następnym sprawdzeniu (do 7
    dni). Jednorazowo, bez pętli ponowień.
- **Bez zmian:** ponowne pobranie po uszkodzeniu z `gog_verify` (naprawa pobranej gry, nie nowe pobieranie).
  Zmiana na węższy tryb nie anuluje pobierań już w kolejce: administrator może je anulować w „Zadaniach”.
- **Panel, karta GOG:**
  - wiersz „Pobieranie automatyczne” z wartością słowami;
  - przycisk „POBIERAJ: WSZYSTKIE / TYLKO AKTUALIZACJE / NIC”, który przełącza po kolei (mysz i pad);
  - wynik w notce karty;
  - w sekcji „Ustawienia” klucz zostaje z zakresem 0–2, jak inne.
- **Testy:**
  - `gog_check` w trzech trybach (gra pobrana / niepobrana);
  - `apply_auto_download` kolejkuje tylko dozwolone gry;
  - QML: tekst wiersza i przycisk przełączający.
- **Próba:** na makiecie ustawienie 1 i sprawdzenie, że niepobrane gry nie trafiają do kolejki.

Czego NIE dotyka: akcji „pobierz tę grę” na pojedynczej grze (osobna decyzja). Przy trybie „nic” albo „tylko
aktualizacje” nowej gry nie da się więc na razie pobrać z panelu, trzeba przełączyć na „wszystkie”. Nie dotyka
też harmonogramu sprawdzania buildów ani klienta.

**Wykonanie (2026-12-12):**

- **Serwer:**
  - `gog.auto_download` (0–2, domyślnie 2) w `kSettings` i w `openapi.yaml`;
  - `GogStore::waiting_new()`;
  - `GogSync::auto_ingest` i `apply_auto_download()`;
  - `gog_check` z regułą;
  - `PATCH /admin/settings` woła `apply_auto_download()`, gdy zmienia się ten klucz.
- **Panel:**
  - wiersz „Pobieranie automatyczne” i przycisk „POBIERAJ: …” (indeks 5; „ODŁĄCZ” przesunięty na 6);
  - `AdminState::setAutoDownload` i `autoDownloadText`;
  - mapa `gog` niesie `autoDownload`.
- **Testy:**
  - „GogSync: gog.auto_download - nowy build pobierany wedlug trybu” (reguła, trzy tryby, `apply`, brak
    magazynu);
  - QML: wiersz, etykieta przycisku i przełączenie na „nic”.
- **Lokalnie:** debug 632/632, ASan 629/629, clang-tidy plików serwera czysty, linty OK.
- **Makieta:** tryb 1, potem przełączony przyciskiem na 0; karta pokazuje wartość od razu. Sprawdzono 65 gier,
  62 czekają z nowym buildem, nie przybyło żadne `gog_ingest`. Makieta zostaje w trybie 0.

### Plan: niestabilne testy na CI — krok 3, zapisy do bazy w zadaniach z normalnym priorytetem (2026-12-12, zaakceptowany)

Po kroku 2 CI przechodziło w 3 z 4 przebiegów (wcześniej 1 z 4). W nieudanym przebiegu znów pojawiło się
`put_chunk: database is locked`. Zostało to, czego krok 2 świadomie nie dotknął: obsługa zadania (np. gc z
harmonogramu) cała działała w trybie tła, także wtedy, gdy trzymała bazę. Decyzja użytkownika: naprawa w tym
samym PR, scalenie po 4 zielonych przebiegach.

Reguła: wątek zadań działa z priorytetem tła tylko wtedy, gdy nie trzyma bazy. Wolną pracę (sieć, pliki,
liczenie skrótów) zadania już wykonują w `DbLock::unlocked`, więc tam jest właściwe miejsce:
- `DbLock::BackgroundJob` (zakres) oznacza wątek jako wątek zadania. `InBackground` w `server.cpp` używa go
  zamiast samemu włączać tryb tła.
- `DbLock::unlocked` w oznaczonym wątku włącza tryb tła na czas `f`, a przed ponownym wzięciem blokady go
  wyłącza. W innych wątkach (żądania HTTP, panel) nic się nie zmienia.
- `DbLock::in_background()`: do testu.
- Konsumenci `unlocked` w zadaniach: ingest GOG (pobieranie, zapis chunków), weryfikacja (lista i skróty
  plików), przejęcie (przegląd katalogu). Wszyscy dostają tę samą regułę. Praca na plikach pod blokadą (gc
  usuwa pliki w paczkach) idzie teraz z normalnym priorytetem. To świadomy koszt: paczki są małe, a krótka
  blokada jest ważniejsza.
- Test: w zakresie `BackgroundJob` wewnątrz `unlocked` jest tryb tła, a pod blokadą i po wyjściu go nie ma.
  Bez `BackgroundJob` `unlocked` trybu tła nie włącza.

Czego NIE dotyka: wątków roboczych ingestu (pasy pobierania mają własne wątki, jak dziś), `busy_timeout`,
testów, kodu klienta.

**Wykonanie (2026-12-12):** `DbLock::BackgroundJob` i `DbLock::in_background()` (`db_lock.hpp/.cpp`). Tryb
tła ustawia prywatny zakres `Background` w `unlocked`; zakres kończy się przed ponownym wzięciem blokady, także
przy wyjątku. `InBackground` w `server.cpp` tylko oznacza wątek. Test „DbLock: watek zadania ma priorytet tla
tylko bez blokady bazy”. Lokalnie: debug 631/631, ASan 628/628, clang-tidy, linty OK.

### Plan: niestabilne testy na CI — krok 2, naprawa u źródła (2026-12-12, zaakceptowany)

Cztery przebiegi CI z krokiem 1: 1 zielony, 3 czerwone, dwie różne przyczyny.

1. **`put_chunk: database is locked`** (fikstura `publish`; testy trwały 10–27 s zamiast 5–8 s). Baza jest w
   trybie WAL, a `busy_timeout` wynosi 5 s, więc inny zapisujący trzymał blokadę ponad 5 s. Przyczyna to
   odwrócenie priorytetów. Wątek zadań serwera (`run_jobs`) cały działa w `THREAD_MODE_BACKGROUND_BEGIN`
   (najniższy priorytet I/O, ADR 0016), a co sekundę, także bez żadnej pracy, bierze blokadę zapisu: `BEGIN
   IMMEDIATE` w `Scheduler::tick` (dwa `enqueue`), w ticku GOG i w `claim_due`. Na obciążonym dysku I/O tego wątku
   czeka wiele sekund, a w tym czasie wszyscy pozostali (żądania klientów, panel, fikstura) stoją na blokadzie.
   Na komputerze użytkownika to samo spowolni klientów podczas pracy dysku.
   Poprawka: tryb tła tylko na czas obsługi zadania. Pomocnik w `server.cpp` owija każdą z 6 rejestracji
   `executor.on`. Harmonogram, pobranie zadania i zapis wyniku działają z normalnym priorytetem.
   - `JobStore::enqueue`: najpierw sprawdzenie bez blokady zapisu, a gdy zadanie już jest, koniec bez
     `BEGIN IMMEDIATE`. Gdy go nie ma, sprawdzenie i wstawienie pod blokadą jak dziś. Z tego korzystają
     harmonogram, `start_job`, synchronizacja i weryfikacja GOG; dla wszystkich wynik bez zmian.
   - Test: `enqueue` istniejącego zadania nie blokuje bazy (drugie połączenie trzyma `BEGIN IMMEDIATE`, a
     `enqueue` i tak zwraca id).
2. **Pauza gc daje „Conflict”** (`test_admin_client.cpp:75`, `test_admin_events.cpp:147`). To regresja z PR #56.
   `start_job` przesuwa zaplanowane gc na teraz, wykonawca je kończy (pusty magazyn), zanim test zdąży
   wstrzymać, a pauza zakończonego zadania słusznie daje 409. Poprawka w testach: pauza daje „wstrzymane” albo
   409, a przy 409 zadanie musi być już zakończone (`completed`). Test zdarzeń sprawdza ramkę „paused” tylko
   wtedy, gdy pauza się udała.

Sprawdzenie: 4 przebiegi CI na gałęzi, wszystkie zielone (dziś 1 na 4).

Czego NIE dotyka: priorytetu I/O wewnątrz samej obsługi zadań. Transakcje zapisu w zadaniach (np. ingest, gc)
nadal działają w trybie tła i mogą tak samo przytrzymać blokadę. Zostaje na później, jeśli CI albo próba to
pokażą. Nie zmieniam `busy_timeout`, liczby ponowień, limitów czasu testów ani zachowania `start_job`.

**Wykonanie (2026-12-12):**

- `server.cpp`: obiekt `InBackground` owija 6 obsług zadań (gc, odświeżenie i sprawdzenie biblioteki GOG,
  ingest, przejęcie, weryfikacja). Tryb tła włącza się na wejściu do obsługi i wyłącza na wyjściu, także przy
  wyjątku. Pętla `run_jobs` nie ustawia już trybu tła dla całego wątku.
- `JobStore::enqueue`: zwykły odczyt; gdy zadanie istnieje, kończy bez `BEGIN IMMEDIATE`. Gdy go nie ma,
  `BEGIN IMMEDIATE`, ponowne sprawdzenie i wstawienie.
- Nowy test „enqueue istniejacego zadania nie czeka na blokade zapisu”: drugie połączenie trzyma transakcję
  zapisu, a `enqueue` zwraca id w mniej niż 2 s.
- Testy pauzy (`test_admin_client.cpp`, `test_admin_events.cpp`) przyjmują 409 tylko wtedy, gdy zadanie jest
  już `completed`.
- Lokalnie: debug 630/630, ASan 627/627, clang-tidy plików serwera czysty, linty OK.

### Plan: niestabilne testy klienta na CI — najpierw przyczyna (2026-12-11, zaakceptowany)

Testy `es_cli_app` (pobieranie, aktualizacja, instalacja) padają losowo w ok. połowie przebiegów CI na `main`,
za każdym razem inny test; lokalnie 6×25 powtórzeń testów klienta i 3× cały szybki zestaw (`-j 4`) bez błędu.
Asercje pokazują tylko „false”, więc przyczyny nie widać. Krok 1 (ten PR): `REQUIRE_OK` w fiksturze klienta
wypisuje treść błędu (18 miejsc: install/update/uninstall/verify), fikstura `publish` — przy każdym zapisie;
kilka przebiegów CI na gałęzi, żeby złapać błąd z treścią. Krok 2: naprawa u źródła (test albo klient) według
tego, co pokaże log — osobny plan.

Czego NIE dotyka: kodu klienta i serwera, limitów czasu, liczby ponowień.

### Plan: cztery usterki panelu z próby na makiecie (2026-12-11, zaakceptowany)

Usterki zauważone w próbie przejęcia na makiecie (decyzja użytkownika: naprawić razem). Przyczyna każdej i
wszyscy jej konsumenci:

1. **SPRAWDŹ MAGAZYN nic nie robi, gdy przegląd jest zaplanowany na później.** `AdminService::start_job` przez
   `JobStore::enqueue` zwraca istniejące zadanie (np. dobowe `gog_verify` na jutro) bez zmiany terminu. Poprawka:
   ręczne zlecenie z panelu przesuwa istniejące zadanie `queued`/`retry_wait` na teraz (nowe
   `JobStore::run_now(id, now)`; harmonogramy i inne wywołania `enqueue` bez zmian). Panel mówi wynik
   („Sprawdzanie magazynu GOG w kolejce”). Konsumenci `start_job`: przycisk SPRAWDŹ MAGAZYN, URUCHOM GC, CLI — dla
   wszystkich ta sama reguła.
   - Karta GOG: „sprawdzanie trwa” tylko przy `running` (dziś też przy zaplanowanym `queued`).
   - Pasek pracy: zadanie `queued` z terminem później niż za minutę → „zaplanowane na <dzień godz.>” zamiast
     „w kolejce” (dotyczy każdego rodzaju zadania, np. sprzątania magazynu).
2. **Panel po restarcie serwera zostaje „brak połączenia”.** Wątek roboczy łączy się ponownie tylko, gdy nie ma
   klienta; po zerwanym potoku klient zostaje. Poprawka: odpowiedź bez połączenia (`status == 0`) usuwa klienta,
   więc następne odświeżenie (co 2 s) albo akcja łączy się od nowa — panel wraca sam.
3. **Komunikaty błędów Windows z rozjechanymi polskimi znakami.** `error_code::message()` (std i Boost, kategoria
   systemowa) zwraca na Windows tekst w stronie kodowej systemu, a dalej traktujemy go jako UTF-8. Poprawka u
   źródła: `es::common::error_text(ec)` — dla kategorii systemowej `FormatMessageW` → UTF-8, inaczej
   `message()`. Podmiana we wszystkich 31 miejscach (`admin_ipc`, `net`, `http`, `main`, `db`, `gog_adopt`, klient).
4. **Pole ścieżki w „Biblioteka” nie czyści się po DODAJ.** Czyszczone, gdy lista korzeni urośnie po wysłaniu
   (błąd serwera → ścieżka zostaje do poprawy).

Przy okazji: fikstura testów klienta (`package_fixture.hpp`) wypisuje błąd `put_chunk` — test dwa razy padł na CI
bez treści błędu (podejrzenie: SQLITE_BUSY przy działającym serwerze w tym samym procesie); naprawa po poznaniu
przyczyny.

Testy: `run_now` (queued przesunięte, running/completed bez zmian); `start_job` z zaplanowanym zadaniem → termin
teraz; `error_text` (kod 109 i 2 → poprawny UTF-8, bez końcowej kropki i nowej linii; kategoria ogólna bez zmian);
panel: `ensure_connected` po zerwanym potoku (test AdminClient z serwerem zatrzymanym i wznowionym), tekst
zaplanowanego zadania, karta bez „trwa” przy `queued`; QML — pole czyszczone po dodaniu, zostaje po błędzie. Próba
na makiecie: restart serwera przy otwartym panelu, SPRAWDŹ MAGAZYN.

Czego NIE dotyka: harmonogramów zadań, ustawienia auto-pobierania (osobny krok), treści komunikatów serwera.

**Wykonanie (2026-12-11):** `JobStore::run_now` + `AdminService::start_job` (istniejące zadanie zaplanowane na
później rusza od razu); karta GOG „sprawdzanie trwa” tylko przy `running`; pasek pracy „zaplanowane na <d MMMM,
HH:mm>”; panel po zerwanym potoku usuwa klienta i łączy się przy następnym odświeżeniu; `es::common::error_text` /
`system_error_text` (FormatMessageW → UTF-8) w 31 miejscach, `es_db` linkuje `es::common`; pole ścieżki czyszczone
po wzroście listy korzeni; fikstura klienta wypisuje błąd `put_chunk`. Testy: debug 629/629 (z QML), ASan 626/626,
clang-tidy, lintery. Próba na makiecie: restart serwera przy otwartym panelu → panel sam wrócił z nowymi danymi;
SPRAWDŹ MAGAZYN przy przeglądzie zaplanowanym na jutro → przegląd ruszył od razu, postęp w pasku.

### Plan: poprawka — adres meta buildu z hosta gog-cdn-fastly odrzucany (2026-12-11, zaakceptowany)

Znalezione w próbie na makiecie: po przejęciu `gog_ingest` każdej gry kończy się „niepoprawny adres meta buildu”.
Prawdziwa lista buildów GOG podaje dziś `link` na `https://gog-cdn-fastly.gog.com/content-system/v2/meta/...`, a
`gog_ingest` przyjmował tylko `https://cdn.gog.com/content-system/v2/meta/...` (atrapa w testach używała tego
drugiego). Meta jest pobierana prosto z `link`, a oba hosty są na liście dozwolonych klienta CDN — odrzucenie
dotyczy więc tylko tej jednej kontroli, ale blokuje pobranie **każdej** gry v2, nie tylko przejętej.

- `gog_ingest`: `link` musi być jednym z dwóch prefiksów (`cdn.gog.com`, `gog-cdn-fastly.gog.com`) + ścieżka meta;
  inne hosty i ścieżki dalej odrzucane.
- Konsumenci tej wartości: tylko ta kontrola i `get(build->link)` (lista dozwolonych hostów bez zmian); `gog_sync`
  zapisuje `link` bez kontroli adresu — bez zmian.
- Testy: pełne pobranie z `link` na hoście fastly; obcy host i zła ścieżka dalej odrzucane. Potem próba na
  makiecie dokończona (gry pobrane z magazynu).

Czego NIE dotyka: listy dozwolonych hostów, v1, przejęcia.

**Wykonanie (2026-12-11):** kontrola w `gog_ingest` przyjmuje oba prefiksy; test „meta buildu z hosta
gog-cdn-fastly” (pełne pobranie; obcy host i ścieżka v1 odrzucone). Po poprawce 3 gry z makiety pobrane.

### Plan: makieta komputera docelowego i próba przejęcia na kopii części prawdziwego archiwum (2026-12-11, zaakceptowany)

Kontekst: na komputerze docelowym działa stara wersja EmuStart i ma działać do końca prac; przejście na nową
wersję jednym ruchem na końcu (decyzja użytkownika 2026-12-11). Prawdziwe przejęcie przeniosłoby `_depots`, a
GogGui by go potem nie otworzył, więc przejęcie na komputerze docelowym należy do tego końcowego przejścia. Teraz
— próba wymagana planem etapu („przejęcie kopii prawdziwego archiwum”) na kopii kilku gier, tutaj.

- Nowy program `es-gog-archive-copy <źródło _depots> <cel _depots> (--smallest N [--max-gb G] | <pid>...)`: kopiuje
  `archive.json`, rekordy wybranych produktów (`products/<pid>/*`), ich manifesty i chunki. `--smallest N` wybiera N
  produktów o najmniejszej sumie chunków. Źródło tylko czytane (jak w pomiarze); cel nie może istnieć ani leżeć w
  źródle. Postęp z ETA. Kod w `es_srv_gog_adopt`, usuwany razem z biblioteką przejęcia.
- **Makieta komputera docelowego** (propozycja użytkownika): lokalny folder z tym samym układem co tam — katalog ROM-ów
  z `GOG\_depots` (kopia kilku gier) i katalog programu EmuStart (nowy serwer, `es-server.json`, dane) na tym samym
  dysku. Ścieżki różnią się tylko korzeniem; serwer bierze je z konfiguracji. Makietę można skasować i odtworzyć
  w kilka minut (przejęcie jest jednokierunkowe), a później posłuży do próby przejścia „jednym ruchem” (Etap 8).
  Miejsce lokalne jest małe, więc kopia = kilka najmniejszych gier (limit `--max-gb`, domyślnie 2 GB).
- Próba (bez zmian w serwerze): serwer z katalogu programu w makiecie, połączone konto GOG → w panelu korzeń `gog` =
  `_depots` makiety → PRZEJMIJ → fazy do `done` → gry pobrane z magazynu (bez ponownego pobierania obecnych
  chunków), w „Gry GOG” jako pobrane, w bibliotece z grafikami → SPRAWDŹ MAGAZYN bez złych chunków. Robię ją sam
  ze zrzutami panelu; wynik w CHANGELOG (bez ścieżek domowych).
- Ograniczenia makiety: nie ma w niej starego EmuStart (nie sprawdza konfliktu portów ani działającego GogGui),
  inny dysk i mniej gier niż w rzeczywistości.

Testy: kopia mini-archiwum (wybrane pid, `--smallest`, wspólny chunk kopiowany raz, odmowa: cel istnieje, cel w
źródle, nieznany pid); skopiowane archiwum otwiera się czytnikiem i daje ten sam wynik pomiaru dla tych gier.

Czego NIE dotyka: komputera docelowego i działającej tam starej wersji, kodu przejęcia i serwera, paczki
instalacyjnej (Etap 8 / przejście).

**Wykonanie (2026-12-11):** `archive_copy` + `es-gog-archive-copy` (kopiuje rekordy, dzienniki, manifesty i
chunki; wspólny manifest i chunk raz; ścieżki `lexically_*`, bo `weakly_canonical` zawodzi na ramdysku), testy
w `test_archive_stats.cpp`. Testy: debug 627/627, ASan 624/624, clang-tidy, lintery.

**Wynik próby na makiecie** (3 najmniejsze gry, 307 chunków, 15 MB; źródło tylko czytane; komputer docelowy
nietknięty): korzeń `gog` dodany, PRZEJMIJ → POTWIERDŹ → fazy do `done` w kilka sekund, `_depots` przeniesione do
magazynu makiety. Pobranie gier **padło** na „niepoprawny adres meta buildu” — błąd naprawiony w poprawce wyżej.
Po poprawce: 3 gry w bibliotece z okładką, tłem, logo i ikoną, buildy jak w archiwum, w magazynie nadal 307
chunków (nic nie pobrane ponownie), panel „954 posiadane / 3 pobrane”.

Zauważone, **nie naprawione w tym PR** (do decyzji):
- po przejęciu serwer sam sprawdza wszystkie posiadane gry (sloty dobowe) i pobiera każdą z nowym buildem — także
  te spoza archiwum (na makiecie od razu DREDGE); na makiecie trzeba wyłączać serwer po próbie;
- SPRAWDŹ MAGAZYN, gdy przegląd jest już zaplanowany (np. na jutro), nic nie robi i nic nie mówi, a karta pokazuje
  „sprawdzanie trwa”;
- panel po restarcie serwera zostaje „brak połączenia”, także po kliknięciu (pomaga dopiero ponowne otwarcie);
- komunikat błędu Windows w panelu z rozjechanymi polskimi znakami („Potok zosta? zako?czony”);
- pole ścieżki w „Biblioteka” nie czyści się po DODAJ.

### Plan: pomiar sierot starszych buildów w archiwum GogGui samym odczytem (2026-12-11, zaakceptowany)

Cel: dane do decyzji o sierotach starszych buildów (5b-4b zostawiło je „tylko liczone”) **przed** przejęciem.
Archiwum GogGui ma lokalnie rekordy buildów i ich manifesty, więc liczbę i rozmiar sierot da się policzyć bez
przenoszenia czegokolwiek i bez sieci.

- Nowy program konsolowy `es-gog-archive-stats <katalog _depots>` w `server/gog_adopt` (usuwany razem z biblioteką
  przejęcia, ARCHITECTURE §9). Używa istniejącego `GogGuiArchive` (tylko odczyt, pliki otwierane bez blokowania
  zapisu innym). Niczego nie zapisuje.
- Dla każdego produktu za „bieżący” uznaje najnowszy kompletny build z archiwum (największy numer). Chunki z
  manifestów bieżących buildów = żywe. Wynik (liczba plików i GB):
  - chunki razem w `chunks/`;
  - żywe;
  - **tylko w starszych buildach** (sieroty po przejęciu, o które chodzi w decyzji);
  - niczyje (plik bez odwołania w żadnym rekordzie);
  - brakujące chunki bieżących buildów;
  - liczba produktów, buildów (kompletne / niekompletne), odrzuconych rekordów, starsze buildy na produkt.
- Postęp na bieżąco: faza (rekordy, manifesty, lista chunków), N z M, ETA. Ctrl+C przerywa bez skutków.
- Przybliżenie: serwer po przejęciu pobiera build, który GOG podaje **dziś**. Jeśli jest nowszy niż w archiwum,
  sierot będzie więcej. Program to mówi w wyniku.

Uruchomienie na prawdziwym archiwum: z tego komputera po udziale sieciowym, tylko odczyt, jako śledzone zadanie
w tle. Wynik (same liczby, bez nazw gier) pokazuję przed decyzją o sierotach.

Testy: mini-archiwum z dwoma buildami jednej gry (wspólny chunk, chunk tylko w starym, chunk niczyj, brakujący
chunk nowego) → dokładne liczby i bajty; build niekompletny nie jest bieżący; pusty `chunks/`.

Czego NIE dotyka: przejęcia, serwera, bazy, panelu, usuwania czegokolwiek. Decyzja o sierotach to osobny krok
po pomiarze.

**Wykonanie (2026-12-11):** `archive_stats` w `es_srv_gog_adopt` (listowanie `chunks/` przez FindFirstFileExW,
jak `gog_verify`) i program `es-gog-archive-stats` (tylko Windows). Testy: debug 625/625, ASan 622/622,
clang-tidy, lintery. **Wynik na prawdziwym archiwum** (tylko odczyt, 16,5 min przez udział sieciowy): 570
produktów, każdy z jednym kompletnym buildem; 5059 manifestów bez błędów; 2 285 097 chunków (3733,0 GB), z tego
żywe 2 284 484 (3732,7 GB), **tylko w starszych buildach 0**, niczyje 613 (0,4 GB), brakujących 0. GogGui nie
trzyma starszych buildów, więc po przejęciu sierot starszych buildów nie będzie; zostaje 613 niczyich plików.

**Decyzja użytkownika (2026-12-11):** temat sierot zamknięty. Sieroty dalej tylko liczone i pokazywane, mikrochunki
SFC usuwane jak w 5b-4b; bez osobnej funkcji usuwania (0,4 GB). Następny krok: przejęcie archiwum na komputerze
serwera.

### Plan: lista gier GOG w panelu (2026-12-11, zaakceptowany)

Źródło: decyzja użytkownika 2026-12-10 („lista gier GOG w panelu: tytuł, id GOG, build, rozmiar, stan — osobnym
krokiem”, po 5b-6). Dziś panel pokazuje tylko liczby („954 posiadane / 0 pobrane”); nie da się zobaczyć, które
gry są pobrane, które czekają, a które mają błąd.

Zmiany:
- **Nowa sekcja panelu „Gry GOG”** (w menu pod „GOG”), tabela jak w innych sekcjach: Tytuł, Id GOG, Build, Rozmiar,
  Stan. Tylko posiadane gry (bez DLC — są częścią gry), alfabetycznie. Licznik w nagłówku = liczba gier.
- **Stan gry** (po polsku w panelu): „pobrana”, „pobieranie” (trwa `gog_ingest` tej gry), „w kolejce do pobrania”,
  „nowy build do pobrania”, „błąd: <ostatni błąd GOG>”, „nie pobrana”.
- **Rozmiar:** suma manifestów bieżącej wersji gry w magazynie (bez extras); „—” dla gry niepobranej.
- **Sama się odświeża** (wymaganie 2026-12-10): przy zmianie zadań GOG lista odświeża się po cichu, jak sekcje GOG i
  Biblioteka (najwyżej co 2 s, zawsze po końcu zadania).
- **Kontrakt:** `GET /admin/gog/games` (admin-local.yaml) → `{items: [{product_id, title, build_id, size, state,
  error}]}`, nowe wyliczenie `GogGameState` (`ingested`, `ingesting`, `queued`, `update_available`, `failed`,
  `not_ingested`). Jedno zapytanie SQL w `GogStore`, bez stronicowania (≤ 1000 gier — ten sam limit co
  `POST /admin/gog/sync`).

Czego NIE dotyka: akcji na pojedynczej grze (pobierz teraz, sprawdź jedną grę — osobna decyzja), grafik w panelu,
klienta, serwera poza nowym odczytem.

Testy: `GogStore` — stany (pobrana z rozmiarem, w kolejce, pobieranie, nowy build, błąd, nie pobrana), DLC i
nieposiadane pominięte, kolejność; DTO; trasa HTTP; QML — sekcja, kolumny i teksty stanów.

**Wykonanie (2026-12-11):** `GogGameState`, `GogGame`/`GogGameList`, `GET /admin/gog/games`; `GogStore::games` (jedno
zapytanie: rozmiar z manifestów bieżącej wersji `gog:<id>`, stan z zadań `gog_ingest`, `last_error` i
`gog_builds_seen.state = new`); `AdminService::gog_games` (tytuł i błąd ≤ 256 znaków); panel: sekcja „Gry GOG”,
`gogGameText`, `sizeText`, odświeżanie przy zadaniach GOG. Testy: debug 622/622 + QML 25/25, ASan 620/620,
clang-tidy, lintery.

### Plan: przyciski GOG zawsze mówią, co się stało (2026-12-11, zaakceptowany)

Źródło: próba na żywo 5b-6 — po SPRAWDŹ BUILDY „nie zauważyłem żadnej reakcji”; wymaganie użytkownika
2026-12-10: każda akcja ma wyraźny komunikat. Przyczyna: serwer bez połączonego konta GOG odpowiada 409
`gog_auth_required` bez opisu, a panel pokazuje tylko „serwer odpowiedział 409” małym drukiem na dolnym pasku;
przy koncie bez gier serwer tworzy 0 zadań i panel milczy.

Zmiany (tylko panel):
- SYNCHRONIZUJ LISTĘ i SPRAWDŹ BUILDY: odpowiedź 409 `gog_auth_required` → „Najpierw zaloguj konto GOG (ZALOGUJ)”.
- SPRAWDŹ BUILDY: 0 zadań → „Brak gier GOG do sprawdzenia — najpierw SYNCHRONIZUJ LISTĘ”; N zadań →
  „Sprawdzam N gier GOG” (postęp pokazuje pasek pracy).
- Komunikat pojawia się na karcie GOG (wiersz pod przyciskami), nie tylko na dolnym pasku.

Czego NIE dotyka: serwera i kontraktu, innych sekcji panelu, zachowania przycisków.

Testy: QML — komunikat po błędzie 409, po 0 i po N zadaniach.

**Wykonanie (2026-12-11):** `AdminState::gogSyncText` (komunikat z wyniku), `AdminWorker::sync_gog` (zawsze ustawia
komunikat i odświeża GOG i zadania), wiersz `gogNote` pod przyciskami karty GOG. Dodatkowo test `[.live]`
(publiczne `v2/games`, prawdziwe pobranie z `images.gog-statics.com` i `es-imgdec`): 4 grafiki pobrane i zapisane.
Testy: debug 622/622, QML 24/24, lint QML.

### Plan: Etap 5b-6 — grafiki i dane gier GOG pobierane przez serwer (2026-12-11, zaakceptowany)

Źródło: ADR 0020 (priorytet grafik `manual > gog/steam > launchbox`, dekodowanie w `es-imgdec`); decyzje użytkownika
2026-12-10: serwer zna pliki metadanych GogGui i umie je sam pobrać i wykorzystać dla nowych gier i przy
aktualizacji starych („chodzi o ogólne co te pliki robią, a nie że są w konkretnym katalogu”), grafiki GOG są
pierwszymi grafikami gry, metadane w bazie/magazynie serwera. Odczyt folderów GogGui (tylko odczyt): `product_*.json`
= `api.gog.com/products/<id>`, grafiki `boxart`/`background`/`logo`/`titlelogo`/`icon`/`iconsquare` = obrazy z
`images.gog-statics.com`. Publiczny `api.gog.com/v2/games/<id>` (już używany dla opisów) zawiera w jednej odpowiedzi
adresy tych grafik oraz producenta, wydawcę, tagi i datę wydania. Dziś gra GOG ma tylko tytuł i opisy; serwer nie
pobiera żadnych grafik (`media_fetch` istnieje tylko w specyfikacji).

Zmiany:
- **`GogApi::game_v2`:** jedna odpowiedź `v2/games/<id>` → adresy grafik (`boxArtImage` → okładka `cover`,
  `backgroundImage` → `background`, `logo` → `logo`, `iconSquare` → `icon`), `developers[0]`, `publisher`, tagi
  (gatunki), `globalReleaseDate`. Adres grafiki przyjmowany tylko z hosta `images.gog-statics.com`, HTTPS, bez
  zapytania.
- **Pobieranie grafik:** osobny klient HTTPS z listą jednego hosta (`images.gog-statics.com`), limit 16 MiB na plik,
  4 żądania/s. Bajty idą wyłącznie przez `es-imgdec` (ponowne kodowanie do WebP i wariantów) → `MediaStore`;
  powiązanie `game_media` ze źródłem `gog`. Grafika GOG staje się domyślna, chyba że gra ma domyślną grafikę
  `manual` tego rodzaju. Domyślna okładka trafia do `games.cover_sha256` z nowym `rev` (klienci dostają ją
  synchronizacją biblioteki).
- **Bez ponownych pobrań:** nazwy plików GOG to skróty treści, więc ten sam adres = ta sama grafika. Migracja 0009:
  `gog_media(product_id, kind, url, media_id)`; adres bez zmian → bez pobierania. Zmieniony adres → nowa grafika,
  stara zostaje w magazynie (sprzątanie grafik poza zakresem).
- **Dane gry:** producent, wydawca, gatunki (tagi), data wydania → `game_meta`; rok → `games.year`. Wartości
  wpisane ręcznie przez administratora (jeśli kiedyś będą) nie są nadpisywane — dziś nie ma takiej ścieżki.
- **Kiedy:** razem z opisami w `GogLibrary::refresh` — po pobraniu gry (`gog_ingest`) i w `gog_check`, gdy dane
  są starsze niż 7 dni **albo gra nie ma jeszcze grafik GOG** (dzięki temu stare gry dostają grafiki przy
  najbliższym sprawdzeniu, bez osobnego zadania). Błąd jednej grafiki nie przerywa reszty; pasek pracy pokazuje
  fazę `media` w `gog_ingest`.
- **Wpis rewizji w ADR 0020** (źródło grafik GOG = `v2/games`, zapis adresów) i `server-schema.md`.

Czego NIE dotyka: zrzutów ekranu i filmów GOG (32+ na grę — osobna decyzja), `game-details.json` (zawiera klucze CD;
jego dane pokrywają extras i pliki, które serwer już pobiera), odczytu grafik z folderów GogGui na dysku (użytkownik:
ważne, że serwer umie je pobrać, nie z którego katalogu; i tak przechodzą przez `es-imgdec`), LaunchBox
(`launchbox_sync`, `media_fetch`), wyboru grafik przez użytkownika (`user_media_choice`), sprzątania grafik, listy
gier GOG w panelu (następny krok), klienta.

Testy: parsowanie `v2/games` (pełna odpowiedź, brak pól, obcy host i `http:` odrzucone); pobranie grafik do
`MediaStore` z atrapą dekodera (okładka domyślna, `games.cover_sha256` i nowy `rev`); ten sam adres drugi raz →
bez pobierania; grafika `manual` zostaje domyślna; błąd jednej grafiki → pozostałe zapisane; `game_meta` i rok;
gra bez grafik GOG odświeżana w `gog_check` mimo świeżego opisu; migracja 0009.

**Wykonanie (2026-12-11):** `GogApi::game_v2` i `gog_image_url`; `GogLibrary::refresh` → `refresh_game` (dane gry
do `game_meta` i `games.year`, grafiki przez `GogMedia{store, fetch, decode}`, okładka do `games.cover_sha256` z nowym
`rev`); `refresh_if_stale` odświeża też grę bez grafik GOG; migracja 0009 `gog_media`; `MediaStore::default_source`;
faza `media` w `gog_ingest`; serwer: klient `images.gog-statics.com` (4 żądania/s, 16 MiB) i `es-imgdec.exe` obok
`es-server.exe` (kopiowany przy budowaniu; brak → komunikat, grafiki nie są pobierane). Sprawdzony publiczny
`v2/games` (pola `_links` i `_embedded`). Testy: debug 622/622, ASan 619/619, clang-tidy plików źródłowych, lintery.

### Plan: Etap 5b-5 — extras GOG w osobnym folderze wybranym przez administratora (2026-12-10, zaakceptowany)

Źródło: ADR 0016 krok 6; odpowiedzi użytkownika 2026-12-10: miejsce extras ustawia administrator, ręcznie wybierając
folder na serwerze; w magazynie depotów nie ma folderów gier (chunki wspólne, nazwane MD5), więc extras nie mogą
leżeć „obok gier” — są w osobnym miejscu, w podfolderach czytelnych dla człowieka; extras zawsze pobierane od nowa;
krok klienta (języki i extras przy instalacji, extras z menu gry) po całym etapie 5b. Dziś (5a-8) serwer zapisuje
extras do `<gog_root>/extras/<id gry>/<plik>` — nieczytelne i w magazynie depotów.

Zmiany:
- **Ustawienie „Extras” w sekcji GOG panelu:** WYBIERZ… (FolderDialog jak w BIBLIOTECE; kontrola `check_root_dir`:
  dysk stały, poza katalogiem danych serwera i poza magazynem GOG). Układ: `<folder>/<slug>/<plik>`. Do czasu wyboru
  extras nie są pobierane (gry pobierają się normalnie), a sekcja GOG pokazuje „Extras: wybierz folder”. Kontrakt:
  `GET/PUT /admin/gog/extras-folder` (`path` albo null), wpis w dzienniku audytu.
- **Slug** z odpowiedzi `products/<id>` (kolumna `gog_products.slug`, migracja 0008); brak albo niebezpieczna nazwa
  (reguła jak `_SAFE_SLUG` GogGui) → identyfikator gry.
- **Zawsze pobierane od nowa:** plik o tej samej nazwie jest zastępowany świeżo pobranym (`.part`, potem podmiana).
  Inne pliki w folderze nie są zmieniane ani usuwane.
- Każdy plik pamięta swój folder (`root_file`), więc po zmianie folderu wcześniej pobrane extras działają dalej;
  nowe trafiają do nowego folderu (bez przenoszenia).
- Stare miejsce `<gog_root>/extras` usunięte z kodu (bez kompatybilności wstecznej; nie ma jeszcze wdrożenia).
- ADR 0016: wpis rewizji.

Testy: ustawienie (kontrola ścieżki, 422 dla katalogu danych i magazynu GOG, audyt); slug z API i fallback; extras do
`<folder>/<slug>/`; brak folderu → faza extras pominięta, zadanie kończy się; plik o tej nazwie zastąpiony pobranym;
obce pliki nietknięte; plik pobrany przed zmianą folderu nadal serwowany; panel (QML): wybór folderu.

Czego NIE dotyka: metadanych i grafik GOG (5b-6), kroku klienta (po etapie 5b), weryfikacji i GC extras,
klasyfikacji extras, korzeni biblioteki, pobierania depotów.

**Wykonanie (2026-12-10):** migracja 0008 (`gog_products.slug`, `gog_extras_folder`); slug z `products/<id>`
(`safe_slug`: reguła GogGui + nazwy urządzeń Windows); `AdminService::gog_extras_folder/set_gog_extras_folder`
(kontrola `check_root_dir`, katalog danych → 422, korzeń biblioteki → 409, audyt `gog.extras_folder` bez ścieżki);
`GET/PUT /admin/gog/extras-folder` (admin-local.yaml, schemat `GogExtrasFolder`); `gog_ingest`: extras do
`<folder>/<slug>/` jako `root_file` z tym folderem, bez folderu faza pominięta; panel: wiersz „Extras” i
przycisk FOLDER EXTRAS… (FolderDialog). Odczyt plików GogGui na udziale (tylko odczyt): JSON-y w folderach gier to
odpowiedzi API GOG (`product_<slug>.json` 583, `galaxy_<slug>.json` 577, `game-details.json` 491, w tym 22 z kluczami
CD), nie duplikaty depotów. Testy: debug 619/619, ASan 616/616, clang-tidy, lintery.

### Plan: każde zadanie pokazuje co robi, postęp i kiedy skończy; panel aktualizuje się sam (2026-12-10, zaakceptowany)

Wymaganie użytkownika (2026-12-10, po próbie 5b-4b): każde zadanie, które inaczej wygląda jak zawieszenie
aplikacji (GOG, aktualizacja bazy LaunchBox, pobieranie grafik, baza ROM/DAT, weryfikacja magazynu itd.), ma
wyraźny komunikat: **co robi, postęp i kiedy skończy**; żaden widok nie wymaga ręcznego odświeżania. Stan dziś:
- `job.progress` aktualizuje w panelu tylko listę zadań; sekcje GOG i Biblioteka nie odświeżają się w trakcie
  ani po końcu zadania;
- pasek stanu pokazuje tylko zadania `running`, surową nazwą (`gog_verify: 120 z 256`), szarym tekstem, bez
  czasu; zadania w kolejce są niewidoczne;
- postęp zgłaszają tylko `gog_ingest` i faza `scan` zadania `gog_verify`; `gc`, `gog_library_refresh`,
  `gog_check`, `gog_adopt` i faza `content` nie zgłaszają nic; zadania wieloetapowe nie mówią, w której fazie są.

Zmiany:
- **Zasada w specyfikacji** (`docs/SPECIFICATION.md`, ARCHITECTURE §5 `JobExecutor`): każde zadanie zgłasza
  fazę i postęp `done`/`total` w jednostce z events.md §4.7 (`total` = 0 tylko, gdy nieznany); plan każdego
  nowego zadania (LaunchBox, grafiki, ROM-y, DAT, emulatory) zawiera ten punkt i test. Dotyczy też przyszłych
  długich operacji klienta.
- **Faza zadania:** kolumna `jobs.progress_phase` (migracja 0007, tekst ≤ 32, np. `scan`, `content`, `moving`),
  pole `phase` w `job.progress` (events.md §4.7) i w `Job` (openapi); `JobContext::set_progress(done, total,
  phase)`.
- **Postęp w istniejących zadaniach:** `gc` (pozycja na zamrożonej liście / długość), `gog_library_refresh`
  (produkty z metadanymi / do pobrania), `gog_check` (1 z 1 produktu), `gog_adopt` (fazy; `cleaned` pliki
  przejrzane, `indexing` gry z archiwum), `gog_verify` (`scan` katalogi z 256, `content` chunki sprawdzone /
  do sprawdzenia), `gog_ingest` (faza `chunks`, `extras`).
- **Pasek pracy w panelu**, widoczny w każdej sekcji, gdy jest zadanie `queued`, `running` albo `paused`:
  animowany wskaźnik, polski opis rodzaju i fazy, postęp i **szacowany czas do końca** liczony w panelu z tempa
  postępu (po ≥ 10 s pracy; bez `total`: „trwa X min, czas nieznany”), np. „Sprawdzanie magazynu GOG — treść
  chunków: 12 400 z 210 000, zostało ok. 25 min”; „w kolejce” dla czekających. Kilka zadań: jedno pod drugim
  (najwyżej 3 + „i N innych”). Błąd zadania zostaje w pasku stanu.
- **Aktualizacja na żywo:** każde `job.progress` odświeża sekcje zależne od rodzaju zadania, najwyżej raz na
  2 s na sekcję, i zawsze przy stanie końcowym: `gog_*` → GOG; `gog_adopt`, `gog_ingest`, `rom_index`,
  `media_fetch`, `launchbox_sync`, `dat_load` → Biblioteka; każde → Zadania. „Odśwież” zostaje tylko jako
  zapasowy przycisk.

Testy: każde istniejące zadanie zgłasza fazę i postęp (testy zadań); opisy, ETA i mapowanie rodzaj → sekcje
(jednostkowe w panelu); QML: pasek pracy z zadaniem `running` i `queued` widoczny w innej sekcji, znika po
`completed`; migracja 0007 i kontrakt zdarzenia.

Czego NIE dotyka: zadań jeszcze niezaimplementowanych (dostaną postęp przy budowie, według zasady), klienta
(brak dziś długich operacji poza instalacją, która ma własny postęp), wyglądu sekcji poza paskiem pracy.

**Wykonanie (2026-12-10):** migracja 0007 `jobs.progress_phase`; `phase` w `job.progress` i `Job.progress`
(zmiana fazy wychodzi od razu); `JobContext::set_progress(done, total, phase)`. Postęp: `gc` (`freeze`, `delete`:
pozycja z długości zamrożonej listy, `GcRun.total`), `gog_library_refresh` (`owned`, `meta`:
`GogStore::meta_progress`), `gog_ingest` (`start`, `v1`, `chunks`, `finish`, `extras`), `gog_verify` (`scan`,
`content`: sprawdzone z wszystkich chunków), `gog_adopt` (etap z 5: `checking`, `moving`, `cleaning`,
`indexing`). Panel: pasek pracy nad paskiem stanu z pulsującym wskaźnikiem, do 3 linii + „i N innych”,
odświeżany co sekundę; szacunek czasu z tempa od początku fazy, po 10 s; sekcje GOG/Biblioteka odświeżane po
cichu (bez „Czekam na serwer”) najwyżej co 2 s i zawsze po końcu zadania; lista zadań z paska stanu przeniesiona
do paska pracy. Zasada w SPECIFICATION §9 i events.md §4.7. Odstępstwa od planu: `gog_check` bez postępu (jeden
krok na grę), `gog_adopt` liczy etapy, nie pliki w `cleaning`. Testy: debug 616/616, ASan 613/613, QML (pasek
pracy, szacunek czasu, mapowanie sekcji), postęp i faza w testach `gc`, `gog_verify`, `gog_ingest`, `gog_adopt`,
`gog_library_refresh`; clang-tidy, lintery.

### Plan: Etap 5b-4b — sprzątanie mikrochunków SFC po przejęciu (2026-12-10, zaakceptowany)

Źródło: ADR 0016 „Kontener małych plików (SFC)”, decyzja użytkownika 2026-11-30 (sprzątanie domyślnie włączone),
5b-4a. Serwer nie pobiera mikrochunków plików z `sfcRef` (5a), więc po przejęciu archiwum GogGui wszystkie jego
mikrochunki są plikami bez wiersza w bazie (sierotami). Mikrochunek rozpoznaje się po treści: po rozpakowaniu ma
ten sam SHA-256 co wycinek SFC zapisany w bazie (`chunks.loc_kind = 'sfc_slice'`) — mocniej niż MD5 z ADR.

Zmiany:
- `GogVerify` faza `scan`: sierota o rozmiarze do 64 KiB jest czytana i rozpakowywana (zlib, limit 64 KiB po
  dekompresji, bez `db_mutex`); SHA-256 treści = SHA-256 wycinka `sfc_slice` → plik usunięty (treść serwowana
  z kontenera SFC). Inna treść, zły strumień albo większy plik → zostaje i jest liczony jako sierota, jak dotąd.
- `gog_verify_state`: `micro_deleted`, `micro_bytes` (migracja 0006); `GogVerifyStatus` i panel: „mikrochunki
  usunięte: N (… MB)”.
- ADR 0016: wpis rewizji (kryterium SHA-256 wycinka zamiast MD5, sprzątanie w przeglądzie `gog_verify`, bez
  osobnego dziennika `gc_runs`: usuwany jest tylko plik bez wiersza w bazie, którego treść jest w SFC).

Testy: na pobranej grze z SFC (atrapa CDN): mikrochunek pliku z `sfcRef` dołożony jako sierota → usunięty i
policzony; sierota o innej treści, uszkodzony mikrochunek (zły zlib) i plik ponad 64 KiB → zostają; wycinek nadal
serwowany; ponowny przegląd nic nie usuwa. Próba na żywo: brak prawdziwego SFC w sztucznym magazynie, więc tylko
licznik 0 w panelu; prawdziwe działanie po przejęciu na komputerze serwera.

Czego NIE dotyka: sierot starszych buildów (decyzja po pomiarze na prawdziwym archiwum), chunków z wierszem w
bazie, `gc`, pobierania.

**Wykonanie (2026-12-10):** `GogVerify::scan` zbiera sieroty, czyta i rozpakowuje te do `kMicroMax` bez
`db_mutex` (`micro_content`: `inflate_document` z limitem, SHA-256), pod blokadą `ContentStore::is_sfc_slice` →
usunięcie pliku i licznik; migracja 0006, `GogVerifyStatus.micro_deleted/micro_bytes`, panel „mikrochunki
usunięte”, ADR 0016 wpis rewizji. Testy: debug 616/616, ASan 613/613, clang-tidy, lintery.

### Plan: Etap 5b-4a — weryfikacja magazynu GOG w tle i naprawa (2026-12-10, zaakceptowany)

Źródło: ADR 0016 „Weryfikacja archiwum GOG w tle”. Decyzje użytkownika (2026-12-10):
- 5b-4 dzielone: **5b-4a weryfikacja i naprawa**, 5b-4b sprzątanie (sieroty, mikrochunki SFC);
- **sieroty tylko liczone** (pliki chunków bez wiersza w bazie, np. starsze buildy z archiwum GogGui): liczba i
  bajty w panelu, nic nie jest usuwane; decyzja o usuwaniu w 5b-4b po pomiarze na prawdziwym archiwum;
- **bez kontroli przy wysyłce** (warstwa 1): klient sprawdza SHA-256 każdego chunka, zły chunk znajdzie
  weryfikacja w tle.

Zmiany:
- Zadanie `gog_verify` (`server/gog`, `GogVerify`), okresowe raz na dobę (`Scheduler`) i ręczne
  (`POST /admin/jobs`, rodzaj już w kontrakcie). Wymaga magazynu GOG. Dwie fazy, paczkami, punkt kontrolny w
  zadaniu, odczyty z dysku bez `db_mutex`:
  - `scan` (warstwa 2): katalogi `chunks/<ab>/<cd>/`, rozmiar z listy katalogu (bez otwierania plików); plik bez
    wiersza w `chunk_md5c` → sierota (liczba, bajty); rozmiar różny od `csize` → chunk zły;
  - `content` (warstwa 3): chunki `gog_chunk` z `verified_at` pustym albo starszym niż `gog.verify_interval` dni
    (ustawienie już w kontrakcie, domyślnie 90), najpierw nigdy niesprawdzone; paczka do 256 plików albo 64 MiB;
    MD5 surowych bajtów = nazwa i rozmiar = `csize` → `verified_at` w jednej transakcji na paczkę; inaczej zły.
- Bramka dysku: istniejący `DiskGate` (AIMD 1–8 odczytów naraz, pauza przy wzroście opóźnienia) i nowe
  `ReadLeases::any()` — przy wysyłce chunków do klientów paczka nie rusza. Czekanie bez pętli: `JobStep` dostaje
  opóźnienie ponownego uruchomienia (`more` z `delay_ms`).
- Naprawa złego chunka: wiersze `chunks` i `chunk_md5c` usunięte (plik też, pod dzierżawą jak w GC); gry, których
  wersja `current` używa chunka (także przez wycinek SFC kontenera), dostają build z powrotem w stanie `new` i
  `gog_ingest` w kolejce — pobieranie czyta resztę z dysku, brakujący chunk bierze z CDN, ten sam indeks nie tworzy
  nowej wersji. Chunk samej zależności (`gogr:`): naprawiany przy następnym pobraniu gry, która jej używa.
- Migracja 0005: tabela `gog_verify_state` (jeden wiersz: `scanned_at`, `orphan_files`, `orphan_bytes`,
  `bad_total`, `last_bad_at`) i indeks `chunks(loc_kind, verified_at)`.
- `GET /admin/gog/verify` (`GogVerifyStatus`: chunki razem, sprawdzone w okresie, złe razem, ostatni zły, sieroty,
  czas przeglądu, bieżące zadanie) w `admin-local.yaml` i `openapi.yaml`.
- `es-admin`, sekcja GOG: wiersz „Magazyn: sprawdzone X z Y, naprawy: Z, nieużywane pliki: N (… GB)” i przycisk
  SPRAWDŹ TERAZ.

Testy: fazy `scan` i `content` na sztucznym magazynie (dobry chunk → `verified_at`; zmieniony bajt i zły rozmiar
→ wiersze usunięte, build `new`, `gog_ingest` w kolejce tylko dla gier z tym chunkiem; sieroty policzone i
nietknięte; plik `.tmp` pominięty), wznowienie z punktu kontrolnego, bramka (dzierżawa aktywna → opóźnienie),
`delay_ms` w `JobExecutor`, klient admina, QML. Próba na żywo na sztucznym magazynie z 5b-3.

Czego NIE dotyka: usuwania sierot i mikrochunków SFC (5b-4b), kontroli przy wysyłce, extras (5b-5),
`root_file`, liczników dysku Windows i okna nocnego (bramka opóźnienia działa zawsze), defragmentacji, pomiaru na
prawdziwej macierzy (po wdrożeniu na komputerze serwera: odczyt czasu przebiegu z panelu).

**Wykonanie (2026-12-10):**
- `GogVerify` (`server/gog/gog_verify`): bramka przed każdym krokiem (`DiskGate`, `ContentStore::serving()` =
  `ReadLeases::any()`), `scan` jeden `chunks/<ab>/` na krok (lista przez `FindFirstFileExW` — rozmiar z listy;
  `std::filesystem::file_size` daje fałszywy alarm analizatora clang-tidy, a `recursive_directory_iterator` w tym
  module LNK1163), `content` paczkami z odczytami w `reads()` wątkach bez `db_mutex`.
- `ContentStore`: `gog_verify_batch`, `mark_verified`, `gog_chunk_named`, `drop_gog_chunk` (gry z wersją
  `current` używającą chunka wprost albo przez wycinki SFC kontenera); `GogStore::reingest`.
- `JobStep::delay_ms` i `JobStore::requeue(…, run_at)`: czekanie bramki bez pętli.
- Migracja 0005, `GET /admin/gog/verify`, `gog_verify` w harmonogramie (raz na dobę) i w `runnable_jobs`;
  `es-admin`: wiersz „Magazyn” i przycisk SPRAWDŹ MAGAZYN.
- Kontrakt: opis `POST /admin/gog/adopt` bez nieaktualnych kroków 2–4 (rewizja z 5b-3).
- Testy: debug 615/615, ASan 612/612, clang-tidy, lintery.

### Plan: Etap 5b-3 — przejęcie archiwum GogGui: sprzątanie, kolejka gier, koniec (2026-12-10, zaakceptowany)

Źródło: ADR 0016 (kroki 5–7 przejęcia), 5b-2. Decyzje użytkownika (2026-12-10):
- **indeksowanie przez zwykłe pobieranie GOG** zamiast osobnego indeksu chunków: przejęcie kończy się od razu
  i kolejkuje `gog_check` dla każdej gry z archiwum; `gog_ingest` bierze najnowszy build, chunki czyta z
  magazynu (`ensure`: pełna weryfikacja MD5 → inflate → MD5 → SHA-256, nigdy po rozmiarze), z CDN tylko
  brakujące, uszkodzone i zmienione. Archiwalne buildy nie są publikowane osobno. Rewizja ADR 0016;
- **sprzątanie: tylko `*.tmp` i `*.gogpart`**; chunki z niedokończonych list GogGui zostają jako sieroty do
  sprzątania w 5b-4 (wtedy serwer zna wszystkie używane chunki).

Zmiany:
- `GogAdopt::step` po `moved`:
  - `cleaned`: przejście drzewa `<gog_root>` bez `db_mutex` (`DbLock::unlocked`), usunięcie `*.tmp`,
    `*.gogpart`; `exchange/` pomijany; postęp zadania co 10 000 plików;
  - `indexing`: rekordy archiwum (`GogGuiArchive::scan`, archiwum otwarte ze znacznikiem serwera) →
    `adopt_records` (`pending`; rekord GogGui niekompletny → `incomplete`; gra spoza posiadanych albo nie-gra →
    `skipped`); `gog_check` w kolejce dla każdej posiadanej gry. Brak listy gier GOG (0 posiadanych) albo konto
    niepołączone → zadanie `failed` z komunikatem „połącz konto GOG i zsynchronizuj listę gier, potem ponów”;
  - `done`: `library_roots.adopted_at`, stan `completed`; od tej chwili `gog_ingest` może ruszyć.
- `GET /admin/gog/adopt`: `counts` z `adopt_records` (`products_total`, `incomplete`, `skipped`; `imported` =
  gry z pobranym buildem w `gog_products`).
- `es-admin`: STAN korzenia GOG „przejęty, gry w bibliotece: X z Y”.
- ADR 0016: wpis rewizji (indeksowanie przez `gog_ingest`, sprzątanie tylko plików tymczasowych).

Testy: fazy `cleaned` → `indexing` → `done` na sztucznym archiwum (pliki tymczasowe usunięte, chunki i
`exchange/` nietknięte, rekordy i zadania `gog_check` tylko dla posiadanych gier, `skipped` dla reszty,
`adopted_at`, bramka `gog_ingest` otwarta), brak posiadanych → `failed` i ponowienie, wznowienie w każdej
fazie, liczniki w stanie; QML. Próba na żywo: sztuczne archiwum (bez pobierania — konto GOG w teście nie jest
połączone, więc spodziewany komunikat o koncie), potem decyzja o prawdziwym archiwum na komputerze serwera.

Czego NIE dotyka: `gog_ingest` (bez zmian w pobieraniu), sierot w magazynie (5b-4), `gog_verify`, extras
(5b-5), buildów v1 z archiwum (GogGui mógł je pociąć inaczej niż serwer; wtedy pobierane z CDN od nowa),
prawdziwego archiwum.

**Wykonanie (2026-12-10):**
- `GogAdopt::step`: po `moved` fazy `cleaned` (`cleanup` bez `db_mutex`), `indexing` (`index`: konto `connected`
  i niepusta lista posiadanych gier, inaczej `failed` z `kNoGog`; gra → kompletny rekord ma pierwszeństwo),
  `done` (`GogAdoptionStore::finish`: `adopted_at`, `completed` w jednej transakcji). Stan `paused` po `moved` z
  5b-2 usunięty.
- `GogAdoptionStore`: `put_record`, `counts`, `finish`; `GET /admin/gog/adopt` z licznikami.
- `es-admin`: „przejęty, gry w bibliotece: X z Y”; stan „przeniesiony, czeka na indeksowanie” usunięty.
- ADR 0016 kroki 5–7 i wpis rewizji 2026-12-10; `admin-local.yaml`.
- Odstępstwo od planu: `cleaned` bez paska postępu (przejście drzewa idzie bez blokady bazy, a postęp zadania
  jest w bazie); na dysku lokalnym serwera kilka minut dla ~2,3 mln plików.
- Testy: debug 614/614, ASan 611/611, clang-tidy, lintery.

### Plan: Etap 5b-2 — przejęcie archiwum GogGui: sprawdzenie, znacznik, przeniesienie (2026-12-10, zaakceptowany)

Źródło: ADR 0016 („przejęcie archiwum GogGui”, kroki 1–4 i odporność na awarię), `admin-local.yaml`
(`/admin/gog/adopt`), AUDYT-GOGGUI §3. Decyzje użytkownika (2026-12-10):
- cel zawsze `<server_data>\store\gog` (tam, gdzie już szuka go magazyn GOG); katalog danych serwera musi być na
  tym samym woluminie co archiwum, inaczej 409 bez kopiowania. Pole `target` znika z `GogAdoptRequest`;
- zakres: fazy `checked` → `marked` → `moving` → `moved`; `cleaned` / `indexing` / `done` w 5b-3;
- poza znacznikiem i błędem współdzielenia przy przeniesieniu serwer odmawia też, gdy działa proces
  `GOGManager.exe` (nazwa programu GogGui po kompilacji). `shortcut:` GogGui uruchomiony z kodu źródłowego
  (`python app.py`) albo na innym komputerze przez udział nie zostanie wykryty — wtedy zostają znacznik i błąd
  współdzielenia.

Zmiany:
- `libs/api`: `GogAdoptRequest{root_id}`, `GogAdoptStatus` (z `phase`, `error`; `counts` = 0 do 5b-3), kontrakt
  w `openapi.yaml` i `admin-local.yaml` bez `target`.
- `infra`: `GogAdoptionStore` (wiersz `gog_adoption`: start, faza przed krokiem, zmiana `library_roots.path` w
  jednej transakcji z fazą `moved`); Win32: ten sam wolumin (`GetVolumePathNameW` + `VolumeSerialNumber`),
  `MoveFileExW(…, MOVEFILE_WRITE_THROUGH)` z rozróżnieniem błędu współdzielenia, zapis atomowy pliku
  (`tmp` + `FlushFileBuffers` + `MoveFileExW(REPLACE_EXISTING|WRITE_THROUGH)`), szukanie procesu po nazwie,
  `ExclusiveLock` (plik otwarty bez współdzielenia zapisu i usunięcia).
- `gog_adopt`: `GogAdopt::start(root_id)` (korzeń `gog`, nieprzejęty, `archive.json` GogGui v1, cel nie istnieje,
  ten sam wolumin, brak `GOGManager.exe`; zadanie `gog_adopt` w kolejce) i obsługa zadania faza po fazie:
  - `checked`: warunki jak wyżej (po awarii także znacznik serwera z tym samym `server_id` jest dopuszczalny);
  - `marked`: kopia `archive.json.goggui`, znacznik `{"format":"es-server-gog-store","server_id":…,"version":1}`;
  - `moving`: przeniesienie; błąd współdzielenia → powrót do `marked`, zadanie `failed` z komunikatem „zamknij
    programy korzystające z archiwum” (ponowienie przyciskiem); po awarii: źródło bez celu → ponowienie, cel bez
    źródła → dalej, oba albo żadne → `failed`, nic nie jest usuwane;
  - `moved`: `library_roots.path` = cel, `es-server.lock` otwarty na wyłączność do końca pracy serwera (także
    przy starcie serwera, gdy przejęcie jest w fazie `moved` lub dalej).
- `gog_ingest` gotowy dopiero bez wiersza `gog_adoption` albo w fazie `done`: po przeniesieniu katalog ma znacznik
  serwera, ale chunki nie są zindeksowane, więc pobieranie ściągałoby z CDN gry, które już są w archiwum.
- `AdminService` + trasy: `POST /admin/gog/adopt` (202), `GET /admin/gog/adopt` (stan; 404, gdy nie było
  przejęcia); wpis `audit_log` `gog.adopt`. Korzeń GOG w fazie `moving` i dalej nie da się usunąć (już jest:
  wiersz `gog_adoption`).
- `es-admin`: w sekcji Biblioteka przy korzeniu GOG „do przejęcia” przycisk PRZEJMIJ z potwierdzeniem drugim
  naciśnięciem; kolumna STAN pokazuje fazę przejęcia i błąd.

Testy: fazy na sztucznym archiwum w katalogu tymczasowym (ten sam wolumin), odmowy (obcy format, cel istnieje,
korzeń nie-gog, drugie przejęcie, proces o zadanej nazwie), wznowienie po „awarii” w każdej fazie (stan bazy i
dysku ustawiony ręcznie), oba katalogi istnieją → `failed`, plik otwarty w źródle → powrót do `marked`,
`es-server.lock` blokuje drugie otwarcie; DTO; `AdminClient`; QML. Inny wolumin: tylko test jednostkowy porównania
(CI ma jeden dysk). Próba na żywo: sztuczne archiwum na Twoim komputerze, nie prawdziwe.

Czego NIE dotyka: faz `cleaned` / `indexing` / `done` (5b-3), indeksu chunków, `gog_ingest`, pauzy i wznowienia
(`/admin/gog/adopt/{action}`: przeniesienie trwa chwilę, pauza ma sens dopiero przy indeksowaniu w 5b-3),
stronicowania rekordów w `GET`, prawdziwego archiwum użytkownika, GogGui.

**Wykonanie (2026-12-10):**
- `libs/api`: enum `GogAdoptPhase` (też `enums.md`, `openapi.yaml`), `GogAdoptRequest{root_id}` (bez `target`),
  `GogAdoptStatus` z `phase` i `error`.
- `infra`: `GogAdoptionStore` (`begin` = nowy wiersz albo ponowienie po `failed` z zachowaną fazą, `mark_moved` w
  jednej transakcji z `library_roots.path`) i Win32: `same_volume`, `move_dir` (`in_use` dla błędu współdzielenia i
  odmowy dostępu), `write_text_atomic`, `process_running`, `ExclusiveLock`.
- `gog_adopt`: `GogAdopt` (start, stan, zadanie faza po fazie, `lock_store` przy starcie serwera i po `moved`,
  `ingest_allowed`); `GogGuiArchive::open` przyjmuje też znacznik tego serwera (wznowienie). Po `moved` zadanie
  kończy się, a przejęcie ma stan `paused` (`shortcut:` do faz 5b-3).
- `GogIngest::set_gate`: pobieranie GOG dopiero bez przejęcia albo po `done`.
- `es-server`: zadanie `gog_adopt`, trasy `POST/GET /admin/gog/adopt` (`srv_http` zależy teraz od
  `srv_gog_adopt`), odmowa startu, gdy nie da się otworzyć `es-server.lock` w przeniesionym magazynie.
- `es-admin`: PRZEJMIJ z potwierdzeniem przy korzeniu GOG, stan przejęcia i błąd w kolumnie STAN; tabela zeruje
  wybrany przycisk przy nowych wierszach (wcześniej zostawał z poprzedniej listy).
- Testy: debug 613/613, ASan 610/610, clang-tidy (zmienione pliki serwera i `libs/api`), lintery.

### Plan: Etap 5b-1b — korzenie biblioteki: trasy i sekcja w panelu (2026-12-09, zaakceptowany)

Decyzje użytkownika (2026-12-09):
- Przejęcie (5b-2) przenosi **tylko `_depots`** (właściwe archiwum GogGui) do `<server_data>\store\gog`. Katalog
  pobierania GogGui z folderami gier zostaje na udziale: to będzie osobny korzeń `extras` (czytelna struktura
  `<tytuł gry>\extras\`, udostępniana na zewnątrz), indeksowany na miejscu; nowe extras serwera też tam. Rodzaj
  korzenia `extras`, poprawka ADR 0016 i zmiana zapisu extras z 5a-8 — w 5b-5. Instalatorów serwer nie dotyka.
- Próba na żywo 5b-2 na sztucznym archiwum; prawdziwe przejęcie osobno, gdy serwer będzie działał na komputerze
  z macierzą, za zgodą użytkownika.
- Przed przejęciem: korzenie biblioteki (`POST /admin/gog/adopt` przyjmuje `root_id` korzenia `gog`), w zakresie
  lista, dodanie, usunięcie.

Zakres:
- `libs/api`: `LibraryRoot`, `LibraryRootList`, `LibraryRootCreate` (parse / `to_json`) według `openapi.yaml`.
- `es_srv_app`: lista korzeni (liczba plików z `root_file_paths`, `adopted` = `adopted_at` ustawione), dodanie
  i usunięcie z wpisem w `audit_log`. Walidacja ścieżki (kontrakt `adminCreateLibraryRoot`): ścieżka bezwzględna
  na dysku lokalnym serwera (UNC i dyski sieciowe odrzucane: `GetDriveTypeW` = `DRIVE_FIXED`), istniejący katalog,
  kanonizacja `GetFinalPathNameByHandleW`, poza `<server_data>` i katalogiem Windows, bez zagnieżdżania z innym
  korzeniem (409), co najwyżej jeden `gog` (409). Usunięcie: `gog` po przejęciu albo korzeń z plikami w
  `root_file_paths` → 409 (gry ROM-ów jeszcze nie istnieją, więc reszta kontraktu `delete` — w etapie ROM-ów).
- `http`: `GET/POST /admin/library-roots`, `DELETE /admin/library-roots/{root_id}`.
- `es-admin`: `AdminClient` (trzy wywołania), `AdminState` (sekcja), nowa sekcja BIBLIOTEKA: tabela korzeni,
  rodzaj (GOG / ROM-y), pole ścieżki, DODAJ, USUŃ z drugim naciśnięciem jako potwierdzeniem.
- Testy szybkie: walidacja (UNC, względna, nieistniejąca, wewnątrz danych serwera, zagnieżdżona, drugi `gog`),
  lista, usunięcie (w tym 409), trasy HTTP, `AdminClient`, sekcja QML.

Czego NIE dotyka: przejęcia (5b-2), indeksowania ROM-ów i `rom_index` (`PATCH`, `/scan` — później), rodzaju
`extras`, magazynu GOG i `ContentStore::set_gog_root`, klienta.

**Wykonanie (2026-12-09):**
- `libs/api`: `LibraryRoot`, `LibraryRootList`, `LibraryRootCreate`, filtr `ServerAbsPath`.
- `infra::LibraryRootStore` (lista z liczbą plików, wstawienie, usunięcie w transakcji z kontrolą użycia) i
  `check_root_dir` (Win32: `GetDriveTypeW` = dysk stały, katalog, `GetFinalPathNameByHandleW`; sterowniki bez
  menedżera montowania, np. RAM-dysk, zwracają ERROR_INVALID_FUNCTION — wtedy `GetFullPathNameW` +
  `GetLongPathNameW`; poza katalogiem Windows), `path_within` (bez wielkości liter, po segmentach).
- `AdminService`: lista, dodanie (poza `<server_data>`, bez zagnieżdżania, jeden `gog`), usunięcie; `audit_log`
  `library_root.create` / `library_root.delete`. Trasy `GET/POST /admin/library-roots`, `DELETE …/{root_id}`.
- `es-admin`: `AdminClient` (trzy wywołania), sekcja BIBLIOTEKA (`NewRootForm`: rodzaj, ścieżka, DODAJ; USUŃ
  z potwierdzeniem drugim naciśnięciem).
- `shortcut:` `games` = 0 do indeksowania ROM-ów.
- Testy: debug 605/605, ASan 602/602, clang-tidy (zmienione pliki serwera i `libs/api`) czysty, lintery czyste.

### Plan: Etap 5b-1a — parser depotu GOG: duże chunki SFC i wiodący `/` (2026-12-09, zaakceptowany)

Próba 5b-1 pokazała 28 z 5059 manifestów, których serwer nie przyjmuje — ani przy pobieraniu z GOG, ani przy
przejęciu archiwum. Decyzje użytkownika: chunk kontenera SFC do `ContentStore::kMaxSfcBytes` (256 MiB); wiodący `/`
w ścieżce pliku usuwany.

- `parse_depot_manifest`: chunki `smallFilesContainer` z limitem rozpakowanego rozmiaru `kMaxSfcBytes` (suma
  kontenera już ograniczona tym samym limitem); chunki plików bez zmian (`kMaxChunkSize`, 32 MiB). Ścieżka pliku:
  usuwane wiodące `/` (po zamianie `\` na `/`); puste segmenty w środku dalej odrzucane.
- `manifest::inflate_chunk` i `manifest::verify_chunk`: parametr `limit` (domyślnie `kMaxChunkSize`).
- `ContentStore::verify_gog_chunk` i `read_chunk_data` (części kontenera SFC): limit `kMaxSfcBytes` dla chunków GOG —
  bramką rozmiaru jest parser; chunki w magazynie serwera i u klienta bez zmian.
- Wszystkie miejsca, które sprawdzają rozmiar chunka (grep `kMaxChunkSize`, `max_zlib_csize`, `inflate_chunk`,
  `verify_gog_chunk`): parser, `verify_gog_chunk` (pobieranie i `gog_adopt`), `read_chunk_data`, `inflate_chunk`.
  Bez zmian: `chunk_file` (wysyłka do klienta — części SFC nie są wysyłane, tylko wycinki), plik w korzeniu,
  `manifest.cpp` (EsManifest klienta).
- Testy szybkie: manifest z chunkiem SFC 40 MiB przyjęty, z chunkiem pliku 40 MiB odrzucony, ścieżka `/a.bin` →
  `a.bin`, `a//b` odrzucona; `verify_gog_chunk` dla chunka ponad 32 MiB.

Pamięć: chunk SFC do 256 MiB w buforze, przy pobieraniu do `kParallel` = 4 naraz — w praktyce do ok. 100 MiB
(maksimum w archiwum użytkownika). `shortcut:` w kodzie, jeśli wyjdzie poza budżet R4-12.

Czego NIE dotyka: klienta, formatu EsManifest, limitu 32 MiB dla chunków plików, bazy, panelu, archiwum GogGui.

**Wykonanie (2026-12-09):**
- `parse_depot_manifest`: chunki SFC do `kMaxSfcBytes`, wiodące `/` usuwane (jak już w parserze v1).
- `inflate_chunk` / `verify_chunk`: parametr `limit`; `verify_gog_chunk` i `read_chunk_data` (lokalizacja
  `gog_chunk`) z limitem `kMaxSfcBytes`.
- Próba `[.live]`: `ES_GOGGUI_ONLY_MANIFESTS` kończy po kroku 3 (kroki 4–5 przez udział trwają ok. 2 h).
- Testy: debug 603/603, ASan 600/600, clang-tidy (zmienione pliki) czysty, lintery czyste.

### Plan: Etap 5b — podział (2026-12-08, zaakceptowany)

Źródło: ETAPY §5 (5b), ADR 0016 (przejęcie, `gog_verify`, SFC), ARCHITECTURE §6.6, `admin-local.yaml`
(`/admin/gog/adopt*`, `/admin/extras/{pid}`), THREAT-MODEL R5-08, AUDYT-GOGGUI §3, otwarte punkty z 5a-7 i 5a-8.
Każdy krok to osobny PR z planem do akceptacji.
- **5b-1** czytnik archiwum GogGui i próba na żywo tylko do odczytu (niżej).
- **5b-2** `gog_adopt`, fazy `checked` → `marked` → `moving` → `moved`: znacznik, ten sam wolumin, przeniesienie
  jedną zmianą nazwy, `library_roots.path`, `es-server.lock`, odporność na awarię w każdej fazie; trasy
  `/admin/gog/adopt*` i przycisk w sekcji GOG panelu.
- **5b-3** fazy `cleaned` → `indexing` → `done`: dokończenie faz GogGui, indeks chunków (MD5 → inflate → MD5 →
  SHA-256, nigdy po samym rozmiarze), rekordy `incomplete` → `gog_ingest` z CDN, extras, EsManifest/EsIndex.
- **5b-4** `gog_verify` (warstwy 1–3 z `DiskGate`), naprawa z CDN, sprzątanie mikrochunków SFC.
- **5b-5** panel extras (`/admin/extras/{pid}`), GC plików extras, wycofanie `gogx:*` przy pustej liście, tabele
  `gog_redist`/`gog_game_redist`.

### Plan: Etap 5b-1 — czytnik archiwum GogGui i próba na żywo (2026-12-08, zaakceptowany)

Stan: magazyn GOG serwera (`<server_data>/store/gog`) jeszcze nie istnieje, więc nic się nie pobiera; `ContentStore`
tworzy wiersz `library_roots(gog)` na `<gog_root>` (5a-8). Kod GogGui (`depot_archive.py`, `app.py`) pokazuje, że
extras leżą w folderach gier (`<katalog pobierania>/<gra>/extras/`), a nie w archiwum `_depots/` — ADR 0016 zakłada
jedno archiwum pod `<rom_root>\gog`. Ten krok niczego nie zapisuje w archiwum.

1. **`es_srv_gog_adopt` (nowa biblioteka, ARCHITECTURE §9): `GogGuiArchiveReader`** — `archive.json` (format
   `goggui-depot-archive` v1; nowsza wersja i obcy format odrzucane), wyliczenie `products/<pid>/<build>.json` z
   `.meta.json` (tylko `^[0-9]+$`, T-54), stan rekordu (`complete`/`incomplete`, zakres), fazy z `migrations/<pid>.json`
   (`committed`/`cleanup`/`cleanup_failed` = do dokończenia), ścieżki manifestów i chunków (`safe_rel`), sekrety z meta
   usuwane (`strip_secrets`). Tylko odczyt, uchwyty bez blokowania zapisu innym.
2. **Próba na żywo `[.live][gog][adopt]`** (ścieżka z `ES_GOGGUI_ARCHIVE`, tylko odczyt): liczba produktów, buildów,
   rekordów wg stanu, fazy w toku, manifesty brakujące, liczba i łączny rozmiar chunków (lista katalogów, bez
   czytania treści), w próbce N chunków pełna kontrola MD5 → inflate → MD5; gdzie leżą extras i instalatory względem
   `_depots/` (ścieżki względne, bez nazw gier w wyniku), wolumin archiwum. Wynik ustala układ dla 5b-2 (co dokładnie
   jest przenoszone) i ewentualną poprawkę ADR 0016.
3. **Testy szybkie:** mini-archiwum w katalogu tymczasowym: poprawny odczyt, obcy/nowszy format, `pid` z `..`,
   rekord bez meta, faza `cleanup` wykryta, chunk dobry, uszkodzony i brakujący.

Czego NIE dotyka: zapisu w archiwum (znacznik, przeniesienie — 5b-2), bazy serwera (indeks — 5b-3), panelu, `gog_verify`.

Decyzje użytkownika: podział 5b-1…5b-5 jak wyżej; próba na żywo na tym komputerze przez udział sieciowy (tylko
odczyt; pomiar woluminu dotyczy wtedy udziału, nie dysku serwera); pełna kontrola treści losowych 2000 chunków.

Uzgodnienia z kodem (przed implementacją): czytnik nie zwraca treści meta (tylko obecność), więc `strip_secrets`
wchodzi dopiero z zapisem meta w 5b-3; `es_srv_gog_adopt` używa `parse_depot_manifest` (`es_srv_gog`) i
`ContentStore::verify_gog_chunk` (`es_srv_infra`) zamiast kopii — zależność od `es_srv_gog` jest odstępstwem od
ARCHITECTURE §9 (tam biblioteki obok siebie), bo `es_srv_gog` i tak zależy już od `es_srv_app`.

**Wykonanie (2026-12-08):**
- `server/gog_adopt` (`es_srv_gog_adopt`): `GogGuiArchive::open` (znacznik v1), `scan` (rekordy z manifestami,
  obecność meta, dzienniki faz, odrzucone pliki), `manifest_chunks` (przez `parse_depot_manifest`), `check_chunk`
  (przez `ContentStore::verify_gog_chunk`: brak / uszkodzony / dobry). Pliki czytane w całości z limitem, bez
  `fs::file_size` (fałszywy alarm clang-tidy).
- Próba `[.live][gog][adopt]` (`ES_GOGGUI_ROOT` = katalog pobierania GogGui): układ obok `_depots` (katalogi gier,
  pliki w katalogu gry, `extras/`), rekordy i fazy, manifesty i suma chunków, lista plików chunków porównana z
  manifestami, pełna kontrola 2000 losowych chunków. Wolumin pominięty: przez udział i tak dotyczyłby udziału.
- ARCHITECTURE §9: zależności `es_srv_gog_adopt`.
- Testy: debug 602/602, ASan 599/599, clang-tidy (`goggui_archive.cpp`) czysty, lintery sekretów i SQL czyste.
- Próba na żywo (przez udział, ok. 3 h 20 min): 570 buildów `complete`, dzienniki wszystkie `done`; 5059 manifestów,
  z czego 28 odrzuconych; 1,84 mln chunków w manifestach (3488 GiB), 2,29 mln plików chunków (3733 GiB), brakujących
  0, z innym rozmiarem 0; 446 599 chunków bez odwołań z odczytanych manifestów; próbka 2000 chunków: wszystkie dobre,
  ok. 4,8 MiB/s (debug przez udział). Obok `_depots`: 585 katalogów gier, ok. 156 GiB plików w katalogach gier
  i 144 GiB w `extras/` (poza ADR 0016 — decyzja przed 5b-2).
- Przyczyny 28 odrzuconych manifestów (skrypt tylko do odczytu): 25 — chunk kontenera SFC rozpakowany ponad 32 MiB
  (do 100 MiB, skompresowany ok. 20 MiB); 3 — ścieżka z wiodącym `/`. Ten sam parser służy pobieraniu z GOG, więc
  te depoty nie dają się dziś też pobrać — osobny krok przed 5b-2.

### Plan: Etap 5a-10 — sekcja GOG w `es-admin` (2026-12-08, zaakceptowany)

Źródło: ETAPY §5 („ekrany GOG i extras w `es-admin`”), `admin-local.yaml` (`/admin/gog/*`), events.md §4.8
(`gog.auth_required`), ADR 0019. Stan: trasy `/admin/gog/login/start|finish`, `status`, `sync`, `account` działają
od 5a-2/5a-3, ale panel ich nie używa (testy live szły przez `tools/gog-live-test.ps1`).

1. **`AdminClient`:** `gog_status`, `gog_login_start`, `gog_login_finish(login_id, redirect_url)`, `gog_sync(job)`,
   `gog_disconnect` — te same wzorce co istniejące metody (JSON z `es_api`, błędy jako problem+json).
2. **`AdminState`:** sekcja `gog` (mapa stanu: `state`, `products_owned`, `products_ingested`, czasy, `last_error`)
   i akcje `gogLoginStart` (otwiera `auth_url` w przeglądarce przez `Qt.openUrlExternally` po stronie QML),
   `gogLoginFinish(url)`, `gogSync(job)`, `gogDisconnect`; zdarzenie `gog.auth_required` odświeża sekcję i pokazuje
   komunikat. `login_id` trzymany tylko w pamięci okna. Wklejony adres nie trafia do logów ani do `lastAction`
   (testy widzą samą nazwę akcji).
3. **QML: sekcja „GOG”** w menu po lewej (wygląd według decyzji niżej): stan konta, liczby produktów, ostatnie
   odświeżenie, następne sprawdzenie, ostatni błąd; przyciski „Zaloguj”, „Synchronizuj listę gier”
   (`gog_library_refresh`), „Sprawdź buildy” (`gog_check`, wszystkie), „Odłącz konto” (z potwierdzeniem); po
   „Zaloguj” pole na wklejony adres i „Zakończ logowanie”. Postęp zadań widać w istniejącej sekcji „Zadania”.
   Nawigacja padem/klawiaturą jak w innych sekcjach; teksty `PlainText` (lint).
4. **Testy:** `test_admin_client` (ścieżki i treści żądań na atrapie pipe), Qt Quick Test sekcji GOG (fokus,
   przyciski wywołują akcje, adres nie trafia do `lastAction`).

Czego NIE dotyka: tras serwera (bez zmian), panelu extras `/admin/extras/{pid}` (5b, decyzja z 5a-8: do magazynu GOG
nic się nie pobiera), przejęcia `/admin/gog/adopt*` (5b), CLI `es-admin` (bez poleceń GOG), klienta gier.

Decyzje użytkownika: tylko sekcja GOG (ekran opisów i `/admin/descriptions` w Etapie 7 zgodnie z ETAPY, a nie
w 5a-10, jak zapowiadał plan 5a-9; extras w 5b); logowanie: „Zaloguj” otwiera stronę GOG w przeglądarce, adres
końcowy wklejany w pole (przycisk „Wklej” ze schowka); wygląd: karta stanu, pod nią rząd przycisków, pole logowania
tylko w trakcie logowania.

**Wykonanie (2026-12-08):**
- `AdminClient`: `gog_status`, `gog_login_start`, `gog_login_finish`, `gog_sync`, `gog_disconnect`.
- `AdminState`: właściwości `gog` i `gogLoginUrl`, akcje `gogLoginStart`, `gogLoginFinish`, `gogSync`, `gogDisconnect`;
  `login_id` tylko w pamięci okna; `gog.auth_required` → komunikat i odświeżenie sekcji; po stanie `connected`
  pole logowania znika.
- `GogPage.qml` (karta stanu, przyciski, pole adresu z „Wklej” i „Zakończ”; „Odłącz” wymaga drugiego naciśnięcia),
  sekcja „GOG” w menu `AdminMain.qml`.
- Testy: `AdminClient` na serwerze w procesie (stan, start logowania, adres spoza `embed.gog.com` odrzucony bez
  wklejonego kodu w komunikacie, sync → 409, odłączenie); Qt Quick Test sekcji (klawiatura, akcje, adres poza
  `lastAction`, wyjście z pola i do menu).
- Pułapka: `forceActiveFocus()` na `FocusScope` oddaje fokus dziecku, które miało go ostatnio — wyjście z pola
  adresu najpierw zdejmuje z niego fokus.
- Testy: debug 600/600, ASan 597/597, clang-tidy (`admin_client.cpp`) czysty, lintery sekretów, SQL i QML czyste.

**Poprawki po teście na żywo (2026-12-08):** serwer nie wystartował (plik `es-server.json` zapisany przez
`Set-Content -Encoding utf8` w PowerShell 5.1 ma BOM → „niepoprawny JSON”), a panel bez połączenia zawiesił się po
„Zaloguj”.
- `es-admin`: akcja bez połączenia wywoływała metodę na pustym kliencie (dotyczyło wszystkich akcji, nie tylko GOG)
  i panel nie próbował połączyć się ponownie. Teraz każda akcja i „Odśwież” najpierw próbuje się połączyć; gdy się
  nie uda, komunikat na pasku stanu i nic więcej.
- `load_config`: BOM UTF-8 na początku pliku pomijany (Notatnik i PowerShell 5.1 go dopisują).
- Testy: konfiguracja z BOM przyjęta; debug 600/600, ASan 597/597, clang-tidy (`config.cpp`) czysty.
- Wskaźnik pracy (prośba użytkownika po teście: „Zakończ” czekał kilka sekund na wymianę kodu w GOG bez żadnego
  znaku): `AdminState.busy` = trwa co najmniej jedno wywołanie; pasek stanu pokazuje „Czekam na serwer” z animowanymi
  kropkami, a przy logowaniu GOG „Łączę z GOG”.

### Plan: Etap 5a-9 — opisy GOG i klucze `product_description_N` (2026-12-08, zaakceptowany)

Źródło: ADR 0012, spec §7 „Opisy GOG”, THREAT-MODEL R5-11, R5-12 (≥ 50 przypadków), ARCHITECTURE §6.1 (`GET
/games/{id}` → pakiety `gog:<pid>`). Stan: sanityzator do bloków, `find_reference`, `source_rank`, tabela
`descriptions` i `GameService::save_description` istnieją od Etapu 3b; produkt GOG nie ma jeszcze wiersza w `games`,
więc opis GOG nie ma do czego się przypiąć.

1. **Próba na żywo najpierw** (`[.live][gog][descriptions]`): dla wszystkich posiadanych gier
   `api.gog.com/products/{pid}?expand=description` (z `locale`), liczba opisów pustych, zwykłych i odwołań; dla
   odwołań: gdzie stoją (całe pole, akapit), liczba cyfr, czy `NNNN` jest id produktu (krok 1 ADR), czy pomaga
   `api.gog.com/v2/games/{pid}` (krok 2), głębokość łańcuchów. Wypisywane tylko liczby i id, bez treści opisów.
   Wynik potwierdza albo zmienia regułę ADR 0012 przed kodem (ADR aktualizowany w tym PR).
2. **Gra w bibliotece dla produktu GOG:** przy publikacji `gog:<pid>` (gra bazowa, nie DLC) `GogIngest` tworzy
   albo odświeża wiersz `games` (`source = gog`, tytuł z produktu) i `game_ext_ids(gog, pid)`; jedna funkcja,
   której użyje też przejęcie w 5b.
3. **`DescriptionRefResolver`** (`es_srv_gog`): wykrycie przez `domain::find_reference`, kolejność prób z ADR,
   głębokość ≤ 3, wykrywanie cykli, `NNNN` niecyfrowe lub > 12 cyfr → bez żądania HTTP (R5-11); wynik
   sanityzowany (`sanitize_description`), stany `none` / `resolved` / `unresolved` / `cycle` / `fetch_failed`,
   `resolved_from` = łańcuch id.
4. **Pobieranie:** zaraz po publikacji gry i w `gog_check`, gdy `checked_at` starszy niż 7 dni (ADR); zapis przez
   istniejące `GameStore::save_description` (`source = gog`). Błąd sieci nie psuje poprzedniego opisu.
5. **Testy szybkie:** zwykły opis, odwołanie rozwiązane, łańcuch, cykl, głębokość 4, `NNNN` niecyfrowe i za długie
   bez żądania, 404 → `unresolved`, aktywna treść w rozwiązanym opisie usunięta, gra tworzona raz (druga publikacja
   nie dubluje), odświeżenie po 7 dniach.

Czego NIE dotyka: opisów Steam/IGDB/pliku lokalnego, ręcznego opisu i wyboru źródła w panelu (trasa
`/admin/descriptions` i ekrany — 5a-10), klienta (renderowanie bloków jest od 3b), okładek i mediów GOG, metadanych
`game_meta` (gatunki, wydawca), DLC jako osobnych gier.

Decyzje użytkownika: gra GOG w bibliotece (`games` + `game_ext_ids`), opis w istniejącej `descriptions` (wariant
„osobna tabela GOG” odrzucony); najpierw próba na żywo, kod resolvera według jej wyniku; opisy po polsku i angielsku
(dwa wiersze, `lang` `pl` i `en`; próba podaje `locale=pl-PL` i `en-US`).

**Wynik próby na żywo (954 posiadane gry, v1 `full`, en-US; 2026-12-08)** — format z ADR („Product Description
NNNN” ze spacjami) nie występuje. GOG zwraca klucze-zaślepki `product_description_N` i `product_feature_N`
(podkreślenia, w `lead`, `full`, `whats_cool_about_it`, w akapicie albo w `<li>`), te same w `pl-PL`:
- 413 gier bez kluczy, 430 z kluczami obok prawdziwego tekstu, 67 z samymi kluczami (brak tekstu), 28 z pustym
  `full`, 16 z 404;
- klucz z **własnym** id gry to brak tekstu, nie odwołanie; klucz z **obcym** id (88 gier) to odwołanie
  (reedycja/GOTY → inny produkt): 85 z nich to `product_feature_N` przy własnym opisie gry, 3 to
  `product_description_N` przy grze bez tekstu; wskazany produkt ma tekst w 87 z 88 przypadków (1 → 404);
- `api.gog.com/v2/games/{pid}` nie pomaga (0 z 67 gier z samymi kluczami ma tam tekst), a produkty z linku
  `products?ids=` to dodatki (DLC), nie gra bazowa — oba kroki odpadają.

**Zmiany planu po próbie** (decyzje użytkownika 2026-12-08):
- pkt 3: wykrywanie kluczy `product_(description|feature)_N` (6–12 cyfr) w HTML `full` v1; klucz z własnym id
  usuwany; obcy `product_feature_N` usuwany (decyzja: „usunąć klucz”); obcy `product_description_N` zastępowany
  opisem `full` wskazanego produktu w tym samym języku (rekurencja: głębokość ≤ 3, cykl → `cycle`, 404 →
  `unresolved`; błąd sieci przerywa odświeżenie, poprzedni opis zostaje); brak tekstu po rozwiązaniu →
  `unresolved` (decyzja: „brak opisu GOG”, opis z innego źródła w 5a-10); bez kroku v2. `domain::find_reference`
  rozpoznaje nowy format (stary nie istnieje).
- ADR 0012 zaktualizowany (format kluczy, kolejność, wynik próby); SPECIFICATION „Opisy GOG” i R5-11 w THREAT-MODEL
  z nowym formatem.

**Wykonanie (2026-12-08):**
- `domain::find_keys` (wszystkie klucze z pozycją) i `find_reference` (całe pole/blok, 6–12 cyfr) w nowym formacie.
- `es_srv_gog`: `resolve_description` (reguła wyżej) i `GogLibrary`: `ensure_game` (`games` + `game_ext_ids(gog,
  pid)`, istniejąca gra bez zmian), `refresh` (en-US → `en`, pl-PL → `pl`, `full` v1), `refresh_if_stale` (7 dni).
  Wywołania: `GogIngest::finish` po publikacji `gog:<pid>` (gra + opisy; błąd opisów nie przerywa zadania) i
  `GogSync::check` (odświeżenie przestarzałych). `server.cpp` łączy je z `GameService`.
- `GameService::save_description` przyjmuje `ResolvedText` (treść po rozwiązaniu, stan, `resolved_from`); bez
  tekstu po rozwiązaniu → `unresolved`. `GameStore::game_by_ext_id`.
- Testy szybkie: klucze w domenie; resolver (zaślepki, obcy feature, odwołanie, łańcuch, głębokość 4 bez żądania,
  cykl, N spoza 6–12 cyfr bez żądania, 404, błąd sieci); `GogLibrary` (gra raz, en i pl, aktywna treść usunięta,
  świeży opis bez zapytań, po 7 dniach pobranie, błąd sieci zostawia opis); `GogIngest` → gra z opisem po publikacji.
- Odstępstwa: `fetch_failed` nie jest zapisywany (błąd sieci = brak zapisu); `ensure_game` w dwóch transakcjach
  (`shortcut:` w kodzie); `whats_cool_about_it` i `lead` pomijane.
- Przy okazji: atrapa CDN w `test_gog_ingest.cpp` liczyła zapytania z 4 wątków bez muteksu — przyczyna losowych
  porażek testów redist i „wznowienie po błędzie CDN” (5a-8); teraz pod muteksem.
- Testy: debug 599/599, ASan 596/596, clang-tidy (zmienione pliki źródłowe) czysty, lintery sekretów i SQL czyste.

### Plan: Etap 5a-8 — extras GOG (dodatki) (2026-12-08, zaakceptowany)

Źródła: ADR 0001 („Extras”, klasy i `exclude_auto`), ADR 0016 (`root_file`: zakres pliku, `comp = none`, kontrola
przy serwowaniu), ARCHITECTURE §6.4 (lista z `api.gog.com/products/{pid}?expand=downloads`, porównanie id,
rozmiaru, sumy), enums `ExtrasClass`/`ExtrasDecision`, tabela `gog_extras`. Koncepcja z GogGui: `bonus_content[]`
→ `files[].downlink` (`api.gog.com`, z tokenem) → `{downlink: adres CDN, checksum: adres XML}`; MD5 całego pliku
w `<file md5="…">`, dla większości extras XML nie istnieje (404); `_HEAVY_RE` i „Part N” jako stare wersje gry.

Co się zmienia:
1. Próba na żywo przed kodem pobierania: `[.live][gog][extras]` wypisuje dla jednej gry liczbę extras, typy,
   hosty adresów `downlink` i `checksum` (bez ścieżek i podpisów) i czy XML istnieje. Hosty CDN extras dopisane do
   allowlisty dopiero po tej próbie (dziś znane są tylko hosty content-system).
2. `ExtrasClassifier` (`es_srv_domain`) z regułami w `server/data/extras-rules.json`: `game_version` (`_HEAVY_RE`,
   „Part N” z grupą > 1, `game add-ons` > 1 GB), `language_patch`, `patch`, `installer` (nazwy i rozszerzenia
   wykonywalne) → `exclude_auto`; `manual`, `soundtrack`, `artwork`, `wallpaper`, `video`, `goodies` po `type`,
   reszta `other` → `include`. Ręczne `include_admin`/`exclude_admin` w bazie są zachowywane (panel w 5b).
3. `gog_check`/`GogIngest`: lista extras z `expand=downloads`, zapis do `gog_extras` (id, nazwa, typ, rozmiar,
   klasa, decyzja); zmiana listy (id, rozmiar) uruchamia pobranie także bez nowego buildu.
4. Pobieranie: `downlink` → adres CDN (nie logowany) → plik strumieniowo do `<gog_root>/extras/<pid>/<nazwa>`
   (`.tmp` → `rename`, nazwa przez `safe_rel`), wznawianie Range, MD5 z XML, gdy jest; SHA-256 chunków 1 MiB i
   całego pliku liczone przy zapisie. Plik → `file_objects` + chunki `root_file` (`loc_offset`, `size`).
5. Serwowanie `root_file` w `packages.cpp` (dziś 404): odczyt zakresu, kontrola `size`/`mtime_ns` i SHA-256
   zakresu przed wysłaniem; niezgodność → 404 i `file_objects.state = changed`.
6. Pakiet `gog_extras` `gogx:<pid>`: jedna jednostka `extras`, pliki `extras/<nazwa>`, nowa wersja tylko przy
   innych bajtach indeksu; wykluczone i usunięte z GOG pliki znikają z kolejnej wersji (GC jak dla chunków).
7. Testy szybkie: klasyfikator (tabela przypadków z nazw GogGui), lista → `gog_extras`, pobranie z MD5 i bez,
   zły MD5, wznowienie, `..` w nazwie, serwowanie `root_file` i wykrycie zmiany pliku, brak nowej wersji bez
   zmian; ręczny `[.live][gog][extras]`.

Otwarte z 5a-7: tabele `gog_redist`/`gog_game_redist` nie są wypełniane (pakiety `gogr:*` istnieją tylko jako
wersje) — do uzupełnienia tu albo w 5b.

Czego NIE dotyka: panelu `/admin/extras/{pid}` (5b), przejęcia extras z archiwum GogGui (5b), rozpakowywania
archiwów extras (zip zostaje plikiem), klienta, ROM-ów (`rom_index`, etap 6; `root_file` wspólny).

Decyzje użytkownika: extras jako całe pliki w `<gog_root>/extras/<pid>/` serwowane jako `root_file` (wariant
„chunki w `store/`” odrzucony); u klienta w katalogu gry, podkatalog `extras/` (wariant „osobny katalog” odrzucony).

Próba na żywo (2026-12-08, gra z 9 extras): pliki i XML sum na `gog-cdn-fastly.gog.com` (już na allowliście), XML
sumy 404 dla wszystkich sprawdzonych plików, Range → 206 z `Content-Range`; rozmiary w API zaokrąglone do MiB.
Odstępstwa od planu wynikające z próby i z kodu: MD5 z XML nie jest sprawdzany (brak XML; SHA-256 liczony przy
zapisie), rozmiar pliku z `Content-Range`, rozmiar z API tylko do wykrycia zmiany listy; reguły klasyfikatora w
kodzie (`domain/extras.cpp`, `shortcut:`) zamiast `extras-rules.json`; pierwszy plik extras tworzy wiersz
`library_roots` `gog` wskazujący `<gog_root>` (przejęcie w 5b go uzgodni); GC nie usuwa plików extras, a gdy lista
dodatków się opróżni, poprzednia wersja `gogx:*` zostaje (oba do panelu 5b).

Wykonanie (2026-12-08): migracja 0004 `gog_extra_files`. `ContentStore` — `record_root_file` (obiekt pliku,
ścieżka w korzeniu, chunki `root_file` 1 MiB w jednej transakcji; poprzedni obiekt pod tą ścieżką → `missing`),
`find_chunk`/`open_chunk` dla `root_file` (rozmiar, czas zmiany, SHA-256 zakresu; niezgodność → `invalid`),
`mark_root_file_changed`; `packages.cpp` serwuje `root_file`, a zmieniony plik oznacza `changed` (pod blokadą) i
zwraca 404. `GogStore` — `extras`, `put_extras` (ręczne decyzje zachowane), `reclassify_extra`, `extra_files`,
`put_extra_file`, `keep_extra_files`, tytuł produktu. `domain::classify_extra`, `executable_file`,
`default_decision`. `GogApi::extras` (tylko `downlink` własnego produktu) i `downlink`. `GogIngest` — faza
`extras` po pakiecie gry albo bez nowego buildu: lista i klasyfikacja, jeden plik na krok (Range po 16 MiB do
`.part`, wznowienie z przeliczeniem części, nazwa z adresu CDN przez `safe_rel`, plik wykonywalny → `installer`,
kolizja nazw → prefiks id), na końcu pakiet `gog_extras` `gogx:<pid>` (jednostka `extras`, `extras/<nazwa>`,
katalog i etykieta z indeksu gry). `GogSync::check` kolejkuje `gog_ingest` także przy zmianie listy extras. Testy:
klasyfikator, API extras/downlink, pobranie z pominięciem patcha i instalatora, serwowanie i wykrycie zmiany
pliku, brak nowej wersji przy tej samej liście, wznowienie `.part`, `..` w nazwie z CDN, wyzwolenie z
`gog_check`; ręczny `[.live][gog][extras]`.

### Plan: Etap 5a-7 — zależności GOG (redist) (2026-12-08, zaakceptowany)

Źródło: ADR 0001, ADR 0010 (instalatory redist uruchamia klient przez UAC), ARCHITECTURE §6.1 pkt 5 i §6.4
pkt 3 („redist: `dependencies/repository?generation=2` → pakiety `gogr:*`”), es-manifest-v1 (`requires[]`,
`UnitKind::dependency`, wyrażenie `gogr:`), koncepcja GogGui (`_dependency_manifests`, `_v1_redist_manifest`).
Stan GOG sprawdzony 2026-12-08: publiczne repozytorium zależności (69 pozycji) — instalatory (`executable.path`
pod `__redist/`, np. DirectX, dotNet4, MSVC2017_x64), pliki do katalogu gry (pusta ścieżka, np. DOSBox074_2CS) i
narzędzia Galaxy (`internal: true`, np. ISI, SuspendLauncher); chunki z `open_link` bez logowania. Zmienia /
dodaje:
- **Lista zależności gry:** v2 — `dependencies` z meta buildu; v1 — depoty `redist` z `repository.json` (te same
  id co w v2) z `targetDir`.
- **Repozytorium zależności:** `content-system.gog.com/dependencies/repository?generation=2` →
  `repository_manifest` (CDN) → depoty `dependencyId` → manifest v2 z `…/v2/dependencies/meta/ab/cd/<id>`;
  te same limity i `strip_secrets` co manifesty gier; chunki z adresów `open_link …/dependencies/store/`
  (`gog_chunk` w magazynie GOG, weryfikacja jak w 5a-4).
- **Kształt w pakietach (decyzja niżej):** instalator → osobny pakiet `gogr:<dependencyId>` (EsIndex, jednostka
  `dependency`, wersja `current` jak gra) i wpis w `requires[]` gry; pliki do katalogu gry → jednostka `dependency`
  w EsIndex gry (v1: ścieżki przeniesione pod `targetDir`, jak GogGui).
- **Aktualizacja:** pakiet `gogr:*` dostaje nową wersję tylko, gdy zmieni się manifest zależności; wiele gier
  dzieli jeden pakiet.
- **Testy `fast`:** gra v2 z instalatorem i zależnością plikową, gra v1 z `targetDir`, zależność nieznana w
  repozytorium → błąd zadania, zależność `internal` (decyzja niżej), drugi build gry nie tworzy nowej wersji
  niezmienionego `gogr:*`, ścieżka `..` w manifeście zależności. `[.live][gog][redist]`: repozytorium, manifest i
  chunk jednej zależności.

Decyzje użytkownika: instalator → pakiet `gogr:<id>` w `requires[]`, pliki do katalogu gry → jednostka
`dependency` w pakiecie gry (wariant „wszystko jako `gogr:*`” odrzucony); zależności `internal` (narzędzia Galaxy)
pomijane (wariant „pobierać jak inne” odrzucony). Korekta po teście na żywo (2026-12-08): w repozytorium GOG
wszystkie zależności plikowe (pusta `executable.path`, np. DOSBox) mają `internal: true`, więc pomijane są tylko
`internal` z programem (ISI, SuspendLauncher); `internal` z plikami trafiają do gry jak inne zależności plikowe.
Druga korekta (2026-12-08, lista z testu na żywo): `internal` mają też QuickTime, AdobeAir, Foxit, nGlide,
ScummVM — flaga ignorowana, pomijana jest stała lista narzędzi Galaxy
(`kGalaxyTools`: ISI, SuspendLauncher, language_setup); reszta wymaganych przez grę zależności pobierana.

Czego NIE dotyka: uruchamiania instalatorów (klient, 5c, ADR 0010), extras (5a-8), przejęcia GogGui (5b), klienta.

Wykonanie (2026-12-08): `gog_cdn` — `parse_dependency_repository` (`depots[]`: id z wyrażenia `gogr:`, manifest
32 hex, `internal`, instalator = niepuste `executable.path`, `osBitness`), `move_under` (v1: ścieżki pod
`targetDir`, chyba że już pod nim), `parse_v1_repository` zbiera redist v1 do `meta.dependencies` i
`v1RedistTargets`. `GogApi::dependency_repository` (adres manifestu repozytorium, tylko `https` i ścieżka
`…/v2/dependencies/meta/`) i `dependency_links` (`open_link …/dependencies/store/`); wspólne `endpoints` z
`secure_link`. `GogIngest` — `start` pobiera repozytorium i manifesty zależności (nieznana zależność → błąd
zadania, narzędzia Galaxy z `kGalaxyTools` pominięte), punkt kontrolny `deps`; `load` dodaje jednostkę `dep:<id>` na zależność;
`chunks` pobiera chunki zależności z baz `open_link`, gry z `secure_link`; `finish` — zależność plikowa jako
jednostka `dependency` w `gog:<pid>`, instalator jako pakiet `gog_redist` `gogr:<id>` (nowa wersja tylko przy
innych bajtach indeksu) i wpis w `requires`; wspólne `publish`. Testy: instalator + pliki + internal, drugi build
bez nowej wersji `gogr:*`, nieznana zależność, `..` w manifeście zależności, v1 `targetDir`; ręczny
`[.live][gog][redist]` (repozytorium, manifest MSVC2017_x64, chunk z bazy `open_link`).

### Plan: Etap 5a-6 — gry GOG tylko z buildem v1 (`main.bin`) (2026-12-08, zaakceptowany)

Źródło: ADR 0001 (G1: konwersja v1 wchodzi do 1.0), ARCHITECTURE §6.4 pkt 3 („v1: `main.bin` przez Range, chunki
1 MiB”), es-manifest-v1 §3 („Gra v1: chunki 1 MiB z `main.bin`”), THREAT-MODEL T-50, R5-03; koncepcja z GogGui
(konwersja v1 → v2 podczas archiwizacji). Zmienia / dodaje:
- **Metadane v1:** build z `generation: 1` przestaje być błędem. `repository.json` z pola `link` (zlib, limit
  `kMaxMetaBytes`) zamieniony na `BuildMeta` jak v2: depoty Windows bez `redist`, właściciel = `pid`, gdy jest
  w `gameIDs`, inaczej pierwszy; języki v1 („english”, „polish”…) na kody krótkie tablicą z GogGui (nieznana
  nazwa → małe litery i ostrzeżenie w logu); identyfikator manifestu = MD5 z `gog-cs-v1:<gid>:<timestamp>:<nazwa>`
  (stały między uruchomieniami, ten sam co w archiwum GogGui).
- **Manifest depotu v1:** pliki `path`, `size`, `offset`, `hash` (MD5), `url` (`<gameID>/main.bin`), `support`
  (prefiks `<gameID>/` zdejmowany), katalogi pomijane, pliki puste bez offsetu. Limity R5-03 przed pobraniem:
  liczba plików, rozmiar pliku, zakres `[offset, offset + size)` bez nakładania się plików, pusty plik z
  niepustym MD5 → odrzucenie.
- **Pobieranie `main.bin` (nowa faza `v1` przed `chunks`):** adres z `secure_link` w wariancie v1
  (`type=depot&path=/windows/<timestamp>/` + `main.bin` albo `<gameID>/main.bin`; wariant do potwierdzenia testem
  live na początku kroku), zapytania Range (odpowiedź musi być 206 z pasującym `Content-Range`), sąsiednie małe
  pliki łączone w jedno zapytanie (decyzja niżej), plik cięty na kawałki 1 MiB, każdy kompresowany zlib i
  zapisywany jako chunk GOG (decyzja niżej), MD5 całego pliku porównany z manifestem v1 przed przyjęciem.
  Postęp w pliku pracy po każdej paczce (wznowienie po restarcie nie pobiera gotowych plików). Gotowy depot
  dostaje manifest w kształcie v2 w magazynie; dalej zwykła faza `chunks` i `finish` z 5a-4 (bez pobierania, bo
  wszystkie chunki już są).
- **Allowlista CDN:** host `main.bin` dopisany tylko, jeśli test live pokaże inny niż obecne trzy.
- **Testy `fast`:** syntetyczny `main.bin` w atrapie CDN z obsługą Range: gra v1 → EsIndex i EsManifest z
  chunkami 1 MiB, plik większy niż 1 MiB, plik pusty, plik `support`, zły MD5 pliku → błąd, CDN bez 206 → błąd,
  fałszywe rozmiary i nakładające się offsety (R5-03), wznowienie w połowie, język spoza tablicy.
  `[.live][gog][v1]`: pierwsza posiadana gra tylko z buildem v1 — `repository.json`, manifest, kilka plików z
  `main.bin` z kontrolą MD5.

Decyzje użytkownika: chunki z `main.bin` w magazynie GOG (`gog_chunk`, zlib poziom 6, jak w GogGui; wariant
„zwykły magazyn serwera” odrzucony); sąsiednie pliki odległe o ≤ 256 KiB w jednym zapytaniu Range do 16 MiB
(wariant „jedno zapytanie na plik” odrzucony).

Czego NIE dotyka: redist v1 (`depots[].redist`, `targetDir`) — 5a-7; extras — 5a-8; przejęcia archiwum GogGui
(5b); klienta (EsManifest bez zmian); buildów v2.

Wykonanie (2026-12-08): `gog_cdn` — `parse_v1_repository` (meta v2 z `repository.json`, redist i depoty spoza
Windows pominięte), `parse_v1_manifest` (R5-03: rozmiary, przepełnienie offsetu, nakładające się zakresy, pusty
plik z MD5, `url` tylko `<gameID>/main.bin`), `v1_language`, `v1_manifest_id`, `v1_units` (16 MiB / 256 KiB),
`deflate_chunk`. `GogApi::secure_link_v1` (ścieżka z podpisem + `main.bin` albo `<gameID>/main.bin`; wariant
wybierany próbą 1 bajtu). `GogIngest` — faza `v1`: paczki zapytań Range (tylko 206 z pasującym `Content-Range`),
kawałki 1 MiB jako `gog_chunk`, MD5 pliku sprawdzone, paczka zapisana w `work/<pid>/v1/done-<n>.json`
(wznowienie bez ponownego pobierania), na końcu manifesty depotów w kształcie v2 i dalej faza `chunks` z 5a-4.

### Plan: Etap 5a-5 — kontener małych plików GOG (SFC) (2026-12-08, zaakceptowany)

Źródło: ADR 0016 „Kontener małych plików (SFC, rewizja 2026-11-30)”, ARCHITECTURE §6.4 pkt 3, es-manifest-v1 §3
(„Mały plik z `sfcRef` ma własny chunk `comp: none`”), server-schema.md (lokalizacja `sfc_slice`), THREAT-MODEL 3.4,
R5-03. Zmienia / dodaje:
- **Pobieranie (`GogIngest`):** dla pliku z `sfcRef` serwer nie pobiera jego mikrochunków, tylko chunki kontenera
  `smallFilesContainer` depotu (ADR 0016: około 28% mniej żądań). Kontener = chunki GOG jak każdy inny
  (`gog_chunk`, ta sama weryfikacja), rozpakowany w pamięci z limitem rozmiaru i liczby plików (R5-03).
  Wycinek `[offset, offset + size)` każdego małego pliku sprawdzany przed przyjęciem: mieści się w kontenerze,
  `size` = suma rozmiarów chunków pliku z manifestu i MD5 wycinka = `md5` mikrochunka z manifestu, gdy plik ma
  jeden chunk (pomiar ADR: 28 249 / 28 249 zgodnych). Niezgodność → zachowanie według decyzji niżej.
- **EsManifest:** mały plik ma jeden chunk `{sha256 treści, size, csize = size, comp: none}`; plik pusty bez
  chunków. Klient bez zmian.
- **Lokalizacja `sfc_slice`:** nowa wartość `ChunkLocation`; tabela `sfc_containers(sha256 PK = SHA-256 całego
  rozpakowanego kontenera, size, chunks BLOB = SHA-256 jego chunków po kolei)`; wiersz `chunks` małego pliku:
  `loc_kind = 'sfc_slice'`, nowa kolumna `loc_sfc` (kontener) i istniejąca `loc_offset`. Migracja 0003
  przebudowuje `chunks` (CHECK enumu w SQLite nie da się zmienić w miejscu).
- **Serwowanie:** `find_chunk` / `open_chunk` dla `sfc_slice` składają kontener z jego chunków, trzymają
  rozpakowany w pamięci podręcznej LRU z limitem (decyzja niżej), wycinają, sprawdzają SHA-256 wycinka i wysyłają
  z pamięci (`ChunkFile` dostaje wariant z bajtami w pamięci). Dzierżawa GC obejmuje kontener.
- **GC:** chunk `gog_chunk` kontenera jest żywy, dopóki żywy jest jakikolwiek wycinek z niego; nieużywane wiersze
  `sfc_slice` i `sfc_containers` są usuwane (pliki w `<gog_root>` tylko przez chunki kontenera).
- **Testy `fast`:** gra z plikami w SFC (mikrochunki nie są pobierane), plik z `sfcRef` bez mikrochunków, wycinek
  poza kontenerem, niezgodny MD5 wycinka, kontener z fałszywym rozmiarem i ponad limit wpisów (R5-03),
  serwowanie wycinka z kontrolą SHA-256, pamięć podręczna nie rośnie ponad limit, GC kontenera. `[.live][ingest]`
  dostaje sprawdzenie wycinków SFC pierwszego depotu z kontenerem.

Decyzje użytkownika: pamięć podręczna rozpakowanych kontenerów do 1 GiB (około 100 kontenerów; warianty 64 MiB
i 256 MiB odrzucone); wycinek niezgodny z manifestem → ten jeden plik dostaje swoje mikrochunki z CDN jak w 5a-4,
pobieranie gry trwa dalej (wariant „przerwij pobieranie gry” odrzucony).

Czego NIE dotyka: sprzątania mikrochunków w przejętym archiwum GogGui (5b), weryfikacji w tle (5b), buildów v1
(5a-6), redist (5a-7), extras (5a-8), klienta (bez zmian), allowlisty CDN.

Wykonanie (2026-12-08): `gog_cdn` — `parse_depot_manifest` zwraca pliki i chunki kontenera (`DepotContent`),
plik z `sfcRef` dostaje `SfcRef{offset,size}`; limity R5-03: kontener ≤ `kMaxSfcBytes` (256 MiB), ≤ `kMaxSfcFiles`
(200 000) małych plików, wycinek w granicach kontenera; `slice_matches` porównuje MD5 mikrochunków z wycinkiem.
`GogIngest` — wspólne `ensure` (baza → plik w magazynie → CDN), kontenery paczki składane bez blokady, zgodne
wycinki zapisywane przez `ContentStore::record_sfc`, niezgodne pobierają mikrochunki (log na stderr; bez
mikrochunków błąd zadania); `files.bin` ma rekordy 33 B (rodzaj + SHA-256). `ContentStore` — `sfc_slice` w
`find_chunk` / `open_chunk` / `read_chunk_data` (strumień z pamięci, SHA-256 wycinka), `SfcCache` LRU 1 GiB, GC
trzyma chunki kontenerów żywych wycinków i usuwa osierocone `sfc_containers`. Migracja 0003 (`kontener_sfc`).
Przy okazji naprawione z 5a-4: `packages.cpp` odrzucał każdą lokalizację poza `store`, więc chunki GOG nie były
wysyłane klientowi; teraz odrzucany jest tylko `root_file` (5a-8 i Etap 6).

### Plan: Etap 5a-4 — pobieranie gier GOG v2 (GogIngest) (2026-12-08, zaakceptowany)

Źródło: ADR 0001, ADR 0016 („Lokalizacja chunka”, układ magazynu GOG), ARCHITECTURE §6.4 pkt 3–5,
es-manifest-v1 §3–5 i §8, server-schema.md (`chunks`, `chunk_md5c`), THREAT-MODEL T-47, T-50, T-52, T-56,
R5-02, R5-03, R5-05, R5-06. Zmienia / dodaje:
- **Magazyn GOG serwera (`<gog_root>`):** katalog ze znacznikiem `archive.json` `{"format":"es-server-gog-store",
  "version":1}`; chunki pod `chunks/<ab>/<cd>/<md5c>` (bloby zlib jak z CDN), surowe manifesty depotów pod
  `manifests/depot/<ab>/<cd>/<id>.json` po `strip_secrets` (do wznowienia). Bez magazynu pobieranie nie startuje
  (decyzja niżej).
- **`GogIngest` (zadanie `gog_ingest`, jedna gra naraz, `target = pid`), dla buildu w stanie `new`:**
  - meta buildu z adresu `link` z listy buildów (tylko `https://cdn.gog.com/content-system/v2/meta/…`), inflate
    z limitem; depoty Windows gry i **posiadanych** DLC (inne DLC GOG i tak nie wyda); zależności (redist) tylko
    zapisane do 5a-7;
  - manifesty depotów: inflate z limitem 256 MiB (R5-03), `safe_rel`, `strip_secrets` (R5-05), zapis w magazynie;
  - chunki: najpierw `chunk_md5c` po `(md5c, csize, size)` (T-47, R5-06), potem plik w magazynie bez wiersza
    (sprawdzony jak pobrany), na końcu CDN: `secure_link` (`content-system.gog.com/products/{pid}/secure_link`,
    token w nagłówku), host z odpowiedzi tylko z allowlisty, tylko HTTPS (R5-02); pobranie do pliku `.tmp`
    (4 połączenia naraz, 1 gra naraz);
  - weryfikacja każdego chunka: MD5 skompresowanego = `md5c` → inflate z limitem i dokładnym rozmiarem `size`
    → MD5 po dekompresji (gdy znane) → SHA-256; potem `fsync` → `rename` → wiersze `chunks` (`gog_chunk`,
    `comp = zlib`) i `chunk_md5c`;
  - małe pliki z `sfcRef` w 5a-4 przez własne chunki (kontener SFC dopiero w 5a-5);
  - EsManifest na jednostkę (grupa depotów o tym samym kluczu: produkt, języki, bitowość; koncepcja
    `depot_group_key`), SHA-256 każdego pliku liczony z treści chunków, flaga `support`; EsIndex `gog:<pid>`
    (`release.label` = `version_name`, `source` = `gog_build` z `build_id`, `install.dir` z meta) →
    `stage_version` → `commit_version` (stara wersja `retiring` na 24 h); `current_build_id` produktu, stan
    buildu `ingested`;
  - wznawialnie paczkami (punkty kontrolne; chunk z wierszem w bazie to praca zrobiona); błąd → bieżąca wersja
    zostaje, ponowienia po 1 h, 6 h, 24 h; 401 → jak w 5a-3.
- **`gog_check`** kolejkuje `gog_ingest`, gdy wybrany build jest `new`, a magazyn GOG istnieje.
- **`ContentStore`:** serwowanie chunków `gog_chunk` (`find_chunk`, `open_chunk` z `<gog_root>`); GC usuwa
  nieużywane chunki `gog_chunk` i ich pliki z `<gog_root>` (nigdy poza nim).
- **Klient HTTPS GOG:** allowlista o `cdn.gog.com` i hosty CDN z `secure_link` (dokładna lista po teście live).
- **Testy `fast`** z atrapą GOG/CDN: pełne pobranie małej gry z DLC (posiadane / nieposiadane), wznowienie po
  przerwaniu, dedupe po `chunk_md5c` i ten sam `md5c` z innym rozmiarem (R5-06), bomby: manifest 256 MiB + 1,
  chunk z fałszywym `size` (R5-03), zły MD5 i zły host / `http` w `secure_link` (R5-02), `clientSecret`
  w manifeście nie trafia do magazynu ani API (R5-05), ścieżka `..` w manifeście, serwowanie chunka `gog_chunk`
  klientowi, GC. Ręczny `[.live]`: meta, manifesty i kilka pierwszych chunków jednej gry do katalogu
  tymczasowego (skrypt `tools\gog-live-test.ps1`).

Decyzja użytkownika: pobieranie na serwerze rusza dopiero po przejęciu archiwum GogGui (5b), które tworzy magazyn
GOG jedną zmianą nazwy; do tego czasu nowe buildy czekają w stanie `new`, a kod sprawdzają testy i test live do
katalogu tymczasowego (wariant „pobieranie od razu” do `<server_data>\store\gog` odrzucony: przejęcie musiałoby
łączyć dwa magazyny).

Wykonanie (2026-12-08): `es_srv_gog` — `gog_cdn` (formaty v2 bez sieci: dokument zlib albo czysty JSON z limitem,
`strip_secrets` z kluczami GogGui i `clientSecret`, meta, manifest depotu, klucz jednostki `<pid>:<16 hex>`),
`GogIngest` (fazy start → chunki → koniec, stan w `<gog_root>/work/<pid>/`: `meta.json` i `files.bin` z SHA-256
plików), `GogApi::secure_link` (adresy `https`, najpierw fastly; `http` odrzucane), `version_name` i `link` z listy
buildów; `gog_check` kolejkuje `gog_ingest` przy gotowym magazynie. `ContentStore`: `verify_gog_chunk`,
`write_gog_chunk`, `record_gog_chunk`, `find_gog_chunk`, `read_chunk_data`, serwowanie i GC `gog_chunk`;
migracja 0002 = indeks `chunk_md5c(sha256)`. Serwer: `<gog_root>` = `<server_data>\store\gog`, osobny klient
HTTPS dla CDN (bez tokenu, bez limitu 1 żądanie/s na host, 4 połączenia; allowlista `cdn.gog.com`,
`gog-cdn-fastly.gog.com`, `gog-cdn.gcdn.co` — hosty z `secure_link` w teście live 2026-12-08). Testy wspólnie z `fake_gog.hpp` (atrapa wydzielona z testów
5a-3); testy migracji liczą najnowszą wersję zamiast stałej 1. Odstępstwa od planu: ponowienia według wspólnej
reguły zadań (30 s · 2^n, najwyżej 6 h, 8 prób) zamiast 1 h / 6 h / 24 h; zapis chunka przez wspólny zapis
atomowy (`FlushFileBuffers` + `MoveFileEx`) zamiast osobnego `.tmp`; bomba manifestu sprawdzana na tym samym
mechanizmie z małym limitem (stała 256 MiB w kodzie), bez generowania 256 MiB w teście.

Czego NIE dotyka:
- kontenera SFC (5a-5), gier v1 / `main.bin` (5a-6: build v1 zostaje `new` z `last_error`), redist `gogr:*`
  (5a-7), extras (5a-8), opisów (5a-9), ekranów `es-admin` (5a-10);
- przejęcia archiwum GogGui (5b) ani tworzenia magazynu GOG z panelu.

### Plan: Etap 5a-3 — lista gier GOG i harmonogram sprawdzania (GogApi) (2026-12-07, zaakceptowany)

Źródło: ADR 0001 („Zakres i harmonogram”), ARCHITECTURE §6.4 pkt 1–2 i 5, admin-local.yaml (`/admin/gog/sync`,
`/admin/gog/status`, `DELETE /admin/gog/account`), openapi `GogSyncRequest`, `JobsCreated`, T-51, T-52, T-54.
Zmienia / dodaje:
- **`GogApi` (`es_srv_gog`):** żądania GET przez ten sam transport co `GogAuth`, `access_token` tylko w nagłówku
  `Authorization`, nigdy w adresie:
  - `owned()`: `embed.gog.com/user/data/games` → identyfikatory produktów (tylko cyfry, T-54; limit liczby);
  - `product(pid)`: `api.gog.com/products/{pid}?expand=expanded_dlcs` → tytuł, `game_type` (`game`, `dlc`,
    `pack`), identyfikatory DLC gry; 404 = produktu nie ma w API (paczka goodies, wycofany);
  - `builds(pid)`: `content-system.gog.com/products/{pid}/os/windows/builds?generation=2` → buildy (id,
    `generation`, data publikacji, gałąź); wybór: pierwszy bez gałęzi, inaczej pierwszy (koncepcja `_pick_build`);
  - 401 → jedno wymuszone odświeżenie tokenu i powtórka; drugi 401 → `auth_required` i zdarzenie jak w 5a-2;
  - limit rozmiaru odpowiedzi i walidacja pól przed zapisem do bazy.
- **Klient HTTPS GOG w serwerze:** allowlista `auth.gog.com`, `embed.gog.com`, `api.gog.com`,
  `content-system.gog.com`; `min_interval` 1 s na host (T-51), tego limitu nie obchodzi `/admin/gog/sync`.
- **`gog_library_refresh` (co 24 h w `Scheduler`):** zapis w `gog_products`: posiadane → `owned = 1`, nieobecne na
  liście → `owned = 0` (pobrane wersje zostają); nowy produkt dostaje metadane z `product(pid)` (1 żądanie/s,
  wznawialnie z punktem kontrolnym), `kind`, `base_product_id` dla DLC (z listy DLC gry), `check_slot`
  i `next_check_at`.
- **Sloty (T-51):** okres = `gog.check_interval` dni, twarde minimum 1 dzień w kodzie niezależnie od ustawień;
  `check_slot = SHA-256(pid) mod (okres w minutach)`; `next_check_at` = najbliższy moment slotu; zmiana interwału
  przelicza sloty.
- **`gog_check` (jedno zadanie na produkt, `target = pid`, tylko `kind = game`; DLC mają depoty w buildzie gry):**
  zapis buildów w `gog_builds_seen`, `generation`, `last_checked_at`, `next_check_at` + okres; wybrany build inny
  niż `current_build_id` → `gog_builds_seen.state = new` (podejmie go 5a-4; zadanie `gog_ingest` dodaje 5a-4); brak
  buildu Windows → `last_error`, bez ponowień; błąd sieci → ponowienia po 1 h, 6 h, 24 h (§6.4 pkt 5).
- **Takt harmonogramu GOG:** co minutę kolejkuje `gog_check` dla gier z `next_check_at <= now` (bez duplikatów,
  `JobStore::enqueue`); gdy konto nie jest `connected`, nic nie kolejkuje.
- **Panel lokalny:**
  - `POST /admin/gog/sync`: DTO `GogSyncRequest` (walidacja wg openapi), 202 `JobsCreated`; konto niepołączone
    albo `auth_required` → 409 `gog_auth_required`; zadanie tego samego rodzaju i celu już w kolejce → jego id;
    `product_ids` spoza posiadanych gier → 422;
  - `GET /admin/gog/status`: `last_library_refresh_at` (ostatnie zakończone odświeżenie) i `next_check_at`
    (najbliższy termin);
  - `DELETE /admin/gog/account`: zadania GOG w kolejce przechodzą w `cancelled`.
- **Testy `fast`** z atrapą transportu: odświeżenie biblioteki (nowe, zniknięte, DLC z grą bazową, 404),
  wznowienie po przerwaniu, sloty rozłożone w okresie, twarde minimum interwału, wybór buildu (gałąź pomijana, v1
  rozpoznany po `generation`), 401 → odświeżenie → powtórka, drugi 401 → `auth_required`, token tylko
  w nagłówku, `/admin/gog/sync` (409, 422, bez duplikatów), anulowanie przy odłączeniu. Ręczny test `[.live]`:
  lista posiadanych gier i buildy jednej gry z prawdziwego GOG.

Wykonanie: `GogApi` i `GogSync` w `es_srv_gog`; `GogAuth::expire` (wymuszone odświeżenie po 401)
i publiczne `require_auth`; `GogStore` z operacjami na `gog_products` i `gog_builds_seen`; `JobStore::cancel_kind`.
Metadane są wznawialne bez punktów kontrolnych: produkt bez `kind` to praca do zrobienia. Produkt, którego nie ma
w API GOG (404) albo ma niezrozumiałą odpowiedź, dostaje `kind = unavailable`, żeby nie blokował reszty. Takt
przesuwa `next_check_at` w chwili kolejkowania, więc nieudane sprawdzenie nie zapętla się co minutę. `/admin/gog/sync`
dla więcej niż 1000 gier naraz zwraca `limit_exceeded` (`maxItems` kontraktu `JobsCreated`).

Czego NIE dotyka:
- manifestów, chunków i zadania `gog_ingest` (5a-4); nowy build jest tylko zapisany;
- extras i klasyfikatora (5a-8), opisów (5a-9), grafik;
- kolejności zakupów z `getFilteredProducts` (jest w GogGui, nie ma jej w specyfikacji);
- ekranów `es-admin` (5a-10).

### Plan: Etap 5a-2 — logowanie serwera do GOG (GogAuth) (2026-12-07, zaakceptowany)

Źródło: ADR 0001 („Konto i tokeny”), ADR 0019, admin-local.yaml (`/admin/gog/login/start`, `/finish`, `/status`,
`DELETE /admin/gog/account`), events.md (`gog.auth_required`), T-46, R5-01. Zmienia / dodaje:
- **`es_api`:** DTO `GogLoginStart`, `GogLoginFinish`, `GogStatus` z walidacją wg openapi (wzorce `login_id`,
  `redirect_url` tylko `https://embed.gog.com/on_login_success?…`, `code`).
- **Nowa biblioteka `es_srv_gog` (`server/gog`), `GogAuth`:**
  - `start`: losowy `login_id` (22 znaki base64url), ważny 10 min, w pamięci serwera; nowy `start` unieważnia
    poprzedni; `auth_url` = `https://auth.gog.com/auth?client_id=…&redirect_uri=…&response_type=code&layout=client2`
    (bez sekretów);
  - `finish`: zgodny `login_id` (inaczej 404, T-46: ochronę `state` daje `login_id` po stronie serwera, bo GOG nie
    oddaje `state` w adresie końcowym); z `redirect_url` brany tylko parametr `code`; wymiana kodu **POST
    z treścią formularza** do `auth.gog.com/token` przez `PublicHttpsClient` (allowlista `auth.gog.com`);
  - tokeny (`access_token`, `refresh_token`, czas wygaśnięcia, `user_id`) w `SecretStore` pod jedną nazwą,
    zapis atomowy; `gog_account`: `state = connected`, `gog_user_id`;
  - `access_token()` dla dalszych kroków: odświeżenie POST-em na 5 min przed wygaśnięciem, jedno naraz
    (mutex); odmowa GOG (`invalid_grant`, 400/401) → `state = auth_required`, zdarzenie `gog.auth_required`
    do panelu (raz na przejście stanu);
  - `disconnect`: usuwa tokeny, `state = disconnected`.
- **Panel lokalny (`AdminDispatcher`):** trasy `login/start`, `login/finish` (422 przy odrzuconym kodzie, 502 gdy
  GOG niedostępny), `status` (liczniki produktów na razie z bazy, zwykle 0), `DELETE account`. Treść `finish` nie
  trafia do logów ani do `audit_log` (tylko fakt połączenia/odłączenia).
- **Testy `fast`** z atrapą `auth.gog.com` jako funkcją transportu `GogAuth` (zmiana w trakcie: klient HTTPS
  z atrapą TLS ma własne testy w `es_net`, tu sprawdzany jest kształt żądań): pełne logowanie; R5-01 — atrapa
  odrzuca żądanie, gdy `client_secret`, `code` lub `refresh_token` pojawi się w query stringu; zły / wygasły /
  zastąpiony `login_id`; `redirect_url` z innym hostem; odświeżenie przed wygaśnięciem i jedno przy równoczesnych
  wołaniach; `invalid_grant` → `auth_required` + zdarzenie; odłączenie usuwa tokeny; kanarki: tokeny i kod nie
  pojawiają się w odpowiedziach API, `audit_log` ani w logu serwera.

Decyzje użytkownika: `client_id` i `client_secret` aplikacji GOG Galaxy są stałymi w kodzie (publiczny
identyfikator programu; użytkownik serwera nie jest z góry znany i loguje się tylko w przeglądarce; wcześniejszy
wariant „wpisywane w panelu” odrzucony tego samego dnia); jedno konto GOG na serwer; test na prawdziwym GOG
(ręczny `[.live]`, logowanie w przeglądarce robi użytkownik) przed scaleniem.

Wykonanie: `GogStore` (infra, `gog_account` i liczniki `gog_products`); `GogAuth` dostaje transport
(w serwerze `PublicHttpsClient::send`); hub panelu pyta `GogAuth::auth_required()` w takcie i przy połączeniu
panelu. Tokeny po odmowie odświeżenia zostają w sejfie do ponownego logowania albo odłączenia.

Czego NIE dotyka:
- listy gier, harmonogramu i `/admin/gog/sync` (5a-3), pobierania (5a-4+);
- ekranów `es-admin` (5a-10); do tego czasu trasy testowane bezpośrednio przez pipe.

### Plan: Etap 5 — podział na kroki (2026-12-07, zaakceptowany; kolejność 5a → 5b → 5c → 5d)

Źródło: ETAPY §5, ADR 0001, 0010, 0012, 0016, ARCHITECTURE §6.1, §6.4, §6.6, THREAT-MODEL R5-01…R5-12. Każdy krok
to osobny PR z planem do akceptacji użytkownika.
- **5a-1** klient HTTPS do usług zewnętrznych (ten plan, niżej).
- **5a-2** GogAuth: logowanie w panelu lokalnym (start → wklejony adres z `code=` → finish, `state`), tokeny
  w `SecretStore`, odświeżanie przez POST, `gog_account.state`, zdarzenie `gog.auth_required` (R5-01).
- **5a-3** GogApi i harmonogram: `gog_library_refresh` (24 h), sloty `gog_check`, wybór buildu, twarde minimum
  interwału (T-51).
- **5a-4** GogIngest v2: manifesty depotów → EsManifest/EsIndex, chunki z CDN przez `secure_link` do
  `<gog_root>/chunks` (`gog_chunk`, `chunk_md5c`), weryfikacja MD5 → inflate → SHA-256, wersje `staging` →
  `current`, GC (R5-03, R5-05, R5-06).
- **5a-5** SFC (`sfc_slice`, migracja). **5a-6** konwersja v1 (`main.bin` przez Range). **5a-7** redist `gogr:*`.
- **5a-8** extras + `ExtrasClassifier` + korekta w panelu (R5-04, R5-07). **5a-9** opisy „Product Description N”
  (ADR 0012, R5-11).
- **5a-10** ekrany GOG i extras w `es-admin` (wygląd do decyzji użytkownika).
- **5b** przejęcie archiwum GogGui (`gog_adopt`, fazy, ten sam wolumin) i `gog_verify` (R5-08).
- **5c** klient: GogFinalizer (rejestr, redist przez UAC po Authenticode, ADR 0010), wybór zadania, uruchamianie
  gier GOG (R5-10).
- **5d** przegląd bezpieczeństwa Etapu 5 (R5-12); przy okazji R5-09 (opisuje usunięty `es-elevate`) do
  przepisania pod ADR 0010.

### Plan: Etap 5a-1 — klient HTTPS do usług zewnętrznych (2026-12-07, zaakceptowany)

Źródło: ADR 0001 („Sieć wychodząca”), T-52, R5-02, ARCHITECTURE §10 (≤ 1 żądanie/s do API GOG, ≤ 4 połączenia
CDN). Dziś `es_net` łączy się tylko z serwerem EmuStart z przypiętym kluczem. Zmienia / dodaje:
- **`es_net`: `PublicHttpsClient`** (osobna klasa obok `HttpsClient`, wspólny kod HTTP/Beast):
  - TLS 1.2+ z weryfikacją łańcucha i nazwy hosta; zaufane CA z magazynu Windows (`ROOT`, decyzja użytkownika),
    w `es_net` wspólnym z klientem (ADR 0020: pobieranie awaryjne grafik);
  - **allowlista hostów** podawana przez wołającego (dokładna nazwa albo `*.domena`), tylko `https`;
  - **kontrola adresu po DNS:** odrzucone loopback, RFC 1918, link-local, CGNAT 100.64/10, multicast,
    nieokreślony, IPv6 ULA/link-local i IPv4 zmapowane w IPv6; połączenie do sprawdzonego adresu (bez drugiego
    rozwiązywania nazwy, ochrona przed DNS rebinding);
  - przekierowania: ≤ 3, każde ponownie przez allowlistę i kontrolę adresu, nigdy na `http`;
  - limit treści odpowiedzi, limit czasu, nagłówki bez `Authorization` po przekierowaniu na inny host;
  - **limit tempa** na host (np. 1 żądanie/s dla API) i limit równoczesnych połączeń (np. 4 dla CDN),
    ustawiany przez wołającego;
  - `Range` (pod v1 `main.bin` w 5a-6) i odpowiedź strumieniowa do pliku (chunki CDN bez trzymania w pamięci).
- **Testy `fast`** z lokalną atrapą HTTPS (certyfikat testowego CA dodany tylko w teście): host spoza allowlisty,
  `http`, przekierowanie na 127.0.0.1 / 10.x / 192.168.x / [::1] / 169.254.169.254, 4. przekierowanie, zły
  certyfikat, zła nazwa hosta, odpowiedź ponad limit, limit tempa i połączeń, brak `Authorization` po
  przekierowaniu na inny host (R5-02).

Czego NIE dotyka:
- `HttpsClient` z pinem (klient ↔ serwer EmuStart) ani jego testów;
- żadnych wywołań GOG (pierwsze w 5a-2); konfiguracji serwera i panelu.

### Plan: Etap 5-0 — limity dokumentów 256 MiB / 1 mln plików (2026-12-07, zaakceptowany)

Źródło: decyzje użytkownika 2026-12-07 (R4-12, PRZEGLAD-ETAP4 „Otwarte”): manifest do 256 MiB i 1 mln plików,
bez parsera strumieniowego (budżet ~1,5 GB); indeks z tym samym limitem (D1); serwer wysyła manifest z pamięci
jak dotąd (D2). Zmienia / dodaje:
- **`es_manifest`:** `kMaxDocumentBytes` 64 → 256 MiB (manifest i indeks, `parse_canonical`), `kMaxFiles`
  500 tys. → 1 mln, domyślny limit `inflate_document` = `kMaxDocumentBytes`. `kMaxChunks` (4 mln) bez zmian.
- **Serwer `ContentStore`:** odczyt dokumentów z tym samym limitem (zamiast własnej stałej 64 MiB).
  Ryzyko przyjęte (D2): manifest 256 MiB trzymany w pamięci na każde równoczesne pobranie.
- **Klient — znaleziony błąd:** `Session` w UI używa domyślnego `HttpsOptions::max_response_bytes` = 16 MiB, więc
  chunk do 32 MiB i manifest ponad 16 MiB są dziś odrzucane w prawdziwym kliencie (testy ustawiają limit
  ręcznie). Poprawka w jednym miejscu: `Session` podnosi limit odpowiedzi do `kMaxDocumentBytes`. Test: chunk
  32 MiB i manifest ponad 16 MiB przez domyślne opcje.
- **Test `[budget]` R4-12:** manifest blisko 256 MiB, szczyt pamięci przy parsowaniu ≤ 1,5 GB (Release).
  Testy `fast`: dokument 256 MiB + 1 odrzucony (kanoniczny JSON i inflate), 1 mln + 1 plików odrzucone.
- **Dokumenty:** es-manifest-v1 §8, THREAT-MODEL (T-42, T-50, R4-12, R5-03), ARCHITECTURE §6, PRZEGLAD-ETAP4.

Czego NIE dotyka:
- parsera (bez wersji strumieniowej) i sposobu wysyłki manifestu przez serwer;
- formatu manifestu, limitu chunka (32 MiB) i liczby chunków;
- GOG ingest (5a) — dostanie gotowe limity.

### Plan: Etap 4h-4 — przegląd bezpieczeństwa Etapu 4 i domknięcie braków R4 (2026-12-07)

Źródło: THREAT-MODEL §„Etap 4” (R4-01…R4-14), T-37, T-38, T-39. Przegląd wymagań pokazał trzy braki w kodzie
klienta; ten krok je zamyka i spisuje stan wszystkich wymagań. Zmienia / dodaje:
- **R4-07 (T-38)**: `no_reparse(dir, ścieżka)` — żaden istniejący składnik od katalogu gier do pliku (z katalogiem
  gry i samym plikiem) nie jest punktem ponownej analizy. Sprawdzane przed każdą operacją na pliku gry: budowa
  (`.es-part`, `.es-new`), podmiana i zmiana nazwy, anulowanie, kroki dziennika aktualizacji (move, case, remove),
  odczyt do weryfikacji, odinstalowanie (najpierw sprawdzenie wszystkich plików, potem usuwanie).
- **R4-01 (T-37)**: chunk z błędnym SHA-256 albo rozmiarem pobierany ponownie do 3 razy z rosnącym odstępem
  (0,2 s, 0,4 s), potem błąd `protocol`; złe bajty nigdy nie trafiają do pliku.
- **R4-13**: `.es-new` będący punktem ponownej analizy → błąd (przez `no_reparse`); zwykły plik o tej nazwie to
  pozostałość przerwanej aktualizacji i jest budowany od zera, jak dotąd.
- **R4-12**: pomiar `[budget]` największego manifestu mieszczącego się w 64 MiB (230 tys. plików). Wynik Release
  +531 MiB; drzewo JSON odczytu zwalniane przed kontrolnym ponownym zapisem → +343 MiB. Wymóg 200 MB zostaje
  otwarty (parser strumieniowy, Etap 5); test pilnuje 384 MiB.
- Testy `fast`: junction jako katalog gry i junction w środku gry przy instalacji, aktualizacji i
  odinstalowaniu (odmowa, plik poza korzeniem nietknięty); zepsuty chunk w magazynie serwera (3 pobrania, plik
  docelowy nie powstaje); `.es-new` jako junction.
- `docs/security/PRZEGLAD-ETAP4.md` (R4-14): R4-01…R4-13 ze stanem i dowodem w testach, rzeczy odłożone.

Czego NIE dotyka:
- serwera (poza wspólnym `es_manifest`: zakres drzewa JSON w `parse_manifest`);
- UI (R4-11: interfejs nie wyświetla jeszcze obrazów z danych — stan opisany w przeglądzie).

### Plan: Etap 4h-3 — strumieniowanie chunków na serwerze i pomiar pamięci (2026-12-07)

Źródło: ARCHITECTURE §5 (serwowanie chunków strumieniowo, bez ładowania pliku do RAM poza buforem 1 MiB),
`shortcut:` w `ContentStore::read_chunk` z Etapu 3, decyzja 2026-12-01 (pomiar w 4h). Zmienia / dodaje:
- **`ContentStore::open_chunk`** zamiast `read_chunk`: otwarty plik chunka po sprawdzeniu rozmiaru (`csize`),
  bez czytania treści; dzierżawa (T-87) żyje razem z plikiem do końca wysyłki.
- **`PackageService::chunk`** zwraca otwarty plik zamiast bajtów; **`Dispatcher::handle`** dostaje opcjonalne
  wyjście `FileSlice` (plik, offset, długość, dzierżawa): trasa `getChunk` z nim podaje tylko nagłówki i
  wycinek (Range jak dotąd), bez niego czyta wycinek do treści (wywołania bez sesji TLS, testy dyspozytora).
- **Sesja TLS** wysyła `FileSlice` po 1 MiB (`buffer_body`), poza blokadą bazy; błąd odczytu w trakcie zamyka
  połączenie (długość już wysłana).
- Test `[budget]` w osobnym procesie serwera (jak R3-19): 8 klientów naraz pobiera chunk 32 MiB, przyrost
  pamięci prywatnej serwera (najwyższy z próbek) ≤ 64 MiB; wynik w `WARN` i w CHANGELOG po CI.
  Wynik lokalnie (Debug): przyrost 9,2 MiB przy 8 × 32 MiB (bez strumienia byłoby ~256 MiB).

Czego NIE dotyka:
- klienta (pobieranie, bitmapa — 4h-2);
- formatu trasy, nagłówków i kodów błędów `getChunk`;
- przeglądu bezpieczeństwa Etapu 4 (4h-4).

### Plan: Etap 4h-2 — równoległa pula pobierania i bitmapa chunków w pliku (2026-12-02)

Reszta 4h dzieli się na 4h-2 (ten plan), 4h-3 (strumieniowanie chunków na serwerze z pomiarem pamięci w osobnym
procesie) i 4h-4 (przegląd bezpieczeństwa Etapu 4). Źródło: ARCHITECTURE §5 (DownloadEngine: `workers` 6 ×
`inflight` 2, pamięć ≤ `workers × inflight × 2 MiB` przy typowych chunkach), §6.1 pkt 4 i 8 (bitmapa chunków zapisywana
co ≤ 1 s, restart wznawia z bitmapy, SHA-256 pliku z treści przed podmianą — T-39), `client-schema.md`
(`job_files.chunk_bitmap`, `tmp_name`). Zmienia / dodaje:
- **`Session` i `HttpsClient`**: bezpieczne dla wielu wątków (token pod muteksem, `preferred_` atomowe); każde
  żądanie i tak ma własne połączenie TLS.
- **`build_file`** (instalacja i aktualizacja, wspólny kod): chunki pliku z serwera pobierane równolegle przez pulę
  `workers` (domyślnie 6, `InstallOptions::workers`), zapis pod offsetem z wielu wątków do jednego `OffsetFile`;
  chunki lokalne bez zmian; pauza i anulowanie sprawdzane przed każdym chunkiem; pierwszy błąd zatrzymuje pulę.
- **Bitmapa chunków** (instalacja): `job_files.chunk_bitmap` i `tmp_name` zapisywane co ≤ 1 s i na końcu przerwania;
  przy wznowieniu `.es-part` z bitmapą nie jest kasowany, a chunki z bitmapy są sprawdzane SHA-256 z pliku
  (T-39) — złe pobierane ponownie; plik gotowy = SHA-256 całości jak dotąd.
- Testy `fast`:
  - pula: plik z wieloma chunkami w kilku wątkach, wynik i postęp jak przy jednym wątku;
  - pauza w środku pliku → wznowienie pobiera tylko brakujące chunki (licznik żądań chunków);
  - zepsuty bajt w `.es-part` w obszarze z bitmapy → chunk pobrany ponownie, plik poprawny;
  - `Session` z wielu wątków naraz.

Czego NIE dotyka:
- serwera;
- bitmapy w aktualizacji (`.es-new` budowany od zera, jak dotąd);
- priorytetów RuntimeProvisioner (6b).

### Plan: Etap 4h-1 — utwardzenie: niestabilne testy, lint QML, przenośność, R3-19 (2026-12-02)

4h dzielę na 4h-1 (ten plan) i 4h-2 (pula pobierania, bitmapa chunków w pliku, przegląd bezpieczeństwa Etapu 4).
Źródło: ETAPY wiersz 4 (testy: lint `textFormat: Text.PlainText`, test przenośności, przeniesienie `<root>`, obcy
`device.bin`), decyzja R3-19 (2026-12-01), uwagi z CI PR #23 i #24. Zmienia / dodaje:
- **`ImageDecoder::ensure_access`**: DACL `es-imgdec.exe` zmieniana tylko, gdy wpisu „ALL APPLICATION PACKAGES” brak.
  Dwa procesy (testy albo pula serwera) nie przepisują już DACL pliku, który drugi właśnie uruchamia — podejrzana
  przyczyna niestabilnego testu z PR #23.
- **Test serwera „przerwane zadanie wraca do kolejki”**: limit czekania 10 s → 60 s (kończy się, gdy krok nastąpi;
  pod ASan na obciążonym runnerze 10 s nie wystarczało, PR #24).
- **Lint QML (`tools/check_qml_text.py`, test `lint.qml_text`)**: każdy `Text` w `client/ui/qml` i `admin/ui/qml`
  ma `textFormat: Text.PlainText` albo stały tekst bez wiązania (dane z serwera nie mogą być interpretowane jako
  rich text, XSS w QML); brakujące miejsca poprawione.
- **Test przenośności (`client/app`, `[fast]`)**: przebieg klienta (rejestracja, synchronizacja, instalacja,
  deinstalacja) przeciw serwerowi w procesie z migawką HKCU (`Software`), `%APPDATA%`, `%LOCALAPPDATA%` i
  `Dokumentów` przed i po — bez nowych wpisów poza `<root>`; `<root>` skopiowany w inne miejsce działa dalej
  (ścieżki w bazie względne, ADR 0014); `device.bin` z innego konta lub zmieniony → `foreign`.
- **R3-19**: test `[budget]` 200 połączeń WebSocket z pomiarem pamięci prywatnej serwera; przy wyniku w budżecie
  (≤ 64 MiB przyrostu) `EventHubOptions::max_total` 128 → 256 (limit na urządzenie 4 bez zmian).
- **Pamięć strumieniowania chunków**: przeniesiona do 4h-2 — w jednym procesie z klientem pomiar mierzyłby bufory
  klienta (całe odpowiedzi), nie serwera; potrzebny osobny proces `es-server`.

Czego NIE dotyka:
- puli pobierania i bitmapy chunków (4h-2);
- API i schematów.

### Plan: Etap 4g-2 — panel `es-admin` w QML (2026-12-02)

Decyzja użytkownika (2026-12-02): panel boczny z sekcjami i tabele z akcjami (jak pulpit klienta), postęp na żywo
z `/admin/events`; `es-admin.exe` dostaje okno, CLI zostaje jako `es-admin-cli.exe`. Źródło:
`docs/api/admin-local.yaml` (trasy obsługiwane przez serwer od etapu 3), ADR 0019 (pipe, ten sam użytkownik
Windows), `docs/brand-guidelines.md`. Zmienia / dodaje:
- **`admin/` (`es_admin_core`, bez Qt)**: `AdminClient` nad `PipeClient`:
  - konta (lista, dodanie, wyłączenie/włączenie);
  - kody rejestracji (lista, nowy z linkiem `esn-enroll:`, unieważnienie);
  - zgłoszenia (lista, decyzja);
  - urządzenia (lista, unieważnienie);
  - zadania (lista, uruchomienie `gc`, pauza/wznowienie/anulowanie/ponowienie);
  - ustawienia (lista, zmiana);
  - kanał zdarzeń w osobnym połączeniu.
- **`admin/ui` (moduł QML `EsAdmin`, Qt)**:
  - `AdminState`: modele sekcji, wywołania przez wątek roboczy, zdarzenia → odświeżenie sekcji i postęp zadań;
  - QML: panel boczny (Zgłoszenia z licznikiem, Konta, Kody, Urządzenia, Zadania, Ustawienia), tabela sekcji z
    przyciskami akcji, pasek stanu (połączenie, postęp zadań);
  - motyw: `Theme` i czcionki z `es_ui` (bez kopii);
  - tylko pulpit, mysz i klawiatura;
  - hasło przy dodawaniu konta: pole maskowane, nigdy w logach.
- **Programy**: `es-admin.exe` (okno QML, budowany z klientem, gdy jest Qt) i `es-admin-cli.exe` (dotychczasowy
  CLI bez zmian zachowania).
- Testy:
  - Catch2 `AdminClient` przeciw serwerowi w procesie (konta, kod, zgłoszenie, urządzenie, zadanie, ustawienie,
    zdarzenie);
  - Qt Quick Test: przejście sekcji klawiaturą, licznik zgłoszeń, akcja ZEZWÓL wywołuje decyzję.

Czego NIE dotyka:
- serwera;
- ekranów GOG, bibliotek, emulatorów, sekretów (trasy bez obsługi po stronie serwera; etapy 5–6);
- klienta gry.

### Plan: Etap 4g-1 — zdarzenia panelu i `/admin/events` po pipe (2026-12-02)

4g dzielę na 4g-1 (ten plan, serwer) i 4g-2 (panel `es-admin` w QML). Źródło: `docs/api/events.md` §4 (odbiorcy,
§4.7 `job.progress`, §4.10 `device.enroll_requested`, §4.11 ping), `docs/api/admin-local.yaml` (`adminOpenEvents`),
ADR 0019 (pipe, kontrole wywołującego). Zmienia / dodaje:
- **`es_api`**: `JobProgressEvent`, `EnrollRequestedEvent` w `EventData` (parsowanie i zapis według events.md).
- **`EventHub`**:
  - odbiorcy „panel” (połączenia pipe) i „admin” (konta `admin` w strefie prywatnej);
  - takt co 250 ms czyta nowe zgłoszenia urządzeń → `device.enroll_requested` do adminów i panelu;
  - postęp zadań (`jobs`) do panelu: ≤ 1 Hz na zadanie, zmiana stanu od razu, stan końcowy zawsze.
- **`PipeServer`**: `GET /api/v1/admin/events` z nagłówkiem upgrade → WebSocket na tym samym pipe po kontroli
  wywołującego; ten sam protokół bez `auth` (ping co 30 s); zajmuje jedną instancję pipe do rozłączenia.
- **`PipeClient::open_events()`**: kanał zdarzeń panelu dla es-admin (odczyt z limitem czasu, tylko odbiór;
  wątek odbioru blokuje w `ws.read`, bo WebSocket buforuje bajty kolejnej ramki i sprawdzanie pipe by ją gubiło).
- **`EventHub`, pierwszy takt**: ogłaszane są zgłoszenia utworzone od startu hubu (wcześniej pomijane, gdy
  powstały przed pierwszym taktem).
- Testy `fast`:
  - zgłoszenie urządzenia bez kodu → `device.enroll_requested` w kanale panelu i u klienta admina;
  - zwykłe konto go nie dostaje;
  - zadanie `gc` → `job.progress` aż do stanu końcowego;
  - ramki `es_api` (round-trip, odrzucenia).

Czego NIE dotyka:
- `gog.auth_required` (logowanie GOG to etap 5a);
- panelu QML (4g-2);
- klienta Qt (zgłoszenia nadal odpytywane co 30 s; przejście na zdarzenie w 4g-2 albo 4h).

### Plan: Etap 4f-2b — ustawienia, zatwierdzanie urządzeń przez admina i pad SDL3 (2026-12-02)

Decyzja użytkownika (2026-12-02): klucze API konta i `/me/secrets` przechodzą do etapu 7 razem z MediaSync
(ETAPY zaktualizowane). Źródło: ARCHITECTURE §5 (pad: SDL3 → `InputRouter`), §6.3 (harmonogram aktualizacji),
§6.8 pkt 3 (zatwierdzanie w kliencie przez konto `admin`, strefa prywatna), SPECIFICATION §11, reguły TV
(`ui-ux-pro-max-extras`). Zmienia / dodaje:
- **Ustawienia (QML + `ClientCore`)**:
  - profil (pulpit / TV), interwał sprawdzania aktualizacji (codziennie / co tydzień), polityka (pytaj /
    automatycznie), w `client.sqlite` (`settings`);
  - przycisk „Sprawdź teraz” (`UpdateScheduler::run_if_due(force)`) z wynikiem w liczbach;
  - harmonogram sprawdza termin co godzinę w tle;
  - wejście: akcja `menu` (F10 albo klawisz Menu, przycisk Start pada), pozycja w panelu bocznym na pulpicie.
- **Zatwierdzanie urządzeń (admin)**:
  - `ClientCore` co 30 s odpytuje `GET /devices/pending` (po 403 przestaje: konto nie jest adminem albo strefa
    publiczna);
  - nakładka z loginem i nazwą urządzenia, ZEZWÓL / ODRZUĆ (`POST /devices/pending/{id}/decision`); fokus
    uwięziony w nakładce.
- **Pad SDL3** (vcpkg `sdl3`, funkcja manifestu `client`, tylko przy budowie klienta):
  - `GamepadInput` na wątku UI zamienia przyciski pada i drążek (próg, powtarzanie) na te same klawisze, które
    obsługuje `Input` (A = Enter, B = Esc, krzyżak / drążek = strzałki, LB/RB = PageUp/PageDown, Start = F10);
  - bez SDL3 klient działa bez pada.
- Testy:
  - Catch2 `es_ui_tests`: mapowanie przycisków i drążka (martwa strefa, powtarzanie);
  - Qt Quick Test: ustawienia samą klawiaturą (zmiana wartości lewo/prawo), nakładka zatwierdzania (fokus,
    decyzja);
  - Catch2 `es_cli_app`: zatwierdzenie zgłoszenia urządzenia z klienta admina przeciw serwerowi w procesie.

Czego NIE dotyka:
- serwera (trasy `/devices/pending` już są);
- kluczy API (etap 7);
- panelu `es-admin` w QML (4g).

### Plan: Etap 4f-2a — rdzeń klienta w UI: rejestracja, synchronizacja, akcje gry i pasek zadań (2026-12-02)

4f-2 dzielę dalej: 4f-2a (ten plan) i 4f-2b (ustawienia, zatwierdzanie urządzeń przez admina, klucze API, pad SDL3).
Źródło: ARCHITECTURE §5 (klient: jeden wątek roboczy dla sieci i bazy, Core → Qt wsadowo co 250 ms, QML nigdy nie
blokuje), §6.1, §6.7, §6.8, SPECIFICATION §11, reguły TV z `ui-ux-pro-max-extras` (opis 8–10 linii).
Zmienia / dodaje:
- **`es_cli_app::GameActions`** (bez Qt, testowane przeciw serwerowi w procesie):
  - szczegóły gry (`GET /games/{id}`);
  - pakiet gry GOG (`gog:<gog_product_id>`; Steam i emulacja w 6a/6b);
  - stan pakietu (brak / instalowanie / zainstalowany), instalacja do `games/<install_dir>` z indeksu;
  - uruchomienie zadania głównego z `goggame-*.info` i wysyłka sesji gry;
  - deinstalacja.
- **`PackageInstaller::install`**: pusty `rel_dir` = `games/<install_dir>` z indeksu.
- **`es_ui::ClientCore`** (wątek roboczy z własnym połączeniem do `client.sqlite`; jedyny piszący):
  - start: `device.bin` → `Session` → synchronizacja biblioteki → kanał zdarzeń co 250 ms;
  - rejestracja kodem z QR/linku (`esn-enroll:`) z loginem i hasłem;
  - polecenia z QML kolejkowane na wątek roboczy;
  - postęp do UI co ≥ 250 ms;
  - anulowanie instalacji flagą.
- **QML**:
  - ekran rejestracji (link/kod, login, hasło, nazwa urządzenia; pulpit i TV, sama klawiatura);
  - szczegóły gry z opisem (TV: 8–10 linii) i przyciskami zależnymi od stanu (ZAINSTALUJ / GRAJ / ODINSTALUJ);
  - pasek zadań z postępem („3,2 z 120 MB”) i anulowaniem.
- Testy:
  - Catch2 `GameActions` (szczegóły, pakiet, instalacja, uruchomienie, sesja, deinstalacja) przeciw `es-server`
    w procesie;
  - Qt Quick Test: formularz rejestracji samą klawiaturą, przyciski szczegółów według stanu.

Czego NIE dotyka:
- serwera;
- Steam i emulacji;
- ustawień, okna zatwierdzania urządzeń, kluczy API, pada SDL3 (4f-2b);
- równoległego pobierania (4h).

### Plan: Etap 4f-1 — warstwa Qt i ekran biblioteki na pulpicie i w TV (2026-12-02)

Decyzje użytkownika (2026-12-02):
- pulpit: panel boczny (źródła i systemy z liczbą gier, pasek zadań na dole) + wirtualizowana siatka okładek,
  szczegóły jako osobny ekran;
- TV: Cover Flow (pozioma karuzela z perspektywą, systemy przełączane bumperami);
- motyw z `docs/brand-guidelines.md` (zatwierdzony 2026-11-30);
- 4f podzielony na 4f-1 (ten plan) i 4f-2 (akcje gry, zadania, ustawienia, rejestracja, zatwierdzanie urządzeń,
  klucze API, pad SDL3).

Źródło: SPECIFICATION §11 (jedno drzewo widoków, dwa profile, TV bez myszy), §12 (wirtualizacja), ARCHITECTURE §5
(klient: QML nigdy nie blokuje), ADR 0014 (przenośność, bez `QStandardPaths`), reguły TV z `ui-ux-pro-max-extras`.
Zmienia / dodaje:
- **`es_cli_infra`**: `LibraryCache::all()` (lista do UI: id, źródło, system, tytuł, rok, posortowana po `sort_title`).
- **`client/ui` (`es_ui`, Qt)**:
  - `LibraryModel` (`QAbstractListModel`): filtr źródła lub systemu i wyszukiwanie po tytule bez wielkości liter;
  - `SourcesModel`: wpisy panelu („Wszystkie”, GOG, Steam, systemy) z liczbą gier;
  - `Profile`: `desktop`/`tv`; w TV kursor ukryty i mysz wyłączona jako sterowanie (§11).
- **QML (`client/qml`)**:
  - `Theme` (singleton z tokenów marki) i czcionki Bungee / Press Start 2P z `assets/brand/fonts` (licencje OFL
    obok w dystrybucji);
  - `LibraryDesktop`: panel boczny, pole wyszukiwania, `GridView` z kafelkami;
  - `LibraryTv`: `PathView` Cover Flow (tylko transform i przezroczystość), pasek systemów, pasek podpowiedzi z
    przyciskami pada, marginesy 5% (overscan), tekst ≥ 24 px przy 1080p skalowany wysokością ekranu bez górnego limitu;
  - `GameDetails`: tytuł, system, rok, przycisk GRAJ (akcje w 4f-2);
  - kafelek okładki: zastępczy (tytuł na Igliwiu), bo grafiki dochodzą w etapie 7.
- **Klawiatura jako pad**: strzałki, Enter = A, Esc/Backspace = B, PageUp/PageDown = LB/RB; ta sama obsługa
  przyjmie pad w 4f-2.
- **`es-client`**: `<root>` = katalog programu, `client.sqlite` z `<root>/data`, `--tv` albo ustawienie `profile`;
  bez bazy pusta biblioteka z komunikatem.
- Testy:
  - Qt Quick Test (offscreen): przejście siatki i karuzeli samą klawiaturą, Enter otwiera szczegóły, Esc wraca,
    LB/RB zmienia system, TV ignoruje kliknięcie myszą, filtr i wyszukiwanie w modelu;
  - zrzuty ekranu 1080p i 4K z pomiarem wielkości tekstu w TV.

Czego NIE dotyka:
- akcji instalacji, aktualizacji i uruchamiania z UI (4f-2);
- pada SDL3 (4f-2);
- grafik i ImageProvider (etap 7);
- panelu `es-admin` w QML (4g);
- serwera.

### Plan: Etap 4e — uruchamianie gry natywnej i sesje gry (2026-12-02)

Decyzja użytkownika (2026-12-02): RuntimeProvisioner i uruchamianie emulatorów przechodzą do 6b, bo zależą od
`/runtime/packages` i RuntimeResolver z 6b (ETAPY zaktualizowane). Źródło: ARCHITECTURE §6.7 (gra GOG, pkt 5),
T-71, T-83, openapi `uploadPlaySessions`, `docs/db/server-schema.md` (`play_sessions`, `user_game_stats`, C-9).
Zmienia / dodaje:
- **`es_cli_infra::launch_process`**:
  - `CreateProcessW` z jawnym `lpApplicationName`, argv cytowanym według reguł `CommandLineToArgvW`, bez powłoki
    i bez podniesienia;
  - proces w Job Object z `BREAKAWAY_OK`; koniec = brak procesów w zadaniu (całe drzewo);
  - bez tytułów okien w logach (T-83).
- **`es_cli_app::Launcher`**:
  - zadania z `goggame-<pid>.info` (`playTasks`: `FileTask`, kategoria `game`, `isPrimary` pierwsze);
  - `exe` musi być w manifeście instalacji pakietu, w jego katalogu, mieć rozszerzenie `.exe`, a na ścieżce nie może
    być punktu ponownej analizy w chwili startu (T-71);
  - sesja gry zapisana lokalnie (`play_sessions`) przy końcu;
  - `upload_sessions()`: `POST /me/sessions` paczkami po 100, oznaczenie przyjętych.
- **Serwer `uploadPlaySessions`**:
  - DTO w `es_api`;
  - walidacja: koniec ≥ start, czas ≤ 7 dni, koniec ≤ teraz + 5 min;
  - idempotencja po (`device_id`, `client_session_id`);
  - `user_game_stats` zmieniane tylko przy nowym wierszu, w tej samej transakcji (C-9).
- Testy `fast`:
  - cytowanie argv sprawdzone przez `CommandLineToArgvW`;
  - pomocniczy program testowy uruchamia potomka i kończy się, a `Launcher` czeka na całe drzewo;
  - `exe` spoza manifestu, bez `.exe`, poza katalogiem i przez junction odrzucone;
  - `goggame-*.info` z kilkoma zadaniami;
  - sesje: wysyłka, powtórka idempotentna, walidacja na serwerze, `user_game_stats` liczony raz.

Czego NIE dotyka:
- emulatorów i RuntimeProvisioner (6b);
- Steam (6a);
- finalizacji GOG i rejestru (5c);
- UI (4f).

### Plan: Etap 4d — sprawdzanie i nakładanie aktualizacji w kliencie (2026-12-02)

Źródło: ARCHITECTURE §6.3 (kroki 1–6), T-39, T-40, `docs/db/client-schema.md` (`update_journal`,
`update_schedule`, `settings`), `docs/spec/enums.md` (`UpdateApplyPolicy`), openapi `checkUpdates` i 410
`version_gone`. Zmienia / dodaje:
- **`es_cli_infra`**:
  - `PackageStore`: lista zainstalowanych (`package_id`, `index_sha256`) i dziennik aktualizacji (`update_journal`:
    `move`, `case`, `remove`, `commit`; stan `pending` → `done`);
  - `UpdateStore`: `update_schedule` i ustawienia `updates.check_interval` (`daily`/`weekly`, domyślnie `daily`) oraz
    `updates.apply_policy` (`auto`/`ask`, domyślnie `ask`).
- **`es_cli_app::PackageInstaller`** (wspólny kod z instalacją, bez kopii):
  - `check()`: `POST /updates/check` paczkami po 1000 → `changed`, `gone`;
  - `update(package_id)`: nowy indeks → zapamiętany wybór → M′ → `diff(M, M′)`;
  - plik nowy albo zmieniony budowany w `<plik>.es-new` (`CREATE_NEW`, T-40) z chunków lokalnych (sprawdzanych
    SHA-256, przy niezgodności z serwera) i z serwera, potem SHA-256 pliku;
  - dopiero potem dziennik w jednej transakcji i podmiany `MoveFileExW(REPLACE_EXISTING)`, zmiany wielkości liter,
    usunięcia (pliki `keep` zostają), zapis M′ i nowego `index_sha256`;
  - `recover()`: dziennik po awarii dokańczany do przodu (ten sam wynik przy powtórzeniu);
  - 410 `version_gone` przy chunku → nowy indeks i plan od nowa (do 2 razy).
- **`es_cli_app::UpdateScheduler`**: termin z interwału ±10% (losowo), `run_if_due(now)`: zaległe → `check()` →
  polityka `auto` nakłada, `ask` zostawia do decyzji; pakiety środowisk (`emulator`, `emu_core`, `bios_set`) zawsze
  `auto`; wynik w `update_schedule.last_result`.
- Testy `fast` przeciw `es-server` w procesie:
  - nowa wersja pakietu: plik zmieniony, nowy, usunięty, zmiana wielkości liter, plik `keep` nietknięty;
  - chunk z lokalnego pliku nie jest pobierany ponownie;
  - awaria po zapisie dziennika → `recover()` kończy aktualizację;
  - 410 po zmianie wersji w trakcie → nowy plan;
  - harmonogram: termin w przedziale ±10%, `ask` nie nakłada, `auto` nakłada.

Czego NIE dotyka:
- serwera (bez zmian w API);
- aktualizacji samego programu klienta (`GET /client/release`, ADR 0015 — etap 5);
- nowej DLC przy `auto_dlc` (ustawienie wchodzi z UI w 4f; wybór zostaje zapamiętany bez zmian);
- równoległego pobierania (4h).

### Plan: Etap 4c — instalacja pakietu, weryfikacja i deinstalacja w kliencie (2026-12-01)

Źródło: ARCHITECTURE §6.1 kroki 2–4, 7–8, T-39, T-40, T-41, T-44, `docs/spec/es-manifest-v1.md` (§6 wybór i
scalanie, §7 diff), `docs/db/client-schema.md`. Zmienia / dodaje:
- **`es_cli_infra`**:
  - `OffsetFileWriter`: plik tworzony `CREATE_NEW` (istniejący plik ani dowiązanie nie zostaną nadpisane, T-40),
    zapis pod offsetem;
  - `sha256_file` strumieniowo;
  - `PackageStore` w bazie klienta: `packages_installed` (stan `installing` → `installed`), zadanie instalacji
    w `jobs`/`job_files` (plik gotowy = `done`), manifest instalacji w `<root>/data/manifests/<sha256>.json`.
- **`es_cli_app::PackageInstaller`**:
  - `install(package_id, rel_dir, Selection)`: indeks (`check_index_package`, T-41) → `select_units` → manifesty
    jednostek sprawdzone hashem (`check_manifest_for_unit`) → `merge_units` → `diff(∅, M)`;
  - sprawdzenie wolnego miejsca (rozmiar + 5%, T-44);
  - chunki z `GET /packages/{pkg}/v/{index}/chunks/{sha}` przez `verify_chunk` (limit rozmiaru i SHA-256) → zapis
    pod offsetem do `<plik>.es-part` → SHA-256 całego pliku → zmiana nazwy na docelową;
  - na końcu `installed` z `index_sha256` i manifestem;
  - restart: pliki `done` sprawdzane SHA-256 z treści (T-39) i pomijane, niedokończone `.es-part` od zera;
  - anulowanie usuwa tylko pliki z planu;
  - `verify(package_id)`: lista plików, których treść nie zgadza się z manifestem;
  - `uninstall(package_id)`: usuwa pliki manifestu (oprócz `keep`) i puste katalogi, potem wpis.
- Testy `fast` przeciw `es-server` w procesie z pakietem opublikowanym przez `ContentStore`:
  - instalacja (plik wielochunkowy, chunk `zlib`, plik pusty);
  - weryfikacja wykrywa zmieniony plik;
  - wznowienie po przerwaniu;
  - deinstalacja (pliki `keep` zostają);
  - katalog spoza `<root>` odrzucony;
  - `OffsetFile` nie otwiera istniejącego pliku.

Czego NIE dotyka:
- serwera (bez zmian w API);
- równoległych workerów DownloadEngine (pobieranie po kolei; pula workerów w 4h razem z pomiarami);
- bitmapy chunków w obrębie pliku (wznowienie ma ziarno pliku);
- finalizacji GOG (skrypty, rejestr, redist — etap 5), aktualizacji (4d), środowisk emulacji (4e) i UI (4f).

### Plan: Etap 4b — wspólne SQLite, baza klienta i LibrarySync (2026-12-01)

Źródło: `docs/db/client-schema.md`, ARCHITECTURE §6.1 (synchronizacja biblioteki), C-8, C-11, `docs/api/events.md`
(`library.delta`, `library.resync_hint`), CLAUDE.md („nie duplikuj logiki między serwerem a klientem”). Zmienia /
dodaje:
- **`libs/db` (`es_db`)**: opakowanie SQLite (`Database`, `Statement`, `Transaction`, `Sql` consteval, R3-17) i
  silnik migracji (wersja w `user_version`, `application_id`, tylko do przodu) przeniesione z `server/infra` bez
  zmian zachowania; `application_id` staje się parametrem. Serwer używa ich przez aliasy w dotychczasowych
  nagłówkach (`es::srv::infra::Database` itd.), więc reszta kodu serwera się nie zmienia. Listy dozwolonych
  plików lintera SQL wskazują nowe ścieżki.
- **`es_cli_infra`**: schemat klienta 0001 z `client-schema.md` (`application_id` „ESC1”, osobny od serwera),
  `open_client_db(<root>)`; `LibraryCache`: zapis stron biblioteki (upsert, usunięcia, `meta.library_rev`) w jednej
  transakcji na stronę, odczyt listy do UI.
- **`es_cli_app::LibrarySync`**: pierwszy sync (migawka po kursorze, strony po 5000), potem delta od
  `library_rev`; `reset = true` → pełny sync od zera; przerwany sync zaczyna od początku migawki (rev zapisywany
  dopiero po ostatniej stronie).
- **`es_net`**: klient WebSocket z tym samym pinem SPKI (`EventsClient`): `Authorization` w żądaniu upgrade,
  odczyt ramek z limitem, `pong` na `ping`.
- **`es_cli_app::LibraryEvents`**: `library.delta` z `rev` ponad lokalny → sync delta; `library.resync_hint` →
  sync; `device.revoked` → stan „unieważnione” (rejestracja od nowa).
- **Serwer, poprawka wyścigu w `EventHub`** (znaleziona testem klienta): pierwszy takt huba tylko zapamiętywał
  `rev`, więc zmiana między `hello` a tym taktem nie szła deltą. Teraz `hello` ustawia punkt startu delt, jeśli
  hub go jeszcze nie ma.
- Testy `fast`: przeciw `es-server` w procesie — pierwszy sync, zmiana gry na serwerze → delta, usunięcie gry,
  `reset` przy `since` spoza dziennika, przerwany sync; zdarzenie `library.delta` przez WebSocket wywołuje sync;
  wspólne SQLite: istniejące testy serwera przechodzą bez zmian.

Czego NIE dotyka:
- modeli Qt i ekranów (4f); pobierania i instalacji (4c+);
- serwera poza przeniesieniem opakowania SQLite (bez zmian w API i schemacie serwera);
- grafik w bazie klienta (`images`, `media_choice`) — zostają w schemacie, wypełnia je MediaSync (etap 7).

### Plan: Etap 4a — `es_net` i rejestracja urządzenia w kliencie przenośnym (2026-12-01)

Podział Etapu 4 (propozycja; każdy krok z osobnym planem do akceptacji):
4a `es_net` + `<root>` + `device.bin` + rejestracja; 4b baza klienta, LibrarySync i kanał zdarzeń;
4c DownloadEngine, OffsetFileWriter, PackageInstaller, verify, uninstall; 4d UpdateScheduler i UpdateApplier
z dziennikiem; 4e RuntimeProvisioner i uruchamianie ogólne; 4f warstwa Qt i ekrany (`es_cli_qt`, `es_ui`);
4g panel `es-admin` w QML i `/admin/events`; 4h integracja z prawdziwym serwerem w CI, test przenośności,
przegląd bezpieczeństwa (w tym otwarte R3-11, R3-19 z Etapu 3).

Źródło: ARCHITECTURE §8 (`es_net`, `es_cli_infra`), ADR 0006 (TLS, pin SPKI), ADR 0007 (lista adresów), ADR 0014
(klient przenośny), THREAT-MODEL T-07, R3-11. Zmienia / dodaje:
- `es_net` (bez Qt i bez logiki biznesowej): klient HTTPS na Asio/Beast/OpenSSL, TLS 1.3, przypięcie SPKI
  (SHA-256 klucza publicznego) zamiast CA; połączenie z niezgodnym pinem kończy się przed wysłaniem
  czegokolwiek (R3-11, także nagłówka `Authorization`); lista adresów serwera próbowana po kolei; limity
  czasu, rozmiaru odpowiedzi i ponowienia z wykładniczym opóźnieniem dla błędów sieci (nie dla 4xx).
- `es_cli_infra`: katalog `<root>` klienta przenośnego (obok programu, bez `QStandardPaths`, bez rejestru) i
  `device.bin` (token urządzenia, `server_id`, pin, adresy) szyfrowany DPAPI bieżącego użytkownika, zapis
  atomowy; obcy `device.bin` (inny użytkownik albo komputer) wykrywany i odrzucany.
- `es_cli_app::Enrollment`: `/info` → rejestracja kodem albo zgłoszenie z odpytywaniem `poll` → `device_token`
  → `access_token` (odnawiany przed wygaśnięciem); pin zapamiętany przy pierwszym połączeniu tylko po
  potwierdzeniu odcisku z kodu (`enroll_uri` zawiera `fp`).
- Testy `fast`: przeciw prawdziwemu `es-server` uruchomionemu w procesie testu (port 0): rejestracja kodem i
  przez zgłoszenie, odnowienie tokenu, niezgodny pin → brak wysłanych bajtów aplikacyjnych, kolejny adres z
  listy po niedostępnym pierwszym, `device.bin` round-trip i odrzucenie zmienionego lub obcego.

Czego NIE dotyka:
- Qt, ekranów i modeli (4f); bazy klienta i synchronizacji (4b); pobierania pakietów (4c+);
- serwera (bez zmian w API).

### Plan: Etap 3 R3-21 — przegląd bezpieczeństwa Etapu 3 (2026-12-01)

Źródło: THREAT-MODEL R3-21 (przegląd ręczny przed zamknięciem etapu). Zmienia / dodaje:
- `docs/security/PRZEGLAD-ETAP3.md`: każde R3 ze stanem i testem, który je pokrywa; przegląd powierzchni ataku
  z Etapu 3; otwarte punkty; wpis w THREAT-MODEL przy R3-21.
- Poprawki znalezisk w tym samym PR:
  - `ContentStore::check_updates` jednym zapytaniem (`json_each`), żeby R3-19 (8 równoległych klientów ≤ 50 ms)
    miało zapas także na runnerze CI;
  - brakujące testy R3-15 (`/updates/check`: 413 i 422) i R3-19 (8 klientów, `[budget]`);
  - niezmiennik `UnlockedHasher` (nie wołać w otwartej transakcji) zapisany przy klasie.

Czego NIE dotyka:
- punktów zależnych od klienta (R3-11 test klienta, R3-19 200 połączeń WS, strumieniowanie): etap 4, opisane
  w dokumencie przeglądu;
- API i schematu.

### Plan: Etap 3e — testy wydajności serwera z kryteriów Etapu 3 (2026-12-01)

Źródło: `docs/plan/ETAPY.md` (Etap 3, kryteria CI), ARCHITECTURE §10 (budżety), ADR 0003 (ChunkSet kontra tabela:
„decyzja po benchmarku w Etapie 3”). Zmienia / dodaje:
- `cmake/EsTargets.cmake`: przypadki Catch2 z tagiem `[budget]` dostają etykietę CTest `perf` (limit 600 s) i nie
  wchodzą do `fast` (istniejące szybkie pomiary `[perf]` w `es_manifest` zostają w `fast`); preset testów `ci-windows-msvc-perf` (Release, tylko `perf`).
- CI: w zadaniu Release krok „Testy wydajności (ctest -L perf)” po testach `fast`, sekwencyjnie (`-j 1`).
- Testy `[perf]` (budżety dla 51 tys. i 100 tys.):
  - pełny sync biblioteki: strony po 5000 z `LibraryService` → `to_json` → `parse_library_page` (strona
    serwera i parsowanie klienta) ≤ 5 s dla 51 tys. i ≤ 10 s dla 100 tys.;
  - `POST /updates/check`: 1000 pakietów ≤ 50 ms na serwerze (`ContentStore::check_updates`);
  - benchmark ChunkSet kontra tabela SQLite `version_chunks` (1 mln chunków: zapis, otwarcie ze sprawdzeniem
    SHA-256, 1 mln wyszukiwań). Wyniki wypisywane w logu testu; budżet: otwarcie i wyszukiwania ChunkSet ≤ 1 s.
- ADR 0003: zapis decyzji z wynikami benchmarku (pomiar lokalny w Release).

Czego NIE dotyka:
- budżetów klienta (zimny start, 60 FPS, RAM — etap 4) i pobierania (etap 4);
- mmap ChunkSetu: wybór zależy od wyniku; zmiana sposobu odczytu, jeśli będzie potrzebna, osobnym krokiem;
- testów `fast` (bez zmian w czasie ich trwania).

### Plan: Etap 3d-2c — zadania i ustawienia w panelu lokalnym (2026-12-01)

Decyzja użytkownika (2026-12-01): `/admin/events` (WebSocket po pipe: `device.enroll_requested`, `job.progress`,
`gog.auth_required`) przechodzi do etapu 4 razem z panelem QML, jedynym odbiorcą zdarzeń push (CLI ich nie
używa). Źródło: admin-local.yaml `/admin/jobs*`, `/admin/settings`, openapi `Job`, `JobPage`, `JobCreate`,
`Settings`, `SettingsView`, `SettingsPatch` (C-17). Zmienia / dodaje:
- `es_api`: DTO `Job`, `JobPage`, `JobCreate`, `SettingsView`, `SettingsPatch` z parserami i `to_json`; tabela
  9 kluczy ustawień z zakresami i wartościami domyślnymi (jedno miejsce reguły).
- `es_srv_infra`:
  - `JobStore`: lista z filtrem stanu i rodzaju, `created_at`/`updated_at` w rekordzie; przejścia `pause`
    (`queued`/`running`/`retry_wait` → `paused`), `resume` (`paused` → `queued`), `retry` (`failed` →
    `queued`, próby od zera); `cancel` już jest. Paczka wstrzymanego w trakcie zadania nie zmienia jego stanu
    (zmiany po paczce działają tylko na `running`);
  - `SettingsStore` na tabeli `settings`: odczyt i zapis kluczy z tabeli `es_api` (zakres sprawdzany także tutaj).
- `es_srv_app::AdminService`:
  - zadania: lista, szczegóły, akcje (niedozwolone przejście → 409, wstrzymanie `gc` w trakcie usuwania → 409);
  - ręczne uruchomienie tylko rodzajów z zarejestrowaną obsługą (dziś `gc`); inne z listy kontraktu →
    `validation_failed` „rodzaj jeszcze niedostępny”; to samo zadanie w kolejce → 200 z istniejącym;
  - ustawienia: wartości i domyślne, zmiana (`null` = domyślna, nieznany klucz → 422), wpis w `audit_log`.
- `AdminDispatcher`: `GET/POST /admin/jobs`, `GET /admin/jobs/{id}`, `POST /admin/jobs/{id}/{action}`,
  `GET/PATCH /admin/settings`.
- `es-admin`: `jobs list|show|run|pause|resume|cancel|retry`, `settings show|set <klucz> <wartość|default>`.
- `docs/plan/ETAPY.md`: zdarzenia panelu w etapie 4.
- Testy `fast`: DTO round-trip i zakresy; przejścia zadań (dozwolone i 409), wstrzymane w trakcie paczki zostaje
  wstrzymane, ponowienie `failed`; uruchomienie `gc` i odmowa rodzaju bez obsługi; ustawienia: domyślne, zmiana,
  powrót do domyślnej, klucz spoza listy i wartość poza zakresem; trasy i polecenia CLI.

Czego NIE dotyka:
- `/admin/events` i zdarzeń panelu (etap 4);
- przeliczania terminów zadań po zmianie interwałów: dziś żaden interwał z ustawień nie steruje `Scheduler`
  (pierwsze zadania okresowe z ustawień: etapy 5–7);
- schematu (tabela `settings` już jest).

### Plan: Etap 3d-2b — `es-admin` jako program konsoli (2026-12-01)

Decyzja użytkownika (2026-12-01): w Etapie 3 `es-admin` to CLI na trasach `/admin/*` z 3d-2a; panel QML na `es_ui`
w etapie 4 (te same trasy). Źródło: ADR 0019 (bez UAC, ten sam użytkownik co serwer, klient sprawdza proces
serwera). Zmienia / dodaje:
- Biblioteka `es_admin_cli` (`admin/`) i cienki `main.cpp`. Bez logiki biznesowej (ARCHITECTURE §8): każde
  polecenie to jedno żądanie HTTP przez `PipeClient`, wynik z DTO `es_api`.
- Polecenia: `users list|add|set|delete`, `codes list|create|revoke`, `requests list|approve|deny`,
  `devices list|revoke`, `secrets list|set|delete`. Opcje globalne `--pipe`, `--server` (oczekiwany obraz
  procesu serwera; domyślnie `es-server.exe` obok `es-admin.exe`) i `--json` (surowa odpowiedź).
- Hasła i wartości sekretów nigdy w argumentach (zostałyby w historii powłoki i liście procesów): czytane z
  konsoli bez echa (dwa razy dla hasła), a bez konsoli — jeden wiersz ze stdin.
- Wynik czytelny: tabela albo jedna linia; błąd serwera (`problem+json`) → komunikat z kodem i kod wyjścia 1, zły
  argument → 2, brak połączenia z serwerem → 3.
- Testy `fast`: każde polecenie daje właściwą metodę, ścieżkę i treść (atrapa transportu); hasło i sekret nie
  trafiają do argumentów ani wyjścia; tabela i błąd z `problem+json`; złe argumenty → kod 2.

Czego NIE dotyka:
- panelu QML (etap 4), zadań, ustawień i zdarzeń (3d-2c);
- tras serwera (bez zmian w kontrakcie).

### Plan: Etap 3d-2a — panel lokalny w serwerze: konta, kody, zgłoszenia, urządzenia, sekrety (2026-12-01)

Decyzja użytkownika (2026-12-01): `es-admin` w Etapie 3 jako program konsoli (krok 3d-2b); panel QML na `es_ui` w
etapie 4. Źródło: ADR 0019, `docs/api/admin-local.yaml` (konta i urządzenia, sekrety), T-08 (pierwszy
administrator w panelu). Zmienia / dodaje:
- `es_api`: DTO panelu `AdminUser`, `AdminUserPage`, `AdminUserCreate`, `AdminUserPatch`, `EnrollCodeCreate`,
  `EnrollCodeCreated`, `EnrollCodeInfo`/`List`, `AdminDevice`, `AdminDevicePage`, `SecretStatusList`, `SecretPut`;
  parser i `to_json` dla każdego (round-trip; CLI użyje drugiej strony).
- `es_srv_infra`:
  - `AccountStore`: lista kont z liczbą urządzeń i `steam_id64`, zmiana roli i `steam_id64`, usunięcie konta,
    lista aktywnych kodów i ich unieważnienie, lista urządzeń wszystkich kont (filtr konta i stanu), liczba
    aktywnych administratorów;
  - `AuditStore`: wpis `audit_log` (`actor = local:<SID>`, akcja, bez wartości sekretów).
- `es_srv_app::AdminService`:
  - konta: tworzenie (także pierwsze, T-08), zmiana roli, hasła, `steam_id64` i blokady, usuwanie. Odebranie roli,
    blokada albo usunięcie ostatniego aktywnego administratora → `conflict`;
  - kody rejestracji z `ttl_s` (60–600 s) i `enroll_uri` (`esn-enroll:?host=…&port=…&code=…&fp=…`), lista,
    unieważnienie;
  - zgłoszenia i decyzje; urządzenia: lista i unieważnienie;
  - sekrety: stan (`set`, bez wartości) i zapis/usunięcie nazw z `SecretName`;
  - każda zmiana stanu → `audit_log`.
- `es_srv_http::AdminDispatcher`: trasy `/api/v1/admin/...` powyższych operacji (limity treści z kontraktu,
  `problem+json`, `Cache-Control: no-store` przy kodzie). Mieszka w `http.cpp` obok `Dispatcher` i używa tych
  samych pomocników odpowiedzi; parsowanie id ze ścieżki wydzielone do jednej funkcji (`parse_id`).
- `es-server`: nasłuch `PipeServer` (`\\.\pipe\es-server-admin`, kontrole ADR 0019 z `admin_ipc`), obsługa pod
  `DbLock`.
- Testy `fast`: DTO round-trip i odrzucenia; pierwsze konto administratora; ostatni administrator chroniony (rola,
  blokada, usunięcie → 409); kod: treść tylko raz, `enroll_uri`, unieważnienie, rejestracja unieważnionym kodem
  się nie udaje; zgłoszenie zatwierdzone przez panel; urządzenie unieważnione; sekret ustawiony bez zwracania
  wartości i z wpisem `audit_log` bez wartości; nieznana trasa `/admin/*` → 404; całość przez prawdziwy pipe w
  `es-server`.

Czego NIE dotyka:
- `es-admin` (3d-2b) ani zadań, ustawień i `/admin/events` (3d-2c);
- `GET /admin/devices/{id}` z raportami instalacji, zadań i Steam (tabele raportów w etapie 4);
- tras GOG, korzeni, DAT, BIOS, emulatorów, opisów i grafik (etapy 5–7);
- stronicowania kursorem: listy kont i urządzeń zwracają do 1000 pozycji, `next_cursor = null`
  (`shortcut:` do czasu, gdy pomiar pokaże potrzebę);
- schematu (bez migracji).

### Plan: Etap 3c-6 — `es-imgdec`: dekodowanie grafik w izolowanym procesie (2026-12-01)

Decyzje użytkownika (2026-12-01): izolacja przez AppContainer bez uprawnień (capabilities) i ACL odczytu dla
ALL APPLICATION PACKAGES na plikach programu. Kodeki z vcpkg jak cała reszta: tryplet `x64-windows-static-md`
linkuje je statycznie do `es-imgdec.exe`, więc ACL dotyczy exe (i ewentualnych DLL obok niego). R3-05 przechodzi do etapu 5a (GogIngest,
`chunk_md5c`); ContentStore już odrzuca chunk o złym SHA-256. Źródło: ADR 0020, THREAT-MODEL T-65, T-66,
ARCHITECTURE §5 (pula ≤ 2 procesy). Zmienia / dodaje:
- vcpkg: `libwebp`, `libpng`, `libjpeg-turbo` (statycznie, tryplet projektu).
- **`es-imgdec.exe`** (`server/helpers/imgdec/`): treść obrazu na stdin, wynik na stdout, bez plików i sieci:
  - limity: ≤ 16 MB wejścia; wymiary czytane z nagłówka **przed** dekodowaniem, ≤ 64 Mpx i ≤ 16384 px na bok;
    formaty PNG, JPEG, WebP rozpoznawane po sygnaturze; animacje (APNG, animowany WebP, GIF) → `unsupported`;
  - wynik zawsze kodowany ponownie do WebP (jakość 90, z kanałem alfa): `orig` = ≤ `--orig-max` px po dłuższym
    boku (domyślnie 2000), `wNNNN` = szerokość NNNN; nigdy powiększanie (wariant szerszy niż źródło jest
    pomijany). Skalowanie `WebPPictureRescale`;
  - odpowiedź: wiersz JSON (wymiary źródła, lista wariantów z wymiarami i długością), potem bajty wariantów;
    błąd → kod wyjścia ≠ 0 i jeden wiersz JSON z kodem (`invalid`, `too_large`, `unsupported`);
  - tryby `--probe-network <host:port>` i `--probe-file <ścieżka>` tylko do testów izolacji (próba połączenia
    lub odczytu; w AppContainer muszą się nie udać).
- **`es_srv_infra::ImageDecoder`** (klient procesu, tylko Windows):
  - profil AppContainer `EmuStart.imgdec` bez capabilities; przed pierwszym użyciem ACL: odczyt i wykonanie dla
    ALL APPLICATION PACKAGES (`S-1-15-2-1`), dopisane do exe i do każdego `*.dll` w jego katalogu, bez
    zastępowania istniejących wpisów;
  - Job Object: 1 proces, limit pamięci (512 MiB), `KILL_ON_JOB_CLOSE`, ograniczenia UI; limit czasu ścienny
    (domyślnie 20 s) → zakończenie zadania;
  - tylko przekazane uchwyty potoków stdin/stdout/stderr (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`);
  - wynik jako `ReencodedImage` (`source_sha256` = SHA-256 wejścia, `mime = image/webp`) gotowy dla
    `MediaStore::add`; odpowiedź procesu sprawdzana (długości, wymiary ≤ limitów, każdy wariant to WebP z
    poprawnym nagłówkiem).
- Testy `fast`: PNG, JPEG i WebP (generowane w teście) → warianty `orig` i `w256`, bez powiększania; nagłówek
  PNG z 20000×20000 → `too_large` bez dekodowania; śmieci → `invalid`; GIF → `unsupported`; izolacja:
  `--probe-network` do nasłuchującego gniazda testu i `--probe-file` do pliku testu kończą się odmową; proces
  zawieszony (`--probe-hang`) zabity po limicie czasu.

Czego NIE dotyka:
- animowanych okładek (WebP/GIF) — etap 7 (`shortcut:` w kodzie: odrzucane jako `unsupported`);
- `media_fetch` i `launchbox_sync` (pobieranie z internetu) — etap 7; `ImageDecoder` jest gotowy do ich użycia;
- klienta i miniatur u klienta (etapy 4 i 7; ten sam `es-imgdec`);
- puli 2 procesów (jeden dekoder naraz wystarcza do czasu `media_fetch`);
- schematu i API.

### Plan: Etap 3c-5b — wolna praca poza blokadą bazy (audyt 2026-12-01 pkt 2) (2026-12-01)

Źródło: `docs/security/AUDYT-2026-12-01.md` pkt 2, ARCHITECTURE §5. Zmienia / dodaje:
- `es_srv_app`: `DbLock` — blokada `db_mutex` jako obiekt z zakresem. Zapamiętuje się w wątku, więc kod niżej
  może ją na chwilę zwolnić (`DbLock::unlocked(f)`: zwalnia, wykonuje `f`, odzyskuje także przy wyjątku). Bez
  aktywnego `DbLock` w wątku `unlocked` po prostu wykonuje `f`, np. w konstruktorach i testach.
- `UnlockedHasher`: dekorator `PasswordHasher`. `hash` i `verify` (Argon2, około 0,7 s) wykonuje bez `db_mutex`.
  Dopiero teraz `LimitedHasher` naprawdę ogranicza równoległe haszowania, bo wcześniej globalna blokada
  przepuszczała tylko jedno naraz.
- `AuthService::enroll`: po weryfikacji hasła (wykonanej już bez blokady) konto jest czytane ponownie. Konto
  wyłączone albo usunięte w trakcie weryfikacji kończy się odmową, a nie nowym urządzeniem.
- Odczyt pliku bez blokady:
  - `getMedia`: `MediaService::read`;
  - `getChunk`: `ContentStore::read_chunk`, chroniony dzierżawą odczytu z 3c-4, więc GC nie usunie pliku.
- `TlsServer::dispatch` i `es-server` (`Server`, zadania w tle) biorą `DbLock` zamiast `lock_guard`.
- CI: krok „Bootstrap vcpkg” ponawiany do 3 razy co 20 s (pobieranie `vcpkg.exe` padało dziś trzy razy na HTTP
  618).
- Testy `fast`: `unlocked` zwalnia muteks (inny wątek go dostaje) i odzyskuje go także po wyjątku; bez `DbLock`
  działa bez blokady; hasher pod `DbLock` weryfikuje bez muteksu; konto wyłączone w trakcie weryfikacji →
  `unauthorized`.

Czego NIE dotyka:
- strumieniowania chunków: chunk (≤ 32 MiB) nadal czytany w całości, ale już poza blokadą. Strumień 1 MiB i limit
  8 chunków w locie zostają oznaczone `shortcut:` do pomiarów R3-21;
- puli połączeń SQLite tylko do odczytu (ARCHITECTURE §5) — jedno połączenie wystarcza po zdjęciu wolnej pracy;
- kanału zdarzeń i sprzątania (bez Argon2 i plików);
- schematu i API.

### Plan: Etap 3c-5a — `es-server`: konfiguracja, złożenie serwera i pętla zadań w tle (2026-12-01)

Decyzja użytkownika (2026-12-01): do końca Etapu 3 plany są realizowane bez osobnej akceptacji każdego kroku.
Źródło: ARCHITECTURE §5 (model wątków), §7 (dane serwera), ADR 0006, ADR 0007 (nasłuchy i strefy), ADR 0016,
audyt 2026-12-01 pkt 3. Zmienia / dodaje:
- Nowa biblioteka `es_srv_main` (`server/main/`) i cienki `main.cpp`:
  - **plik konfiguracyjny** `es-server.json` (ścieżka z `--config`, domyślnie obok programu): `data_dir`
    (bezwzględna, wymagana), `name`, `hosts` (nazwy i adresy dla `Host` i SAN certyfikatu), `private` (lista
    `{address, port}`, adres konkretny, nigdy `0.0.0.0` ani `::`), `public` (`enabled` domyślnie `false`,
    `address`, `port`, `allow_enroll` domyślnie `false`). Parser ścisły: nieznane pole, zły adres albo port,
    względna ścieżka → błąd z polem, bez startu;
  - **złożenie**: `data_dir` z `server.sqlite` (migracje), `secrets.bin`, `tls/` (`CertStore::load_or_create`
    z `hosts`), `store/`, `media/`; `server_id` (16 bajtów z CSPRNG, hex) tworzony raz i trzymany w `settings`
    (`server.id`); `Argon2Hasher` (MODERATE) za `LimitedHasher`; usługi, dyspozytor, hub i `TlsServer`;
  - **sprzątanie**: `TlsServerOptions::maintenance` = `AuthService::purge_expired` (audyt pkt 3);
  - **zadania w tle**: przy starcie `JobStore::recover_running`; wątek wykonawcy (`std::jthread`) w trybie tła
    Windows (`THREAD_MODE_BACKGROUND_BEGIN`). Co sekundę pod `db_mutex`: `Scheduler::tick` (wpis `gc` co 24 h)
    i `JobExecutor::run_one` (obsługa `gc` z 3c-4), muteks zwalniany między paczkami;
  - **zatrzymanie**: Ctrl+C / Ctrl+Break / zamknięcie konsoli → `TlsServer::stop`, koniec wątku zadań, kod 0;
    błąd startu → komunikat na stderr (bez sekretów) i kod ≠ 0.
- Testy `fast`: parser konfiguracji (poprawna, brak `data_dir`, ścieżka względna, `0.0.0.0` w `private`, nieznane
  pole, zły port); start na pustym katalogu tworzy bazę, certyfikat i `server_id`, a drugi start ma ten sam
  `server_id` i pin SPKI; `GET /api/v1/info` przez TLS na `127.0.0.1` z portem 0; zadanie `running` sprzed
  restartu wraca do kolejki; wątek zadań wykonuje zadanie `gc` i kończy się przy zatrzymaniu.

Czego NIE dotyka:
- audytu pkt 2 (Argon2 i odczyt grafiki pod `db_mutex`) i strumieniowania chunków — krok 3c-5b;
- usługi Windows (SCM), instalatora, reguł zapory i UPnP (etap wydania; serwer działa jako program konsoli);
- `DiskGate` i okna nocnego: pierwsze zadanie czytające dysk (`gog_verify`, `rom_index`, etapy 5–6) poda pomiary;
  dziś jedyne zadanie (`gc`) tylko usuwa pliki;
- nasłuchu panelu lokalnego (named pipe) i tras `/admin/*` — krok 3d-2; do tego czasu nie da się założyć konta;
- logowania do pliku (stderr wystarcza do 3d-2);
- schematu i enumów (bez migracji).

### Plan: Etap 3c-4 — GC magazynu z dzierżawami odczytu (2026-12-01)

Źródło: ARCHITECTURE §6.4 pkt 6 (`gc` codziennie, zamrożona lista w dzienniku), server-schema „Pakiety i magazyn
treści” (`gc_runs`, reguły GC), THREAT-MODEL T-87, R3-13 (druga część: GC nie usuwa chunka w trakcie odczytu).
Zmienia / dodaje:
- `es_srv_infra`:
  - `ReadLeases` — licznik dzierżaw odczytu chunków (muteks, RAII `ChunkLease`). `ContentStore::read_chunk` bierze
    dzierżawę na czas odczytu; obiekt dzierżawy można trzymać dłużej (strumień przy spięciu `main`).
  - GC w `ContentStore`, praca w paczkach z punktem kontrolnym:
    1. `retiring` z `retire_after ≤ now` → `retired`;
    2. oznaczenie: żywe = chunki z ChunkSetów wersji `current`, `staging`, `retiring`; żywe manifesty =
       `version_units` tych wersji;
    3. zamrożenie: wiersze `chunks` (`loc_kind = store`) i `manifests` spoza żywych → lista w pliku
       `store/gc/<run_id>.bin`, wiersz `gc_runs` (`phase = frozen`, ścieżka listy); najwyższe
       `package_versions.id` w chwili zamrożenia idzie do punktu kontrolnego zadania;
    4. usuwanie paczkami od pozycji z punktu kontrolnego: najpierw wiersz, potem plik. Pomija chunk z aktywną
       dzierżawą oraz chunk z ChunkSetu wersji dodanej po zamrożeniu (tylko nowe wersje mogą dodać odwołanie; stare
       tylko je tracą). Pominięte wracają w następnym przebiegu;
    5. koniec: pliki indeksów i ChunkSetów wersji `retired` usunięte (wiersze wersji zostają jako historia,
       `revoked_at`), `gc_runs.phase = done`, `finished_at`.
  - GC usuwa tylko w `store/` (lokalizacja `store`); nigdy w korzeniach ROM-ów ani w magazynie GOG (etapy 5–6).
- `es_srv_infra`: `JobStore::any_active(kinds)` — czy trwa zadanie któregoś z rodzajów.
- `es_srv_app`: obsługa zadania `gc` dla `JobExecutor` (`more` po każdej paczce, `done` na końcu; przerwany
  przebieg wznawia się od punktu kontrolnego tej samej zamrożonej listy). GC działa na wyłączność z zapisem
  magazynu (ARCHITECTURE §5): chunki i manifesty przesłane przed utworzeniem wersji nie należą jeszcze do żadnej
  wersji. Dlatego przy aktywnym zadaniu piszącym (`gog_ingest`, `gog_adopt`, `emu_ingest`, `rom_index`,
  `client_release_check`) GC nie zaczyna, a rozpoczęty przebieg kończy się bez dalszych usunięć (następny za dobę).
- Testy `fast`: wygasła `retiring` → `retired` i jej chunki usunięte, chunki `current`/`staging`/niewygasłej
  `retiring` zostają; chunk współdzielony przez starą i bieżącą wersję zostaje; dzierżawa chroni chunk, po jej
  zwolnieniu następny przebieg go usuwa (R3-13); wersja dodana między zamrożeniem a usuwaniem chroni swój chunk;
  aktywne zadanie piszące wstrzymuje GC;
  wznowienie po przerwaniu w połowie listy; manifest bez żywej wersji usunięty.

Czego NIE dotyka:
- osieroconych plików bez wiersza (przerwany zapis): zostają do osobnego przeglądu katalogów (`shortcut:` w kodzie);
- bramki dysku `DiskGate`, trybu tła i harmonogramu `gc` raz na dobę (podłączenie przy spięciu `main`, wpis
  `Scheduler` już jest gotowy);
- magazynu GOG i lokalizacji `gog_chunk`, `root_file`, `sfc_slice` (etapy 5–6);
- strumieniowania chunków (dzierżawa jest gotowa, strumień przy spięciu `main`);
- usuwania wierszy `package_versions` i pakietów;
- schematu i enumów (bez migracji; `gc_runs` już jest).

### Plan: Etap 3c-3 — trasy pakietów, `/updates/check` i `revoke now` (2026-12-01)

Źródło: ADR 0002 (aktualizacje z inicjatywy klienta, 410 `version_gone`), ADR 0003, ADR 0017 (`revoke now`),
openapi `getPackageIndex`, `getManifest`, `getChunk`, `checkUpdates` (C-4, C-20), THREAT-MODEL T-41, T-86, R3-13.
Zmienia / dodaje:
- `es_api`: DTO `UpdateCheckRequest` / `UpdateCheckResponse` (`PackageVersionRef`): parser (1–1000 pozycji,
  poprawne id pakietu i SHA-256, duplikat `package` → `validation_failed`) i `to_json`, round-trip.
  Reguła id pakietu (C-24) przechodzi z `es_manifest` do `es_api` (`valid_package_id`, `package_kind_of`), bez
  wyrażeń regularnych; `es_manifest` używa jej przez `using`, więc reguła jest w jednym miejscu.
- `es_crypto`: `sha256_from_hex` (dokładnie 64 małe znaki hex) — wspólne dla `MediaService`, `PackageService`
  i odczytu ChunkSetu.
- `es_srv_infra` (`ContentStore`):
  - wersja do serwowania: `current` albo `retiring` z `retire_after > now` i bez `revoked_at`; inaczej
    „wersja niedostępna” (→ 410), nieznany pakiet osobno (→ 404);
  - bieżący indeks pakietu i bajty indeksu / manifestu z dysku ze sprawdzeniem SHA-256 (ścieżka zawsze z hasha);
  - manifest dostępny tylko, gdy należy do wersji do serwowania (inaczej 404, bez rozróżnienia);
  - bajty chunka `store` (kontrola `csize`); treść weryfikuje klient (inflate z limitem, SHA-256);
  - `check_updates(items)`: `changed` (inny `index_sha256` wersji `current`) i `gone` (brak pakietu albo
    `current`), bez zapisu;
  - `revoke_now(version_id, now)`: wersja → `retired` z `revoked_at`. Jeśli była `current`, najnowsza
    niewycofana `retiring` wraca do `current`; bez niej pakiet nie ma `current` (`gone`). Jedna transakcja.
- `es_srv_app`: `PackageService` mapuje błędy na `ErrorCode` i trzyma podręczny zbiór otwartych ChunkSetów
  (wersja jest niezmienna; limit liczby wpisów).
- `es_srv_http`, cztery trasy:
  - `GET /packages/{pkg}/index`: ETag i `X-Es-Index-Sha256` = `index_sha256`, 304, `no-cache`, 404 bez
    `current`; id z dwukropkiem także jako `%3A`, dekodowane raz;
  - `GET /manifests/{sha256}`: `immutable`, 304, 404;
  - `GET /packages/{pkg}/v/{index_sha256}/chunks/{sha256}`: 410 `version_gone`, 404 `chunk_not_in_version`,
    404 `not_found`, `X-Es-Chunk-Comp`, `X-Es-Chunk-Size`, `Accept-Ranges`; jeden zakres `Range` → 206 z
    `Content-Range`, zły zakres → 416;
  - `POST /updates/check`: 12 żądań na minutę na urządzenie (jak licznik `getMedia`), `no-store`.
- Testy `fast`: każda trasa (200, 304, 404, 410, 206, 416, 422 duplikatu, 429); R3-13 w części `revoke now`
  (po wycofaniu chunk → 410 od razu, poprzednia wersja znów `current`); manifest spoza wersji do serwowania → 404;
  plik indeksu zmieniony na dysku → błąd, nie podmienione bajty.

Czego NIE dotyka:
- GC, dzierżaw odczytu i przejścia przeterminowanych `retiring` w `retired` (krok 3c-4 razem z drugą częścią
  R3-13);
- strumieniowania: chunk (≤ 32 MiB) czytany do pamięci w całości (`shortcut:` w kodzie, strumień 1 MiB przy
  spięciu `main` razem z audytem pkt 2); `Accept-Encoding: gzip` dla manifestów (opcjonalne w kontrakcie);
- lokalizacji `gog_chunk`, `root_file`, `sfc_slice` (→ 404 `not_found` do etapów 5–6);
- akcji administratora `revoke now` w panelu (`/admin/*` przez pipe, 3d-2) — tu tylko operacja magazynu;
- benchmarku ChunkSet kontra tabela i budżetu 1000 pakietów ≤ 50 ms (CI `perf`, przegląd R3-21);
- schematu i enumów (bez migracji).

### Plan: Etap 3c-2 — Scheduler, ContentStore i ChunkSets (2026-12-01)

Źródło: ADR 0003 (chunk = SHA-256 treści, ChunkSet), ADR 0016, ARCHITECTURE §5 (`Scheduler`: terminy w bazie,
zaległe po restarcie z jitterem) i układ `<server_data>/store/`, server-schema „Pakiety i magazyn treści”. Tabele
`packages`, `package_versions`, `version_units`, `manifests`, `chunks` już są w schemacie 0001. Zmienia / dodaje:
- `es_srv_domain`: termin następnego uruchomienia zadania okresowego (czysta funkcja). Termin to ostatnie
  zakończenie + interwał ±10%. Gdy termin już minął albo zadanie nie biegło nigdy: teraz + losowe przesunięcie
  w oknie rozruchu, więc zaległe zadania nie ruszają naraz. Losowość podaje wywołujący.
- `es_srv_infra`:
  - `JobStore::last_finished(kind, target)` — czas ostatniego zakończenia (`completed`, `failed` albo
    `cancelled`: anulowane zadanie okresowe czeka na następny termin, nie rusza od razu);
  - `ChunkSet`:
    - zapis posortowanych, unikalnych 32-bajtowych SHA-256 chunków wersji do `store/chunksets/<version_id>.bin`
      (zapis atomowy) i zwrot SHA-256 pliku;
    - odczyt ze sprawdzeniem SHA-256, rozmiaru (wielokrotność 32) i posortowania;
    - `contains` przez wyszukiwanie binarne;
  - `ContentStore` (`store/chunks/<aa>/<bb>/<sha256>`, `store/manifests/<aa>/<sha256>.json`,
    `store/indexes/<aa>/<sha256>.json`):
    - `put_chunk`: weryfikacja `verify_chunk` z `es_manifest` (inflate z limitem, SHA-256 treści) przed zapisem,
      wiersz `chunks` z `loc_kind = store`; ten sam chunk drugi raz nic nie zmienia;
    - `put_manifest`: `parse_manifest` (kanoniczny JSON), odmowa, gdy któregoś chunka nie ma w `chunks`;
    - `stage_version`: `parse_index` i `check_index_package`, odmowa, gdy brak któregoś manifestu. Zapisuje
      indeks, `packages` (gdy nowy), `package_versions` w stanie `staging`, `version_units` i ChunkSet wersji
      (SHA-256 pliku w `source_json`);
    - `commit_version`: `staging` → `current`, poprzednia `current` → `retiring` z `retire_after = now + okres
      łaski`, `packages.current_version_id`; jedna transakcja;
    - `find_chunk` (lokalizacja i rozmiary) dla późniejszego serwowania.
  - `es_srv_infra` dostaje zależność `es::manifest` (zlib przez nią).
- `es_srv_app`: `Scheduler` — lista wpisów (`ServerJobKind`, `target`, interwał, priorytet) od wywołującego.
  `tick(now)` dodaje do `JobStore` zadania, których termin minął. Dzięki deduplikacji `enqueue` aktywne zadanie
  nie jest dublowane. Terminy wynikają z `jobs`, bez nowej tabeli.
- Testy `fast`: termin z jitterem w granicach ±10% i rozruch zaległych w oknie; `tick` nie dubluje i respektuje
  interwał; chunk z błędnym SHA-256 i bomba zlib odrzucone; manifest bez chunka i indeks bez manifestu
  odrzucone; `stage` → `commit` → poprzednia wersja `retiring`; ChunkSet: `contains`, duplikaty, plik
  uszkodzony, nieposortowany i o złym rozmiarze odrzucony.

Czego NIE dotyka:
- `/updates/check`, serwowania chunków i dzierżaw, GC i natychmiastowego unieważnienia (`revoke now`) — kolejny krok;
- lokalizacji `gog_chunk`, `root_file`, `sfc_slice` i 48-bajtowych ChunkSetów ROM-ów (etapy 5 i 6);
- benchmarku ChunkSet kontra tabela: plik jest czytany do pamięci, nie mapowany (`shortcut:` w kodzie, decyzja
  po benchmarku z `/updates/check`);
- pętli wątku wykonawcy, trybu tła, liczników dysku, okna nocnego i spięcia z `server/main`;
- czyszczenia starych wierszy `completed` w `jobs`;
- `es-imgdec`, enumów i schematu (bez migracji).

### Plan: Etap 3c-1 — framework zadań w tle z bramką dysku i poprawki audytu 2026-12-01 (2026-12-01)

Decyzje użytkownika (2026-12-01): `es-imgdec` przechodzi z 3b-4c do 3c, razem z `launchbox_sync` i `media_fetch`,
jedynymi jego wywołującymi; audyt `docs/security/AUDYT-2026-12-01.md` wchodzi w tym PR razem z poprawkami. Źródło:
ADR 0016 („Dzielenie macierzy z innymi programami”, „Podział prac”), server-schema `jobs`, `job_checkpoints`, enumy
`ServerJobKind`, `ServerJobState`. Zmienia / dodaje:
- `es_srv_domain` (czysta logika, bez I/O):
  - opóźnienie ponowienia po błędzie (wykładnicze z górnym limitem) i limit prób;
  - `DiskGate` — sterownik AIMD liczby równoległych odczytów (1–8): opóźnienie odczytu powyżej progu względem
    wartości bazowej → połowa odczytów, a na 1 → pauza; poniżej → +1; aktywne transfery klientów → czekaj.
    Wejściem są pomiary, które podaje wywołujący.
- `es_srv_infra`: `JobStore` na `jobs` i `job_checkpoints`:
  - dodanie zadania bez duplikatu: aktywne zadanie tego samego `kind` i `target` jest zwracane, a nie dublowane;
  - pobranie najbliższego zadania do wykonania (`queued` albo `retry_wait` z minionym `next_run_at`, potem
    priorytet), z przejściem w `running` w jednej transakcji;
  - postęp, punkty kontrolne (klucz → wartość), zakończenie, błąd (`retry_wait` z `next_run_at` albo `failed`
    po limicie prób), anulowanie;
  - przy starcie: `running` → `queued`, czyli wznowienie od punktu kontrolnego.
- `es_srv_app`: `JobExecutor` — rejestr obsługi według `ServerJobKind`. `run_one(now)` wykonuje jedną paczkę pracy
  najbliższego zadania. Obsługa zwraca jeden z wyników: koniec, „jest dalej” (wraca do kolejki od punktu
  kontrolnego), błąd przejściowy albo błąd trwały. Wyjątek obsługi = błąd przejściowy, nigdy utrata zadania.
- Poprawki z audytu:
  - pkt 1: `PublicGate::leave` usuwa `rate_[addr]` razem z `per_addr_[addr]`; `AccountStore` kasuje wiersze
    `auth_throttle` z minioną blokadą i oknem;
  - pkt 3: `AuthService::purge_expired` usuwa wygasłe tokeny dostępu i wiersze `auth_throttle`, których blokada
    i okno minęły dawniej niż `max(fail_window_ms, max_block_ms)` (eskalacja blokad zostaje na ten czas);
    `TlsServerOptions::maintenance` woła je co godzinę pod `db_mutex` (podłączenie przy spięciu `es-server`);
  - pkt 4: jedno mapowanie `verb` → `HttpMethod` (`method_of` w `http.hpp`, użyte w `tls_server.cpp`);
  - pkt 5: `Cache-Control: private` w `getMedia`.
- Testy `fast`: zadanie nie jest dublowane; kolejność według `next_run_at` i priorytetu; przejęte `running` wraca do
  kolejki po restarcie z zachowanymi punktami kontrolnymi; `retry_wait` aż do `failed`; anulowanie; wyjątek obsługi;
  AIMD (spadek do pauzy, powolny wzrost, granice 1–8); czyszczenie tokenów i `auth_throttle`; `Cache-Control`.
  Czyszczenie `rate_` bez testu (klasa wewnętrzna `tls_server.cpp`, jedna linia).

Czego NIE dotyka:
- pętli wątku wykonawcy i spięcia z `server/main` (zaślepka zostaje do spięcia `es-server`);
- trybu tła Windows (`THREAD_MODE_BACKGROUND_BEGIN`), liczników dysku Windows i okna nocnego;
- harmonogramu zadań okresowych (Scheduler);
- konkretnych zadań (`gc`, `rom_index`, `gog_verify`), ContentStore, ChunkSets, `/updates/check`;
- audytu pkt 2 (praca pod `db_mutex`; wejdzie przy spięciu `main`);
- enumów i schematu (bez migracji).

### Plan: Etap 3b-4b — magazyn grafik i `GET /media/{sha256}` (2026-12-01)

3b-4 dalej podzielone: 3b-4b (ten PR) — przechowywanie i serwowanie wariantów; 3b-4c — `es-imgdec` (osobny proces
z Job Object, ograniczonym tokenem i bez sieci; dekodowanie i ponowne kodowanie, T-65, T-66) jako jedyny producent
danych dla magazynu. Źródło: openapi `getMedia`, `MediaRef`, server-schema („media”, „media_variants”,
„game_media”), ADR 0020 (rozdzielczości). Zmienia / dodaje:
- `es_api`: DTO `MediaRef`; `GameDetails.media` (≤ 64) zamiast pustej tablicy; parametr `v` trasy `getMedia`.
- `es_srv_domain`: warianty na rodzaj grafiki (okładka, logo, ikona, hero: `orig` ≤ 2000 px; tło i zrzut: `orig`,
  `w1920`, `w3840`) i reguła wymiarów wariantu (nigdy powiększany).
- `es_srv_infra`: `MediaStore` — przyjmuje wyłącznie typ `ReencodedImage` (wynik ponownego kodowania; w 3b-4c tworzy
  go tylko `es-imgdec`), zapisuje pliki wariantów atomowo pod `<server_data>/media/<aa>/<bb>/<sha256>.<ext>` (nazwa
  z hasha bajtów, nie z danych wejściowych), wiersze `media` i `media_variants` w jednej transakcji, deduplikacja po
  SHA-256 oryginału; powiązanie z grą (`game_media`, domyślna grafika rodzaju); odczyt wariantu do serwowania.
- `es_srv_http`: `GET /media/{sha256}?v=` — bajty wariantu (domyślnie `orig`), `Content-Type` z magazynu, ETag =
  SHA-256 zwracanych bajtów, `If-None-Match` → 304 bez czytania pliku, `Cache-Control: public, max-age=31536000,
  immutable`, `X-Content-Type-Options: nosniff`; brak grafiki albo wariantu → 404, zły hash albo wariant → 422;
  ≤ 600 żądań na minutę na urządzenie → 429. Szczegóły gry zawierają grafiki gry (domyślne najpierw).
- Testy `fast`: zapis i deduplikacja, plik poza katalogiem niemożliwy (nazwa tylko z hasha), plik uszkodzony na dysku
  nie jest serwowany (kontrola SHA-256 przy odczycie), 304, 404/422, limit 429, round-trip `MediaRef`.

Czego NIE dotyka: dekodowania i kodowania obrazów (3b-4c), pobierania grafik (`launchbox_sync`, `media_fetch`, 3c),
wyborów per konto i planu grafik (`/me/media-*`, `/devices/me/media`), zdarzenia `media.changed`.

### Plan: Etap 3b-4a — sanityzator opisów i `GET /games/{id}` (2026-12-01)

3b-4 podzielone: 3b-4a (ten PR) — opisy (ADR 0012, T-63, R3-16) i szczegóły gry; 3b-4b — grafiki (ADR 0020,
T-65, T-66: dekodowanie w osobnym procesie, ponowne kodowanie, warianty, `GET /media/{sha256}`). Zmienia / dodaje:
- `es_api`: DTO `DescriptionBlock`/`DescriptionSpan`, `GameDescription`, `GameDetails` (bez `variants` i `me`,
  które przyjdą z ROM-ami i grami na koncie), `to_json` i ścisłe `parse_game_details`, `parse_description_blocks`.
- `es_srv_domain`: sanityzator HTML na tokenizerze (bez wyrażeń regularnych): zostają akapity, nagłówki, elementy
  list, pogrubienie i kursywa; znaczniki spoza listy usuwane z zachowaniem tekstu, zawartość `script`, `style`,
  `template`, `svg`, `math` i podobnych usuwana w całości, komentarze i deklaracje pomijane, encje (nazwane z małej
  tablicy i liczbowe) dekodowane do tekstu, znaki sterujące usuwane, niepoprawny UTF-8 → U+FFFD, białe znaki
  zwijane; limity kontraktu (span ≤ 4096 znaków, ≤ 64 spany w bloku, ≤ 512 bloków) przez podział, nie przez błąd.
  Wykrywanie odwołań `Product Description|Feature NNNNNN` (ADR 0012) bez ich rozwiązywania (GOG, etap 5a).
  Kolejność źródeł: wybór administratora, potem ręczny > GOG > Steam > IGDB > plik lokalny; język z listy
  serwera (domyślnie `pl`, `en`), potem pierwszy dostępny.
- `es_srv_infra`: `GameStore` — metadane (`game_meta`), identyfikatory zewnętrzne (`game_ext_ids`), opisy
  (`descriptions`, `description_choice`): zapis i odczyt.
- `es_srv_app`: `GameService` — zapis opisu (sanityzacja i stan odwołania przy zapisie; `text_raw` zostaje
  w bazie do diagnostyki) i szczegóły gry; `media`, `packages`, `dlcs` puste do kolejnych ścieżek.
- `es_srv_http`: trasa `GET /games/{id}`: ETag = SHA-256 treści, `If-None-Match` → 304, `Cache-Control: no-cache`,
  usunięta lub nieznana gra → 404.
- Testy `fast`: wektory OWASP XSS (R3-16) — w wyniku nie ma znaczników, atrybutów, schematów URL ani tekstu
  skryptów; zagnieżdżenia, niezamknięte znaczniki, encje, limity podziału; round-trip DTO; ETag i 304.

Czego NIE dotyka: rozwiązywania odwołań przez API GOG (5a), pobierania opisów ze Steam i IGDB, panelu z ręcznym
opisem (3d-2), grafik (3b-4b), zdarzenia `game.changed` (pojawi się z pierwszym producentem zmian opisu).

### Plan: Etap 3b-3b — WebSocket `/events` i hub delt biblioteki (2026-12-01)

Źródło: docs/api/events.md (§2 połączenie, §3 ramka, §4.2–4.4, §4.9, §4.11, §5, §6), openapi `openEvents`, ADR 0007.
Zmienia / dodaje:
- `es_api`: ramki zdarzeń `hello`, `auth`, `ping`, `pong`, `library.delta`, `library.resync_hint`, `device.revoked`
  (`to_json`, ścisły `parse_event_frame` z limitem rozmiaru; nieznany `type` rozpoznawalny osobno) i koperta
  `{type, seq, data}` składana z gotowego `data`, żeby hub serializował zdarzenie raz.
- `es_srv_app`: `Principal` niesie `token_expires_at`; `AuthService::device_access` (urządzenie aktywne / unieważnione
  / odmowa) do ponownej kontroli połączeń bez tokenu.
- `es_srv_http`: `Dispatcher::admit_events` — te same kontrole co trasy (Host, `Origin` → 403) plus parametr query →
  400, a nagłówek `Authorization` sprawdzony przed upgrade (401). `FrameQueue` (czysta logika §5: ≤ 64 ramki
  i ≤ 512 KiB, przepełnienie → jedna `resync_hint{queue_overflow}`, dalej pełna → 4009). `EventHub`: rejestr
  połączeń z limitami (≤ 4 na urządzenie, ≤ 128 łącznie → 429 albo 1013, ≤ 16 nieuwierzytelnionych na adres),
  takt 250 ms czytający `change_log` od ostatniego `rev` (jedna delta dla wszystkich, `from_rev` = poprzednia;
  > 500 upserts, > 2000 wierszy albo > 64 KiB → `resync_hint{delta_too_large}`), co 1 s ponowna kontrola każdego
  połączenia (unieważnione urządzenie → `device.revoked` + 4004; konto wyłączone, wylogowanie, token wygasły
  ponad 60 s → 4001). `TlsServer`: upgrade na `/api/v1/events`, uwierzytelnienie nagłówkiem albo ramką `auth`
  w 5 s (brak → 4000, zły token → 4001, inna ramka → 1008), `hello`, odnowienie tokenu (inne urządzenie → 1008),
  `ping` co 30 s (2 bez `pong` → 4008), ramka > 4 KiB → 1009, binarna → 1003, zły JSON → 1002, > 10 ramek/s →
  1008; permessage-deflate wyłączone; zapis stojący > 30 s → 4009. Sesje na strandzie, hub nie czeka na gniazdo.
- Testy `fast`: `FrameQueue` (łączenie, przepełnienie, 4009), ramki (round-trip, odrzucenia), WebSocket przez TLS:
  400/403/401 przed upgrade, `hello` po nagłówku i po `auth`, 4000, 1008, delta po zapisie gry, `resync_hint` dla
  dużej zmiany, `device.revoked` + 4004, 4001 po wylogowaniu, 4008, odnowienie tokenu, limit na urządzenie.

Czego NIE dotyka: `game.changed` i `media.changed` (brak producentów do 3b-4/3c), `job.progress`, `gog.auth_required`
i `device.enroll_requested` oraz kanału `/admin/events` panelu (3d-2), klienta Qt (Etap 4), schematu bazy.

### Plan: Etap 3b-3a — dziennik zmian i `GET /library` (2026-12-01)

3b-3 podzielone: 3b-3a (ten PR) — biblioteka i `change_log` z migawką i deltami po HTTP; 3b-3b — WebSocket
`/events` z hubem delt (takt 250 ms), `hello`, `ping`, `device.revoked`. Źródło: openapi `getLibrary`,
`LibraryItem`, `LibraryPage`; server-schema („Biblioteka”, C-8); events.md §4.2–4.3 (reguły `rev`). Zmienia / dodaje:
- `es_api`: DTO `LibraryItem`, `LibraryPage` (`to_json`, ścisłe `parse_library_page` dla klienta) i
  `parse_library_query` (`since`, `cursor`, `limit` 1–5000, domyślnie 1000; `since` z `cursor` → 400, nieznany
  parametr albo powtórzony → 400, wartość poza zakresem → 422).
- `es_srv_domain`: `Game` i odwzorowanie na `LibraryItem` (maska `games.flags` ↔ `GameFlag[]`); kursor stronicowania
  (`s<rev>-<id>` migawka, `d<rev>` delta; tylko znaki wzorca `Cursor`, ścisły odczyt bez zer wiodących).
- `es_srv_infra`: `LibraryStore` — zapis gry i usunięcie (tombstone) w jednej transakcji z wpisem `change_log`
  (stary wiersz `(entity, entity_id)` usuwany, nowy `rev` z AUTOINCREMENT, `games.rev` = ten `rev`), `server_rev`,
  `library.min_rev` z `settings`, strona migawki po `id` i strona zmian po `rev` (limit + 1 do wykrycia końca).
  Wspólne pomocniki zapytań (`run`, `first_row`, `ES_TRY`) przeniesione z `account_store.cpp` do pliku
  wewnętrznego, bez zmian zachowania.
- `es_srv_app`: `LibraryService::page` — migawka (`rev` z pierwszej strony niesiony w kursorze), delta (`rev` strony
  = największy `rev` w stronie; usunięte w `deletes`), `reset = true` dla `since < min_rev` albo `since > server_rev`.
- `es_srv_http`: trasa `GET /library` w `Dispatcher` (`Cache-Control: no-store`); `Dispatcher` dostaje
  `LibraryService`.
- Testy `fast`: round-trip DTO i odrzucenia, kursory, migawka przez kilka stron z równoległą zmianą (po migawce
  `since` oddaje zmianę), delty z usunięciem, ponowny zapis tej samej gry zostawia jeden wiersz `change_log`,
  reset, trasa przez dyspozytor (400/422/401).

Czego NIE dotyka: WebSocket i hubu (3b-3b), `/games/{id}` z opisami i mediami (3b-4), importu gier (GOG 5a, ROM-y
4), czyszczenia tombstone'ów (zadanie `gc`, 3c), schematu bazy (tabele już są).

### Plan: Etap 3b-2b — transport TLS i certyfikat serwera (2026-11-30)

Źródło: ADR 0006 (TLS 1.3, EC P-256, pin SHA-256 SPKI, klucz w DPAPI), ADR 0007 (dwa nasłuchy, limity strefy
publicznej), THREAT-MODEL R3-11, R3-15, T-12, T-13, T-19. Zmienia / dodaje:
- `es_srv_infra`: `CertStore` — `<server_data>/tls/cert.pem` i `key.bin` (klucz prywatny w DPAPI konta serwera);
  przy braku tworzy klucz EC P-256 i certyfikat z SAN z listy nazw i adresów serwera; podaje SHA-256 SPKI (hex);
  ten sam klucz przy ponownym otwarciu (pin się nie zmienia).
- `es_srv_http`: `TlsServer` (korutyny Boost.Asio, Beast, OpenSSL): tylko TLS 1.3; nasłuchy prywatne (peer spoza
  sieci prywatnej → rozłączenie) i opcjonalny publiczny (≤ 32 połączenia, ≤ 4 na adres, ≤ 10 żądań/s na adres →
  429); czasy: uzgadnianie 10 s, bezczynność 30 s; nagłówek ponad 16 KiB → 431; `Content-Length` ponad limit trasy
  → 413 przed odczytem treści; żądania do `Dispatcher` ze strefą nasłuchu.
- `es_api`: `parse_problem` dopuszcza status 431 dla `limit_exceeded` (jak 415/416 dla `bad_request`).
- Testy `fast`: certyfikat (pin stały po ponownym otwarciu, klucz nie leży jawnie, zmieniony plik odrzucony),
  serwer na loopbacku z klientem sprawdzającym pin SPKI, TLS 1.2 odrzucony, 431, 413, limity strefy publicznej.

Czego NIE dotyka: `es-server` main i konfiguracji (koniec Etapu 3), WS (3b-3), UPnP, zapory Windows.

### Plan: Etap 3b-2a — logika HTTP serwera bez gniazd (2026-11-30)

3b-2 podzielone: 3b-2a (ten PR) — czysta logika żądań; 3b-2b — transport TLS 1.3, certyfikat EC P-256 z pinem SPKI
(`CertStore`), nasłuchy prywatny i publiczny, limity połączeń. Źródło: ADR 0006, 0007, 0019, `openapi.yaml`,
THREAT-MODEL R3-11 (Host, Origin), R3-15 (limity), T-10, T-14, T-15. Zmienia / dodaje:
- `es_srv_http` (nowy target): klasyfikacja adresu peera do strefy prywatnej (loopback, RFC 1918, link-local, ULA,
  Tailscale; IPv4-mapped normalizowany); router z tabeli `routes.hpp` (prefiks `/api/v1`, parametry ścieżki,
  trasy dosłowne przed parametrycznymi, `/admin/*` → 404); dyspozytor: `Host` z listy serwera, `Origin` → 403,
  trasa tylko prywatna ze strefy publicznej → 403, limit treści trasy → 413, treść nie-JSON → 415, `Bearer` przez
  `AuthService::authenticate` (401 z `WWW-Authenticate`), rola `admin` → 403, problem+json; obsługa tras
  `/info` (w strefie publicznej tylko `server_id`, `api`, `zone`, `server_time`), `/devices/enroll` (200/202),
  `/devices/enroll/poll` (zły sekret → 404), `/auth/token`, `/auth/logout`, `/devices`, `/devices/{id}` (tylko własne
  urządzenia), `/devices/pending`, `/devices/pending/{id}/decision`; pozostałe trasy → 404 do czasu ich ścieżek.
- Testy `fast`: strefy, router, kolejność kontroli, przepływ rejestracja → token → `/devices`, 403 strefy publicznej.

Czego NIE dotyka: gniazd, TLS i certyfikatów (3b-2b), WS (3b-3), schematu bazy, kontraktów w `docs/`.

### Plan: Etap 3b-1 — konta, rejestracja urządzeń i tokeny (bez HTTP) (2026-11-30)

Ścieżka 3b podzielona: 3b-1 rdzeń uwierzytelniania (ten PR), 3b-2 serwer HTTPS (TLS z pinem SPKI, strefy sieci,
router z tabeli tras, limity, problem+json), 3b-3 biblioteka i `change_log` z WS deltami, 3b-4 opisy z sanityzatorem
i media. Źródło: ADR 0006, 0018, 0019, THREAT-MODEL T-01…T-06, T-09, R3-06…R3-08 (R3-09 nieaktualne — ADR 0019).
Zmienia / dodaje:
- `es_srv_infra`: `AccountStore` — repozytorium `users`, `devices`, `access_tokens`, `enroll_codes`, `enroll_pending`,
  `auth_throttle` (tylko zapytania z parametrami); operacje jednorazowe (zużycie kodu, wydanie tokenu) atomowe.
- `es_srv_app` (nowy target): `PasswordHasher` (argon2id libsodium `crypto_pwhash_str`, parametry z konfiguracji,
  produkcyjnie MODERATE; semafor ≤ 2 haszowań; atrapa dla nieznanego loginu) i `AuthService`: zakładanie kont
  (tylko panel lokalny), kody rejestracji (13 znaków Crockford base32, 65 bit, 10 min, hash, jednorazowe),
  rejestracja z kodem (urządzenie od razu aktywne) i bez kodu (zgłoszenie 10 min, ≤ 8 na konto, ≤ 32 łącznie,
  `poll_secret` 256 bit), decyzja administratora, `poll` (token wydany raz), `access_token` 1 h, uwierzytelnienie
  żądania bez pamięci podręcznej (R3-07), wylogowanie, unieważnienie urządzenia; limity 20 błędów / 10 min →
  blokada 30 min per adres, per login i per kod, w strefie publicznej podwajana; rejestracja w strefie publicznej
  domyślnie wyłączona; wszystkie błędy uwierzytelnienia jako jedno `unauthorized`; sekrety porównywane `ct_equal`.
- Testy `fast`: R3-06, R3-07, R3-08 (atrapa haszera liczy równoległość), argon2id na niskich parametrach.

Czego NIE dotyka: nasłuchu HTTP/TLS i tras (3b-2), WS (3b-3), panelu (3d-2), schematu bazy (tabele już są).

### Plan: Etap 3c-1 — `SecretStore` (`secrets.bin`) (2026-11-30)

Źródło: ADR 0001 (DPAPI w zakresie konta usługi, zapis atomowy, nigdy w logach ani API), THREAT-MODEL R3-20, T-45,
T-82, ARCHITECTURE §8 (`es_srv_infra`). Pierwszy, samodzielny kawałek ścieżki 3c; odblokowuje sekrety panelu (3d-2)
i tokeny GOG (5a). Zmienia / dodaje:
- `es_srv_infra`: `SecretStore` — plik `secrets.bin` = nagłówek wersji + blob DPAPI (`CryptProtectData`, entropia
  aplikacji, bez UI) z mapą nazwa → wartość; nazwy `[a-z0-9._:-]{1,128}`; zapis atomowy (plik tymczasowy w tym samym
  katalogu, `FlushFileBuffers`, `MoveFileExW` z zastąpieniem i zapisem przez pamięć podręczną); wartości zerowane
  w pamięci po użyciu; brak metody wypisującej wartości.
- Testy `fast` (R3-20): round-trip, zmieniony bajt → odrzucenie, ten sam sekret dwa razy → różne bajty pliku,
  zapis przerwany przed podmianą zostawia poprzedni plik i nie zostawia pliku tymczasowego, plik obcego formatu.

Czego NIE dotyka: tras API i panelu (3d-2), GOG (5a), schematu bazy (`user_secrets` już istnieje).

### Plan: Etap 3d-1 — nasłuch panelu lokalnego po named pipe (2026-11-30)

Źródło: ADR 0019, `docs/api/admin-local.yaml` („Transport i dostęp”), ETAPY wiersz 3 (testy pipe). Ścieżka 3d
podzielona: 3d-1 to transport i bezpieczeństwo; trasy panelu (konta, kody, urządzenia, ustawienia, sekrety)
i ekrany `es-admin` to 3d-2, bo zależą od haseł i kodów z 3b oraz `secrets.bin` z 3c. Zmienia / dodaje:
- `server/admin_ipc` (target `es_srv_admin_ipc`): serwer pipe `\\.\pipe\es-server-admin` — DACL tylko SID konta
  serwera i SYSTEM (plus jawne SID-y z konfiguracji), `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`,
  najwyżej 4 instancje stale nasłuchujące; przy połączeniu `ImpersonateNamedPipeClient` → SID tokenu = SID serwera
  i `GetNamedPipeClientSessionId` = sesja konsoli, inaczej rozłączenie bez odpowiedzi; HTTP/1.1 (Boost.Beast)
  z limitem nagłówków i treści, błędy jako problem+json z `es_api`; dyspozytor tras wstrzykiwany (trasy w 3d-2);
  klient pipe dla `es-admin`: `SECURITY_IDENTIFICATION`, sprawdzenie procesu serwera (`GetNamedPipeServerProcessId`
  → ścieżka obrazu = oczekiwana).
- Testy `fast`: reguły kontroli wywołującego (obcy SID, inna sesja, brak sesji konsoli, SID dodatkowy), DACL, druga
  instancja serwera odrzucona, wymiana żądań in-process, klient odrzuca obcy proces serwera, limity, zatrzymanie.

Czego NIE dotyka: tras `/admin/*` (3d-2), sieciowego API i routera HTTP (3b), `es-admin` poza biblioteką klienta,
schematu bazy, kontraktów w `docs/`.

### Plan: dwa rodzaje składania wielkości liter — ścieżki i nazwy gier (2026-11-30)

Decyzja użytkownika 2026-11-30: pełny case folding (C+F, np. „ß” = „ss”) służy do porównywania nazw gier
(deduplikacja, łączenie wersji z tłumaczeniem); ścieżki w manifestach i na dysku porównuje się prostym (C+S),
jak NTFS. Zmienia:
- `es_common`: `fold_path`/`fold_path_utf8` (proste C+S z `CaseFolding.txt` Unicode 16.0.0, wyjątek „ı” → „i”
  jak w $UpCase NTFS) i `fold_name`/`fold_name_utf8` (pełne C+F, dotychczasowe `fold`); `check_no_case_duplicates`
  na prostym; generator `tools/gen_casefold.py` tworzy obie tabele (prostą z pliku `CaseFolding.txt`).
- `es_manifest::fold_path` na prostym; testy `es_common` i `es_manifest`.
- THREAT-MODEL R2-02 i `es-manifest-v1` §2: opis reguły dla ścieżek.

Czego NIE dotyka: kontraktu API, schematu bazy, serwera, klienta; porównywania nazw gier (powstanie w 6b).

### Plan: Etap 3a — `es_manifest` (2026-11-30)

Źródło: `docs/spec/es-manifest-v1.md` (z limitem chunka 32 MiB), THREAT-MODEL R3-01…R3-04, ARCHITECTURE §8
(`es_manifest`: common, crypto, Boost.JSON, zlib; bez Qt i SQLite). Zmienia / dodaje:
- `libs/manifest` (target `es_manifest`, alias `es::manifest`), wspólny dla serwera i klienta:
  - kanoniczny JSON: zapis (klucze bajtowo, bez białych znaków, escape tylko `"` i `\`, liczby całkowite < 2^53,
    bez `null`) i ścisły odczyt (BOM, duplikat klucza, `-0`, wiodące zero, liczba ≥ 2^53, ułamek, `null`, tekst
    spoza NFC, znak U+0000–U+001F, inna kolejność kluczy albo białe znaki → `non_canonical`; głębokość > 32 →
    `limit_exceeded`; dokument > 64 MiB → `limit_exceeded`); NFC sprawdzane przez `IsNormalizedString` (Windows);
  - EsManifest i EsIndex: typy, odczyt, zapis, budowa z sortowaniem, walidacja (§3, §4, §5, §8, §9): ścieżki
    przez `es_common::safe_rel`, `duplicate_path` i `path_prefix_conflict` po `fold`, ciągłość chunków
    (`chunk_gap`, `chunk_overlap`, `size_mismatch`), limity, wyrażenia id pakietów (C-24); zgodność manifestu
    z wpisem jednostki w indeksie (R3-02);
  - `select_units`, `merge_units` (priorytety §6, `ambiguous_path`), `diff` (§7: `add`, `replace`, `rename_case`,
    `remove`, źródła chunków, `download_set`, `reuse_bytes`) z kanonicznym zapisem planu;
  - inflate z limitem: chunk dokładnie do `size` (`decompression_limit`, `size_mismatch`, dane za końcem
    strumienia, słownik zlib odrzucony), dokument do 64 MiB; weryfikacja SHA-256 chunka (`hash_mismatch`).
- Testy `fast`: R3-01…R3-04, własności P1–P8 na losowych manifestach (stałe ziarna), P9 jako przeniesione przypadki
  `DiffManifests` z GogGui (bez SFC i MD5, §7), wydajność odczytu manifestu rzędu MaSzyny (75 tys. chunków).

Czego NIE dotyka: `es_common` (folding zostaje jak w Etapie 2 — rozbieżność z §2 zgłoszona użytkownikowi),
`es_api`, serwera, klienta, schematu bazy, CI; R3-05 (chunk ze złym SHA-256 poza magazynem) należy do 3c.

### Plan: weryfikacja archiwum GOG w tle — rewizja ADR 0016 (2026-11-30)

Decyzje użytkownika 2026-11-30. Zmienia tylko dokumenty: ADR 0016 (nowa sekcja „Weryfikacja archiwum GOG w tle”:
sumy z manifestu depotu GOG v2, trzy warstwy, bramka dzielenia macierzy z innymi programami serwera, bez własnej
defragmentacji, podział prac 3c/5a/5b), kontener małych plików SFC (pobieranie samego SFC, wycinki `sfc_slice`, sprzątanie mikrochunków po przejęciu — decyzja użytkownika), limit chunka 32 MiB w `es-manifest-v1` i `openapi.yaml` (pomiar archiwum), ADR 0003, ARCHITECTURE.md, `server-schema.md`, THREAT-MODEL R5-03. Czego NIE dotyka: kodu, schematu bazy
(kolumna stanu chunka przyjdzie migracją w ścieżce 3c), kontraktu API.

### Plan: kontrakt — kody błędów walidacji i limit treści GET/DELETE (2026-11-30)

Decyzje użytkownika 2026-11-30. Zmienia:
- `docs/security/THREAT-MODEL.md` (T-23, R3-15): poprawny JSON z błędną wartością (1001 pozycji, zły `sha256`) → 422
  `validation_failed` jak w `openapi.yaml`; 400 zostaje dla uszkodzonego JSON-a; 413 dla treści ponad limit, 431 dla
  nagłówków.
- `docs/api/openapi.yaml`: domyślny `x-es-max-body` zależy od metody — GET i DELETE 0 (żądanie z treścią → 413 przed
  odczytem), pozostałe 65536.
- `libs/api`: `routes.hpp` (limity GET/DELETE = 0, stałe domyślne per metoda), `check_routes.py` (domyślny limit per
  metoda) i ich testy.

Czego NIE dotyka: tras z jawnym `x-es-max-body`, kodu serwera HTTP (powstaje w ścieżce 3b), schematu bazy.

### Plan: Etap 3 — serwer core, podział na PR-y (2026-11-30)

Zaakceptowany przez użytkownika 2026-11-30. Źródło: `docs/plan/ETAPY.md` (wiersz „3. Serwer core”), ADR 0013,
`docs/security/THREAT-MODEL.md` §4 (R3-01…R3-21). Kolejność: PR 3.0, potem ścieżki a‖d, potem b‖c (najwyżej dwie
naraz, osobne worktree i katalogi build). Każdy PR: test-engineer, security-reviewer (obowiązkowo dla b, c, d),
scalenie po zielonym CI; przegląd bezpieczeństwa całego etapu (R3-21) przed jego zamknięciem.
- **3.0 kontrakty i fundament** (ta gałąź, `etap3/kontrakty`) — szczegóły niżej.
- **a** `es_manifest`: kanoniczny JSON, P1–P9, konflikty ścieżek, inflate z limitem (R3-01…05).
- **b** auth, TLS z pinem SPKI, strefy sieci i blokady, router i limity HTTP, WS z deltami, library i `change_log`,
  opisy z sanityzatorem, media (R3-06…12, 14…18).
- **c** ContentStore, ChunkSets, pakiety, `/updates/check`, serwowanie chunków, GC z dzierżawami, `revoke now`,
  Scheduler, JobExecutor, `secrets.bin` (R3-13, 19, 20).
- **d** nasłuch named pipe (ADR 0019), szkielet `es-admin`, `/devices/pending`.

Zasady z wcześniejszych projektów (NotebookLM): dane synchronizowane „zastąp całość” kluczowane urządzeniem (`did`),
nie kontem; WS i synchronizacja tylko deltami; GC raz na przebieg i tylko wśród chunków usuniętych wersji; zapis
częściowy pamięci podręcznej nie zmniejsza jej; „plan = wykonanie” dla `/updates/check`.

### Plan: Etap 3.0 — kontrakty i fundament serwera (2026-11-30)

Zmienia / dodaje:
- `vcpkg.json`: wszystkie zależności Etapu 3 naraz (Boost.Asio, Boost.Beast, Boost.JSON, SQLite3, libsodium, zlib),
  żeby równoległe ścieżki nie zmieniały manifestu i cache vcpkg jednocześnie.
- `es_api`: DTO tras Etapu 3 z `docs/api/openapi.yaml` (Boost.JSON, parsowanie ze ścisłą walidacją i limitami),
  tabela tras (metoda, ścieżka, strefa, wymagane uwierzytelnienie, limity ciała), problem+json, wersja API;
  test zgodności tabeli tras ze ścieżkami `openapi.yaml`.
- `es_srv_infra` (nowy target): opakowanie SQLite (tylko zapytania z parametrami; lint zakazujący składania SQL z
  łańcuchów, R3-17), silnik migracji (tylko do przodu, `PRAGMA user_version`, każda migracja w transakcji, WAL,
  `foreign_keys=ON`), migracja 0001 = pełny schemat z `docs/db/server-schema.md` z `CHECK` generowanymi z X-macro
  enumów.
- `es_srv_domain` (nowy target): szkielet encji kont i urządzeń używanych przez DTO.
- Testy `fast`: migracja pustej bazy, ponowne otwarcie bez zmian, odrzucenie bazy z nowszą wersją, `CHECK` odrzuca
  nieznaną wartość enumu, klucze obce działają, round-trip DTO, odrzucenie nadmiarowych i błędnych pól, tabela tras
  zgodna z `openapi.yaml`.

- Utwardzenie z przeglądu bezpieczeństwa (2026-11-30): `Sql` przyjmuje tylko tablice o stałej zawartości (test
  kompilacji negatywnej), szerszy lint składania SQL, triggery usuwające tokeny przy unieważnieniu urządzenia
  i wyłączeniu konta, `CHECK(length = 32)` dla hashy SHA-256, `NOT NULL` dla czasów i liczników blokad,
  `application_id` bazy i odmowa migracji obcego pliku, odrzucanie nazw `:memory:`/`file:`, nazwy urządzeń bez znaków
  bidi i zerowej szerokości, hasło bez NUL, `-0` i zbyt głęboki JSON odrzucane, testy bez modalnych okien CRT.
  Odstępstwa schematu dopisane do `docs/db/server-schema.md` („Utwardzenie 3.0”).

Czego NIE dotyka: nasłuchu HTTP, auth, TLS, WS, `es_manifest`, ContentStore, named pipe, `es-admin`, klienta Qt,
CI poza tym, czego wymagają nowe zależności vcpkg. Z `docs/` zmienia tylko `server-schema.md` (utwardzenie wyżej);
pozostałe rozbieżności kontraktów zgłaszane użytkownikowi, nie poprawiane po cichu. Rozstrzygnięte 2026-11-30:
limit `POST /updates/check` 256 KB (THREAT-MODEL poprawiony), stan urządzenia bez cache (R3-07, `server-schema.md`).
Otwarte: kody 400/422 w R3-15, limit treści tras GET/DELETE (`openapi.yaml` 65536, przegląd sugeruje 0).

### Plan: identyfikacja wizualna i README (2026-11-30)

Zmienia / dodaje:
- Nazwa: „Lumen” był tylko placeholderem (koliduje z Lumen w Unreal Engine). Decyzja użytkownika: wszędzie
  **EmuStart** — klient „EmuStart”, serwer „EmuStart Server”, panel „EmuStart Admin”. Zmiana w
  `docs/SPECIFICATION.md` §10; dokumenty `docs/etap0/` i ADR 0011 opisują stary produkt Lumen z EmustartNXT i zostają.
- Identyfikacja wizualna: `docs/brand-guidelines.md` (paleta z kontrastami WCAG, typografia, logo, ton, zasady grafik
  i szablon promptów ComfyUI), logo w SVG (`assets/brand/`), tokeny (`assets/design-tokens.json`, `.css`).
- Kierunek (decyzje użytkownika 2026-11-30): akcja salonu gier arcade i radość z grania; paleta „Las nocą” (las tylko
  jako źródło kolorów, nie motyw grafik); znak: joystick w akcji; czcionki Bungee i Press Start 2P (SIL OFL,
  dołączone z licencją w `assets/brand/fonts/`).
- Grafiki z ComfyUI (lokalnie, SDXL Juggernaut XI): tylko grafika nagłówkowa (salon automatów w barwach palety).
  Zdjęcia paneli sterowania odrzucone (model nie oddaje prawdziwego panelu); sekcje README dostają ikony SVG w stylu znaku.
- `README.md` zgodny z identyfikacją; baner README renderowany z HTML (logo, napis, grafika) do PNG.

Czego NIE dotyka: kodu C++, CMake, CI, kontraktów API i schematów baz; starych repozytoriów.

### Plan: Etap 2 — repozytorium i szkielet (2026-11-25) — scalone do `main` (PR #1)

Źródło: `docs/plan/ETAPY.md` (wiersz „2. Repo i szkielet”), `docs/ARCHITECTURE.md` §7–9, ADR 0009 i 0013,
`docs/spec/enums.md`, `docs/security/THREAT-MODEL.md` §4 (Etap 2).

Zmienia / dodaje:
- Build: `CMakeLists.txt`, `CMakePresets.json` (Windows MSVC + Ninja, Linux GCC/Clang; osobne katalogi build per
  preset), `vcpkg.json` z `builtin-baseline`, `vcpkg-configuration.json`, `cmake/` (ostrzeżenia jako błędy,
  sanitizery na Linux, `es_add_library`), `.clang-format`, `.clang-tidy`, `.gitattributes` (LF), `.gitignore`.
- Biblioteki z testami (Catch2 v3, etykieta `fast`):
  - `libs/common` — `es_common`: `Result`, kody błędów, `safe_rel` / `safe_join`, case folding, redakcja sekretów
    w logach;
  - `libs/crypto` — `es_crypto`: SHA-256, SHA-1, MD5, CRC32 (strumieniowo), Ed25519 (weryfikacja), porównanie w
    stałym czasie, losowe tokeny;
  - `libs/api` — `es_api`: enumy z `docs/spec/enums.md` jako X-macro (nazwy, `to_string`, `parse`, `static_assert`).
- Stuby targetów: `es-server`, `es-admin`, `es-client` (okno QML; budowany tylko gdy jest Qt 6), `es-launcher`,
  `es-extract`, `es-imgdec`.
- Testy szybkie: wektory skrótów (NIST, RFC 8032), `PathSafety` (przypadki z GogGui `depot_archive` i
  `test_security.py:67–72`), round-trip enumów, zgodność enumów z `docs/api/openapi.yaml`, redakcja z „kanarkami”.
- CI: `.github/workflows/ci.yml` (akcje przypięte do SHA, `permissions: contents: read`, Windows + Linux dla bibliotek
  i serwera, Windows z Qt z `install-qt-action` dla klienta i testu dymnego okna QML, clang-format, clang-tidy, binary
  cache vcpkg zapisywany tylko z `main`).

Uzupełnienie po bramkach (security-reviewer, test-engineer, 2026-11-25): skan sekretów (gitleaks) w `ci.yml` i lint
zakazujący `memcmp`/`==` na sekretach poza `ct_equal` (THREAT-MODEL R2-03, R2-05); poprawki `redact` (klucze po `-`/`.`,
camelCase, JSON w łańcuchu, hasło z `@` w URL, tabulator po `Bearer`, samotny CR, bloki PEM), ucieczka danych
niezaufanych w komunikatach `safe_rel`, jawne sprawdzenie `S < L` w Ed25519, limit `random_token`, `persist-credentials:
false` i instalacja narzędzi z hashami w CI, ścisłe reguły `tools/check_workflows.py`, wymagany Python w CI.

Poprawki po pierwszym przebiegu CI (run 45632759517, 2026-11-27): Clang 18.1.3 z libstdc++ GCC 13 na `ubuntu-24.04`
nie udostępnia `std::expected` → zadania Clang, ASan/UBSan i clang-tidy kompilują Clangiem 19 z apt; `Qt6::QuickTest`
niewidoczny w `tests/qml` (targety z `find_package` w `client/` są lokalne dla katalogu) → `find_package` także w
`tests/qml`; gitleaks zgłaszał kanarki z testów redakcji → `.gitleaks.toml` z allowlistą tylko dla tych plików.

Decyzja użytkownika (2026-11-27): **tylko Windows** (serwer, `es-admin` i klient). Usunięte presety i zadania CI
Linux (GCC, Clang, Clang ASan/UBSan, clang-tidy na Linuksie); w zamian zadanie Windows z ASan MSVC
(`/fsanitize=address`, preset `ci-windows-msvc-asan`) i clang-tidy na Windows (compile_commands z MSVC, preset
`ci-windows-tidy`). Sprawdzenie formatowania i gitleaks zostają na runnerach Ubuntu (narzędzia CI, nie budują programu).

Czego NIE dotyka: logiki serwera i klienta (Etapy 3–4), formatu EsManifest i `es_manifest` (Etap 3), schematów baz,
dokumentów w `docs/` poza ewentualną poprawką odnośników, starych repozytoriów EmustartNXT i GogGui.

Lokalnie: Visual Studio Build Tools 2026 (MSVC, CMake, Ninja, vcpkg, clang-format, clang-tidy). Qt 6 lokalnie jeszcze
nie ma, więc klient i test QML działają na razie tylko w CI.
