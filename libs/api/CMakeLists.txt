es_add_library(es_api
  ALIAS es::api
  SOURCES
    src/errors.cpp
  TEST_SOURCES
    tests/test_enums.cpp
    tests/test_enums_edge.cpp
    tests/test_errors.cpp)

# Zgodność enumów z docs/spec/enums.md i docs/api/openapi.yaml (stdlib Pythona, bez parsera YAML).
if(ES_BUILD_TESTS)
  if(Python3_Interpreter_FOUND)
    add_test(NAME api.openapi_enums
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_openapi_enums.py"
              --header "${CMAKE_CURRENT_SOURCE_DIR}/include/es/api/enums.hpp"
              --openapi "${PROJECT_SOURCE_DIR}/docs/api/openapi.yaml"
              --enums-md "${PROJECT_SOURCE_DIR}/docs/spec/enums.md")
    set_tests_properties(api.openapi_enums PROPERTIES LABELS fast TIMEOUT 60)
    add_test(NAME api.openapi_enums_selftest
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_openapi_enums.py" --selftest)
    set_tests_properties(api.openapi_enums_selftest PROPERTIES LABELS fast TIMEOUT 60)
  else()
    message(WARNING "Brak Pythona 3: test api.openapi_enums nie zostanie zarejestrowany")
  endif()
endif()
