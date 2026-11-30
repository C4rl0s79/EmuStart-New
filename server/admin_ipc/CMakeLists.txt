# es_srv_admin_ipc: panel lokalny po named pipe (ADR 0019) — serwer z kontrolami wywołującego i HTTP/1.1 oraz klient
# dla es-admin. Trasy /admin/* dochodzą w 3d-2 przez wstrzykiwany Handler.
es_add_library(es_srv_admin_ipc
  ALIAS es::srv_admin_ipc
  SOURCES
    src/caller.cpp
    src/pipe.cpp
  PUBLIC_LINK
    es::api
    es::common
    Boost::beast
  TEST_SOURCES
    tests/test_caller.cpp
    tests/test_pipe.cpp)
# Minimalny system: Windows 10 (Boost.Asio bez tej definicji zakłada Windows 7).
target_compile_definitions(es_srv_admin_ipc PUBLIC _WIN32_WINNT=0x0A00)
