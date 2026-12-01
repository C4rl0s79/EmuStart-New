# ADR 0003: SHA-256, EsManifest i pakiety adresowane treścią

**Status:** przyjęta (spec §2, §13; O-3 z 2026-11-25). Zrewidowana 2026-11-25.

## Kontekst
GOG identyfikuje chunki przez MD5 skompresowanego, a SHA-256 pliku nie zawsze jest dostępny. W GogGui i w archiwum SHA-256 nie ma wcale (AUDYT-GOGGUI §9). Emulacja i aktualizacja klienta wymagają tych samych mechanizmów pobierania i aktualizacji.

## Decyzja
- **Format:** własny format EsIndex v1 + EsManifest v1 (`docs/spec/es-manifest-v1.md`); kanoniczny JSON, `sha256` z kanonicznych bajtów.
- **Chunk:**
  - tożsamość = SHA-256 treści po dekompresji;
  - transport i magazyn w postaci skompresowanej (`zlib`) albo surowej (`none`);
  - MD5 GOG (`md5c`) jest tylko kluczem wyszukiwania na serwerze i nie trafia do klienta.
- **Plik:** `sha256` pliku zawsze w manifeście.
- **Pakiety:**
  - wszystkie instalowalne treści są pakietami jednego modelu (`PackageKind`), w tym program klienta (`client_app`, ADR 0015);
  - wersja pakietu ma stany `staging → current → retiring → retired`; `revoke now` przenosi wersję od razu do `retired` (T-86);
  - przynależność chunka do wersji jest w posortowanym pliku `chunksets/<version>.bin` (wyszukiwanie binarne; koncepcja ChunkSet). **Decyzja po benchmarku z Etapu 3 (2026-12-01): plik ChunkSet zostaje, tabela SQLite nie jest potrzebna** (wyniki w historii zmian). Plik jest czytany do pamięci (32 MB na 1 mln chunków); mmap dopiero, gdy pomiar pamięci serwera przy pełnym magazynie przekroczy budżet 512 MB (ARCHITECTURE §10).
- **Emulacja:** ROM-y i emulatory dzielone przez serwer na chunki 1 MiB. Kompresja zlib tylko wtedy, gdy zysk ≥ 5%.
- **Podpis indeksów (O-3, wariant b):** w 1.0 indeksy **nie są podpisywane**. EsIndex v1 ma zarezerwowane, opcjonalne pole `signature` (obiekt). Serwer 1.0 go nie zapisuje, a klient 1.0 ignoruje je, jeśli wystąpi, i nie wlicza go do weryfikacji. Korzeniem zaufania pozostaje serwer (THREAT-MODEL §0 pkt 2); model zaufania jest taki sam jak w starym systemie. Podpis kluczem trzymanym poza serwerem może dojść w 1.x bez zmiany wersji formatu, bo pole już istnieje; zawartość pola zdefiniuje wtedy osobny ADR.
- **Wyjątek: program klienta** jest podpisany Ed25519 niezależnie od indeksu (ADR 0015), bo jego podmiana działa na wszystkich klientach i przed jakąkolwiek inną kontrolą.

## Konsekwencje
- Jeden mechanizm pobierania, weryfikacji, diffu i aktualizacji dla wszystkich treści.
- Format jest zamrożony po Etapie 3; zmiana oznacza `version: 2` bez zgodności wstecznej.
- Małe pliki GOG mają w manifeście własne chunki (prosty klient), ale serwer nie trzyma ich jako osobnych plików: serwuje je jako wycinki kontenera SFC (rewizja 2026-11-30, ADR 0016).
- Kompromitacja serwera albo jego klucza TLS daje kontrolę nad kodem gier i emulatorów na klientach. Ryzyko przyjęte decyzją O-3.

## Historia zmian
- 2026-11-25: pierwsza wersja.
- 2026-11-25 (rewizja): zarezerwowane pole `signature` w EsIndex v1, bez podpisu w 1.0 (O-3); rodzaj `client_app`; `revoke now`.
- 2026-12-01 (Etap 3e, benchmark `[budget]` w `server/infra/tests/test_perf.cpp`, Release, komputer deweloperski): 1 mln chunków — ChunkSet: zapis 221 ms, otwarcie ze sprawdzeniem SHA-256 i porządku 48 ms, 1 mln wyszukiwań (połowa trafień) 341 ms; tabela `version_chunks(version_id, sha256) WITHOUT ROWID` w pamięci: wstawienie 1302 ms, 1 mln wyszukiwań 1236 ms. ChunkSet jest ok. 3,6× szybszy w wyszukiwaniu i nie powiększa bazy, więc plan B (tabela) odpada.
