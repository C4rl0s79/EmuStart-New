# es_storage: zapis atomowy pliku i sejf sekretów DPAPI, wspólne dla serwera (secrets.bin) i klienta (keys.bin).
# Testy: server/infra/tests/test_secret_store.cpp.
es_add_library(es_storage
  ALIAS es::storage
  SOURCES
    src/atomic_file.cpp
    src/secret_store.cpp
  PRIVATE_LINK
    Crypt32)
