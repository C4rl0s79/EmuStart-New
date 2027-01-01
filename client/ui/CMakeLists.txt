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
    include/es/ui/art_browser.hpp
    include/es/ui/art_motion.hpp
    include/es/ui/art_run.hpp
    include/es/ui/client_core.hpp
    include/es/ui/autostart.hpp
    include/es/ui/deck_desktop.hpp
    include/es/ui/deck_layer.hpp
    include/es/ui/gamepad_input.hpp
    include/es/ui/group_tree.hpp
    include/es/ui/image_provider.hpp
    include/es/ui/library_model.hpp
    include/es/ui/motion_view.hpp
    src/android_bridge.cpp
    src/app_state.cpp
    src/art_browser.cpp
    src/art_motion.cpp
    src/art_run.cpp
    src/client_core.cpp
    src/autostart.cpp
    src/deck_desktop$<$<PLATFORM_ID:Android>:_android>.cpp
    src/gamepad_input.cpp
    src/group_tree.cpp
    src/image_provider.cpp
    src/library_model.cpp
    src/motion_view.cpp
    src/problem_log.cpp
  QML_FILES
    qml/ActionButton.qml
    qml/ArtPicker.qml
    qml/AchievementsLogin.qml
    qml/ArtSources.qml
    qml/VaultPanel.qml
    qml/Backdrop.qml
    qml/ButtonRow.qml
    qml/CoverTile.qml
    qml/Deck.qml
    qml/DeckGroups.qml
    qml/DeckPanel.qml
    qml/DeckStrip.qml
    qml/DeviceApproval.qml
    qml/EmptyLibrary.qml
    qml/EnrollScreen.qml
    qml/FlatPath.qml
    qml/FlowPath.qml
    qml/FlowSlot.qml
    qml/FormField.qml
    qml/GameDetails.qml
    qml/OptionsDialog.qml
    qml/JobBar.qml
    qml/HeroImage.qml
    qml/HintsBar.qml
    qml/Input.qml
    qml/LetterStrip.qml
    qml/LibraryDesktop.qml
    qml/LibraryTablet.qml
    qml/LibraryTv.qml
    qml/Main.qml
    qml/MenuList.qml
    qml/MenuRow.qml
    qml/LibraryFilter.qml
    qml/QueueMenu.qml
    qml/FolderBrowser.qml
    qml/FolderSetup.qml
    qml/MoreMenu.qml
    qml/MotionImage.qml
    qml/PinDialog.qml
    qml/PlatformMenu.qml
        qml/PlatformsTv.qml
    qml/PlayersScreen.qml
    qml/SavesMenu.qml
    qml/ScreenKeyboard.qml
    qml/SeriesPicker.qml
    qml/SeriesTile.qml
    qml/SettingsScreen.qml
    qml/SmoothWheel.qml
    qml/Theme.qml
    qml/TouchBar.qml
    qml/TouchIcon.qml
    qml/ViewChips.qml)
# Tło ekranów bez własnej grafiki i czcionki marki (licencje OFL leżą obok i idą do dystrybucji razem z nimi).
qt_add_resources(es_ui "es_ui_fonts"
  PREFIX "/emustart"
  BASE "${PROJECT_SOURCE_DIR}/assets/brand"
  FILES
    "${PROJECT_SOURCE_DIR}/assets/brand/hall-backdrop.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/all.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/favorites.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/series.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/collections.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/pc.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/pc-all.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/console.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/console-all.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/computer.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/computer-all.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/arcade.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/menu/arcade-all.png"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/action.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/shooter.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/platform.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/racing.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/sports.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/fighting.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/rpg.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/strategy.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/puzzle.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/music.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/series/mystery.jpg"
    "${PROJECT_SOURCE_DIR}/assets/brand/fonts/Bungee-Regular.ttf"
    "${PROJECT_SOURCE_DIR}/assets/brand/fonts/PressStart2P-Regular.ttf")
# Rodzaj platformy (konsola, komputer, automat): ten sam katalog, co na serwerze.
qt_add_resources(es_ui "es_ui_systems"
  PREFIX "/emustart"
  BASE "${PROJECT_SOURCE_DIR}/server/data"
  FILES "${PROJECT_SOURCE_DIR}/server/data/systems.json")
# Foldery, formaty i pliki systemowe Batocery (8-71).
qt_add_resources(es_ui "es_ui_batocera"
  PREFIX "/emustart"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/data"
  FILES "${CMAKE_CURRENT_SOURCE_DIR}/data/batocera.json")
# Miejsca zapisów gier GOG (6c-5).
qt_add_resources(es_ui "es_ui_gog_saves"
  PREFIX "/emustart"
  BASE "${CMAKE_CURRENT_SOURCE_DIR}/data"
  FILES "${CMAKE_CURRENT_SOURCE_DIR}/data/gog_saves.json")
target_include_directories(es_ui PUBLIC include)
# Rejestracja typów generowana przez Qt dołącza nagłówki po samej nazwie pliku.
target_include_directories(es_ui PRIVATE include/es/ui)
find_package(unofficial-nayuki-qr-code-generator CONFIG REQUIRED)
target_link_libraries(es_ui PUBLIC Qt6::Quick es::api es::cli_infra es::cli_app)
target_link_libraries(es_ui PRIVATE unofficial::nayuki-qr-code-generator::nayuki-qr-code-generator)
target_compile_features(es_ui PUBLIC cxx_std_23)
es_target_defaults(es_ui)
if(MSVC)
  # C4702 (kod nieosiągalny) zgłasza generator kodu dla funkcji inline z nagłówków Qt (qjsengine.h, qvariant.h);
  # /external:W0 go nie obejmuje, a /WX zamienia go w błąd. Tylko cele Qt.
  target_compile_options(es_ui PRIVATE /wd4702)
  target_compile_options(es_ui INTERFACE /wd4702)
endif()

if(ANDROID)
  # Kod C++ generowany z QML przez Qt miesza qsizetype i int.
  target_compile_options(es_ui PRIVATE -Wno-shorten-64-to-32 -Wno-float-conversion -Wno-implicit-int-float-conversion)
endif()

# Pad: SDL3 z funkcji manifestu vcpkg `client` (find_package w głównym CMakeLists.txt); bez niej bez pada.
if(SDL3_FOUND)
  target_link_libraries(es_ui PRIVATE SDL3::SDL3)
  target_compile_definitions(es_ui PRIVATE ES_HAVE_SDL3)
  message(STATUS "es_ui: pad przez SDL3 ${SDL3_VERSION}")
else()
  message(STATUS "es_ui: SDL3 nie znaleziony, klient bez pada")
endif()

# Mapowanie pada bez Qt i SDL (Catch2).
if(ES_BUILD_TESTS)
  add_executable(es_ui_tests tests/test_autostart.cpp src/autostart.cpp tests/test_deck_layer.cpp tests/test_pad_mapping.cpp "${PROJECT_SOURCE_DIR}/tests/support/no_crt_dialogs.cpp")
  target_include_directories(es_ui_tests PRIVATE include)
  target_link_libraries(es_ui_tests PRIVATE Catch2::Catch2WithMain)
  es_apply_warnings(es_ui_tests)
  es_apply_hardening(es_ui_tests)
  es_apply_sanitizers(es_ui_tests)
  catch_discover_tests(es_ui_tests TEST_PREFIX "es_ui." TEST_SPEC "~[budget]" DISCOVERY_MODE PRE_TEST
                       PROPERTIES LABELS fast TIMEOUT 60)
endif()
