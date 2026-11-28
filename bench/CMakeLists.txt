# Banco de rendimiento de la simulación (M2): 1000 y 2000 unidades, criterio de 50 ms
# por tick. Se ejecuta en CI en Release; en Debug los números no significan nada.
add_executable(realms_bench realms_bench.cpp)
target_link_libraries(realms_bench PRIVATE realms_sim realms_game_core)
realms_set_warnings(realms_bench)

# Torneo entre perfiles de IA (M7): mide si un perfil gana a otro.
add_executable(realms_ai_match realms_ai_match.cpp)
target_link_libraries(realms_ai_match PRIVATE realms_sim realms_game_core)
realms_set_warnings(realms_ai_match)

# Hoja de arte (F1): todo el arte generado por código en una imagen, para revisarlo.
add_executable(realms_art_sheet realms_art_sheet.cpp)
target_link_libraries(realms_art_sheet PRIVATE realms_game_core realms_render_core)
realms_set_warnings(realms_art_sheet)

# Sonidos en WAV (F2): cada receta y cada pieza, para oírlas sin abrir el juego.
add_executable(realms_sound_wav realms_sound_wav.cpp)
target_link_libraries(realms_sound_wav PRIVATE realms_game_core realms_audio)
realms_set_warnings(realms_sound_wav)

# Pruebas aleatorias de órdenes largas (G2): varias semillas, partidas y capítulos.
add_executable(realms_fuzz realms_fuzz.cpp)
target_link_libraries(realms_fuzz PRIVATE realms_sim realms_game_core)
realms_set_warnings(realms_fuzz)

# Inicios de partida: qué rodea a cada inicio en cada mapa (equidad de los mapas).
add_executable(realms_start_report realms_start_report.cpp)
target_link_libraries(realms_start_report PRIVATE realms_sim realms_game_core)
realms_set_warnings(realms_start_report)
