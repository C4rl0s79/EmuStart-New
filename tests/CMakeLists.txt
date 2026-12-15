# Testy poza bibliotekami (testy jednostkowe leżą w libs/*/tests).

# Test dymny okna QML (tylko gdy zbudowano klienta, czyli jest Qt 6).
if(ES_CLIENT_ENABLED)
  add_subdirectory(qml)
endif()

# R2-05: workflow GitHub Actions (akcje przypięte do SHA, permissions, brak pull_request_target).
if(Python3_Interpreter_FOUND)
  add_test(NAME ci.workflows
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_workflows.py"
            "${PROJECT_SOURCE_DIR}/.github/workflows")
  set_tests_properties(ci.workflows PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME ci.workflows_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_workflows.py" --selftest)
  set_tests_properties(ci.workflows_selftest PROPERTIES LABELS fast TIMEOUT 60)
endif()

# R2-03: sekrety porównuje wyłącznie ct_equal (lint tekstowy z selftestem).
if(Python3_Interpreter_FOUND)
  add_test(NAME lint.secret_compare
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_secret_compare.py" "${PROJECT_SOURCE_DIR}")
  set_tests_properties(lint.secret_compare PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.secret_compare_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_secret_compare.py" --selftest)
  set_tests_properties(lint.secret_compare_selftest PROPERTIES LABELS fast TIMEOUT 60)
  # 5c-26: ścieżka <-> UTF-8 tylko przez es::common::utf8_of / path_of (strona kodowa ANSI psuje nazwy).
  add_test(NAME lint.path_utf8
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_path_utf8.py" "${PROJECT_SOURCE_DIR}")
  set_tests_properties(lint.path_utf8 PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.path_utf8_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_path_utf8.py" --selftest)
  set_tests_properties(lint.path_utf8_selftest PROPERTIES LABELS fast TIMEOUT 60)
endif()

# R3-17: SQL serwera tylko z parametrami (lint tekstowy z selftestem; `Sql` jest dodatkowo consteval).
if(Python3_Interpreter_FOUND)
  add_test(NAME lint.sql_concat
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_sql_concat.py" "${PROJECT_SOURCE_DIR}")
  set_tests_properties(lint.sql_concat PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.sql_concat_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_sql_concat.py" --selftest)
  set_tests_properties(lint.sql_concat_selftest PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.sql_concat_cases
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/tests/test_check_sql_concat.py")
  set_tests_properties(lint.sql_concat_cases PROPERTIES LABELS fast TIMEOUT 60)
  # QML: Text z wiązaniem tylko jako zwykły tekst (dane z serwera bez rich text, ETAPY wiersz 4).
  add_test(NAME lint.qml_text
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_qml_text.py" "${PROJECT_SOURCE_DIR}")
  set_tests_properties(lint.qml_text PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.qml_text_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_qml_text.py" --selftest)
  set_tests_properties(lint.qml_text_selftest PROPERTIES LABELS fast TIMEOUT 60)
  # QML: jeden przycisk (ActionButton) i jeden rząd przycisków (ButtonRow, zawija) w kliencie i panelu.
  add_test(NAME lint.qml_buttons
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_qml_buttons.py" "${PROJECT_SOURCE_DIR}")
  set_tests_properties(lint.qml_buttons PROPERTIES LABELS fast TIMEOUT 60)
  add_test(NAME lint.qml_buttons_selftest
    COMMAND "${Python3_EXECUTABLE}" -I "${PROJECT_SOURCE_DIR}/tools/check_qml_buttons.py" --selftest)
  set_tests_properties(lint.qml_buttons_selftest PROPERTIES LABELS fast TIMEOUT 60)
endif()
