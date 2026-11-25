# ADR 0002: aktualizacje inicjowane przez klienta, diff liczony u klienta

**Status:** przyjęta (D1, G7, 2026-11-25). Zrewidowana 2026-11-25.

## Kontekst
Spec §9 opisuje porównanie manifestów po stronie serwera. Użytkownik zdecydował:
- serwer nie śledzi stanu klientów pod kątem aktualizacji i nie trzyma starych buildów;
- klient sprawdza raz dziennie albo raz na tydzień.

`CLAUDE.md` zabrania duplikowania logiki między serwerem a klientem.

## Decyzja
- **Co trzyma klient:** `index_sha256` każdego pakietu i manifesty jego jednostek (w `<root>/data/manifests/`, ADR 0014).
- **`POST /updates/check`:**
  - przyjmuje listę `{package, index_sha256}` (≤ 1000, duplikat → 422; treść ≤ 256 KiB; 12 żądań/min na urządzenie);
  - zwraca tylko `changed` i `gone` (`gone` = pakiet nie istnieje albo nie ma wersji `current`); pakiety bez zmian są pomijane; odpowiedź ≤ 160 KiB (C-4, C-20);
  - jest bezstanowy, a odpowiedź zależy wyłącznie od żądania i bieżących wersji. Nie ma listy `forbidden`, bo nie ma praw per konto (ADR 0018).
- **Wybór jednostek, scalanie i diff** to funkcje `es_manifest` wołane przez klienta. Serwer nie zna wyboru języków i DLC.
- **Pobieranie:** tylko chunki z bieżącej wersji, adresowane `/packages/{pkg}/v/{index_sha256}/chunks/{sha256}`. Ponowne użycie lokalnych chunków ze starych plików odbywa się po weryfikacji SHA-256.
- **Weryfikacja odpowiedzi (T-41):** SHA-256 odebranego indeksu = `index_sha256` z `/updates/check`; `package.id` w indeksie = żądany; `unit.key` i `manifest` zgodne z indeksem.
- **Usunięte z poprzedniego szkicu:** `POST /updates/diff`, `POST /manifests`, `POST /installs/plan`, zdarzenie `update.available`.
- **409 `changed` zastąpione** przez 410 `version_gone` (okres łaski 24 h; wersja wycofana przez `revoke now` daje 410 od razu).
- **Zdarzenia (C-23):** zmiana `index_sha256` pakietu nie wywołuje żadnego zdarzenia, także `game.changed`. `GameDetails` nie zawiera `index_sha256`.
- **Emulatory, rdzenie i BIOS-y** aktualizują się tym samym mechanizmem; klient stosuje je automatycznie (ADR 0017, 0018).
- **`PUT /devices/me/installs/{pkg}` zostaje** (spec §6), wyłącznie do wglądu w panelu lokalnym.

## Konsekwencje
- Jeden kod diffu i selekcji. Serwer jest prostszy i skaluje się do wielu klientów.
- Spec §9 kroki 3–5 realizuje klient. Odstępstwo od spec jest jawne i zatwierdzone decyzją D1.
- Klient musi przechowywać manifesty, czyli MB na grę z dziesiątkami tysięcy plików.
- Aktualizacja widoczna u klienta z opóźnieniem do 1 interwału (albo po „Sprawdź teraz”).

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): usunięte `forbidden` (brak praw, ADR 0018); budżet odpowiedzi 160 KiB (C-4); semantyka `gone`, duplikaty, limit (C-20); brak zdarzeń przy zmianie wersji (C-23); wymagania weryfikacji T-41.
