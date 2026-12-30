# Flagi utwardzające (THREAT-MODEL R2-07).
#   MSVC:  /GS /guard:cf /DYNAMICBASE /NXCOMPAT /CETCOMPAT
#   Linux: -fstack-protector-strong -D_FORTIFY_SOURCE=2 -fPIE -Wl,-z,relro,-z,now
include_guard(GLOBAL)

function(es_apply_hardening target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /GS $<$<NOT:$<CONFIG:Debug>>:/guard:cf>)
    target_link_options(${target} PRIVATE /DYNAMICBASE /NXCOMPAT /CETCOMPAT
                                          $<$<NOT:$<CONFIG:Debug>>:/guard:cf>)
  elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(${target} PRIVATE -fstack-protector-strong $<IF:$<PLATFORM_ID:Android>,-fPIC,-fPIE>)
    # _FORTIFY_SOURCE wymaga optymalizacji i nie łączy się z ASan.
    if(NOT ES_SANITIZE)
      target_compile_options(${target} PRIVATE
        $<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE>
        $<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=2>)
    endif()
    target_link_options(${target} PRIVATE $<$<NOT:$<PLATFORM_ID:Android>>:-pie> -Wl,-z,relro,-z,now)
  endif()
endfunction()
