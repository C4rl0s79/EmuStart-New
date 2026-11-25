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
- **Wpisy rejestru gier GOG** (`goggame-*.script`, klucze `SOFTWARE\GOG.com\Games\<pid>`):
  - **wpisy są niezbędne** (szczególnie gry DOS) i są **zaakceptowanym wyjątkiem od przenośności** (część 7 pkt 6); klient zapisuje to, czego wymaga skrypt gry, w HKCU i w HKLM;
  - wpisy HKCU (`Software\GOG.com\Games\<pid>`) bez UAC, z tej samej allowlisty co HKLM;
  - wpisy HKLM: klient generuje plik `.reg` wyłącznie z allowlisty: klucze `HKLM\SOFTWARE\GOG.com\Games\<pid>` i `HKLM\SOFTWARE\WOW6432Node\GOG.com\Games\<pid>`, `pid` = tylko cyfry i równy `pid` pakietu, typy `REG_SZ` i `REG_DWORD`, nazwy i wartości ≤ 1024 znaki, bez znaków sterujących, `"` ucieczkowane, bez kasowania kluczy i bez linków (T-34);
  - plik zapisany w nowym katalogu o losowej nazwie w `<root>/data/tmp/`, otwarty jak redist (uchwyt bez współdzielenia zapisu i usunięcia), ponownie sparsowany i porównany bajt w bajt z listą w pamięci **tuż przed** uruchomieniem;
  - jedno UAC na grę: `ShellExecuteExW(runas, %SystemRoot%\System32\reg.exe, "import <plik>")`;
  - po zakończeniu klient odczytuje wpisy z HKLM i porównuje z oczekiwanymi; różnica → ostrzeżenie i wpis w logu;
  - kroki i ich cofnięcie w `finalize_steps` (`needs_uac`), dziennik w `<root>/data/logs/` (T-36).
- **Usunięty krok „ACL katalogu gry” (T-32).** Katalog klienta wybiera użytkownik i musi mieć w nim prawo zapisu bez podniesienia; klient odrzuca katalog pod `%SystemRoot%`, `%ProgramFiles%*` i `%ProgramData%` (ADR 0014).
- **Uruchamianie gier i emulatorów** przez `CreateProcessW` bez powłoki, z jawnym `lpApplicationName`; `exe` tylko z rozszerzeniem `.exe` (bez `.bat`, `.cmd`, `.com`, `.lnk`, `.scr`); argv budowany według reguł `CommandLineToArgvW` (T-71). Token Eksploratora (`unelevated.py:100–157`) nie jest potrzebny.

## Ryzyko TOCTOU (opisane, przyjęte)
- `reg.exe import` czyta plik z katalogu zapisywalnego przez użytkownika. Trzymany uchwyt bez współdzielenia zapisu blokuje podmianę przez inne procesy, ale proces z uprawnieniami tego samego użytkownika, który działa **zanim** klient otworzy uchwyt, może podłożyć zmodyfikowany plik w oknie między zapisem a otwarciem. Klient zamyka to okno, tworząc plik z `CREATE_NEW` i trzymając ten sam uchwyt od utworzenia do końca `reg.exe`.
- Pozostaje ryzyko, że złośliwy kod działający jako użytkownik wywoła UAC dla `reg.exe` z własnym plikiem. To nie wymaga EmuStart: taki kod może sam poprosić o UAC dla dowolnego programu. EmuStart nie dodaje wiarygodnego okna UAC własnej marki ani programu, który wykona za niego kroki.
- Zmiana treści po zapisie do HKLM jest wykrywana porównaniem po zakończeniu, nie zapobiegana.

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
