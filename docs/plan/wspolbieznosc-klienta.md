# Współbieżność klienta: ustalenia i naprawa

Dokument roboczy do audytu współbieżności z 2026-12-25 (CORE-01…11). Kroki: 8-33, 8-35, 8-36.

## Wątki

| Wątek | Przed 8-33 | Po 8-36 |
|---|---|---|
| GUI | ekran, modele | bez zmian |
| Poleceń (`ClientCore`) | polecenia, sieć, instalacja, czas gry | polecenia, stan, lokalna baza |
| Zadań | nie było | instalacja, gra, usuwanie, zmiana zapisów, rejestracja; po jednym |
| Sieci gracza | nie było | strona gry, wybór wersji, emulatora i grafiki, lista zapisów, sprawdzanie kluczy, urządzenia |
| Sieci w tle | nie było | biblioteka, zdarzenia, kolekcje, ustawienia, grafiki, serie, brakujące środowiska, nowa wersja programu |

Wątki poleceń, zadań i oba wątki sieci mają własne połączenia z bazą klienta (SQLite WAL). Transakcje nie obejmują zapytań do serwera. Wspólna jest `Session`, chroniona wewnątrz, więc token odnawia jedno zapytanie naraz.

`ClientCore::Link` to jedno połączenie z serwerem. Po zmianie gracza, ponownej rejestracji albo odłączeniu powstaje nowy, a wyniki starego są pomijane. Zapytanie strony gry ma też numer: liczy się ostatnio otwarta gra.

## Ustalenia

| Nr | Problem | Stan | Rozwiązanie |
|---|---|---|---|
| CORE-01 | długie zadanie zatrzymywało polecenia | naprawione, 8-33 | osobny wątek zadań |
| CORE-02 | kolekcje, serie i ustawienia czekały na serwer | naprawione, 8-36 | zapis lokalny od razu, wysyłka w tle |
| CORE-03 | „do wysłania” znikało mimo nowszej zmiany | naprawione, 8-36 | oznaczenie znika tylko dla wysłanej wartości |
| CORE-04 | czas trwania gry zatrzymywał polecenia | naprawione, 8-33 | gra jest zadaniem w osobnym wątku |
| CORE-05 | odpowiedź o jednej grze trafiała na stronę innej | naprawione, 8-35 i 8-36 | identyfikator gry i numer zapytania |
| CORE-06 | drugie kliknięcie tworzyło drugie zadanie | naprawione, 8-35 | jedno zadanie na grę |
| CORE-07 | nieudane wczytanie strony gry bez błędu | naprawione, 8-35 | błąd i „Spróbuj ponownie” |
| CORE-08 | ponowne łączenie i grafiki blokowały polecenia | naprawione, 8-36 | wątek sieci w tle, `Link` |
| CORE-09 | przebudowa listy przy dużej bibliotece | zmierzone w 8-33 | biblioteka 34 tys. gier: lista 111 ms, drzewo serii w tle |
| CORE-10 | szybkie kliknięcia liczyły się od starego stanu | naprawione, 8-35 | liczą się od ostatniego wyboru |
| CORE-11 | brak testów z wolną siecią | naprawione, 8-36 | test opisany niżej |

## Testy

- `tests/qml/test_client_core.cpp`, „8-36”: prawdziwy serwer za pośrednikiem, który opóźnia każdą porcję odpowiedzi o 400 ms. Sprawdza, że żadne polecenie nie zatrzymuje wątku na czas odpowiedzi, że zmiana zrobiona w czasie wysyłki trafia na serwer oraz że zakończona sesja nie przysyła już wyników.
- „8-33”: polecenia w czasie zadania, kolejka i zamknięcie programu w trakcie.
- `tests/qml/tst_actions.qml`: spóźniona odpowiedź, błąd strony gry, potwierdzenia.

## Czego nie sprawdzono

- Pomiar p95 i p99 na prawdziwej, wolnej sieci. Przed zmianą log pokazywał 131 zatrzymań dłuższych niż 200 ms; porównanie wymaga dłuższego używania nowej wersji.
- Biblioteki 50 i 100 tys. gier.
- Ręczne przejście na pulpicie, w TV z padem i w Decku podczas instalacji.

## Znane ograniczenia

- Zadania idą po jednym: instalacja drugiej gry czeka na pierwszą.
- Zamknięcie programu czeka na zapytanie w toku, najwyżej do jego limitu czasu.
- Zapytania jednego wątku sieci idą po kolei, więc przy wolnym serwerze strona gry może czekać na poprzednie zapytanie gracza.
