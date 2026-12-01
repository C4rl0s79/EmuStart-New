# es_cli_infra: infrastruktura klienta bez Qt (ARCHITECTURE §8): katalog <root>, device.bin (DPAPI), baza klienta.
es_add_library(es_cli_infra
  ALIAS es::cli_infra
  SOURCES
    src/client_db.cpp
    src/device_file.cpp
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
    tests/test_device_file.cpp)
