# Sanitizery: -DES_SANITIZE=address (MSVC, jedyna platforma projektu — decyzja użytkownika 2026-11-27).
# MSVC obsługuje tylko AddressSanitizer (/fsanitize=address); UBSan i inne nie istnieją w MSVC.
include_guard(GLOBAL)

function(es_apply_sanitizers target)
  if(NOT ES_SANITIZE)
    return()
  endif()
  if(NOT MSVC)
    message(FATAL_ERROR "ES_SANITIZE jest obsługiwane tylko dla MSVC (projekt buduje się wyłącznie na Windows)")
  endif()
  if(NOT ES_SANITIZE STREQUAL "address")
    message(FATAL_ERROR "MSVC obsługuje tylko ES_SANITIZE=address, podano: ${ES_SANITIZE}")
  endif()
  target_compile_options(${target} PRIVATE /fsanitize=address /Zi)
  # Biblioteki z vcpkg (Catch2, OpenSSL) nie są budowane z ASan; adnotacje kontenerów STL muszą być wyłączone,
  # inaczej linker zgłasza LNK2038 (niezgodność 'annotate_string' / 'annotate_vector' / 'annotate_optional').
  # _DISABLE_STL_ANNOTATION (yvals_core.h) wyłącza wszystkie naraz, także adnotacje dodane w nowszych MSVC.
  target_compile_definitions(${target} PRIVATE _DISABLE_STL_ANNOTATION)
  # ASan wymaga linkowania bez /INCREMENTAL.
  target_link_options(${target} PRIVATE /INCREMENTAL:NO /DEBUG)
endfunction()
