# ADR 0008: motywy jako dane

**Status:** **odłożone** (O-4, 2026-11-25). W 1.0 tylko miejsce w kodzie (placeholder).

## Decyzja dla 1.0
- Klient ma **jeden wbudowany motyw** (w zasobach `es_ui`) i interfejs `ThemeManager` (`current()`, `tokens()`, sygnał zmiany), przez który QML czyta kolory, typografię, odstępy i czasy animacji.
- **Bez paczek z serwera:** sieciowe API nie ma tras motywów, panel lokalny nie ma wgrywania motywów, serwer nie trzyma katalogu `themes/`, klient nie trzyma motywów w `client.sqlite`.
- **Bez czcionek z motywów:** czcionki tylko wbudowane w klienta (O-5).
- Profil (pulpit/TV) i motyw pozostają osobnymi osiami; motyw nie zmienia nawigacji ani fokusu.

## Zasady na później (bez zmian w 1.0)
Gdy motywy wrócą, obowiązuje dotychczasowy kierunek: paczka to wyłącznie dane (`theme.json` + obrazy), **nigdy QML, JS ani skrypty**; obrazy ponownie kodowane przez serwer (T-66); ścieżki tylko względne, schematy URL odrzucane (T-67); zakresy wartości tokenów (T-69); czcionki dopiero z sanityzatorem (T-68); wgrywanie tylko z panelu lokalnego (T-70). Wymaga nowego ADR.

## Konsekwencje
`ThemeManager` z jednym motywem pozwala dodać motywy bez zmiany QML widoków. Ryzyka T-66 (dla motywów), T-67–T-70 w 1.0 nie występują.

## Historia zmian
- 2026-11-25: pierwsza wersja (motywy jako dane z serwera, D14).
- 2026-11-25 (rewizja): odłożone (O-4); placeholder z jednym wbudowanym motywem; usunięte trasy motywów i tabele.
