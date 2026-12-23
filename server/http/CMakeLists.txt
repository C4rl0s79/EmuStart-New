# es_srv_http: logika sieciowego API (strefy, router z tabeli tras, dyspozytor z kontrolami). Transport TLS — 3b-2b.
# Strona serwera (6b-16) wkompilowana w program: podmiana samego es-server.exe wystarcza.
set(ES_PORTAL_ARRAYS "")
set(ES_PORTAL_ROWS "")
foreach(entry "index.html|/|text/html" "portal.js|/portal/portal.js|text/javascript"
              "portal.css|/portal/portal.css|text/css" "favicon.svg|/favicon.ico|image/svg+xml")
  string(REPLACE "|" ";" entry "${entry}")
  list(GET entry 0 file)
  list(GET entry 1 path)
  list(GET entry 2 type)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/portal/${file}")
  file(READ "portal/${file}" hex HEX)
  string(REGEX REPLACE "(..)" "'\\\\x\\1'," bytes "${hex}")
  string(MAKE_C_IDENTIFIER "k_${file}" name)
  string(APPEND ES_PORTAL_ARRAYS "constexpr char ${name}[] = {${bytes}};\n")
  string(APPEND ES_PORTAL_ROWS "    {\"${path}\", \"${type}; charset=utf-8\", {${name}, sizeof(${name})}},\n")
endforeach()
file(CONFIGURE OUTPUT portal_assets.cpp CONTENT [[#include "portal_assets.hpp"
namespace es::srv::http {
namespace {
@ES_PORTAL_ARRAYS@
constexpr PortalAsset kAssets[] = {
@ES_PORTAL_ROWS@};
}  // namespace
std::span<const PortalAsset> portal_assets() noexcept { return kAssets; }
}  // namespace es::srv::http
]] @ONLY)
find_package(unofficial-nayuki-qr-code-generator CONFIG REQUIRED)

es_add_library(es_srv_http
  ALIAS es::srv_http
  SOURCES
    src/events.cpp
    src/http.cpp
    src/tls_server.cpp
    src/web_portal.cpp
    "${CMAKE_CURRENT_BINARY_DIR}/portal_assets.cpp"
  PUBLIC_LINK
    es::api
    es::srv_app
    es::srv_emu
    es::srv_gog
    Boost::beast
    OpenSSL::SSL
    es::net
  PRIVATE_LINK
    unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator
  TEST_SOURCES
    tests/test_events.cpp
    tests/test_http.cpp
    tests/test_tls.cpp
    tests/test_web_portal.cpp)
target_include_directories(es_srv_http PRIVATE src)
target_compile_definitions(es_srv_http PUBLIC _WIN32_WINNT=0x0A00)
# Korutyny Asio i Beast w jednym pliku przekraczają domyślny limit sekcji obiektu MSVC.
if(MSVC)
  target_compile_options(es_srv_http PRIVATE /bigobj)
  if(TARGET es_srv_http_tests)
    target_compile_options(es_srv_http_tests PRIVATE /bigobj)
  endif()
endif()
