# ADR 0007: sieć: LAN, Tailscale i port publiczny

**Status:** przyjęta (D10, O-8, decyzja części 5 z 2026-11-25). Zrewidowana 2026-11-25: zastępuje wariant „LAN + Tailscale, bez portu publicznego” (D5).

## Kontekst
Konta mają tylko domownicy, ale system musi działać poza domem, jak dziś: przez Tailscale i przez publiczny port (O-8). Stary serwer miał port publiczny z opcjonalnym UPnP, limitem połączeń i blokadami po błędnych kluczach (`public.py`, AUDYT-EMUSTARTNXT §2.1, §2.3: 20 złych kluczy w 10 min → blokada 30 min, max 32 połączenia). Administracja serwera jest wyłącznie lokalna (ADR 0019).

## Decyzja
- **Dwa nasłuchy, dwie strefy (`NetworkZone`):**
  - **prywatny** (`private`): adresy LAN i Tailscale serwera z konfiguracji (nie `0.0.0.0`) i loopback; akceptuje peera z loopbacka, RFC 1918, link-local, ULA `fc00::/7`, Tailscale `100.64.0.0/10` i `fd7a:115c:a1e0::/48`; IPv4-mapped normalizowany przed sprawdzeniem; tylko adres peera TCP, nigdy `X-Forwarded-For` (T-14);
  - **publiczny** (`public`): osobny port, **domyślnie wyłączony**, włączany w pliku konfiguracyjnym serwera (nie przez API, T-62). Każde żądanie z tego nasłuchu jest publiczne, także z adresu prywatnego.
- **UPnP opcjonalnie:** `public.upnp = false` domyślnie; mapuje tylko port publiczny, odnawia dzierżawę, a adres sterujący IGD musi leżeć w LAN (koncepcja testu `test_from_location_rejects_control_url_outside_lan`).
- **Ochrona strefy publicznej (koncepcja `public.py`):**
  - ≤ 32 połączenia łącznie, ≤ 4 na adres, ≤ 10 żądań/s na adres;
  - 20 nieudanych uwierzytelnień (zły `device_token`, `access_token`, hasło, kod) w 10 min z adresu → blokada adresu 30 min, kolejne blokady podwajane do 24 h; licznik także per login (T-05);
  - `/info` zwraca tylko `server_id`, `api`, `zone`, `server_time` (T-10);
  - rejestracja urządzeń loginem i hasłem domyślnie wyłączona (`public.allow_enroll`); ważny jednorazowy kod działa zawsze (6b-16, ADR 0006);
  - zatwierdzanie urządzeń (`/devices/pending*`) niedostępne;
  - pozostałe trasy klienta (biblioteka, pakiety, chunki, aktualizacje, WS) działają jak w LAN, z tym samym TLS i pinem SPKI.
- **Administracja tylko lokalnie:** sieciowe API nie ma tras administracji serwera (logowanie GOG, sekrety, importy, konta, emulatory, ustawienia). Panel działa przez named pipe na komputerze serwera (ADR 0019), więc żaden port, także prywatny i Tailscale, go nie udostępnia.
- **Klient:** trzyma adresy LAN, Tailscale i publiczny (`server.urls_json`) i próbuje ich po kolei z tym samym pinem; strefę zna z `TokenResponse.zone` i `hello.zone`.
- **API:** prefiks `/api/v1`. Ruch wychodzący (GOG, GitHub, buildbot, LaunchBox, IGDB, Steam, SteamGridDB) z serwera, z allowlistą hostów per źródło (T-28, T-52, T-65). **Jedyny wyjątek po stronie klienta:** pobieranie awaryjne grafik bezpośrednio od SteamGridDB, LaunchBox i IGDB, gdy serwer jest niedostępny (ADR 0020, część 7 pkt 5).
- **Zapora Windows:** reguła dla portu prywatnego ograniczona do zakresów prywatnych; reguła portu publicznego tworzona tylko przy włączonym nasłuchu publicznym.
- **Wspólne:** walidacja `Host` (lista nazw serwera), `Origin` → 403, `Content-Type: application/json` dla treści JSON (T-15); limity nagłówków, treści, czasów i połączeń z `openapi.yaml` (T-19).

## Konsekwencje
- Port publiczny wystawia na internet uwierzytelnianie, parser HTTP/TLS i serwowanie chunków. Bez tras administracji i rejestracji skutkiem przejęcia `device_token` jest dostęp do biblioteki (gry, ROM-y, BIOS-y), nie do serwera.
- Filtr adresów to druga linia obrony, nie zastępuje uwierzytelniania.
- `100.64.0.0/10` jest też używane przez CGNAT dostawców; dlatego nasłuch prywatny wiąże się z konkretnym adresem interfejsu Tailscale, a nie z całą przestrzenią.

## Strona serwera (6b-16)
- Tylko pod `public.tunnel_host`, w strefie publicznej, poza `/api/`. Logowanie Google (kod, PKCE S256, `state` związany z ciasteczkiem, `nonce`), tylko dla zaproszonych; nowy adres zakłada konto z hasłem, dopiero potem strona wydaje link dla urządzenia.
- Zaproszenie zakłada wyłącznie konto z rolą `user`. Zaproszenia i odłączanie Google tylko w panelu lokalnym.
- Logowanie w toku pamięta ciasteczko przeglądarki, nie serwer; najwyżej 2 zapytania do Google naraz i 5 sesji na gościa. Wylogowanie i odłączenie Google unieważniają niewykorzystany link.
- Administrator może świadomie połączyć z Google także konto z rolą `admin`. Taki gość zmieni przez stronę hasło tego konta; panel lokalny pozostaje niedostępny.
- Token tożsamości przychodzi wprost z `oauth2.googleapis.com` po TLS, więc podpis nie jest sprawdzany (OpenID Connect Core §3.1.3.7 pkt 6); sprawdzane: wydawca, odbiorca, termin, `nonce`, potwierdzony e-mail.

## Historia zmian
- 2026-12-28 (8-77, decyzja użytkownika): opisy i daty gier Steam klient pobiera także w tle, dla wszystkich zainstalowanych: jedna gra naraz, z przerwą między pytaniami, nigdy podczas gry. Odpowiedź jest ważna 14 dni.
- 2026-12-28 (8-52): drugi wyjątek po stronie klienta: opis i data gry zainstalowanej przez Steam z `store.steampowered.com`, po otwarciu jej strony. Serwer tych gier nie zna. W zapytaniu jest tylko numer gry.
- 2026-11-25: pierwsza wersja (LAN + Tailscale, bez portu publicznego).
- 2026-12-23 (6b-16): `public.tunnel_host`. Połączenie z loopbacka na nasłuchu publicznym z tym `Host` to tunel: adres do limitów i blokad z `CF-Connecting-IP`, strefa publiczna, bez limitu połączeń na adres (zostaje łączny). Tunelu nie wolno kierować na nasłuch prywatny. IPv6 w strefie publicznej liczony po sieci /64.
- 2026-11-25 (rewizja): port publiczny i opcjonalne UPnP (O-8, część 5); dwie strefy; limity i blokady jak w `public.py`; administracja wyłącznie lokalna (ADR 0019), więc C-14 („tylko z sieci prywatnej” dla tras admin) jest nieaktualne.
- 2026-11-25 (rewizja, część 7 pkt 5): wyjątek dla pobierania awaryjnego grafik przez klienta.
