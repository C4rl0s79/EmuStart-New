# es_cli_infra: infrastruktura klienta bez Qt (ARCHITECTURE §8): katalog <root>, device.bin (DPAPI), baza klienta.
es_add_library(es_cli_infra
  ALIAS es::cli_infra
  SOURCES
    src/accounts.cpp
    src/client_db.cpp
    src/device_file.cpp
    src/game_window.cpp
    src/retroarch_command.cpp
    src/package_files.cpp
    src/package_store.cpp
    src/pads.cpp
    src/process.cpp
  PUBLIC_LINK
    es::api
    es::common
    es::crypto
    es::db
  PRIVATE_LINK
    es::storage
    Boost::json
    $<$<PLATFORM_ID:Windows>:Crypt32>
    $<$<PLATFORM_ID:Windows>:User32>
    $<$<PLATFORM_ID:Windows>:Dinput8>
    $<$<PLATFORM_ID:Windows>:Dxguid>
    $<$<PLATFORM_ID:Windows>:Xinput>
  TEST_SOURCES
    tests/test_accounts.cpp
    tests/test_client_db.cpp
    tests/test_device_file.cpp
    tests/test_package_files.cpp
    tests/test_process.cpp)

# Program testowy uruchamiania (drzewo procesów) dla testów es_cli_infra i es_cli_app.
if(ES_BUILD_TESTS)
  add_executable(es_launch_probe tests/launch_probe.cpp)
  es_apply_warnings(es_launch_probe)
  if(TARGET es_cli_infra_tests)
    add_dependencies(es_cli_infra_tests es_launch_probe)
    target_compile_definitions(es_cli_infra_tests PRIVATE ES_LAUNCH_PROBE=L"$<TARGET_FILE:es_launch_probe>")
  endif()
endif()
