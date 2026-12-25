# es_imgdec_client: dekodowanie grafik z internetu w izolowanym procesie `es-imgdec` (ADR 0020, T-65, T-66), wspólne dla
# serwera (grafiki GOG) i klienta (dostawcy, Etap 7). Kodeki linkuje tylko proces pomocniczy, statycznie (tryplet projektu).
# Testy: server/infra/tests/test_image_decoder.cpp.
find_package(WebP CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(GIF REQUIRED)
find_package(ZLIB REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(libjpeg-turbo CONFIG REQUIRED)

es_add_library(es_imgdec_client
  ALIAS es::imgdec_client
  SOURCES
    src/image_decoder.cpp
  PUBLIC_LINK
    es::api
    es::crypto
  PRIVATE_LINK
    es::common
    Boost::json
    Userenv)

es_add_executable(es-imgdec SOURCES helper/main.cpp
  LINK es::common WebP::webp WebP::webpdecoder WebP::webpdemux WebP::libwebpmux PNG::PNG GIF::GIF ZLIB::ZLIB zstd::libzstd
       $<IF:$<TARGET_EXISTS:libjpeg-turbo::turbojpeg>,libjpeg-turbo::turbojpeg,libjpeg-turbo::turbojpeg-static>
       ws2_32)
