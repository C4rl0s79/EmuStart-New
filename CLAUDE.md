# EmuStart New

Projekt C++ client–server.

## Stack

- Serwer: C++20/23 + Boost.Asio + Boost.Beast + SQLite
- Klient: C++ + Qt 6 / QML
- Build: CMake + vcpkg
- Testy: CTest + Catch2/GoogleTest
- CI: GitHub Actions

## Zasady

- Specyfikacja: docs/SPECIFICATION.md
- Nie twórz kodu przed akceptacją planu.
- Nie duplikuj logiki między serwerem a klientem.
- Nie mieszaj logiki biznesowej z UI.
- Nie przenoś kompatybilności wstecznej.
- Uruchamiaj szybkie testy po zmianach.
- Merge tylko po zielonym CI.