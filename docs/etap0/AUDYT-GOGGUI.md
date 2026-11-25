# Etap 0: audyt GogGui (GOG Manager) pod serwer GOG w EmuStart New

> Autor: agent code-explorer, 2026-11-25. Tylko odczyt `D:/GIT/GogGui`, bez `_gog_cache/`, logów, `build/`, `dist/` i wartości tokenów.
> Kontekst: decyzja D1 z `PODSUMOWANIE.md`. Serwer sam loguje się do GOG, pobiera i aktualizuje gry, a istniejące archiwum importuje jednorazowo.
> Graf `graphify-out` jest z commitu `5db68d43`; jego zgodność z HEAD nie została sprawdzona. Ścieżki: `<plik>:<linia>`.

## 1. Mapa systemu

| Moduł | Rola | Dowód |
|---|---|---|
| `app.py` (~7390 wierszy) | monolit: ustawienia, sekrety, skan, kolejka, OAuth, metadane, downloader, instalacja depotów v2, konwersja v1, archiwum, plan aktualizacji, instalator klasyczny, SGDB, `Api` dla pywebview | sekcje: 117 ustawienia, 494 sekrety, 1134 kolejka, 1251 tokeny/OAuth, 1916 downloader, 2705 depot v2, 3868 v1, 4178 `_archive_build`, 4460 plan, 5744 instalacja z archiwum, 6190 klasyczny updater, 7304 `class Api` |
| `depot_archive.py` | format archiwum, bez UI (26); `FORMAT`, `VERSION=1`, stany, fazy (40–62); `DepotArchive` (492) | `safe_rel` 88, `safe_join` 119, `check_chunk_bytes` 181, `manifest_chunks` 195, `diff_manifests` 247, `depot_group_key` 391, `diff_depot_groups` 445, `record_scope_covers` 772 |
| `file_state.py` | MD5 i sygnatury CDN dla extras | `FileState` 26, `_sig` 129 |
| `tests/` | 12 plików testów + `perf_plan.py` | sekcja 6 |
| `assets/index.html`, `plan_view.js` | UI pywebview (HTML/JS) | `app.py:43` |
| `docs/DEPOT_ARCHIVE.md` | kontrakt formatu (import, migracja, usuwanie) | |

**Logika i UI nie są rozdzielone.** `app.py:8` importuje `webview`; `_send_js` (288–296) woła `evaluate_js` z wątków pracy (`_run_thread` 1164). Czyste i testowalne są tylko `depot_archive.py` i `file_state.py`.

**Współbieżność:**
- Kolejka zadań: jeden wątek pracy naraz (1164–1194).
- Plan wszystkich gier: osobny wątek, gry po kolei (5029, 5067, 5074).
- Pule: pobieranie (2665, 3291, 4144, 4361), metadane (4 wątki, 1651), GOG fetch (8, 87), plan (`_plan_workers` 4502–4510: 4 domyślnie, 2 na ścieżce sieciowej, maks. 16).
- Blokady: `_LIB_LOCK` 394, `_SEC_LOCK` 631, `_EXCHANGE_LOCK` 4464, `_PLAN_EPOCH_LOCK` 4773, `_PLAN_EXEC_LOCK` 5087, blokada per nazwa chunka w `_v1_store` (4023), blokada tokenów (2168, 2734).
- `DepotArchive` nie ma własnych blokad; bezpieczeństwo zapewnia `app.py`.

**Magazyny:**

| Co | Gdzie | Uwagi |
|---|---|---|
| Stan aplikacji | `APP_DIR/_gog_cache/` (36) | |
| Biblioteka | `library.pak` (38; zstd, fallback lzma 358–393) | migracja starego `json/` (42, 421) |
| Sekrety i tokeny | `data.json` (629) | sekcja 2.2 |
| Kolejność zakupów, okładki | `purchase_order.json` (1535), `art.json` (41) | |
| `index.sqlite` | (37) | **martwe**: stała i `import sqlite3` (1) nieużywane |
| Instalatory, gry | `<katalog instalacji GOG>` (48), `<katalog GOG> Games` (49) | |
| Archiwum depotów | `<BASE>/_depots` (3737), `exchange/` (4470) | |

## 2. Integracja z GOG

### 2.1 OAuth

- Stałe: `GOG_AUTH_PAGE` (67), `GOG_AUTH_TOKEN_URL` (66), `GOG_REDIRECT` (68, `embed.gog.com/on_login_success?origin=client`), `GOG_CLIENT_ID` (69), **`GOG_CLIENT_SECRET` na stałe w kodzie (70)**. Komentarz 64–65: publiczne dane klienta Galaxy.
- Przepływ ręczny: `gog_login_start` (1381) otwiera przeglądarkę; użytkownik wkleja adres z `code=`; `gog_login_finish` (1393) → `_extract_code` (1366) → `_exchange_code` (1346).
- Wymiana kodu i odświeżanie przez **GET z `client_secret` i `refresh_token` w query string** (1354, 1473).
- Hasło nie jest przechowywane (1273).
- Odświeżanie `_refresh_access_token` (1466), raz przy 401/403 (`_gog_get_json_auth` 1538, `_get_owned_product_ids` 1505, `_authed_json` 2727, `_resolve_downlink` 2161). Zapis: `_write_galaxy_tokens` (1321).

### 2.2 Przechowywanie tokenów

- `data.json` (629), przestrzeń `tokens` (1321–1323), każda przestrzeń szyfrowana osobno (624–628).
- `_secret_seal` (634–649): Windows TPM + AES-GCM (`_seal_hybrid` 661), Windows DPAPI (`_dpapi_protect` 1275); inne systemy: **XOR 0x5A (648–649), czyli maskowanie, nie szyfrowanie**.
- `chmod 0o600` (765), zapis `write_text` (764) **nieatomowy**.
- Migracje: `_migrate_secret_files` (792), `_open_legacy` (797) dla `gog_tokens.json`, `secrets.json`; import z lgogdownloadera przez `wsl bash -c cat` (59, 1251, 1326–1341).

### 2.3 Endpointy

| Endpoint | Miejsce | Auth | Użycie |
|---|---|---|---|
| `auth.gog.com/auth`, `auth.gog.com/token` | 66–67 | client_secret | logowanie, odświeżanie |
| `embed.gog.com/user/data/games` | 62, 1505 | Bearer | posiadane gry, cache 30 min (1491) |
| `embed.gog.com/account/getFilteredProducts?mediaType=1&sortBy=date_purchased&page=N` | 1534, 1562 | Bearer | kolejność zakupów, limit 200 stron |
| `api.gog.com/products/{id}?expand=downloads,expanded_dlcs,description,screenshots,videos,related_products,changelog&locale=en-US` | 82–86, 1611 | brak | pełny produkt z `downloads` |
| `api.gog.com/v2/games/{id}?locale=en-US` | 78 i 1647 (duplikat stałej), 1654 | brak | grafiki, `_links`, tagi, deweloperzy |
| `reviews.gog.com/v1/products/{id}/averageRating?reviewer=verified_owner` | 1628 | brak | ocena |
| `content-system.gog.com/products/{id}/os/{windows\|linux}/builds?generation=2` | 92, `_pick_build` 2802 | brak | buildy: pierwszy bez gałęzi (beta pomijane) |
| `content-system.gog.com/products/{id}/secure_link?_version=2&generation=2&path=/` | 93, 2752 | Bearer | szablon linku CDN, preferowany „fastly” (2758) |
| `content-system.gog.com/dependencies/repository?generation=2`, `…/open_link?…&path=/dependencies/store/` | 96–97, 2832, 2871 | brak | redist |
| `gog-cdn-fastly.gog.com/content-system/v2/meta/<xx>/<yy>/<hash>` | 3129, 2889 | brak | manifest depotu v2 (zlib, 2715) |
| `<secure_link>/<xx>/<yy>/<md5>` | 2777, 2782 | link | chunk zlib, MD5 skompresowanego |
| `downlink` z `files[]` → `{downlink, checksum}` | 1934, 2161, 2201, 2468 | Bearer | extras i instalatory; `checksum` to XML z MD5 |
| CDN `HEAD` (ETag, Last-Modified) | 2493, 6456 | link | ETag traktowany jako MD5 |
| CDN v1 `main.bin` przez Range | 3989–3994 | link | konwersja v1 |
| CDN segmentowy Range | 2286, 2323 | link | pliki ≥ 50 MB (75) |
| obrazy | `_fetch_image` 1665 | brak | limit 40 MB |
| SteamGridDB API v2 | 6714, 6722 | klucz | grafiki |

Wszędzie `User-Agent: Mozilla/5.0`, autoryzacja `Bearer` (1481).

### 2.4 Limity, błędy, retry

- Brak globalnego limitera; limity współbieżności 1–6 połączeń (73), 8 GOG fetch, 4 metadane, 2–16 plan.
- Chunki: 3 próby, `sleep(1 + attempt)`, także przy złym MD5 (2787–2799); v1: 3 próby (4037, 4078).
- Metadane i produkt: bez retry, błąd daje `None` (1611–1638).
- Token: jedno odświeżenie na 401/403. Timeouty 20–60 s. Anulowanie przez `threading.Event` (2788).

### 2.5 Niezweryfikowane wobec GOG

- czy `api.gog.com/products/{id}?expand=downloads` zwraca `downloads` bez tokenu;
- czy ETag CDN zawsze równa się MD5;
- stabilność `reviews.gog.com` i `getFilteredProducts`.

## 3. Pobieranie i archiwum

### 3.1 Format (kontrakt importu)

```
_depots/
  archive.json                          {"format":"goggui-depot-archive","version":1}
  chunks/ab/cd/<md5-skompresowanego>    chunk zlib jak z CDN
  manifests/depot/ab/cd/<id>.json       manifest depotu (JSON po dekompresji)
  manifests/dep/ab/cd/<id>.json         manifest zależności (redist)
  products/<pid>/<build>.meta.json      meta buildu (depots, products, dependencies, installDirectory…)
  products/<pid>/<build>.json           rekord (state: incomplete|complete, scope, collisions…)
  migrations/<pid>.json                 dziennik faz migracji
  exchange/…                            dane pomocnicze, nie importować
```

- `_fan` (138), `chunk_path` (520–523), `_SAFE_ID` (59); nowsza wersja odrzucana (`test_marker_and_newer_version_refused`).
- `strip_secrets` (172), `_SECRET_KEYS` (168), test `test_archive_contains_no_secrets`.
- Rekord zapisywany atomowo (`_atomic_write` 142–152: `fsync`, `os.replace`).
- Fazy `PH_*` (47–54); `committed`, `cleanup`, `cleanup_failed` (`PENDING_CLEANUP` 56) wstrzymują kolejkę.

### 3.2 Chunki: zapis, weryfikacja, deduplikacja

- `has_chunk(md5, size)` (525–531): **tylko stat i rozmiar**; używają go plan i `missing_chunks` (657–666).
- `put_chunk` (533–538) sprawdza MD5, chyba że `verified=True`; `read_chunk` (540–549) MD5 pliku; `read_chunk_plain` (551–559) zlib + MD5.
- `verify_chunks` (668): pełna weryfikacja wielowątkowo.
- `check_chunk_bytes` (181–192): MD5 skompresowanego → zlib → MD5 po dekompresji.
- Chunki adresowane treścią, współdzielone między grami, buildami i zależnościami. `gc` (714–740) usuwa tylko chunki bez odwołań; `_prune_old_builds` (5407), `_archive_gc` (5435); test `SharedObjects`.

### 3.3 Przyrostowość, wznowienie, stare buildy

- Pobierane tylko brakujące chunki (`missing_chunks`).
- Wznowienie instalacji: `_goginstall_state.json` (99), `_read_depot_state` (3069); extras: `.gogpart` (2563–2572); archiwizacja: dziennik `migrations/` (test `test_resume_after_crash_during_download_does_not_refetch`).
- Stare buildy trzymane do zatwierdzenia nowego, potem `_prune_old_builds`.
- `_run_cleanup` (5361) usuwa tylko zamrożoną listę plików.
- `truncate` w `_download_segmented` (2346, 2370, 2431) i `_download_depot_fileset` (3263). Komentarza o zerach na Windows nie ma; problem z ~70 GB (Cyberpunk) z pamięci projektu **niezweryfikowany w kodzie**.

### 3.4 Ryzyko ścieżki w extras

`_download_unit` (2546–2559): `dest = dest_dir / fname`, `fname = _filename_from_url(cdn)` (2196–2198) po `unquote`, **bez `safe_join`**. `safe_join` jest w instalacji depotu (3098, 3244) i `_verify_installed` (5854). `_filename_from` (2187) nie ma wywołań (martwy kod).

## 4. Wykrywanie i plan aktualizacji

- **Brak harmonogramu.** W kodzie jest tylko cache 30 min (1491). Sprawdzanie jest ręczne (`plan_update`, `plan_update_all`, „Aktualizuj wszystko”).
- Nowy build: `_pick_build` (2802) bierze pierwszy build bez gałęzi i porównuje z `build_id` rekordu.
- `diff_manifests` (247) porównuje plik po pliku: rozmiar, MD5 pliku (gdy obie strony mają), kolejność `compressedMd5` chunków, kontener SFC. Grupy depotów po `depot_group_key` (391).
- `_plan_update` (4629–4762):
  - rekord `complete` z tym samym buildem i zakresem → `up_to_date` bez manifestu i bez sprawdzania chunków (4682–4685), zgodnie z realną aktualizacją (4452–4453);
  - nowy build → manifesty (4696) i sprawdzenie każdego chunka (`_plan_stat` 4610–4626, partie po 500);
  - `plan_first_archive_mode` („full”, „dependencies_only”, 4715–4727).
- Limity: 60 s HTTP na grę (4574), 300 s całość (4596).
- Koszt (CHANGELOG 1.7.0, bez sieci): 34 347 chunków Morrowind w 0,7 s; 118 662 chunków 30 gier w 4,4 s.
- `has_chunk` sprawdza obecność, nie integralność.

## 5. Opisy i metadane

- Opisy z `api.gog.com/products/{id}?expand=…description…`, zapisywane surowo (`export_game_meta` 1732).
- **Odwołania „Product Description NNNN” / „Product Feature …”: zero trafień w repo.** Nie są rozpoznawane ani rozwiązywane. Czy surowe dane je zawierają: niezweryfikowane.
- `export_game_meta` (1711–1749) zapisuje do `BASE/<slug>/`: `product_<slug>.json`, `game-details.json` (bez kluczy CD, `_strip_secrets` 1676), `galaxy_<slug>.json` (`_galaxy_summary` 1684), grafiki `icon_`, `logo_`, `boxart_`, `background_`, `titlelogo_`, `iconsquare_` (1695).
- `_SAFE_SLUG` (1650), ID tylko cyfry (1718), zapis atomowy, bez zapisu przy niezmienionej treści (1727).
- `_is_meta_file` (897), `_META_PREFIXES` (893): poprawka regresji „metadane jako pobrane pliki” (`tests/test_scan.py::ScanDownloadedMeta` 47–80).
- W nowym modelu metadane trafiają do bazy serwera, nie do folderów gier.

## 6. Co przenieść

**Koncepcje i algorytmy:**
1. Format v2 (chunk = MD5 skompresowanego, manifest JSON po dekompresji), kontrakt z `DEPOT_ARCHIVE.md`.
2. `diff_manifests` (247), `diff_depot_groups` (445), klucz grupy (391).
3. Plan przed pobieraniem ze stanem i powodem (`up_to_date`, `update`, `first_archive`, `incomplete_archive`, `v1_unavailable`, `skipped`, `error`), priorytet stanów (CHANGELOG 85).
4. `check_chunk_bytes` (181).
5. Zapis atomowy i rekord `complete` dopiero po pełnej weryfikacji.
6. Dziennik faz i sprzątanie tylko zamrożonej listy (`PH_*`, `_run_cleanup`).
7. GC po referencjach (`gc` 714).
8. `safe_rel` (88), `safe_join` (119) z ponownym `resolve()`.
9. Konwersja v1 → v2 (`V1_CHUNK = 1 MiB` 3874; `_v1_manifest_id` = MD5 z `gog-cs-v1:{gid}:{ts}:{name}` 3913), tylko dla gier v1.
10. Limity planu i anulowanie bez zabijania wątków (`_PlanDeadline` 4583, `_fut_wait` 4620).

**Testy do odtworzenia w Catch2** (`tests/test_archive.py`, jeśli nie podano inaczej):

| Obszar | Testy | Fikstura |
|---|---|---|
| Ścieżki | `PathSafety` (763), `test_path_traversal_in_manifest_is_refused` (750) | |
| Integralność chunków | `Format.test_put_chunk_rejects_wrong_bytes` (845), `test_corrupt_download_is_caught_in_memory…` (480), `V1Repair.test_same_size_corrupt_chunk_is_not_trusted` (1118) | bajty w pamięci |
| Diff manifestów | `DiffManifests` (1206–1340), 17 testów | małe JSON-y |
| Grupy depotów | `DiffDepotGroups` (1341–1388) | |
| Współdzielenie | `SharedObjects` (790–832) | |
| Crash i wznowienie | 426, 452, 375, 400 | `_Crash` (12), `World` (32) |
| Plan | `PlanUpdate.test_plan_matches_the_real_update` (1480), `test_same_build_fetches_no_manifest` (1413), `test_new_build_lists_changed_file…` (1423) | `ArchiveTestBase` (114) |
| Plan API | `tests/test_plan_api.py`: `FirstArchiveDependenciesOnly` (333), `IncompleteArchive` (511), `Timeouts` (560), `PlanExecute` (789), `IsolatedExchange` (698) | |
| Pobieranie | `tests/test_depot_download.py`: `DownloadFileset` (39–84) | `_FakeNet` (12) |
| Języki i konflikty | `tests/test_depot_conflicts.py` (`DepotConflicts` 33, `PlayTask` 67, `SetIni` 84), `tests/test_langs.py` | |
| Pliki stanu | `tests/test_file_state.py` (16, 132, 170) | |
| Skan | `tests/test_scan.py::ScanDownloadedMeta` (47–80) | |
| Sprzątanie | `tests/test_orphans.py` (9, 45) | |

Fikstury: `World` (syntetyczny GOG), `ArchiveTestBase`, `_FakeRange` (953), `_FakeNet`. `tests/js/plan_view.test.mjs`: niezweryfikowane.

## 7. Czego nie przenosić

| Element | Powód | Dowód |
|---|---|---|
| UI pywebview, `Api` | UI w Qt/QML | 8, 7304–7370 |
| Instalatory offline, klasyczny updater | tylko depoty | 6190–6570, CHANGELOG `[Unreleased]` E |
| `run_installer`, `launch_game` | logika klienta | 6660, 6587 |
| Łatki | pomijane już teraz | doc §2 |
| Import tokenów z lgogdownloadera | jednorazowa migracja | 59, 1251–1275 |
| `_filename_from`, `index.sqlite`, `import sqlite3` | martwe | 2187, 37, 1 |
| Duplikat stałej v2 API | | 78, 1647 |
| Kolejność zakupów | tylko sortowanie UI | 1533–1610 |
| SteamGridDB i cache okładek | inny moduł | 6710–7020 |
| Zapis metadanych do folderów gier | baza serwera | 1641–1910 |

## 8. Kompatybilność wsteczna i rozbieżności

- Migracje sekretów (792, 797, 39–40), `library.pak` z fallbackiem lzma, stare `json/` (358, 382, 42, 421).
- Konwersja v1 (`contentSystem == 1`, 3891, 4686); rekordy v1 w archiwum to rekordy v2 po konwersji.
- Komentarz 1272 („Linux: 0600”) przemilcza XOR (648).
- CHANGELOG 1.7.0 (75) mówi o 16 wątkach, kod domyślnie używa 4 (2 na sieci).
- `DEPOT_ARCHIVE.md` §4 „chunk ≈ 10 MB na połączenie”: niezweryfikowane.

**Weryfikacja wcześniejszych ustaleń z pamięci projektu:**

| Twierdzenie | Status |
|---|---|
| Chunki zlib, manifesty v2 | potwierdzone (2715, 3128) |
| v1 `main.bin`: Range, 1 MiB, stały ID | potwierdzone (3874, 3913, 3989–3994) |
| Weryfikacja w RAM przed zapisem | potwierdzone w helperach (2793, 181–192); kolejność w `_archive_build` nieprzeczytana w całości |
| ETag = MD5, HEAD dla extras | założenie w kodzie (6456–6462, 2493), zgodność z GOG niezweryfikowana |
| Klucz depotu | potwierdzone (391–400) |
| Redist v1 → `dependencies` v2 | `_v1_redist_manifest` (4164) istnieje, mapowanie nieprzeczytane |
| Truncate zapisuje zera | niezweryfikowane w kodzie |
| Blokada per nazwa chunka | potwierdzone (4023) |
| SMB ~30 chunków/s | niezweryfikowane |
| Regresja metadane jako extras | potwierdzone (897, test_scan.py:47–80) |
| Skrót planu ufał rekordom | poprawka potwierdzona (4721–4728, test 1480) |

## 9. Import istniejącego archiwum

**Czytać:** `archive.json`; `products/<pid>/<build>.json` i `.meta.json` (`scope`, `depots`, `dependencies`, `state`, `verified`, `collisions`, `install_directory`); `manifests/depot|dep/…`; `chunks/…`; `migrations/<pid>.json`. Fazy `committed`, `cleanup`, `cleanup_failed` oznaczają zamrożoną listę do usunięcia i nie wolno ich zignorować. `exchange/` pominąć.

**Przeliczyć:**
- **SHA-256 nie ma ani w kodzie, ani w archiwum.** Trzeba je policzyć przy imporcie dla każdego chunka i pliku.
- Kolejność: MD5 skompresowanego (nazwa) → inflate → MD5 po dekompresji (`check_chunk_bytes`) → SHA-256.
- MD5 plików złożonych z manifestu, jeśli manifest je ma.

**Możliwe niespójności:** rekordy `incomplete`; rekordy `complete` oparte na starym `verified` (import powinien robić pełną weryfikację); `has_chunk` przepuści chunk o złej treści i tym samym rozmiarze; pozostałości `.tmp` i `.gogpart`; chunki usunięte przez GC, na które rekord nadal wskazuje (`missing_chunks`); lokalne ID manifestów v1; `collisions` i `ambiguous_path`.

**Koszt:** rozmiaru archiwum nie ma w kodzie ani w dokumentach. Dane z CHANGELOG: 118 662 chunków dla 30 gier, 568 folderów, 301 pobranych. Import z SHA-256 oznacza pełny odczyt archiwum.

**Weryfikacja po imporcie:** `missing_chunks` (657) i `verify_chunks` (668); odtworzenie pliku i porównanie MD5 z manifestem (`_verify_installed` 5847); test „plan = prawdziwa aktualizacja” jako wzorzec.

## 10. Ryzyka

| Obszar | Ryzyko | Dowód |
|---|---|---|
| Regulamin GOG | automatyczne pobieranie, publiczne dane klienta Galaxy, nieudokumentowane endpointy `content-system` i `embed` | 62–97 |
| Zmiany API GOG | brak testów kontraktowych z prawdziwym GOG | testy na atrapach |
| Sekrety | `client_secret` w kodzie (70), tokeny w query string (1354, 1473), XOR na Linux (648–649), nieatomowy zapis `data.json` (764), możliwy URL w logach wyjątków (niezweryfikowane) | |
| Path traversal | nazwa extras z URL bez `safe_join` (2196–2198, 2558–2559) | |
| Bomby zlib | `zlib.decompress` bez limitu (2721, 2779, 188, 554); brak `max_length` | |
| Wydajność | `has_chunk` tylko stat, 2 wątki na SMB (4510), `truncate` (2346) | |
| Współbieżność | `_OWNED_CACHE` (1488) bez blokady; brak blokad w `DepotArchive` | |
| Monolit | `app.py` ~7390 linii, logika z UI | `GRAPH_REPORT.md` |

## 11. Pytania do użytkownika

1. **Gry v1:** portować konwersję `main.bin` (`app.py:3868–4177`), czy gry tylko-v1 zostają poza zakresem?
2. **SHA-256 przy imporcie:** liczyć dla każdego chunka (pełny odczyt archiwum), czy ufać MD5 od GOG i liczyć SHA-256 tylko dla nowych danych?
3. **Tygodniowe sprawdzanie:** każda gra co tydzień (liczba gier × 2 żądania), czy tylko gry z rekordem starszym niż tydzień?
4. **Konto GOG na serwerze:** kto loguje serwer i gdzie trzymać tokeny (DPAPI tylko Windows, XOR niedopuszczalny)?
5. **Ryzyko regulaminowe:** czy akceptujesz automatyczne pobieranie przez nieoficjalne API GOG?
6. **Instalatory offline:** czy klient ma kiedykolwiek dostać `.exe`/`.bin`, czy tylko depoty v2?
7. **Wspólny diff:** porównanie manifestów robi klient. Zgodnie z `CLAUDE.md` `diff_manifests` powinien być jedną biblioteką C++ używaną przez serwer i klienta. Potwierdzić.
