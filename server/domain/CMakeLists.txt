# es_srv_domain: encje i reguły serwera bez SQLite i bez sieci (ARCHITECTURE §7). es_manifest dojdzie ze ścieżką 3a.
es_add_library(es_srv_domain
  ALIAS es::srv_domain
  SOURCES
    src/account.cpp
    src/description.cpp
    src/library.cpp
  PUBLIC_LINK
    es::common
    es::api
  TEST_SOURCES
    tests/test_account.cpp
    tests/test_description.cpp
    tests/test_library.cpp)
