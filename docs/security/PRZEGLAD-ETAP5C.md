# Przegląd bezpieczeństwa Etapu 5c (R5-12, część kliencka) — 2026-12-12

Stan: gałęzie PR #61–#69 (5c-1a … 5c-3) i poprawka z tego przeglądu (5d). Przegląd ręczny: wymagania R5-09
i R5-10 z `THREAT-MODEL.md` w wersji po ADR 0010 (klient bez pomocnika `es-elevate`, decyzja O-1) zestawione
z testami, potem przejrzenie powierzchni ataku dodanych w 5c.

Zakres: finalizacja gier GOG u klienta (`GogFinalizer`, `gog_script`), wpisy HKCU i HKLM, instalatory redist
z UAC (`gog_redist`, `run_redist_checked`), akcje gry (instalacja z wyborem języków, NAPRAW, GRAJ z ponowieniem
HKLM), kontrola tożsamości serwera w pipe panelu (ścieżki NT).

## Wymagania

| Wymaganie | Stan | Dowód |
|---|---|---|
| R5-09 HKLM: `pid` spoza `^[0-9]+$`, `..`, `\`, typy, limity | spełnione (po ADR 0010) | `GOG skrypt: setRegistry - galezie, typy, klucze systemowe`, `plik .reg - ucieczki, typy…`; `allowed_subkey` + `check_reg_value` |
| R5-09 plik kroków zmieniony po odczycie | spełnione w kodzie, bez testu | `import_hklm`: plik `.reg` `CREATE_NEW`, ponowne otwarcie bez współdzielenia zapisu, porównanie treści, uchwyt do końca `reg.exe`; `reg.exe` z `GetSystemDirectoryW` |
| R5-09 krok ACL | nie dotyczy | usunięty decyzją O-1 (ADR 0010) |
| R5-09 redist: inny SHA-256, bez podpisu, podpis spoza allowlisty | spełnione | `GOG redist: niepodpisany instalator odrzucony przed UAC` (prawdziwe `WinVerifyTrust`), `argumenty z tablicy…allowlista` |
| R5-09 redist: plik zmieniony po weryfikacji | spełnione inaczej niż w wymaganiu | zamiast kopii w katalogu chronionym (wymagałaby pomocnika z prawami administratora): jeden uchwyt bez współdzielenia zapisu i usuwania od SHA-256 i podpisu do końca instalatora |
| R5-09 nieznany typ kroku | spełnione | `GOG skrypt: akcje z allowlisty…`; nieznany redist pomijany z wpisem w dzienniku (decyzja użytkownika 2026-12-12) |
| R5-10 `exe` spoza manifestu, `..`, `.bat` | spełnione | `Launcher: exe spoza manifestu, nie .exe, katalog spoza gry i junction odrzucone` |

## Powierzchnia ataku Etapu 5c

1. **Wpisy HKLM jednym oknem UAC (T-30/T-31).**
   - Okno UAC pokazuje `reg.exe` (Microsoft), nie treść wpisów: gracz nie widzi, co zatwierdza. Granice:
     tylko `HKLM\Software\<dostawca>\…`, lista zakazów (`Microsoft`, `Classes`, `Policies`, `Clients`,
     `Wow6432Node`, `RegisteredApplications`), typy i długości z `check_reg_value`, klucz musi należeć do
     wartości kroku.
   - **Znalezisko (naprawione w 5d):** lista zakazów nie obejmowała `Software\Khronos`. Warstwy Vulkan
     (`ImplicitLayers`) i sterowniki OpenCL (`Vendors`) to ścieżki DLL ładowanych do każdego procesu tych API,
     także podniesionego i innych użytkowników. Teraz zakazane (`khronos`), test w `test_gog_script.cpp`.
   - Ryzyko szczątkowe: przejęty serwer może przez skrypt gry zapisać inne klucze `HKLM\Software\<dostawca>`
     (np. ścieżki instalacji innych programów) po jednej zgodzie UAC. Przejęty serwer i tak uruchamia kod
     u gracza przez pliki gry; wpis HKLM dokłada prawa administratora. To ten sam problem co O-3 (podpis
     indeksów kluczem offline), poza 1.0.

2. **Instalatory redist z UAC (T-33).**
   - Podpis Authenticode z łańcuchem do zaufanego korzenia i dokładną nazwą podmiotu z allowlisty
     (`Microsoft Corporation`, `NVIDIA Corporation`); odwołania certyfikatów nie są sprawdzane (instalacja bez
     sieci, ADR 0010). Argumenty z tablicy klienta, nie z pakietu. Okno UAC pokazuje prawdziwego wydawcę.
   - **Znalezisko (otwarte, decyzja użytkownika):** instalator uruchamiany z podniesieniem leży w katalogu
     zapisywalnym przez użytkownika (`<root>/redist/<id>/…`). Proces z prawami użytkownika może podłożyć obok
     niego DLL (np. `version.dll`), którą stary instalator załaduje jako administrator. Instalatory Microsoft
     oparte na WiX Burn (VC++ 2012 i nowsze) ładują DLL bezpiecznie; starsze (VC++ 2005/2008, DirectX
     `dxsetup`) mogą tego nie robić. Sprawdzenie zawartości katalogu przed oknem UAC nie zamyka wyścigu (okno
     czeka na gracza). Możliwości: (a) zaakceptować — UAC nie jest granicą wobec złośliwego procesu tego samego
     użytkownika; (b) uruchamiać tylko redist oparte na Burn, starsze pomijać z wpisem w dzienniku;
     (c) katalog chroniony wymaga pomocnika z prawami administratora, odrzuconego w O-1. Rekomendacja: (a)
     z dopiskiem w dokumentacji użytkownika, (b) gdyby gry ze starymi redist okazały się rzadkie.

3. **Pliki wsparcia i skrypt gry (T-32).**
   - Kopie `supportData` i cele skryptu: `safe_rel`, tylko katalog gry i znane foldery użytkownika, sprawdzenie
     punktów ponownej analizy w ścieżce przed zapisem. Bez uwag poza TOCTOU opisanym w przeglądzie Etapu 4
     (T-38).

4. **Akcje gry (5c-3).**
   - Języki, nazwy bibliotek i komunikaty idą do UI jako zwykły tekst (`Text.PlainText`, lint
     `check_qml_text.py`). Wybór języków filtrowany do języków indeksu (`chosen_selection`). NAPRAW tylko
     wskazuje uszkodzone pliki, niczego nie usuwa. Bez uwag.

5. **Pipe panelu (5c-1g).**
   - Porównanie obrazu procesu serwera w postaci NT (`PROCESS_NAME_NATIVE` i `GetFinalPathNameByHandleW`).
     Dowiązanie w miejscu oczekiwanego pliku rozwiązuje się do celu: kto może je założyć, kontroluje też
     oczekiwany plik. Brak pliku = odrzucenie. Bez uwag.

## Poprawki w ramach przeglądu (5d)

- `allowed_subkey`: `Software\Khronos` zakazany (test).

## Otwarte

- **T-33, DLL obok instalatora redist:** ~~decyzja użytkownika (punkt 2).~~ **Zamknięte decyzją użytkownika (2026-12-12): wariant (a)** — stare biblioteki są potrzebne starym grom, ryzyko zaakceptowane; dodatkowo PhysX i XNA (`.msi` przez `msiexec`, 5e-2).
- **R5-09, test zmiany pliku `.reg` w trakcie:** kod sprawdza, test wymaga symulacji drugiego procesu; do dopisania
  razem z testami odporności klienta.
- **Prawdziwe okna UAC** (redist Microsoftu, HKLM po 5c-1e): niesprawdzone w tej sesji, czekają na użytkownika.

**Werdykt:** jedna luka znaleziona i naprawiona (zapis do `Software\Khronos`). Jedno ryzyko wymaga decyzji
użytkownika (DLL obok starego instalatora redist). Wymagania R5-09 (w wersji po ADR 0010) i R5-10 są spełnione;
zmiana pliku `.reg` w trakcie jest sprawdzana w kodzie, ale nie ma testu.
