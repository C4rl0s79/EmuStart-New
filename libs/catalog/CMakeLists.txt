# es_catalog: rozpoznawanie gier po tytule i numerze sklepu, IGDB i Wikidata (8-55), wspólne dla serwera i klienta.
# Testy: client/app/tests/test_igdb.cpp, test_series_sync.cpp, test_art_provider.cpp.
es_add_library(es_catalog
  ALIAS es::catalog
  SOURCES
    src/igdb.cpp
    src/title.cpp
    src/wikidata.cpp
    src/xbox_disc.cpp
  PUBLIC_LINK
    es::api
    es::net
    es::storage
  PRIVATE_LINK
    $<$<PLATFORM_ID:Android>:icu>)
