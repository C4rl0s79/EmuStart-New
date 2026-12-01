# es_cli_infra: infrastruktura klienta bez Qt (ARCHITECTURE §8). Etap 4a: katalog <root> i device.bin (DPAPI).
es_add_library(es_cli_infra
  ALIAS es::cli_infra
  SOURCES
    src/device_file.cpp
  PUBLIC_LINK
    es::common
  PRIVATE_LINK
    Boost::json
    Crypt32
  TEST_SOURCES
    tests/test_device_file.cpp)
