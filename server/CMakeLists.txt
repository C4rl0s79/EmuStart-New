# Etap 3.0: es_srv_domain (encje, bez SQLite) i es_srv_infra (SQLite, migracje); reszta serwera dochodzi w PR-ach 3a-3d.
add_subdirectory(domain)
add_subdirectory(infra)
add_subdirectory(admin_ipc)
add_subdirectory(app)
add_subdirectory(http)

# Stuby plików wykonywalnych serwera (Etap 2): drukują wersję. Logika w Etapie 3 (ARCHITECTURE §7).
es_add_executable(es-server SOURCES main/main.cpp LINK es::common es::api)
es_add_executable(es-extract SOURCES helpers/extract/main.cpp LINK es::common)
es_add_executable(es-imgdec SOURCES helpers/imgdec/main.cpp LINK es::common)
