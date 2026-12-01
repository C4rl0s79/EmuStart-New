# Etap 3.0: es_srv_domain (encje, bez SQLite) i es_srv_infra (SQLite, migracje); reszta serwera dochodzi w PR-ach 3a-3d.
add_subdirectory(domain)
add_subdirectory(infra)
add_subdirectory(admin_ipc)
add_subdirectory(app)
add_subdirectory(http)
add_subdirectory(main)

# Stuby procesów pomocniczych (Etap 2): drukują wersję. es-server powstaje w main/ (Etap 3c-5a).
es_add_executable(es-extract SOURCES helpers/extract/main.cpp LINK es::common)
es_add_executable(es-imgdec SOURCES helpers/imgdec/main.cpp LINK es::common)
