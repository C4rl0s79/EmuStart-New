# EmuStart New: model zagrożeń (Etap 1)

Stan: zaakceptowany przez użytkownika 2026-11-25 razem z Etapem 1 (z sekcją „Status rewizji”). Autor: przegląd bezpieczeństwa projektu, 2026-11-25. Kodu jeszcze nie ma, więc oceniam dokumenty, nie implementację.

Przeczytane: `docs/SPECIFICATION.md`, `CLAUDE.md`, `docs/ARCHITECTURE.md`, `docs/adr/0001–0008, 0010, 0012`, `docs/spec/es-manifest-v1.md`, `docs/spec/enums.md`, `docs/db/*.md`, `docs/plan/ETAPY.md`, `docs/etap0/PODSUMOWANIE.md`, `AUDYT-EMUSTARTNXT.md` §7.2, `AUDYT-GOGGUI.md` §10, `AUDYT-EMULATORY.md` §11. ADR 0009, 0011 i 0013 przejrzałem tylko pod kątem słów kluczowych. Starego kodu nie czytałem, więc numery linii z audytów traktuję jako cytaty.

Skróty priorytetów: **K** krytyczny, **W** wysoki, **S** średni, **N** niski.

## 0. Wnioski najważniejsze

1. **`es-elevate` (ADR 0010) jest dziś zaprojektowany tak, że daje podniesienie uprawnień każdemu procesowi tego samego użytkownika.** SHA-256 pliku kroków, podany w wierszu poleceń przez nieuprzywilejowanego klienta, niczego nie uwierzytelnia, bo atakujący podaje i plik, i skrót. Jedyną barierą jest zamknięta allowlista kroków i okno UAC, a allowlista ma dziś luki (ACL katalogu, uruchomienie redist, korzenie instalacji). Szczegóły: §3.5, T-30 do T-35.
2. **Serwer jest korzeniem zaufania dla całego kodu uruchamianego na klientach** (gry, emulatory, rdzenie, `exe` z manifestu). Kompromitacja serwera lub magazynu oznacza wykonanie kodu na wszystkich klientach. Łańcuch hashy chroni tylko przed manipulacją w drodze i uszkodzeniem danych, nie przed złośliwym wydawcą ani serwerem. Dlatego wejście do magazynu (GOG, GitHub, buildbot, archiwa) jest najważniejszą granicą zaufania w projekcie.
3. **`tofu_pinned` i `github_digest` nie chronią przed złośliwym nowym wydaniem.** `digest` GitHuba liczy GitHub z wgranego pliku, więc gwarantuje spójność z tym, co wgrał wydawca, nie jego uczciwość. Przy polityce `auto` nowy emulator trafia do wszystkich klientów bez ludzkiego przeglądu (T-24).
4. **Powierzchnia parserów obrazów, czcionek i archiwów** (libwebp, libpng, libjpeg-turbo, libarchive, Qt, WOFF2) jest realna. Klasa błędów już raz wystąpiła w praktyce (heap overflow w libwebp, CVE-2023-4863). Najtańsza skuteczna obrona: klient nigdy nie dostaje bajtów źródłowych z internetu, tylko warianty ponownie zakodowane przez serwer (§3.9, §3.10).
5. **Dwie rozbieżności w dokumentach.** ARCHITECTURE §3 mówi, że klient łączy się tylko z serwerem, a `ARCHITEKTURA-I-PLAN.md` P16 przewiduje aktualizację klienta z GitHub Releases. Trasy `/themes` nie mają trasy wgrywania motywów, więc kto i jak je wgrywa, jest nieokreślone. Dodatkowo nie ma opisu bootstrapu pierwszego administratora ani aktualizacji klienta poza jedną linią w ETAPY (Etap 8).

## 1. Zasoby i granice zaufania

### 1.1 Zasoby (co chronimy)

| Zasób | Gdzie | Dlaczego ważny |
|---|---|---|
| Refresh/access token GOG, klucze IGDB, Steam, SteamGridDB | `secrets.bin` (serwer) | utrata konta GOG, nadużycie API |
| Klucz prywatny TLS serwera | `<server_data>/tls/` | podszycie się pod serwer wobec klientów z przypiętym odciskiem |
| `device_token` | Credential Manager (klient), hash w `devices.token_hash` | pełna tożsamość urządzenia |
| Hasła, `pw_hash` argon2id | `users` | przejęcie kont |
| Magazyn treści (chunki, manifesty, indeksy) | `store/` | integralność = bezpieczeństwo kodu uruchamianego na klientach |
| Biblioteka GOG, ROM-y, BIOS-y | `store/`, `rom_roots` | wartość i ekspozycja prawna (§5) |
| Integralność systemu użytkownika | dysk klienta | gry i emulatory to kod wykonywany z uprawnieniami użytkownika |
| Uprawnienia administratora na kliencie | `es-elevate` | podniesienie uprawnień |
| Dostępność serwera | proces serwera, dysk | DoS na jedynym serwerze w domu |

### 1.2 Diagram granic zaufania

```
 INTERNET (niezaufany: treść i metadane zaufane tylko tyle, ile daje weryfikacja)
 ┌────────────────────────────────────────────────────────────────────────────────┐
 │ GOG (auth/embed/api/content-system/CDN)  GitHub (releases, assets)             │
 │ buildbot.libretro.com (brak sum)   IGDB / Steam Web API / SteamGridDB (obrazy, │
 │ HTML opisów)   DAT-y No-Intro/Redump (wgrywa admin)                            │
 └───────────────────────────────▲────────────────────────────────────────────────┘
        GRANICA G1: TLS do zewnętrznych hostów (wyłącznie serwer wychodzi w świat)
 ┌───────────────────────────────┴──────────────── SERWER (zaufany, host) ────────┐
 │ es-server: http/ws, auth, app, gog, emu, ImagePipeline, ArchiveExtractor        │
 │   kwarantanna → weryfikacja → ContentStore (chunki, manifesty, indeksy)         │
 │ dysk: server.sqlite, secrets.bin, tls/, store/, media/, themes/, logs/          │
 │ ROM roots (SMB/NAS: NIEZAUFANE jako zawartość: pliki, symlinki, archiwa)        │
 │ Archiwum GogGui (jednorazowe, tylko odczyt: dane niezaufane do weryfikacji)      │
 └───────────────────────────────▲────────────────────────────────────────────────┘
        GRANICA G2: sieć LAN / Tailscale (filtr adresów + TLS 1.3 z przypięciem
                    + device_token → access_token). Filtr adresów to druga linia.
 ┌───────────────────────────────┴──────────────── KLIENT (host użytkownika) ──────┐
 │ es-client (asInvoker): QML (dane z serwera = niezaufane do wyświetlania),        │
 │   DownloadEngine, Verifier, Launcher, EmuSession, parsery Qt (obrazy, czcionki)  │
 │ dysk: client.sqlite, manifests/, install_roots (gry, emulatory) , themes/        │
 │ Credential Manager (device_token)                                               │
 └──────────────┬─────────────────────────────────────────────────────────────────┘
        GRANICA G3: UAC (proces nieuprzywilejowany → administrator)
 ┌──────────────▼───────── es-elevate (requireAdministrator, allowlista kroków) ───┐
 │ wejście = plik kroków + SHA-256 w argv: ZAWSZE NIEZAUFANE (patrz §3.5)           │
 └─────────────────────────────────────────────────────────────────────────────────┘
        GRANICA G4: proces gry / emulatora (kod z magazynu, uprawnienia użytkownika)
        GRANICA G5: lokalny klient Steam (`steam://`), tylko stały schemat
        GRANICA G6: pipeline wydania (GitHub Actions, vcpkg, klucze Ed25519)
```

### 1.3 Co jest zaufane

| Zaufane (z zastrzeżeniami) | Niezaufane |
|---|---|
| Kod serwera i klienta z podpisanego wydania | Wszystko z internetu: odpowiedzi GOG/GitHub/IGDB/Steam, pliki z buildbota, HTML opisów, obrazy, archiwa 7z/zip |
| Serwer jako źródło pakietów **po** zatwierdzeniu do `current` (dla klienta jest korzeniem zaufania) | Zawartość `rom_roots` i archiwum GogGui (nazwy, symlinki, rozmiary, dokładne bajty) |
| Administrator jako człowiek (ale nie jego sesja: patrz T-61) | Dowolny proces tego samego użytkownika na kliencie (w kontekście `es-elevate` i `client.sqlite`) |
| Hasło argon2id, `device_token` jako dowód tożsamości | Adres IP źródła (filtr to nie uwierzytelnianie) |
| `libs/manifest` jako jedyny parser EsManifest/EsIndex | Pola `exe`, `args`, ścieżki z `goggame-*.info` i `*.script` (treść gry) |
| | Parametry tras i ciała żądań klientów, także uwierzytelnionych |

## 2. STRIDE per przepływ

Kolumny: ID | zagrożenie (kategoria STRIDE) | skutek | istniejące zabezpieczenie (źródło) | luka | wymagane zabezpieczenie | priorytet. Odwołania `R*` kierują do §4.

### 2.1 Rejestracja urządzeń, tokeny, sesje (ADR 0006)

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-01 | S: zgadywanie kodu rejestracji | konto bez zgody | kod 10 min, hash w bazie, limit 20/10 min → blokada 30 min (ADR 0006) | brak długości/entropii kodu; limit per adres (auth_throttle PK = addr) | kod ≥ 64 bit entropii (np. 13 znaków base32), limit także per kod i per konto, kod jednorazowy (`used_at`) | W |
| T-02 | S: `enroll/poll` po `id` zgłoszenia | kradzież `device_token` zatwierdzonego urządzenia | brak opisu | `enroll_pending` nie ma sekretu pollingu | losowy `poll_secret` (≥128 bit) zwracany przy `enroll`, porównywany w stałym czasie, token wydawany raz | W |
| T-03 | D: zalew `enroll_pending` | rozdęcie bazy, spam administratora | limit prób (tylko dla błędów) | brak limitu liczby oczekujących | max N oczekujących, TTL, limit per adres, trasa nie ujawnia stanu kont | S |
| T-04 | D: argon2id `OPSLIMIT_MODERATE` (ok. 256 MiB RAM na haszowanie) | wyczerpanie pamięci jednym zalewem logowań | throttle po adresie | throttle może następować po haszowaniu | semafor współbieżnych haszowań (≤2), throttle przed haszowaniem, stały czas odpowiedzi dla nieistniejącego loginu | W |
| T-05 | S: blokada 30 min per adres | atakujący z tego samego NAT-u blokuje prawowitego użytkownika | brak | blokada tylko po adresie | klucz blokady `(addr, login)` plus globalny licznik per login z wolniejszym narastaniem | N |
| T-06 | E/R: unieważnione urządzenie lub wyłączone konto używa `access_token` do 1 h | działanie po unieważnieniu | `device.revoked` zrywa WS (ADR 0006) | brak wymogu sprawdzania `revoked_at`/`disabled_at` przy każdym żądaniu | każde żądanie sprawdza `devices.state` i `users.disabled_at`; `DELETE /devices/{id}` kasuje `access_tokens` | W |
| T-07 | I: `device_token` w Credential Manager czytelny dla procesów użytkownika | przejęcie urządzenia (także administratora) | `CRED_PERSIST_LOCAL_MACHINE`? nieokreślone | brak step-upu dla operacji admina | trasy `/admin/secrets`, `/admin/gog/login/*`, `/admin/users`, import: wymagają świeżego hasła (token „admin-scope” 10 min) → R3-09 | S |
| T-08 | E: pierwszy administrator | przejęcie serwera przy bootstrapie przez HTTP | brak opisu | bootstrap niezdefiniowany | tylko lokalne CLI (`es-server --create-admin`), brak trasy HTTP tworzącej pierwszego admina | W |
| T-09 | T/S: porównanie tokenów | timing | `es_crypto` ma porównanie w stałym czasie (ARCHITECTURE §7) | brak wymogu użycia dla tokenów i kodów | wszystkie porównania sekretów przez jedną funkcję, test lintem | S |
| T-10 | I: `/info` bez uwierzytelnienia | wersja, `features`, odcisk | brak | ujawnia wersję (ułatwia dobór exploita) | tylko `server_id`, `api`; wersja szczegółowa po uwierzytelnieniu | N |

### 2.2 Transport TLS, filtr sieci, WebSocket

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-11 | S/T: MITM w LAN przy rejestracji | podszycie się pod serwer, kradzież hasła i `device_token` | przypięty odcisk z kodu/QR (ADR 0006) | odcisk wyłącznie z kanału poza pasmem; `GET /info` zwraca „odcisk” (samoopisowy, bezwartościowy do weryfikacji) | klient weryfikuje pin w handshake, **zanim** wyśle jakikolwiek nagłówek `Authorization`/hasło; niezgodność = twardy błąd bez „zaufaj nowemu” | K |
| T-12 | D/S: rotacja certyfikatu = ponowna rejestracja wszystkich urządzeń | presja na rozluźnienie pinu | brak | pin liczony z całego certyfikatu | pin SPKI (klucz publiczny), długa ważność, procedura wymiany klucza; ostrzeżenie w UI | S |
| T-13 | S: ruch bez TLS na loopbacku | podsłuch/nadużycie przez inny proces lokalny, DNS rebinding do 127.0.0.1 | „TLS 1.3 poza loopbackiem” (ADR 0006) | niezaszyfrowany HTTP po loopbacku domyślnie | HTTP na loopbacku tylko za jawną opcją; zawsze wymagane uwierzytelnienie i walidacja `Host` | S |
| T-14 | S: obejście filtra adresów | dostęp z internetu przez NAT/hairpin/reverse proxy | filtr RFC1918, CGNAT, ULA (ADR 0007) | adresy IPv4-mapped `::ffff:a.b.c.d`; `100.64/10` używane też przez ISP i węzły współdzielone w Tailscale | normalizacja IPv4-mapped przed sprawdzeniem; filtr po adresie peera TCP (nigdy `X-Forwarded-For`); reguła zapory Windows ograniczona do zakresów | S |
| T-15 | S/CSRF: przeglądarka użytkownika z DNS rebinding atakuje serwer w LAN | wywołania nieuwierzytelnionych tras (`/info`, `enroll`) | auth przez nagłówek (nie cookie), więc klasyczny CSRF odpada | brak walidacji `Host`, `Origin`; stary projekt miał ten błąd (AUDYT §7.2) | whitelist `Host`; `Origin` obecny na WS = odrzucenie; trasy POST wymagają `Content-Type: application/json` | S |
| T-16 | D: WS bez uwierzytelnienia (token w pierwszej wiadomości) | wyczerpanie gniazd/pamięci | brak opisu | okno przed uwierzytelnieniem | limit nieuwierzytelnionych WS (globalnie i per adres), termin 5 s na pierwszą wiadomość, max rozmiar wiadomości (np. 4 KB przed auth, 64 KB po) | W |
| T-17 | E: zdarzenia admin-only (`job.progress`, `gog.auth_required`) do użytkownika | wyciek stanu | wskazano odbiorcę `admin` (ARCHITECTURE §11) | filtrowanie przy wysyłce vs rola zmieniona w trakcie połączenia | rola sprawdzana przy każdej wysyłce; zmiana roli/unieważnienie zamyka WS; WS kończy się z ważnością `access_token` (1 h) lub wymaga odświeżenia w pasmie | S |
| T-18 | D: wolny konsument WS, wiele WS na urządzenie | pamięć hubu | łączenie delt 250 ms, ≤64 KB | brak limitów | limit połączeń per urządzenie (np. 2), limit bufora wysyłania, rozłączenie wolnych | S |
| T-19 | D: slowloris, duże nagłówki, ciała | wyczerpanie połączeń | brak | limity Beast niewymienione | `header_limit`, `body_limit` per trasa, timeouty odczytu, limit połączeń per adres i per urządzenie | W |

### 2.3 Autoryzacja i serwowanie danych

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-20 | E: pobranie BIOS-ów/ROM-ów/emulatorów bez `can_emulate` (nieaktualne: prawo usunięte decyzją Q3, każde konto może wszystko pobrać; chroni samo logowanie) | obejście decyzji E4/E11 (stary błąd `remote.py:319–322`) | `packages.required_perm`, `forbidden` w `/updates/check`, `GET /games/{id}/runtime` (ADR 0004) | autoryzacja musi działać na **każdej** trasie z hashem: `/manifests/{sha256}`, `/packages/{pkg}/index`, chunki, `/media` | jeden punkt kontroli `required_perm` per pakiet, test macierzowy rodzaj pakietu × trasa × uprawnienie (R3-12); `/manifests/{sha}` dozwolony tylko, gdy manifest należy do pakietu, do którego użytkownik ma prawo | W |
| T-21 | I: enumeracja katalogów (stary `/v1/bios?dir=`) | wyciek układu dysku | w nowym API brak takiej trasy | – | brak tras listujących katalogi serwera; test ścieżek | N |
| T-22 | T: path traversal przez parametry (`{sha256}`, `{theme}/{file}`, `{pid}`) | odczyt plików serwera | `safe_rel`; `sha256` budowane z hex (z konwencji) | brak jawnego wymogu | `sha256` walidowane `^[0-9a-f]{64}$` zanim dotkną systemu plików; `file` z `/themes` wyłącznie z indeksu; test traversal | W |
| T-23 | D: `/updates/check` (≤1000), wielkie `POST` | CPU i pamięć | limit 1000, budżet 50 ms (ARCHITECTURE §10) | brak limitu rozmiaru ciała i walidacji | `body_limit` 256 KB (decyzja użytkownika 2026-11-30, zgodnie z `openapi.yaml`), 1001 pozycji → 422 `validation_failed`, deduplikacja, walidacja hex, rate limit per urządzenie | S |

### 2.4 Aktualizacja emulatorów i rdzeni (serwer)

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-24 | T/E: złośliwe nowe wydanie emulatora (przejęte konto wydawcy, przejęty buildbot) | wykonanie kodu na wszystkich klientach | `digest` GitHuba, sumy wydawcy, `tofu_pinned` + zatwierdzenie (ADR 0004; §6.5 krok 2–5) | polityka `auto` dla wydań z `digest` wprowadza kod bez przeglądu; `digest` nie chroni przed złośliwym wydawcą; zatwierdzenie `tofu_pinned` nie pokazuje administratorowi nic, na czym mógłby oprzeć decyzję | domyślnie opóźnienie (np. 72 h) przed `current` także dla `auto` oraz możliwość natychmiastowego `rejected`/`retired`; ekran zatwierdzenia pokazuje: wersję, URL, skróty, rozmiar, listę zmian plików względem poprzedniej wersji, nowe `exe`; Authenticode podpisujących, gdy plik jest podpisany | W |
| T-25 | T: buildbot bez sum, wybór „najwyższej wersji katalogu” | podstawienie rdzeni; zatrucie przez katalog o fałszywie wysokiej wersji | HTTPS, `tofu_pinned`, niezmienny `sha256` wersji (§6.5 krok 4) | brak reguły formatu wersji i skoku wersji | wersja musi pasować do `^\d+\.\d+\.\d+$` i nie przeskakiwać o więcej niż konfigurowalną wartość bez zatwierdzenia; `manual` zawsze dla `tofu_pinned` | W |
| T-26 | T: ta sama wersja, inny hash | cicha podmiana | `emulator_releases.sha256` niezmienny → `rejected` + alarm (§6.5 krok 4) | alarm bez kanału powiadomienia | zdarzenie dla administratora, wpis w `audit_log`, test (R6-05) | S |
| T-27 | T: zip-slip, dowiązania, hardlinki, bomby kompresji, pamięć słownika LZMA (7z) w libarchive | zapis poza korzeniem, wyczerpanie dysku/RAM, RCE przez błąd parsera | libarchive, `safe_rel`, bez dowiązań, limity (§6.5 krok 3) | brak izolacji procesu; brak limitów pamięci słownika, głębokości, współczynnika kompresji, liczby plików | ekstrakcja w osobnym procesie (Job Object / ograniczone uprawnienia, bez sieci), limity: całkowity rozmiar, liczba wpisów, współczynnik, pamięć; wpisy czytane strumieniowo i zapisywane własnym kodem przez `safe_join` (nie przez `ARCHIVE_EXTRACT_*`); odrzucenie szyfrowanych, hardlinków, urządzeń; wersja libarchive przypięta w baseline vcpkg i aktualizowana | W |
| T-28 | S/SSRF: URL-e z odpowiedzi GitHub (`browser_download_url`), przekierowania | żądania do sieci wewnętrznej z serwera | „HTTPS obowiązkowy” (ARCHITECTURE §6.5) | brak allowlisty hostów i kontroli adresu docelowego | allowlista hostów per źródło, kontrola adresu IP po rozwiązaniu DNS (blok RFC1918/loopback/link-local), limit przekierowań (≤3, tylko HTTPS, wyłącznie hosty z allowlisty) | W |
| T-29 | T: katalog `emulators.json` edytowalny przez API (`/admin/emulators`) | admin (lub przejęta sesja) zmienia `source_ref`/`asset_regex` | katalog jako dane serwera (ADR 0004) | `/admin/emulators` nie edytuje katalogu (tylko decyzje o wydaniach, 6b-9a); `asset_regex` może powodować ReDoS | `source_ref`, `asset_regex`, `emulator_policy` tylko w pliku danych wydania lub po step-upie; regex przez silnik liniowy (RE2) albo limit czasu | S |

### 2.5 `es-elevate` i finalizacja GOG (ADR 0010)

Przepływ: klient zapisuje plik kroków, liczy jego SHA-256, uruchamia `es-elevate` przez UAC z hashem w argv; pomocnik porównuje hash i wykonuje kroki z allowlisty.

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-30 | E: dowolny proces użytkownika uruchamia `es-elevate` z własnym plikiem i własnym hashem | kroki allowlisty wykonane jako administrator po jednym kliknięciu UAC, z wiarygodnym oknem „EmuStart” | allowlista kroków, jedno UAC (ADR 0010) | hash w argv **nie jest uwierzytelnieniem**; chroni tylko przed przypadkową zmianą pliku | uznać wejście za w pełni niezaufane; każdy krok walidowany osobno (T-31 do T-35); okno UAC pokazuje, co będzie zrobione (lista kroków) | K |
| T-31 | T: TOCTOU pliku kroków między hashem a odczytem | podmiana listy po weryfikacji | porównanie hashu przed wykonaniem | brak wymogu otwarcia uchwytu raz | `es-elevate` otwiera plik jednym uchwytem z `FILE_SHARE_READ` (bez zapisu/usunięcia), czyta do pamięci, liczy hash z bufora i parsuje z tego samego bufora; plik > N KB odrzucony | W |
| T-32 | E: krok „ACL katalogu gry” na ścieżce wybranej przez klienta | nadanie `Users:Modify` na `C:\Windows`, `Program Files` = lokalne podniesienie uprawnień | „nie przyjmuje ścieżek spoza korzeni instalacji” (ADR 0010) | korzenie instalacji zapisane w `client.sqlite` (zapisywalnym przez użytkownika), więc pomocnik nie ma niezależnego źródła prawdy | pomocnik sam sprawdza: ścieżka kanoniczna (po rozwiązaniu `\\?\`), żaden składnik nie jest reparse pointem, wskazuje katalog właściciela = SID wywołującego, nie leży pod `%SystemRoot%`, `%ProgramFiles%*`, `%ProgramData%`, korzeniem profilu; ACL nadawany przez API na uchwycie katalogu (nie `icacls` rekurencyjnie); lista dozwolonych korzeni w pliku konfiguracyjnym `es-elevate` zapisywanym przy instalacji przez administratora | K |
| T-33 | E: uruchomienie redist „o znanym SHA-256” | wykonanie dowolnego `exe` jako administrator | hash + ustalone argumenty (ADR 0010) | hash i plik podaje ten sam nieuprzywilejowany proces; plik leży w katalogu zapisywalnym przez użytkownika (TOCTOU hash → start) | `es-elevate` kopiuje plik do katalogu z ACL tylko dla Administratorów/SYSTEM, liczy hash na kopii i uruchamia kopię; ponadto wymagany podpis Authenticode (WinVerifyTrust) z allowlistą podmiotów (np. Microsoft) **albo** tablica znanych redist (id → SHA-256) wbudowana w `es-elevate` i zmieniana tylko z wydaniem | K |
| T-34 | T: krok „zapis HKLM” z wartościami ze skryptu GOG | zapis spoza `SOFTWARE\GOG.com\Games\<pid>` (np. przez `..`, `REG_LINK`, długie wartości) | allowlista klucza (ADR 0010) | brak reguł dla nazw wartości, typów i `pid` | `pid` = tylko cyfry i równe `pid` pakietu; dozwolone typy `REG_SZ`/`REG_DWORD`; limit długości; brak tworzenia linków; test na `pid` z `\`, `..` | W |
| T-35 | E: plik `es-elevate.exe` w katalogu zapisywalnym przez użytkownika | podmiana pomocnika, oszukańcze UAC | `requireAdministrator` (ADR 0010) | miejsce instalacji klienta nieokreślone (Etap 8) | `es-elevate.exe` wyłącznie w lokalizacji zapisywalnej tylko przez administratora albo klient przed `runas` weryfikuje podpis Authenticode i ścieżkę; patrz pytanie O-1 | W |
| T-36 | R: brak śladu operacji administratora | niemożność dochodzenia | brak | brak logu | `es-elevate` zapisuje dziennik (krok, wynik, SID wywołującego) do katalogu z ACL administratora | N |

### 2.6 Instalacja gry GOG (klient) i aktualizacja pakietów

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-37 | T: złośliwy/uszkodzony chunk | zapis niezweryfikowanych bajtów | inflate z limitem `size`, SHA-256 chunka i pliku (ARCHITECTURE §6.1 krok 4; es-manifest-v1 §3, §8) | brak jawnych testów negatywnych | R4-01 do R4-05 (chunk z poprawnym MD5 i złym SHA-256, nadmiar wyjścia, ogon zlib, długość inna niż `size`) | W |
| T-38 | T: traversal, nazwy zarezerwowane, ADS, reparse point w katalogu gry | zapis/usunięcie poza korzeniem (np. junction utworzony przez grę) | `safe_rel`, `safe_join`, zakaz reparse pointów (es-manifest-v1 §5) | czy `remove[]`, `*.es-new`, odinstalowanie i `MoveFileExW` sprawdzają reparse przy **każdej** operacji, nie tylko przy instalacji | helper „otwórz bez podążania za reparse” używany przez wszystkie operacje na plikach klienta; test z junctionem w trakcie instalacji, aktualizacji i odinstalowania (R4-07) | W |
| T-39 | T: bitmapa chunków i dziennik w `client.sqlite` (wznowienie) | uznanie niepobranych danych za zapisane (stary błąd: „spreparowany indeks wznowień na NAS”, AUDYT-EMUSTARTNXT §7.2) | `chunk_bitmap` w bazie (client-schema) | brak wymogu weryfikacji treści przy wznowieniu | po wznowieniu SHA-256 pliku liczone z faktycznej zawartości pliku przed podmianą; bitmapa to tylko optymalizacja; test R4-04 | W |
| T-40 | T: podmiana atomowa i dziennik | stan pośredni widoczny dla gry | `update_journal`, `MoveFileExW(REPLACE_EXISTING)` (§6.3) | nazwy `*.es-new` przewidywalne (stary błąd `arcade.py:108,158`) | tworzenie `CREATE_NEW`, bez podążania za reparse, katalog tymczasowy w korzeniu gry | S |
| T-41 | S/T: manifest/indeks z serwera niezgodny z żądanym | podstawienie innego pakietu | `index_sha256` liczone przez klienta, walidacja kanoniczności (es-manifest-v1 §2) | brak jawnego wymogu sprawdzenia, że `package.id` w indeksie = żądany, a `unit.key` = klucz w indeksie | klient weryfikuje: sha256 odebranego ciała = `index_sha256` z `/updates/check`; `package.id`, `unit.key`, `manifest` zgodne; test R4-02 | W |
| T-42 | D: bomba manifestu (256 MiB, 1 mln plików, 4 mln chunków) | wyczerpanie pamięci | limity w es-manifest-v1 §8, inflate z limitem | brak limitów głębokości JSON i pamięci parsera | Boost.JSON z limitem głębokości, `max_size`, własnym `memory_resource` z limitem; fuzzing (R8-01) | S |
| T-43 | D: `requires` (rekurencja gogr → gogr), cykle | pętla instalacji | `requires` tylko statyczne, ≤64 (es-manifest-v1 §8) | brak reguły cykli i uprawnień | wykrywanie cykli, głębokość ≤ 4; `requires` do pakietów wymagających `can_emulate` odrzucane, gdy konto bez prawa | S |
| T-44 | D: brak miejsca na dysku, ogromny `size` (≤2^48) | zapełnienie dysku | sprawdzenie miejsca + 5% (§6.1 krok 3) | sprawdzenie przed instalacją, nie w trakcie; limit `size` jest teoretyczny | ponowne sprawdzenie przy aktualizacji, błąd `insufficient_space` w trakcie, rezerwacja plików przed zapisem | N |

### 2.7 Wczytywanie z GOG (serwer, tygodniowe) i logowanie do GOG

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-45 | I: wyciek tokenów GOG | przejęcie konta GOG | POST z ciałem formularza, `SecretStore`, zapis atomowy, bez logów (ADR 0001) | brak wymogu redakcji URL-i w logach; `secure_link` CDN zawiera podpisane parametry | filtr redakcji w warstwie logowania (`es_common`): `Authorization`, `refresh_token`, `client_secret`, `code=`, `secure_link`/parametry podpisu, klucze Steam/IGDB (R2-06, R3-14) | W |
| T-46 | S: CSRF w logowaniu OAuth | podpięcie obcego konta GOG | `login/start` → `login/finish` (ADR 0001) | brak parametru `state` powiązanego z sesją administratora | `state` losowy, zapisany po stronie serwera, `finish` bez zgodnego `state` = odrzucone; z wklejonego URL-a wyciągany tylko `code` | S |
| T-47 | T: poisoning dedupe przez `chunk_md5c` | podstawienie innej treści pod znany MD5 skompresowanego (MD5 jest złamany; wystarczy złośliwy wydawca na GOG) | szukanie po `md5c` pomija pobieranie (ARCHITECTURE §6.4 krok 3) | brak kluczowania dodatkowym polem | klucz dedupe `(md5c, csize, size)` oraz, gdy manifest GOG podaje, MD5 po dekompresji; w ingeście zawsze SHA-256 z faktycznych bajtów, a przy trafieniu z `md5c` weryfikacja rozmiarów | S |
| T-48 | T: zaufanie do CDN GOG (TLS + MD5) | złośliwa gra trafia do magazynu | weryfikacja MD5 → inflate z limitem → SHA-256 (ADR 0001) | SHA-256 liczy serwer, więc pierwszy kontakt to TOFU wobec GOG | zaakceptowane (wydawca = GOG); gdy GOG podaje własne sumy plików, porównać; bez dalszych środków | N |
| T-49 | T: nazwy extras z URL, `../` | zapis poza magazynem (stary błąd `app.py:2196–2198`) | `safe_rel`/`safe_join` (ADR 0001) | – | test R5-04 (extras z `../`, `..\`, `CON`) | W |
| T-50 | D: bomba zlib, manifest 256 MiB, v1 `main.bin` z fałszywymi rozmiarami | OOM/dysk | inflate z limitem (ADR 0001) | – | R5-03 | W |
| T-51 | D: `gog.check_interval` ustawione na 0 przez API | zalew żądań, blokada konta GOG | limit 1 żądanie/s (ARCHITECTURE §6.4) | limit tylko jako konfiguracja | twarde minimum interwału w kodzie; limit globalny nieobchodzony przez `/admin/gog/sync` | S |
| T-52 | S/SSRF: URL-e z odpowiedzi GOG (CDN, obrazy) | żądania do sieci wewnętrznej | brak | brak allowlisty | jak T-28; `secure_link` tylko HTTPS do hostów z allowlisty | W |

### 2.8 Import GogGui

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-53 | T: archiwum z podstawionymi chunkami o tym samym rozmiarze | zatrucie magazynu | pełna weryfikacja każdego chunka, brak „sam rozmiar” (§6.6 krok 3; stary `has_chunk`) | – | R5-08 | W |
| T-54 | T: `pid`, `build` w nazwach plików archiwum, symlinki, pliki `*.tmp` | odczyt poza archiwum | pomijanie `exchange/`, `*.tmp`, `*.gogpart`; `safe_rel` dla ścieżek manifestu | `pid`/`build` ze ścieżek niewalidowane; symlinki w archiwum | `pid`, `build` tylko `^[0-9]+$`; nie podążać za symlinkami poza `root` | S |
| T-55 | I/S: `root` podany przez API (UNC `\\host\share`) | wyciek NTLM do wskazanego hosta, odczyt dowolnego katalogu z `archive.json` | walidacja `archive.json` (§6.6 krok 1) | ścieżka z żądania | `root` tylko z listy w konfiguracji serwera (nie z API) lub po step-upie; UNC niedozwolone, jeśli nie skonfigurowane; ta sama reguła dla `/admin/rom-roots` | S |
| T-56 | I: sekrety w `.meta.json` archiwum (`clientSecret`) | wyciek do manifestów/API | `strip_secrets` (ARCHITECTURE §12) | – | R5-05: żadne pole z `SECRET_KEYS` nie istnieje w magazynie ani w odpowiedzi API | W |

### 2.9 Skan ROM-ów, DAT, BIOS-y

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-57 | I/T: symlink w `rom_roots` (SMB) wskazuje na plik serwera | plik serwera (`secrets.bin`, `tls/`) staje się „ROM-em” i jest serwowany zalogowanym użytkownikom | brak | niewymienione | skaner nie podąża za symlinkami/junctionami, ścieżka kanoniczna musi leżeć pod `rom_roots.path`; `rom_roots` nie może nakładać się na `<server_data>` | W |
| T-58 | T: DAT XML (XXE, billion laughs), RDB, ogromne pliki | wyczerpanie zasobów, odczyt plików | brak | parser XML nieokreślony | parser z wyłączonymi encjami zewnętrznymi, limit rozmiaru i głębokości (R6-04) | S |
| T-59 | T/I: BIOS-y bez weryfikacji | uruchamianie obcych plików jako BIOS | MD5 z `.info` RetroArcha pokazane w panelu; do 64 MiB, tylko nazwy z `.info` i `pcsx2/bios` | plik z inną sumą jest wydawany i oznaczony `mismatch` (jak EmustartNXT: inne zrzuty bywają dobre) | zgodą admina jest wybór folderu w panelu lokalnym; BIOS czyta tylko emulator, system go nie uruchamia | S |
| T-60 | D: pierwszy skan dużych płyt blokuje I/O | niedostępność | 2 wątki I/O, hashowanie w tle (ADR 0005) | – | limit wątków egzekwowany także dla archiwów (libarchive) | N |

### 2.10 Panel administratora (ekrany w kliencie) i opisy/motywy

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-61 | E: sesja administratora przejęta na urządzeniu | pełne przejęcie serwera i konta GOG | role `admin`/`user`; trasy `/admin/*` (ADR 0006/0007); `PUT /admin/secrets/{name}` tylko zapis | brak step-upu | patrz T-07; ponadto `audit_log` dla każdej operacji `/admin/*` | S |
| T-62 | T: `/admin/settings` zmienia wartości bezpieczeństwa (interwały, limity) | osłabienie ochrony lub DoS | brak | brak walidacji zakresów | schemat ustawień z minimum/maksimum; ustawienia bezpieczeństwa (TLS, filtr sieci) nie są zmienialne przez API | S |
| T-63 | T/XSS: HTML opisów GOG/Steam/IGDB; `Text` w QML domyślnie `AutoText` wykrywa HTML i renderuje `<img>`, `<a>`, `<font>` | pobieranie zasobów z internetu przez klienta (śledzenie), fałszowanie UI, w ekstremum błędy parsera rich text | allowlista znaczników na serwerze (`p`, `br`, `ul`, `li`, `b`, `i`, `h3`), „bez linków aktywnych” (ADR 0012) | brak wymogu dla pola tekstowego w QML; schemat nie rozróżnia surowego i oczyszczonego tekstu (`text_raw`, `text_resolved`); sanityzator nieopisany | serwer zwraca **wyłącznie** zsanityzowany tekst, w strukturze (bloki: akapit, lista, pogrubienie), bez atrybutów; klient renderuje `Text.PlainText` po bloku; **każdy** `Text`/`Label`/`ToolTip` z danych zewnętrznych ma `textFormat: Text.PlainText`; sanityzator na tokenizerze HTML, nie regexach; test na wektorach OWASP (R3-16, R7-04) | W |
| T-64 | I/T: źródło `local_file` i `/admin/descriptions/{game_id}` | odczyt plików serwera | wymienione jako źródła (SPEC §7) | ścieżka do pliku metadanych | plik wyłącznie pod `<server_data>/meta` przez `safe_join`; limit rozmiaru | S |
| T-65 | S/SSRF + I: obrazy zewnętrzne (IGDB, Steam, SGDB, GOG) pobierane przez `ImagePipeline` | żądania do LAN, pliki nieobrazowe | brak | brak allowlisty hostów i limitów | allowlista hostów; limit rozmiaru bajtów (np. 16 MB); limit wymiarów odczytany z nagłówka przed dekodowaniem (np. 64 Mpx); limit klatek animacji | W |
| T-66 | T/E: błąd parsera obrazu (libwebp, libpng, libjpeg-turbo, GIF) na serwerze i u klienta | wykonanie kodu | obrazy skalowane na serwerze (ARCHITECTURE §2); klient `QQuickAsyncImageProvider` | klient dekoduje to, co dostanie; serwer dekoduje surowe dane z internetu w głównym procesie | serwer dekoduje w osobnym procesie z limitami (jak T-27) i **zawsze koduje ponownie**; klient dostaje wyłącznie warianty z `media_variants`, nigdy bajtów źródłowych; wersje bibliotek przypięte i aktualizowane | W |
| T-67 | E: motyw jako dane zawiera ścieżki/URL-e (`source: "http://…"`, `file:///`) | klient pobiera zasoby z sieci lub czyta lokalne pliki | tylko dane, bez QML/JS; `safe_rel` (ADR 0008) | brak zakazu schematów w wartościach tokenów | ścieżki w `theme.json` tylko względne pod katalogiem motywu, rozwiązywane przez `ImageProvider`; `http:`, `https:`, `file:`, `qrc:`, `ftp:` odrzucane; test R7-01 | W |
| T-68 | T/E: czcionki WOFF2 z motywu przekazywane do parsera czcionek w kliencie | błąd parsera (DirectWrite/FreeType/Brotli) → wykonanie kodu | walidacja rozmiaru (≤8 MB) (ADR 0008) | rozmiar nie chroni przed uszkodzonym plikiem | w 1.0 tylko czcionki dostarczone z klientem albo serwer odrzuca czcionki niezweryfikowane przez sanityzator (np. OTS) i zapisuje wynik; patrz O-5 | W |
| T-69 | D: motyw z ekstremalnymi wartościami (rozmiary, czasy animacji), gigantyczne obrazy | zawieszenie UI | limity paczki 32 MB, obraz 8 MB (ADR 0008) | brak limitów tokenów i wymiarów obrazu | zakresy wartości tokenów w schemacie; maks. wymiary obrazów motywu; test R7-02 | S |
| T-70 | T: wgrywanie motywów | nieznana trasa | `themes` w schemacie, `GET /themes` | brak trasy wgrywania i modelu uprawnień | wgrywanie tylko `admin` po step-upie; walidacja jak na kliencie; patrz O-4 | S |

### 2.11 Uruchamianie gier i emulatorów

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-71 | T/E: injekcja argumentów, `.bat`/`.cmd` jako `exe` | wykonanie dowolnych poleceń (BatchBadBut, CVE-2024-24576) | `CreateProcessW` bez powłoki, cytowanie per argument, `exe` w manifeście (§6.7) | `exe` z `goggame-*.info` może mieć rozszerzenie `.bat`/`.cmd`; cytowanie argv niezdefiniowane precyzyjnie | `lpApplicationName` jawne (nie wyszukiwanie po PATH); `exe` tylko `.exe` (bez `.bat`, `.cmd`, `.lnk`, `.com`, `.scr`); budowa wiersza poleceń zgodnie z regułami `CommandLineToArgvW` i testy na `"`, `\`, spacjach, `%`, `^`, `&` (R4-08, R5-10) | W |
| T-72 | T: argumenty gry z `goggame-*.info` (`arguments`) | dowolne opcje procesu gry | jest treścią pakietu (zaufanie jak do gry) | brak | zaakceptowane jako część zaufania do pakietu; cwd w katalogu gry | N |
| T-73 | T: `exe` emulatora tylko z `emu_root` i z manifestu (E12) | – | tak (ADR 0004) | weryfikacja tylko członkostwa w manifeście, nie hashu przy starcie | uzupełnić o `verify` po instalacji i przy podejrzeniu; nie jest granicą wobec procesu tego samego użytkownika (brak środka zaradczego) | N |
| T-74 | T/E: szablon argv i nakładka konfiguracji (`--appendconfig`, `settings.ini`, `PCSX2.ini`) z kluczami z `emulator_policy` | klucze uruchamiające kod (skrypty MAME `autoboot_script`, ścieżki pluginów, URL aktualizatorów, katalogi poza zapisami) | allowlista kluczy w `emulators.json` (ADR 0004; ARCHITECTURE §6.7) | allowlista dotyczy kluczy, nie wartości; brak typów i dziedzin wartości; brak zakazu kluczy ładujących kod | w polityce typ i dziedzina wartości (bool/int w zakresie/enum/ścieżka pod określonym korzeniem); jawna lista **zakazanych** klas kluczy (skrypty, wtyczki, URL, polecenia, ścieżki wykonywalne); wartości zawierające `\n`, `\r`, `"`, `;` odrzucone; token `{rom}` zawsze ścieżką bezwzględną (nigdy zaczynającą się od `-`) | W |
| T-75 | T: wbudowane aktualizatory emulatorów (RetroArch core updater, DuckStation updater) | kod spoza łańcucha zaufania w `emu_root` | brak | niewymienione | polityka wyłącza aktualizatory wbudowane (klucze w `emulator_policy`); test, że nakładka je ustawia | S |
| T-76 | R/I: przywracanie zmienionych kluczy po wyjściu; sesje | utrata konfiguracji użytkownika, stan niespójny po awarii | przywracanie po wyjściu (§6.7) | brak obsługi awarii/zabicia procesu | dziennik zmian w `sessions/`, przywrócenie przy następnym starcie | N |
| T-77 | T: `steam://rungameid/<appid>` | uruchomienie obcej aplikacji lub URL | tylko cyfry, stały schemat (§6.7) | – | R6-01 (appid z rozszerzeniem liczbowym, spacje, `&`) | N |
| T-78 | T: parser VDF/ACF (dane lokalne) | błąd parsera → crash | fuzzing (ETAPY 6a) | – | R6-02 | N |

### 2.12 Aktualizacja klienta, łańcuch dostaw, sekrety i logi

| ID | Zagrożenie | Skutek | Istniejące | Luka | Wymagane | P |
|---|---|---|---|---|---|---|
| T-79 | T/S: samoaktualizacja klienta | RCE na wszystkich klientach przez serwer lub kanał wydań | ETAPY Etap 8: podpis Ed25519 + SHA-256, aktualizator z rollbackiem (`ARCHITEKTURA-I-PLAN.md` P16) | brak ADR: skąd klient pobiera wydanie (GitHub czy serwer; ARCHITECTURE §3 mówi „tylko serwer”), gdzie klucz publiczny, ochrona przed cofnięciem wersji, jak podmienia działający `exe` w katalogu, który może wymagać administratora | ADR przed Etapem 8: klucz publiczny wkompilowany, metadane podpisane z numerem wersji monotonicznym i datą ważności, odrzucenie niższej wersji, podmiana przez zewnętrzny proces z rollbackiem, aktualizacja bez UAC albo przez `es-elevate` z nowym typem kroku (przegląd) | W |
| T-80 | E: sekrety CI | przejęcie klucza podpisu | brak | `release.yml` niewyspecyfikowany | klucz Ed25519 tylko w chronionym środowisku GitHub (reviewers), workflow z `permissions: contents: read` domyślnie, brak `pull_request_target`, akcje przypięte do SHA commitu, brak sekretów dla forków; klucz podpisu offline lub w KMS | W |
| T-81 | T: łańcuch dostaw (vcpkg, binarny cache, zależności) | złośliwa lub podatna zależność | `vcpkg` baseline (ARCHITECTURE §9) | brak polityki aktualizacji i zapisu cache | baseline przypięty i weryfikowany; zapis binary cache tylko z `main`; automatyczne podbijanie baseline z przeglądem; skan zależności (SBOM) w `release.yml` | S |
| T-82 | I: `secrets.bin` (AES-256-GCM, klucz w pliku 0600 obok) na Linuksie | klucz obok szyfrogramu daje tylko ochronę przed przypadkowym odczytem, nie przed kopią katalogu | DPAPI (Windows), AES-GCM + 0600 (Linux) (ADR 0001) | zaszyfrowane dane i klucz w tym samym katalogu; kopie zapasowe zabierają oba | klucz poza katalogiem danych (zmienna środowiskowa, `systemd-creds`, osobny katalog); losowy nonce 96 bit per zapis, nazwa sekretu w AAD, zapis atomowy z `fsync`; DPAPI w zakresie konta usługi; test round-trip i odrzucenia zmodyfikowanego szyfrogramu | S |
| T-83 | I: logi z sekretami, URL-ami, tytułami cudzych okien | wyciek | `SecretStore` bez logów (ADR 0001); stary błąd w logu tytułów okien (AUDYT §7.2) | brak centralnej redakcji; spdlog w całym kodzie | R2-06 (redakcja w jednym miejscu), R3-14, R4-10; śledzenie procesu gry nie loguje tytułów okien; CRLF/znaki sterujące w danych zewnętrznych ucieczkowane w logach | W |
| T-84 | R: brak śladu operacji | brak dochodzeń | `audit_log` w schemacie | zakres zdarzeń niezdefiniowany | logować: logowanie (sukces/porażka), rejestracja, unieważnienie, zmiana sekretu, logowanie GOG, zatwierdzenie wydania, import, zmiana uprawnień; bez sekretów | S |
| T-85 | D: dysk serwera | niedostępność przy zapełnieniu | limity zadań (ARCHITECTURE §5) | brak limitu kwarantanny i `tmp/` | limity miejsca dla `quarantine/`, `tmp/`, import; zadania ingest wstrzymane poniżej progu wolnego miejsca | S |
| T-86 | T: okres łaski 24 h dla starych wersji | złośliwa lub niebezpieczna wersja serwowana jeszcze 24 h po wycofaniu | `retiring` + `retire_after` (§6.4 krok 4) | brak „natychmiastowego odwołania” | akcja admina `revoke now`: wersja → `retired`, chunki zablokowane natychmiast; `410` dla wszystkich; test R3-13 | S |
| T-87 | D/T: GC kasuje chunk w trakcie serwowania | błędy pobierania | zamrożona lista, wyłączność z zapisem (ARCHITECTURE §5) | brak reguły dla odczytu | `gc` nie usuwa chunków z wersji `retiring` ani objętych aktywnym odczytem (dzierżawa) | N |

## 3. Ocena decyzji projektowych

### 3.1 Łańcuch zaufania: TLS → `index_sha256` → `manifest_sha256` → chunk → plik

**Ocena: wystarczający dla integralności w tranzycie i przy uszkodzeniach, niewystarczający jako ochrona przed samym serwerem; projekt jest spójny, ale ma trzy warunki.**

- Zalety: hash indeksu liczy klient (nie ufa polu serwera), kanoniczny JSON (`non_canonical`) odcina niejednoznaczność, chunk adresowany treścią po dekompresji, hash pliku jako druga zapora, dodatkowo limity inflate.
- Warunki, które muszą zostać dopisane do kontraktu: (1) klient weryfikuje zgodność `package.id` i `unit.key` z żądaniem (T-41); (2) pin TLS jest sprawdzany przed wysłaniem jakiegokolwiek sekretu (T-11); (3) hash pliku liczony z faktycznej zawartości po wznowieniu (T-39).
- Korzeń zaufania to serwer. Nie ma podpisu indeksów kluczem offline, więc wyciek klucza TLS albo kompromitacja serwera daje pełną kontrolę nad kodem na klientach. Dla domowego serwera w sieci prywatnej jest to akceptowalne, ale należy to zapisać jawnie (§0 pkt 2). Podpisywanie `EsIndex` osobnym kluczem to tania opcja 1.x (decyzja użytkownika, O-3).

### 3.2 TOFU dla emulatorów i rdzeni z buildbota

**Ocena: niewystarczające przy polityce `auto`. Wystarczające dla `manual`, o ile administrator ma czym zweryfikować decyzję.**

- Przypięcie SHA-256 per wersja i alarm przy zmianie tej samej wersji (§6.5 krok 4) chronią przed **późniejszą** podmianą, nie przed złośliwym **pierwszym** pobraniem.
- Buildbot libretro nie publikuje sum (stan z 1.22.2, ARCHITECTURE §6.5), więc `tofu_pinned` to jedyna opcja i musi zawsze oznaczać `manual` (zgodne z §6.5 krok 5).
- Brakuje: wskazówek dla administratora (T-24), reguły wyboru wersji z katalogu (T-25) i wyłączenia wbudowanych aktualizatorów emulatorów (T-75).
- `digest` GitHuba: dobry do wykrywania uszkodzeń i podmiany assetu po publikacji, nie do wykrywania przejętego repozytorium. Nowo wydany stabilny emulator z `auto` trafia do klientów natychmiast. Rekomendacja: opóźnienie 72 h (konfigurowalne) i `revoke now`.

### 3.3 libarchive na serwerze (7z, zip z internetu)

**Ocena: właściwy wybór pod względem funkcji (brak `7zr.exe`), ale to największa powierzchnia ataku po stronie serwera bez izolacji.** Libarchive ma długą historię błędów pamięci w parserach 7z i zip. Wymagane: ekstrakcja w osobnym procesie ze ograniczonymi uprawnieniami i limitami (T-27), własny zapis plików, brak `ARCHIVE_EXTRACT_*` do dysku, przypięta i aktualizowana wersja. Ta sama biblioteka służy do skanowania archiwów w `rom_roots` (ADR 0005), więc ten sam proces pomocniczy (T-57, T-58). Do sprawdzenia w Etapie 2 (już wskazane w ARCHITECTURE §9): obecność obsługi 7z w baseline.

### 3.4 Inflate z limitem; SFC rozpakowywane przez serwer

**Ocena: dobry, brakuje testów negatywnych.** Limity są w es-manifest-v1 §8 i ADR 0001. SFC rozpakowywany na serwerze (po stronie zaufanej) przenosi złożoność z klienta, co zmniejsza powierzchnię klienta. Wymagane: dokładne dopasowanie długości wyjścia do `size` (nie „co najwyżej”), odrzucenie danych za końcem strumienia zlib, odrzucenie słowników predefiniowanych, test na znanych bombach i na chunku `csize` > limit (R3-04, R4-03, R5-03). Rozpakowanie SFC: dodatkowy limit liczby plików i rozmiaru w jednym SFC.

### 3.5 `es-elevate` z allowlistą

Pytania z zadania:

1. **Kto podpisuje listę kroków?** Nikt, i to jest sedno (T-30). Skrót w argv nie jest podpisem. Każdy proces użytkownika może wywołać `es-elevate` z własnym plikiem. Dlatego bezpieczeństwo musi wynikać wyłącznie z zamkniętej allowlisty i walidacji każdego kroku po stronie pomocnika (T-32 do T-34), a nie z integralności pliku kroków.
2. **TOCTOU pliku kroków:** realny (T-31). Rozwiązanie: jeden uchwyt z zakazem współdzielenia zapisu, odczyt do pamięci, hash i parsowanie z tego samego bufora. Hash w argv zostaje jako ochrona przed pomyłką, nie jako uwierzytelnianie.
3. **Przekazanie SHA-256 w wierszu poleceń:** wiersz poleceń procesu jest widoczny dla wszystkich procesów w sesji. To nie jest wyciek sekretu, ale potwierdza, że skrót nie jest sekretem ani dowodem pochodzenia.
4. **Uruchomienie redist (T-33):** największe ryzyko. Wykonanie pliku z katalogu zapisywalnego przez użytkownika z uprawnieniami administratora, z hashem podanym przez wywołującego. Wymagane: kopia do katalogu chronionego ACL, hash na kopii, podpis Authenticode z allowlistą podmiotów lub wbudowana tablica znanych redist.
5. **ACL katalogu gry (T-32):** krok jest groźny z natury (nadanie praw). Najbezpieczniej: usunąć ten krok z 1.0 i rozwiązać problem przez wybór korzenia instalacji z uprawnieniami użytkownika; jeśli zostaje, walidacja jak w T-32.
6. **Miejsce instalacji `es-elevate.exe`** nieokreślone (T-35, O-1).

Bez tych poprawek `es-elevate` jest gorszy niż brak pomocnika. Przegląd bezpieczeństwa tego komponentu jest obowiązkowy w Etapie 5 (zgodnie z ETAPY, bramki) i powinien blokować scalenie.

### 3.6 Uruchamianie `exe` tylko z manifestu

**Ocena: dobra decyzja, niewystarczająca sama.** Chroni przed uruchomieniem pliku z sieci lub spoza pakietu. Nie chroni przed `.bat`/`.cmd` w pakiecie (T-71), przed argumentami z pakietu (zaakceptowane, T-72) ani przed podmianą pliku przez proces tego samego użytkownika (poza granicą). Dodatkowo wymagane: `lpApplicationName`, filtr rozszerzeń, `safe_join` plus kontrola reparse w chwili uruchomienia (nie tylko przy instalacji).

### 3.7 Szablony argv emulatorów i nakładki konfiguracji

**Ocena: koncepcja dobra (tokeny z kontrolowanych źródeł, bez powłoki), ale „allowlista kluczy” jest za słaba** (T-74). Wartości muszą mieć typ i dziedzinę. Ścieżki w tokenach zawsze bezwzględne, więc opcje zaczynające się od `-` nie wystąpią. Zakazane klasy kluczy (skrypty, wtyczki, URL, polecenia) i wyłączenie wbudowanych aktualizatorów (T-75) powinny być w danych polityki i testowane (R6-07).

### 3.8 argon2id, `device_token`, `access_token` 1 h, rejestracja, unieważnianie

**Ocena: model właściwy** (argon2id, 256-bit token, haszowanie po stronie serwera, krótki `access_token`, brak tokenu w URL). Luki: sekret pollingu (T-02), entropia kodu (T-01), atak na pamięć przez argon2 (T-04), natychmiastowe unieważnianie (T-06), bootstrap admina (T-08), step-up dla administratora (T-07). `OPSLIMIT_MODERATE` jest rozsądny dla logowania hasłem, ale tylko z semaforem współbieżności.

### 3.9 Sekrety (DPAPI, AES-GCM z kluczem w pliku 0600)

**Ocena: DPAPI dobry. Wariant Linux chroni minimalnie** (klucz obok szyfrogramu, T-82). Skoro decyzja D13 mówi „Windows główny, Linux budowany w CI”, wystarczy: klucz poza katalogiem danych oraz opis zakresu ochrony w dokumentacji, bez udawania, że to szyfrowanie ma chronić przed kopią katalogu.

### 3.10 Okres łaski 24 h

**Ocena: sensowny dla dostępności, ale bez kill switcha staje się 24-godzinnym oknem dla wersji wycofanej z powodów bezpieczeństwa** (T-86). Wymagane: `revoke now`.

### 3.11 Prawo `can_emulate` dla BIOS-ów

**Nieaktualne od decyzji Q3 (bez osobnych praw).** Pierwotna **ocena: zaprojektowane poprawnie (`required_perm` per pakiet), ryzyko leży w egzekwowaniu na wszystkich trasach z hashem** (T-20). Stary błąd (`remote.py:319–322`) pokazuje, że brak jednego sprawdzenia unieważnia decyzję. Wymagany test macierzowy generowany z listy tras.

### 3.12 Opisy HTML z GOG, XSS w QML `Text`

**Ocena: założenie „klient wyświetla jako tekst sformatowany bez linków aktywnych” (ADR 0012) jest zbyt słabe** (T-63). QML `Text` w trybie `AutoText` interpretuje HTML w dowolnym ciągu, a `StyledText` i `RichText` obsługują `<img>` i `<a>`; wystarczy zapomniane `textFormat` przy polu z danych (tytuł gry, nazwa ROM-u, komunikat błędu zadania). Najpewniejszy model: serwer zwraca strukturę bloków (nie HTML), klient renderuje jako `PlainText` po bloku. Reguły: wszystkie pola z danych zewnętrznych mają `textFormat: Text.PlainText`; test statyczny na plikach QML (R7-04). Sanityzator na serwerze musi operować na tokenizerze i zwracać znormalizowany wynik (nie „oczyszczony” ciąg wejściowy).

### 3.13 Motywy jako dane, obrazy i czcionki z serwera

**Ocena: „bez QML i JS” to właściwa i najważniejsza decyzja. Pozostaje powierzchnia parserów.**
- Obrazy: zasada „klient dostaje wyłącznie wynik ponownego kodowania przez serwer” zamyka większość ryzyka (T-66). Dla motywów oznacza to, że serwer dekoduje i koduje ponownie obrazy motywu przy wgraniu.
- Czcionki: ponowne kodowanie nie jest możliwe tak samo; rekomendacja: w 1.0 nie przyjmować czcionek z motywów (O-5).
- Ryzyka pośrednie: ścieżki i schematy URL w tokenach (T-67), ekstremalne wartości (T-69), brak trasy wgrywania (T-70).

### 3.14 WS bez tokenu w URL

**Ocena: dobra decyzja** (token nie trafia do logów proxy ani historii). Wymagania uzupełniające: termin i limity przed uwierzytelnieniem (T-16), odrzucenie `Origin` (T-15), życie połączenia vs ważność tokenu (T-17).

### 3.15 Rate limiting i DoS

**Ocena: opisane tylko dla logowania** (ADR 0006). Brakuje: limitów połączeń, rozmiarów, timeoutów (T-19), `updates/check` (T-23), argon2 (T-04), WS (T-16, T-18), enrol (T-03), obrazów (T-65), kwarantanny (T-85), ingest (T-42, T-50). Wymagany jeden dokument limitów (tabela per trasa) w `docs/api/openapi.yaml`.

### 3.16 Logi bez sekretów

**Ocena: bez mechanizmu to tylko intencja** (T-83). Wymagane: jedna warstwa redakcji w `es_common` używana przez serwer i klienta, test z „kanarkami” (R2-06, R4-10). Klucz Steam Web API przekazywany jest w query string (taki jest format zapytań tego API), więc redakcja musi działać na URL-ach także w komunikatach błędów bibliotek HTTP.

## 4. Wymagania bezpieczeństwa do kryteriów ukończenia etapów

Każdy punkt to test lub sprawdzalny wynik. Tag `[fast]` = `ctest -L fast`; `[ci]` = pełne CI; `[ręcznie]` = jednorazowo, w protokole przeglądu.

### Etap 2: repo i szkielet

- **R2-01** `[fast]` `safe_rel` odrzuca: `..`, `.`, `a//b`, `/abs`, `C:x`, `\\?\C:\x`, `a\..\b` (po normalizacji separatorów), `CON`, `con.txt`, `COM1.`, `COM¹`, `a:b` (ADS), `a.` , `a `, segment 256 jednostek UTF-16, ścieżka 1025 bajtów UTF-8, `U+0000–U+001F`, `U+007F`. Przypadki z `test_security.py:67–72` i `depot_archive`.
- **R2-02** `[fast]` `fold_path(path)` (proste składanie C+S jak NTFS, decyzja użytkownika 2026-11-30): dwie ścieżki różniące się tylko wielkością liter (w tym `ß`/`ẞ`, `ı`/`I`) dają `duplicate_path`; `ß` i `ss` oraz `İ` i `i` to różne ścieżki; wynik identyczny na Windows i Linuksie. Pełne składanie (`fold_name`, `ß` = `ss`) tylko dla nazw gier.
- **R2-03** `[fast]` wektory NIST dla SHA-256/SHA-1/MD5, porównanie w stałym czasie testowane (brak wczesnego wyjścia: test strukturalny lub wywołanie przez jedyną funkcję `ct_equal`); lint zakazuje `==`/`memcmp` na sekretach i skrótach tokenów.
- **R2-04** `[fast]` round-trip i odrzucenie nieznanej wartości każdego enumu z granicy (`parse("nieistniejaca")` → błąd, nie wartość domyślna).
- **R2-05** `[ci]` workflow: `permissions` domyślnie `contents: read`; brak `pull_request_target`; wszystkie akcje przypięte do SHA commitu; sekretów nie widzą PR-y z forków (test: skrypt sprawdzający pliki workflow w CI); skan sekretów (np. gitleaks) w `ci.yml`.
- **R2-06** `[fast]` jedna funkcja `es_common::redact` (nagłówki `Authorization`, `Cookie`; parametry `code`, `token`, `access_token`, `refresh_token`, `client_secret`, `key`, `secure_link`-podpis; wartości po `password=`): testy na URL-ach, nagłówkach i komunikatach wyjątków; spdlog korzysta wyłącznie przez nią.
- **R2-07** `[ci]` flagi budowania: `/GS /guard:cf /DYNAMICBASE /NXCOMPAT /CETCOMPAT` (MSVC); ASan MSVC na zestawie `fast` w jednym zadaniu (projekt tylko na Windows, decyzja 2026-11-27; UBSan nie istnieje w MSVC, a wariant Linux z T-82 i flagami GCC/Clang odpada); `clang-tidy` z `bugprone-*`, `cert-*`, `clang-analyzer-security.*`.
- **R2-08** `[ci]` vcpkg: baseline przypięty, `vcpkg-configuration.json` w repozytorium; binary cache zapisywany tylko z gałęzi `main`.

### Etap 3: serwer core

- **R3-01** `[fast]` kanonizacja: dokument z duplikatem klucza, liczbą ≥ 2^53, `-0`, wiodącym zerem, BOM, tekstem nie-NFC, `null` zamiast pominięcia → `non_canonical`; głębokość JSON > 32 → `limit_exceeded`.
- **R3-02** `[fast]` P1–P9 z es-manifest-v1 §7 oraz test: `unit.key`/`package.id` niezgodne z indeksem → odrzucone.
- **R3-03** `[fast]` konflikty ścieżek: `duplicate_path`, `path_prefix_conflict`, `ambiguous_path`.
- **R3-04** `[fast]` inflate: chunk zlib dekompresujący się do `size+1` bajtów → `decompression_limit`; do `size−1` → `size_mismatch`; dane po końcu strumienia → błąd; manifest 256 MiB+1 po dekompresji → `decompression_limit`.
- **R3-05** `[fast]` chunk o poprawnym MD5 skompresowanego i złym SHA-256 po dekompresji nie wchodzi do magazynu (stan `staging` bez wiersza w `chunks`). Przeniesione do etapu 5a (GogIngest, `chunk_md5c`) decyzją użytkownika z 2026-12-01; w Etapie 3 `ContentStore::put_chunk` odrzuca każdy chunk o złym SHA-256.
- **R3-06** `[fast]` auth: kod rejestracji nie działa po użyciu i po 10 min; 21. próba w 10 min z jednego adresu blokuje; 21 prób z różnych adresów na jeden kod blokuje kod; `enroll/poll` bez/z błędnym `poll_secret` nie zwraca tokenu; token wydawany raz.
- **R3-07** `[fast]` unieważnienie urządzenia: `access_token` odrzucony w następnym żądaniu (nie po 1 h); wyłączenie konta tak samo; WS zamknięty po `device.revoked`.
- **R3-08** `[fast]` jednoczesne logowania: > 2 równoległych haszowań argon2 czeka w kolejce, RAM serwera nie przekracza limitu (test z licznikiem alokacji lub atrapą haszera).
- **R3-09** `[fast]` trasy `/admin/secrets`, `/admin/gog/login/*`, `/admin/users`, `/admin/import/*` wymagają tokenu „admin-scope” (świeże hasło ≤ 10 min); zwykły `access_token` admina → 403 `forbidden` (jeśli decyzja O-6 = tak).
- **R3-10** `[fast]` bootstrap: żadna trasa HTTP nie tworzy pierwszego administratora; `es-server --create-admin` działa tylko lokalnie.
- **R3-11** `[fast]` TLS: żądanie `Authorization` nie jest wysyłane przy niezgodnym odcisku (test klienta in-process z serwerem z innym certyfikatem); WS z nagłówkiem `Origin` → odrzucone; nieznany `Host` → 421/400; filtr adresów obsługuje `::ffff:8.8.8.8` jako publiczny.
- **R3-12** `[fast]` macierz autoryzacji generowana z listy tras: dla każdego `PackageKind` i każdej trasy z hashem (`index`, `manifests`, `chunks`, `updates/check`, `runtime`, `media`) użytkownik bez `can_emulate`/`can_download` dostaje 403 lub wpis w `forbidden`, a nie 200/404 (rozróżnialne); `/manifests/{sha}` manifestu z pakietu bez prawa → 403.
- **R3-13** `[fast]` `revoke now`: po wycofaniu wersji `retiring` żądanie chunka → 410 natychmiast; GC nie usuwa chunka w trakcie odczytu.
- **R3-14** `[fast]` log z „kanarkami”: po przejściu przepływów (logowanie, rejestracja, `updates/check`, błędy) w logach nie ma haseł, kodów, tokenów, `device_token`, podpisanych URL-i; znaki sterujące (CRLF) z danych zewnętrznych są ucieczkowane.
- **R3-15** `[fast]` limity HTTP: nagłówek > limitu → 431; ciało `POST /updates/check` > 256 KB → 413; 1001 pozycji → 422; `sha256` poza `^[0-9a-f]{64}$` → 422 bez dotykania dysku (400 tylko dla uszkodzonego JSON-a; decyzja użytkownika 2026-11-30, zgodnie z `openapi.yaml`); `GET /themes/{id}/{file}` z `..` i plikiem spoza indeksu → 404; WS bez wiadomości uwierzytelniającej w 5 s → zamknięty; 3. WS na urządzenie → odrzucony.
- **R3-16** `[fast]` sanityzator opisów: korpus wektorów OWASP XSS Filter Evasion + `<script>`, `<img onerror>`, `<a href=javascript:>`, atrybuty `style`, niezamknięte znaczniki, encje numeryczne, `<svg>`, `<iframe>`, `<math>`, wejście 5 MB → wyjście bez atrybutów i znaczników spoza allowlisty; API zwraca wyłącznie zsanityzowaną postać.
- **R3-17** `[fast]` SQL: kompilacja zapytań tylko z parametrami (test lintem: brak łączenia stringów w warstwie repozytoriów); tytuły gier z `'`, `"`, `;--` działają.
- **R3-18** `[fast]` `PUT /devices/me/installs/{pkg}`, `/jobs/{id}`, `/me/sessions`, `/devices/me/steam`: limity rozmiaru ciała i liczby wierszy per urządzenie; `pkg` musi istnieć i być dozwolony.
- **R3-19** `[ci]` benchmark `POST /updates/check` 1000 pozycji ≤ 50 ms przy 8 równoległych klientach; serwer przy 200 jednoczesnych połączeniach WS nie przekracza budżetu pamięci.
- **R3-20** `[fast]` `secrets.bin`: round-trip; zmodyfikowany bajt szyfrogramu → odrzucony; ten sam sekret zapisany dwa razy daje różne nonce; zapis przerwany w połowie (symulacja) zostawia poprzedni plik.
- **R3-21** `[ręcznie]` przegląd bezpieczeństwa Etapu 3 (auth, TLS, ścieżki, serwowanie plików, parsery) przed scaleniem. Wykonany 2026-12-01: `docs/security/PRZEGLAD-ETAP3.md`.

### Etap 4: klient core + szkielet UI

- **R4-01** `[fast]` pobieranie: chunk z poprawnym MD5 i złym SHA-256 jest odrzucany, plik nie zostaje zapisany, retry z backoffem, po N błędach `failed`.
- **R4-02** `[fast]` indeks z serwera, którego SHA-256 ≠ `index_sha256` z `/updates/check`, lub z innym `package.id`, odrzucony.
- **R4-03** `[fast]` chunk dekompresujący się do `size+1` → odrzucony bez zapisu poza `size`.
- **R4-04** `[fast]` wznowienie po `kill` z celowo zepsutą `chunk_bitmap` (bit „gotowe” przy niepobranym chunku): finalne SHA-256 pliku nie zgadza się → plik pobrany ponownie, podmiana nie następuje.
- **R4-05** `[fast]` plik z zapisanymi chunkami w złej kolejności lub z luką: wykrywane przed `MoveFileExW`.
- **R4-06** `[fast]` przy 410 `version_gone` chunki użyte ponownie są weryfikowane SHA-256 po ponownym odczycie z dysku.
- **R4-07** `[fast]` Windows: przed instalacją/aktualizacją/odinstalowaniem utworzono junction (a) w `install_root`, (b) wewnątrz katalogu gry wskazujący na katalog poza korzeniem: operacja odmawia, nic poza korzeniem się nie zmienia; odinstalowanie usuwa tylko pliki z manifestu i nigdy rekurencyjnie korzenia.
- **R4-08** `[fast]` budowa wiersza poleceń: `arguments` z `"`, `\`, spacją, końcowym `\`, `%PATH%`, `^`, `&`, `|` przekazywane bez powłoki; `exe` z rozszerzeniem `.bat`, `.cmd`, `.lnk`, `.com`, `.scr` odrzucony; uruchomienie przez `lpApplicationName`.
- **R4-09** `[fast]` pin TLS: niezgodny odcisk → błąd, żadne dane uwierzytelniające nie wychodzą (atrapa serwera rejestruje bajty); pin nie jest nadpisywany automatycznie.
- **R4-10** `[fast]` log klienta z kanarkami (jak R3-14); w logach nie ma tytułów cudzych okien i URL-i z podpisem.
- **R4-11** `[fast]` obrazy: `ImageProvider` odpowiada tylko na `image://es/<sha256>` i odrzuca dowolny inny `source`; test QML: `Image { source: "https://…" }` i `file:///…` z danych nie wykonują żądania/odczytu (blokada schematu).
- **R4-12** `[fast]` + `[budget]` limity pamięci/liczby (decyzja 2026-12-07): manifest 1 mln plików / 256 MiB parsowany w budżecie ~1,5 GB (Release; parser bez strumieniowania), 1 mln + 1 plików odrzucone; `workers × inflight × 2 MiB` nie jest przekroczone.
- **R4-13** `[fast]` `*.es-new` tworzone `CREATE_NEW`; istniejący plik/reparse o tej nazwie → błąd, nie nadpisanie.
- **R4-14** `[ręcznie]` przegląd bezpieczeństwa Etapu 4.

### Etap 5: GOG

- **R5-01** `[fast]` OAuth: wymiana i odświeżenie tokenu wyłącznie przez POST z ciałem; test atrapy GOG zgłasza błąd, gdy `client_secret` lub `refresh_token` pojawi się w query string lub w logu; `finish` bez zgodnego `state` odrzucony.
- **R5-02** `[fast]` `secure_link` i URL-e z odpowiedzi GOG: host spoza allowlisty, schemat `http`, przekierowanie na adres RFC1918 → odrzucone (SSRF).
- **R5-03** `[fast]` bomby: manifest 256 MiB+1, chunk deklarujący `size` 32 MiB a dający 1 GiB, `main.bin` v1 z falszywymi rozmiarami, SFC z milionem wpisów → błąd i brak wzrostu pamięci powyżej limitu.
- **R5-04** `[fast]` extras: `../x`, `..\x`, `CON`, `a:b`, ścieżka bezwzględna, UNC w nazwie → odrzucone; plik nie powstaje poza magazynem.
- **R5-05** `[fast]` manifest/meta z polami `clientSecret`, `refreshToken` → po `strip_secrets` nie ma ich w magazynie, w `source_json` ani w odpowiedzi API (test przeszukania całego `store/` i odpowiedzi).
- **R5-06** `[fast]` dedupe `chunk_md5c`: dwa różne chunki o tym samym `md5c` (konstrukcja testowa przez atrapę), ale innym `csize`/`size` → nie są utożsamiane.
- **R5-07** `[fast]` klasyfikator extras: dane testowe z `app.py:1922–1926, 2044`; ręczna korekta wymaga uprawnień admina.
- **R5-08** `[fast]` import: mini-archiwum z chunkiem tego samego rozmiaru, ale innej treści → `incomplete`, nie `complete`; chunk uszkodzony na końcu pliku wykryty; `pid`/`build` z `..` w nazwie pliku ignorowane; symlink w archiwum wskazujący poza `root` nie jest odczytywany.
- **R5-09** `[fast]` `es-elevate` (testy jednostkowe na pomocniku bez UAC):
  - plik kroków > limit lub zmieniony po odczycie (symulowany drugi uchwyt) → odrzucony;
  - krok HKLM z `pid` ≠ `^[0-9]+$`, z `..`, `\`, `REG_LINK`, wartością > limit → odrzucony;
  - krok ACL na `C:\Windows`, `C:\Program Files`, korzeniu profilu, katalogu z reparse pointem, katalogu innego właściciela → odrzucony;
  - krok uruchomienia redist z plikiem o innym SHA-256, niepodpisanym lub podpisanym przez podmiot spoza allowlisty → odrzucony; plik zmieniony po weryfikacji nie jest uruchamiany (uruchamiana jest kopia w katalogu chronionym);
  - nieznany typ kroku → odrzucony, cała lista nie jest wykonywana w części.
- **R5-10** `[fast]` wybór zadania GOG: `exe` z `goggame-*.info` spoza manifestu instalacji, z `..`, z `.bat` → odrzucone.
- **R5-11** `[fast]` klucze opisu GOG `product_description_N` (ADR 0012): `N` < 6 albo > 12 cyfr, cykle, głębokość 4 → brak żądania HTTP, stan `unresolved`/`cycle`; wynik sanityzowany jak R3-16.
- **R5-12** `[ręcznie]` obowiązkowy przegląd bezpieczeństwa Etapu 5 (GOG OAuth, sekrety, `es-elevate`, ingest, import) przed scaleniem; weryfikacja ≥ 50 przypadków opisów (ADR 0012) obejmuje też sprawdzenie, że rozwiązany opis nie zawiera aktywnej treści.

### Etap 6a: Steam

- **R6-01** `[fast]` `appid` tylko `^[0-9]{1,10}$`; `1; calc`, `1 2`, `1%00`, `-1`, pusty → odrzucone; `ShellExecuteW` dostaje stały schemat.
- **R6-02** `[ci]` fuzzing parsera VDF/ACF (libFuzzer lub równoważny, ≥ 10 min w `full.yml`, korpus z zanonimizowanych plików): brak crashy, brak nieograniczonego wzrostu pamięci; głębokość zagnieżdżenia ograniczona.
- **R6-03** `[fast]` klucze Steam/IGDB nigdy w logach (R2-06); IGDB: sekret nie jest w treści zapytania ani w URL.

### Etap 6b: emulacja

- **R6-04** `[fast]` DAT XML: encje zewnętrzne i „billion laughs” odrzucone, limit rozmiaru 256 MB i głębokości 64; fuzzing parserów DAT/RDB w `full.yml`.
- **R6-05** `[fast]` ta sama wersja emulatora z innym SHA-256 → `rejected`, zdarzenie dla administratora i wpis w `audit_log`; wydanie `tofu_pinned` bez zatwierdzenia nie trafia do `current`; wydanie `auto` czeka okres opóźnienia (jeśli O-2 = tak).
- **R6-06** `[fast]` archiwa (libarchive): zip-slip (`../x`, `..\x`, `C:\x`), wpis z dowiązaniem symbolicznym i twardym, plik zerowy z nazwą `CON`, ADS `a:b`, bomba (współczynnik > limit), 7z ze słownikiem LZMA > limit pamięci, archiwum szyfrowane, > 100 tys. wpisów → odrzucone, nic nie zapisano poza katalogiem kwarantanny; ekstraktor działa w osobnym procesie (test: awaria procesu = błąd zadania, serwer żyje).
- **R6-07** `[fast]` nakładka konfiguracji: klucz spoza allowlisty, klucz z zakazanej klasy, wartość z `\n`, `\r`, `"`, wartość poza dziedziną (np. ścieżka poza korzeniem, liczba poza zakresem) → odrzucone; polityka wyłącza wbudowane aktualizatory; po wyjściu (także po zabiciu procesu i restarcie klienta) klucze przywrócone.
- **R6-08** `[fast]` argv: ścieżki w `{rom}`, `{core}`, `{config}`, `{bios_dir}` zawsze bezwzględne; nazwa ROM-u `-batch.chd`/`--config evil` nie jest interpretowana jako opcja; wiele płyt: `.m3u` generowany z `safe_join`.
- **R6-09** `[fast]` skaner ROM: symlink/junction w `rom_roots` wskazujący na `<server_data>/secrets.bin` nie tworzy pliku w bibliotece; dodanie `rom_roots` nakładającego się na `<server_data>` → odmowa.
- **R6-10** `[fast]` BIOS: dostęp bez logowania → 401 na każdej trasie (prawo `can_emulate` usunięte decyzją Q3); dla klientów brak trasy listującej katalogi.
- **R6-11** `[fast]` zmiana nazwy ROM-u zachowuje `game_id` (ADR 0005), a atakujący nie może przez nazwę pliku przejąć tożsamości innej gry (kolizja `name` nie nadpisuje silniejszej tożsamości).
- **R6-12** `[ręcznie]` obowiązkowy przegląd bezpieczeństwa Etapu 6b.

### Etap 7: UI i wydajność

- **R7-01** `[fast]` motyw: `theme.json` z `http://…`, `file:///…`, `qrc:/…`, `..`, ścieżką bezwzględną, rozszerzeniem `.qml`, `.js`, `.svg` (jeśli nie na liście) → walidator odrzuca na serwerze i u klienta.
- **R7-02** `[fast]` motyw: paczka > 32 MB, obraz > 8 MB, obraz > 8192×8192, wartość tokenu poza zakresem, kontrast poniżej progu → odrzucone; paczka z plikiem poza `theme.json`/PNG/WebP (a w 1.0 także WOFF2, jeśli O-5 = nie) odrzucona.
- **R7-03** `[ci]` fuzzing dekodera obrazów serwera i walidatora `theme.json` (≥ 10 min w `full.yml`); obraz źródłowy 1×1 z deklaracją 65535×65535, animacja z 100 tys. klatek, obraz o rozmiarze 1 GB → odrzucone przed dekodowaniem; serwer nigdy nie zwraca bajtów źródłowych obrazu (test: odpowiedź `/media/{sha256}` jest wynikiem ponownego kodowania).
- **R7-04** `[fast]` test statyczny QML: każdy `Text`, `Label`, `TextEdit`, `ToolTip.text`, `Text` w delegatach, wiążący dane z `model.*`/`description`/`title`/`error`, ma jawne `textFormat: Text.PlainText` (lub renderowany z bloków opisu); test dynamiczny: tytuł gry `<img src="https://example.com/x.png">` nie wywołuje żądania sieciowego.
- **R7-05** `[fast]` ekrany administratora: komunikaty błędów, nazwy zadań i `job.error` renderowane jako `PlainText`; brak `Qt.openUrlExternally` z danych serwera.
- **R7-06** `[ręcznie]` obowiązkowy przegląd bezpieczeństwa motywów (zgodnie z ETAPY).

### Etap 8: utwardzenie i wydanie

- **R8-01** `[ci]` `full.yml`: fuzzing (libFuzzer/AFL++, ≥ 30 min w nocnym przebiegu, korpus zapisany): parsery EsManifest/EsIndex, VDF/ACF, DAT/RDB, `theme.json`, sanityzator HTML, `safe_rel`, parser URL (`secure_link`), archiwa (libarchive przez ekstraktor), dekodery obrazów, odpowiedzi GOG (manifesty v1/v2, `goggame-*.info`, `*.script`); ASan/UBSan na całym zestawie.
- **R8-02** `[ci]` `release.yml`: podpis Ed25519 + SHA-256 w chronionym środowisku; klucz publiczny wkompilowany w klienta; test: klient odrzuca wydanie z niepoprawnym podpisem, z numerem wersji ≤ aktualnej, z wygasłymi metadanymi; aktualizator z rollbackiem wraca do poprzedniej wersji po awarii startu (test z podstawioną uszkodzoną wersją).
- **R8-03** `[ci]` instalator: `es-elevate.exe` w lokalizacji zapisywalnej tylko przez administratora albo weryfikowany Authenticode (zależnie od O-1); sprawdzenie ACL w teście po instalacji.
- **R8-04** `[ci]` SBOM wydania; skan zależności znanymi CVE (libarchive, libwebp, libpng, libjpeg-turbo, zlib-ng, OpenSSL, SQLite, Qt) bez wyników wysokich/krytycznych albo z udokumentowanym wyjątkiem.
- **R8-05** `[ręcznie]` przegląd bezpieczeństwa całości: `es-elevate` (ponownie), macierz autoryzacji, test penetracyjny LAN (rejestracja, WS, argon2, `updates/check`), próba obejścia filtra adresów, test kopii zapasowej (czy kopia `server_data` ujawnia sekrety).

## 5. Ryzyka zaakceptowane przez użytkownika

Opisane bez łagodzenia. Zaakceptowane w `docs/etap0/PODSUMOWANIE.md` (część 2, 2026-11-25) i w ADR 0001/0004.

### 5.1 Regulamin GOG (G5)

Serwer loguje się do konta GOG i automatycznie, cyklicznie pobiera gry i ich aktualizacje przez nieudokumentowane endpointy (`content-system`, `embed`) z użyciem publicznych danych klienta Galaxy (AUDYT-GOGGUI §10). Skutki:
- **Konto GOG może zostać ograniczone lub zablokowane**, co w skrajnym przypadku oznacza utratę dostępu do całej zakupionej biblioteki, nie tylko do funkcji EmuStart. Ryzyko jest tym większe, że ruch jest automatyczny, regularny i obejmuje całą bibliotekę.
- Endpointy mogą zmienić się lub zniknąć bez ostrzeżenia, a w CI nie ma testu kontraktowego z prawdziwym GOG (ADR 0001, Konsekwencje). Awaria wczytywania jest wtedy cicha do czasu ręcznej kontroli.
- Pobrane gry są kopiowane na serwer i **udostępniane innym urządzeniom i kontom**. Licencja GOG jest dla konta kupującego; udostępnianie osobom trzecim wykracza poza typowe „użytek własny” i jest odrębnym ryzykiem prawnym. Projekt tego nie blokuje technicznie (prawo `can_download` jest per konto, nie per właściciel licencji).
- `refresh_token` konta GOG trzymany na serwerze to zasób o wartości dla atakującego (T-45, T-82).

Środki, które projekt i tak stosuje (nie zmieniają zaakceptowanego ryzyka): limit 1 żądanie/s, równomierne rozłożenie sprawdzeń, interwał 7 dni, jitter.

### 5.2 Dystrybucja BIOS-ów i ROM-ów (E3, E4)

Serwer przechowuje i przesyła przez sieć BIOS-y (w tym Kickstarty Amigi), ROM-y i obrazy płyt, chronione prawem autorskim. Skutki:
- Przesyłanie ich do urządzeń **wymaga konta** (osobne prawo `can_emulate` usunięte decyzją Q3), ale to ograniczenie techniczne, nie prawne: nie sprawdza, czy właściciel konta legalnie posiada oryginał.
- Pliki na serwerze mogą zostać udostępnione osobom trzecim (konta rodziny, znajomi, współdzielone węzły Tailscale) lub wyciec (T-57, T-82). W wielu jurysdykcjach to naruszenie praw autorskich po stronie osoby udostępniającej, nie tylko pobierającej.
- Decyzja E4 **nadpisuje** rekomendację audytu (`AUDYT-EMULATORY.md` §11: „1.0 nie dystrybuuje BIOS-ów”). Jest to świadome odejście od zaleceń.
- Brak weryfikacji legalności ROM-ów jest stanem zamierzonym (jak w starym systemie).
- Nie dotyczy to wprost, ale wynika z modelu: serwer **dystrybuuje binaria emulatorów** (GPL i inne) do klientów, co może wymagać spełnienia warunków licencji (ADR 0004 o tym milczy; `AUDYT-EMULATORY.md` §11 wskazuje „wymaga przeglądu”). Użytkownik tego jeszcze nie zaakceptował: patrz O-7.

## 6. Pytania otwarte (wymagają decyzji użytkownika)

Z rekomendacją; bez decyzji nie da się zamknąć wymienionych etapów.

- **O-1. Model instalacji klienta i `es-elevate` (Etap 5, 8).** Klient instalowany per użytkownik (`%LOCALAPPDATA%`, bez UAC) czy w `Program Files` (instalator z UAC)? Od tego zależy, czy `es-elevate.exe` jest chroniony ACL-ami (T-35). Rekomendacja: `es-elevate.exe` w `Program Files` (jednorazowe UAC przy instalacji) albo — jeśli instalacja per użytkownik jest wymagana — zrezygnować z `es-elevate` w 1.0 i wymagać ręcznego uruchomienia redist przez użytkownika. Drugie pytanie: czy akceptujesz, że krok „ACL katalogu gry” zostaje usunięty z 1.0 (rekomendacja: tak) i że redist uruchamiane są tylko z podpisem Authenticode lub z wbudowanej tablicy znanych redist (rekomendacja: tak).
- **O-2. Polityka `auto` dla emulatorów z `digest` GitHuba (Etap 6b).** Czy nowe stabilne wydanie ma trafiać do klientów (a) od razu, (b) po opóźnieniu 72 h z możliwością wcześniejszego `reject`, czy (c) zawsze po ręcznym zatwierdzeniu? Rekomendacja: (b) dla `github_digest` i `vendor_checksums`, (c) dla `tofu_pinned`, MAME i FBNeo.
- **O-3. Podpis indeksów kluczem offline (1.0 czy 1.x).** Czy podpisywać `EsIndex` kluczem trzymanym poza serwerem, żeby kompromitacja serwera nie dawała automatycznie wykonania kodu na klientach? Rekomendacja: poza 1.0, ale zarezerwować pole `signature` w `EsIndex` w wersji 1 (po zamrożeniu formatu będzie to `version: 2`, bez zgodności wstecznej, ADR 0003).
- **O-4. Kto dostarcza motywy i jak (Etap 7).** Wgrywa tylko administrator, czy też użytkownicy? Czy motywy pochodzą z internetu (obce paczki)? Rekomendacja: wgrywa wyłącznie administrator, po step-upie, z ponownym kodowaniem obrazów na serwerze; paczki traktowane jak niezaufane wejście.
- **O-5. Czcionki w motywach (Etap 7).** Czy w 1.0 dopuszczać czcionki WOFF2 z serwera? Rekomendacja: nie; czcionki wyłącznie wbudowane w klienta (wybór z listy w `theme.json`), czcionki z motywów po 1.0 z sanityzacją (np. OTS).
- **O-6. Step-up hasłem dla operacji administratora (Etap 3, 4).** Czy dla `/admin/secrets`, logowania GOG, zarządzania użytkownikami i importu wymagać ponownego podania hasła (token „admin-scope” 10 min)? Rekomendacja: tak. Koszt: dodatkowy ekran w kliencie administratora.
- **O-7. Dystrybucja binariów emulatorów (licencje, GPL) (Etap 6b).** Czy akceptujesz ryzyko licencyjne dystrybucji binariów emulatorów z serwera do własnych urządzeń (wymóg oferty źródeł, odrębne regulaminy dostawców jak Citron/Forgejo)? To ryzyko jest wskazane w audycie, ale nie zostało wprost zaakceptowane. Rekomendacja: zaakceptować dla emulatorów z GitHub Releases w użytku własnym i zapisać w dokumentacji.
- **O-8. Kto będzie miał konta (Etap 3).** Tylko Ty i domownicy, czy również osoby spoza domu (Tailscale z udostępnionym węzłem)? Odpowiedź zmienia ocenę ryzyka z §5.2 (dystrybucja BIOS-ów i ROM-ów trzeciej stronie) i priorytet T-61/T-07. Rekomendacja: jeśli są konta osób spoza domu, `can_emulate` i `can_download` domyślnie wyłączone, a import i emulacja dostępne wyłącznie dla kont właściciela.
- **O-9. Kanał aktualizacji klienta (Etap 8).** Z serwera EmuStart (spójne z ARCHITECTURE §3: klient łączy się tylko z serwerem) czy z GitHub Releases (`ARCHITEKTURA-I-PLAN.md` P16)? Czy wydania mają być podpisane również Authenticode (kosztowny certyfikat)? Rekomendacja: z serwera (serwer pobiera wydanie z GitHub i sprawdza podpis Ed25519), bez Authenticode w 1.0; SmartScreen będzie ostrzegał, co użytkownik akceptuje.

## 7. Podsumowanie priorytetów do zamknięcia przed Etapem 2

Przed rozpoczęciem kodu zaktualizować dokumenty (właściciel: solution-architect):
1. ADR 0010: przepisać zgodnie z §3.5 (wejście `es-elevate` niezaufane; kopia redist do katalogu chronionego, Authenticode lub tablica; walidacja ACL; lokalizacja pomocnika).
2. ADR 0006: dodać `poll_secret`, entropię kodu, semafor argon2, sprawdzanie unieważnienia przy każdym żądaniu, bootstrap admina, pin SPKI, step-up.
3. ADR 0012 i `server-schema.md`: struktura bloków zamiast HTML i kolumna na zsanityzowany wynik; wymóg `PlainText` w QML.
4. ADR 0004 i 0008: wartości w polityce konfiguracji emulatorów (typy, zakazane klasy), opóźnienie wydań, `revoke now`, izolowany ekstraktor, ponowne kodowanie obrazów, brak czcionek z motywów.
5. Nowy ADR: aktualizacja klienta (T-79) i trasa wgrywania motywów (T-70).
6. `openapi.yaml`: tabela limitów per trasa (T-19, T-23), macierz uprawnień per trasa (T-20), `Origin`/`Host`.

Do zapisania przez koordynatora: `docs/security/THREAT-MODEL.md`.
## Status rewizji (2026-11-25)

Rewizja dokumentów Etapu 1 przez właściciela kontraktów po decyzjach użytkownika (`docs/etap0/PODSUMOWANIE.md` części 3–5) i po decyzji z 2026-11-25 o administracji wyłącznie lokalnej. Treść analizy powyżej nie została zmieniona. Oznaczenia: **zaadresowane** (gdzie), **zmienione decyzją** (decyzja użytkownika zmienia zagrożenie albo środek), **otwarte**.

### Zmiany modelu, które wpływają na całą analizę
- **Administracja tylko lokalnie (ADR 0019):** trasy `/admin/*` nie istnieją w sieciowym API; panel `es-admin.exe` działa przez named pipe z ACL Administrators, wymaga podniesionego tokenu i sesji konsolowej. Klient z rolą `admin` może tylko zatwierdzać urządzenia (`/devices/pending*`, strefa prywatna) i wyszukiwać grafiki kluczami serwera. Granica G2 nie obejmuje już operacji administracyjnych; dochodzi granica lokalna „pipe ↔ proces podniesiony” (zagrożenia i środki w ADR 0019).
- **Sieć (ADR 0007, O-8):** poza LAN i Tailscale działa opcjonalny port publiczny (domyślnie wyłączony, UPnP opcjonalnie). Strefa publiczna: ≤ 32 połączenia, ≤ 4 na adres, ≤ 10 żądań/s na adres, blokady po 20 nieudanych uwierzytelnieniach w 10 min (30 min, podwajane do 24 h), `/info` ograniczone, rejestracja domyślnie wyłączona, zatwierdzanie urządzeń niedostępne. Skutkiem przejęcia `device_token` z internetu jest dostęp do biblioteki (gry, ROM-y, BIOS-y), nie do serwera. Ryzyko §5.1 (udostępnianie licencji) i §5.2 (BIOS-y, ROM-y) rośnie o ekspozycję w internecie; przyjęte decyzją O-8.
- **Brak praw per konto (ADR 0018, Q3):** wszystkie odwołania do praw do pobierania i emulacji (§2.3, §3.11, §5.1, §5.2, O-8) są nieaktualne. Każde konto domownika pobiera wszystko; emulatory i BIOS-y instalują się automatycznie. Zostaje wymóg, że trasy z hashem serwują tylko obiekty z wersji `current`/`retiring`.
- **Klient przenośny (ADR 0014, O-1):** `device_token` w `<root>/data/device.bin` (DPAPI, zakres użytkownika) zamiast magazynu poświadczeń systemu; zasób „device_token” z §1.1 i granica klienta z §1.2 odpowiednio się zmieniają. `es-elevate` i granica G3 w obecnej postaci nie istnieją (ADR 0010).
- **Magazyn serwera i importy (ADR 0016):** `rom_roots` nie są już serwowane na żywo; ROM-y są kopiowane do magazynu przez `rom_import`. Zawartość źródeł importu pozostaje niezaufana (T-54, T-57).
- **Motywy odłożone (ADR 0008, O-4):** T-67–T-70 i część T-66 dotycząca motywów nie występują w 1.0.

### Punkty §7

| # | Status | Gdzie |
|---|---|---|
| 1. ADR 0010 | zaadresowane, zmienione decyzją (O-1) | ADR 0010: brak stałego pomocnika; redist jako instalator z UAC po Authenticode albo z tablicy SHA-256; HKCU, a HKLM przez jedno `reg import` z allowlisty z opisanym ryzykiem TOCTOU; krok ACL usunięty |
| 2. ADR 0006 | zaadresowane; step-up zmieniony decyzją | ADR 0006: `poll_secret`, kod 65 bit, semafor argon2, unieważnienie sprawdzane przy każdym żądaniu, pin SPKI; bootstrap admina w panelu lokalnym (ADR 0019); step-up nieaktualny, bo administracja jest lokalna |
| 3. ADR 0012 i `server-schema.md` | zaadresowane | ADR 0012 (bloki zamiast HTML, tokenizer, `PlainText`), `server-schema.md` `descriptions.blocks_json`, `openapi.yaml` `DescriptionBlocks` |
| 4. ADR 0004 i 0008 | zaadresowane; opóźnienie zmienione decyzją (O-2) | ADR 0004 (typowana polityka, zakazane klasy, wyłączone aktualizatory, `es-extract`), ADR 0017 (bez 72 h, zgodność stanów zapisu, `revoke now`), ADR 0020 i ARCHITECTURE §3 (`es-imgdec`, ponowne kodowanie), ADR 0008 (motywy odłożone, bez czcionek) |
| 5. Nowy ADR: aktualizacja klienta i wgrywanie motywów | zaadresowane; motywy zmienione decyzją (O-4) | ADR 0015 (aktualizacja klienta); wgrywanie motywów nie istnieje (ADR 0008) |
| 6. `openapi.yaml`: limity, macierz uprawnień, `Origin`/`Host` | zaadresowane; macierz zmieniona decyzją (Q3) | `openapi.yaml` `info.description` („Limity wspólne”, „Strefy sieci”, „Uprawnienia”), `x-es-max-body` i `x-es-rate-limit` per trasa; macierz uprawnień zbędna, zostaje test „trasy z hashem tylko dla obiektów wersji” |

### Zagrożenia K i W

| ID | P | Status | Gdzie |
|---|---|---|---|
| T-01 | W | zaadresowane | ADR 0006 (13 znaków, 65 bit, `used_at`, limity per adres, login i kod), `openapi.yaml` `EnrollCode` |
| T-02 | W | zaadresowane | ADR 0006, `server-schema.md` `enroll_pending.poll_hash`, `openapi.yaml` `/devices/enroll/poll` |
| T-04 | W | zaadresowane | ADR 0006, `openapi.yaml` `/devices/enroll` |
| T-06 | W | zaadresowane | ADR 0006, `server-schema.md` (uwagi do kont), `openapi.yaml` „Uprawnienia” |
| T-08 | W | zaadresowane, zmienione decyzją | ADR 0019, ADR 0006: pierwszy administrator tylko w panelu lokalnym; brak trasy HTTP |
| T-11 | K | zaadresowane | ADR 0006 (pin SPKI przed wysłaniem sekretów), ARCHITECTURE §6.8 |
| T-16 | W | zaadresowane | `events.md` §2 (5 s, limity połączeń, rozmiary ramek) |
| T-19 | W | zaadresowane | `openapi.yaml` „Limity wspólne”, ADR 0007 |
| T-20 | W | zmienione decyzją (Q3) | brak praw; zostaje: `/manifests/{sha256}` i chunki tylko z wersji `current`/`retiring` (`openapi.yaml`, ADR 0018) |
| T-22 | W | zaadresowane | `openapi.yaml` (`Sha256` `^[0-9a-f]{64}$`, opis `getManifest`); trasy motywów usunięte |
| T-24 | W | zmienione decyzją (O-2) | opóźnienie 72 h odrzucone; natychmiast przy zgodnych stanach zapisu (ADR 0017); środki: `revoke now`, przypięte hashe, allowlista, ekran zatwierdzenia z diffem plików (ADR 0017); ryzyko złośliwego wydania przyjęte |
| T-25 | W | zaadresowane, zmienione decyzją (O-2) | ADR 0004 (format wersji, `version_jump`), ADR 0017; `tofu_pinned` nie wymusza już `manual`, jeśli stany zapisu są zgodne |
| T-27 | W | zaadresowane | ADR 0004 (`es-extract`), ARCHITECTURE §3, §5 |
| T-28 | W | zaadresowane | ADR 0004 (allowlista, DNS, przekierowania) |
| T-30 | K | zaadresowane, zmienione decyzją (O-1) | ADR 0010: pomocnik nie istnieje |
| T-31 | W | zaadresowane | ADR 0010 (uchwyt bez współdzielenia zapisu dla redist i pliku `.reg`, ponowne porównanie) |
| T-32 | K | zaadresowane | ADR 0010: krok ACL usunięty; ADR 0014: katalog bez podniesienia, odrzucanie katalogów systemowych |
| T-33 | K | zaadresowane | ADR 0010: Authenticode z allowlistą wydawców albo tablica SHA-256, UAC pokazuje prawdziwego wydawcę; wdrożone 5c-2 (`gog_redist`, `run_redist_checked`: jeden uchwyt od sprawdzenia do końca procesu, argumenty z tablicy klienta; `test_gog_redist.cpp`) |
| T-34 | W | zaadresowane | ADR 0010 (rewizja 2026-12-12: `Software\…` z blokadą drzew systemowych, typy, długości, bez linków; kasowanie tylko kluczy utworzonych przez instalację, po allowliście; `test_gog_script.cpp`, `test_gog_finalizer.cpp`) |
| T-35 | W | zaadresowane, zmienione decyzją (O-1) | ADR 0010: brak programu z podniesieniem w katalogu klienta |
| T-37 | W | otwarte do Etapu 4 | wymagania R4-01…R4-05 bez zmian (§4); kontrakt w es-manifest-v1 §3, §8 |
| T-38 | W | otwarte do Etapu 4 | es-manifest-v1 §5; ARCHITECTURE §6.3 krok 4 (tworzenie bez reparse); test R4-07 |
| T-39 | W | zaadresowane | ARCHITECTURE §6.1 krok 8, `client-schema.md` `job_files` |
| T-41 | W | zaadresowane | ADR 0002, ARCHITECTURE §6.1 krok 2 |
| T-45 | W | zaadresowane | ADR 0001 (sekrety nigdy w logach), ARCHITECTURE §7 `es_common` (redakcja); test R2-06 w ETAPY Etap 2 |
| T-49 | W | zaadresowane | ADR 0001, ETAPY Etap 5 |
| T-50 | W | zaadresowane | ADR 0001, ETAPY Etap 5 |
| T-52 | W | zaadresowane | ADR 0001 (allowlista hostów GOG) |
| T-53 | W | zaadresowane | ARCHITECTURE §6.6 krok 3 |
| T-56 | W | zaadresowane | ARCHITECTURE §6.4, §6.6 (`strip_secrets`); test R5-05 |
| T-57 | W | zaadresowane, zmienione modelem | ADR 0016: źródła tylko czytane przy imporcie, bez dowiązań; serwowane są wyłącznie dane z magazynu |
| T-63 | W | zaadresowane | ADR 0012, `openapi.yaml` `DescriptionBlocks` |
| T-65 | W | zaadresowane | ADR 0020 (allowlista, 16 MB, 64 Mpx), ADR 0007 |
| T-66 | W | zaadresowane | ADR 0020, ARCHITECTURE §3 (`es-imgdec`, ponowne kodowanie); dla motywów nie dotyczy (ADR 0008) |
| T-67 | W | nie dotyczy 1.0 (O-4) | ADR 0008 |
| T-68 | W | nie dotyczy 1.0 (O-4, O-5) | ADR 0008: czcionki tylko wbudowane |
| T-71 | W | zaadresowane | ADR 0010, ARCHITECTURE §6.7 |
| T-74 | W | zaadresowane | ADR 0004, `server-schema.md` `emulator_policy.value_type`, `domain_json` |
| T-79 | W | zaadresowane | ADR 0015 |
| T-80 | W | zaadresowane | ADR 0015, ETAPY Etap 2 i 8 (chronione środowisko, akcje przypięte do SHA, `permissions`) |
| T-83 | W | zaadresowane | ARCHITECTURE §6.7 (bez tytułów okien), §7 `es_common`; ETAPY Etap 2 |

### Zagrożenia S i N zmienione decyzjami
- **T-07, T-61** (step-up, przejęta sesja administratora): zmienione decyzją; administracja tylko lokalnie (ADR 0019). Przejęte urządzenie z rolą `admin` może tylko zatwierdzać urządzenia (strefa prywatna, `audit_log`) i zużywać limit kluczy API serwera.
- **T-05:** zaadresowane (ADR 0006, `server-schema.md` `auth_throttle` z `zone` i `login`).
- **T-10:** zaadresowane (ADR 0007, `openapi.yaml` `ServerInfo`).
- **T-12, T-13:** zaadresowane (ADR 0006).
- **T-14, T-15:** zaadresowane (ADR 0007, `openapi.yaml`); zakres Tailscale ograniczony powiązaniem nasłuchu z adresem interfejsu.
- **T-29, T-55, T-62:** zmienione decyzją; `source_ref`, ścieżki importu i ustawienia tylko w panelu lokalnym albo w pliku konfiguracyjnym; UNC dozwolone, bo podaje je administrator lokalnie (ADR 0016, 0019).
- **T-36:** zastąpione dziennikiem finalizacji w `<root>/data/logs/` (ADR 0010).
- **T-47, T-51, T-59, T-82, T-84, T-85, T-86, T-87:** zaadresowane (ADR 0001, 0004, 0016, 0017, `server-schema.md`).
- **T-70:** nie dotyczy 1.0 (ADR 0008).
- **Nowe zagrożenia panelu lokalnego** (inny użytkownik komputera, proces bez podniesienia, fałszywy pipe, dostęp zdalny): opisane ze środkami w ADR 0019. Do dopisania do §2 przez security-reviewera przy przeglądzie Etapu 3.
- **Nieaktualne od 7-3** (klucze są tylko u klienta). **Klucze API kont na serwerze (ADR 0020):** nowy zasób w `secrets.bin` (ta sama ochrona co T-82); wyszukiwanie grafik na żądanie konta zwiększa ruch do zewnętrznych dostawców (limit 30/h na konto). Do dopisania do §1.1 i §2.10 przy przeglądzie Etapu 7.

### Pytania §6
O-1, O-2, O-3 (bez podpisu w 1.0, pole `signature`), O-4, O-7, O-8, O-9: rozstrzygnięte przez użytkownika (PODSUMOWANIE części 4–5). O-5: rozstrzygnięte przez O-4 (brak czcionek z serwera). O-6: nieaktualne po decyzji o administracji lokalnej.

### Uzupełnienie statusu: PODSUMOWANIE części 7 i 8 (2026-11-25)

Decyzje części 7–8 mają pierwszeństwo przed wpisami wyżej, gdzie się różnią.

**Biblioteka na dyskach serwera, bez kopii (część 8, ADR 0016).**
- Archiwum GogGui (`<rom_root>\gog`, u użytkownika `<udział sieciowy>\GOG\`) jest przejmowane na miejscu jako magazyn GOG serwera; ROM-y są indeksowane i serwowane na miejscu jako zakresy plików. Wpis „Magazyn serwera i importy” w „Zmianach modelu” wyżej jest w tym zakresie nieaktualny.
- **T-53** (podstawione chunki w archiwum): zaadresowane jak wcześniej, ale przy przejęciu, nie imporcie; zły chunk jest pobierany z CDN na to samo miejsce (ADR 0016, ARCHITECTURE §6.6).
- **T-54** (`pid`, `build`, symlinki, `*.tmp`): zaadresowane (ADR 0016, ARCHITECTURE §6.6 pkt 2); `*.tmp` i `*.gogpart` usuwa serwer jako jedyny piszący.
- **T-57** (symlink w korzeniu ROM-ów): **zmienione modelem, ponownie istotne.** Serwowane są bajty z plików korzenia, więc indeksator nie podąża za dowiązaniami ani reparse pointami, a ścieżka kanoniczna każdego pliku musi leżeć pod korzeniem; ta sama kontrola przy każdym otwarciu do serwowania (ADR 0016).
- **T-55** (UNC, NTLM): zaadresowane; korzenie tylko na dyskach lokalnych serwera, UNC odrzucane (ADR 0016).
- **Nowe: drugi piszący w magazynie GOG.** Ryzyko uszkodzenia, gdy GogGui albo zapis przez udział `<udział sieciowy>\GOG\` zmienia pliki po przejęciu. Środki: znacznik `archive.json` (`es-server-gog-store`), na który GogGui reaguje odmową; `es-server.lock` trzymany na wyłączność; nowy chunk nigdy nie nadpisuje istniejącego pliku o innej treści; `gog_verify` co `gog.verify_interval` dni; klient weryfikuje SHA-256 każdego chunka. Zalecenie: udział `<udział sieciowy>\GOG\` tylko do odczytu. **Otwarte** do Etapu 5: dokładny układ extras GogGui.
- **Nowe: integralność plików ROM zmienionych poza serwerem.** Wykrywanie: `rom_index` porównuje `size` i `mtime_ns` (zmiana → `changed`, ponowne hashowanie, nowa wersja pakietu, `audit_log`); zmiana treści bez zmiany `mtime_ns` jest wykrywana przy serwowaniu (serwer liczy SHA-256 zakresu przed wysłaniem; niezgodność → 404 i `changed`) i przez klienta (SHA-256 chunka). Brak pliku → `missing`, 404, gra zostaje. Serwer nigdy nie zapisuje w korzeniach ROM-ów (ADR 0016).
- **T-85** (miejsce na dysku): zaadresowane z progami dla `<server_data>` i korzenia GOG (ADR 0016).

**Panel `es-admin` bez UAC, tylko sesja konsoli (część 7 pkt 2–3, ADR 0019).**
- ACL pipe tylko dla SID konta Windows, na którym działa serwer; podniesienie nie jest wymagane. Usługa działa na koncie tego użytkownika (nie LocalSystem), panel łączy się z sesji konsoli tego samego konta.
- **Zmienione decyzją:** dowolny proces działający jako konto serwera może administrować serwerem (wcześniej wymagane było UAC). Ryzyko przyjęte; taki proces i tak ma dostęp do plików i sekretów DPAPI tego konta. Środki: `audit_log`, sekrety tylko do zapisu, zalecenie, by na koncie serwera nie uruchamiać niezaufanych programów.
- Sesja inna niż konsola (RDP) jest odrzucana; narzędzia zdalnego dostępu do sesji konsoli działają w sesji konsoli, więc zdalny podgląd ekranu = dostęp fizyczny (zaakceptowane).

**Wszystkie emulatory i BIOS-y bez limitu (część 7 pkt 4, ADR 0018).** Każde urządzenie dostaje wszystkie BIOS-y; ekspozycja z §5.2 dotyczy wszystkich urządzeń domowników. Przyjęte decyzją.

**Grafiki: lokalna kopia u klienta i pobieranie awaryjne (część 7 pkt 5, ADR 0020).** Nowa powierzchnia ataku po stronie klienta:
- **Klient parsuje obrazy z internetu** (tylko w trybie awaryjnym): dekodowanie wyłącznie w `es-imgdec` u klienta (osobny proces, Job Object z limitem pamięci i czasu, niski poziom integralności, bez sieci, dostęp tylko do katalogu wymiany), limity 16 MB i 64 Mpx przed dekodowaniem, wynik ponownie kodowany do WebP. T-66 w części „klient dostaje wyłącznie warianty z serwera” jest **zmienione decyzją**; ryzyko błędu parsera ograniczone izolacją procesu.
- **Połączenia wychodzące klienta:** tylko do SteamGridDB, LaunchBox i IGDB z wbudowanej listy hostów, HTTPS z systemowym magazynem CA, bez przekierowań poza listę; adres składany z wbudowanego szablonu i walidowanego `ref`, nigdy z URL podanego przez serwer (brak SSRF z klienta i śledzenia przez spreparowany plan). Ujawnienie IP klienta dostawcom: przyjęte.
- **Klucze API użytkownika lokalnie:** `<root>/data/keys.bin`, DPAPI w zakresie użytkownika Windows (jak `device.bin`); redakcja w logach (T-83). Proces tego samego użytkownika może je odczytać (jak `device.bin`). Kopia na serwerze w `SecretStore` (T-82).
- **Plan pobierania od serwera** (`/me/media-plan`): serwer może wskazać tylko `sha256` i identyfikatory zasobów; przejęty serwer może wymusić pobranie dowolnego obrazu z tych trzech dostawców, ale nie z innych hostów.
- Do dopisania do §1.1, §1.2 (granica klient ↔ internet dla grafik) i §2.10 przy przeglądzie Etapu 7.
- **Rewizja 2026-12-23 (ADR 0020):** pobieranie od dostawców jest zwykłą drogą, nie awaryjną; lista hostów obejmuje SteamGridDB, iiDB, IGDB,
  Libretro, ArcadeDB i TheGamesDB, bez LaunchBox. Kluczy API nie ma na serwerze. Serwer podaje dostawcę i `ref`, nigdy adres. Konto domownika
  może zapisać wspólny wybór automatyczny: skutkiem jest co najwyżej inny obraz od dozwolonego dostawcy. Logo platform (SVG) rysuje proces
  klienta, ale tylko pliki o SHA-256 zapisanym w programie. Przegląd bezpieczeństwa przed scaleniem kroków 7-2…7-5.
- **Ilustracje serii (8-6):** serwer wydaje obrazy z folderu właściciela `series-art` bez dekodowania, tylko pliki z własnej
  listy (bez dowiązań, ≤ 16 MB, limit żądań wspólny z `/media`). Klient dekoduje je w `es-imgdec` i zapisuje wynik pod nazwą
  wyliczoną z identyfikatora, więc serwer nie wskaże innego pliku we wspólnym katalogu grafik.
- **Zapisy gier (6c-1):** serwer przyjmuje i oddaje bajty bez interpretowania. Kawałek trafia na dysk pod własnym SHA-256 w folderze
  konta; nazwy plików od klienta są tylko w bazie i nie tworzą ścieżek na serwerze. Konto widzi tylko swoje wersje i kawałki, a
  odpowiedź „brakuje” nie zdradza, co mają inne konta. Limity: 4 MiB na żądanie, 1 GiB i 1000 plików na paczkę, 20 GiB na konto
  razem ze spisami, 2 GiB wolnego miejsca na dysku,
  1200 żądań na minutę na urządzenie. Klient (6c-2) sprawdza nazwy i skróty przed zapisem u siebie.
- **Obrazki stanów gry (6c-3b):** `es-imgdec` czyta też nagłówek stanu DuckStation (zstd): rozmiar i położenie sprawdzone przed
  użyciem, bufor wyjściowy z limitu wymiarów. Stan mógł przyjść z innego urządzenia konta, więc klient sam go nie rozpakowuje.
- **Animacje (7-2):** nowe parsery w `es-imgdec`: giflib, libwebpdemux i własne dzielenie APNG na klatki. Ta sama izolacja; limity: 64 MB,
  płótno 16 Mpx, 1000 klatek, 2048 Mpx łącznie, liczone przed zakodowaniem kolejnej klatki, i limit czasu procesu.
- **Baza LaunchBox (7-11):** serwer łączy się z `gamesdb.launchbox-app.com` (lista hostów, HTTPS). Paczka do 1 GB, rozpakowanie w `es-extract`,
  własny czytnik XML bez DTD i encji zewnętrznych, element do 4 MB; ucięty plik i nagły spadek liczby dopasowań nie kasują opisów. Tekst jest obcy: sanityzacja jak opisy GOG, limity pól kontraktu.

**Wpisy rejestru gier GOG (część 7 pkt 6, ADR 0010).** HKCU i HKLM są niezbędne i zaakceptowane jako wyjątek od przenośności; ustawienie blokujące HKLM usunięte. T-34 bez zmian (allowlista kluczy, typów i długości); ryzyko TOCTOU `reg import` opisane w ADR 0010.

### Uzupełnienie statusu: część 9, warianty ROM-ów i hardlinki (2026-11-25)

**Magazyn GOG przeniesiony do `<server_data>\store\gog` (część 9 pkt 1, ADR 0016).** Przy przejęciu archiwum jest przenoszone z udziału `<rom_root>\gog` jedną atomową zmianą nazwy katalogu w obrębie woluminu (inny wolumin → odmowa, bez kopiowania), z dziennikiem faz i wznowieniem po awarii. **Ryzyko drugiego piszącego przez udział `<udział sieciowy>\GOG\` znika dla GOG**, bo magazyn nie leży już w udziale; zostaje ochrona przed GogGui (znacznik `archive.json`, `es-server.lock`) i `gog_verify`. Wpis „drugi piszący w magazynie GOG” wyżej jest w części dotyczącej udziału nieaktualny. Zalecenie: nie udostępniać `<server_data>`. ROM-y zostają w udziale `<rom_root>` i są tylko czytane.

**Usługa na koncie użytkownika (część 9 pkt 2):** przyjęta; ocena ryzyka panelu bez UAC z uzupełnienia części 7–8 obowiązuje.

**Grafiki w wysokiej rozdzielczości (część 9 pkt 3, ADR 0020):** okładki i logo ≤ 2000 px, tła 1920 px (4K opcjonalnie), miniatury generowane lokalnie w `es-imgdec`. Generowanie miniatur dekoduje pliki już ponownie zakodowane przez serwer (albo przez `es-imgdec` w trybie awaryjnym), więc nie dodaje nowej powierzchni; limit wymiarów 2000 px zmniejsza koszt dekodowania.

**Warianty ROM-ów (ADR 0021):** gra ↔ wiele wariantów, pakiet `rom:<variant_id>`. Bez nowych zagrożeń K/W; nazwy wariantów, regiony i autorzy tłumaczeń pochodzą z nazw plików i DAT, więc są danymi niezaufanymi do wyświetlania (`Text.PlainText`, T-63) i walidowane wzorcami w `openapi.yaml`.

**Hardlinki w korzeniach ROM-ów (ADR 0021):**
- **Ocena:** hardlink w `<rom_root>` może wskazywać plik spoza korzeni na tym samym woluminie, w tym pliki serwera w `<server_data>` (np. `secrets.bin`, `server.sqlite`, klucz TLS). FileId nie mówi o pochodzeniu pliku. Serwer tylko czyta, więc skutkiem jest **ujawnienie** (plik serwera serwowany jako „ROM” każdemu urządzeniu domownika, także przez port publiczny), nie zapis. Utworzenie takiego linku wymaga prawa otwarcia pliku docelowego (lokalnie na serwerze albo przez SMB tylko w obrębie udziału, więc z zewnątrz nie da się podlinkować plików spoza `<rom_root>`). Realny wektor: proces lub osoba z dostępem lokalnym do komputera serwera i prawem odczytu plików serwera. Priorytet: **S**.
- **Zabezpieczenia:**
  1. ACL `<server_data>`: dostęp tylko dla konta serwera i `SYSTEM` (bez `Users`, bez udziału), więc inne konta nie mogą utworzyć linku do plików serwera;
  2. przy indeksowaniu obiektu z `NumberOfLinks > 1` serwer wylicza wszystkie nazwy pliku (`FindFirstFileNameW`/`FindNextFileNameW`); koszt dotyczy tylko plików z wieloma linkami i jest proporcjonalny do liczby linków, więc jest tani. Jeśli którakolwiek nazwa leży poza zarejestrowanymi korzeniami ROM-ów, w szczególności pod `<server_data>`, obiekt dostaje flagę `suspicious`, nie jest serwowany, a panel pokazuje alarm z listą ścieżek. Administrator może jawnie zaakceptować link spoza korzeni (np. własna kopia zapasowa), ale nigdy pod `<server_data>`;
  3. dodatkowo pliki z rozszerzeniem spoza listy systemu nie są indeksowane, a otwarcie do serwowania ponownie sprawdza FileId i `size`/`mtime_ns` (`changed` → brak serwowania).
- **T-57 (dowiązania symboliczne i junction):** bez zmian, nadal odrzucane: indeksator otwiera każdą ścieżkę z `FILE_FLAG_OPEN_REPARSE_POINT` i pomija obiekty z atrybutem `FILE_ATTRIBUTE_REPARSE_POINT`; ścieżka kanoniczna musi leżeć pod korzeniem.
- **Klient:** tworzy hardlinki tylko wewnątrz `<root>` między plikami o tym samym `sha256` z własnych pakietów, z atrybutem tylko do odczytu; podmiana przy aktualizacji zmienia ścieżkę, nie treść drugiego linku. Bez nowego ryzyka poza granicą „proces tego samego użytkownika” (§1.3).

**Skala (51 tys. gier dziś, cel 100 tys. gier, 400 tys. wariantów, 500 tys. obiektów, 1 mln ścieżek):** T-19, T-23 i budżety DoS bez zmian; `/library` i delty skalują się liniowo w O(strona) i O(zmienione).

## Status: decyzja „tylko Windows” (2026-11-27)

T-82 (szyfrowanie `secrets.bin` na Linuksie) oraz flagi GCC/Clang z R2-07 są nieaktualne: projekt buduje się i działa wyłącznie na Windows (DPAPI). Sanitizer w CI: ASan MSVC.
