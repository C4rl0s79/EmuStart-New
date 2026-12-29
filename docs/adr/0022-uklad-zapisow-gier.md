# ADR 0022: Układ zapisów gier i zasady przyszłej synchronizacji

Data: 2026-12-22. Status: przyjęte. Synchronizacja zapisów zostaje poza 1.0; ten dokument ustala układ plików, który ją
umożliwi bez przenoszenia zapisów. Źródło: EmustartNXT (`savebundles.py`, `savesync.py`, `syncclient.py`, `CHANGELOG.md`).

## Układ

`<root>/saves/gracz_<serwer>_<id>/<rodzina>/<rdzeń|_>/<save_key>/`, stany w podfolderze `states/`.

- **Folder należy do jednej gry.** NXT trzymał zapisy wszystkich gier razem i rozpoznawał je po nazwach; stąd osobne reguły
  dla Flycast (karta nazwana od ID płyty), WHDLoad i FBNeo. Tutaj wszystko w folderze jest zapisem tej gry, poza
  `WHDLoad/` (pliki systemowe rdzenia i kopie BIOS-ów; zapisy gier Amigi są w `WHDSaves/`)
  i `states/` (własna paczka).
- **`save_key` liczy serwer** z systemu i miejsca wersji w kolekcji (`scan_key`). `variant_id` nie nadaje się: zmienia się po
  przebudowie bazy oraz gdy plik zniknie ze skanu i wróci. Nazwa gry też nie: tytuły z automatów zależą od pobranych list.
  Przeniesienie albo zmiana nazwy pliku ROM na serwerze daje nowy, pusty folder; stary zostaje na dysku.
- **Konto w ścieżce.** Zapisy innego konta na tym samym komputerze nie mieszają się ani nie trafią na cudze konto (błąd
  naprawiony w NXT 0.47). Od 8-85 nazwa to początek identyfikatora serwera i id konta: login może się powtórzyć na innym
  serwerze. Folder sprzed tej zmiany (`konto_<login>`) jest kopiowany i zostaje na dysku; plik `konto_<login>.przejety`
  mówi, kto go przejął.

- **Przy wyjściu** RetroArch zapisuje stan `.state.auto` z obrazkiem, jak PCSX2 i DuckStation. Nie wczytuje się sam.
- **Szybkie zapisy RetroArcha** pilnuje klient: zapis na zajęty numer dostaje po grze wolny, a poprzedni wraca (`guard_states`,
  jak straż numerów w NXT).

## Ustawienia emulatorów (6d-3)

`<root>/saves/gracz_<serwer>_<id>/<rodzina>/_/ustawienia/` to kopia ustawień gracza, wymieniana jak zapisy, bez pytania przy konflikcie. Listę plików
i wartości należących do komputera ma `emu_profile.cpp`. Stan po ostatniej grze i podmienione pliki leżą w
`<root>/data/ustawienia-emulatorow/<rodzina>-<kanał>/`.

## Gry GOG

Zapisują tam, gdzie chce gra: w swoim folderze albo w folderach użytkownika Windows (6c-5).

- Miejsca zna `client/ui/data/gog_saves.json` z ludusavi-manifest (MIT), po numerze produktu. Plik jest częścią klienta: serwer
  nie wskazuje folderów. Odświeża go `tools/gen_gog_saves.py`. Grze spoza spisu gracz może wskazać folder.
- Paczka: `<root>/saves/gracz_<serwer>_<id>/gog/_/<produkt>/<skrót reguły>/<ścieżka>`. Pliki leżą też u gry, bo można ją uruchomić poza
  programem. `data/zapisy-gog/<produkt>.json` pamięta, czyje są i jakie były po ostatnim wyrównaniu.
- Plik o treści z manifestu instalacji nie jest postępem gracza, więc instalacja i naprawa nie nadpisują zapisów.
- Zastąpione pliki: 5 ostatnich kopii w `data/zapisy-gog/<produkt>/kopie`.
- Nigdy cały folder systemowy ani programy; bez dowiązań, wpisów rejestru i ustawień gry.

## Ograniczenia

- Dolphin, PPSSPP, RPCS3, Vita3K i pozostałe emulatory bez przekierowania mają jeden folder na wszystkie gry i konta. Pliki
  gry trzeba w nim wybierać po ID płyty albo numerze gry, jak w NXT.
- Rdzenie zapisujące w folderze BIOS-ów: Flycast i LRPS2 mają włączoną osobną kartę na grę. Nowy rdzeń w katalogu wymaga
  sprawdzenia, gdzie zapisuje (Xenia Edge zapisuje w `system`).

## Zasady dla synchronizacji (sprawdzone w NXT)

1. Klient pamięta wersję z serwera i skrót treści z ostatniej udanej wymiany. Zmianę wykrywa skrót, nie czas pliku.
2. Zmiana tylko po jednej stronie: pobranie albo wysłanie. Po obu stronach: decyduje gracz, przegrana wersja zostaje w kopii.
3. Stany się sumują, zamiast nadpisywać; zajęty numer dostaje następny wolny. Usunięcie zapisuje się jako para (nazwa,
   skrót), inaczej drugie urządzenie przywróci skasowany stan.
4. Pusty folder nigdy nie kasuje zapisów na serwerze.
5. Pobranie: kopia zapasowa, rozpakowanie obok, sprawdzenie, dopiero potem podmiana.
6. Bez połączenia gra rusza na plikach lokalnych, a zmiana czeka na wysłanie na tym samym koncie.
7. Stany zależą od rdzenia i wersji emulatora (ADR 0017). Zapisy w grze można dzielić między rdzeniami o tym samym formacie
   (SNES: snes9x i bsnes; NES: nestopia, fceumm, mesen).
8. Wysyłka dopiero po zakończeniu emulatora.
9. Serwer przyjmuje nową wersję tylko wtedy, gdy klient zaczynał od bieżącej, i trzyma 10 poprzednich.
10. Pierwsza gra po instalacji: pliki domyślne z instalatora ustępują zapisom z serwera bez pytania, po kopii zapasowej.
11. Do rozstrzygnięcia przed wdrożeniem: czy przenosimy 4 sloty „przejść” gry i kosz stanów z NXT.

## Pozostałe emulatory (6c-4)

- mGBA, melonDS, ares i Snes9x dostają na czas gry folder paczki gracza. Bez tego zapisują obok pliku gry, a grę z archiwum klient po wyjściu kasuje.
- PPSSPP, Dolphin, Flycast, RPCS3, Vita3K i Xenia mają jeden folder na wszystkie gry i nie dają się przekierować na jedną grę. Przed grą klient
  wstawia tam zapisy gracza i gry, po grze zabiera to, co gra dodała, zmieniła albo usunęła. Nie czyta numerów gier i niczego nie zgaduje.
- Dziennik `data/sessions/zapisy.json` pamięta, czyja gra trwa. Po awarii klient kończy ją przed wymianą z serwerem.
- Podmieniony albo usunięty zapis ma kopię w `data/zapisy-emulatorow`.
- xemu (jeden obraz dysku) i emulatory bez reguły: zapisy zostają w emulatorze, a program to mówi.
