# ADR 0004: emulacja w 1.0

**Status:** przyjęta (D2, E1–E12, O-2, O-7, decyzje części 3 i 5 z 2026-11-25). Zrewidowana 2026-11-25.

## Kontekst
Stary system:
- nie weryfikuje źródeł emulatorów i używa nightly rdzeni (`emucatalog.py:337–345`);
- skanuje ROM-y w całości przy każdym starcie;
- przekierowuje zapisy przez junction (`profiles.py:437–458`);
- udostępnia BIOS-y bez sprawdzenia prawa do gier (`remote.py:319–322`).

Użytkownik chce modelu jak w Steamie: cała biblioteka na serwerze, klient pobiera tylko to, czego potrzebuje. Konta mają tylko domownicy (O-8), a ryzyko licencyjne rozsyłania binariów emulatorów do własnych urządzeń jest zaakceptowane (O-7).

## Decyzja
- **Systemy:** `server/data/systems.json`, ok. 73 wpisów po usunięciu duplikatów: `x360`/`xbox360` → `xbox360`; `tg16`/`pcengine` → `pcengine` z aliasem; dwa `amigawhd*` zostają osobno w rodzinie `amiga`. Arcade: MAME (samodzielny) i FBNeo (rdzeń).
- **Biblioteka na serwerze (ADR 0016):** ROM-y leżą w lokalnych katalogach serwera (np. pod `<rom_root>\`, u użytkownika `<udział sieciowy>\ROMS\`), są **indeksowane na miejscu** (zadanie `rom_index`, okresowo, tylko dodawanie) i serwowane jako zakresy plików, bez kopii. Serwer nie zmienia plików ROM-ów. BIOS-y wgrywa administrator w panelu; emulatory pobiera serwer. Klient instaluje pakiety `rom`, `emulator`, `emu_core`, `bios_set`; zależności rozstrzyga `GET /games/{id}/runtime`.
- **Emulatory: kanał `stable`** = oficjalny kanał wydawcy:
  - GitHub `releases/latest` z `digest`; dla wydawców tylko z buildami ciągłymi („rolling”: DuckStation, RPCS3, Vita3K) oficjalny build rolling, wersja = data + commit;
  - RetroArch i rdzenie z `buildbot.libretro.com/stable/<wersja>/windows/x86_64/` (`RetroArch.7z`, `RetroArch_cores.7z`, sprawdzone dla 1.22.2), dzielone na pakiety rdzeni; wersja musi pasować do `^\d+\.\d+\.\d+$`, skok o więcej niż jedną wersję główną → `version_jump` (T-25);
  - SHA-256 każdej wersji przypięty na stałe; ta sama wersja z innym hashem → `rejected` i alarm w panelu oraz `audit_log` (T-26);
  - allowlista hostów per źródło (`api.github.com`, `github.com`, `objects.githubusercontent.com`, `buildbot.libretro.com`, `raw.githubusercontent.com`), kontrola adresu po DNS, ≤ 3 przekierowania (T-28);
  - `7zr.exe` nie jest potrzebny (libarchive na serwerze).
- **Polityka aktualizacji (O-2, decyzja części 3, ADR 0017):**
  - nowe wydanie trafia do klientów **od razu**, jeśli reguła stanów zapisu rodziny potwierdza zgodność; dotyczy także wydań rolling i `tofu_pinned` (buildbot);
  - zmiana formatu stanów albo niepewność → `pending_approval` i decyzja administratora w panelu;
  - wszystkie rdzenie RetroArcha, także FBNeo i eksperymentalne: nowe wersje wchodzą same (decyzja użytkownika 2026-12-28); MAME i pozostałe emulatory samodzielne ze stanami zapisu: za zgodą, z możliwością cofnięcia;
  - **bez opóźnienia 72 h** (rekomendacja T-24 odrzucona decyzją O-2); w zamian `revoke now` (T-86).
- **Nightly później:** `ReleaseChannel` jest częścią id pakietu emulatora (`emu:<id>:<kanał>`) i wyboru przy grze. Dodanie nightly nie zmienia schematu.
- **Dopisek 2026-12-21 (decyzja użytkownika, 6b-8a — zastępuje kanał `stable` dla RetroArcha i rdzeni):** RetroArch i rdzenie z kanału **`nightly`** buildbota (`nightly/windows/x86_64/latest/`, wersja rdzenia = data pliku, jak EmustartNXT `emucatalog.latest`); emulatory samodzielne **tylko wydania release** (`releases/latest`, bez pre-release). Katalog uzupełniony o pozycje EmustartNXT: Eden (strona wydań `git.eden-emu.dev`, paczki `stable.eden-emu.dev`), Citron (mirror GitHub), Azahar, Xenia Canary, shadPS4; Dolphin z tagów GitHuba i paczki `dl.dolphin-emu.org` (strona wydawcy blokuje automaty). Serwer pobiera tylko pozycje potrzebne systemom z korzeni ROM-ów (NXT `emustore.needed`). Allowlista dochodzi o `dl.dolphin-emu.org`, `git.eden-emu.dev`, `stable.eden-emu.dev` i `release-assets.githubusercontent.com` (przekierowanie pobrań z GitHuba, sprawdzone 2026-12-22).
- **Dopisek 2026-12-22 (decyzja użytkownika, 6b-8c):** pierwsza pobrana wersja emulatora (brak wcześniejszej w kanale) jest zatwierdzana automatycznie — nie ma jeszcze zapisów, które mogłaby zepsuć; kolejne według ADR 0017.
- **Katalog rdzeni (27.12.2026).** Przed pierwszą udaną synchronizacją serwer używa `cores.json`. Później plik ustala kolejność preferencji, zasady aktualizacji i potwierdzoną zgodność szczególnych platform, m.in. MSU-1. Pełne zadanie `emu_check` pobiera [zbiorcze metadane](https://buildbot.libretro.com/assets/frontend/info.zip) i [wykaz binariów dla Windows x86_64](https://buildbot.libretro.com/nightly/windows/x86_64/latest/). Punktem wspólnym jest nazwa rdzenia. Dla nowych rdzeni serwer dopasowuje pole `database` do identyfikatora bazy platformy i sprawdza rozszerzenia. Samo rozszerzenie nie wystarcza do przypisania platformy. Przykładowo [informacje bsnes](https://github.com/libretro/libretro-core-info/blob/master/bsnes_libretro.info) wymieniają rozszerzenia GB i GBC obok SNES, ale nie deklarują baz gier obu Game Boyów.
- **Spójność katalogu.** Serwer zapisuje w jednej transakcji metadane, licencję i stan aktywności w `libretro_snapshot`, opis w `cores` i powiązania w `system_defaults`. Błąd pobrania lub odczytu pozostawia ostatni poprawny katalog. Usunięcie rdzenia z oferty zachowuje jego pakiet, zapisy i preferencje kont. Pierwszeństwo ma wybór gry, dalej wybór platformy na koncie, wybór administratora i rekomendacja katalogowa.
- **Pobieranie na żądanie.** Widoczna opcja może oczekiwać na instalację. Wybór takiego rdzenia przez gracza uruchamia zadanie `emu_check` o celu `want:<nazwa>`, a następnie `emu_ingest`. Tylko administrator może zatwierdzić aktualizację ręczną. Przed publikacją serwer sprawdza, czy biblioteka ma nagłówki DLL Windows x86_64. Dotychczasowe klucze `core:<nazwa>` i identyfikatory pakietu pozostają niezmienione. Lista jednej platformy ma najwyżej 32 pozycje.
- **Dostęp (Q3, ADR 0018):** brak osobnych praw. Każde konto domownika pobiera ROM-y, emulatory, rdzenie i BIOS-y. **Emulatory, rdzenie i BIOS-y instalują się u klienta automatycznie**, gry na żądanie. Klient uruchamia tylko `exe` z zainstalowanego pakietu w `<root>/emulators` (E12).
- **Zapisy:** przekierowanie przez konfigurację emulatora (RetroArch `--appendconfig`, DuckStation/PCSX2 tryb przenośny i klucze folderów), bez junction (E8). Układ `<root>/saves/<rodzina>/<rdzeń|_>/<game_id>/<variant_id>/` (ADR 0014, 0021).
- **Pod przyszłe kopiowanie zapisów:** klient trzyma osobno `emu_family`, `core`, `config_dir`, `serial` (`save_locations`).
- **Wymagane ustawienia emulatora (T-74, T-75):** z serwera, tylko klucze z allowlisty w `emulators.json`, każdy z typem i dziedziną wartości (`bool`, `int` w zakresie, `enum`, ścieżka pod określonym korzeniem `<root>`). Zakazane klasy kluczy w danych polityki: skrypty (np. MAME `autoboot_script`), wtyczki, URL-e, polecenia, ścieżki wykonywalne. Wartości z `\n`, `\r`, `"`, `;` odrzucane. Polityka zawsze wyłącza wbudowane aktualizatory emulatorów i rdzeni. Klient nadaje tryb przenośny, żeby emulator nie pisał do `AppData` ani `Dokumentów`.
- **Rozpakowanie archiwów (T-27):** libarchive w osobnym procesie `es-extract` (Job Object, ograniczony token, bez sieci), limity rozmiaru, liczby wpisów, współczynnika kompresji i pamięci słownika; wpisy zapisywane własnym kodem przez `safe_join`; szyfrowane wpisy, hardlinki, dowiązania i urządzenia odrzucane.
- **Metadane retro:** RDB z `libretro-database`, DAT-y No-Intro/Redump (wgrywa administrator w panelu), LaunchBox jako podstawowe grafiki (ADR 0020); IGDB i SteamGridDB tylko na żądanie konta (ADR 0020).

## Konsekwencje
- ROM-y bez kopii; pełny odczyt przy pierwszym indeksowaniu i weryfikacja SHA-256 zakresu przy serwowaniu.
- **Nadpisanie rekomendacji z audytu:** decyzja E4 zastępuje rekomendację `AUDYT-EMULATORY.md` §11, żeby nie przesyłać BIOS-ów przez sieć.
- Natychmiastowe aktualizacje oznaczają, że złośliwe wydanie przejętego wydawcy trafi do klientów bez przeglądu (T-24). Ryzyko przyjęte decyzją O-2; ograniczenie: `revoke now`, przypięte hashe, allowlista hostów, zgodność stanów zapisu.
- Aktualizacja MAME może unieważnić zestawy ROM, stąd za zgodą.
- Przenosimy dane katalogów i testy (`test_emulators.py`, `test_multidisc.py`), nie kod.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): usunięte prawo konta do emulacji (Q3, ADR 0018); automatyczna instalacja emulatorów i BIOS-ów; ROM-y przez import do magazynu (ADR 0016); aktualizacje od razu przy zgodnych stanach zapisu, bez 72 h (O-2, ADR 0017); MAME/FBNeo tylko ręcznie; rolling jako kanał stabilny wydawcy; typowana polityka ustawień i wyłączenie aktualizatorów; izolowany ekstraktor; allowlista hostów.
- 2026-11-25 (rewizja, części 7–8): ROM-y indeksowane i serwowane na miejscu zamiast importu do magazynu.
- 2026-11-25 (rewizja): warianty ROM-ów, pakiet `rom:` per wariant, zapisy per wariant (ADR 0021).
