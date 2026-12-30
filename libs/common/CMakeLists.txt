configure_file(include/es/common/version.hpp.in "${CMAKE_CURRENT_BINARY_DIR}/generated/es/common/version.hpp" @ONLY)

es_add_library(es_common
  ALIAS es::common
  SOURCES
    src/casefold.cpp
    src/cmdline.cpp
    src/diag.cpp
    src/error_text.cpp
    src/file_ops.cpp
    src/path.cpp
    src/redact.cpp
    src/result.cpp
    src/url.cpp
    src/utf8.cpp
  TEST_SOURCES
    tests/test_casefold.cpp
    tests/test_diag.cpp
    tests/test_error_text.cpp
    tests/test_file_ops.cpp
    tests/test_path.cpp
    tests/test_path_edge.cpp
    tests/test_path_messages.cpp
    tests/test_redact.cpp
    tests/test_redact_edge.cpp
    tests/test_redact_fixes.cpp
    tests/test_url.cpp
    tests/test_utf8.cpp
  TEST_LINK
    Boost::beast)

target_include_directories(es_common PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
