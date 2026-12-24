# es_srv_main: złożenie es-server (konfiguracja, dane serwera, usługi, nasłuchy, wątek zadań). main.cpp jest cienki,
# żeby złożenie dało się testować bez procesu.
es_add_library(es_srv_main
  ALIAS es::srv_main
  SOURCES
    src/config.cpp
    src/log_file.cpp
    src/server.cpp
    src/start_progress.cpp
  PUBLIC_LINK
    es::srv_admin_ipc
    es::srv_http
    es::storage
    Boost::json
  TEST_SOURCES
    tests/test_config.cpp
    tests/test_log_file.cpp
    tests/test_server.cpp
    tests/test_start_progress.cpp)

es_add_executable(es-server SOURCES main.cpp LINK es::srv_main es::common es::update)
# es-imgdec, es-extract i es-launcher obok es-server: serwer szuka narzędzi w swoim katalogu (5b-6, 6b-2, 8-3).
add_dependencies(es-server es-imgdec es-extract es-launcher)
add_custom_command(TARGET es-server POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:es-imgdec> $<TARGET_FILE_DIR:es-server>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:es-extract> $<TARGET_FILE_DIR:es-server>
  COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:es-launcher> $<TARGET_FILE_DIR:es-server>)
