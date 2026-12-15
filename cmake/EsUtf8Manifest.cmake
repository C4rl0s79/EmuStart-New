# 5c-26: każdy program projektu (klient, serwer, panel, pomocnicze, testy) z manifestem `activeCodePage=UTF-8`.
# Jedno przejście po wszystkich celach na końcu konfiguracji: nowy program dostaje manifest sam, bez pamiętania o tym
# w jego CMakeLists. Wołane raz, z głównego CMakeLists.txt, po wszystkich add_subdirectory.
function(es_utf8_manifest_all dir)
  get_property(targets DIRECTORY "${dir}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(t IN LISTS targets)
    get_target_property(type ${t} TYPE)
    if(type STREQUAL "EXECUTABLE")
      target_sources(${t} PRIVATE "${PROJECT_SOURCE_DIR}/cmake/utf8.manifest")
    endif()
  endforeach()
  get_property(subdirs DIRECTORY "${dir}" PROPERTY SUBDIRECTORIES)
  foreach(s IN LISTS subdirs)
    es_utf8_manifest_all("${s}")
  endforeach()
endfunction()
