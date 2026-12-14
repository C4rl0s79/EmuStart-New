# Biblioteki klienta bez Qt (budowane zawsze, testowane w CI bez Qt).
add_subdirectory(infra)
add_subdirectory(app)

# es-launcher: bez Qt (EmuStart.exe: start klienta, --apply-update, rollback; Etap 8).
es_add_executable(es-launcher SOURCES launcher/main.cpp LINK es::common es::crypto)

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
  qt_add_executable(es-client main/main.cpp)
  target_link_libraries(es-client PRIVATE es::common es_ui es_uiplugin Qt6::Quick)
  target_compile_features(es-client PRIVATE cxx_std_23)
  es_target_defaults(es-client)
else()
  message(STATUS "es-client: pominięty (ES_BUILD_CLIENT=${ES_BUILD_CLIENT}, Qt 6 nie znaleziony)")
endif()

# Paczka bez zależności (klient + serwer): tutaj, bo skrypty wdrożenia Qt potrzebują zmiennych z find_package(Qt6).
include(EsPackage)
