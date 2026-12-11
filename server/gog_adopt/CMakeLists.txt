# es_srv_gog_adopt: przejęcie archiwum GogGui (ADR 0016, Etap 5b). 5b-1: czytnik archiwum, tylko odczyt.
# 5b-2: przejęcie (GogAdopt), fazy checked → marked → moving → moved. Do usunięcia po przejęciu (ARCHITECTURE §9).
es_add_library(es_srv_gog_adopt
  ALIAS es::srv_gog_adopt
  SOURCES
    src/archive_copy.cpp
    src/archive_stats.cpp
    src/gog_adopt.cpp
    src/goggui_archive.cpp
  PUBLIC_LINK
    es::srv_gog
    es::srv_infra
  TEST_SOURCES
    tests/test_archive_stats.cpp
    tests/test_gog_adopt.cpp
    tests/test_goggui_archive.cpp
  TEST_LINK
    ZLIB::ZLIB)

# Pomiar archiwum GogGui samym odczytem (sieroty starszych buildów); usuwany razem z biblioteką.
if(WIN32)
  es_add_executable(es-gog-archive-stats SOURCES tools/archive_stats_main.cpp LINK es::srv_gog_adopt)
  es_add_executable(es-gog-archive-copy SOURCES tools/archive_copy_main.cpp LINK es::srv_gog_adopt)
endif()
