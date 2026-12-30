# es_net: klient HTTPS klienta EmuStart (ARCHITECTURE §8): TLS 1.3 z pinem SPKI, lista adresów, ponowienia;
# klient HTTPS do usług zewnętrznych (5a-1): CA z magazynu Windows, allowlista, kontrola adresów, limity.
# Bez Qt i bez logiki biznesowej. Testy używają serwerowego CertStore tylko do wygenerowania certyfikatu.
es_add_library(es_net
  ALIAS es::net
  SOURCES
    src/ca_tls.cpp
    src/events_client.cpp
    src/https_client.cpp
    src/public_https.cpp
  PUBLIC_LINK
    es::common
    es::crypto
    Boost::beast
    OpenSSL::SSL
  TEST_SOURCES
    tests/test_https_client.cpp
    tests/test_public_https.cpp
  TEST_LINK
    es::srv_infra)
# Minimalny system: Windows 10 (Boost.Asio bez tej definicji zakłada Windows 7).
target_compile_definitions(es_net PUBLIC $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0A00>)
# Magazyn certyfikatów Windows (CertOpenSystemStoreW) dla zaufanych CA klienta usług zewnętrznych.
target_link_libraries(es_net PRIVATE $<$<PLATFORM_ID:Windows>:crypt32>)
# Korutyny Asio + Beast + SSL w jednej jednostce przekraczają limit sekcji pliku obiektowego MSVC.
if(MSVC)
  target_compile_options(es_net PRIVATE /bigobj)
  if(TARGET es_net_tests)
    target_compile_options(es_net_tests PRIVATE /bigobj)
  endif()
endif()
