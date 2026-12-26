# Biblioteki klienta bez Qt (budowane zawsze, testowane w CI bez Qt).
add_subdirectory(infra)
add_subdirectory(app)

# es-launcher: podmiana programu klienta albo serwera z cofaniem (8-1, 8-3), bez Qt i bez okna konsoli.
es_add_executable(es-launcher SOURCES launcher/main.cpp LINK es::common es::cli_infra es::update)
set_target_properties(es-launcher PROPERTIES WIN32_EXECUTABLE ON)
if(MSVC)
  target_link_options(es-launcher PRIVATE /ENTRY:wmainCRTStartup)
endif()
# es-elevate: sesja podniesienia na czas instalacji gry GOG (5c-23, ADR 0010), bez Qt.
es_add_executable(es-elevate SOURCES elevate/main.cpp LINK es::cli_app)

# es-client i test dymny QML: tylko gdy jest Qt 6 (ADR 0009: Qt z instalatora lokalnie, install-qt-action w CI).
#   ES_BUILD_CLIENT=AUTO  buduj, jeśli find_package(Qt6 Quick QuickTest) się powiedzie
#   ES_BUILD_CLIENT=ON    wymagaj Qt 6 (błąd konfiguracji, gdy go nie ma)
#   ES_BUILD_CLIENT=OFF   nie buduj
set(ES_CLIENT_ENABLED OFF CACHE INTERNAL "es-client i test QML są budowane")
if(ES_BUILD_CLIENT STREQUAL "ON")
  find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickTest)
elseif(ES_BUILD_CLIENT STREQUAL "AUTO")
  find_package(Qt6 6.8 QUIET COMPONENTS Quick QuickTest)
elseif(NOT ES_BUILD_CLIENT STREQUAL "OFF")
  message(FATAL_ERROR "ES_BUILD_CLIENT musi być AUTO, ON albo OFF (jest: '${ES_BUILD_CLIENT}')")
endif()

if(NOT ES_BUILD_CLIENT STREQUAL "OFF" AND Qt6_FOUND)
  message(STATUS "es-client: Qt ${Qt6_VERSION} znaleziony, buduję klienta i test QML")
  set(ES_CLIENT_ENABLED ON CACHE INTERNAL "es-client i test QML są budowane")

  qt_standard_project_setup(REQUIRES 6.8)
  add_subdirectory(ui)
  # Okno es-admin (moduł EsAdmin) korzysta z motywu i czcionek es_ui, więc powstaje tutaj, po es_ui.
  add_subdirectory("${PROJECT_SOURCE_DIR}/admin/ui" "${CMAKE_BINARY_DIR}/admin/ui")
  qt_add_executable(es-client WIN32 main/main.cpp)  # WIN32: bez okna konsoli
  target_link_libraries(es-client PRIVATE es::common es_ui es_uiplugin Qt6::Quick)
  target_compile_features(es-client PRIVATE cxx_std_23)
  es_target_defaults(es-client)
  es_app_icon(es-client)
  # es-extract (archiwa z grami, 6b-11c) i es-imgdec (grafiki od dostawców, 7-2) obok klienta.
  add_dependencies(es-client es-extract es-imgdec)
  add_custom_command(TARGET es-client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:es-extract> $<TARGET_FILE:es-imgdec>
            "${CMAKE_CURRENT_SOURCE_DIR}/data/xbox_hdd.qcow2.zip"
            $<TARGET_FILE_DIR:es-client>)
  add_subdirectory(padtest)
  # Skan importów QML do paczki (5c-21): Qt ponawia go tylko po zmianie QML samego es-client, a ekrany są w es_ui —
  # nowy import (np. QtQuick.Effects) nie trafiałby do paczki. Zależność dopisana po utworzeniu reguły przez Qt
  # (finalizacja celu jest odroczona do końca katalogu).
  file(GLOB es_client_ui_qml CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/ui/qml/*.qml")
  function(es_client_scan_depends)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/.qt/qml_imports/es-client_build.cmake" APPEND
                       DEPENDS ${es_client_ui_qml})
  endfunction()
  cmake_language(DEFER CALL es_client_scan_depends)
else()
  message(STATUS "es-client: pominięty (ES_BUILD_CLIENT=${ES_BUILD_CLIENT}, Qt 6 nie znaleziony)")
endif()

# Paczka bez zależności (klient + serwer): tutaj, bo skrypty wdrożenia Qt potrzebują zmiennych z find_package(Qt6).
include(EsPackage)
