# es_ui: moduł QML `EmuStart` (modele biblioteki, AppState, widoki pulpitu i TV). Statyczny: linkują go es-client
# i testy Qt Quick Test (Q_IMPORT_QML_PLUGIN(EmuStartPlugin)).
qt_add_library(es_ui STATIC)
# Singletony muszą być oznaczone przed qt_add_qml_module.
set_source_files_properties(qml/Theme.qml qml/Input.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
qt_add_qml_module(es_ui
  URI EmuStart
  VERSION 1.0
  OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/EmuStart"
  SOURCES
    include/es/ui/app_state.hpp
    include/es/ui/client_core.hpp
    include/es/ui/library_model.hpp
    src/app_state.cpp
    src/client_core.cpp
    src/library_model.cpp
  QML_FILES
    qml/ActionButton.qml
    qml/CoverTile.qml
    qml/EnrollScreen.qml
    qml/FormField.qml
    qml/GameDetails.qml
    qml/JobBar.qml
    qml/HintsBar.qml
    qml/Input.qml
    qml/LibraryDesktop.qml
    qml/LibraryTv.qml
    qml/Main.qml
    qml/Theme.qml)
# Czcionki marki (licencje OFL leżą obok i idą do dystrybucji razem z nimi).
qt_add_resources(es_ui "es_ui_fonts"
  PREFIX "/emustart"
  BASE "${PROJECT_SOURCE_DIR}/assets/brand"
  FILES
    "${PROJECT_SOURCE_DIR}/assets/brand/fonts/Bungee-Regular.ttf"
    "${PROJECT_SOURCE_DIR}/assets/brand/fonts/PressStart2P-Regular.ttf")
target_include_directories(es_ui PUBLIC include)
# Rejestracja typów generowana przez Qt dołącza nagłówki po samej nazwie pliku.
target_include_directories(es_ui PRIVATE include/es/ui)
target_link_libraries(es_ui PUBLIC Qt6::Quick es::api es::cli_infra es::cli_app)
target_compile_features(es_ui PUBLIC cxx_std_23)
es_target_defaults(es_ui)
if(MSVC)
  # C4702 (kod nieosiągalny) zgłasza generator kodu dla funkcji inline z nagłówków Qt (qjsengine.h, qvariant.h);
  # /external:W0 go nie obejmuje, a /WX zamienia go w błąd. Tylko cele Qt.
  target_compile_options(es_ui PRIVATE /wd4702)
  target_compile_options(es_ui INTERFACE /wd4702)
endif()
