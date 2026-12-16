# es_srv_emu: emulacja na serwerze (Etap 6b, ADR 0004/0005/0017/0018/0021).
es_add_library(es_srv_emu
  ALIAS es::srv_emu
  SOURCES
    src/archive_extractor.cpp
    src/catalogs.cpp
  PUBLIC_LINK
    es::api
    es::common
    es::db
    es::srv_infra
  TEST_SOURCES
    tests/test_catalogs.cpp
    tests/test_extract.cpp)

if(ES_BUILD_TESTS)
  target_compile_definitions(es_srv_emu_tests PRIVATE
    ES_SERVER_DATA_DIR="${CMAKE_SOURCE_DIR}/server/data"
    ES_EXTRACT_EXE="$<TARGET_FILE:es-extract>")
  add_dependencies(es_srv_emu_tests es-extract)
endif()
