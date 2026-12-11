# es_srv_main: złożenie es-server (konfiguracja, dane serwera, usługi, nasłuchy, wątek zadań). main.cpp jest cienki,
# żeby złożenie dało się testować bez procesu.
es_add_library(es_srv_main
  ALIAS es::srv_main
  SOURCES
    src/config.cpp
    src/server.cpp
  PUBLIC_LINK
    es::srv_admin_ipc
    es::srv_http
    Boost::json
  TEST_SOURCES
    tests/test_config.cpp
    tests/test_server.cpp)

es_add_executable(es-server SOURCES main.cpp LINK es::srv_main es::common)
# es-imgdec obok es-server: serwer szuka dekodera grafik w swoim katalogu (5b-6).
add_dependencies(es-server es-imgdec)
add_custom_command(TARGET es-server POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:es-imgdec> $<TARGET_FILE_DIR:es-server>)
