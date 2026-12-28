# ADR 0017: aktualizacje emulatorów a zgodność stanów zapisu

**Status:** przyjęta (O-2 i decyzja części 3, pkt 1–2, 2026-11-25). Reguły per rodzina: **do potwierdzenia na prawdziwych wydaniach w Etapie 6b.**

## Kontekst
Nowe wydanie emulatora, także rolling (DuckStation, RPCS3, Vita3K), ma trafiać do klientów **od razu**, jeśli nie psuje stanów zapisu (savestate). Zmiana formatu stanów albo niepewność → wstrzymanie i decyzja administratora. MAME ręcznie; rdzenie RetroArcha, także FBNeo, wchodzą same (decyzja użytkownika 2026-12-28). Bez opóźnienia 72 h. Zapisy w grze (karty pamięci, SRAM) mają formaty stabilne i nie są przedmiotem reguły.

## Decyzja
- **Reguła per rodzina w `server/data/emulators.json`** (pole `savestate`, rodzaj `SavestateRuleKind`):
  - `none`: emulator nie ma stanów zapisu albo nie są obsługiwane przez EmuStart → zawsze zgodne;
  - `source_constant`: wersja formatu odczytana ze źródeł wydania. Pola: `path` (plik w repozytorium), `regex` (RE2, grupa z wartością), `compare` (`equal`, `min_version`, `major_minor`), opcjonalnie `min_regex`. Serwer pobiera plik z `raw.githubusercontent.com/<repo>/<commit>/<path>`, gdzie `commit` to commit tagu wydania (dla rolling: commit z API GitHuba, nie ruchoma nazwa tagu);
  - `core_info_version`: rdzenie libretro; wartość = `display_version` z pliku `.info` rdzenia w paczce; binarium rdzenia o tym samym SHA-256 nie tworzy nowej wersji; zmiana `display_version` = niepewność;
  - `manual`: każda zmiana wymaga decyzji.
- **Przykłady (do weryfikacji w Etapie 6b):**

  | Rodzina | Reguła | Źródło wartości | Zgodność |
  |---|---|---|---|
  | `pcsx2` | `source_constant` | `g_SaveVersion` w `pcsx2/SaveState.h` (ta sama wartość jest w pliku `PCSX2 Savestate Version.id` w stanie `.p2s`) | `major_minor`: równe górne 16 bitów i nowa ≥ stara |
  | `duckstation` | `source_constant` | `SAVE_STATE_VERSION` i `SAVE_STATE_MIN_VERSION` w nagłówku wersji stanów (wersja jest też w nagłówku pliku stanu) | `min_version`: nowe `MIN` ≤ stare `VERSION` |
  | `dolphin` | `source_constant` | `STATE_VERSION` w `Source/Core/Core/State.cpp` | `equal` |
  | `retroarch` (frontend) | `none` | stany definiuje rdzeń | – |
  | rdzenie libretro | `core_info_version` | `display_version` z `.info` | równe = zgodne |
  | `vita3k` | `none` | brak stanów zapisu | – |
  | `rpcs3` | `manual` do czasu potwierdzenia stałej wersji stanów | – | – |
  | `mame` | `manual` (wymuszone) | – | – |
  | pozostałe | `manual`, dopóki reguła nie zostanie potwierdzona na dwóch kolejnych wydaniach | – | – |

- **Algorytm (`emu_check`, po weryfikacji źródła z ADR 0004):**
  0. (dopisek 2026-12-22, decyzja użytkownika) pierwsza pobrana wersja emulatora (brak wcześniejszej w kanale) jest zatwierdzana automatycznie — nie ma jeszcze zapisów, które mogłaby zepsuć; kolejne według punktów 1 i dalszych.
  1. polityka `manual` albo rodzina MAME → `pending_approval`, `hold_reason = manual_policy`;
  2. skok wersji ponad próg (T-25) → `pending_approval`, `version_jump`;
  3. reguła daje wartość dla starego i nowego wydania i `compare` = zgodne → `approved` → commit do `current` od razu (bez opóźnienia);
  4. `compare` = niezgodne → `pending_approval`, `savestate_incompatible`;
  5. brak pliku, brak dopasowania regex, błąd sieci, wartość spoza wzorca, nowa rodzina bez historii → `pending_approval`, `savestate_unknown`.
  Wartość zapisywana w `emulator_releases.savestate_version`; panel lokalny pokazuje starą i nową wartość, powód i diff plików wydania.
- **Klienci** dostają nowe wydanie przy najbliższym sprawdzeniu aktualizacji i stosują je automatycznie (emulatory są instalowane automatycznie, ADR 0018), z zachowaniem plików `keep`.
- **Zatwierdzenie wydania `savestate_incompatible`** w panelu ostrzega, że stare stany zapisu przestaną działać. Klient przed podmianą emulatora z takiego wydania nie usuwa stanów; zostają w `<root>/saves/`.
- **`revoke now`** (T-86) cofa złe wydanie natychmiast do poprzedniego. Emulator samodzielny trzyma jedną poprzednią wersję do następnej aktualizacji (decyzja użytkownika 2026-12-28); bez poprzedniej wersji cofnięcia nie ma.
- Bez opóźnienia 72 h (rekomendacja T-24 odrzucona decyzją O-2).

## Konsekwencje
- Reguła opiera się na stałej w źródłach, nie na uruchomieniu emulatora. Błąd w regule może przepuścić niezgodne wydanie; dlatego nowe reguły startują jako `manual` i są włączane po potwierdzeniu.
- Wydania rolling generują dużo wersji; zbędne wersje usuwa GC po `retiring`.
- Uruchomienie testowe (wczytanie stanu starego wydania w nowym) jest możliwe później jako wzmocnienie, poza 1.0.

## Historia zmian
- 2026-11-25: pierwsza wersja.
