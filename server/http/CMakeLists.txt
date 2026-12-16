# es_srv_http: logika sieciowego API (strefy, router z tabeli tras, dyspozytor z kontrolami). Transport TLS — 3b-2b.
es_add_library(es_srv_http
  ALIAS es::srv_http
  SOURCES
    src/events.cpp
    src/http.cpp
    src/tls_server.cpp
  PUBLIC_LINK
    es::api
    es::srv_app
    es::srv_emu
    es::srv_gog
    es::srv_gog_adopt
    Boost::beast
    OpenSSL::SSL
  TEST_SOURCES
    tests/test_events.cpp
    tests/test_http.cpp
    tests/test_tls.cpp)
target_compile_definitions(es_srv_http PUBLIC _WIN32_WINNT=0x0A00)
# Korutyny Asio i Beast w jednym pliku przekraczają domyślny limit sekcji obiektu MSVC.
if(MSVC)
  target_compile_options(es_srv_http PRIVATE /bigobj)
  if(TARGET es_srv_http_tests)
    target_compile_options(es_srv_http_tests PRIVATE /bigobj)
  endif()
endif()
