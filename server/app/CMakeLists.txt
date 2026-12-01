# es_srv_app: przypadki użycia serwera (ARCHITECTURE §8). Etap 3b-1: konta, rejestracja urządzeń, tokeny.
es_add_library(es_srv_app
  ALIAS es::srv_app
  SOURCES
    src/auth.cpp
    src/gc.cpp
    src/games.cpp
    src/jobs.cpp
    src/library.cpp
    src/media.cpp
    src/packages.cpp
    src/password.cpp
  PUBLIC_LINK
    es::api
    es::crypto
    es::srv_domain
    es::srv_infra
  PRIVATE_LINK
    unofficial-sodium::sodium
  TEST_SOURCES
    tests/test_auth.cpp
    tests/test_gc.cpp
    tests/test_games.cpp
    tests/test_jobs.cpp
    tests/test_library.cpp
    tests/test_password.cpp
  TEST_LINK
    unofficial-sodium::sodium)
