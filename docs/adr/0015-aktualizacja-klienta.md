# ADR 0015: aktualizacja klienta z serwera EmuStart

**Status:** przyjęta (O-9, 2026-11-25), zmieniona 2026-12-24 (8-1, niżej). Zamyka T-79 i rozbieżność z THREAT-MODEL §0 pkt 5.

## Kontekst
Klient łączy się tylko z serwerem (ARCHITECTURE §3). Użytkownik wybrał aktualizację z serwera EmuStart: serwer pobiera wydanie z GitHub Releases i sprawdza podpis, bez Authenticode w 1.0 (O-9). Klient jest przenośny (ADR 0014), więc program leży w `<root>/app/`, zapisywalnym przez użytkownika, i działa w trakcie sprawdzania.

## Decyzja
- **Wydanie (pipeline `release.yml`):** ZIP klienta Windows i `release.json`:
  ```json
  {"api":1,"files":[{"path":"app/es-client.exe","sha256":"…","size":123}],"min_server":"1.0.0",
   "product":"es-client-windows","published_at":1764068400000,"version":"1.0.1"}
  ```
  kanoniczny JSON (reguły es-manifest-v1 §2) podpisany Ed25519 (`release.json.sig`). Klucz prywatny tylko w chronionym środowisku GitHub z wymaganym zatwierdzeniem (T-80). Klucz publiczny wkompilowany w serwer i w klienta (nowy klucz, D11).
- **Serwer:** zadanie `client_release_check` (co `client.check_interval`, domyślnie 24 h) pyta `api.github.com` o najnowsze wydanie repozytorium z pliku konfiguracyjnego serwera (nie z API). Pobiera `release.json`, podpis i ZIP do kwarantanny, sprawdza podpis, `product`, `version` > ostatnio przyjętej i SHA-256 każdego pliku. Wynik publikuje jako pakiet `client:windows` (`PackageKind client_app`, jedna jednostka `files`, `ReleaseSourceType client_release`) i trasę `GET /client/release` (podpisane bajty `release.json` + podpis). Niezgodność → wydanie odrzucone, wpis w `audit_log`, alarm w panelu lokalnym.
- **Klient:** przy sprawdzaniu aktualizacji (ADR 0002) woła `GET /client/release`:
  1. weryfikuje podpis **własnym** kluczem publicznym, zanim odczyta pole;
  2. `product` zgodny, `version` > zainstalowanej (anti-rollback; niższej wersji nie instaluje nigdy), `api` obsługiwane, `min_server` spełnione;
  3. pobiera pakiet `client:windows` zwykłym mechanizmem (diff względem bieżącego `app/`, tylko zmienione chunki) do `<root>/app.new/`;
  4. sprawdza, że lista plików i SHA-256 w manifeście pakietu są **identyczne** z podpisanym `release.json`; inaczej przerywa.
- **Podmiana procesem zewnętrznym z kopią i rollbackiem (`<root>/EmuStart.exe` = `es-launcher`):**
  1. klient zapisuje `client_update.state = staged`, kopiuje `client.sqlite` do `<root>/data/backup/client-<wersja>.sqlite` i uruchamia `EmuStart.exe --apply-update`, po czym kończy pracę;
  2. launcher czeka na zakończenie procesu klienta (uchwyt procesu, limit 60 s), zmienia nazwy `app/` → `app.old/`, `app.new/` → `app/` (rename w obrębie jednego wolumenu), uruchamia nowy klient z `--post-update`;
  3. nowy klient po udanym starcie (baza otwarta, migracje wykonane, połączenie z serwerem albo poprawny tryb offline) zapisuje znacznik sukcesu; launcher usuwa `app.old/`;
  4. brak znacznika w 120 s albo awaria nowego klienta dwa razy z rzędu → rollback: `app/` → `app.failed/`, `app.old/` → `app/`, przywrócenie kopii `client.sqlite`, start starego klienta z komunikatem; wersja zapamiętana jako nieudana i nieinstalowana automatycznie ponownie;
  5. przerwanie w dowolnym kroku: launcher przy następnym starcie kończy albo cofa operację według `client_update.state` i obecności katalogów.
- **Aktualizacja samego launchera:** nowy `EmuStart.exe` jest w pakiecie jako `app/launcher/EmuStart.exe`; nowy klient po sukcesie podmienia `<root>/EmuStart.exe` przez rename (działający plik można przenieść, nie usunąć), stary usuwany przy następnym starcie.
- **Bez UAC i bez Authenticode** w 1.0. SmartScreen może ostrzegać przy pierwszym uruchomieniu (zaakceptowane, O-9).
- **Serwer** aktualizuje administrator ręcznie na komputerze serwera (poza zakresem tego ADR).

## Konsekwencje
- Kompromitacja serwera nie pozwala podmienić programu klienta, bo klient sprawdza podpis własnym kluczem. Pozwala co najwyżej wstrzymać aktualizacje (atak zamrożenia), czego nie chronimy.
- Wyciek klucza podpisu = RCE na wszystkich klientach; dlatego klucz tylko w chronionym środowisku CI z zatwierdzeniem, a procedura rotacji (nowy klucz w kolejnym wydaniu podpisanym starym) jest opisana w Etapie 8.
- Rollback bazy po nieudanej migracji jest możliwy dzięki kopii; dane zapisane przez nową wersję między startem a awarią są tracone.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-12-24 (8-1, decyzja użytkownika): bez GitHuba. Obowiązuje poniższe zamiast odpowiednich punktów decyzji.
  - Wydanie robi `tools/publish_client.py` na komputerze budującym i wgrywa je do `<dane serwera>/clients`: ZIP oraz
    `windows.json` z podpisanym opisem (wersja, plik, rozmiar, SHA-256). Klucz prywatny leży tylko na tym komputerze.
  - Serwer niczego nie pobiera i nie sprawdza podpisu: `GET /client/{platform}/release` i `/client/{platform}/file`, a strona
    serwera daje ten sam ZIP. Podpis sprawdza klient, starszej ani tej samej wersji nie przyjmuje.
  - Program leży wprost w `<root>`, więc podmieniane są pojedyncze zmienione pliki, każdy jednym `MoveFileEx`, z kopiami w
    `<root>/update/old`. Po przerwaniu klient przy starcie oddaje sterowanie launcherowi, który cofa podmianę.
  - `es-launcher` działa z kopii w `<root>/update/run`, więc może podmienić też siebie.
  - Próba nowej wersji: potwierdzenie po otwarciu bazy i okna w 120 s; inaczej wracają pliki i baza klienta.
  - Klient trzyma `data/client.lock`, launcher `data/update.lock`; podmiana rusza dopiero, gdy żaden klient z tego folderu nie działa.
  - Wersja bez potwierdzenia, przerwana np. zanikiem prądu, dostaje jeszcze jeden start, potem jest cofana. Gdy klient w ogóle się nie
    ładuje, `es-launcher.exe` uruchomiony z folderu programu dokańcza cofanie.
- 2026-12-24 (8-2, uwaga użytkownika): GitHub wraca jako źródło dla serwerów, bo samo wgrywanie działało tylko u autora.
  - Zadanie `client_release_check` (raz na dobę i przy starcie bez wydania) bierze najnowsze wydanie z repozytorium zapisanego w
    programie, sprawdza podpis przed pobraniem ZIP-a, potem SHA-256. Starszego ani tego samego nie pobiera. Klienci dalej biorą
    program tylko ze swojego serwera i sprawdzają podpis sami.
  - `server_min` w podpisanym opisie: numer commita, który ostatnio zmienił `libs/api`. Starszy serwer nie bierze takiego klienta.
  - Podpis powstaje na komputerze budującym; GitHub nie zna klucza, więc przejęte konto nie podmieni klienta.
  - ZIP serwera w wydaniu nie jest podpisany: kto pobiera go ręcznie, ufa kontu na GitHubie (konto z 2FA). Podpis sprawdzi dopiero
    aktualizacja serwera z panelu (plan 8-3).
  - Świeży serwer bez wydania przyjmie każde podpisane wydanie, także starsze; klienci starszego od siebie nie zainstalują.
- 2026-12-24 (8-3): serwer aktualizuje się z panelu tym samym mechanizmem (`libs/update`).
  - Paczka serwera ma własny opis `serwer.json` (`product: es-server`, ten sam klucz). `client_release_check` pobiera nowszą do
    `<dane>/server-release`; instaluje tylko administrator w panelu lokalnym (`POST /admin/server/update`).
  - Podpis, SHA-256 i wersja są sprawdzane jeszcze raz przy instalacji. Rozpakowuje `es-extract` do `<root>/server-update/new`.
  - Klient i serwer mogą leżeć w jednym folderze. Launcher bierze wspólną `es-update.lock`; `es-server.lock` trzymają wspólnie
    wszystkie serwery z folderu, a podmiana czeka, aż zamknie się ostatni. Gdy drugi program trzyma wspólny plik (np. Qt), podmiana
    się nie udaje i wraca poprzednia wersja. Po cofnięciu jednego programu wspólne pliki mogą być starsze niż drugi program.
  - Co się nie udało, launcher dopisuje do `log.txt` w folderze aktualizacji.
  - Próba serwera nie ma limitu czasu: kopia bazy przed zmianą układu bywa długa. Kończy ją potwierdzenie albo koniec procesu.
  - Launcher nie kopiuje bazy. Gdy po cofnięciu jest nowsza od programu, serwer bez pytania przywraca tylko kopię zrobioną po
    rozpoczęciu tej aktualizacji. O starszą pyta, a bez okna nie startuje. Nowsza baza zostaje obok.
