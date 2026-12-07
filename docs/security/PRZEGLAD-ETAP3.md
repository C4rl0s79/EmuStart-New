# Przegląd bezpieczeństwa Etapu 3 (R3-21) — 2026-12-01

Stan: `main` po scaleniu PR #16 (`ac171b3`) i poprawki z tego przeglądu. Przegląd ręczny: wymagania R3 z
`THREAT-MODEL.md` zestawione z testami w repozytorium, potem przejrzenie powierzchni ataku dodanych w Etapie 3.

Zakres: auth, TLS, strefy sieci, ścieżki i serwowanie plików, parsery, magazyn treści, panel lokalny, `es-imgdec`.

## Wymagania R3

| Wymaganie | Stan | Dowód (testy) |
|---|---|---|
| R3-01 kanonizacja | spełnione | `libs/manifest/tests/test_canonical.cpp` |
| R3-02 P1–P9, zgodność `unit.key`/`package.id` | spełnione | `test_manifest.cpp`, `ContentStore::stage_version` (`check_manifest_for_unit`) |
| R3-03 konflikty ścieżek | spełnione | `test_manifest.cpp` |
| R3-04 inflate z limitem | spełnione | `test_inflate.cpp`; `put_chunk` odrzuca bombę zlib (`test_content_store.cpp`) |
| R3-05 MD5 GOG a SHA-256 | przeniesione do 5a | decyzja użytkownika 2026-12-01; dziś `put_chunk` odrzuca każdy zły SHA-256 |
| R3-06 kody, blokady, `poll_secret` | spełnione | `test_auth.cpp` |
| R3-07 unieważnienie urządzenia i konta | spełnione | `test_auth.cpp`, `test_events.cpp`, `test_tls.cpp` (4004) |
| R3-08 kolejka Argon2 | spełnione | `test_password.cpp` (R3-08); od 3c-5b haszowanie poza `db_mutex` (`test_db_lock.cpp`) |
| R3-09 „admin-scope” w sieci | nie dotyczy | ADR 0019: administracja tylko przez named pipe; `/admin/*` przez TCP → 404 (`test_http.cpp`) |
| R3-10 pierwszy administrator | spełnione (zmienione) | żadna trasa sieciowa nie tworzy kont; pierwsze konto przez pipe (`test_server.cpp`, T-08); `--create-admin` zastąpione przez `es-admin users add` |
| R3-11 TLS, `Origin`, `Host`, `::ffff:` | spełnione po stronie serwera | `test_tls.cpp` (TLS 1.3, pin), `test_http.cpp` (Host, Origin, `::ffff:8.8.8.8`); test klienta z obcym certyfikatem: etap 4 (klient) |
| R3-12 macierz uprawnień pakietów | nie dotyczy | ADR 0018: brak praw per konto; zostaje reguła „manifest tylko z wersji do serwowania” (`test_content_store.cpp`, `test_http.cpp`) |
| R3-13 `revoke now`, GC a odczyt | spełnione | `test_http.cpp` (410 po `revoke_now`), `test_content_store.cpp` (dzierżawa chroni chunk) |
| R3-14 logi z kanarkami | nie dotyczy w Etapie 3 | serwer nie loguje żądań; stderr tylko komunikaty startu i błędów bazy bez danych żądań; R3-14 wraca z logowaniem (R2-06) |
| R3-15 limity HTTP | spełnione | `test_tls.cpp` (431, 413), `test_http.cpp` (R3-15: 413 ponad 256 KiB, 1001 pozycji → 422, zły `sha256` → 422) |
| R3-16 sanityzator opisów | spełnione | `test_description.cpp` |
| R3-17 SQL tylko z parametrami | spełnione | lint `check_sql_concat.py` (CTest), `sql_static_array` (consteval), testy cudzysłowów |
| R3-18 raporty urządzeń | nie dotyczy w Etapie 3 | trasy raportów powstają w etapie 4 |
| R3-19 `/updates/check` przy 8 klientach; 200 WS | częściowo | 8 klientów: `[budget]` w `server/infra/tests/test_perf.cpp` (najgorsze 8 ms lokalnie). 200 połączeń WS: **otwarte**, patrz niżej |
| R3-20 `secrets.bin` | spełnione | `test_secret_store.cpp` |

## Powierzchnie ataku dodane w Etapie 3

1. **Serwowanie pakietów** (`getPackageIndex`, `getManifest`, `getChunk`, `/updates/check`).
   - Ścieżki plików wyłącznie z SHA-256 (`chunk_rel`, `document_rel`); wartości z bazy nie wskazują plików.
   - Id pakietu: jedno dekodowanie `%XX`, potem walidacja C-24 (`package_kind_of`); `%2F`, `%00` i `..` odpadają.
   - `Range`: jeden zakres, liczby bez znaków dodatkowych, wynik w granicach `csize`; zły → 416.
   - Bez uwag.
2. **Magazyn treści i GC.**
   - Każdy plik sprawdzany przy odczycie (indeksy, manifesty i ChunkSety przez SHA-256).
   - GC działa na wyłączność z zapisem, pomija czytane chunki i treść nowych wersji.
   - Bez uwag.
3. **Panel lokalny** (`/admin/*`, `es-admin`).
   - Wejście tylko przez named pipe z kontrolą SID i sesji (ADR 0019); klient sprawdza obraz procesu serwera.
   - Sekrety tylko do zapisu, poza odpowiedziami, błędami walidacji i `audit_log` (testy).
   - Ostatni administrator chroniony; każda zmiana w `audit_log`.
   - Bez uwag.
4. **`es-imgdec`.**
   - AppContainer bez uprawnień: test pokazuje odmowę sieci i pliku użytkownika, a bez izolacji te same próby
     przechodzą.
   - Job Object z limitem pamięci i jednego procesu; limit czasu; tylko przekazane uchwyty.
   - Limity T-65 sprawdzane w nagłówku przed dekodowaniem; zawsze ponowne kodowanie (T-66).
   - ACL dla ALL APPLICATION PACKAGES na pliku programu to świadoma decyzja użytkownika (odczyt i wykonanie,
     bez zapisu).
   - Bez uwag.
5. **`es-server`.**
   - Nasłuch prywatny tylko na konkretnym adresie; publiczny wyłącznie z pliku konfiguracyjnego (T-62).
   - Ustawienia panelu nie obejmują kluczy bezpieczeństwa (test 422).
   - Bez uwag.
6. **Blokada bazy zwalniana na wolną pracę** (`DbLock`, 3c-5b).
   - **Znalezisko (naprawione dokumentacją):** `UnlockedHasher` zwalnia jedyne połączenie SQLite na czas Argon2.
     Wywołany wewnątrz otwartej transakcji wpuściłby polecenia innego wątku do tej transakcji.
   - Dziś każde wywołanie haszuje przed `begin()`.
   - Niezmiennik zapisany przy klasie (`password.hpp`), a wpis tutaj jest punktem kontrolnym dla przyszłych
     przeglądów.

## Poprawki w ramach przeglądu

- `ContentStore::check_updates`: całe żądanie jednym zapytaniem (`json_each`) zamiast 1000 osobnych. Lokalnie
  pojedyncze żądanie poniżej 1 ms, 8 równoległych klientów najwyżej 8 ms (wcześniej 36 ms).
- Testy: R3-15 dla `/updates/check` i R3-19 dla 8 klientów.
- Niezmiennik `UnlockedHasher` w kodzie.

## Otwarte

- **R3-19, 200 połączeń WS:** ~~limit `EventHubOptions::max_total = 128` (T-16) jest niższy niż 200 z wymagania.~~
  **Zamknięte w etapie 4h-1 (2026-12-02):** pomiar w osobnym procesie serwera (Debug, lokalnie): 200 połączeń =
  27,2 MiB przyrostu pamięci prywatnej (~139 KiB na połączenie), budżet 64 MiB; `max_total` = 256, limit na
  urządzenie 4 bez zmian. Test `[budget]` w `client/app/tests/test_ws_budget.cpp` (CI: preset perf).
- **R3-11, test klienta:** ~~klient z niezgodnym pinem nie wysyła `Authorization` — etap 4 (klient).~~
  **Zamknięte w Etapie 4:** test `es_net R3-11: inny klucz serwera…` (PRZEGLAD-ETAP4, R4-09).
- **Strumieniowanie chunków:** ~~chunk do 32 MiB czytany do pamięci poza blokadą (`shortcut:`). Pomiar pamięci przy
  8 klientach × 8 chunków w locie razem z harnessem z etapu 4.~~
  **Zamknięte w 4h-3 (2026-12-07):** chunk wysyłany po 1 MiB; 8 pobrań chunka 32 MiB naraz: +9,2 MiB pamięci serwera.

**Werdykt:** w Etapie 3 nie znaleziono podatności do naprawy. Jedno znalezisko projektowe (niezmiennik
`UnlockedHasher`) zostało zapisane w kodzie. Otwarte punkty zależą od klienta z etapu 4.
