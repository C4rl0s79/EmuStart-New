# EmuStart — identyfikacja wizualna

Stan: zatwierdzona przez użytkownika 2026-11-30. Źródło prawdy dla kolorów, typografii, logo, tonu i grafik.
Tokeny w `assets/design-tokens.json` i `assets/design-tokens.css` są pisane ręcznie według tej strony; przy zmianie
koloru zmień wszystkie trzy pliki w jednym commicie.

## 1. Osobowość marki

**EmuStart to akcja salonu gier arcade i radość z grania.** Wrzucasz żeton, wciskasz start i grasz — bez konfiguracji,
bez czekania. Marka ma energię automatu, ale spokojne, ciepłe barwy: nie krzyczy neonem, tylko zaprasza.

| Jest | Nie jest |
|---|---|
| radosna, dynamiczna, „jeszcze jedna runda” | korporacyjna, „prezentacja dla zarządu” |
| ciepła i stonowana (barwy lasu nocą) | neonowa, przesycona, różowo-fioletowa |
| czytelna z kanapy, na TV i z padem | drobna, gęsta, pisana dla myszy |
| nasza własna | kopia postaci, logo albo automatów z prawdziwych gier |

## 2. Paleta „Las nocą”

Las jest **wyłącznie źródłem kolorów**. Drzewa, paprocie, mech ani polany nie pojawiają się na grafikach.

### Tła i powierzchnie

| Nazwa | Hex | Rola |
|---|---|---|
| Noc leśna | #0E1712 | tło główne |
| Igliwie | #17261C | karty, panele, tło ikon |
| Sosna | #24402E | obramowania, cień napisu, powierzchnie podniesione |

### Zielenie

| Nazwa | Hex | Rola |
|---|---|---|
| Mech | #5E8C3F | przyciski drugorzędne, obrysy znaku |
| Paproć | #9CC26A | akcenty pikselowe, linie ruchu, nagłówki sekcji |

### Akcenty akcji

| Nazwa | Hex | Rola |
|---|---|---|
| Świetlik | #F2C14E | główne wezwanie do działania („Graj”), „START” w logo, kulka joysticka |
| Muchomor | #C8553D | ostrzeżenia, „START” na jasnym tle, duże akcenty |

### Neutralne

| Nazwa | Hex | Rola |
|---|---|---|
| Kora | #7A5534 | rzadki akcent ciepły, tła ilustracji |
| Mgła | #E9EFE4 | tekst na ciemnym tle, jasne tło |
| Szałwia | #A9BCA3 | tekst drugorzędny na ciemnym tle |

### Kontrast (WCAG 2.1)

| Tekst na tle | Kontrast | Użycie |
|---|---|---|
| Mgła na Nocy leśnej | 15,59:1 | każdy tekst |
| Mgła na Igliwiu | 13,48:1 | każdy tekst |
| Mgła na Sośnie | 9,70:1 | każdy tekst |
| Szałwia na Nocy leśnej | 9,05:1 | tekst drugorzędny |
| Paproć na Nocy leśnej | 8,99:1 | każdy tekst |
| Świetlik na Nocy leśnej / Noc na Świetliku | 10,88:1 | każdy tekst, przycisk główny |
| Noc leśna na Mchu | 4,61:1 | przycisk drugorzędny (AA) |
| Mgła na Mchu | 3,38:1 | **tylko duży tekst** (≥ 24 px albo ≥ 18,66 px pogrubiony) |
| Muchomor na Nocy leśnej | 4,19:1 | **tylko duży tekst** i akcenty |
| Mgła na Muchomorze | 3,72:1 | **tylko duży tekst** |
| Muchomor na Mgle | 3,72:1 | **tylko duży tekst** (logo na jasnym tle) |

Kolor nigdy nie jest jedynym nośnikiem informacji (stan zadania ma też ikonę albo tekst).

## 3. Typografia

| Rola | Krój | Licencja | Plik |
|---|---|---|---|
| Logo, nagłówki, przycisk głównej akcji | **Bungee** | SIL OFL 1.1 | `assets/brand/fonts/Bungee-Regular.ttf` |
| Akcenty pikselowe (krótkie etykiety, „PRESS START”) | **Press Start 2P** | SIL OFL 1.1 | `assets/brand/fonts/PressStart2P-Regular.ttf` |
| Tekst ciągły, pozostałe przyciski, wiersze list | systemowy bezszeryfowy (Segoe UI w Windows) | systemowa | — |

- Licencje leżą obok czcionek (`*-OFL.txt`) i muszą być dołączane do każdej dystrybucji.
- Bungee i Press Start 2P tylko wersalikami i krótko (do kilku słów). Press Start 2P nigdy w akapitach.
- Na ekranie jest jeden przycisk w Bungee: główna akcja. Pozostałe są na Sośnie, pogrubionym krojem systemowym.
- Tryb TV przy 1080p: tekst 18 px, podpowiedzi pada 16 px; skala z mniejszej z wartości: szerokość / 1920, wysokość / 1080.
- Opcje i rzadsze czynności to wiersze list (ustawienia z działami, „Więcej…”), nie kolejne przyciski. Wyjątek: strona gry, gdzie wszystkie czynności są przyciskami w zawijanym rzędzie (8-13).
- Bahnschrift i inne czcionki Windows nie są dystrybuowane z programem.

## 4. Logo

Znak: **joystick w akcji** — przechylony drążek z kulką w kolorze Świetlika, podstawa z obrysem Mchu, linie ruchu
w Paproci. Napis: **EMU** + **START** w Bungee.

| Plik | Użycie |
|---|---|
| `assets/brand/emustart-mark.svg` | sam znak na ciemnym tle |
| `assets/brand/emustart-mark-light.svg` | sam znak na jasnym tle (drążek w Sośnie) |
| `assets/brand/emustart-app-icon.svg` | ikona aplikacji (znak na kafelku Igliwia) |
| `assets/brand/emustart-logo-dark.png` | znak + napis na ciemnym tle (Mgła + Świetlik, cień Sosny) |
| `assets/brand/emustart-logo-light.png` | znak + napis na jasnym tle (Noc + Muchomor, cień Paproci) |
| `assets/brand/readme-banner.png` | baner README |

Zasady:
- Pole ochronne wokół logo: co najmniej szerokość kulki joysticka.
- Minimalny rozmiar znaku: 16 px (ikona), napisu: 24 px wysokości.
- Nie zmieniaj kolorów poza dwiema wersjami, nie obracaj, nie rozciągaj, nie dodawaj efektów (blask, gradient tła).
- Napis z logo jest renderowany z Bungee do PNG. Wersja wektorowa z napisem zamienionym na krzywe wymaga
  `fontTools` i zostaje do zrobienia, gdy będzie potrzebna (instalator, strona).

### Ikony

Ikony sekcji (`assets/brand/icons/*.svg`) dzielą styl ze znakiem: kafelek Igliwia z zaokrągleniem 12/48,
proste kształty, obrys 2–3 px, kolory tylko z palety. Siatka 48 × 48.

## 5. Ton komunikatów

Krótko i z energią, jak automat. Mów do gracza, nie o systemie.

| Zamiast | Pisz |
|---|---|
| „Pobieranie zostało zakończone pomyślnie.” | „Gra gotowa!” |
| „Czy chcesz uruchomić ponownie?” | „Jeszcze jedna runda?” |
| „Wystąpił błąd połączenia z serwerem.” | „Serwer nie odpowiada. Spróbuję ponownie za 30 s.” |

- Błędy: co się stało i co dalej, bez żartów.
- Liczby i stany zawsze konkretne („3 z 12 plików”, „zostało 4 min”).
- Polski interfejs; angielskie hasła arcade („PRESS START”, „READY? GO!”) tylko jako ozdobniki, nigdy jako jedyna
  informacja.

## 6. Grafiki (ComfyUI)

Grafiki generujemy lokalnie w ComfyUI (SDXL `Juggernaut-XI-byRunDiffusion`, `dpmpp_2m_sde` / `karras`, 30 kroków,
CFG 5, 1344 × 768). Zatwierdzona grafika nagłówkowa: `assets/brand/hero-salon.png` (prompt niżej, seed 8801).

Wnioski z wyboru (2026-11-30):
- Działa: wnętrze salonu automatów, rzędy automatów w zieleni i złocie, ciepłe światło, lekka mgiełka.
- Nie działa: las na grafikach (las to tylko paleta), neon magenta i cyjan (za krzykliwe), zbliżenia paneli
  sterowania (model nie oddaje prawdziwego panelu — wychodzą zabawki albo zmyślone napisy). Detale arcade rysujemy
  jako ikony SVG.
- Każdą grafikę sprawdź przed użyciem: zmyślone napisy, logo i postacie z prawdziwych gier → do odrzucenia albo
  zasłonięcia.

### Szablon promptu

```
Prompt: interior of a lively retro arcade hall at night, [SCENA], unbranded arcade cabinets painted deep pine
green and moss green with warm golden trim, screens glowing with warm firefly yellow light, a few muted brick red
accent lights, light haze in the air, dark green walls, dim warm lighting, joyful energetic atmosphere, cinematic,
high detail, color palette of deep green, moss, warm yellow, muted red

Negative: fluorescent tubes, cold white light, office, trees, forest, plants, nature, text, letters, words, logo,
brand names, signs, characters, people, faces, neon pink, magenta, purple, blue, cyan, oversaturated, low quality,
blurry, watermark
```

Tekst i logo nakładamy zawsze w HTML/QML (Bungee, Press Start 2P), nigdy przez model.

Tło ekranów bez własnej grafiki (2026-12-23): `assets/brand/hall-backdrop.jpg`, prompt z szablonu, seed 7102, [SCENA] = `long row of
cabinets receding into the distance seen from a low angle, reflections on a polished dark floor, wide dark empty space
in the center`. Rozmyte (Gauss 7 px) i przyciemnione, więc zmyślonych napisów modelu nie da się przeczytać.

Loga kategorii (2026-12-29): `assets/brand/category-*.png`, wysokość 300 px, tło przezroczyste. Format jak loga platform: rysunek i obok nazwa
kategorii. Rysunki to ilustracje opisane niżej, „Ulubione” mają gwiazdę. Napis Bungee, złoty z ciemnozieloną obwódką; materiał liter z ComfyUI
(img2img, seed 83, siła 0,55), a kształt liter z czcionki, więc napis jest zawsze poprawny. Zastąpiły pliki `platform-all`, `-series`, `-pc`,
`-console`, `-computer` i `-arcade`.

Ilustracje platform bez logo (2026-12-23): `assets/brand/platform-gog.png` i `platform-all.png`, 1152 × 896, seed 8101, tło wycięte,
zmyślone napisy zasłonięte. Prompt = [PRZEDMIOT] + `, single centered object, whole object visible with margin around it, isolated on a pure
solid black background, product render, painted deep pine green and moss green with warm golden trim, screen glowing with warm firefly yellow
light, soft rim light, cinematic, high detail, unbranded`.
- GOG: `retro 1990s desktop gaming computer with a beige-green tower, CRT monitor, keyboard and joystick`
- Wszystkie: `group of three classic video game machines side by side, an arcade cabinet, a home console with gamepad and a CRT computer`
- Serie (seed 8102, wejdzie z widokiem serii): `row of four matching video game boxes standing on a small shelf like a book series, blank covers in
  green and gold, a gamepad leaning in front`
- Kategorie (2026-12-25, `platform-pc.png`, `-console`, `-computer`, `-arcade`; seed 8101, komputer 8102):
  `modern gaming desktop PC tower with a glass side panel and glowing yellow fans, next to a wide flat screen monitor, keyboard and mouse`;
  `classic home video game console with a cartridge slot and two wired gamepads lying in front of it`;
  `1980s home computer with a built in keyboard in one wedge shaped case, a small CRT monitor standing on top, a joystick and a floppy disk
  drive beside it`; `one upright arcade cabinet with a big screen, two joysticks and rows of round buttons, three quarter view`
