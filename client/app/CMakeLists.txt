# es_cli_app: przypadki użycia klienta bez Qt (ARCHITECTURE §8). Rejestracja urządzenia, sesja, synchronizacja biblioteki.
# Testy uruchamiają prawdziwy es-server w procesie (es_srv_main) i zakładają konta przez panel na pipe.
es_add_library(es_cli_app
  ALIAS es::cli_app
  SOURCES
    src/enrollment.cpp
    src/library_sync.cpp
    src/package_installer.cpp
    src/update_scheduler.cpp
  PUBLIC_LINK
    es::api
    es::cli_infra
    es::manifest
    es::net
  TEST_SOURCES
    tests/test_enrollment.cpp
    tests/test_library_sync.cpp
    tests/test_package_installer.cpp
    tests/test_updates.cpp
  TEST_LINK
    es::srv_main
    ZLIB::ZLIB)
if(MSVC AND TARGET es_cli_app_tests)
  target_compile_options(es_cli_app_tests PRIVATE /bigobj)
endif()
