# es_cli_app: przypadki użycia klienta bez Qt (ARCHITECTURE §8). Rejestracja urządzenia, sesja, synchronizacja biblioteki.
# Testy uruchamiają prawdziwy es-server w procesie (es_srv_main) i zakładają konta przez panel na pipe.
find_package(LibArchive REQUIRED)  # ZIP w teście aktualizacji klienta
es_add_library(es_cli_app
  ALIAS es::cli_app
  SOURCES
    src/account_prefs.cpp
    src/art_provider.cpp
    src/art_sources.cpp
    src/art_sync.cpp
    src/igdb.cpp
    src/wikidata.cpp
    src/client_update.cpp
    src/account_settings.cpp
    src/collections.cpp
    src/save_states.cpp
    src/save_sync.cpp
    src/series_art.cpp
    src/series_sync.cpp
    src/device_approvals.cpp
    src/emu_config.cpp
    src/achievements.cpp
    src/emu_input.cpp
    src/emu_launcher.cpp
    src/emu_session.cpp
    src/emu_profile.cpp
    src/save_swap.cpp
    src/enrollment.cpp
    src/found_games.cpp
    src/game_actions.cpp
    src/gog_elevated.cpp
    src/gog_elevated_windows.cpp
    src/gog_exec.cpp
    src/gog_finalizer.cpp
    src/gog_inno.cpp
    src/gog_redist.cpp
    src/eta.cpp
    src/media_sync.cpp
    src/gog_saves.cpp
    src/gog_script.cpp
    src/gog_windows.cpp
    src/launcher.cpp
    src/library_sync.cpp
    src/package_installer.cpp
    src/rom_prepare.cpp
    src/runtime_provisioner.cpp
    src/iidb_art.cpp
    src/libretro_art.cpp
    src/steam_library.cpp
    src/system_logos.cpp
    src/thegamesdb_art.cpp
    src/update_scheduler.cpp
  PUBLIC_LINK
    es::api
    es::archive
    es::cli_infra
    es::imgdec_client
    es::manifest
    es::net
    es::storage
    es::update
  TEST_SOURCES
    tests/test_account_prefs.cpp
    tests/test_admin_events.cpp
    tests/test_art_provider.cpp
    tests/test_art_sources.cpp
    tests/test_art_sync.cpp
    tests/test_igdb.cpp
    tests/test_client_update.cpp
    tests/test_account_settings.cpp
    tests/test_collections.cpp
    tests/test_save_states.cpp
    tests/test_save_sync.cpp
    tests/test_series_art.cpp
    tests/test_series_sync.cpp
    tests/test_device_approvals.cpp
    tests/test_achievements.cpp
    tests/test_emu_input.cpp
    tests/test_emu_launcher.cpp
    tests/test_emu_session.cpp
    tests/test_emu_profile.cpp
    tests/test_save_swap.cpp
    tests/test_enrollment.cpp
    tests/test_found_games.cpp
    tests/test_game_actions.cpp
    tests/test_gog_elevated.cpp
    tests/test_gog_exec.cpp
    tests/test_gog_finalizer.cpp
    tests/test_gog_inno.cpp
    tests/test_gog_redist.cpp
    tests/test_eta.cpp
    tests/test_media_sync.cpp
    tests/test_gog_saves.cpp
    tests/test_gog_script.cpp
    tests/test_launcher.cpp
    tests/test_library_sync.cpp
    tests/test_package_installer.cpp
    tests/test_portability.cpp
    tests/test_rom_prepare.cpp
    tests/test_runtime_provisioner.cpp
    tests/test_iidb_art.cpp
    tests/test_libretro_art.cpp
    tests/test_steam_library.cpp
    tests/test_system_logos.cpp
    tests/test_thegamesdb_art.cpp
    tests/test_chunk_budget.cpp
    tests/test_ws_budget.cpp
    tests/test_updates.cpp
  TEST_LINK
    es::srv_main
    LibArchive::LibArchive
    OpenSSL::Crypto
    ZLIB::ZLIB
    liblzma::liblzma)
target_link_libraries(es_cli_app PRIVATE ZLIB::ZLIB liblzma::liblzma)  # nagłówek Inno (5c-35d)
target_link_libraries(es_cli_app PRIVATE advapi32 shell32 ole32 wintrust crypt32 OpenSSL::Crypto)  # rejestr, UAC, foldery, Authenticode
if(MSVC AND TARGET es_cli_app_tests)
  target_compile_options(es_cli_app_tests PRIVATE /bigobj)
endif()
if(TARGET es_cli_app_tests)
  add_dependencies(es_cli_app_tests es_launch_probe es-extract)
  target_compile_definitions(es_cli_app_tests PRIVATE ES_LAUNCH_PROBE="$<TARGET_FILE:es_launch_probe>"
    ES_EXTRACT_EXE="$<TARGET_FILE:es-extract>"
    ES_SERVER_DATA_DIR="${CMAKE_SOURCE_DIR}/server/data")
  target_link_libraries(es_cli_app_tests PRIVATE shell32 ole32 psapi)  # SHGetKnownFolderPath, GetProcessMemoryInfo
endif()
