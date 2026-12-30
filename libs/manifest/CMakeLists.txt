# es_manifest: EsIndex/EsManifest, kanoniczny JSON, walidacja, wybór i scalanie jednostek, diff, inflate z limitem
# (docs/spec/es-manifest-v1.md). Wspólne dla serwera i klienta; bez Qt i SQLite (ARCHITECTURE §8).
es_add_library(es_manifest
  ALIAS es::manifest
  SOURCES
    src/canonical.cpp
    src/client_release.cpp
    src/inflate.cpp
    src/manifest.cpp
    src/plan.cpp
  PUBLIC_LINK
    es::api
    es::common
    es::crypto
    Boost::json
  PRIVATE_LINK
    ZLIB::ZLIB
    $<$<PLATFORM_ID:Android>:icu>
  TEST_SOURCES
    tests/test_canonical.cpp
    tests/test_inflate.cpp
    tests/test_manifest.cpp
    tests/test_plan.cpp
    tests/test_properties.cpp
  TEST_LINK
    ZLIB::ZLIB)
