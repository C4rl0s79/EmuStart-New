es_add_library(es_crypto
  ALIAS es::crypto
  SOURCES
    src/aead.cpp
    src/base64.cpp
    src/crc32.cpp
    src/ct.cpp
    src/ed25519.cpp
    src/hash.cpp
    src/hex.cpp
    src/random.cpp
    src/spki.cpp
  PUBLIC_LINK es_common
  PRIVATE_LINK OpenSSL::Crypto
  TEST_SOURCES
    tests/test_aead.cpp
    tests/test_base64_hex.cpp
    tests/test_crc32.cpp
    tests/test_ct_equal.cpp
    tests/test_ed25519.cpp
    tests/test_ed25519_edge.cpp
    tests/test_hash.cpp
    tests/test_random.cpp
    tests/test_streaming.cpp)
