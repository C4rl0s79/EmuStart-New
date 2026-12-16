# Etap 3.0: es_srv_domain (encje, bez SQLite) i es_srv_infra (SQLite, migracje); reszta serwera dochodzi w PR-ach 3a-3d.
# Kodeki es-imgdec (Etap 3c-6); testy ImageDecoder w infra generują nimi obrazy wejściowe.
find_package(WebP CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(libjpeg-turbo CONFIG REQUIRED)
set(ES_TURBOJPEG $<IF:$<TARGET_EXISTS:libjpeg-turbo::turbojpeg>,libjpeg-turbo::turbojpeg,libjpeg-turbo::turbojpeg-static>)

add_subdirectory(domain)
add_subdirectory(infra)
add_subdirectory(admin_ipc)
add_subdirectory(app)
add_subdirectory(gog)
add_subdirectory(gog_adopt)
add_subdirectory(emu)
add_subdirectory(http)
add_subdirectory(main)

# es-imgdec (Etap 3c-6, ADR 0020): dekodowanie grafik w izolowanym procesie; kodeki statycznie (tryplet projektu).
es_add_executable(es-imgdec SOURCES helpers/imgdec/main.cpp
  LINK es::common WebP::webp WebP::webpdecoder PNG::PNG ${ES_TURBOJPEG} ws2_32)

# Stub procesu pomocniczego (Etap 2): drukuje wersję. Logika es-extract w etapie 5.
es_add_executable(es-extract SOURCES helpers/extract/main.cpp LINK es::common)
