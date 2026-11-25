# Test dymny QML (Qt Quick Test): ładuje client/qml/Main.qml i sprawdza, że okno powstaje. Działa w trybie
# offscreen, więc nie wymaga ekranu (CI Windows z Qt z install-qt-action).
add_executable(es_qml_smoke tst_main.cpp)
target_link_libraries(es_qml_smoke PRIVATE Qt6::QuickTest Qt6::Quick)
target_compile_features(es_qml_smoke PRIVATE cxx_std_23)
target_compile_definitions(es_qml_smoke PRIVATE QUICK_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
# Ostrzeżenia jako błędy tylko w kodzie projektu: makro QUICK_TEST_MAIN pochodzi z Qt.
es_apply_hardening(es_qml_smoke)
es_apply_sanitizers(es_qml_smoke)

add_test(NAME qml.smoke COMMAND es_qml_smoke)
set_tests_properties(qml.smoke PROPERTIES
  LABELS "fast;qml"
  ENVIRONMENT "QT_QPA_PLATFORM=offscreen"
  TIMEOUT 60)
