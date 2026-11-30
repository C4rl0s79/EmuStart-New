# ADR 0009: Qt z instalatora, reszta z vcpkg, Catch2 v3 i Qt Quick Test

**Status:** Qt z instalatora: przyjęta (D8). Qt 6.8 LTS, Catch2 v3 + Qt Quick Test (D12): **przyjęte domyślnie, do potwierdzenia.**

## Decyzja
- **Qt:**
  - Qt 6.8 LTS (moduły: Quick, QuickControls2, ImageFormats, Svg, ShaderTools);
  - lokalnie z instalatora (`CMAKE_PREFIX_PATH` w `CMakeUserPresets.json`, poza repozytorium), w CI z `jurplel/install-qt-action` z cache;
  - w Etapie 2 sprawdzić, czy jest nowsza wersja LTS.
- **Pozostałe zależności:** z vcpkg w trybie manifestu, z przypiętym baseline i binary cache w Actions.
- **Testy:** Catch2 v3 (etykiety `[fast]`, `[full]` → CTest `-L fast` / `-L full`) i Qt Quick Test dla QML.

## Konsekwencje
Wersja Qt jest przypięta w dwóch miejscach (presety i workflow), a zgodność pilnuje test w CI. Build serwera nie zależy od Qt.

## Historia zmian
- 2026-11-27: decyzja użytkownika „tylko Windows” (zastępuje domyślną D13 „Windows główny, Linux budowany w CI”). CI buduje
  wyłącznie na Windows (MSVC Release, ASan MSVC, clang-tidy na `compile_commands.json`, klient z Qt); presety i zadania
  Linux usunięte.
