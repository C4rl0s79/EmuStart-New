# ADR 0006: uwierzytelnianie urządzeń i TLS

**Status:** przyjęta (D6, D11, Q1, decyzje części 4 i 5 z 2026-11-25). Zrewidowana 2026-11-25. Pytanie O-6 (step-up) jest nieaktualne po decyzji o administracji lokalnej (ADR 0019).

## Decyzja
- **Konta:**
  - hasło argon2id (libsodium, `OPSLIMIT_MODERATE`), semafor ≤ 2 równoczesnych haszowań, limit prób sprawdzany **przed** haszowaniem, dla nieznanego loginu haszowanie atrapy (T-04);
  - konta, hasła i role zakłada wyłącznie panel lokalny serwera (ADR 0019); pierwszy administrator powstaje tam przy pierwszym uruchomieniu (T-08). Sieciowe API nie ma trasy tworzącej konto.
- **Rejestracja urządzenia (Q1, C-15):**
  - `POST /devices/enroll` **zawsze** wymaga loginu i hasła;
  - z jednorazowym kodem administratora (13 znaków Crockford base32, 65 bitów, 10 min, hash w bazie, `used_at`, T-01) urządzenie jest aktywne od razu;
  - bez kodu powstaje zgłoszenie (10 min, ≤ 8 oczekujących na konto i ≤ 32 łącznie, T-03); zatwierdza je administrator w kliencie (`/devices/pending`) albo w panelu lokalnym; klient odpytuje `/devices/enroll/poll` z `poll_secret` (256 bit, porównanie w stałym czasie, T-02); `device_token` wydawany raz;
  - wszystkie błędy uwierzytelnienia dają jedną odpowiedź 401;
  - limity prób per adres, per login i per kod: 20 na 10 min → blokada 30 min (T-01, T-05); w strefie publicznej ostrzej (ADR 0007);
  - w strefie publicznej rejestracja domyślnie wyłączona (opcja w pliku konfiguracyjnym serwera);
  - `enroll_uri` dla QR: `esn-enroll:?host=…&port=…[&alt=adres:port…][&web=nazwa]&code=…&fp=<SPKI SHA-256>`: wszystkie adresy prywatne i nazwa za tunelem (6b-16);
  - od 6b-16 sam kod wystarcza (bez loginu i hasła), także ze strefy publicznej: kod wydaje panel lokalny albo strona serwera zalogowanemu użytkownikowi z kontem i hasłem. Bez kodu login i hasło nadal obowiązkowe.
- **Tokeny (C-25):**
  - `device_token` = `esd_` + 43 znaki base64url (256 bit); serwer trzyma SHA-256. Klient trzyma token w `<root>/data/device.bin`, zaszyfrowany DPAPI w zakresie bieżącego użytkownika Windows (ADR 0014). **Bez systemowego magazynu poświadczeń.**
  - `access_token` = `esa_` + 43 znaki, 1 h, tylko w nagłówku `Authorization`, także dla WS, nigdy w URL;
  - każde żądanie sprawdza `devices.state`, `users.disabled_at` i rolę (cache ≤ 5 s); unieważnienie urządzenia usuwa jego `access_tokens` i zamyka WS (T-06);
  - wszystkie porównania sekretów przez jedną funkcję stałego czasu z `es_crypto` (T-09).
- **Brak step-upu:** token o zakresie administratora i ponowne podawanie hasła w kliencie nie istnieją. Klient z rolą `admin` może tylko zatwierdzać urządzenia i wyszukiwać grafiki kluczami serwera (ADR 0019, 0020); operacje wrażliwe są tylko w panelu lokalnym.
- **TLS:**
  - TLS 1.3 poza loopbackiem; na loopbacku też TLS, chyba że jawna opcja konfiguracji (T-13); własny certyfikat EC P-256;
  - klient przypina **SHA-256 SPKI** (klucz publiczny), nie całego certyfikatu (T-12); pin pochodzi z kodu lub QR rejestracji, nigdy z `GET /info`;
  - klient sprawdza pin w handshake, **zanim** wyśle hasło albo nagłówek `Authorization`; niezgodność = twardy błąd bez „zaufaj nowemu” (T-11). Od 6b-16 klient próbuje jeszcze pozostałych adresów, bo poza domem adres LAN może należeć do cudzego urządzenia; nic nie wysyła pod adres ze złym kluczem;
  - wyjątek: adres za tunelem (`web`) ma zwykły certyfikat (CA z Windows i nazwa hosta) zamiast pinu, bo TLS kończy pośrednik. Pośrednik widzi wtedy ruch, także tokeny; dlatego to ostatnia droga (ADR 0007);
  - rotacja certyfikatu z tym samym kluczem nie wymaga ponownej rejestracji; zmiana klucza tak (procedura w panelu lokalnym);
  - klucz prywatny w DPAPI (konto usługi) albo w pliku 0600 poza katalogiem danych.
- **Role:** `admin` i `user`, bez praw per konto (ADR 0018). Unieważnienie urządzenia zrywa WS (`device.revoked`).
- **Klucze podpisu wydań:** nowe, nie przenoszone ze starych repozytoriów (D11).

## Konsekwencje
- Stary schemat EC/challenge (`enroll.py`) można dodać później jako wzmocnienie.
- Przeniesienie katalogu klienta na inny komputer albo do innego konta Windows wymaga ponownej rejestracji urządzenia (ADR 0014). Stary wpis urządzenia zostaje na serwerze do unieważnienia.
- Proces tego samego użytkownika Windows może odszyfrować `device.bin` (DPAPI chroni przed innymi kontami i kopią na inny komputer, nie przed złośliwym kodem użytkownika). Ryzyko równe dawnemu systemowemu magazynowi poświadczeń.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): login i hasło zawsze przy rejestracji (Q1); `poll_secret`, kod 65 bit, limity per login i kod, limit zgłoszeń; semafor argon2; sprawdzanie unieważnienia przy każdym żądaniu; pin SPKI sprawdzany przed wysłaniem sekretów; `device_token` w pliku DPAPI w katalogu klienta zamiast systemowego magazynu poświadczeń; bootstrap admina w panelu lokalnym; usunięte prawa per konto; step-up (O-6) zastąpiony administracją lokalną.
- 2026-12-17 (rewizja, decyzja użytkownika): przywrócenie opcjonalnej ścieżki zaproszeń z `EmuStartNXT` (e-mail Google + wbudowany WebPortal z Google OAuth i generowaniem jednorazowego linku `esn-enroll:` dla klienta bez znajomości IP) obok obecnego loginu i hasła. Dane Google OAuth (`google_client_id`, `google_client_secret`) są przechowywane wyłącznie w `SecretStore` (Windows DPAPI) i nigdy nie są odsyłane przez API.
