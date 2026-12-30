cmake_minimum_required(VERSION 3.28)

# Funkcja manifestu vcpkg `client` (SDL3 dla pada) tylko, gdy klient może być budowany: musi być ustawiona przed
# project(), bo wtedy toolchain vcpkg instaluje zależności.
# Android: pad obsługują zdarzenia systemu, bez SDL3.
if(NOT VCPKG_TARGET_TRIPLET MATCHES "android" AND (NOT DEFINED ES_BUILD_CLIENT OR NOT ES_BUILD_CLIENT STREQUAL "OFF"))
  list(APPEND VCPKG_MANIFEST_FEATURES client)
endif()

# Wydanie klienta: liczba commitów (tools/publish_client.py). 0 = budowanie robocze, nigdy nie nowsze od wydania.
set(ES_BUILD_NUMBER 0 CACHE STRING "Trzeci człon wersji")
project(EmuStartNew VERSION 0.1.${ES_BUILD_NUMBER} LANGUAGES CXX)

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
# Bez rozszerzeń GNU: `-std=gnu++23` definiuje makro `linux`, które psuje enumerator `OsPlatform::linux`.
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Projekt nie używa modułów C++; skanowanie modułów (domyślne od C++20 w CMake ≥ 3.28) tylko wydłuża build.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(ES_BUILD_TESTS "Buduj testy (ctest, etykieta fast)" ON)
option(ES_REQUIRE_PYTHON "Wymagaj Pythona 3 (testy kontraktu i lint); w CI zawsze ON" OFF)
set(ES_BUILD_CLIENT "AUTO" CACHE STRING "Buduj es-client i test QML: AUTO (gdy jest Qt 6), ON (wymagaj Qt 6), OFF")
set_property(CACHE ES_BUILD_CLIENT PROPERTY STRINGS AUTO ON OFF)
set(ES_SANITIZE "" CACHE STRING "Sanitizery MSVC: address (jedyna obsługiwana wartość)")

include(EsTargets)

if(ES_BUILD_TESTS)
  enable_testing()
  find_package(Catch2 3 CONFIG REQUIRED)
  include(Catch)
  if(ES_REQUIRE_PYTHON OR DEFINED ENV{CI})
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
  else()
    find_package(Python3 COMPONENTS Interpreter)
  endif()
endif()

find_package(OpenSSL REQUIRED)
# es_api (DTO) i serwer; Asio, Beast, libsodium i zlib z vcpkg.json.
find_package(Boost CONFIG REQUIRED COMPONENTS json beast)
find_package(unofficial-sqlite3 CONFIG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
find_package(liblzma CONFIG REQUIRED)  # nagłówki Inno `galaxy_*.exe` (klient, 5c-35d)
find_package(unofficial-sodium CONFIG REQUIRED)
# Pad klienta (funkcja vcpkg `client`): tutaj, bo target musi być widoczny we wszystkich katalogach z modułami QML
# linkującymi es_ui (client/, admin/ui, tests/qml).
if(NOT ANDROID AND NOT ES_BUILD_CLIENT STREQUAL "OFF")
  find_package(SDL3 CONFIG QUIET)
endif()

if(ANDROID)
  # std::jthread i std::stop_token w libc++ z NDK 27.
  add_compile_options(-fexperimental-library)
  add_link_options(-fexperimental-library)
endif()

add_subdirectory(libs/common)
add_subdirectory(libs/crypto)
add_subdirectory(libs/api)
add_subdirectory(libs/manifest)
add_subdirectory(libs/db)
add_subdirectory(libs/net)
add_subdirectory(libs/archive)
add_subdirectory(libs/update)
add_subdirectory(libs/imgdec)
add_subdirectory(libs/storage)
add_subdirectory(libs/catalog)
# Serwer i panel działają tylko na Windows.
if(NOT ANDROID)
  add_subdirectory(server)
  add_subdirectory(admin)
endif()
add_subdirectory(client)
if(ES_BUILD_TESTS)
  add_subdirectory(tests)
endif()

if(WIN32)
  include(EsUtf8Manifest)
  es_utf8_manifest_all("${PROJECT_SOURCE_DIR}")
endif()
