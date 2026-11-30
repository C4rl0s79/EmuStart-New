# Etap 0: podsumowanie i decyzje do akceptacji

Data: 2026-11-25. Stan: **Etap 0 i Etap 1 zaakceptowane przez użytkownika 2026-11-25.** Kodu nie utworzono.

Dokumenty:
- `AUDYT-EMUSTARTNXT.md`: code-explorer, audyt `D:/GIT/EmustartNXT` (co przenieść, co usunąć, kompatybilność wsteczna, przestarzałe, ryzyka).
- `ARCHITEKTURA-I-PLAN.md`: solution-architect, architektura, moduły, API, schematy DB, plan etapów 1–8, przypisanie agentów.

## Najważniejsze ustalenia

1. **Archiwum GOG tworzy GogGui (`D:/GIT/GogGui`), a nie EmuStart.** Stary serwer tylko czyta format `goggui-depot-archive` v1 (`gogarchive.py:3–4`, `emustart/docs/GOG.md:3–8`). Konwersja v1 `main.bin` → v2, weryfikacja ETag i zapis chunków są w GogGui. Audyt obejmował tylko EmustartNXT, więc GogGui **nie było audytowane**.
2. **SHA-256:** stary system weryfikuje chunki i pliki przez MD5, a SHA-256 ma tylko hash buildu. Spec wymaga SHA-256, więc trzeba je policzyć przy indeksowaniu.
3. **W starym kodzie nie ma:** rozwiązywania opisów „Product Description NNNN”, WebSocketu (niezweryfikowane po całym repo), SQLite u klienta, priorytetu źródeł opisu per gra. To nowa praca, nie migracja.
4. **Podwójna implementacja:** `lumen/engine/` to stara kopia `emustart/` (0.62.0 vs 0.66.1), a Lumen w TS powiela część logiki serwera (grafiki, biblioteka, Steam). W nowym projekcie logika jest w jednym miejscu (`libs/` + serwer).
5. **Kompatybilność wsteczna do usunięcia:** 17 pozycji z lokalizacją (`AUDYT…` sekcja 4), m.in. `LEGACY` ścieżki w `config.py`, migracje `paths.py`, `mediastore.py`, `profiles.py`, `tv|…` / `artTv` / `mergeTvArt`, `LEGACY_REPO`, flagi wersji klienta.
6. **Katalogi `CLAUDE-SECURITY-*` w starym repo są puste** (brak wyników skanu). Ryzyka bezpieczeństwa wzięto z kodu i CHANGELOG-u.
7. **Do przeniesienia jako koncepcje (nowym kodem):** `safe_rel` / `safe_join`, `strip_secrets`, przypięcie buildu przez hash i 409 `changed`, `ChunkSet`, przyrostowy cache indeksu, finalizacja GOG z allowlistą i jednym UAC, uruchamianie bez podniesienia, logowanie urządzeń z przypiętym TLS, walidacja motywów, `inputCtx`. Do tego przypadki testowe z `test_security.py` i `test_gog_*.py`.

## Decyzje do podjęcia (rekomendacja koncentruje się na wersji 1.0)

| # | Decyzja | Rekomendacja |
|---|---|---|
| D1 | Skąd serwer bierze buildy GOG? | Czyta archiwum GogGui (adapter → własny manifest EsManifest z SHA-256). Pobieranie z CDN GOG po 1.0. Przed Etapem 5 audyt GogGui przez code-explorera. |
| D2 | Emulatory i ROM-y w 1.0? | Model danych od razu z `platform` / `source_kind = emu`, implementacja po Steam (Etap 6b) albo w 1.1. |
| D3 | Xbox, LaunchBox, TheGamesDB, Wikipedia, RetroAchievements, serie, kolekcje, MIDI, demoscena w 1.0? | Poza 1.0. |
| D4 | Istniejące dane (`library.sqlite`, `config.json`, prefs Lumena, zainstalowane gry)? | Bez migracji. Opcjonalnie narzędzie „przyjmij istniejącą instalację po weryfikacji SHA-256”. |
| D5 | Sieć? | LAN + Tailscale, bez UPnP i portu publicznego. |
| D6 | Logowanie urządzeń? | Hasło argon2id + jednorazowy kod rejestracji, `device_token` w Credential Manager, `access_token` 1 h, własny certyfikat z przypiętym odciskiem. |
| D7 | Panel administratora? | Ekrany administratora w kliencie Qt (rola `admin`), bez panelu WWW. |
| D8 | Qt? | Qt 6.8 LTS z instalatora / `install-qt-action`, reszta z vcpkg (budowa Qt w vcpkg mocno wydłuża CI). |
| D9 | Uprawnienia klienta? | Klient bez podniesienia; mały `es-elevate.exe` z allowlistą kroków dla HKLM i redist. |
| D10 | Prefiks API? | `/api/v1` (jak w spec). |
| D11 | Klucze podpisu wydań? | Nowe klucze, nie przenosić ze starych repozytoriów. |
| D12 | Testy: Catch2 czy GoogleTest? | Catch2 v3 + Qt Quick Test. |
| D13 | Serwer tylko Windows? | Windows główny, kod przenośny, Linux budowany w CI. |
| D14 | Motywy z serwera? | Tak, ale wyłącznie dane (`theme.json` + obrazy, czcionki), nigdy QML ani skrypty. |

### Decyzje użytkownika (2026-11-25)

- **D1, zmiana względem rekomendacji:** serwer **od 1.0 sam loguje się do GOG, pobiera gry i je aktualizuje** (przejmuje rolę GogGui). Jednorazowo **importuje** to, co jest już pobrane. Import to jednorazowa operacja, nie stała kompatybilność.
  - Serwer trzyma zawsze najnowszą wersję i sprawdza aktualizacje w GOG **raz na tydzień** (interwał konfigurowalny).
  - Aktualizacje u klientów inicjuje klient. Przy pierwszej instalacji klient zapisuje u siebie manifesty zainstalowanej wersji. Potem **raz dziennie albo raz na tydzień** (ustawienie) porównuje je z bieżącymi manifestami na serwerze. Tylko przy różnicy ustala, co pobrać, podmienić i usunąć.
  - Serwer nie śledzi stanu klientów, żeby szukać dla nich aktualizacji.
  - Konsekwencja: serwer nie musi trzymać starych buildów. Różnicę liczy się z manifestu klienta i bieżącego manifestu serwera, a pobierane są tylko chunki z bieżącego buildu.
  - Wymaga **audytu GogGui** (zlecony 2026-11-25).
- **D2: tak**, emulatory, ROM-y i BIOS-y są w 1.0. Zlecony szczegółowy audyt części emulatorowej EmustartNXT.
- **D3: na razie poza 1.0** (Xbox, LaunchBox, TheGamesDB, Wikipedia, RetroAchievements, serie, kolekcje, MIDI, demoscena).
- **D4: tak, bez migracji.** Później ewentualnie kopiowanie stanów zapisu RetroArch i kart pamięci PCSX2 i DuckStation. Architektura nie może tego blokować.
- **D8: Qt z instalatora** (lokalnie instalator Qt, w CI `install-qt-action`). Reszta z vcpkg.
- D5–D7, D9–D14: bez odpowiedzi, do potwierdzenia.

### Wnioski z audytów GogGui i emulatorów (2026-11-25)

Pełne raporty: `AUDYT-GOGGUI.md`, `AUDYT-EMULATORY.md`.

- **GogGui to monolit** (`app.py` ok. 7390 linii, logika zmieszana z UI). Czyste i warte przeniesienia jako koncepcja są `depot_archive.py` (format, `diff_manifests`, klucz grupy depotów, `check_chunk_bytes`, GC, `safe_rel`/`safe_join`) i dobre testy (`DiffManifests` 17 testów, crash i wznowienie, plan = prawdziwa aktualizacja).
- **W GogGui nie ma harmonogramu.** Sprawdzanie aktualizacji jest ręczne. Tygodniowe sprawdzanie na serwerze to nowa funkcja.
- **SHA-256 nie ma ani w GogGui, ani w archiwum.** Import musi przeczytać całe archiwum i policzyć SHA-256.
- **Opisy „Product Description NNNN” nie są obsługiwane w żadnym repo.** Mechanizm trzeba zbadać na prawdziwych danych GOG.
- **Problemy GogGui, których nie przenosimy:**
  - `client_secret` i `refresh_token` w adresie URL (GET);
  - XOR zamiast szyfrowania tokenów poza Windows;
  - nieatomowy zapis sekretów;
  - nazwy plików extras bez `safe_join`;
  - `zlib.decompress` bez limitu rozmiaru (bomby zlib);
  - `has_chunk` sprawdza tylko rozmiar, więc import musi robić pełną weryfikację.
- **Emulatory:** stary system nie ma sum ROM-ów ani BIOS-ów i nie weryfikuje źródeł emulatorów (GitHub, buildbot, `7zr.exe` bez sumy). Skan ROM-ów jest pełny przy każdym starcie. Tożsamość gry to nazwa pliku, co zrywa powiązania przy zmianie nazwy. Uruchamianie jest bezpieczne (bez powłoki, argumenty nie przychodzą z sieci).
- **Pod przyszłe kopiowanie zapisów** trzeba w 1.0 trzymać osobno: rodzinę emulatora, rdzeń, katalog konfiguracji, serial gry (PS1/PS2). Formaty i katalogi RetroArch, DuckStation i PCSX2 są opisane w `AUDYT-EMULATORY.md` §7.
- **Model aktualizacji z D1:** różnicę liczy **klient** wspólną biblioteką `es_manifest` (jeden kod diffu, zgodnie z `CLAUDE.md`). Serwer udostępnia bieżący manifest i jego hash. Zastępuje to `POST /updates/diff` po stronie serwera z `ARCHITEKTURA-I-PLAN.md`.

### Nowe pytania (rekomendacja w nawiasie)

GOG:
- **G1:** czy portować konwersję gier v1 (`main.bin`)? (tak; bez niej starsze gry GOG nie będą dostępne)
- **G2:** czy przy imporcie liczyć SHA-256 każdego chunka? (tak: jednorazowo, w tle, z wznawianiem)
- **G3:** jak rozłożyć tygodniowe sprawdzanie? (wszystkie posiadane gry, rozłożone równomiernie na tydzień)
- **G4:** jak logować serwer do GOG i gdzie trzymać tokeny? (jedno konto GOG na serwer, logowanie z ekranu administratora w kliencie, tokeny w DPAPI na Windows, w szyfrowanym magazynie na Linux)
- **G5:** czy akceptujesz ryzyko regulaminowe pobierania przez nieoficjalne API GOG (publiczne dane klienta Galaxy)? (decyzja użytkownika)
- **G6:** instalatory offline i extras (instrukcje, soundtracki)? (tylko depoty v2; extras do decyzji)
- **G7:** czy diff liczy klient przez wspólne `es_manifest`? (tak)

Emulatory:
- **E1:** które systemy? (cała tabela ok. 73 po uporządkowaniu duplikatów)
- **E2:** które emulatory? (RetroArch + samodzielne o stabilnych źródłach; forki o niestabilnych źródłach, czyli Eden, Citron, Azahar, shadPS4, Xenia, później)
- **E3:** gdzie ROM-y? (oba warianty: biblioteka na serwerze z pobieraniem na komputer oraz lokalne foldery)
- **E4:** czy BIOS-y i Kickstarty mogą iść przez sieć? (decyzja użytkownika ze względu na prawo autorskie; technicznie tylko do urządzeń własnego konta)
- **E5:** czy tożsamością gry ma być suma (CRC/SHA-1 z DAT/RDB) z nazwą jako zapasem? (tak, liczona przyrostowo na serwerze)
- **E6:** czy weryfikować emulatory (`digest` z GitHuba, sumy)? (tak, plus przypięty SHA-256 każdej wersji)
- **E7:** czy `CORES` ma być domyślnym wyborem rdzeni? (tak)
- **E8:** przekierowanie katalogów zapisów? (przez konfigurację emulatora, bez junction)
- **E9:** źródła metadanych retro? (RDB RetroArcha, IGDB, SteamGridDB; klucze na serwerze)
- **E10:** czy arcade (MAME/FBNeo) jest w 1.0? (decyzja użytkownika)
- **E11 / E12:** dostęp do BIOS-ów i emulatorów tylko z prawem do gier; klient uruchamia tylko emulatory z `emu_root` zainstalowane przez serwer. (tak)

### Decyzje użytkownika, część 2 (2026-11-25)

- **G5: tak**, ryzyko regulaminowe pobierania przez nieoficjalne API GOG zaakceptowane.
- **G1: tak**, konwersja gier v1 (`main.bin`) wchodzi do 1.0.
- **G6:** serwer pobiera **extras** gier GOG, ale **bez starych wersji gier**, które czasem leżą w extras.
- **E2:** tylko **stabilne** emulatory i aktualizacje tylko do wersji stabilnych. Nightly może dojść później jako osobna wersja emulatora do wyboru przy grze.
- **E3:** **cała biblioteka (także ROM-y) jest na serwerze.** Klient pobiera tylko to, czego potrzebuje (model jak Steam).
- **E4: tak**, BIOS-y i Kickstarty mogą iść przez sieć do urządzeń (z rekomendowanym ograniczeniem do kont z prawem do gier).
- **E10: tak**, arcade (MAME/FBNeo) jest w 1.0.
- **Pozostałe pytania** (D5–D7, D9–D14, G2–G4, G7, E1, E5–E9, E11–E12): **przyjęte domyślnie według rekomendacji.** Wracają do akceptacji w dokumentach Etapu 1.

### Decyzje użytkownika, część 3 (2026-11-25, pytania architekta z Etapu 1)

1. **Emulatory bez wydań stabilnych (rolling, np. DuckStation, RPCS3, Vita3K):** aktualizować można, **o ile aktualizacja nie psuje stanów zapisu (savestate).** Do zaprojektowania: wykrywanie zmiany wersji formatu stanów (np. `PCSX2 Savestate Version.id`) i wstrzymanie takiej aktualizacji do decyzji.
2. **MAME i FBNeo:** aktualizacje **tylko ręcznie.**
3. **Magazyn i biblioteka (sprostowanie użytkownika):**
   - Serwer to **osobna fizyczna maszyna** z **własną biblioteką** w katalogu na swoim dysku. Klient pobiera dla siebie gry do grania.
   - `<udział sieciowy>\GOG\` (gry GOG) i `<udział sieciowy>\ROMS\` (ROM-y) to wyłącznie **źródła jednorazowego importu**. Nie zawsze są dostępne, a ścieżki na serwerze będą inne, więc serwer nie może z nich serwować. Po imporcie wszystko (także ROM-y) jest w magazynie serwera.
   - Import i klient **nigdy nie usuwają źródła.** Usunąć źródło może tylko serwer, i tylko gdy zostało ono zaktualizowane.
4. **Tylko depoty Windows:** tak.
5. **Extras:** wykluczamy **wszystko poza dodatkami**: stare wersje gier, łatki językowe, hotfixy, patche, instalatory i reinstalatory. Języki i poprawki zawsze pochodzą z najnowszych depotów.

### Decyzje użytkownika, część 4 (2026-11-25, pytania z modelu zagrożeń)

- **O-1, klient w pełni przenośny:**
  - instalacja w wybranym katalogu;
  - **wszystko w jednym katalogu:** emulatory, BIOS-y, gry, obrazy i baza danych;
  - **żadnych danych w AppData** ani w innych miejscach.

  Konsekwencja do rewizji: `es-elevate` nie może być chroniony ACL-ami `Program Files`, więc ADR 0010 trzeba przeprojektować.
- **O-2:** nowe wydanie emulatora, które nie psuje stanów zapisu, trafia do klientów **od razu**.
- **O-3: tak**, podpis indeksów kluczem trzymanym poza serwerem. Zakres do wyjaśnienia (patrz niżej).
- **O-4:** motywy **na razie pomijamy**. Zostaje tylko miejsce w kodzie (placeholder).
- **O-6:** pytanie zwrotne użytkownika: „na serwerze czy kliencie?”. Odpowiedź: hasło sprawdza **serwer** i wydaje krótki token uprawnień administratora; klient tylko wyświetla okno. Do potwierdzenia.
- **O-7: tak**, ryzyko licencyjne rozsyłania binariów emulatorów do własnych urządzeń zaakceptowane.
- **O-8:** konta mają **tylko domownicy**, ale system **musi działać poza domem, jak dziś.**
- **O-9: tak**, klient aktualizuje się z serwera EmuStart (serwer pobiera wydanie z GitHuba i sprawdza podpis), bez Authenticode w 1.0.

### Decyzje użytkownika, część 5 (2026-11-25)

- **O-3:** użytkownik zapytał, co się zmieniło, skoro dotąd podpis nie był potrzebny. Odpowiedź: model zaufania się nie zmienił. Stary serwer też sam pobierał emulatory i rozsyłał je klientom. **Przyjęte: w 1.0 bez podpisu indeksów**, tylko zarezerwowane pole `signature` w formacie (wariant b).
- **O-8:** dostęp spoza domu: **Tailscale i publiczny port**, jak dziś.
  - GOG jest **stale zalogowany na serwerze jednym kontem**, tak jak dziś w GogGui.
  - Klienci nie logują się do GOG; mają udostępnioną bibliotekę do pobrania.
  - Domyślnie operacje administratora (sekrety, logowanie GOG) tylko przez LAN i Tailscale, nie przez port publiczny.
- **Q1: tak**, rejestracja urządzenia kodem wymaga też loginu i hasła.
- **Q3, prawa:** **bez osobnych praw** (`can_download`, `can_emulate` znikają).
  - Każdy klient domownika może pobierać.
  - **Emulatory i BIOS-y pobierają się automatycznie**, a gry na żądanie.
  - Zostaje tylko rola `admin`.
- **Q4:** **osobne konto Steam dla każdego konta EmuStart.**
- **Q5 (motywy):** nieaktualne, bo motywy to na razie placeholder (O-4).

### Decyzje użytkownika, część 6 (2026-11-25): administracja

- **Administracja serwera wyłącznie lokalnie** na komputerze z serwerem: panel dostępny tylko dla użytkownika fizycznie zalogowanego na tej maszynie, bez logowania hasłem. Logowanie GOG, sekrety, import, konta, emulatory, BIOS-y i ustawienia są tylko tam. **Nic z programu klienckiego.**
- **Z klienta administrator może jedynie zatwierdzić nowe urządzenie.**
- **Rola admin w kliencie** daje tylko: korzystanie z kluczy API (SteamGridDB, IGDB itd.) zapisanych na serwerze i zatwierdzanie urządzeń.
- **Zwykli użytkownicy**, którzy chcą więcej grafik, podają **własne klucze API** (SGDB itd.). Domyślnie przyjęte: klucze per konto na serwerze, a pobieranie robi serwer.
- **Podstawowe grafiki z LaunchBox**, jak dziś. LaunchBox wraca do 1.0 jako źródło grafik.
- Nieaktualne: O-6 (step-up hasłem) i domyślne „operacje admina przez LAN i Tailscale” z części 5.

### Decyzje użytkownika, część 7 (2026-11-25, pytania po rewizji Etapu 1)

1. **Źródła:**
   - `<udział sieciowy>\ROMS\`: istniejące pliki raczej nie będą ruszane, ale **mogą dochodzić nowe**. Serwer musi okresowo wykrywać nowe pliki (import przyrostowy, tylko dodawanie).
   - `<udział sieciowy>\GOG\`: zawiera depoty z danymi instalacji, extras i manifesty gier, więc **będzie aktualizowany przez serwer.** Relacja z własnym magazynem serwera jest do wyjaśnienia (pytanie poniżej).
2. **Panel `es-admin` bez UAC:** dostępny dla konta Windows, na którym działa serwer.
3. **Dostęp zdalny do panelu:** Pulpit zdalny na komputerze z serwerem jest wyłączony. Używane są zdalny dostęp do sesji konsoli; oba działają w sesji konsoli, więc panel ma działać w sesji konsoli.
4. **Bez limitu na emulatory i BIOS-y:** przy pierwszej instalacji klient pobiera **wszystkie** emulatory i BIOS-y. Sprawdzane jest tylko wolne miejsce.
5. **Klucze API per użytkownik: tak.** Do tego:
   - klient trzyma **wszystkie grafiki lokalnie**, bo przeglądanie tysięcy małych plików przez sieć jest zbyt wolne;
   - serwer pamięta, który plik klient pobrał, i mówi klientowi, co i skąd ma pobrać, zgodnie z ustawieniami użytkownika;
   - **gdy serwer ma problem, Lumen może pobrać grafikę sam** ze źródła.

   Konsekwencja: wyjątek od zasady „klient łączy się tylko z serwerem”, tylko dla grafik. Obrazy z internetu dekodowane są w izolowanym procesie `es-imgdec`.
6. **Wpisy rejestru gier GOG (HKCU i HKLM) są niezbędne** (szczególnie gry DOS). Zaakceptowane jako wyjątek od przenośności.

### Decyzje użytkownika, część 8 (2026-11-25): magazyn = katalogi na dysku serwera

- `<udział sieciowy>\GOG\` na tym komputerze to zmapowany katalog z komputera serwera. **Na serwerze to `<rom_root>\gog`, czyli ten sam katalog.** Analogicznie ROM-y (`<udział sieciowy>\ROMS\` = katalog ROM-ów pod `<rom_root>\` na serwerze; dokładną ścieżkę ustawia się w panelu).
- Wniosek:
  - **biblioteka serwera to jego lokalne katalogi** (ścieżki konfigurowane w panelu);
  - **GOG:** serwer **przejmuje istniejące archiwum GogGui na miejscu** jako swój magazyn GOG i dalej je aktualizuje (nowe buildy, extras, manifesty, usuwanie zastąpionych danych). Bez kopiowania danych. Po przejęciu jedynym piszącym jest serwer;
  - **ROM-y:** serwer indeksuje je na miejscu, nie modyfikuje istniejących plików i wykrywa nowe;
  - „jednorazowy import” oznacza jednorazowe **przejęcie i zindeksowanie** (SHA-256, tożsamości), a nie kopię.
- Część 3 („źródła importu, po imporcie wszystko w magazynie serwera”) jest w tym zakresie nieaktualna.

### Decyzje użytkownika, część 9 (2026-11-25)

1. **Magazyn GOG przenoszony do katalogu serwera `<server_data>`,** poza udostępnionym `<rom_root>`.
   - Oba katalogi leżą na tym samym woluminie (macierz dyskowa, striping), więc przeniesienie to **jedna zmiana nazwy katalogu** (`MoveFileEx` w obrębie woluminu). Danych się nie kopiuje, czas jest stały niezależnie od liczby plików.
   - Serwer przenosi katalog tylko w obrębie jednego woluminu. Między woluminami odmawia, zamiast kopiować.
   - ROM-y zostają w `<rom_root>` (udział) i serwer czyta je na miejscu.
2. **Usługa serwera na koncie użytkownika,** jak dziś.
3. **Okładki muszą mieć wysoką rozdzielczość,** bo używa ich też Deck. Przyjęte domyślnie:
   - okładki i logo w oryginalnej rozdzielczości (z limitem, np. 2000 px po dłuższym boku);
   - tła 1920 px (4K opcjonalnie);
   - klient generuje lokalnie małe miniatury do siatek i list (np. 360×540).

### Decyzje użytkownika, część 10 (2026-11-25, warianty ROM-ów)

1. **Pakiet per wariant** (`rom:<variant_id>`): tak.
2. **Ta sama zawartość w dwóch systemach** (np. MAME i FBNeo): **dwie osobne gry** dzielące zawartość.
3. **Kolejność regionów** Europe, World, USA, Japan; tłumaczenia fanowskie domyślne tylko po włączeniu `prefer_translation`: tak.

### Decyzje użytkownika, część 11 (2026-11-27)

- **D13: tylko Windows.** Serwer, `es-admin` i klient działają wyłącznie na Windows. Zastępuje domyślną rekomendację
  „Windows główny, kod przenośny, Linux budowany w CI”. CI buduje tylko na Windows (MSVC Release, ASan MSVC,
  clang-tidy, klient z Qt); sprawdzanie formatowania i gitleaks zostają na runnerach Ubuntu jako narzędzia CI.
- Ochrona gałęzi `main` niedostępna (prywatne repozytorium w darmowym planie GitHub); „merge tylko po zielonym CI”
  pilnowane w procesie.

### Decyzje użytkownika, część 12 (2026-11-30)

- **Nazwa:** „Lumen” był tylko roboczą nazwą klienta i znika (koliduje z Lumen w Unreal Engine). Wszędzie **EmuStart**:
  klient „EmuStart”, serwer „EmuStart Server”, panel „EmuStart Admin”. Wzmianki o Lumenie w audytach `etap0/`
  dotyczą starego programu z EmustartNXT i zostają.

Pełna lista pytań z uzasadnieniem: `ARCHITEKTURA-I-PLAN.md` §1.5 (P1–P21) i `AUDYT-EMUSTARTNXT.md` §8.

## Zmiany względem kolejności etapów w spec

- CI i testy szybkie powstają w Etapie 2, nie w 8, bo spec (§18) i `CLAUDE.md` wymagają zielonego CI przed każdym merge.
- Etap 1 kończy się ADR-ami, `openapi.yaml`, `events.md`, schematami DB, specyfikacją EsManifest i modelem zagrożeń. Kod zaczyna się w Etapie 2.

## Następny krok po akceptacji

Etap 1: solution-architect pisze ADR i kontrakty na podstawie Twoich decyzji D1–D14, security-reviewer przegląda model zagrożeń, docs-writer składa `docs/ARCHITECTURE.md`. Przy D1 = GogGui: najpierw audyt `D:/GIT/GogGui` (format archiwum jako kontrakt).
