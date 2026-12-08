# ADR 0012: opisy GOG z kluczami `product_description_N`

**Status:** przyjęta. Format potwierdzony na prawdziwych danych GOG 2026-12-08 (954 gry, Etap 5a-9). Zrewidowana 2026-11-25 (struktura bloków, T-63).

## Kontekst
Spec §7 wymaga rozwiązywania odwołań. Żaden stary kod tego nie obsługuje (grep bez trafień w GogGui i EmustartNXT). Nie wiadomo, czy `NNNN` to id produktu, czy id treści. Przegląd bezpieczeństwa (T-63) wykazał, że zsanityzowany HTML w QML `Text` jest ryzykowny, bo domyślne `AutoText` interpretuje HTML.

## Decyzja
- **Źródło:** `api.gog.com/products/{pid}?expand=description&locale=…` (`en-US` → `lang` `en`, `pl-PL` → `pl`), pole `description.full`. `lead` powtarza początek `full`, `whats_cool_about_it` zawiera same klucze; oba pomijane.
- **Wykrywanie:** klucze-zaślepki `product_description_N` i `product_feature_N` (N: 6–12 cyfr) w dowolnym miejscu HTML (akapit, `<li>`). Ciąg spoza tego formatu (inna liczba cyfr) jest usuwany bez żądania HTTP (R5-11).
- **Rozwiązanie:**
  1. klucz z **własnym** id produktu = brak tekstu w GOG: usuwany;
  2. `product_feature_N` z obcym id: usuwany (gra ma własny opis; decyzja użytkownika 2026-12-08);
  3. `product_description_N` z obcym id (reedycja, GOTY → inny produkt): zastępowany opisem `full` produktu N w tym samym języku, rozwiązanym tą samą regułą;
  4. po rozwiązaniu brak tekstu → stan `unresolved`: opis GOG nie jest pokazywany, wybór przechodzi do następnego źródła (ręczny > GOG > Steam > IGDB).
- **Ograniczenia:** głębokość ≤ 3 (dalej `unresolved`), wykrywanie cykli (`cycle`), 404 → `unresolved`; `resolved_from` = rozwiązane id produktów. Nierozwiązane odwołanie przy istniejącym tekście nie ukrywa opisu (stan `none`/`resolved`). Błąd sieci (opis własny albo produktu N) przerywa odświeżenie i zostawia poprzedni zapis, więc `fetch_failed` nie jest zapisywany. Ponowne pobranie w `gog_check`, gdy `checked_at` starszy niż 7 dni (albo brak opisu GOG); pierwsze zaraz po publikacji `gog:<pid>`.
- **Sanityzacja na serwerze:** tokenizer HTML (nie wyrażenia regularne); zachowuje tylko akapity, nagłówki, elementy list, pogrubienie i kursywę; wszystko inne (linki, obrazy, atrybuty, style, skrypty) usuwa, a encje dekoduje do tekstu.
- **Wynik jako struktura, nie HTML:** `descriptions.blocks_json` = lista bloków `{type: paragraph|heading|list_item, spans: [{t, b, i}]}` (`DescriptionBlockType`). API (`GameDescription.blocks`) zwraca wyłącznie ten wynik. `text_raw` i `text_resolved` zostają w bazie do diagnostyki i nigdy nie trafiają do klienta.
- **Klient:** renderuje każdy span jako `Text.PlainText`. **Każdy** `Text`, `Label` i `ToolTip` z danymi z serwera (tytuły, nazwy ROM-ów, komunikaty błędów) ma jawnie `textFormat: Text.PlainText`; test statyczny na plikach QML (R7-04).
- **Ręczny opis** wpisuje administrator w panelu lokalnym jako tekst z prostym formatowaniem; przechodzi przez ten sam sanityzator.

## Konsekwencje
- Wynik próby (5a-9, 954 posiadane gry, en-US): 413 bez kluczy, 430 z kluczami obok tekstu, 67 z samymi kluczami, 28 pustych, 16 × 404; klucz z obcym id w 88 grach (85 × feature przy własnym opisie, 3 × description), cel ma tekst w 87. `api.gog.com/v2/games/{pid}` nie miał tekstu dla żadnej z 67 gier, a `products?ids=` wskazuje DLC — oba odrzucone jako źródła.
- Opisy tracą linki i obrazy. To świadoma decyzja.
- Test sanityzatora na wektorach OWASP (R3-16).

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): struktura bloków zamiast HTML (`blocks_json`), sanityzator na tokenizerze, wymóg `PlainText` w QML (T-63, THREAT-MODEL §7 pkt 3); ręczny opis w panelu lokalnym.
- 2026-12-08: format potwierdzony próbą na żywo (5a-9): klucze `product_description_N` / `product_feature_N` zamiast „Product Description NNNN”; kolejność bez kroku v2; status: przyjęta.
