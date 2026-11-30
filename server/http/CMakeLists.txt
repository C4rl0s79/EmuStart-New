# es_srv_http: logika sieciowego API (strefy, router z tabeli tras, dyspozytor z kontrolami). Transport TLS — 3b-2b.
es_add_library(es_srv_http
  ALIAS es::srv_http
  SOURCES
    src/http.cpp
  PUBLIC_LINK
    es::api
    es::srv_app
    Boost::beast
  TEST_SOURCES
    tests/test_http.cpp)
target_compile_definitions(es_srv_http PUBLIC _WIN32_WINNT=0x0A00)
