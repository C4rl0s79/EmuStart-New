# ADR 0012: opisy GOG z odwołaniami „Product Description NNNN”

**Status:** proponowana. **Format odwołań wymaga potwierdzenia na prawdziwych danych GOG (zadanie Etapu 5).** Zrewidowana 2026-11-25 (struktura bloków, T-63).

## Kontekst
Spec §7 wymaga rozwiązywania odwołań. Żaden stary kod tego nie obsługuje (grep bez trafień w GogGui i EmustartNXT). Nie wiadomo, czy `NNNN` to id produktu, czy id treści. Przegląd bezpieczeństwa (T-63) wykazał, że zsanityzowany HTML w QML `Text` jest ryzykowny, bo domyślne `AutoText` interpretuje HTML.

## Decyzja
- **Wykrywanie:** `DescriptionRefResolver` rozpoznaje całe pole albo segment pasujący do `^\s*Product (Description|Feature) (\d{6,12})\s*$` (założenie).
- **Kolejność prób:**
  1. `NNNN` jako id produktu: `api.gog.com/products/{NNNN}?expand=description` → `description.full` albo `features`;
  2. opis z `api.gog.com/v2/games/{pid}`;
  3. stan `unresolved` i przejście do następnego źródła w priorytecie (ręczny > GOG > Steam > IGDB).
- **Ograniczenia:** głębokość ≤ 3, wykrywanie cykli (`cycle`), wynik w cache z `checked_at`; ponowna próba po 7 dniach.
- **Sanityzacja na serwerze:** tokenizer HTML (nie wyrażenia regularne); zachowuje tylko akapity, nagłówki, elementy list, pogrubienie i kursywę; wszystko inne (linki, obrazy, atrybuty, style, skrypty) usuwa, a encje dekoduje do tekstu.
- **Wynik jako struktura, nie HTML:** `descriptions.blocks_json` = lista bloków `{type: paragraph|heading|list_item, spans: [{t, b, i}]}` (`DescriptionBlockType`). API (`GameDescription.blocks`) zwraca wyłącznie ten wynik. `text_raw` i `text_resolved` zostają w bazie do diagnostyki i nigdy nie trafiają do klienta.
- **Klient:** renderuje każdy span jako `Text.PlainText`. **Każdy** `Text`, `Label` i `ToolTip` z danymi z serwera (tytuły, nazwy ROM-ów, komunikaty błędów) ma jawnie `textFormat: Text.PlainText`; test statyczny na plikach QML (R7-04).
- **Ręczny opis** wpisuje administrator w panelu lokalnym jako tekst z prostym formatowaniem; przechodzi przez ten sam sanityzator.

## Konsekwencje
- Etap 5 zawiera zadanie „zbierz 50 prawdziwych przypadków i potwierdź format”. Wynik może zmienić krok 1. ADR zostanie wtedy zaktualizowany.
- Opisy tracą linki i obrazy. To świadoma decyzja.
- Test sanityzatora na wektorach OWASP (R3-16).

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): struktura bloków zamiast HTML (`blocks_json`), sanityzator na tokenizerze, wymóg `PlainText` w QML (T-63, THREAT-MODEL §7 pkt 3); ręczny opis w panelu lokalnym.
