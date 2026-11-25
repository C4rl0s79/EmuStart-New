# Sanitizery (tylko GCC/Clang): -DES_SANITIZE="address;undefined".
include_guard(GLOBAL)

function(es_apply_sanitizers target)
  if(NOT ES_SANITIZE)
    return()
  endif()
  if(MSVC)
    message(FATAL_ERROR "ES_SANITIZE nie jest obsługiwane dla MSVC")
  endif()
  string(REPLACE ";" "," _list "${ES_SANITIZE}")
  target_compile_options(${target} PRIVATE -fsanitize=${_list} -fno-omit-frame-pointer
                                           -fno-sanitize-recover=all)
  target_link_options(${target} PRIVATE -fsanitize=${_list})
endfunction()
