<p align="center">
  <img src="assets/brand/readme-banner.png" alt="EmuStart — wszystkie twoje gry jeden przycisk od zabawy" width="100%">
</p>

<p align="center">
  <b>Arcade, konsole retro, GOG i Steam w jednej bibliotece — na pulpicie i na telewizorze, z padem w ręku.</b>
</p>

<p align="center">
  <img alt="Status" src="https://img.shields.io/badge/status-w%20budowie%20(etap%205%2F8)-F2C14E?labelColor=17261C">
  <img alt="Platforma" src="https://img.shields.io/badge/platforma-Windows-9CC26A?labelColor=17261C">
  <img alt="C++" src="https://img.shields.io/badge/C%2B%2B-23-9CC26A?labelColor=17261C">
  <img alt="Qt" src="https://img.shields.io/badge/Qt-6%20%2F%20QML-9CC26A?labelColor=17261C">
</p>

---

## <img src="assets/brand/icons/start.svg" width="32" align="center"> Czym jest EmuStart

EmuStart to domowy serwer gier i lekki klient. Serwer trzyma całą bibliotekę — ROM-y, emulatory, BIOS-y, gry z GOG
i wiedzę o grach ze Steam — i sam ją aktualizuje. Klient pokazuje ją jako jedną kolekcję, pobiera to, czego
potrzebujesz, i uruchamia grę jednym przyciskiem. Działa w domu i poza nim.

| | |
|---|---|
| <img src="assets/brand/icons/biblioteka.svg" width="40"> | **Jedna biblioteka.** Twoje ROM-y, gry z GOG i Steam w jednej kolekcji — serwer sam je rozpoznaje, dobiera okładki i opisy, a różne wersje tej samej gry (regiony, tłumaczenia) łączy w jedną pozycję. Działa płynnie także przy dziesiątkach tysięcy gier. |
| <img src="assets/brand/icons/pobieranie.svg" width="40"> | **Pobierz i graj.** Emulatory, rdzenie i BIOS-y instalują się same; gry pobierasz, kiedy chcesz, ze wznawianiem i weryfikacją SHA-256. |
| <img src="assets/brand/icons/serwer.svg" width="40"> | **Serwer, który pilnuje porządku.** Aktualizuje GOG i emulatory (bez psucia stanów zapisu), czyta ROM-y na miejscu, nigdy ich nie rusza. |
| <img src="assets/brand/icons/gracze.svg" width="40"> | **Dla domowników.** Konto dla każdego, zatwierdzanie nowych urządzeń, własne grafiki i ustawienia. |

## <img src="assets/brand/icons/biblioteka.svg" width="32" align="center"> Z czego się składa

| Część | Co robi |
|---|---|
| **EmuStart Server** (`server/`) | Biblioteka, API HTTPS + WebSocket, pobieranie i aktualizacje GOG, indeks ROM-ów, katalog emulatorów. C++23, Boost.Asio, Beast, SQLite. |
| **EmuStart** (`client/`) | Klient Windows w Qt 6 / QML: tryb pulpitu i tryb TV z padem. Przenośny — cały w wybranym katalogu. |
| **EmuStart Admin** (`admin/`) | Panel administracyjny, działa tylko na komputerze z serwerem. |
| Biblioteki wspólne (`libs/`) | Kontrakty API, kryptografia, bezpieczne ścieżki — jedna implementacja dla serwera i klienta. |

Szczegóły: [specyfikacja](docs/SPECIFICATION.md), [architektura](docs/ARCHITECTURE.md), [plan etapów](docs/plan/ETAPY.md).

## <img src="assets/brand/icons/serwer.svg" width="32" align="center"> Budowanie

Wymagania: Windows 11, Visual Studio 2022 (MSVC), CMake ≥ 3.28, Ninja, vcpkg (`VCPKG_ROOT`), Qt 6 dla klienta.

W „Developer PowerShell for VS 2022”, w katalogu repozytorium:

```powershell
cmake --preset windows-msvc-debug
cmake --build --preset windows-msvc-debug
ctest --preset windows-msvc-debug -L fast
```

## <img src="assets/brand/icons/start.svg" width="32" align="center"> Stan prac

| Etap | | |
|---|---|---|
| 0–1 | Audyt i architektura | ✅ |
| 2 | Repozytorium, szkielet, CI | ✅ |
| 3 | Serwer core | ✅ |
| 4 | Klient core i szkielet UI | ✅ |
| 5 | GOG | ⏳ w toku |
| 6 | Steam i emulacja | |
| 7 | UI, grafiki, wydajność | |
| 8 | Utwardzenie i wydanie | |

Historia zmian: [CHANGELOG.md](CHANGELOG.md).

## <img src="assets/brand/icons/gracze.svg" width="32" align="center"> Marka

Identyfikacja wizualna (paleta „Las nocą”, logo z joystickiem, czcionki, ton, zasady grafik):
[docs/brand-guidelines.md](docs/brand-guidelines.md). Czcionki Bungee i Press Start 2P są na licencji SIL OFL 1.1
(`assets/brand/fonts/`). Grafika nagłówkowa wygenerowana lokalnie w ComfyUI.

<p align="center"><img src="assets/brand/emustart-mark.svg" width="56" alt=""><br><sub>PRESS START ▶</sub></p>
