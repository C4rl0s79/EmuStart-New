# Moduł QML `EsAdmin` (okno es-admin, Etap 4g-2): AdminState nad es_admin_core, widoki; motyw i czcionki z modułu
# EmuStart (es_ui), bez kopii.
qt_add_library(es_admin_ui STATIC)
qt_add_qml_module(es_admin_ui
  URI EsAdmin
  VERSION 1.0
  OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/EsAdmin"
  SOURCES
    include/es/admin/ui/admin_state.hpp
    src/admin_state.cpp
  QML_FILES
    qml/AdminMain.qml
    qml/BackupPanel.qml
    qml/DataTable.qml
    qml/GogPage.qml
    qml/IgdbPanel.qml
    qml/NewRootForm.qml
    qml/NewUserForm.qml
    qml/ListenPanel.qml
    qml/WebPanel.qml
    qml/UpdatesPage.qml
  IMPORTS
    EmuStart)
target_include_directories(es_admin_ui PUBLIC include)
# Rejestracja typów generowana przez Qt dołącza nagłówki po samej nazwie pliku.
target_include_directories(es_admin_ui PRIVATE include/es/admin/ui)
target_link_libraries(es_admin_ui PUBLIC Qt6::Quick es::admin_core es_ui)
target_compile_features(es_admin_ui PUBLIC cxx_std_23)
es_target_defaults(es_admin_ui)
if(MSVC)
  target_compile_options(es_admin_ui PRIVATE /wd4702)  # jak es_ui: C4702 z nagłówków Qt
endif()

# WIN32: bez okna konsoli. Program ma wmain, a punkt wejścia Qt zna tylko main.
qt_add_executable(es-admin WIN32 main.cpp)
set_target_properties(es-admin PROPERTIES Qt6_NO_LINK_QTMAIN ON)
if(MSVC)
  target_link_options(es-admin PRIVATE /ENTRY:wmainCRTStartup)
endif()
target_link_libraries(es-admin PRIVATE es_admin_ui es_admin_uiplugin es_ui es_uiplugin es::common Qt6::Quick)
target_compile_features(es-admin PRIVATE cxx_std_23)
es_target_defaults(es-admin)
es_app_icon(es-admin)

if(TARGET es-server)
  target_link_libraries(es-server PRIVATE es_admin_ui es_admin_uiplugin es_ui es_uiplugin Qt6::Quick)
  target_compile_definitions(es-server PRIVATE ES_SERVER_EMBEDDED_ADMIN=1)
endif()
