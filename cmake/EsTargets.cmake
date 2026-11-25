# Wspólne ustawienia targetów: ostrzeżenia jako błędy, utwardzanie, sanitizery, clang-tidy.
include_guard(GLOBAL)

include(EsWarnings)
include(EsHardening)
include(EsSanitizers)

# es_target_defaults(<target>) - ostrzeżenia, utwardzanie, sanitizery, clang-tidy.
function(es_target_defaults target)
  es_apply_warnings(${target})
  es_apply_hardening(${target})
  es_apply_sanitizers(${target})
  if(ES_CLANG_TIDY)
    find_program(ES_CLANG_TIDY_EXE NAMES clang-tidy REQUIRED)
    set_target_properties(${target} PROPERTIES
      CXX_CLANG_TIDY "${ES_CLANG_TIDY_EXE};--warnings-as-errors=*")
  endif()
endfunction()

# es_add_library(<nazwa> ALIAS <es::x>
#   SOURCES ... [PUBLIC_LINK ...] [PRIVATE_LINK ...]
#   [TEST_SOURCES ...] [TEST_LINK ...])
# Biblioteka statyczna z katalogiem include/ i (opcjonalnie) plikiem wykonywalnym testów Catch2 `<nazwa>_tests`
# zarejestrowanym w CTest z etykietą `fast`.
function(es_add_library name)
  cmake_parse_arguments(ARG "" "ALIAS" "SOURCES;PUBLIC_LINK;PRIVATE_LINK;TEST_SOURCES;TEST_LINK" ${ARGN})
  add_library(${name} STATIC ${ARG_SOURCES})
  if(ARG_ALIAS)
    add_library(${ARG_ALIAS} ALIAS ${name})
  endif()
  target_include_directories(${name} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
  target_compile_features(${name} PUBLIC cxx_std_23)
  target_link_libraries(${name} PUBLIC ${ARG_PUBLIC_LINK} PRIVATE ${ARG_PRIVATE_LINK})
  es_target_defaults(${name})

  if(ES_BUILD_TESTS AND ARG_TEST_SOURCES)
    add_executable(${name}_tests ${ARG_TEST_SOURCES})
    target_link_libraries(${name}_tests PRIVATE ${name} ${ARG_TEST_LINK} Catch2::Catch2WithMain)
    # Nazwy przypadków testowych Catch2 muszą być ASCII: CTest przekazuje je w wierszu poleceń (strona kodowa Windows).
    # Testy nie przechodzą przez clang-tidy (makra Catch2 dają szum), reszta ustawień jest wspólna.
    es_apply_warnings(${name}_tests)
    es_apply_hardening(${name}_tests)
    es_apply_sanitizers(${name}_tests)
    catch_discover_tests(${name}_tests
      TEST_PREFIX "${name}."
      DISCOVERY_MODE PRE_TEST
      PROPERTIES LABELS fast TIMEOUT 60)
  endif()
endfunction()

# es_add_executable(<nazwa> SOURCES ... [LINK ...])
function(es_add_executable name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LINK" ${ARGN})
  add_executable(${name} ${ARG_SOURCES})
  target_link_libraries(${name} PRIVATE ${ARG_LINK})
  target_compile_features(${name} PRIVATE cxx_std_23)
  es_target_defaults(${name})
endfunction()
