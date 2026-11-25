# ADR 0011: brak migracji danych użytkownika

**Status:** przyjęta (D4, 2026-11-25).

## Decyzja
- **Bez migracji starych danych:** nie migrujemy `library.sqlite`, `config.json`, prefs Lumena, `index-cache.json`, profili ani zainstalowanych gier. Żadnego kodu `LEGACY`.
- **Import GogGui to nie migracja:** jednorazowo przenosi treść depotów do nowego magazynu (ADR 0001). Nie odczytuje stanu użytkowników.
- **Opcjonalne „przyjęcie istniejącej instalacji”** przez klienta: weryfikacja SHA-256 każdego pliku wobec manifestu bieżącej wersji, brakujące i niezgodne pliki pobierane. Poza zakresem 1.0, chyba że użytkownik zdecyduje inaczej.
- **Później:** kopiowanie stanów RetroArch i kart PCSX2/DuckStation jako osobne narzędzie. Architektura to wspiera przez `save_locations` (ADR 0004).

## Konsekwencje
Zainstalowane gry trzeba pobrać ponownie z serwera (w LAN: ≥ 110 MB/s).
