# Audyt Etapu 6 (R6-12, granica etapu) — 2026-12-22

Zakres: Etap 6b (emulatory, rdzenie, BIOS-y, ROM-y, uruchamianie) oraz miejsca, na których się opiera: otwieranie i
uruchamianie gier, praca klienta bez serwera, zapisy. Przegląd ręczny kodu, wymagania R6-04…R6-11 zestawione z kodem
i testami. Nie wykonano: prób z prawdziwymi emulatorami, fuzzingu, pomiarów na dużej kolekcji.

## Usterki potwierdzone i naprawione (6b-13)

| Waga | Usterka | Przyczyna | Naprawa |
|---|---|---|---|
| wysoka | zainstalowana gra (GOG i z ROM-u) nie startowała bez serwera, wbrew ADR 0018 | `GameActions::view` zawsze pytał serwer o szczegóły i zestaw | klient zapamiętuje ostatnie dane gry; używane tylko przy błędzie sieci |
| wysoka | klient bez serwera prawie stale zajęty: polecenia gracza czekały dziesiątki sekund | pytanie wyłączonego serwera (3 × 10 s na adres) co 30 s na wątku poleceń | `Session::offline()`, próby 30 s → 5 min liczone od końca poprzedniej, zaległości dopiero po połączeniu |
| wysoka | lepsza wersja dodana do kolekcji „odinstalowywała” grę i pokazywała puste zapisy | klient brał zawsze wersję domyślną serwera | zainstalowana wersja zostaje; wybór konta ma pierwszeństwo |
| średnia | nadpisany szybki zapis RetroArcha przepadał | brak straży numerów z NXT | `guard_states`/`release_states` (6b-12) |
| średnia | domyślna była starsza rewizja, wbrew ADR 0021 | ranking kończył się na numerze w bazie | numer rewizji w rankingu |
| niska | ROM poprzedniej wersji zostawał na dysku bez możliwości usunięcia | odinstalowanie znało tylko bieżący pakiet | usuwane są wszystkie wersje ROM-u gry |
| niska | zmieniony skrót tego samego wydania bez wpisu w dzienniku (R6-05) | tylko log serwera | `audit_log`: `emulator.hash_changed` |
| niska | martwy parser DAT i nieaktualne prawo `can_emulate` w modelu zagrożeń | decyzje 6b-5 i Q3 bez sprzątania | usunięte, dokumenty poprawione |

## Wymagania

| Wymaganie | Stan | Dowód |
|---|---|---|
| R6-04 listy gier XML | spełnione inaczej | bez biblioteki XML: `read_arcade_xml` nie rozwija encji i nie zagnieżdża, element ≤ 64 MB. Fuzzingu tego parsera nie ma |
| R6-05 zmieniony skrót, zatwierdzanie | spełnione | `przypiety SHA-256 (T-26)…`; pierwsza wersja automatycznie, kolejne według ADR 0017 (decyzja 2026-12-22) |
| R6-06 archiwa | spełnione, część bez testu | `es-extract odrzuca…`; szyfrowanie, twarde dowiązania i współczynnik kompresji odrzucane w kodzie, bez testu |
| R6-07 ustawienia emulatorów | spełnione częściowo | klucze tylko z listy klienta (T-74), bez cudzysłowu i znaków sterujących, przywracane po awarii. Aktualizatory wyłączone w DuckStation, PCSX2 i Dolphinie; w pozostałych emulatorach nie |
| R6-08 argumenty | spełnione | ścieżki bezwzględne z manifestu, bez powłoki |
| R6-09 skaner ROM | spełnione | `dowiazanie w korzeniu ROM…`; korzeń nakładający się na dane serwera odrzuca `create_library_root` |
| R6-10 BIOS-y | spełnione po decyzji Q3 | trasy wymagają konta; pakiet zawiera tylko pliki o nazwach znanych z katalogu |
| R6-11 tożsamość gry | zmienione w 6b-5 | klucz z miejsca pliku w kolekcji: zmiana nazwy lub folderu ROM-u daje nową wersję i pusty folder zapisów (ADR 0022) |

## Drugi cykl

Przeczytany kod zadań `emu_check` i `emu_ingest`, kolejki pobierania GOG oraz aktualizacji pakietów na kliencie. Nowych
istotnych usterek nie znaleziono; prób awarii na działającym serwerze nie było.

- Nieudana pozycja emulatora nie blokuje pozostałych; ponowienie następuje przy następnym sprawdzeniu, raz na dobę.
- Pusta kolejka przy grach „do pobrania” wynika z ustawienia `gog.auto_download` albo wyboru dla gry, nie z błędu
  kolejki.
- Klient czeka na koniec gry na tym samym wątku, który instaluje pakiety, więc aktualizacja nie rusza działającego
  emulatora.

## Otwarte

- Nieudane pobranie emulatora czeka na ponowienie do doby (albo na przycisk w panelu).
- Zamknięcie klienta w trakcie gry i ponowny start: aktualizacja może trafić na zajęty plik emulatora. Dziennik ją
  wznowi, ale do tego czasu pakiet jest niedokończony. Nie sprawdzone próbą.
- Pierwszy start klienta przy wyłączonym serwerze nadal pokazuje ekran ładowania przez jedną próbę połączenia (ok. 30 s na
  adres).
- Gra zainstalowana przed 6b-13 działa bez serwera dopiero po jednym otwarciu z serwerem.
- Emulatory bez przekierowania zapisów (Dolphin, PPSSPP, RPCS3, Vita3K i inne) mają jeden folder na wszystkie konta.
- Zapis do bazy przy pobieraniu gier z tysiącami małych plików zajmuje ponad połowę czasu (log serwera 2026-12-22): do
  Etapu 7 (wydajność).
- Test limitu połączeń TLS raz przekroczył czas; 264 powtórzenia przeszły, przyczyna nieznana.
