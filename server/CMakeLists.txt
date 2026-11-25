# Stuby plików wykonywalnych serwera (Etap 2): drukują wersję. Logika w Etapie 3 (ARCHITECTURE §7).
es_add_executable(es-server SOURCES main/main.cpp LINK es::common es::api)
es_add_executable(es-extract SOURCES helpers/extract/main.cpp LINK es::common)
es_add_executable(es-imgdec SOURCES helpers/imgdec/main.cpp LINK es::common)
