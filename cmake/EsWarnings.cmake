# Ostrzeżenia jako błędy: MSVC /W4 /WX /permissive-, GCC/Clang -Wall -Wextra -Wpedantic -Werror.
include_guard(GLOBAL)

function(es_apply_warnings target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor
                                             /Zc:inline /Zc:throwingNew)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Wpedantic -Werror -Wshadow -Wconversion
                                             -Wsign-conversion
                                             # pominięte pola mają wartości domyślne w definicji typu
                                             -Wno-missing-field-initializers)
  endif()
endfunction()
