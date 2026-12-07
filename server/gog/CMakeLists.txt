# es_srv_gog: integracja GOG na serwerze (ADR 0001). Etap 5a-2: logowanie i tokeny (GogAuth).
es_add_library(es_srv_gog
  ALIAS es::srv_gog
  SOURCES
    src/gog_auth.cpp
  PUBLIC_LINK
    es::api
    es::net
    es::srv_app
    es::srv_infra
  TEST_SOURCES
    tests/test_gog_auth.cpp)
