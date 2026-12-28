# Paczka gotowa do uruchomienia bez instalowania czegokolwiek (5c-18): `cmake --install <build> --prefix <dir>`
# składa `<dir>/klient` i `<dir>/serwer` z bibliotekami Qt (DLL, moduły QML, wtyczki) i bibliotekami
# uruchomieniowymi Visual C++ obok programów. Zależności vcpkg są statyczne (triplet x64-windows-static-md).
# Komponenty: `klient`, `serwer` (`cmake --install … --component klient`).

if(NOT WIN32)
  return()
endif()

install(TARGETS es-server es-imgdec es-extract es-admin-cli es-launcher RUNTIME DESTINATION serwer COMPONENT serwer)
install(DIRECTORY "${CMAKE_SOURCE_DIR}/server/data/"
        DESTINATION serwer/data
        COMPONENT serwer
        FILES_MATCHING PATTERN "*.json")

# Biblioteki uruchomieniowe Visual C++ obok programów (bez instalatora „Visual C++ Redistributable”); UCRT jest w
# Windows 10/11.
set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP ON)
include(InstallRequiredSystemLibraries)
install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION serwer COMPONENT serwer)

if(TARGET es-client)
  install(TARGETS es-client es-padtest es-launcher es-elevate es-extract es-imgdec RUNTIME DESTINATION klient COMPONENT klient)
  install(FILES "${PROJECT_SOURCE_DIR}/client/data/xbox_hdd.qcow2.zip" DESTINATION klient COMPONENT klient)
  install(TARGETS es-admin RUNTIME DESTINATION serwer COMPONENT serwer)
  install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} DESTINATION klient COMPONENT klient)

  # Qt obok programu: DLL, wtyczki (platforma, obrazy), moduły QML oraz `qt.conf` wskazujący podkatalogi.
  set(_es_qt_conf "${CMAKE_BINARY_DIR}/es-package-qt.conf")
  file(WRITE "${_es_qt_conf}" "[Paths]\nPlugins = plugins\nQmlImports = qml\n")
  foreach(app IN ITEMS es-client es-admin)
    set(dir klient)
    set(component klient)
    if(app STREQUAL "es-admin")
      set(dir serwer)
      set(component serwer)
    endif()
    install(FILES "${_es_qt_conf}" DESTINATION "${dir}" RENAME qt.conf COMPONENT ${component})
    qt6_generate_deploy_script(
      TARGET ${app}
      OUTPUT_SCRIPT deploy_script
      CONTENT "
qt_deploy_qml_imports(TARGET ${app} PLUGINS_FOUND plugins QML_DIR \"${dir}/qml\" PLUGINS_DIR \"${dir}\")
qt_deploy_runtime_dependencies(
    EXECUTABLE \"${dir}/$<TARGET_FILE_NAME:${app}>\"
    ADDITIONAL_MODULES \${plugins}
    BIN_DIR \"${dir}\"
    LIB_DIR \"${dir}\"
    PLUGINS_DIR \"${dir}/plugins\"
    QML_DIR \"${dir}/qml\"
    NO_TRANSLATIONS
    NO_COMPILER_RUNTIME
    DEPLOY_TOOL_OPTIONS --skip-plugin-types qmltooling)
")
    install(SCRIPT "${deploy_script}" COMPONENT ${component})
  endforeach()
endif()
