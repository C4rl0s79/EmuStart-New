# es-padtest: mały program do sprawdzania padów (6b-21). Stoi obok klienta i korzysta z jego bibliotek Qt.
qt_add_executable(es-padtest WIN32 main.cpp pad_probe.cpp pad_probe.hpp)
qt_add_qml_module(es-padtest URI EsPadTest VERSION 1.0 RESOURCE_PREFIX /qt/qml QML_FILES PadTest.qml
                  DEPENDENCIES QtQuick)
target_link_libraries(es-padtest PRIVATE es::common Qt6::Quick Xinput User32)
if(SDL3_FOUND)
  target_link_libraries(es-padtest PRIVATE SDL3::SDL3)
  target_compile_definitions(es-padtest PRIVATE ES_HAVE_SDL3)
endif()
target_compile_features(es-padtest PRIVATE cxx_std_23)
es_target_defaults(es-padtest)
es_app_icon(es-padtest)
if(MSVC)
  target_compile_options(es-padtest PRIVATE /wd4702)  # jak es_ui: kod generowany przez Qt
endif()
