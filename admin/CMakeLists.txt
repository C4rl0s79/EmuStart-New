# es-admin: panel administracji serwera (ADR 0019). es_admin_cli: program konsoli (Etap 3), es_admin_core: klient
# panelu dla okna QML (Etap 4g-2). Testy klienta uruchamiają es-server w procesie (serwer testowy z client/app).
es_add_library(es_admin_cli
  ALIAS es::admin_cli
  SOURCES
    src/cli.cpp
  PUBLIC_LINK
    es::api
    es::common
    Boost::beast
  TEST_SOURCES
    tests/test_cli.cpp)
es_add_executable(es-admin-cli SOURCES main.cpp LINK es::admin_cli es::srv_admin_ipc es::common)

es_add_library(es_admin_core
  ALIAS es::admin_core
  SOURCES
    src/admin_client.cpp
  PUBLIC_LINK
    es::api
    es::srv_admin_ipc
  TEST_SOURCES
    tests/test_admin_client.cpp
  TEST_LINK
    es::srv_main
    es::cli_app)
if(TARGET es_admin_core_tests)
  target_include_directories(es_admin_core_tests PRIVATE "${PROJECT_SOURCE_DIR}/client/app/tests")
  if(MSVC)
    target_compile_options(es_admin_core_tests PRIVATE /bigobj)
  endif()
endif()
