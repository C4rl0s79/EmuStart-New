# Protokół zdarzeń WebSocket `GET /api/v1/events`

Status: Etap 1, rewizja 2026-11-25. Właściciel: solution-architect (ADR 0013). Indeks: `ARCHITECTURE.md` §11. Zmiany: `CHANGES-TO-CONTRACTS.md` (C-1, C-2, C-5, tabela statusu). Ten sam protokół (bez `auth`) obsługuje kanał panelu lokalnego `GET /admin/events` po named pipe (`admin-local.yaml`, ADR 0019).

## 1. Zasady
- **Kierunek.** Zdarzenia służą tylko do unieważniania i odświeżania. Źródłem prawdy są trasy HTTP. Zgubione zdarzenie nigdy nie psuje stanu, bo klient odtwarza go przez `GET /library?since=` i ETag.
- **Brak zdarzenia „aktualizacja dostępna” (ADR 0002).** Serwer nie wysyła zdarzeń o nowych wersjach pakietów: `update.available` nie istnieje, nowa wersja `current` nie wywołuje żadnego zdarzenia, a `game.changed` nie zawiera zmian `index_sha256`. Aktualizacje wykrywa wyłącznie klient przez `POST /updates/check`.
- **Koszt.** Żadne zdarzenie nie kosztuje O(biblioteka). Hub serializuje każde zdarzenie raz i rozsyła ten sam bufor. Koszt rozsyłki to O(liczba połączeń × rozmiar).

## 2. Połączenie i uwierzytelnienie
1. **TLS** jak dla HTTP (przypięty SPKI, ADR 0006). Działa w obu strefach sieci (ADR 0007); w strefie publicznej obowiązują jej limity połączeń i blokady. URL to dokładnie `wss://<host>:<port>/api/v1/events`.
   - **Token nigdy nie trafia do URL.** Każdy parametr query → HTTP 400 `bad_request` przed upgrade.
   - Nagłówek `Origin` w żądaniu upgrade → HTTP 403 `forbidden`. Klient Qt go nie wysyła; to ochrona przed cross-site WebSocket hijacking.
2. **Wariant A (zalecany): nagłówek.** `Authorization: Bearer esa_…` w żądaniu upgrade.
   - Token nieważny → HTTP 401 (problem+json), bez upgrade.
   - Token ważny → upgrade i od razu `hello`.
3. **Wariant B: pierwsza wiadomość.** Upgrade bez nagłówka, potem klient w ciągu **5 s** wysyła ramkę `auth`.
   - Brak `auth` w tym czasie → zamknięcie 4000.
   - Zły token → 4001.
   - Każda inna ramka przed `auth` → 1008.
4. **Limity połączeń.**
   - ≤ 4 jednoczesne połączenia na urządzenie i ≤ 128 łącznie. Przekroczenie → HTTP 429 przed upgrade albo 1013 po nim.
   - Upgrade bez uwierzytelnienia: ≤ 16 naraz na adres.
5. **Odnowienie tokenu w trakcie połączenia.** Klient przed `token_expires_at` z `hello` wysyła `auth` z nowym tokenem tego samego urządzenia.
   - Serwer odpowiada nowym `hello`.
   - Token innego urządzenia → 1008.
   - Po wygaśnięciu tokenu bez odnowienia serwer czeka 60 s, potem zamyka połączenie kodem 4001.
6. **permessage-deflate jest wyłączone** (prostota, brak wyroczni kompresji przy tokenie w tym samym strumieniu).

## 3. Ramka
Wyłącznie ramki tekstowe, UTF-8, jeden obiekt JSON na ramkę, bez fragmentacji. Ramka binarna → 1003.

```json
{"type":"library.delta","seq":42,"data":{ ... }}
```

| Pole | Typ | Reguła |
|---|---|---|
| `type` | string | nazwa na drodze z kropką (`library.delta`), mapowanie na `EventType` w tablicy nazw `es_api` |
| `seq` | int | licznik ramek nadawcy w obrębie połączenia, od 1, +1 na ramkę; serwer i klient liczą osobno. Służy do diagnostyki i wykrywania błędów implementacji (luka w `seq` serwera = błąd, klient zamyka 1002 i łączy się ponownie). Nie zastępuje `rev`. |
| `data` | object | schemat zależny od `type`; nieznane pola klient ignoruje, nieznany `type` klient ignoruje (log debug) |

**Rozmiary.**
- Ramka od klienta ≤ 4 KiB; większa → 1009.
- Ramka od serwera ≤ 80 KiB: `library.delta` ≤ 64 KiB w `data` plus koperta.
- Klient odrzuca ramki serwera > 128 KiB (1009).

## 4. Zdarzenia

Odbiorcy:
- **wszyscy**: każde uwierzytelnione połączenie;
- **admin**: połączenia kont z rolą `admin` w strefie prywatnej (tylko `device.enroll_requested`);
- **panel**: kanał panelu lokalnego (`/admin/events` po pipe);
- **urządzenie**: połączenia danego `device_id`.

| type (`EventType`) | Kierunek | Odbiorca | Maks. `data` | Częstotliwość | Łączenie | Koszt serwera |
|---|---|---|---|---|---|---|
| `auth` (`auth`) | K→S | – | 256 B | 1 na połączenie + 1 na odnowienie tokenu (≤ 1/min) | – | O(1) (hash + lookup) |
| `hello` (`hello`) | S→K | połączenie | 1 KiB | po auth, po odnowieniu tokenu, po zmianie roli konta | – | O(1) (`server_rev` w pamięci) |
| `library.delta` (`library_delta`) | S→K | wszyscy | 64 KiB | ≤ 4/s (takt 250 ms), tylko gdy są zmiany | wszystkie zmiany z taktu w jedną deltę | O(zmienione w takcie) |
| `library.resync_hint` (`library_resync_hint`) | S→K | wszyscy albo połączenie | 256 B | zamiast delty > 64 KiB; przy przepełnieniu kolejki | zastępuje oczekujące delty | O(1) |
| `game.changed` (`game_changed`) | S→K | wszyscy | 512 B | ≤ 1 na grę na takt | per `id`, suma `fields` | O(1) na grę |
| `media.changed` (`media_changed`) | S→K | wszyscy | 256 B | ≤ 1 na (`game_id`, `kind`) na takt | per (`game_id`, `kind`), ostatni wygrywa | O(1) |
| `job.progress` (`job_progress`) | S→panel | tylko kanał panelu lokalnego | 512 B | ≤ 1 Hz na zadanie; zmiana `state` natychmiast | per `job_id`, ostatni wygrywa; ramka ze stanem końcowym nigdy nie jest odrzucana | O(1) |
| `gog.auth_required` (`gog_auth_required`) | S→panel | tylko kanał panelu lokalnego | 512 B | raz na przejście stanu + raz po połączeniu panelu, jeśli stan trwa | – | O(1) |
| `device.enroll_requested` (`device_enroll_requested`) | S→K i S→panel | połączenia kont `admin` w strefie prywatnej + panel | 512 B | raz na nowe zgłoszenie | – | O(połączenia admin) |
| `device.revoked` (`device_revoked`) | S→K | urządzenie | 128 B | raz, potem zamknięcie 4004 | – | O(połączenia urządzenia) |
| `ping` (`ping`) | S→K (także K→S) | połączenie | 64 B | co 30 s | – | O(1) |
| `pong` (`pong`) | K→S (także S→K) | – | 64 B | odpowiedź na `ping` w ≤ 10 s | – | O(1) |

### 4.1 `auth` (klient → serwer)
```json
{"type":"auth","seq":1,"data":{"access_token":"esa_…43 znaki…"}}
```
`data`: `{access_token: string ^esa_[A-Za-z0-9_-]{43}$}`. Serwer nie loguje ramki.

### 4.2 `hello`
```json
{"type":"hello","seq":1,"data":{"server_id":"<32 hex>","server_rev":18234,"api":1,"heartbeat_s":30,
 "device_id":7,"user":{"id":3,"role":"user"},"zone":"private","token_expires_at":1764072000000}}
```
| Pole | Typ |
|---|---|
| `server_id` | `^[0-9a-f]{32}$` |
| `server_rev` | int ≥ 0, największy `rev` w `change_log` |
| `api` | `1` |
| `heartbeat_s` | `30` |
| `device_id` | Id64 |
| `user` | `{id, role: UserRole}` (brak praw per konto, ADR 0018) |
| `zone` | `NetworkZone` połączenia (ADR 0007) |
| `token_expires_at` | UnixMs |

**Resynchronizacja po `hello`** (także po ponownym połączeniu):
1. `server_id` ≠ zapamiętany → klient czyści lokalną bibliotekę i robi migawkę `GET /library`.
2. `server_rev` < lokalny `library_rev` → to samo (baza serwera cofnięta).
3. `server_rev` > lokalny `library_rev` → `GET /library?since=<library_rev>` do `next_cursor = null`; przy `reset = true` migawka.
4. Równe → nic.
5. Delty, które przychodzą w trakcie kroku 3, klient buforuje (≤ 256 ramek, więcej → odrzuca i po zakończeniu kroku 3 ponawia `since`). Po kroku 3 stosuje te, dla których `from_rev` ≥ jego `library_rev`, zgodnie z §4.3.

### 4.3 `library.delta`
```json
{"type":"library.delta","seq":9,"data":{"from_rev":18234,"rev":18240,
 "upserts":[{"id":"gog:1207666943","source":"gog","system_id":null,"title":"…","sort_title":"…","year":2015,
             "cover_sha256":"…","flags":["has_dlc"],"rev":18239}],
 "deletes":["gog:1207658787"]}}
```
| Pole | Typ | Reguła |
|---|---|---|
| `from_rev` | int | `rev` poprzedniej delty rozesłanej przez hub (C-5) |
| `rev` | int | największy `rev` w delcie, > `from_rev` |
| `upserts` | `LibraryItem[]` (openapi) | bieżący stan gry; ≤ 500 pozycji |
| `deletes` | GameKey[] (klucz gry, 5c-29) | ≤ 2000 |

**Stosowanie u klienta.**
- `from_rev == library_rev`: stosuje deltę w jednej transakcji i ustawia `library_rev = rev`.
- `rev ≤ library_rev`: ignoruje.
- `from_rev > library_rev` (luka): nie stosuje delty, woła `GET /library?since=<library_rev>`.
- `from_rev < library_rev < rev` (częściowe nakładanie): stosuje całą deltę, bo zastosowanie jest idempotentne, i ustawia `library_rev = rev`.

**Serwer.**
- Co 250 ms hub czyta `change_log` od ostatnio rozesłanego `rev` (zapytanie po `IDX(rev)`, limit 2001 wierszy) i buduje jedną deltę dla wszystkich.
- Delta po serializacji > 64 KiB albo > 2000 wierszy → zamiast niej `library.resync_hint{reason: delta_too_large}`.
- Operacje masowe (import, skan ROM-ów, `dat_load`) mogą zgłosić `bulk_change` wprost, bez budowania delty.

### 4.4 `library.resync_hint`
```json
{"type":"library.resync_hint","seq":10,"data":{"rev":20511,"reason":"delta_too_large"}}
```
`data`: `{rev: int, reason: ResyncReason}`.
- Klient woła `GET /library?since=<library_rev>`.
- Przy `reason = queue_overflow` klient dodatkowo oznacza wszystkie szczegóły gier w cache jako nieaktualne. Przy następnym otwarciu odświeży je przez `If-None-Match`, co jest tanie: 304.
- Klient rozkłada odpytania z jitterem 0–2 s, żeby nie zalać serwera jednocześnie.

### 4.5 `game.changed`
```json
{"type":"game.changed","seq":11,"data":{"id":"gog:1207666943","fields":["description","dlcs"]}}
```
`data`: `{id: GameKey, fields: GameChangedField[] (unikalne, ≤ 6)}`.

Klient unieważnia cache `GET /games/{id}` (rewalidacja ETag przy następnym wyświetleniu; otwarty widok szczegółów odświeża się od razu).

Znaczenie pól:
- `packages`: zmiana **listy** pakietów gry, np. pojawienie się `gogx:`;
- `dlcs`: zmiana posiadanych DLC;
- `runtime`: zmiana domyślnego emulatora systemu albo dostępności wydania.

Zmiana wersji pakietu (`index_sha256`) **nie** wywołuje `game.changed` (ADR 0002, C-23). Pola widoczne w bibliotece (tytuł, okładka, flagi) przychodzą w `library.delta`.

### 4.6 `media.changed`
```json
{"type":"media.changed","seq":12,"data":{"game_id":501,"kind":"background","sha256":"…"}}
```
`data`: `{game_id: GameKey, kind: MediaKind, sha256: Sha256 | null}` (`null` = brak wybranej grafiki).
- Klient podmienia adres obrazu; stare pliki w cache wygasają według LRU.
- Zmiana okładki dodatkowo zmienia `cover_sha256` w `library.delta`.

### 4.7 `job.progress` (panel lokalny)
```json
{"type":"job.progress","seq":13,"data":{"job_id":88,"kind":"gog_ingest","state":"running","done":1048576,"total":73400320,"phase":"chunks","target":"gog:1207664663","next_run_at":1764068400000}}
```
`data`: `{job_id: Id64, kind: ServerJobKind, state: ServerJobState, done: int, total: int, phase: string ^[a-z0-9_ .]{1,32}$ | null, target: string ≤ 128 | null, next_run_at: UnixMs}`. `next_run_at` = kiedy ruszy zadanie `queued` albo `retry_wait`; zmiana terminu wychodzi od razu. Pole `state` jest dodane (C-5). `phase` = faza zadania wieloetapowego (2026-12-10); zmiana fazy, jak zmiana `state`, wychodzi od razu.

**Zasada (wymaganie użytkownika 2026-12-10):** każde zadanie zgłasza postęp `done`/`total` w jednostce z tabeli niżej (`total` = 0 tylko, gdy nieznany) i fazę, gdy ma kilka etapów; panel pokazuje opis, postęp i szacowany czas do końca bez ręcznego odświeżania. Plan każdego nowego zadania zawiera ten punkt i test.

| `kind` | fazy (`phase`) |
|---|---|
| `gog_verify` | `scan` (katalogi z 256), `content` (chunki) |
| `gog_ingest` | `start` (manifesty depotów), `v1` (pliki), `chunks` (bajty: skompresowane chunki z manifestu, zapis co ok. 1 s), `finish`, `extras` (bajty: rozmiary plików z API GOG), `media` (opisy i grafiki gry) |
| `gc` | `freeze`, `delete` (chunki) |
| `gog_library_refresh` | `owned`, `meta` (produkty z metadanymi / posiadane), `media` (gry przejrzane pod kątem grafik / posiadane gry; 5c-27) |
| `rom_index` | `scan` (foldery z grami), `checksums` (bajty: sumy plików nowych i zmienionych, cel `checksums`) |
| `gog_check` | brak (jeden krok, cel = produkt) |
| `client_release_check` | `check` (szukanie nowej wersji), `serwer X.Y.Z`, `klient X.Y.Z` (bajty: pobierana paczka) |

| `kind` | jednostka `done`/`total` |
|---|---|
| `rom_index`, `client_release_check` | bajty |
| `emu_ingest` | pozycje (emulatory, rdzenie i na końcu BIOS-y) |
| `gog_ingest`, `gog_verify`, `gc` | według fazy (tabela wyżej) |
| `gog_library_refresh`, `gog_check` | produkty |
| `dat_load` | wpisy |
| `emu_check` | emulatory |
| `media_fetch`, `description_resolve`, `launchbox_sync` | gry |

Częstotliwość: ≤ 1 Hz na zadanie. Przy ponad 32 aktywnych zadaniach hub wysyła w takcie postęp najwyżej 32 zadań z najstarszą wysyłką (karuzela).

### 4.8 `gog.auth_required` (panel lokalny)
```json
{"type":"gog.auth_required","seq":14,"data":{"since":1764068400000,"detail":"refresh token rejected"}}
```
`data`: `{since: UnixMs, detail: string ≤ 256 | null}`.
- Wysyłane przy przejściu `gog_account.state` → `auth_required` (ARCHITECTURE §6.4 pkt 5).
- Gdy stan trwa, wysyłane także po każdym nowym połączeniu panelu.
- Szczegół nie zawiera tokenów ani odpowiedzi GOG w surowej postaci.

### 4.9 `device.revoked` (urządzenie)
```json
{"type":"device.revoked","seq":15,"data":{"device_id":7}}
```
- Serwer wysyła ramkę i zamyka połączenie kodem 4004.
- Klient usuwa `<root>/data/device.bin` (ADR 0014), nie łączy się ponownie i pokazuje ekran ponownej rejestracji.
- Wyłączenie lub usunięcie konta nie wysyła tej ramki. Tokeny tracą ważność, a połączenia zamyka kod 4001.

### 4.10 `device.enroll_requested` (admin, panel)
```json
{"type":"device.enroll_requested","seq":17,"data":{"request_id":12,"login":"ania","device_name":"Laptop","expires_at":1764069000000}}
```
`data`: `{request_id: Id64, login: Login, device_name: DeviceName, expires_at: UnixMs}`.
- Klient konta `admin` pokazuje okno zatwierdzenia; decyzja przez `POST /devices/pending/{request_id}/decision`.
- Nie jest wysyłane do połączeń w strefie publicznej.

### 4.11 `ping` / `pong`
```json
{"type":"ping","seq":16,"data":{"t":1764068400000}}
{"type":"pong","seq":5,"data":{"t":1764068400000}}
```
- Serwer wysyła `ping` co 30 s; klient odpowiada `pong` z tym samym `t` w ≤ 10 s.
- Brak `pong` na 2 kolejne `ping` → zamknięcie 4008.
- Klient może wysłać własny `ping` (≤ 1 na 10 s); serwer odpowiada `pong`.
- Ramki kontrolne WebSocket (opcode ping/pong) też są obsługiwane, ale nie zastępują pingu aplikacyjnego.
- Klient bez żadnej ramki od serwera przez 75 s uznaje połączenie za martwe i łączy się ponownie.

## 5. Backpressure
**Kolejka na połączenie:** ≤ 64 ramki i ≤ 512 KiB (co pierwsze). Wysyłka na strandzie połączenia, jedna ramka w zapisie naraz.

**Łączenie przy dodawaniu do kolejki.** Zanim ramka trafi do kolejki, hub zastępuje oczekującą ramkę o tym samym kluczu:
- `job.progress`: `job_id`, z wyjątkiem stanu końcowego;
- `game.changed`: `id`, `fields` sumowane;
- `media.changed`: (`game_id`, `kind`).

**Przepełnienie, krok 1.**
- Hub usuwa z kolejki wszystkie `library.delta`, `game.changed` i `media.changed`.
- Wstawia jedną ramkę `library.resync_hint{rev: bieżący, reason: queue_overflow}`.
- Dopóki ta ramka nie zostanie wysłana, kolejne delty dla połączenia są odrzucane; podpowiedź ma zawsze bieżący `rev`.

**Przepełnienie, krok 2.**
- Kolejka nadal pełna (np. same `job.progress`) albo zapis do gniazda stoi > 30 s → zamknięcie 4009 (`slow_consumer`).
- Klient łączy się ponownie i resynchronizuje według §4.2.

**Od klienta:** ≤ 10 ramek/s (poza `auth`). Przekroczenie → 1008.

## 6. Kody zamknięcia

| Kod | Nazwa (`es_api`) | Kiedy | Klient |
|---|---|---|---|
| 1000 | `normal` | zamknięcie przez klienta | – |
| 1001 | `going_away` | zatrzymanie serwera | ponowne połączenie z backoffem |
| 1002 | `protocol_error` | luka w `seq`, zły JSON | ponowne połączenie |
| 1003 | `unsupported_data` | ramka binarna | błąd implementacji, log |
| 1008 | `policy_violation` | ramka przed `auth`, nieznany typ od klienta, za dużo ramek, `auth` innego urządzenia | ponowne połączenie po ≥ 30 s |
| 1009 | `message_too_big` | ramka > limitu | błąd implementacji |
| 1011 | `internal_error` | błąd serwera | ponowne połączenie z backoffem |
| 1013 | `try_again_later` | limit połączeń | ponowne połączenie po ≥ 30 s |
| 4000 | `auth_timeout` | brak `auth` w 5 s | ponowne połączenie |
| 4001 | `unauthorized` | zły lub wygasły token, wylogowanie, konto wyłączone | `POST /auth/token`, potem ponowne połączenie; 401 z `/auth/token` → ekran logowania |
| 4004 | `device_revoked` | po `device.revoked` | bez ponownego połączenia |
| 4008 | `heartbeat_timeout` | brak `pong` | ponowne połączenie |
| 4009 | `slow_consumer` | §5 krok 2 | ponowne połączenie i resynchronizacja |

**Backoff ponownego łączenia:** 1 s → 60 s, wykładniczo, z jitterem ±20%; reset po 60 s stabilnego połączenia.

## 7. Testy kontraktu (dla `es_tests_api`)
1. Token w query, nagłówek `Origin`, brak `auth` w 5 s, ramka przed `auth` → odpowiednio 400, 403, 4000, 1008.
2. Luka `from_rev` → klient woła `since`. Delta > 64 KiB → `resync_hint`. Zastosowanie tej samej delty dwa razy daje ten sam stan.
3. Wolny klient (czytanie wstrzymane) → `queue_overflow`, potem 4009. Pozostałe połączenia nie czekają (hub nie blokuje się na jednym gnieździe).
4. Nowa wersja `current` pakietu nie wysyła żadnej ramki.
5. Odnowienie tokenu przez `auth` → nowy `hello`, połączenie trwa; bez odnowienia → 4001 po wygaśnięciu + 60 s.
6. `job.progress`: ≤ 1 Hz na zadanie, stan końcowy zawsze dostarczony.
7. Fuzzing parsera ramek klienta i serwera (losowy JSON, głębokość, rozmiar).

## 8. Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): `hello` bez praw, z `zone`; `job.progress` i `gog.auth_required` tylko w kanale panelu lokalnego (ADR 0019); nowe `device.enroll_requested`; `device_token` w pliku DPAPI zamiast systemowego magazynu poświadczeń (ADR 0014); pin SPKI.
