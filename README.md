<p align="center">
  <img src="assets/brand/readme-banner.png" alt="EmuStart — wszystkie twoje gry jeden przycisk od zabawy" width="100%">
</p>

<p align="center">
  <b>Automaty, konsole retro, komputery oraz gry z GOG i Steam w jednej bibliotece — na pulpicie i na telewizorze, z padem w ręku.</b>
</p>

<p align="center">
  <img alt="Status" src="https://img.shields.io/badge/status-w%20budowie-F2C14E?labelColor=17261C">
  <a href="https://github.com/C4rl0s79/EmuStart-New/releases/latest"><img alt="Wydanie" src="https://img.shields.io/github/v/release/C4rl0s79/EmuStart-New?label=wydanie&labelColor=17261C&color=F2C14E"></a>
  <img alt="Platforma" src="https://img.shields.io/badge/platforma-Windows-9CC26A?labelColor=17261C">
  <img alt="C++" src="https://img.shields.io/badge/C%2B%2B-23-9CC26A?labelColor=17261C">
  <img alt="Qt" src="https://img.shields.io/badge/Qt-6%20%2F%20QML-9CC26A?labelColor=17261C">
</p>

---

## <img src="assets/brand/icons/start.svg" width="32" align="center"> Czym jest EmuStart

EmuStart to domowy serwer gier i lekki klient. Serwer trzyma całą bibliotekę: ROM-y, emulatory, BIOS-y i gry z GOG, i sam
ją aktualizuje. Klient pokazuje ją jako jedną kolekcję, pobiera to, w co chcesz zagrać, i uruchamia grę jednym
przyciskiem. Serwer stawiasz u siebie; nie ma żadnego wspólnego konta ani chmury autora.

| | |
|---|---|
| <img src="assets/brand/icons/biblioteka.svg" width="40"> | **Jedna biblioteka.** Serwer rozpoznaje ROM-y dla 75 systemów, a wersje regionalne i tłumaczenia łączy w jedną pozycję. Do tego gry z Twojego konta GOG i zainstalowane przez Steam. Są kategorie, serie, własne kolekcje, filtry i ukrywanie dem, bet i hacków. |
| <img src="assets/brand/icons/pobieranie.svg" width="40"> | **Pobierz i graj.** Emulator i BIOS potrzebne do gry instalują się razem z nią. Pobiera się tylko wybrana wersja gry, a przerwane pobieranie rusza od miejsca, w którym stanęło. |
| <img src="assets/brand/icons/serwer.svg" width="40"> | **Porządek na serwerze.** Serwer aktualizuje gry z GOG i emulatory. Gdy nowa wersja emulatora mogłaby zepsuć stany zapisu, czeka na zgodę administratora, a zainstalowaną można cofnąć. ROM-y czyta na miejscu i nigdy ich nie zmienia. |
| <img src="assets/brand/icons/gracze.svg" width="40"> | **Dla domowników.** Każdy ma swoje konto, zapisy, kolekcje i grafiki. Nowe urządzenie dołącza się kodem lub zaproszeniem. |

## Co już działa

**Granie**

- **Dwa widoki:** pulpit (mysz i klawiatura) oraz tryb TV obsługiwany samym padem.
- **Deck:** opcjonalny pasek na pulpicie Windows z zainstalowanymi grami, uruchamianymi podwójnym kliknięciem.
- **Emulatory:** RetroArch, DuckStation, PCSX2, PPSSPP, Dolphin, Cemu, RPCS3, xemu, Xenia, MAME i inne, razem 20.
  Do wyboru są też wszystkie pasujące rdzenie RetroArcha. Domyślny emulator ustawia się dla całej platformy albo jednej gry.
- **Pady** konfiguruje klient, a o kolejności graczy decydujesz Ty. Przycisk Home otwiera menu w trakcie gry.
- **Kolejka pobierania:** zadania można wstrzymać, przestawić i anulować, a GRAJ na chwilę zatrzymuje pobieranie.
- **Emulator bez gry:** otwiera się go z menu platformy, żeby zmienić jego ustawienia.
- **GOG:** instalacja z wyborem języka, dodatki (extras), DLC, aktualizacje i weryfikacja plików.
- **Steam:** gry już zainstalowane przez Steam są w bibliotece i uruchamiają się przez niego.
- **RetroAchievements** w emulatorach, które je obsługują.
- **Bez serwera** klient pokazuje i uruchamia gry już zainstalowane.

**Zapisy i gracze**

- **Zapisy** z 13 emulatorów i gier GOG wędrują między Twoimi komputerami. RetroArch, DuckStation i PCSX2 mają też sloty,
  kosz i poprzednie wersje.
- **Kilku graczy** na jednym komputerze: każdy ma własne konto, zapisy, ustawienia emulatorów, grafiki i wygląd,
  opcjonalnie PIN.

**Grafiki, opisy i serie**

- **Grafiki:** okładki, tła i logo z kilku serwisów, także animowane, z przeglądarką do ręcznego wyboru.
- **Opisy** z bazy LaunchBox, sklepu Steam i IGDB.
- **Serie** ułożone według dat premier, z możliwością ręcznego przesuwania gier.
- **Własne klucze serwisów** mogą przechodzić na Twoje kolejne komputery.
- **Eksport do Batocery:** ulubione gry z BIOS-ami w układzie folderów gotowym do skopiowania.
- **Poprawki administratora:** zły opis albo źle połączone wydania poprawia się na stronie gry.
- Część serwisów wymaga własnego, darmowego klucza, wpisanego u gracza. Jeden klucz IGDB podany w panelu serwera
  wystarcza na serie, opisy i brakujące okładki dla wszystkich domowników.

**Serwer**

- **Kopie zapasowe** bazy i zapisów gier, sprawdzanie jej po zaniku prądu i przywracanie ostatniej sprawnej kopii.
- **Aktualizacje klienta** z Twojego serwera. Klient sprawdza podpis, a nieudaną aktualizację sam cofa.

**Później:** motywy, potem inne systemy niż Windows.

## <img src="assets/brand/icons/pobieranie.svg" width="32" align="center"> Instalacja

Potrzebny jest 64-bitowy Windows (program jest tworzony i sprawdzany na Windows 11) i miejsce na gry. EmuStart nie zawiera gier ani BIOS-ów. Używaj
własnych kopii.

**Serwer**

1. Pobierz `EmuStart-serwer-…-windows.zip` z [najnowszego wydania](https://github.com/C4rl0s79/EmuStart-New/releases/latest)
   i rozpakuj do wybranego folderu.
2. Uruchom `es-server.exe`. Za pierwszym razem utworzy obok siebie `es-server.json` i folder danych, a potem otworzy panel.
3. W panelu:
   - **Ustawienia:** wybierz adres sieciowy komputera. Na początku serwer działa tylko na tym komputerze.
   - **Biblioteka:** wskaż foldery z grami. **BIOS-y:** wskaż folder z BIOS-ami.
   - **GOG:** zaloguj się, jeśli chcesz mieć te gry w bibliotece.
   - **Serie z IGDB:** wpisz darmowy klucz IGDB, jeśli serwer ma rozpoznawać serie, daty premier i brakujące grafiki.
   - **Konta** i **Kody:** załóż konto i utwórz kod dla urządzenia.

**Klient**

1. Pobierz `EmuStart-…-windows.zip` z tego samego wydania i rozpakuj do folderu, w którym mają leżeć gry.
2. Uruchom `es-client.exe` i wklej link rejestracji z panelu.

Klient jest przenośny: program, gry i ustawienia leżą w jednym folderze, bez instalatora. Programy nie mają certyfikatu
Windows, więc SmartScreen może ostrzec przy pierwszym uruchomieniu.

**Aktualizacje.** Serwer raz na dobę sprawdza wydania w tym repozytorium i pobiera nowego klienta. Nowa wersja
serwera czeka na zgodę administratora: panel → Ustawienia → „ZAINSTALUJ”. Serwer sprawdza podpis, zamyka się i sam
uruchamia ponownie, a gdy nowa wersja nie wstanie, wraca poprzednia. Dane i `es-server.json` zostają.

**Dostęp spoza domu** jest domyślnie wyłączony. Możliwości (sieć prywatna, tunel, port publiczny) opisuje
[ADR 0007](docs/adr/0007-siec-lan-i-tailscale.md).

## <img src="assets/brand/icons/biblioteka.svg" width="32" align="center"> Z czego się składa

| Część | Co robi |
|---|---|
| **Serwer** (`server/`) | Biblioteka, API HTTPS i WebSocket, strona www, GOG, indeks ROM-ów, katalog emulatorów. C++23, Boost.Asio, Beast, SQLite. |
| **Klient** (`client/`) | Program dla Windows w Qt 6 / QML: pulpit i tryb TV. |
| **Panel** (`admin/`) | Administracja, dostępna tylko na komputerze z serwerem: w oknie serwera albo jako `es-admin.exe`. |
| **Biblioteki wspólne** (`libs/`) | Kontrakty API, kryptografia, bezpieczne ścieżki: jedna implementacja dla serwera i klienta. |

Dokumentacja: [specyfikacja](docs/SPECIFICATION.md), [architektura](docs/ARCHITECTURE.md), [decyzje](docs/adr),
[API](docs/api/openapi.yaml).

## <img src="assets/brand/icons/serwer.svg" width="32" align="center"> Budowanie

Wymagania: Windows 11, Visual Studio 2022 lub nowszy (MSVC), CMake ≥ 3.28, Ninja, vcpkg (`VCPKG_ROOT`), Python 3, Qt 6.8
dla klienta i panelu.

W „Developer PowerShell for VS”, w katalogu repozytorium:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug -L fast
```

## <img src="assets/brand/icons/start.svg" width="32" align="center"> Stan prac

| Etap | Zakres | Stan |
|---|---|---|
| 0–2 | Audyt, architektura, szkielet i CI | ✅ |
| 3–4 | Podstawy serwera i klienta | ✅ |
| 5 | GOG | ✅ |
| 6 | Emulacja | ✅ działa |
| 7 | Interfejs, grafiki, wydajność | ⏳ w toku |
| 8 | Aktualizacje, utwardzenie, wydanie | ⏳ w toku |

Szczegóły: [plan etapów](docs/plan/ETAPY.md) i [historia zmian](CHANGELOG.md).

## <img src="assets/brand/icons/gracze.svg" width="32" align="center"> Marka

Identyfikacja wizualna (paleta „Las nocą”, logo z joystickiem, czcionki, ton, zasady grafik):
[docs/brand-guidelines.md](docs/brand-guidelines.md). Czcionki Bungee i Press Start 2P są na licencji SIL OFL 1.1
(`assets/brand/fonts/`). Grafika nagłówkowa wygenerowana lokalnie w ComfyUI.

<p align="center"><img src="assets/brand/emustart-mark.svg" width="56" alt=""><br><sub>PRESS START ▶</sub></p>
