# es-admin: panel administracji serwera jako program konsoli (Etap 3, ADR 0019); panel QML na es_ui w etapie 4.
es_add_library(es_admin_cli
  ALIAS es::admin_cli
  SOURCES
    src/cli.cpp
  PUBLIC_LINK
    es::api
    Boost::beast
  TEST_SOURCES
    tests/test_cli.cpp)

es_add_executable(es-admin SOURCES main.cpp LINK es::admin_cli es::srv_admin_ipc es::common)
