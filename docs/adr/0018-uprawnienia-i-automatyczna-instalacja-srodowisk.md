# ADR 0018: brak praw per konto, automatyczna instalacja wszystkich emulatorów i BIOS-ów

**Status:** przyjęta (Q3, O-8, PODSUMOWANIE część 6 i część 7 pkt 4, 2026-11-25).

## Kontekst
Konta mają tylko domownicy (O-8). Bez osobnych praw do pobierania i emulacji; każdy klient domownika może pobierać; emulatory i BIOS-y pobierają się automatycznie, gry na żądanie; zostaje tylko rola `admin` (Q3). Część 7 pkt 4: **bez limitu**; przy pierwszej instalacji klient pobiera **wszystkie** emulatory i BIOS-y, sprawdzane jest tylko wolne miejsce.

## Decyzja
- **Uprawnienia:**
  - brak praw per konto i per pakiet (usunięte z bazy, enumów, `openapi.yaml`, ADR 0004/0006);
  - każde aktywne konto widzi całą bibliotekę (C-22) i pobiera każdy pakiet: gry GOG, extras, redist, ROM-y, emulatory, rdzenie, BIOS-y;
  - rola `admin` w kliencie: zatwierdzanie nowych urządzeń i wyszukiwanie grafik kluczami API serwera (ADR 0019, 0020). Nic więcej;
  - nadal obowiązuje: trasy z hashem serwują tylko obiekty z wersji `current` albo niewygasłej `retiring` istniejącego pakietu (T-20, T-22).
- **Automatyczna instalacja środowisk:**
  - **kiedy:** przy pierwszej instalacji klienta (po rejestracji urządzenia), w tle, z niskim priorytetem; potem po każdym sprawdzeniu aktualizacji dochodzą nowe pakiety;
  - **co:** **wszystkie** pakiety `emulator`, `emu_core` i `bios_set` z wersją `current` (`GET /runtime/packages`), niezależnie od wyboru emulatora na koncie i od tego, czy system ma gry;
  - **kolejność:** BIOS-y, potem emulatory i rdzenie według liczby gier w obsługiwanych systemach (malejąco), żeby najpierw działały najczęściej używane systemy;
  - **miejsce:** bez limitu rozmiaru; jedyna kontrola to wolne miejsce na dysku `<root>` (suma pakietów + 5%, jak przy grze). Gdy miejsca nie wystarcza, klient pokazuje brakującą ilość, instaluje pakiety w kolejności, dopóki się mieszczą, a resztę dociąga przy pierwszej grze danego systemu albo po zwolnieniu miejsca;
  - **gra emulowana** zawsze dociąga brakujące pakiety z `GET /games/{id}/runtime` przed ROM-em;
  - **aktualizacje** pakietów środowisk stosowane automatycznie (ADR 0017);
  - pakiet środowiska, który zniknął z serwera (`gone`), jest odinstalowywany, jeśli nie wiąże go `runtime_bindings`.
- **Uzasadnienie:** natychmiastowy start każdej gry, także offline od serwera, i jeden prosty stan „wszystkie środowiska są” zamiast wyborów per system. Koszt miejsca (kilka do kilkunastu GiB, dominuje RetroArch z rdzeniami) jest mały wobec bibliotek gier.

## Konsekwencje
- Każde urządzenie domownika ma wszystkie BIOS-y i emulatory. Ryzyko prawne dystrybucji BIOS-ów (THREAT-MODEL §5.2) dotyczy wszystkich urządzeń; przyjęte decyzjami Q3, O-8 i część 7 pkt 4.
- Pierwsza instalacja klienta pobiera więcej danych niż wcześniej (jednorazowo).
- Przejęte urządzenie dowolnego domownika daje dostęp do całej biblioteki.

## Historia zmian
- 2026-11-25: pierwsza wersja (zestaw dla systemów z grami, limit 20 GiB).
- 2026-11-25 (rewizja, część 7 pkt 4): wszystkie emulatory, rdzenie i BIOS-y przy pierwszej instalacji, bez limitu, tylko kontrola wolnego miejsca; `GET /runtime/packages` zamiast `/me/runtime`.
