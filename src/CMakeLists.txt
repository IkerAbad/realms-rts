# Dependency graph. The arrows only point down:
#
#   realms (executable)
#    ├── realms_render ──── realms_platform ── SDL3
#    │      ├── imgui, shaders (dxc)
#    │      └── realms_render_core          <- projection, atlas, scene: no SDL
#    ├── realms_game_core ── toml++, realms_render_core, realms_net (sockets: no SDL)
#    └── realms_sim ── EnTT                  <- no SDL, no I/O, no floating point
#
# realms_sim does not link SDL: an #include <SDL3/...> in src/sim/ does not compile.

# --- Pure simulation -----------------------------------------------------------
add_library(realms_sim STATIC
    sim/ai.cpp
    sim/combat.cpp
    sim/economy.cpp
    sim/fire.cpp
    sim/supply.cpp
    sim/medicine.cpp
    sim/disease.cpp
    sim/morale.cpp
    sim/fatigue.cpp
    sim/garrison.cpp
    sim/climb.cpp
    sim/formation.cpp
    sim/market.cpp
    sim/vision.cpp
    sim/map_gen.cpp
    sim/movement.cpp
    sim/path/flow_field.cpp
    sim/path/grid.cpp
    sim/path/hpa.cpp
    sim/tile_map.cpp
    sim/objectives.cpp
    sim/world.cpp)
target_include_directories(realms_sim PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(realms_sim PUBLIC EnTT::EnTT)
realms_set_warnings(realms_sim)

# --- Sound (F2): synthesis and mixing, no SDL -----------------------------------
add_library(realms_audio STATIC
    audio/synth.cpp
    audio/mixer.cpp
    audio/bank.cpp)
target_include_directories(realms_audio PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
realms_set_warnings(realms_audio)

# --- Network (E1): our own TCP sockets, no dependencies ---------------------------
add_library(realms_net STATIC
    net/socket.cpp)
target_include_directories(realms_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
    target_link_libraries(realms_net PRIVATE ws2_32)
endif()
realms_set_warnings(realms_net)

# --- Presentation without a GPU (tested without a window) -----------------------
add_library(realms_render_core STATIC
    render/art.cpp
    render/atlas.cpp
    render/scene.cpp)
target_link_libraries(realms_render_core PUBLIC realms_sim)
realms_set_warnings(realms_render_core)

# --- Game core without a platform (fixed step, configuration, camera, selection)
add_library(realms_game_core STATIC
    game/camera_control.cpp
    game/config.cpp
    game/fixed_step.cpp
    game/replay.cpp
    game/wire.cpp
    game/lockstep.cpp
    game/sound_director.cpp
    game/campaign.cpp
    game/crash_report.cpp
    game/fuzz.cpp
    game/i18n.cpp
    game/options.cpp
    game/scenario.cpp
    game/alerts.cpp
    game/minimap.cpp
    game/selection.cpp)
target_link_libraries(realms_game_core
    PUBLIC realms_sim realms_render_core realms_net realms_audio
    PRIVATE tomlplusplus::tomlplusplus)
realms_set_warnings(realms_game_core)

# --- Profiling -----------------------------------------------------------------
add_library(realms_profile INTERFACE)
if(REALMS_TRACY)
    target_compile_definitions(realms_profile INTERFACE REALMS_TRACY)
    target_link_libraries(realms_profile INTERFACE Tracy::TracyClient)
endif()

# Without REALMS_BUILD_GAME it ends here: what follows needs SDL3, imgui, spdlog and dxc.
if(NOT REALMS_BUILD_GAME)
    return()
endif()

include(Shaders)

# --- Platform ------------------------------------------------------------------
add_library(realms_platform STATIC
    platform/window.cpp
    platform/audio.cpp)
target_include_directories(realms_platform PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(realms_platform PUBLIC SDL3::SDL3 realms_profile realms_audio)
realms_set_warnings(realms_platform)

# --- Presentation with a GPU ---------------------------------------------------
add_library(realms_render STATIC
    render/renderer.cpp)
realms_add_shaders(realms_render
    NAMESPACE realms::render::shaders
    SHADERS
        sprite_vert:render/shaders/sprite.vert.hlsl:vs
        sprite_frag:render/shaders/sprite.frag.hlsl:ps)
target_link_libraries(realms_render
    PUBLIC realms_render_core realms_platform
    PRIVATE imgui::imgui spdlog::spdlog)
realms_set_warnings(realms_render)

# --- Executable ----------------------------------------------------------------
add_executable(realms
    game/main.cpp
    game/app.cpp)
target_link_libraries(realms PRIVATE realms_game_core realms_render realms_platform imgui::imgui spdlog::spdlog)
realms_set_warnings(realms)

# data/ is copied next to the executable: the binary finds its data without depending
# on the working directory.
add_custom_command(TARGET realms POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${PROJECT_SOURCE_DIR}/data $<TARGET_FILE_DIR:realms>/data
    COMMENT "Copying data/ next to the executable")
