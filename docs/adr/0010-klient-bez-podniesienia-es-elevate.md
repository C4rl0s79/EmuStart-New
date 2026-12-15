# ADR 0010: klient bez podniesienia, bez stałego pomocnika `es-elevate`

**Status:** przyjęta (D9, O-1, 2026-11-25). Zrewidowana 2026-11-25: zastępuje projekt pomocnika `es-elevate.exe` z allowlistą kroków (THREAT-MODEL §3.5, T-30…T-36).

## Kontekst
Poprzedni projekt: klient zapisuje plik kroków, liczy jego SHA-256 i uruchamia `es-elevate.exe` (`requireAdministrator`) z hashem w argumencie. Przegląd bezpieczeństwa pokazał, że hash w argv niczego nie uwierzytelnia (T-30), plik kroków ma TOCTOU (T-31), krok „ACL katalogu gry” daje lokalne podniesienie uprawnień (T-32), a uruchamianie redist z katalogu użytkownika to wykonanie dowolnego `exe` jako administrator (T-33). Po decyzji O-1 klient jest w pełni przenośny (ADR 0014), więc `es-elevate.exe` leżałby w katalogu zapisywalnym przez użytkownika (T-35): każdy proces użytkownika mógłby go podmienić albo wywołać z własnymi krokami pod wiarygodnym oknem UAC „EmuStart”.

## Decyzja
- **Klient** ma manifest `asInvoker` i nigdy nie działa jako administrator.
- **Brak stałego pomocnika w 1.0.** Target `es-elevate` nie powstaje. Nie ma programu EmuStart uruchamianego z podniesieniem.
- **Redist GOG (`gogr:*`)** uruchamiany jako **sam instalator z UAC**: `ShellExecuteExW` z czasownikiem `runas` na pliku instalatora i z argumentami z tablicy (nie z pakietu), wyłącznie gdy:
  1. podpis Authenticode jest ważny (`WinVerifyTrust`, łańcuch do zaufanego korzenia, bez odwołań) i podmiot podpisującego jest na wbudowanej allowliście wydawców (Microsoft Corporation; inni znani wydawcy redist, np. NVIDIA, OpenAL, Epic dla PhysX/DirectX/OpenAL, dopisywani tylko z wydaniem klienta); **albo**
  2. SHA-256 pliku jest we wbudowanej tablicy znanych redist (`id → sha256, argumenty`), zmienianej tylko z wydaniem klienta.

  Okno UAC pokazuje prawdziwego wydawcę (np. „Microsoft Corporation”), a nie EmuStart.
- **Ochrona przed podmianą między sprawdzeniem a startem:** klient otwiera plik jednym uchwytem z `FILE_SHARE_READ` (bez `FILE_SHARE_WRITE` i `FILE_SHARE_DELETE`), liczy hash i weryfikuje podpis z tego uchwytu i trzyma go do zakończenia procesu instalatora. Inny proces nie może wtedy zapisać, usunąć ani przenieść pliku.
- **Skrypt gry GOG** (`goggame-<pid>.script`) wykonywany wyłącznie z allowlisty akcji: `supportData`, `setIni`, `saveToFile`, `setRegistry`, `savePath`. `Execute`, `delRegistry`, `installSDB` i każda inna akcja są pomijane (wpis w logu); klient nigdy nie uruchamia programu ze skryptu. Akcje z polem `languages` wykonywane tylko dla języka instalacji (`*`, ten sam kod albo język bez regionu). Pliki wsparcia (flaga `support`) leżą w `<katalog gry>/__support/` (`{supportDir}`). Pliki skrypt zapisuje tylko w katalogu gry i w folderach użytkownika (Dokumenty, AppData, LocalAppData, Zapisane gry); `saveToFile` tylko w katalogu gry; źródło kopii tylko z katalogu gry; ścieżki po rozwinięciu symboli sprawdzane leksykalnie i bez punktów ponownej analizy (T-38).
- **Wpisy rejestru gier GOG**:
  - **wpisy są niezbędne** (szczególnie gry DOS) i są **zaakceptowanym wyjątkiem od przenośności** (część 7 pkt 6); klient zapisuje to, czego wymaga skrypt gry, w HKCU i w HKLM, oraz wartości instalatora GOG (`PATH`, `EXE`, `WORKINGDIR`, `LANGUAGE` …) w `SOFTWARE\GOG.com\Games\<pid>`; wartość ze skryptu ma pierwszeństwo;
  - klucze: dowolny `Software\<wydawca>\…` ze skryptu (gry piszą klucze wydawcy, np. `Software\BioWare\…`), z blokadą drzew systemowych: drugi segment nie może być `Microsoft`, `Classes`, `Policies`, `Clients`, `Wow6432Node`, `RegisteredApplications`; bez `..` i pustych segmentów, ≤ 240 znaków; wpisy deinstalatora (`…\Uninstall\…`) i wartości z funkcjami instalatora (`{uninstallexe}`, `{code:`) pomijane; gałąź inna niż HKCU/HKLM → błąd skryptu;
  - typy `REG_SZ`, `REG_EXPAND_SZ`, `REG_DWORD`, `REG_BINARY`; nazwy i wartości ≤ 1024 znaki, bez znaków sterujących, `"` i `\` ucieczkowane, bez linków; kasowane są tylko klucze utworzone przez instalację, przy odinstalowaniu (T-34);
  - wpisy HKCU bez UAC, z tą samą allowlistą; poprzednia wartość i to, czy klucz już istniał, zapisane do cofnięcia;
  - wpisy HKLM: plik `.reg` (UTF-16LE) wyłącznie z wartości po walidacji, do widoku `WOW6432Node` (instalator GOG jest 32-bitowy) i do widoku natywnego;
  - plik zapisany (`CREATE_NEW`, bez współdzielenia) w nowym katalogu o losowej nazwie w `<root>/data/tmp/` i zamknięty, potem otwarty ponownie **tylko do odczytu** z `FILE_SHARE_READ` (nikt nie może pisać ani usunąć; `reg.exe` nie otwiera pliku, do którego ktoś ma otwarty zapis), porównany bajt w bajt z treścią w pamięci przez ten uchwyt **tuż przed** uruchomieniem i trzymany do końca `reg.exe`;
  - tuż przed importem klient zapisuje klucze HKLM (w każdym widoku), których jeszcze nie ma;
  - jedno UAC na grę: `ShellExecuteExW(runas, %SystemRoot%\System32\reg.exe, "import <plik>")`;
  - po zakończeniu klient odczytuje wpisy z HKLM i porównuje z oczekiwanymi; różnica → ostrzeżenie i wpis w logu;
  - kroki i ich cofnięcie w `finalize_steps` (`needs_uac`), dziennik w `<root>/data/logs/` (T-36); przerwana finalizacja jest cofana przed ponowieniem;
  - odmowa w oknie UAC nie przerywa instalacji: gra działa bez wpisów HKLM, krok zostaje `pending` i jest ponawiany przy kolejnej instalacji;
  - odinstalowanie cofa kroki w odwrotnej kolejności: pliki utworzone przez finalizację, HKCU (poprzednia wartość; klucz utworzony przez instalację skasowany z zawartością), HKLM jednym UAC (`"nazwa"=-`, potem `[-klucz]` dla kluczy utworzonych przez instalację — tylko klucze wartości kroku, po allowliście); klucze istniejące wcześniej i klucze nadrzędne zostają; pliki gracza i foldery zapisów zostają. (Rewizja 2026-12-12, decyzja użytkownika: zastępuje „bez kasowania kluczy”.)
- **Zależności (`gogr:*`)** instalowane jako pliki do `<root>/redist/<id>/` z licznikiem użyć (wiersze `requires` w `finalize_steps`); usuwane, gdy żadna gra ich nie używa. Instalator (5c-2, 2026-12-12): dokładnie jeden `.exe` albo `.msi` w katalogu zależności (`.msi` przez systemowy `msiexec /i … /qn /norestart`, podpis sprawdzany na pakiecie; 5e-2), ciche argumenty z tablicy klienta po id (`MSVC2005`…`MSVC2022`, `DirectX`, `OpenAL`, `DotNet…`, `PhysX`, `XNA`), allowlista podpisujących `Microsoft Corporation`, `NVIDIA Corporation` (dokładna nazwa podmiotu, łańcuch do zaufanego korzenia, odwołania nie sprawdzane — instalacja bez sieci), tablica SHA-256 na razie pusta; okno instalatora widoczne; kody sukcesu 0, 3010, 1638; raz na komputer (wiersz `redist` zależności); odmowa UAC = ponowienie przy kolejnej instalacji; redist nieznany albo odrzucony jest pomijany z wpisem w dzienniku `finalize-gogr-<id>.log` (decyzja użytkownika 2026-12-12), gra instaluje się dalej; odinstalowanie gry nie usuwa redist z systemu.
- **Usunięty krok „ACL katalogu gry” (T-32).** Katalog klienta wybiera użytkownik i musi mieć w nim prawo zapisu bez podniesienia; klient odrzuca katalog pod `%SystemRoot%`, `%ProgramFiles%*` i `%ProgramData%` (ADR 0014).
- **Uruchamianie gier i emulatorów** przez `CreateProcessW` bez powłoki, z jawnym `lpApplicationName`; `exe` tylko z rozszerzeniem `.exe` (bez `.bat`, `.cmd`, `.com`, `.lnk`, `.scr`); argv budowany według reguł `CommandLineToArgvW` (T-71). Token Eksploratora (`unelevated.py:100–157`) nie jest potrzebny.

## Ryzyko TOCTOU (opisane, przyjęte)
- `reg.exe import` czyta plik z katalogu zapisywalnego przez użytkownika. Trzymany uchwyt bez współdzielenia zapisu blokuje podmianę przez inne procesy, ale proces z uprawnieniami tego samego użytkownika, który działa **zanim** klient otworzy uchwyt, może podłożyć zmodyfikowany plik w oknie między zapisem a otwarciem. Klient zamyka to okno, tworząc plik z `CREATE_NEW` i trzymając ten sam uchwyt od utworzenia do końca `reg.exe`.
- Pozostaje ryzyko, że złośliwy kod działający jako użytkownik wywoła UAC dla `reg.exe` z własnym plikiem. To nie wymaga EmuStart: taki kod może sam poprosić o UAC dla dowolnego programu. EmuStart nie dodaje wiarygodnego okna UAC własnej marki ani programu, który wykona za niego kroki.
- Zmiana treści po zapisie do HKLM jest wykrywana porównaniem po zakończeniu, nie zapobiegana.

## Zmiana 2026-12-15 (5c-23): sesja podniesienia na czas instalacji
Decyzja użytkownika (wariant b, po przedstawieniu ryzyka): jedno okno UAC na początku instalacji albo naprawy gry
GOG zamiast okna dla każdego redist i importu HKLM. Zastępuje punkt „brak programu EmuStart z podniesieniem”
**tylko na czas instalacji/naprawy**; poza nią klient nadal działa bez podniesienia (odinstalowanie: jedno UAC jak
wyżej).
- `es-elevate.exe` (obok `es-client.exe`, bez Qt) uruchamiany `runas` z argumentami `--pipe <nazwa> --parent <pid>`.
  Klient tworzy potok z losową nazwą (128 bitów), `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`,
  jedną instancją. `es-elevate` łączy się jako klient potoku i wykonuje polecenia wyłącznie, gdy
  `GetNamedPipeServerProcessId` = `--parent`, a obraz tego procesu to `es-client.exe` z katalogu `es-elevate`
  (instancja potoku podstawiona przez inny program nie przejdzie). Kończy się z zamknięciem potoku.
- Polecenia (komunikaty z długością, ≤ 1 MiB): `redist` (`id` z tablicy klienta, argumenty z tablicy, instalator
  sprawdzany jak wyżej: uchwyt bez współdzielenia zapisu, Authenticode z allowlisty albo znany SHA-256) i `reg`
  (wartości, nie plik: każda przez `check_reg_value`/`allowed_subkey`, plik `.reg` tworzy `es-elevate` tą samą
  procedurą `CREATE_NEW` + uchwyt tylko do odczytu). Nic innego.
- **Ryzyko przyjęte:** przez czas instalacji kroki z allowlisty wykonują się bez kolejnego okna. Kod działający jako
  użytkownik, który wstrzyknie się do `es-client.exe`, mógłby zlecić zapis HKLM pod `Software\<wydawca>` (poza
  drzewami systemowymi) albo uruchomienie podpisanego redist — bez okna UAC. Okno UAC pokazuje EmuStart
  (niepodpisany), nie wydawcę redist. Bez sesji (odmowa) zachowanie jak wcześniej.
- **Ryzyko przyjęte (przenośność, ADR 0014):** `es-elevate.exe` i biblioteki Visual C++ leżą w folderze klienta,
  zapisywalnym przez użytkownika; kod, który je podmieni przed oknem UAC, dostaje zgodę użytkownika. Wcześniej z
  podniesieniem działały tylko `reg.exe` i podpisane instalatory.
- `es-elevate` nie zapisuje nic w folderze klienta (folder można zamienić na dowiązanie): plik `.reg` powstaje w
  `%SystemRoot%\Temp` (ta sama procedura), dziennik prowadzi klient; instalatory redist czyta z
  `<folder klienta>/redist/<id>/` (podpis albo SHA-256 sprawdzany na uchwycie bez współdzielenia zapisu).

## Rozważone warianty
- **Pomocnik w `Program Files` z ACL** (rekomendacja O-1): sprzeczny z decyzją o pełnej przenośności i wymaga instalatora z UAC.
- **Usługa systemowa:** stała powierzchnia ataku z uprawnieniami SYSTEM, sprzeczna z przenośnością.
- **Bez HKLM w ogóle:** odrzucone; gry DOS i część starszych gier GOG nie działają bez wpisów (część 7 pkt 6). Brak ustawienia blokującego HKLM.

## Konsekwencje
- Instalacja gry z redist albo wpisem HKLM pokazuje osobne okno UAC na każdy instalator redist i jedno na wpisy rejestru. Redist instalowany raz na komputer.
- Redist spoza allowlisty i tablicy nie jest uruchamiany automatycznie; klient pokazuje plik i prosi o ręczne uruchomienie.
- Nowy rodzaj kroku z podniesieniem wymaga ADR i przeglądu bezpieczeństwa.
- Wpisy rejestru gier to dane wymagane przez grę, nie dane klienta. Wyjątek od zasady „zero danych poza katalogiem” (ADR 0014) dotyczy tylko ich; odinstalowanie gry je usuwa.

## Historia zmian
- 2026-11-25: pierwsza wersja (pomocnik `es-elevate.exe` z allowlistą).
- 2026-11-25 (rewizja): brak stałego pomocnika; redist jako instalator z UAC po Authenticode albo z tablicy SHA-256; HKCU, a HKLM przez jedno `reg import` z allowlisty z opisem TOCTOU; usunięty krok ACL katalogu gry.
- 2026-11-25 (rewizja, część 7 pkt 6): wpisy HKCU i HKLM niezbędne i zaakceptowane; usunięte ustawienie blokujące HKLM.
- 2026-12-12 (rewizja, 5c-1): allowlista akcji skryptu; klucze `Software\…` z blokadą drzew systemowych zamiast samego `GOG.com\Games\<pid>` (gry piszą klucze wydawców); typy `REG_EXPAND_SZ` i `REG_BINARY`; pliki także w folderach użytkownika; `__support/`; odmowa UAC = krok do ponowienia; zależności z licznikiem użyć.
- 2026-12-15 (5c-23): sesja podniesienia `es-elevate` na czas instalacji/naprawy gry GOG (jedno UAC), decyzja użytkownika z przyjętym ryzykiem.
