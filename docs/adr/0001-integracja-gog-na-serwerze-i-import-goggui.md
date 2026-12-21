# ADR 0001: integracja GOG na serwerze i jednorazowe przejęcie archiwum GogGui

**Status:** przyjęta (D1, G1, G2, G3, G4, G5, G6, decyzje części 3 i 5 z 2026-11-25). Zrewidowana 2026-11-25.

## Kontekst
Stary EmuStart tylko czytał archiwum GogGui (`gogarchive.py:3–4`). GogGui to monolit (`app.py` ok. 7390 linii) z problemami bezpieczeństwa:
- `client_secret` i `refresh_token` w adresie GET (`app.py:1354, 1473`);
- XOR zamiast szyfrowania (`app.py:648–649`);
- nieatomowy zapis sekretów (`app.py:764`);
- nazwy extras bez `safe_join` (`app.py:2546–2559`);
- `zlib` bez limitu (`app.py:2721, 2779`).

W GogGui nie ma harmonogramu (AUDYT-GOGGUI §4). Użytkownik zaakceptował ryzyko regulaminowe nieoficjalnego API (G5).

## Decyzja
- **Konto i tokeny:**
  - serwer jest **stale zalogowany jednym kontem GOG** (G4, O-8), jak dziś GogGui. Klienci nie logują się do GOG; widzą udostępnioną bibliotekę;
  - logowanie wyłącznie w **lokalnym panelu serwera** (ADR 0019): start → przeglądarka → wklejenie adresu z `code=` → finish; `state` OAuth losowy, trzymany w pamięci serwera, `finish` bez zgodnego `state` odrzucany (T-46);
  - wymiana i odświeżanie tokenu wyłącznie przez **POST z treścią formularza**, nigdy przez query string;
  - tokeny w `SecretStore`: DPAPI (zakres konta usługi; projekt jest tylko na Windows); zapis atomowy (`tmp` + `fsync` + `rename`); nigdy w logach ani w API.
- **Zakres i harmonogram:**
  - **tylko depoty Windows** (`os/windows`), także dla gier v1 przez konwersję `main.bin` (G1); redist; extras;
  - posiadane gry odświeżane co 24 h; sprawdzanie buildów w interwale `gog.check_interval` (dni, 1–30, domyślnie 7, twarde minimum w kodzie, T-51), rozłożone slotem `SHA-256(pid) mod interval` (G3);
  - tylko najnowsza wersja: stara przechodzi w `retiring` na 24 h, potem GC usuwa zastąpione chunki, manifesty i extras z magazynu GOG (`<gog_root>`).
- **Extras (decyzja części 3, pkt 5):**
  - serwer pobiera **wyłącznie dodatki** (instrukcje, soundtracki, grafiki, tapety, wideo, goodies);
  - `ExtrasClassifier` (reguły w `server/data/extras-rules.json`) wyklucza klasy `game_version` (stare i alternatywne wersje gry: „classic”, „DOS/floppy version”, „original … game”, „part N”, `type = "game add-ons"` > 1 GB; koncepcja `_HEAVY_RE`, `app.py:1922–1926, 2044`), `language_patch` („language pack/patch”, „lokalizacja”), `patch` („patch”, „hotfix”, „update”) i `installer` („installer”, „re-installer”, „offline backup”, pliki `.exe`/`.bin` instalatora gry). Języki i poprawki pochodzą zawsze z najnowszych depotów;
  - nierozpoznany plik o rozszerzeniu wykonywalnym → `installer` (wykluczony); nierozpoznany plik danych → `other` (dołączony);
  - wynik `pending` (wygląda na starą wersję gry: nazwa albo ≥ 25% rozmiaru gry; 5c-12) czeka na decyzję w panelu
    lokalnym (`include_admin` / `exclude_admin`); reszta `include`;
  - nazwa pliku tylko przez `safe_rel` i `safe_join` (T-49); MD5 z XML `checksum` sprawdzany, gdy jest; SHA-256 liczony zawsze.
- **Weryfikacja chunka zawsze:** MD5 skompresowanego → inflate z limitem rozmiaru → MD5 po dekompresji (gdy znane) → SHA-256. Klucz dedupe `(md5c, csize, size)` (T-47).
- **Sieć wychodząca:** allowlista hostów GOG (`auth.gog.com`, `embed.gog.com`, `api.gog.com`, `content-system.gog.com`, `cdn.gog.com` i hosty `secure_link`), tylko HTTPS, kontrola adresu po DNS (bez RFC 1918, loopbacka, link-local), ≤ 3 przekierowania w obrębie allowlisty (T-52).
- **Przejęcie archiwum GogGui na miejscu (część 8, ADR 0016):**
  - archiwum `<rom_root>\gog` (u użytkownika widoczne jako `<udział sieciowy>\GOG\`) jest przenoszone jedną zmianą nazwy do `<server_data>\store\gog` i staje się magazynem GOG serwera, **bez kopiowania** (część 9); jednorazowe zadanie `gog_adopt` z panelu lokalnego;
  - najpierw blokada drugiego piszącego (znacznik `archive.json` serwera, `es-server.lock`), potem pełna weryfikacja każdego chunka i SHA-256 w bazie (G2), wznawialnie; braki dociąga `gog_ingest` na to samo miejsce;
  - układ chunków po MD5 skompresowanego zostaje; po przejęciu serwer jest jedynym piszącym i dalej aktualizuje archiwum (nowe buildy, extras, manifesty, GC zastąpionych danych);
  - po 1.0 target i trasa `/admin/gog/adopt` (panel lokalny) są usuwane. To narzędzie, nie stała kompatybilność.

## Konsekwencje
- Serwer potrzebuje dostępu do internetu i zależy od nieudokumentowanych endpointów. Test kontraktowy z prawdziwym GOG działa ręcznie, nie w CI.
- Przejęcie oznacza jeden pełny odczyt archiwum (rozmiar nieznany, AUDYT-GOGGUI §9), bez zapisu kopii.
- Brak starych buildów: cofnięcie gry do poprzedniej wersji nie jest możliwe.
- Wykluczenie łatek językowych i patchy z extras może pominąć rzadkie nieoficjalne poprawki dostępne tylko w extras. Ręczna korekta w panelu to obejście.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): tylko depoty Windows; extras wyłącznie dodatki (nowe klasy `language_patch`, `patch`, `installer`); logowanie GOG i import tylko w panelu lokalnym (ADR 0019); GOG stale zalogowany jednym kontem; źródło importu tylko do odczytu (ADR 0016); allowlista hostów, `state` OAuth, klucz dedupe z rozmiarami, klucz Linux poza katalogiem danych.
- 2026-11-25 (rewizja, część 8): import GogGui zastąpiony przejęciem archiwum na miejscu (`gog_adopt`), serwer dalej aktualizuje archiwum jako swój magazyn GOG.
- 2026-11-25 (rewizja, część 9): przeniesienie archiwum do `<server_data>\store\gog` przy przejęciu.
- 2026-11-27: decyzja użytkownika „tylko Windows” — usunięty wariant `SecretStore` dla Linuksa.
- 2026-12-07: `client_id` i `client_secret` aplikacji GOG Galaxy są stałymi w kodzie serwera (decyzja użytkownika, Etap 5a-2): to publiczny identyfikator programu, ten sam dla wszystkich użytkowników, a osoba, która zaloguje serwer, nie jest z góry znana — loguje się wyłącznie w przeglądarce na stronie GOG. Jedno konto GOG na serwer; inne konto = odłączenie i nowe logowanie. Ochronę `state` (T-46) daje `login_id` trzymany po stronie serwera, bo GOG nie zwraca `state` w adresie końcowym.

> **Zmiana 2026-12-21 (5d-5):** przejmowanie archiwum GogGui usunięte decyzją użytkownika — biblioteka GOG zaczyna od zera, magazyn GOG zakłada serwer przy pierwszym POBIERZ (migracja 0017). Opis przejęcia niżej zostaje jako zapis dawnej decyzji.
