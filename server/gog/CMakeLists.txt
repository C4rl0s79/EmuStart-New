# es_srv_gog: integracja GOG na serwerze (ADR 0001). 5a-2: logowanie i tokeny (GogAuth); 5a-3: lista gier
# i harmonogram sprawdzania buildów (GogApi, GogSync); 5a-4: pobieranie gier v2 (GogCdn, GogIngest).
es_add_library(es_srv_gog
  ALIAS es::srv_gog
  SOURCES
    src/gog_api.cpp
    src/gog_auth.cpp
    src/gog_cdn.cpp
    src/gog_ingest.cpp
    src/gog_library.cpp
    src/gog_sync.cpp
    src/gog_verify.cpp
  PUBLIC_LINK
    es::api
    es::net
    es::srv_app
    es::srv_infra
  PRIVATE_LINK
    ZLIB::ZLIB
  TEST_SOURCES
    tests/test_gog_auth.cpp
    tests/test_gog_extras.cpp
    tests/test_gog_descriptions.cpp
    tests/test_gog_ingest.cpp
    tests/test_gog_sync.cpp
  TEST_LINK
    ZLIB::ZLIB)

if(ES_BUILD_TESTS)
  # Test [.live] grafik GOG (5b-6) uruchamia prawdziwy es-imgdec.
  target_compile_definitions(es_srv_gog_tests PRIVATE ES_IMGDEC_EXE="$<TARGET_FILE:es-imgdec>")
  add_dependencies(es_srv_gog_tests es-imgdec)
endif()
