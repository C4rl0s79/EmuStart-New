# ADR 0013: kontrakty, enumy i praca równoległych agentów

**Status:** przyjęta (zasady z Etapu 0, potwierdzone w zleceniu Etapu 1). Zrewidowana 2026-11-25.

## Decyzja
- **Właściciele kontraktów:**
  - `es_api`, `docs/api/openapi.yaml`, `docs/api/admin-local.yaml` (panel lokalny, ADR 0019), `docs/api/events.md`, `docs/spec/*`: solution-architect;
  - kod `es_manifest`: backend-implementer;
  - schematy DB: backend-implementer serwera i backend-implementer klienta, każdy z jedną kolejką migracji.
- **Zmiana kontraktu:** osobny PR „contract”, scalony przed PR-ami zależnymi.
- **Enumy z granicy:** każdy enum z `docs/spec/enums.md` jest zdefiniowany raz, w jednym pliku `es_api`, z listy X-macro. Z tej samej listy powstają tablica nazw, `to_string`, `parse`, `CHECK` w migracjach i `static_assert` rozmiaru tablicy. Test sprawdza, że `parse(to_string(v)) == v` dla każdej wartości, a test kontraktu, że wartości w `openapi.yaml` są identyczne z X-macro.
- **Jeden kontrakt schematów:** `admin-local.yaml` nie definiuje własnych schematów; odwołuje się do `openapi.yaml#/components/...`.
- **Agenci równolegli:** każdy we własnym `git worktree` i katalogu `build/<agent>`, nigdy wspólny build. Wnioski code-explorera trafiają do dokumentów jako koncepcje z odnośnikiem, nie jako kod do skopiowania.

## Konsekwencje
Dodanie wartości enumu to PR kontraktu i rebase zależnych gałęzi. Po zamrożeniu (koniec Etapu 3) wartości nie są usuwane ani przenumerowywane w obrębie `/api/v1`. Usunięcia w rewizji 2026-11-25 nastąpiły przed zamrożeniem.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): kontrakt panelu lokalnego `admin-local.yaml`; test zgodności enumów z `openapi.yaml`; reguła nieusuwania wartości obowiązuje od zamrożenia.
