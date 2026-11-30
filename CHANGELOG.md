# Changelog

Format: [Keep a Changelog](https://keepachangelog.com/pl/1.1.0/). Każda zmiana kodu zaczyna się od planu w sekcji
`[Nieopublikowane]` (co się zmienia i czego zmiana NIE dotyka).

## [Nieopublikowane]

### Plan: identyfikacja wizualna i README (2026-11-30)

Zmienia / dodaje:
- Nazwa: „Lumen” był tylko placeholderem (koliduje z Lumen w Unreal Engine). Decyzja użytkownika: wszędzie
  **EmuStart** — klient „EmuStart”, serwer „EmuStart Server”, panel „EmuStart Admin”. Zmiana w
  `docs/SPECIFICATION.md` §10; dokumenty `docs/etap0/` i ADR 0011 opisują stary produkt Lumen z EmustartNXT i zostają.
- Identyfikacja wizualna: `docs/brand-guidelines.md` (paleta z kontrastami WCAG, typografia, logo, ton, zasady grafik
  i szablon promptów ComfyUI), logo w SVG (`assets/brand/`), tokeny (`assets/design-tokens.json`, `.css`).
- Kierunek (decyzje użytkownika 2026-11-30): akcja salonu gier arcade i radość z grania; paleta „Las nocą” (las tylko
  jako źródło kolorów, nie motyw grafik); znak: joystick w akcji; czcionki Bungee i Press Start 2P (SIL OFL,
  dołączone z licencją w `assets/brand/fonts/`).
- Grafiki z ComfyUI (lokalnie, SDXL Juggernaut XI): tylko grafika nagłówkowa (salon automatów w barwach palety).
  Zdjęcia paneli sterowania odrzucone (model nie oddaje prawdziwego panelu); sekcje README dostają ikony SVG w stylu znaku.
- `README.md` zgodny z identyfikacją; baner README renderowany z HTML (logo, napis, grafika) do PNG.

Czego NIE dotyka: kodu C++, CMake, CI, kontraktów API i schematów baz; starych repozytoriów.

### Plan: Etap 2 — repozytorium i szkielet (2026-11-25) — scalone do `main` (PR #1)

Źródło: `docs/plan/ETAPY.md` (wiersz „2. Repo i szkielet”), `docs/ARCHITECTURE.md` §7–9, ADR 0009 i 0013,
`docs/spec/enums.md`, `docs/security/THREAT-MODEL.md` §4 (Etap 2).

Zmienia / dodaje:
- Build: `CMakeLists.txt`, `CMakePresets.json` (Windows MSVC + Ninja, Linux GCC/Clang; osobne katalogi build per
  preset), `vcpkg.json` z `builtin-baseline`, `vcpkg-configuration.json`, `cmake/` (ostrzeżenia jako błędy,
  sanitizery na Linux, `es_add_library`), `.clang-format`, `.clang-tidy`, `.gitattributes` (LF), `.gitignore`.
- Biblioteki z testami (Catch2 v3, etykieta `fast`):
  - `libs/common` — `es_common`: `Result`, kody błędów, `safe_rel` / `safe_join`, case folding, redakcja sekretów
    w logach;
  - `libs/crypto` — `es_crypto`: SHA-256, SHA-1, MD5, CRC32 (strumieniowo), Ed25519 (weryfikacja), porównanie w
    stałym czasie, losowe tokeny;
  - `libs/api` — `es_api`: enumy z `docs/spec/enums.md` jako X-macro (nazwy, `to_string`, `parse`, `static_assert`).
- Stuby targetów: `es-server`, `es-admin`, `es-client` (okno QML; budowany tylko gdy jest Qt 6), `es-launcher`,
  `es-extract`, `es-imgdec`.
- Testy szybkie: wektory skrótów (NIST, RFC 8032), `PathSafety` (przypadki z GogGui `depot_archive` i
  `test_security.py:67–72`), round-trip enumów, zgodność enumów z `docs/api/openapi.yaml`, redakcja z „kanarkami”.
- CI: `.github/workflows/ci.yml` (akcje przypięte do SHA, `permissions: contents: read`, Windows + Linux dla bibliotek
  i serwera, Windows z Qt z `install-qt-action` dla klienta i testu dymnego okna QML, clang-format, clang-tidy, binary
  cache vcpkg zapisywany tylko z `main`).

Uzupełnienie po bramkach (security-reviewer, test-engineer, 2026-11-25): skan sekretów (gitleaks) w `ci.yml` i lint
zakazujący `memcmp`/`==` na sekretach poza `ct_equal` (THREAT-MODEL R2-03, R2-05); poprawki `redact` (klucze po `-`/`.`,
camelCase, JSON w łańcuchu, hasło z `@` w URL, tabulator po `Bearer`, samotny CR, bloki PEM), ucieczka danych
niezaufanych w komunikatach `safe_rel`, jawne sprawdzenie `S < L` w Ed25519, limit `random_token`, `persist-credentials:
false` i instalacja narzędzi z hashami w CI, ścisłe reguły `tools/check_workflows.py`, wymagany Python w CI.

Poprawki po pierwszym przebiegu CI (run 45632759517, 2026-11-27): Clang 18.1.3 z libstdc++ GCC 13 na `ubuntu-24.04`
nie udostępnia `std::expected` → zadania Clang, ASan/UBSan i clang-tidy kompilują Clangiem 19 z apt; `Qt6::QuickTest`
niewidoczny w `tests/qml` (targety z `find_package` w `client/` są lokalne dla katalogu) → `find_package` także w
`tests/qml`; gitleaks zgłaszał kanarki z testów redakcji → `.gitleaks.toml` z allowlistą tylko dla tych plików.

Decyzja użytkownika (2026-11-27): **tylko Windows** (serwer, `es-admin` i klient). Usunięte presety i zadania CI
Linux (GCC, Clang, Clang ASan/UBSan, clang-tidy na Linuksie); w zamian zadanie Windows z ASan MSVC
(`/fsanitize=address`, preset `ci-windows-msvc-asan`) i clang-tidy na Windows (compile_commands z MSVC, preset
`ci-windows-tidy`). Sprawdzenie formatowania i gitleaks zostają na runnerach Ubuntu (narzędzia CI, nie budują programu).

Czego NIE dotyka: logiki serwera i klienta (Etapy 3–4), formatu EsManifest i `es_manifest` (Etap 3), schematów baz,
dokumentów w `docs/` poza ewentualną poprawką odnośników, starych repozytoriów EmustartNXT i GogGui.

Lokalnie: Visual Studio Build Tools 2026 (MSVC, CMake, Ninja, vcpkg, clang-format, clang-tidy). Qt 6 lokalnie jeszcze
nie ma, więc klient i test QML działają na razie tylko w CI.
