# es_archive: rozpakowanie archiwów w izolowanym procesie `es-extract` (ADR 0004 T-27), wspólne dla serwera (emulatory)
# i klienta (gry w ZIP dla emulatorów, które ich nie czytają). Testy: server/emu/tests/test_extract.cpp.
find_package(LibArchive REQUIRED)
es_add_library(es_archive
  ALIAS es::archive
  SOURCES
    src/archive_extractor.cpp
  PUBLIC_LINK
    es::common)
target_link_libraries(es_archive PRIVATE Boost::json)

if(NOT ANDROID)
es_add_executable(es-extract SOURCES helper/main.cpp LINK es::common Boost::json LibArchive::LibArchive)
endif()
