# Etap 3.0: es_srv_domain (encje, bez SQLite) i es_srv_infra (SQLite, migracje); reszta serwera dochodzi w PR-ach 3a-3d.
# Kodeki do testów ImageDecoder w infra: generują nimi obrazy wejściowe (sam es-imgdec: libs/imgdec).
find_package(WebP CONFIG REQUIRED)
find_package(zstd CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(GIF REQUIRED)
find_package(libjpeg-turbo CONFIG REQUIRED)
set(ES_TURBOJPEG $<IF:$<TARGET_EXISTS:libjpeg-turbo::turbojpeg>,libjpeg-turbo::turbojpeg,libjpeg-turbo::turbojpeg-static>)

add_subdirectory(domain)
add_subdirectory(infra)
add_subdirectory(admin_ipc)
add_subdirectory(app)
add_subdirectory(gog)
add_subdirectory(emu)
add_subdirectory(http)
add_subdirectory(main)
