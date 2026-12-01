# es_cli_app: przypadki użycia klienta bez Qt (ARCHITECTURE §8). Etap 4a: rejestracja urządzenia i sesja.
# Testy uruchamiają prawdziwy es-server w procesie (es_srv_main) i zakładają konta przez panel na pipe.
es_add_library(es_cli_app
  ALIAS es::cli_app
  SOURCES
    src/enrollment.cpp
  PUBLIC_LINK
    es::api
    es::cli_infra
    es::net
  TEST_SOURCES
    tests/test_enrollment.cpp
  TEST_LINK
    es::srv_main)
if(MSVC AND TARGET es_cli_app_tests)
  target_compile_options(es_cli_app_tests PRIVATE /bigobj)
endif()
