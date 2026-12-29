# Testy QML (Qt Quick Test): moduł EmuStart (es_ui) z przykładową biblioteką; tryb offscreen, bez ekranu (CI Windows
# z Qt z install-qt-action).
# Targety importowane przez find_package są widoczne tylko w katalogu, który je znalazł (i niżej). Klient szuka Qt w
# client/, a ten katalog jest obok, więc Qt trzeba znaleźć tutaj ponownie (CI run 45632759517: Qt6::QuickTest not found).
find_package(Qt6 6.8 REQUIRED COMPONENTS Quick QuickTest)
qt_add_executable(es_qml_tests tst_main.cpp)
target_link_libraries(es_qml_tests PRIVATE Qt6::QuickTest Qt6::Quick es_ui es_uiplugin es_admin_ui es_admin_uiplugin)
target_compile_features(es_qml_tests PRIVATE cxx_std_23)
# Program konsolowy: inaczej wynik testów i komunikaty Qt nie trafiają do ctest.
set_target_properties(es_qml_tests PROPERTIES AUTOMOC ON WIN32_EXECUTABLE OFF)
target_compile_definitions(es_qml_tests PRIVATE QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
# Ostrzeżenia jako błędy tylko w kodzie projektu: makro QUICK_TEST_MAIN pochodzi z Qt.
es_apply_hardening(es_qml_tests)
es_apply_sanitizers(es_qml_tests)

# DLL-e Qt z katalogu instalacji Qt: bez tego lokalnie (Qt spoza PATH) Windows pokazuje okno błędu brakującej
# biblioteki zamiast porażki testu.
get_target_property(_es_qmake Qt6::qmake IMPORTED_LOCATION)
get_filename_component(ES_QT_BIN_DIR "${_es_qmake}" DIRECTORY)
# Z ASan start serwera i okien trwa wielokrotnie dłużej.
set(_es_qml_timeout 180)
if(ES_SANITIZE)
  set(_es_qml_timeout 600)
endif()
# Capture QtTest's text file explicitly: on Windows Qt may not forward test output to CTest.
# Jeden test na plik: razem trwają ok. 100 s, osobno mogą iść równolegle.
file(GLOB _es_qml_files CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tst_*.qml")
foreach(_es_qml_file IN LISTS _es_qml_files)
  get_filename_component(_es_qml_name "${_es_qml_file}" NAME_WE)
  add_test(NAME qml.ui.${_es_qml_name} COMMAND "${CMAKE_COMMAND}"
    "-DTEST_EXE=$<TARGET_FILE:es_qml_tests>"
    "-DTEST_INPUT=${_es_qml_file}"
    "-DTEST_LOG=${CMAKE_CURRENT_BINARY_DIR}/${_es_qml_name}.log"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/run_qml_test.cmake")
  set_tests_properties(qml.ui.${_es_qml_name} PROPERTIES
    LABELS "fast;qml"
    ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${ES_QT_BIN_DIR}"
    TIMEOUT ${_es_qml_timeout})
endforeach()

# Rdzeń klienta (es_ui) przeciw es-server w procesie testu.
add_executable(es_ui_core_tests test_client_core.cpp "${PROJECT_SOURCE_DIR}/client/ui/tests/test_group_tree.cpp"
  "${PROJECT_SOURCE_DIR}/client/ui/tests/test_library_model.cpp" "${PROJECT_SOURCE_DIR}/tests/support/no_crt_dialogs.cpp")
target_link_libraries(es_ui_core_tests PRIVATE Catch2::Catch2WithMain es_ui es::srv_main)
es_target_defaults(es_ui_core_tests)
add_dependencies(es_ui_core_tests es_launch_probe)
target_compile_definitions(es_ui_core_tests PRIVATE ES_LAUNCH_PROBE="$<TARGET_FILE:es_launch_probe>")
add_test(NAME es_ui.core COMMAND es_ui_core_tests)
set_tests_properties(es_ui.core PROPERTIES
  LABELS "fast"
  ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${ES_QT_BIN_DIR}"
  TIMEOUT ${_es_qml_timeout})
