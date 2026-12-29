# ADR 0014: klient w pełni przenośny

**Status:** przyjęta (O-1, 2026-11-25).

## Kontekst
Użytkownik chce instalacji w wybranym katalogu, z wszystkimi danymi w jednym miejscu: emulatory, BIOS-y, gry, obrazy i baza. Żadnych danych w `AppData` ani w innych miejscach (O-1). Poprzedni projekt trzymał dane w katalogu profilu, `device_token` w systemowym magazynie poświadczeń, a korzenie instalacji wybierał użytkownik osobno.

## Decyzja
- **Jeden katalog `<root>`** wybrany przy pierwszym uruchomieniu (rozpakowanie archiwum ZIP wydania). Układ:
  ```
  <root>/EmuStart.exe          es-launcher: start klienta i podmiana programu (ADR 0015)
  <root>/app/                  program: es-client.exe, Qt, QML, DLL (wymieniany w całości przy aktualizacji)
  <root>/data/                 client.sqlite, device.bin, manifests/, images/, sessions/, logs/, cache/, tmp/, backup/
  <root>/games/<dir>/          gry GOG
  <root>/roms/<system>/<game_id>/<variant_id>/
  <root>/emulators/<emulator>/<kanał>/   <root>/cores/<kanał>/   <root>/bios/<set>/
  <root>/saves/gracz_<serwer>_<id>/<rodzina>/<rdzeń|_>/<save_key>/
  ```
- **Zero danych klienta poza `<root>`:**
  - bez `AppData`, `Dokumentów`, `ProgramData`, rejestru użytkownika (HKCU) i systemowego magazynu poświadczeń;
  - `QSettings` tylko w formacie INI pod `<root>/data` (nigdy domyślny backend rejestru); `QStandardPaths` niedozwolone w kodzie klienta (lint w CI);
  - cache Qt przekierowane przed utworzeniem `QGuiApplication`: dysk cache QML (`QML_DISK_CACHE_PATH`) i cache potoku grafiki do `<root>/data/cache/`; crash dumpy klienta do `<root>/data/logs/`;
  - emulatory w trybie przenośnym (RetroArch z katalogu, DuckStation `portable.txt`, PCSX2 `portable.ini` i odpowiedniki), żeby nie pisały do `Dokumentów` ani `AppData` (ADR 0004);
  - test integracyjny w CI (Windows): migawka HKCU, `AppData\Roaming`, `AppData\Local` i `Dokumentów` przed i po scenariuszu instalacji, uruchomienia i odinstalowania gry syntetycznej; dozwolone różnice tylko z listy wyjątków niżej.
- **Wyjątki poza kontrolą klienta (opisane w dokumentacji użytkownika):**
  - dane systemu Windows (Prefetch, WER, zapora, historia UAC, master key DPAPI w profilu, który chroni `device.bin`);
  - zapisy i ustawienia, które **gry** same tworzą w `Dokumentach` lub `AppData`;
  - wpisy rejestru HKCU i HKLM wymagane przez gry GOG i redist (ADR 0010): **zaakceptowany wyjątek** (część 7 pkt 6), usuwane przy odinstalowaniu gry.
- **Klucze API użytkownika:** `<root>/data/keys.bin` (DPAPI, jak `device.bin`), tylko do pobierania grafik bez serwera (ADR 0020). Grafiki całej biblioteki leżą lokalnie w `<root>/data/images/`.
- **`device_token`:** plik `<root>/data/device.bin`, zaszyfrowany `CryptProtectData` w zakresie bieżącego użytkownika Windows, entropia = `server_id` + `device_id`, zapis atomowy.
- **Przeniesienie katalogu:**
  - na inny dysk tego samego komputera i konta Windows: działa bez zmian, bo w bazie są tylko ścieżki względne;
  - na inny komputer albo do innego konta Windows: DPAPI nie odszyfruje `device.bin`; klient wykrywa to przy starcie, pokazuje ekran rejestracji i po rejestracji używa istniejących gier i bazy (weryfikacja pakietów przy pierwszym sprawdzeniu aktualizacji). Stare urządzenie zostaje na serwerze jako aktywne, dopóki użytkownik albo administrator go nie unieważni; klient proponuje unieważnienie poprzedniego `device_id` po rejestracji.
  - kopia katalogu nie klonuje tożsamości urządzenia (zaleta: skopiowany pendrive nie daje dostępu do serwera).
- **Wybór `<root>`:** użytkownik musi mieć w nim prawo zapisu bez podniesienia. Klient odrzuca katalogi pod `%SystemRoot%`, `%ProgramFiles%*`, `%ProgramData%`, korzeniem dysku systemowego i udziały sieciowe (`\\host\…`). Wymagany NTFS albo exFAT; na exFAT brak ochrony ACL i reparse pointów, więc klient ostrzega.
- **Foldery gier i ROM-ów (zmiana 2026-12-23, na prośbę użytkownika):** ustawienia `dir.games` i `dir.roms` wskazują inny folder, także na innym dysku, dla **nowych** instalacji; domyślnie `<root>/games` i `<root>/roms`. Te same warunki co dla `<root>` (NTFS/exFAT, bez katalogów systemowych i udziałów sieciowych). Emulatory, BIOS-y, zapisy i baza zostają w `<root>`. Tabeli `install_roots` nie ma: `packages_installed.rel_dir` jest wtedy ścieżką bezwzględną.

## Konsekwencje
- Zmiana komputera = ponowna rejestracja urządzenia (opisane wyżej).
- Katalog programu jest zapisywalny przez użytkownika, więc nie ma w nim żadnego programu uruchamianego z podniesieniem (ADR 0010), a aktualizacja programu weryfikuje podpis Ed25519 (ADR 0015).
- Domyślnie jeden dysk dla gier i emulatorów. Gry w folderze z ustawień nie przenoszą się razem z `<root>`; po zmianie litery dysku trzeba je przyłączyć od nowa.
- Proces tego samego użytkownika może czytać i zmieniać `<root>` (tak samo jak wcześniej `AppData`); to nie jest granica bezpieczeństwa.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja, część 7): wyjątek rejestru gier potwierdzony; `keys.bin` i lokalna kopia wszystkich grafik.
- 2026-11-25 (rewizja): katalogi ROM-ów i zapisów per wariant (ADR 0021).
- 2026-12-23: osobne foldery gier GOG i ROM-ów z ustawień klienta (6b-18).
