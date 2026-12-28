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
endfunction()
# clang-tidy nie jest wpięty w build (CXX_CLANG_TIDY): na MSVC wywołanie przez CMake gubi /EHsc ("cannot use
# 'throw' with exceptions disabled"). Uruchamia go tools/run_clang_tidy.py na compile_commands.json.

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
    # Bez modalnych okien asercji CRT/STL na pulpicie (tests/support/no_crt_dialogs.cpp).
    add_executable(${name}_tests ${ARG_TEST_SOURCES} "${PROJECT_SOURCE_DIR}/tests/support/no_crt_dialogs.cpp")
    target_link_libraries(${name}_tests PRIVATE ${name} ${ARG_TEST_LINK} Catch2::Catch2WithMain)
    # Nazwy przypadków testowych Catch2 muszą być ASCII: CTest przekazuje je w wierszu poleceń (strona kodowa Windows).
    # Testy nie przechodzą przez clang-tidy (makra Catch2 dają szum), reszta ustawień jest wspólna.
    es_apply_warnings(${name}_tests)
    es_apply_hardening(${name}_tests)
    es_apply_sanitizers(${name}_tests)
    # Z ASan start całego serwera trwa wielokrotnie dłużej, a maszyny CI różnią się szybkością o połowę.
    set(test_timeout 60)
    if(ES_SANITIZE)
      set(test_timeout 180)
    endif()
    catch_discover_tests(${name}_tests
      TEST_PREFIX "${name}."
      TEST_SPEC "~[budget]"
      DISCOVERY_MODE PRE_TEST
      PROPERTIES LABELS fast TIMEOUT ${test_timeout})
    # Budżety wydajności (tag Catch2 [budget], ARCHITECTURE §10): etykieta perf, w CI tylko Release (preset *-perf).
    catch_discover_tests(${name}_tests
      TEST_PREFIX "${name}.perf."
      TEST_SPEC "[budget]"
      DISCOVERY_MODE PRE_TEST
      PROPERTIES LABELS perf TIMEOUT 600 RUN_SERIAL TRUE)
  endif()
endfunction()

# Ikona EmuStart w pliku programu.
function(es_app_icon target)
  if(WIN32)
    target_sources(${target} PRIVATE "${PROJECT_SOURCE_DIR}/assets/brand/emustart.rc")
  endif()
endfunction()

# es_add_executable(<nazwa> SOURCES ... [LINK ...])
function(es_add_executable name)
  cmake_parse_arguments(ARG "" "" "SOURCES;LINK" ${ARGN})
  add_executable(${name} ${ARG_SOURCES})
  es_app_icon(${name})
  target_link_libraries(${name} PRIVATE ${ARG_LINK})
  target_compile_features(${name} PRIVATE cxx_std_23)
  es_target_defaults(${name})
endfunction()
