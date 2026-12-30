# EmuStart New — Specification

## 1. Cel projektu

EmuStart New to nowa, wydajna aplikacja klient–serwer do zarządzania
i uruchamiania gier, emulatorów oraz bibliotek GOG i Steam.

Projekt powstaje od nowa w C++, ale bazuje na sprawdzonych koncepcjach
z istniejącego repozytorium EmuStartNXT.

Celem jest uzyskanie:

- wysokiej wydajności przy dużych bibliotekach gier,
- płynnych animowanych okładek i cover flow,
- niskiego zużycia pamięci,
- stabilnego trybu TV,
- stabilnego uruchamiania gier,
- wydajnego pobierania i aktualizacji,
- czystej architektury klient–serwer,
- braku kompatybilności ze starymi wersjami.

## 2. Zakres wersji 1.0

Wersja 1.0 obejmuje:

- serwer EmuStart New,
- klienta Windows,
- bibliotekę gier,
- obsługę GOG,
- obsługę Steam,
- pobieranie gier,
- aktualizacje gier,
- manifesty GOG,
- depoty GOG,
- weryfikację SHA-256,
- języki i DLC,
- grafiki,
- opisy gier,
- motywy,
- tryb pulpitu,
- tryb TV,
- nawigację padem,
- uruchamianie gier,
- Deck / Cover Flow.

Bez połączenia z serwerem biblioteka pokazuje tylko gry zainstalowane na tym komputerze. Deck pokazuje tylko
zainstalowane gry zawsze, także przy działającym serwerze (decyzja użytkownika 2026-12-22).

Zapisy gier są synchronizowane między urządzeniami konta przez serwer (plan 6c, ADR 0022).

Klient na Androida powstaje etapami (telefon i tablet, widok TV z dotykiem); na razie loguje się i pokazuje bibliotekę. Obsługa starszych wersji nie jest częścią pierwszej wersji.

## 3. Stack technologiczny

### Serwer

- C++20 lub C++23
- Boost.Asio
- Boost.Beast
- SQLite
- CMake
- vcpkg
- Catch2 lub GoogleTest

### Klient

- C++20 lub C++23
- Qt 6
- Qt Quick / QML
- SQLite
- CMake
- vcpkg
- Catch2 lub GoogleTest

### Build i CI

- CMake
- vcpkg
- CTest
- GitHub Actions
- GitHub Releases

## 4. Architektura klient–serwer

Serwer jest źródłem prawdy dla:

- biblioteki gier,
- metadanych,
- grafik,
- manifestów,
- depotów,
- aktualizacji,
- użytkowników,
- urządzeń.

Klient jest odpowiedzialny za:

- wyświetlanie biblioteki,
- pobieranie gier,
- instalowanie gier,
- aktualizowanie gier,
- uruchamianie gier,
- lokalny stan instalacji,
- ustawienia użytkownika.

Serwer i klient komunikują się przez:

- HTTP/JSON dla operacji,
- WebSocket dla zdarzeń w czasie rzeczywistym.

## 5. Model danych

Serwer przechowuje:

- gry,
- platformy,
- źródła gier,
- metadane,
- grafiki,
- opisy,
- manifesty,
- depoty,
- języki,
- DLC,
- użytkowników,
- urządzenia,
- aktualizacje.

Klient przechowuje:

- zainstalowane gry,
- manifest wersji instalacji,
- stan pobierania,
- ustawienia,
- cache grafik,
- motywy.

## 6. API serwera

Serwer udostępnia API do:

- logowania,
- rejestracji urządzenia,
- pobierania biblioteki,
- pobierania szczegółów gry,
- pobierania grafik,
- pobierania manifestów,
- pobierania depotów,
- sprawdzania aktualizacji,
- pobierania różnic aktualizacji,
- raportowania stanu instalacji,
- raportowania stanu pobierania.

API musi być wersjonowane.

Przykładowy format:

```text
/api/v1/...
```

## 7. GOG

Serwer obsługuje:

- manifesty GOG,
- depoty GOG,
- języki,
- DLC,
- grafiki,
- metadane,
- aktualizacje.

Klient obsługuje:

- wybór języka,
- wybór DLC,
- pobieranie depotów,
- weryfikację SHA-256,
- instalację,
- aktualizację,
- uruchamianie gry.

### Opisy GOG

Niektóre opisy GOG zawierają klucze-zaślepki zamiast tekstu albo odwołania do opisu innego produktu, np.:

```text
product_description_2038522517
product_feature_2038522517
```

Serwer musi usuwać zaślepki, rozwiązywać odwołania i dostarczać gotowy opis (ADR 0012).

Serwer musi obsługiwać źródła opisów:

- GOG,
- Steam,
- IGDB,
- lokalny plik metadanych,
- ręcznie wpisany opis.

Dla każdej gry administrator może wybrać źródło opisu.

Domyślny priorytet:

1. Ręcznie wpisany opis
2. GOG
3. Steam
4. IGDB

## 8. Steam

Serwer i klient obsługują:

- wykrywanie biblioteki Steam,
- manifesty Steam,
- stan instalacji,
- uruchamianie gier,
- grafiki,
- metadane.

## 9. Pobieranie i aktualizacje

Pobieranie musi obsługiwać:

- pauzę,
- wznowienie,
- anulowanie,
- restart aplikacji,
- weryfikację SHA-256,
- obsługę błędów sieciowych,
- postęp,
- prędkość,
- czas pozostały.

Każda długa praca serwera i aplikacji (zadania serwera: GOG, LaunchBox, grafiki, ROM-y, DAT, emulatory,
weryfikacja i sprzątanie magazynu; długie operacje klienta) pokazuje wyraźnie, **co robi, postęp i kiedy
skończy**, i aktualizuje widok sama, bez ręcznego odświeżania (wymaganie 2026-12-10). Zadania serwera zgłaszają
fazę i postęp `done`/`total` w jednostce z events.md §4.7; plan każdego nowego zadania zawiera ten punkt i test.

Aktualizacje muszą działać w modelu:

1. Klient przechowuje manifest wersji instalacji.
2. Serwer przechowuje aktualny manifest.
3. Klient raportuje stan instalacji.
4. Serwer porównuje manifesty.
5. Serwer zwraca listę plików do pobrania, podmiany lub usunięcia.
6. Klient pobiera tylko różnice.
7. Klient stosuje zmiany.
8. Klient zapisuje nowy manifest jako stan instalacji.

## 10. Interfejs klienta EmuStart

Klient EmuStart to program z interfejsem Qt 6 / QML. (Wcześniejsza robocza nazwa „Lumen” została zastąpiona
2026-11-30: koliduje z systemem oświetlenia Lumen w Unreal Engine. Całość nosi jedną nazwę: klient „EmuStart”,
serwer „EmuStart Server”, panel „EmuStart Admin”.)

Klient EmuStart obsługuje:

- bibliotekę gier,
- siatki gier,
- listy gier,
- cover flow,
- animowane okładki,
- szczegóły gry,
- pobieranie,
- aktualizacje,
- ustawienia,
- uruchamianie gier.

## 11. Tryb pulpitu i TV

Tryb pulpitu i tryb TV są dwoma profilami prezentacji
tej samej aplikacji.

Nie są to dwie osobne aplikacje ani dwa osobne drzewa widoków.

Wspólne są:

- dane,
- logika,
- API,
- pobieranie,
- aktualizacje,
- ustawienia,
- system motywów,
- system focusu.

Różne są:

- layout,
- gęstość,
- rozmiar elementów,
- animacje,
- skalowanie,
- zachowanie myszy.

### Tryb TV

W trybie TV:

- kursor myszy jest ukryty; pojawia się po ruchu myszy i znika po 3 sekundach bez ruchu (8-87),
- mysz jest deaktywowana jako mechanizm sterowania (dwa kliknięcia wracają do widoku komputerowego, 8-37),
- kliknięcie pada aktywuje wyłącznie element z fokusem,
- hover nie przesłania focusu pada.

## 12. Wydajność

System musi obsługiwać duże biblioteki gier.

Wymagania:

- wirtualizacja list i siatek,
- lazy loading grafik,
- cache grafik,
- asynchroniczne ładowanie,
- renderowanie poza wątkiem UI,
- ograniczenie liczby równoległych pobrań grafik,
- brak blokowania UI.

## 13. Bezpieczeństwo

System musi obsługiwać:

- uwierzytelnianie,
- autoryzację,
- tokeny urządzeń,
- TLS,
- walidację danych,
- ochronę przed path traversal,
- ochronę przed command injection,
- ochronę przed XSS,
- ochronę sekretów,
- weryfikację SHA-256,
- bezpieczne aktualizacje.

## 14. Testy

Testy są podzielone na dwa poziomy.

### Testy szybkie w Claude Code

- testy jednostkowe,
- testy parserów,
- testy manifestów,
- testy diffów,
- testy SHA-256,
- testy logiki pobierania,
- testy API,
- podstawowe testy Qt/QML.

### Testy pełne w GitHub Actions

- pełny build,
- testy integracyjne,
- testy UI,
- testy wydajnościowe,
- testy wielu platform,
- artefakty release.

## 15. CI/CD

GitHub Actions uruchamia:

- build,
- testy,
- lint,
- testy integracyjne,
- artefakty release.

Merge może następować tylko po zielonym CI.

## 16. Migracja z EmuStartNXT

Nie kopiuj starego kodu 1:1.

Najpierw przeanalizuj istniejące repozytorium EmuStartNXT i określ:

- co przenieść,
- co usunąć,
- co jest kompatybilnością wsteczną,
- co jest przestarzałe,
- jakie są ryzyka migracji.

Usuń elementy związane wyłącznie ze starszymi wersjami.

## 17. Etapy prac

### Etap 0 — audyt

Przeanalizuj EmuStartNXT i przygotuj raport.

### Etap 1 — architektura

Przygotuj architekturę, API, model danych i plan migracji.

### Etap 2 — repo i szkielet

Utwórz repo „EmuStart New” i szkielet projektu.

### Etap 3 — serwer

Zaimplementuj serwer C++.

### Etap 4 — klient

Zaimplementuj klienta C++ / Qt.

### Etap 5 — GOG

Zaimplementuj GOG.

### Etap 6 — Steam

Zaimplementuj Steam.

### Etap 7 — UI i wydajność

Zaimplementuj UI, animacje, cover flow i wydajność.

### Etap 8 — testy i wydanie

Zaimplementuj testy, CI i release.

## 18. Definition of Done

Funkcja jest gotowa, gdy:

- implementacja jest zgodna ze specyfikacją,
- testy szybkie przechodzą,
- testy CI przechodzą,
- nie ma regresji,
- nie ma kompatybilności wstecznej,
- kod jest zgodny z zasadami projektu,
- dokumentacja jest aktualna.