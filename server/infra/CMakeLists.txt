# es_srv_infra: SQLite serwera (opakowanie, migracje, schemat 0001). Bez sieci i bez logiki biznesowej.
# SecretStore (secrets.bin) szyfruje DPAPI (Crypt32, ADR 0001). libsodium (argon2id, 3b) i zlib (ContentStore, 3c)
# są w vcpkg.json; zlib przychodzi przez es::manifest (ContentStore, 3c-2).
find_package(LibArchive REQUIRED)  # zapis kopii zapasowych (6b-17)
es_add_library(es_srv_infra
  ALIAS es::srv_infra
  SOURCES
    src/account_store.cpp
    src/audit_store.cpp
    src/cert_store.cpp
    src/client_release.cpp
    src/content_store.cpp
    src/db_backup.cpp
        src/db_recovery.cpp
    src/game_store.cpp
    src/gog_store.cpp
    src/job_store.cpp
    src/library_root_store.cpp
    src/library_store.cpp
    src/media_store.cpp
    src/save_store.cpp
    src/series_art.cpp
    src/migrations.cpp
    src/schema_0001.cpp
    src/schema_0002.cpp
    src/schema_0003.cpp
    src/schema_0004.cpp
    src/schema_0005.cpp
    src/schema_0006.cpp
    src/schema_0007.cpp
    src/schema_0008.cpp
    src/schema_0009.cpp
    src/schema_0010.cpp
    src/schema_0011.cpp
    src/schema_0012.cpp
    src/schema_0013.cpp
    src/schema_0014.cpp
    src/schema_0015.cpp
    src/schema_0016.cpp
    src/schema_0017.cpp
    src/schema_0018.cpp
    src/schema_0019.cpp
    src/schema_0020.cpp
    src/schema_0021.cpp
    src/schema_0022.cpp
    src/schema_0023.cpp
    src/schema_0024.cpp
    src/schema_0025.cpp
    src/schema_0026.cpp
    src/schema_0027.cpp
    src/schema_0028.cpp
    src/schema_0029.cpp
    src/schema_0030.cpp
    src/schema_0031.cpp
    src/schema_0032.cpp
    src/schema_0033.cpp
    src/schema_0034.cpp
    src/schema_0035.cpp
    src/schema_0036.cpp
    src/schema_0037.cpp
    src/schema_0038.cpp
    src/schema_0039.cpp
    src/schema_0040.cpp
    src/schema_0041.cpp
    src/schema_0042.cpp
    src/web_store.cpp
    src/settings_store.cpp
  PUBLIC_LINK
    es::api
    es::db
    es::crypto
    es::imgdec_client
    es::manifest
    es::storage
    es::srv_domain
  PRIVATE_LINK
    unofficial::sqlite3::sqlite3
    Crypt32
    OpenSSL::Crypto
    LibArchive::LibArchive
  TEST_SOURCES
    tests/test_cert_store.cpp
    tests/test_content_store.cpp
    tests/test_db_backup.cpp
        tests/test_db_recovery.cpp
    tests/test_hardening.cpp
    tests/test_image_decoder.cpp
    tests/test_infra_edge.cpp
    tests/test_job_store.cpp
    tests/test_library_store.cpp
    tests/test_media_store.cpp
    tests/test_migrations.cpp
    tests/test_perf.cpp
    tests/test_save_store.cpp
    tests/test_schema.cpp
    tests/test_secret_store.cpp
    tests/test_settings_store.cpp
    tests/test_sqlite.cpp
  TEST_LINK
    unofficial::sqlite3::sqlite3
    ZLIB::ZLIB
    WebP::webp
    WebP::webpdecoder
    WebP::webpdemux
    WebP::libwebpmux
    zstd::libzstd
    PNG::PNG
    GIF::GIF
    ${ES_TURBOJPEG}
    ws2_32)

if(ES_BUILD_TESTS)
  # Test zgodności schematu z docs/db/server-schema.md czyta dokument z drzewa źródeł.
  target_compile_definitions(es_srv_infra_tests PRIVATE ES_DOCS_DIR="${PROJECT_SOURCE_DIR}/docs"
                                                        ES_IMGDEC_EXE="$<TARGET_FILE:es-imgdec>")
  add_dependencies(es_srv_infra_tests es-imgdec)
endif()

if(ES_BUILD_TESTS)
  # R3-17: `Sql` (consteval) przyjmuje tylko tablice o zawartości stałej. Kontrola pozytywna musi się zbudować,
  # negatywna nie; oba cele są poza `all` i budowane przez CTest.
  foreach(case IN ITEMS sql_literal_ok sql_static_array)
    add_library(es_compile_${case} OBJECT EXCLUDE_FROM_ALL tests/compile/${case}.cpp)
    target_link_libraries(es_compile_${case} PRIVATE es::srv_infra)
    add_test(NAME infra.compile.${case}
      COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --config $<CONFIG> --target es_compile_${case})
    # Oba testy budują w tym samym drzewie: nigdy równolegle.
    set_tests_properties(infra.compile.${case} PROPERTIES LABELS fast TIMEOUT 120 RESOURCE_LOCK es_build_tree)
  endforeach()
  # Negatywny przechodzi tylko na diagnostyce consteval (MSVC C7595, clang „consteval”/„immediate function”),
  # a nie na dowolnym błędzie budowania (brak nagłówka, blokada pliku).
  set_tests_properties(infra.compile.sql_static_array PROPERTIES
    PASS_REGULAR_EXPRESSION "C7595|immediate function|consteval")
endif()
