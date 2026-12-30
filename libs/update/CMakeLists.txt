# es_update: podmiana plików działającego programu z cofaniem (8-1, 8-3, ADR 0015), wspólna dla klienta, serwera i
# `es-launcher`.
es_add_library(es_update
  ALIAS es::update
  SOURCES
    src/self_update.cpp
  PUBLIC_LINK
    es::common
  PRIVATE_LINK
    es::storage
  TEST_SOURCES
    tests/test_self_update.cpp)
