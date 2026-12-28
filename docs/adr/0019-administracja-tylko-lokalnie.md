# ADR 0019: administracja serwera wyłącznie lokalnie (panel `es-admin`)

**Status:** przyjęta (PODSUMOWANIE część 6 i część 7 pkt 2–3, 2026-11-25; pierwszeństwo przed D7, O-6, C-14 i trasami `/admin/*` w sieciowym API). Usługa na koncie użytkownika: **przyjęta** (część 9 pkt 2). Wariant panelu (osobny `es-admin.exe` + named pipe): rekomendacja architekta, nie zakwestionowana.

## Kontekst
Administracja serwera (logowanie GOG, sekrety, importy GogGui i ROM-ów, konta, emulatory, DAT-y, BIOS-y, ustawienia) ma się odbywać **wyłącznie lokalnie** na komputerze z serwerem, dla użytkownika zalogowanego fizycznie na tej maszynie, bez logowania hasłem do panelu (koncepcja `_local_ui` ze starego systemu: dostęp tylko lokalny, ochrona `Host`/`Origin` przed DNS rebinding i CSRF; AUDYT-EMUSTARTNXT §2.1). Z programu klienckiego administrator może tylko zatwierdzić nowe urządzenie. Serwer działa jako usługa Windows (sesja 0), więc nie może sam pokazać okna użytkownikowi.

## Rozważone warianty
| Wariant | Za | Przeciw |
|---|---|---|
| A. HTTP na `127.0.0.1` + przeglądarka (jak `_local_ui`) | brak osobnego programu, znany wzorzec | każdy proces i **każdy użytkownik** komputera może łączyć się z loopbackiem; trzeba bronić przed DNS rebinding (`Host`), CSRF (`Origin`, token), XSS w panelu WWW; przeglądarka to dodatkowa powierzchnia; nie da się sprawdzić, kto jest po drugiej stronie gniazda TCP |
| B. Okno Qt w procesie serwera | brak IPC | usługa w sesji 0 nie pokaże okna; wymusza uruchamianie serwera w sesji użytkownika; łączy UI z procesem o najwyższych uprawnieniach |
| **C. Osobny program `es-admin.exe` + named pipe z ACL (wybrany)** | system operacyjny uwierzytelnia klienta pipe (SID konta, sesja); brak portu TCP, więc brak DNS rebinding i CSRF; panel w Qt/QML z komponentami `es_ui`; działa z serwerem jako usługa | dodatkowy target i kontrakt (`admin-local.yaml`) |

## Decyzja (wariant C)
- **Program `es-admin.exe`** (Qt 6/QML, wspólne komponenty `es_ui`, bez logiki biznesowej) z manifestem `asInvoker`: **bez UAC** (część 7 pkt 2).
- **Konto serwera (część 7 pkt 2):** serwer działa na **jednym koncie Windows** (`server.account` w konfiguracji), a panel jest dostępny tylko dla tego konta. Rekomendowany wariant: usługa Windows `es-server` z „Logowaniem jako” zwykłe konto użytkownika, które administrator fizycznie używa na komputerze serwera (nie LocalSystem, nie konto wirtualne). Usługa działa w sesji 0, panel w sesji konsoli tego samego konta; system rozpoznaje je jako ten sam SID, więc panel łączy się bez UAC i bez hasła. Wariant zapasowy: serwer uruchamiany przy logowaniu tego konta jako proces w tle (bez usługi); kontrole są te same. Konto usługi potrzebuje uprawnienia „Logowanie jako usługa”, odczytu `<rom_root>\…` i zapisu w `<gog_root>` i `<server_data>`; DPAPI sekretów działa w zakresie tego konta.
- **Transport:** named pipe `\\.\pipe\es-server-admin`, tworzony przez serwer z `FILE_FLAG_FIRST_PIPE_INSTANCE` (żaden inny proces nie podszyje się pod serwer), `PIPE_REJECT_REMOTE_CLIENTS` (brak dostępu przez SMB) i deskryptorem: dostęp tylko dla **SID konta serwera** (i `SYSTEM`); `Administrators` i inni użytkownicy nie mają wpisu. Na pipe ten sam router HTTP/1.1 + JSON co w sieciowym API, bez TLS i tokenów. Kontrakt: `docs/api/admin-local.yaml` (schematy z `openapi.yaml`).
- **Kontrole serwera przy każdym połączeniu:**
  1. `ImpersonateNamedPipeClient` → SID użytkownika tokenu klienta = SID konta serwera (podniesienie nie jest wymagane ani sprawdzane);
  2. **tylko sesja konsoli (część 7 pkt 3):** `GetNamedPipeClientSessionId` = `WTSGetActiveConsoleSessionId()`. narzędzia zdalnego dostępu do sesji konsoli działają w sesji konsoli, więc są dopuszczone; sesja Pulpitu zdalnego (RDP, inna sesja) jest odrzucana; RDP na komputerze serwera i tak jest wyłączony;
  3. dodatkowe SID-y tylko jawnie w pliku konfiguracyjnym serwera (domyślnie brak);
  4. wszystkie operacje zmieniające stan w `audit_log` z `actor = local:<SID>`.
- **Bez hasła do panelu:** uwierzytelnienie = zalogowana sesja konsoli konta serwera. Pierwszy administrator EmuStart (konto do klienta) powstaje w panelu przy pierwszym uruchomieniu (T-08).
- **Zakres panelu:** konta i role, konta Steam kont (SteamID64), kody rejestracji i zatwierdzanie urządzeń, unieważnianie urządzeń, logowanie i odłączanie GOG, sekrety serwera (tylko zapis), źródła importu i importy (GogGui, ROM-y), extras, opisy, grafiki, DAT-y, BIOS-y, emulatory (polityka, zatwierdzanie, odrzucanie, `revoke now`), zadania, ustawienia, wgląd w urządzenia i ich raporty, zdarzenia (`job.progress`, `gog.auth_required`).
- **Sieciowe API:** brak tras administracji serwera. Rola `admin` w kliencie daje tylko: `GET /devices/pending`, `POST /devices/pending/{id}/decision` (strefa prywatna) i wyszukiwanie grafik kluczami serwera (ADR 0020). Żądanie `/admin/*` przez TCP → 404.

## Zagrożenia i środki
| Zagrożenie | Środek |
|---|---|
| Inny użytkownik komputera serwera używa panelu | ACL pipe tylko dla SID konta serwera; kontrola SID po impersonacji |
| Złośliwy proces działający jako konto serwera (bez podniesienia) | **może używać panelu** (zaakceptowane decyzją o braku UAC, część 7 pkt 2); taki proces i tak czyta pliki serwera i jego sekrety DPAPI tego konta; środki: `audit_log`, sekrety tylko do zapisu przez panel, ostrzeżenie w dokumentacji, by na koncie serwera nie uruchamiać niezaufanych programów |
| Złośliwy kod działający jako administrator albo SYSTEM | poza granicą: ma pełną kontrolę nad komputerem i plikami serwera |
| Podszycie pod serwer (fałszywy pipe przed startem usługi) | `FILE_FLAG_FIRST_PIPE_INSTANCE`; panel sprawdza `GetNamedPipeServerProcessId` → ścieżka obrazu = ścieżka usługi `es-server` |
| Dostęp zdalny (SMB, RDP, sieć) | `PIPE_REJECT_REMOTE_CLIENTS`, tylko sesja konsoli, brak trasy TCP; narzędzia zdalnego dostępu do sesji konsoli widzą tę samą sesję konsoli (zdalny ekran = fizyczny dostęp, zaakceptowane) |
| DNS rebinding, CSRF, XSS (wariant A) | nie dotyczy: brak HTTP po TCP i brak przeglądarki |
| Przejęte urządzenie klienta z rolą `admin` | może tylko zatwierdzić urządzenie (strefa prywatna, `audit_log`, powiadomienie w panelu) i zużywać limit kluczy API serwera |
| Ścieżki z panelu | walidacja C-18; tylko dyski lokalne serwera (ADR 0016) |
| DoS przez pipe | ≤ 4 instancje pipe, limity treści jak w sieciowym API |

## Konsekwencje
- Zarządzanie serwerem wymaga sesji konsoli konta serwera (fizycznie albo przez zdalny dostęp do sesji konsoli). RDP i zdalne zarządzanie przez sieć nie istnieją w 1.0.
- Konto serwera jest granicą zaufania panelu: kto działa jako to konto, ten administruje serwerem.
- Znika step-up hasłem (O-6) i token o zakresie admin.
- D7 („ekrany administratora w kliencie”) zastąpione: ekrany administracji powstają w `es-admin`, nie w `es-client`; klient ma tylko okno zatwierdzania urządzeń.
- Nowe targety: `es-admin` (exe), `es_srv_admin_ipc` (nasłuch pipe w serwerze).

## Historia zmian
- 2026-11-25: pierwsza wersja.

- 2026-11-25 (rewizja, część 7): panel bez UAC (`asInvoker`), ACL pipe dla SID konta serwera zamiast Administrators, usługa na koncie użytkownika, tylko sesja konsoli (zdalny dostęp do sesji konsoli, zdalny dostęp do sesji konsoli), RDP odrzucany.
- 2026-11-25 (rewizja, część 9): usługa serwera na koncie użytkownika przyjęta.
- 2026-11-27: decyzja użytkownika „tylko Windows” — usunięty wariant panelu przez gniazdo Unix na Linuksie.
- 2026-12-28 (8-70, decyzja użytkownika): rola `admin` w kliencie może też poprawić dopasowanie opisu gry z ROM-u: `POST /games/{id}/description/search` i `PUT /games/{id}/description`. Tylko strefa prywatna i z wpisem w `audit_log`. Zmienia nazwę, po której serwer szuka opisu, nigdy tekst, pliki ani ustawienia serwera.
- 2026-12-28 (8-75, decyzja użytkownika): rola `admin` w kliencie może też rozłączyć wydanie gry albo dołączyć je do innej gry: `PUT /games/{id}/release`. Te same warunki: strefa prywatna i wpis w `audit_log`. Zmienia tylko układ listy gier, nigdy pliki, zapisy ani wybory graczy.
