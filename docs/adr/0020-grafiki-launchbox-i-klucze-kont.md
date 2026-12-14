# ADR 0020: grafiki: LaunchBox, klucze API per użytkownik, lokalna kopia u klienta i pobieranie awaryjne

**Status:** przyjęta (PODSUMOWANIE część 6, część 7 pkt 5 i część 9 pkt 3, 2026-11-25). Rozdzielczości: **przyjęte domyślnie.** Szczegóły planu pobierania i lista dostawców awaryjnych: **decyzja architekta.**

## Kontekst
Podstawowe grafiki pochodzą z LaunchBox, jak dziś (`launchbox.py:32–34`, hosty `gamesdb.launchbox-app.com`, `images.launchbox-app.com`), bez klucza. SteamGridDB i IGDB wymagają kluczy. Rola `admin` korzysta z kluczy serwera; zwykli użytkownicy podają własne klucze (część 6, część 7 pkt 5). Klient trzyma **wszystkie grafiki lokalnie**, bo przeglądanie tysięcy małych plików przez sieć jest za wolne. Serwer pamięta, który plik klient pobrał, i mówi, co i skąd pobrać. **Gdy serwer ma problem, klient może pobrać grafikę sam ze źródła** – jedyny wyjątek od zasady „klient łączy się tylko z serwerem”. Obrazy z internetu są dekodowane w izolowanym `es-imgdec`.

## Decyzja
- **Grafiki podstawowe (serwer, automatycznie):** `launchbox_sync` (co 7 dni) pobiera `Metadata.zip`, parsuje XML bez encji zewnętrznych i z limitami (T-58) do `launchbox_index`, dopasowuje gry (platforma, znormalizowany tytuł, dla retro suma lub serial). `media_fetch` pobiera z `images.launchbox-app.com`; dla GOG i Steam także grafiki sklepów. Priorytet domyślny: `manual > gog/steam > launchbox`. Serwer dekoduje w `es-imgdec` i koduje ponownie do wariantów (T-65, T-66).
- **Opisy:** bez zmian (ADR 0012).
- **Klucze API per użytkownik:**
  - użytkownik wpisuje klucz w kliencie; klient wysyła go na serwer (`PUT /me/secrets/{provider}`, `SecretStore`, tylko zapis, flaga „ustawiony”) **i** trzyma kopię w `<root>/data/keys.bin` (DPAPI, zakres użytkownika Windows) wyłącznie do pobierania awaryjnego;
  - konto `admin`: wyszukiwanie po stronie serwera kluczami serwera; klucze serwera nigdy nie trafiają do klienta, więc admin w trybie awaryjnym korzysta tylko z dostawców bez klucza albo z własnego klucza;
  - usunięcie klucza (`DELETE /me/secrets/{provider}`) usuwa też kopię lokalną.
- **Dodatkowe grafiki na żądanie:** `POST /me/games/{id}/media/search` – pobiera serwer (klucze konta albo serwera dla `admin`), wynik do wspólnej puli gry; wybór per konto (`PUT /me/games/{id}/media/{kind}`, `user_media_choice`).
- **Lokalna kopia wszystkich grafik u klienta:**
  - `GET /me/media-plan` zwraca brakujące albo zmienione pozycje dla urządzenia: gra, rodzaj, `sha256`, wariant i źródła w kolejności (`server` zawsze pierwsze, potem zapasowe `steamgriddb`, `launchbox`, `igdb` z identyfikatorem zasobu `ref`, nigdy z dowolnym URL);
  - klient pobiera do `<root>/data/images/` i raportuje `PUT /devices/me/media` (`device_media` na serwerze: co urządzenie ma i skąd);
  - klient nie usuwa grafik według LRU; zmiana wyboru zastępuje plik.
- **Pobieranie awaryjne (tylko gdy serwer niedostępny):**
  - dozwolone wyłącznie dla pozycji z ostatniego planu (zapamiętanego w `client.sqlite`) i wyłącznie z dostawców z wbudowanej listy: SteamGridDB (`www.steamgriddb.com`, `cdn2.steamgriddb.com`), LaunchBox (`images.launchbox-app.com`), IGDB (`api.igdb.com`, `images.igdb.com`); adres składa klient z wbudowanego szablonu i `ref` (walidowany wzorcem), tylko HTTPS z weryfikacją certyfikatu systemowym magazynem CA, bez przekierowań poza listę;
  - klucz użytkownika z `keys.bin` tylko do jego dostawcy, nigdy w logach (redakcja jak T-83);
  - limity: ≤ 16 MB na plik, wymiary z nagłówka ≤ 64 Mpx przed dekodowaniem, ≤ 4 równoległe pobrania, ≤ 600 plików na godzinę;
  - **dekodowanie w `es-imgdec` u klienta:** osobny proces z Job Object (limit pamięci i czasu), ograniczonym tokenem (niski poziom integralności), bez sieci i bez dostępu do `<root>` poza katalogiem wymiany; wynik to ponownie zakodowany WebP wariantu; proces główny nigdy nie dekoduje bajtów z internetu;
  - po powrocie serwera klient raportuje pobrane pozycje (`source` = dostawca); serwer może je zastąpić wersją z własnego potoku przy następnym planie.
- **Rozdzielczości (część 9 pkt 3, okładki używa też Deck):**
  - serwer koduje ponownie i przechowuje: okładki, logo, ikony i hero w wariancie `orig` = oryginał zmniejszony do **≤ 2000 px po dłuższym boku** (nigdy powiększany); tła i zrzuty w `w1920` i `w3840`;
  - klient pobiera do lokalnej kopii: okładki i logo `orig`, tła `w1920` (ustawienie `media.backgrounds_4k` → `w3840`), zrzuty `w1920` na żądanie;
  - **miniatury do siatek i list** (okładka 360×540, logo 360 px szerokości) klient generuje lokalnie z pobranego pliku w `es-imgdec` i trzyma obok (`images.thumb_rel`); siatka całej biblioteki (51 tys., cel 100 tys. gier) czyta tylko miniatury;
  - w trybie awaryjnym te same limity i ta sama ścieżka generowania miniatur.
- **LaunchBox wraca do 1.0** jako źródło grafik i dopasowania; bez importu bazy gier LaunchBox.

## Konsekwencje
- Nowa powierzchnia ataku klienta: parsowanie obrazów z internetu (izolowane w `es-imgdec`), połączenia wychodzące do trzech dostawców, klucze użytkownika na dysku klienta (DPAPI). Opis w THREAT-MODEL, status rewizji.
- Klucze kont na serwerze: wyciek `secrets.bin` ujawnia też klucze domowników (ochrona jak T-82).
- Lokalna kopia wszystkich grafik zajmuje miejsce: ok. 0,95 MB na grę (okładka `orig` ≤ 2000 px ok. 0,4 MB, logo ok. 0,15 MB, tło `w1920` ok. 0,35 MB, miniatury ok. 0,05 MB), czyli ok. 35–45 GiB dla 51 tys. gier i ok. 70–90 GiB dla celu 100 tys.; tła 4K dodatkowo ok. 40 GiB dla 51 tys. (ARCHITECTURE §10).
- Pobieranie awaryjne ujawnia adres IP klienta dostawcom grafik (prywatność, zaakceptowane decyzją).

## Historia zmian
- 2026-11-25: pierwsza wersja (pobieranie tylko przez serwer).
- 2026-11-25 (rewizja, część 7 pkt 5): klucze per użytkownik z kopią lokalną w DPAPI; wszystkie grafiki lokalnie u klienta; plan pobierania i raport urządzenia; pobieranie awaryjne bezpośrednio od dostawcy z dekodowaniem w `es-imgdec` u klienta.
- 2026-11-25 (rewizja, część 9 pkt 3): okładki i logo w oryginale ≤ 2000 px, tła 1920 px (4K opcjonalnie), miniatury generowane lokalnie w `es-imgdec`.
- 2026-12-11 (rewizja, 5b-6): grafiki sklepu GOG pobiera serwer razem z opisami (`GogLibrary::refresh`, po pobraniu gry i w `gog_check`), bez osobnego `media_fetch`. Źródło: publiczne `api.gog.com/v2/games/<id>` (`boxArtImage` → okładka, `backgroundImage`, `logo`, `iconSquare` → ikona) oraz producent, wydawca, tagi i data wydania do `game_meta`. Adresy tylko z `images.gog-statics.com` (osobny klient HTTPS z jednym hostem, 16 MiB), bajty wyłącznie przez `es-imgdec`. Nazwy plików GOG to skróty treści, więc zapisany adres (`gog_media`) oznacza tę samą grafikę i nie jest pobierany drugi raz. Grafika GOG zostaje domyślna, chyba że domyślna jest `manual`. Zrzuty ekranu GOG poza zakresem.
- 2026-12-14 (rewizja, 5e-4, decyzja użytkownika): **bez miniatur z `es-imgdec` u klienta.** Klient pobiera wariant
  `orig` z serwera do `<root>/data/images/<sha256>` (nazwa = identyfikator grafiki), a siatka skaluje go przy
  dekodowaniu (`sourceSize`); okładki GOG mają ok. 342×482 px. Proces klienta dekoduje (Qt, WebP) wyłącznie bajty
  z serwera: ponownie zakodowane w `es-imgdec` serwera (T-66) i sprawdzone z ETag (SHA-256 wariantu). Pobieranie
  awaryjne od dostawców odłożone (osobny krok); wtedy wraca dekodowanie u klienta w `es-imgdec`. `images.thumb_rel`
  zostaje puste. Przy bibliotece rzędu 100 tys. gier do sprawdzenia, czy skalowanie `orig` wystarcza, zanim
  serwer zacznie podawać `w256`/`w512` w planie.
