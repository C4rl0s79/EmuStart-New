es_add_library(es_api
  ALIAS es::api
  SOURCES
    src/description_html.cpp
    src/dto.cpp
    src/errors.cpp
    src/job_text.cpp
    src/routes.cpp
  PUBLIC_LINK
    Boost::json
  TEST_SOURCES
    tests/test_dto.cpp
    tests/test_dto_boundaries.cpp
    tests/test_dto_edge.cpp
    tests/test_dto_library.cpp
    tests/test_enums.cpp
    tests/test_enums_edge.cpp
    tests/test_errors.cpp
    tests/test_events.cpp
    tests/test_routes.cpp)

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
    # Zgodność tabeli tras (routes.hpp) ze ścieżkami, metodami, uprawnieniami i limitami z openapi.yaml.
    add_test(NAME api.openapi_routes
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_routes.py"
              --header "${CMAKE_CURRENT_SOURCE_DIR}/include/es/api/routes.hpp"
              --openapi "${PROJECT_SOURCE_DIR}/docs/api/openapi.yaml")
    set_tests_properties(api.openapi_routes PROPERTIES LABELS fast TIMEOUT 60)
    add_test(NAME api.openapi_routes_selftest
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_routes.py" --selftest)
    set_tests_properties(api.openapi_routes_selftest PROPERTIES LABELS fast TIMEOUT 60)
    add_test(NAME api.openapi_routes_cases
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_check_routes.py")
    set_tests_properties(api.openapi_routes_cases PROPERTIES LABELS fast TIMEOUT 60)
    # Każda opisana trasa ma obsługę w serwerze albo jest oznaczona jako planowana, i odwrotnie.
    add_test(NAME api.route_handlers
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_route_handlers.py"
              --source "${PROJECT_SOURCE_DIR}/server/http/src/http.cpp"
              --openapi "${PROJECT_SOURCE_DIR}/docs/api/openapi.yaml"
              --admin "${PROJECT_SOURCE_DIR}/docs/api/admin-local.yaml")
    set_tests_properties(api.route_handlers PROPERTIES LABELS fast TIMEOUT 60)
    add_test(NAME api.route_handlers_selftest
      COMMAND "${Python3_EXECUTABLE}" -I "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_route_handlers.py" --selftest)
    set_tests_properties(api.route_handlers_selftest PROPERTIES LABELS fast TIMEOUT 60)
  else()
    message(WARNING "Brak Pythona 3: test api.openapi_enums nie zostanie zarejestrowany")
  endif()
endif()
