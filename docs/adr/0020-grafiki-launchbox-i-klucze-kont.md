# ADR 0020: grafiki: LaunchBox, klucze API per użytkownik, lokalna kopia u klienta i pobieranie awaryjne

**Status:** przyjęta (PODSUMOWANIE część 6, część 7 pkt 5 i część 9 pkt 3, 2026-11-25). Rozdzielczości: **przyjęte domyślnie.** Szczegóły planu pobierania i lista dostawców awaryjnych: **decyzja architekta.**


> **Obowiązuje rewizja 2026-12-23 (na końcu, „Zintegrowane grafiki i metadane”).** Zastępuje w tym dokumencie: LaunchBox jako źródło
> grafik, klucze API na serwerze (`/me/secrets`, klucze serwera dla `admin`), wyszukiwanie grafik przez serwer i „pobieranie awaryjne”.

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
- 2026-12-23 (rewizja, decyzja użytkownika): zintegrowane grafiki i metadane, sekcja niżej.

## Rewizja 2026-12-23: zintegrowane grafiki i metadane (Etap 7)

### Podział pracy
- **Klucze API są tylko u klienta** (`<root>/data/keys.bin`, DPAPI). Serwer ich nie dostaje i nie zna. `/me/secrets`, `user_secrets`,
  `/me/games/{id}/media/search` i klucze SteamGridDB/IGDB w sekretach serwera znikają z kontraktu.
- **Klient** identyfikuje grę u dostawcy, szuka, ocenia, pobiera, dekoduje w swoim `es-imgdec` i trzyma pliki w `data/images`.
- **Serwer** trzyma wyłącznie wybór: cel (gra albo `sys:<id>`), rodzaj, statyczna/animowana, dostawca i `ref` zasobu, czy ręczny. Bez
  plików od dostawców. Grafiki sklepu GOG zostają jak dotąd w `MediaStore` serwera.
- Klient bez klucza korzysta z wyboru zapisanego przez inny klient: adres pliku składa z wbudowanego szablonu dostawcy i `ref`
  (wzorzec, lista hostów). Adresu URL podanego przez serwer nie używa.
- Metadane LaunchBox (`Metadata.zip`, bez klucza) indeksuje serwer, bo to jeden plik ok. 110 MB dla całego domu.

### Rodzaje
Trzy przeznaczenia (`cover` = Poster, `hero`, `logo` = Clear Logo) razy statyczna/animowana: sześć niezależnych pozycji. Animowana nie
zastępuje statycznej. `background`, `screenshot`, `icon` zostają. Zrzut ekranu nigdy nie jest zapisywany jako `hero`; może być tylko
zastępczym tłem w widoku. Brak logo = sformatowany tytuł.

### Kolejność domyślna (konfiguracja, nie kod widoków)
| Pozycja | Kolejność |
|---|---|
| Poster | SteamGridDB, iiDB, IGDB, Libretro, ArcadeDB (arcade), TheGamesDB |
| Hero | SteamGridDB, iiDB, IGDB Artwork, TheGamesDB |
| Clear Logo | SteamGridDB, iiDB, ArcadeDB (arcade), TheGamesDB |
| Animowane | SteamGridDB, iiDB, potem statyczna |
| Metadane retro | LaunchBox, iiDB, IGDB |

Automatyczne szukanie pyta iiDB na końcu, po wszystkich pozostałych (decyzja użytkownika 2026-12-24, 7-37): serwis przyjmuje ok. 60 zapytań na minutę. Tabela obowiązuje w przeglądarce grafik.

Gry GOG/PC: grafika i opis sklepu zostają, dopóki użytkownik nie wybierze innych. Wyjątek (decyzja 2026-12-23): logo gry GOG pochodzi domyślnie ze SteamGridDB, gdy gracz ma klucz; logo sklepu zostaje, gdy dostawca go nie ma. Pewność dopasowania gry jest ważniejsza od kolejności
dostawców: wynik poniżej progu nie jest wybierany automatycznie, tylko pokazywany do wyboru.

### Dostawcy: warunki sprawdzone 2026-12-23
| Dostawca | Dostęp | Limit | Przechowywanie i uznanie autorstwa |
|---|---|---|---|
| SteamGridDB | API v2, własny klucz (`Authorization: Bearer`) | niepodany; 429 | **Regulaminu nie udało się odczytać** (strona wymaga JavaScriptu); według wtórnego źródła tylko użytek osobisty i niekomercyjny |
| iiDB | REST v1, własny klucz (`X-API-Key`), paczki do 25 gier | zależny od poziomu konta, nagłówki `X-IIDB-*`, `Retry-After` | regulamin §8 pozwala trzymać pliki zwrócone przez API lokalnie i w serwerze integracji; bez masowego archiwum; widoczne wskazanie źródła z linkiem; metadane CC BY-SA 4.0; klucz nigdy do hosta plików |
| IGDB | Twitch OAuth, własna aplikacja (client id + secret) | 4/s, 8 równoległych, paczka 10 zapytań | FAQ zaleca trzymanie danych u siebie; użytek komercyjny przez partnerstwo |
| Libretro Thumbnails | repozytoria `libretro-thumbnails` na GitHubie, bez klucza (`thumbnails.libretro.com` pusty 2026-12-23) | 60 zapytań o listy na godzinę | brak licencji obrazów; tylko `Named_Boxarts`, `Named_Snaps`, `Named_Titles` |
| ArcadeDB | bez klucza, **jedna gra na zapytanie** (od czerwca 2026) | jedno połączenie na adres IP, dzienne limity pobrań | wymagany podpis źródła; **autor prosi o wiadomość przed użyciem usługi** |
| TheGamesDB | klucz w adresie (API nie daje innej drogi) | miesięczna pula, `remaining_monthly_allowance` | uzupełnienie braków; zatrzymanie przy małej puli; adresy z kluczem nigdy w logach |
| LaunchBox | `Metadata.zip`, ETag, Range | – | tylko opisy i metadane; żadnych grafik ani `images.launchbox-app.com` |

Poza projektem: gamesdatabase.org (regulamin zabrania dostępu programem bez pisemnej zgody, brak API), EmuMovies, ScreenScraper, Skraper, ARRM, pobieranie ze stron WWW. Dostawca, który przestanie być darmowy i publiczny, jest
wyłączany z zapisaną przyczyną, bez nieoficjalnego zamiennika. ArcadeDB zostaje domyślnie wyłączone do czasu wiadomości do autora.

### Mechanizm
- Jeden kontrakt `MediaProvider`: możliwości (rodzaje, animacje, przezroczystość), autoryzacja, wielkość paczki, limit. Osobno: identyfikacja,
  wyszukiwanie, ocena, pobranie. Jeden `MediaResolver` stosuje kolejność i próg. Widoki nie znają dostawców.
- Identyfikacja: najpierw identyfikator Steam/GOG, potem serial, zestaw MAME albo suma, **o ile już są w bazie**, na końcu tytuł z
  platformą. ROM-y nie są liczone sumą tylko dla grafik. Numery części muszą się zgadzać („Part 3” to nie „Part II”).
- Dopasowanie i brak wyniku są pamiętane w `client.sqlite`; brak wygasa. Błąd sieci, zły klucz i limit to nie „brak grafiki”.
- Wybór ręczny nigdy nie jest nadpisywany automatem. Wybór automatyczny jest wspólny dla domu, ręczny należy do konta.
- Kolejka na dostawcę, `Retry-After`, wznowienie po restarcie; statyczne przed animowanymi; pobieranie animowanych można wyłączyć.
- `es-imgdec` trafia też do klienta. Wejście PNG, JPEG, WebP, GIF, APNG rozpoznane po treści, wyjście WebP (także animowany): przezroczystość,
  proporcje, czasy klatek i pętla zachowane, bez powiększania. Limity: bajty, wymiary, liczba klatek, suma pikseli wszystkich klatek.
- Animacja w widoku dla wszystkich widocznych pozycji, po zatrzymaniu przewijania (zmiana użytkownika 2026-12-24).

### Logo platform
Klient pobiera je z ustalonych wersji zestawów Carbon (kolorowe) i Canvas (jednobarwne, rysowane w kolorze marki; tylko platformy, których
nie ma w Carbon) i sprawdza z SHA-256 zapisanym w programie (7-0, 7-7). To jedyne pliki z internetu
rysowane bez `es-imgdec`: ich treść jest znana z góry. Pliki, które gracz sam włożył do `data/logos`, mają pierwszeństwo.

### Konsekwencje
- Klient łączy się na co dzień z dostawcami (wcześniej tylko awaryjnie), więc dostawcy widzą adres IP każdego klienta z włączonym pobieraniem.
- Każde urządzenie pobiera pliki samo; serwer nie rozprowadza cudzych grafik.
- Wyszukiwanie dla nowych gier działa, gdy włączony jest klient z kluczem.

## Dopisek 2026-12-23 (7-11): opisy LaunchBox

- `launchbox_sync` pobiera `Metadata.zip` kawałkami po 8 MB z `If-Range`, rozpakowuje przez `es-extract` i czyta XML strumieniowo, bez DTD i encji zewnętrznych.
- Dopasowanie: platforma z `systems.json` + dokładny klucz tytułu albo nazwy alternatywnej. Pierwszeństwo: nazwa główna, pozycja z opisem, niższy numer.
- Dane trafiają wprost do `descriptions`, `game_meta` i `games.year`; tabela `launchbox_index` była nieużywana i znika w migracji 0024.
- Tekst przechodzi przez tę samą sanityzację co opisy GOG (T-63), pola krótkie mają limity kontraktu API.

## Dopisek 2026-12-23 (7-7c): serie gier

- Serie rozpoznaje klient: kolekcje IGDB i ich związki (klucz gracza) oraz świat i marka z Wikidaty (`query-next.wikidata.org`, dane CC0,
  bez klucza, POST; limit usługi 60 s na zapytanie, limit liczby zapytań zapowiedziany na styczeń 2027). Serwer trzyma tylko wynik.
- Do Wikidaty trafiają identyfikatory gier z IGDB i numery Steam, do IGDB tytuły i numery sklepów; nigdy ścieżki ani nazwa konta.
- Dopasowanie po numerze sklepu albo po dokładnym tytule lub innej nazwie z IGDB z platformą; ROM-y nie są liczone sumą.
- „Multiquery” IGDB po cichu pomija `search`, dlatego dokładne nazwy idą jedną listą, a wyszukiwarka dostaje resztę po jednym tytule.

## Dopisek 2026-12-28 (8-53): iiDB tylko z własnym kluczem

- Wybór z serwera to tylko dostawca i `ref`. Plik iiDB pobiera wyłącznie gracz z własnym kluczem, który iiDB przyjmuje (`me/access`, wynik ważny 10 minut).
- Bez klucza wybór zostaje, a widoczna jest grafika automatyczna.
- LaunchBox: tylko opisy z `Metadata.zip`, bez grafik (decyzja użytkownika).

## Dopisek 2026-12-28 (8-56): IGDB także na serwerze

Zmienia zasadę „klucze API są tylko u klienta” dla jednego dostawcy, decyzją użytkownika.

- Klucz IGDB można wpisać raz w panelu serwera. Serwer sam rozpoznaje serie i daty premier gier, które ma, i zapisuje wynik jako wspólny; dostają go także gracze bez własnego klucza.
- IGDB pozwala przechowywać dane u siebie i podawać je użytkownikom (FAQ API). Klucz serwera nie trafia do klienta ani do odpowiedzi API.
- Klucz IGDB gracza działa dalej dla gier, których serwer jeszcze nie sprawdził, i gier ze Steama. Rozpoznane wcześniej serie zostają, poprawka gracza wygrywa jak dotąd.
- Reguły dopasowania są jedne: `libs/catalog`. Limit 4 zapytania na sekundę obejmuje cały proces.
- Do IGDB idą tytuły i numery sklepów, do Wikidaty identyfikatory gier z IGDB. Nigdy ścieżki ani nazwy kont.
- Gry ze Steama (8-58): serwer nie zna biblioteki Steam gracza, więc klient podaje numery i tytuły zainstalowanych gier. Serwer pamięta je bez nazwy konta, a wynik oddaje tylko w odpowiedzi na pytanie o te gry.
- Opisy (8-59): gra bez opisu z innego źródła dostaje angielski opis z IGDB, z podpisem „Dane: IGDB.com”. Opis GOG, Steam i LaunchBox ma pierwszeństwo, także gdy pojawi się później.
- Okładki (8-60): ROM bez okładki na serwerze i bez wspólnej grafiki od dostawcy (poza iiDB) dostaje okładkę z IGDB, z podpisem „Okładka: IGDB.com”. Serwer pobiera plik bez klucza z `images.igdb.com` i dekoduje go w `es-imgdec`. Okładka ustępuje wyborowi gracza i grafice znalezionej jego kluczem.

## Dopisek 2026-12-28 (8-64, 8-65): te same klucze na komputerach gracza

Zmienia zasadę „klucze API są tylko u klienta”: gracz może włączyć przenoszenie ich między swoimi komputerami. Domyślnie wyłączone.

- Serwer trzyma jedną zaszyfrowaną paczkę na konto (`user_secret_vaults`). Szyfruje i otwiera ją wyłącznie klient. Serwer nie zna treści ani kodu odzyskiwania i nie umie ich odtworzyć.
- Paczka obejmuje tylko klucze SteamGridDB, iiDB, IGDB i TheGamesDB. RetroAchievements, PIN, dane urządzenia i logowania zostają na komputerze.
- Nowy komputer potrzebuje kodu odzyskiwania raz. Zgubiony kod zastępuje się nowym na komputerze, który ma klucze.
- Zmiany z kilku komputerów łączą się według ostatniej wspólnej wersji. Przy sprzecznych zmianach tego samego klucza wybiera gracz.
- Starszy serwer: klucze działają lokalnie jak dotąd, bez wysyłania w innej postaci.
- Pliki SteamGridDB i TheGamesDB, tak jak iiDB, pobiera tylko gracz z własnym kluczem do serwisu. To zastępuje zdanie „Klient bez klucza korzysta z wyboru zapisanego przez inny klient”.

## Dopisek 2026-12-29 (8-83, 8-84): IGDB tylko na serwerze

Zastępuje zdania o kluczu IGDB gracza w dopiskach z 8-56 i 8-65, decyzją użytkownika.

- IGDB pyta wyłącznie serwer, jednym kluczem z panelu i jednym limitem. Klient nie łączy się z `api.igdb.com` ani `id.twitch.tv`.
- Klucz IGDB zapisany w kliencie jest usuwany przy starcie, a z paczki kluczy przy pierwszym uzgodnieniu. Nazwa zostaje na liście dozwolonych, bo starsze paczki muszą się otworzyć.
- Tła (8-83): gra bez tła z innego źródła dostaje tło z IGDB, na tych samych zasadach co okładka.
- Wybrane wcześniej grafiki z IGDB zostają. Klient pobiera je jak dotąd z `images.igdb.com`, bez klucza.
- Klient rozpoznaje sam tylko gry ze Steama i tylko w Wikidacie, do której trafiają numery Steam. Wynik jest pomocniczy: odpowiedź serwera ma pierwszeństwo.
