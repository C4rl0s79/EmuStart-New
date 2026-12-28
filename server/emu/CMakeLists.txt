# es_srv_emu: emulacja na serwerze (Etap 6b, ADR 0004/0005/0017/0018/0021).
es_add_library(es_srv_emu
  ALIAS es::srv_emu
  SOURCES
    src/arcade_index.cpp
    src/bios_store.cpp
    src/catalogs.cpp
    src/core_catalog.cpp
    src/client_release_check.cpp
    src/emu_package.cpp
    src/emu_check.cpp
    src/emulator_admin.cpp
    src/igdb_sync.cpp
    src/launchbox.cpp
    src/release_groups.cpp
    src/release_source.cpp
    src/release_verifier.cpp
    src/rom_indexer.cpp
    src/rom_package.cpp
    src/rom_rules.cpp
    src/runtime_service.cpp
    src/xml_elements.cpp
  PUBLIC_LINK
    es::api
    es::archive
    es::catalog
    es::common
    es::crypto
    es::db
    es::net
    es::imgdec_client
    es::manifest
    es::srv_app
    es::srv_infra
  TEST_SOURCES
    tests/test_arcade_index.cpp
    tests/test_catalogs.cpp
    tests/test_client_release_check.cpp
    tests/test_emu_package.cpp
    tests/test_emulator_admin.cpp
    tests/test_bios.cpp
    tests/test_extract.cpp
    tests/test_igdb_sync.cpp
    tests/test_launchbox.cpp
    tests/test_release_bios.cpp
    tests/test_release_source.cpp
    tests/test_rom_indexer.cpp
    tests/test_rom_package.cpp
    tests/test_runtime_service.cpp
  TEST_LINK
    OpenSSL::Crypto)

if(ES_BUILD_TESTS)
  target_compile_definitions(es_srv_emu_tests PRIVATE
    ES_SERVER_DATA_DIR="${CMAKE_SOURCE_DIR}/server/data"
    ES_EXTRACT_EXE="$<TARGET_FILE:es-extract>")
  add_dependencies(es_srv_emu_tests es-extract)
endif()
