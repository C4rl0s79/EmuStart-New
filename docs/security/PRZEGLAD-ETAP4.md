# Przegląd bezpieczeństwa Etapu 4 (R4-14) — 2026-12-07

Stan: `main` po scaleniu PR #30 (`8408cb9`) i poprawkach z tego przeglądu (4h-4). Przegląd ręczny: wymagania R4 z
`THREAT-MODEL.md` zestawione z testami w repozytorium, potem przejrzenie powierzchni ataku dodanych w Etapie 4.

Zakres: pobieranie i składanie plików (`PackageInstaller`), aktualizacje i dziennik, wznowienia (bitmapa
chunków), operacje na katalogu gry, uruchamianie gier, sesja i pin TLS klienta, strumieniowanie chunków na
serwerze, szkielet UI.

## Wymagania R4

| Wymaganie | Stan | Dowód (testy) |
|---|---|---|
| R4-01 zły chunk: odrzucenie, ponowienie z odstępem, błąd | spełnione (4h-4) | `R4-01: zly chunk z serwera…` (3 pobrania, 0,2 s + 0,4 s, plik nie powstaje) |
| R4-02 indeks z innym `package.id` / innym SHA-256 | częściowo | `package.id`: `check_index_package` (`test_manifest.cpp`); SHA-256 — patrz „Otwarte” |
| R4-03 chunk dekompresujący się do `size+1` | spełnione | `Inflate R3-04: dokladnie size…`; `mf::verify_chunk` przed każdym zapisem |
| R4-04 wznowienie z zepsutą bitmapą | spełnione | `Bitmapa chunkow: … zly chunk ponownie`; chunki z bitmapy sprawdzane SHA-256 z pliku, potem SHA-256 całego pliku |
| R4-05 zła kolejność / luka przed podmianą | spełnione | SHA-256 całego pliku przed zmianą nazwy (`build_file`); walidacja manifestu odrzuca dziury (`Manifest: chunki - dziura…`) |
| R4-06 chunki użyte ponownie po 410 | spełnione | `Aktualizacja: wersja wycofana w trakcie (410)`; `local_chunk` liczy SHA-256 z dysku przy każdym użyciu |
| R4-07 junction przy instalacji, aktualizacji, deinstalacji | spełnione (4h-4) | `R4-07: junction jako katalog gry i w srodku gry…`; `Launcher: … junction odrzucone` |
| R4-08 wiersz poleceń bez powłoki, tylko `.exe` | spełnione | `quote_argv: CommandLineToArgvW…` (z `%PATH%`, `^`, `&`, `\|` od 4h-4); `Launcher: exe spoza manifestu, nie .exe…`; `CreateProcessW` z jawnym `lpApplicationName` |
| R4-09 pin TLS: niezgodny odcisk, nic nie wychodzi | spełnione | `es_net R3-11: inny klucz serwera…` (atrapa rejestruje bajty) |
| R4-10 log klienta z kanarkami | nie dotyczy (dziś) | klient nie ma logu do pliku ani konsoli; wraca razem z pierwszym logiem klienta |
| R4-11 `ImageProvider` tylko `image://es/<sha256>` | przeniesione do Etapu 5 | szkielet UI nie wyświetla obrazów z danych (okładki rysowane w QML z tytułu) |
| R4-12 limity pamięci manifestu | częściowo | limity 500 tys. plików i 64 MiB egzekwowane; budżet pamięci — patrz „Otwarte” |
| R4-13 `.es-new` — istniejący plik/reparse | spełnione (4h-4) | `R4-13: .es-new jako junction…`; `OffsetFile: … istniejacy plik nie jest otwierany` |
| R4-14 przegląd | ten dokument | — |

## Powierzchnia ataku Etapu 4

1. **Pliki gry na dysku klienta (T-38).**
   - **Znalezisko (naprawione w 4h-4):** reparse pointy były sprawdzane tylko przy uruchamianiu gry. Instalacja,
     aktualizacja (kroki dziennika) i deinstalacja szły przez junction założony w katalogu gry. Gra może taki
     junction założyć sama między instalacją a aktualizacją, a wtedy usuwanie albo podmiana plików trafiłyby
     poza `<root>`.
   - Teraz `no_reparse` sprawdza każdy istniejący składnik ścieżki od katalogu gier do pliku przed każdą
     operacją. Deinstalacja najpierw sprawdza wszystkie ścieżki, a dopiero potem usuwa.
   - Ryzyko szczątkowe: TOCTOU między sprawdzeniem a operacją. Wykorzystanie wymaga procesu z prawami
     użytkownika, który i tak może zmienić te pliki. Zamknięcie przez otwieranie uchwytów względem katalogu
     (`NtCreateFile` z `RootDirectory`) zostaje na później.
2. **Pobieranie i składanie plików (T-37, T-39).**
   - Każdy chunk sprawdzany (`csize`, dekompresja dokładnie do `size`, SHA-256) przed zapisem pod offsetem.
     Cały plik sprawdzany SHA-256 przed zmianą nazwy.
   - Bitmapa wznowień to tylko optymalizacja: chunki z bitmapy są ponownie czytane z pliku i sprawdzane.
   - **Znalezisko (naprawione w 4h-4):** zły chunk kończył instalację od razu, bez ponowienia. Teraz są
     3 próby z rosnącym odstępem.
3. **Aktualizacje i dziennik.**
   - Kroki dziennika są idempotentne, `recover()` kończy przerwaną podmianę. Pliki `keep` nie są nadpisywane.
   - Od 4h-4 każdy krok sprawdza reparse pointy jak instalacja.
4. **Uruchamianie gier.**
   - `exe` musi być plikiem z manifestu z rozszerzeniem `.exe`, bez reparse pointów w ścieżce.
   - `CreateProcessW` z jawną ścieżką programu i wierszem poleceń zbudowanym pod `CommandLineToArgvW`, bez
     `cmd.exe`.
   - Bez uwag.
5. **Sesja i sieć klienta.**
   - Pin SPKI bez automatycznej zmiany. Token odnawiany przed końcem ważności; po unieważnieniu urządzenia sesja
     przestaje działać.
   - `device.bin` zaszyfrowany (DPAPI), plik zmieniony traktowany jak obcy.
   - Bez uwag.
6. **Serwer: strumieniowanie chunków (4h-3).**
   - Chunk wysyłany po 1 MiB z pliku pod dzierżawą GC (T-87). Rozmiar pliku sprawdzany względem `csize` przed
     wysyłką.
   - 8 pobrań chunka 32 MiB naraz: +9,2 MiB pamięci serwera (Debug), +8,9 MiB (Release, CI).
   - Bez uwag.

## Poprawki w ramach przeglądu (4h-4)

- `no_reparse` przed każdą operacją na pliku gry (R4-07, R4-13).
- Ponowienie złego chunka: 3 próby, odstęp 0,2 s i 0,4 s (R4-01).
- `parse_manifest`: drzewo JSON odczytu zwalniane przed kontrolnym ponownym zapisem. Szczyt pamięci przy
  manifeście 54 MiB w Release spadł z +531 MiB do +343 MiB (R4-12).
- Testy: R4-01, R4-07, R4-13, R4-12 (`[budget]`), znaki powłoki w `quote_argv` (R4-08).

## Otwarte

- **R4-12, budżet 200 MB:** ~~największy manifest mieszczący się w limicie dokumentu 64 MiB (54 MiB, 230 tys. plików)
  zajmuje przy parsowaniu +343 MiB (Release). Wymóg zakłada 500 tys. plików w 200 MB, a 500 tys. plików nie
  mieści się w 64 MiB, więc wymaganie trzeba uzgodnić z limitem dokumentu. Do decyzji użytkownika w Etapie 5:
  parser strumieniowy (bez drzewa JSON) albo zmiana budżetu. Test `[budget]` pilnuje 384 MiB, żeby nie było
  regresji.~~
  **Zamknięte decyzją użytkownika (2026-12-07), wdrożone w Etapie 5-0:** limit dokumentu 256 MiB, 1 mln plików,
  bez parsera strumieniowego; budżet ~1,5 GB (Release: 237 MiB → +1561 MiB, próg testu 1,6 GiB).
- **R4-02, SHA-256 indeksu z `/updates/check`:** klient liczy SHA-256 odebranego indeksu i używa go jako
  identyfikatora wersji (adres chunków). Nie porównuje go z `index_sha256` z odpowiedzi `/updates/check`.
  Podstawienie indeksu wymaga dziś złamania kanału TLS z przypiętym kluczem. Porównanie warto dodać razem
  z harmonogramem aktualizacji w Etapie 5.
- **R4-10:** do zrobienia razem z pierwszym logiem klienta.
- **R4-11:** do zrobienia razem z pierwszym obrazem z danych w UI (Etap 5).
- **T-38, TOCTOU:** opisane wyżej (punkt 1).

**Werdykt:** dwie luki znalezione w Etapie 4 zostały naprawione w 4h-4: operacje na plikach przez junction
(R4-07, R4-13) i brak ponowienia złego chunka (R4-01). Wymagania R4-02 i R4-12 są spełnione częściowo, a R4-12
wymaga decyzji użytkownika. R4-10 i R4-11 czekają na funkcje, których klient jeszcze nie ma.
