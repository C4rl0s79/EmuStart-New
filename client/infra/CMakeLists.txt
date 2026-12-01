# es_cli_infra: infrastruktura klienta bez Qt (ARCHITECTURE §8): katalog <root>, device.bin (DPAPI), baza klienta.
es_add_library(es_cli_infra
  ALIAS es::cli_infra
  SOURCES
    src/client_db.cpp
    src/device_file.cpp
    src/package_files.cpp
    src/package_store.cpp
  PUBLIC_LINK
    es::api
    es::common
    es::crypto
    es::db
  PRIVATE_LINK
    Boost::json
    Crypt32
  TEST_SOURCES
    tests/test_client_db.cpp
    tests/test_device_file.cpp
    tests/test_package_files.cpp)
