#pragma once

// What plays and how (data/sound.toml, F2): effect recipes, music pieces, which
// game event uses each recipe, and the mixing settings.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "audio/synth.hpp"

namespace realms::audio {

struct AudioConfig {
    std::int32_t sample_rate = 0;
    std::int32_t latency_ms = 0;        // how far ahead of the sound card it runs
    std::int32_t max_voices = 0;
    std::int32_t master_percent = 0;
    std::int32_t effects_percent = 0;
    std::int32_t music_percent = 0;
    std::int32_t fade_ms = 0;           // cambio de pieza
    std::int32_t battle_hold_ms = 0;    // with no combat in sight for this long, peace returns
    std::int32_t hearing_margin_px = 0; // off screen it can be heard up to this distance
    std::int32_t pan_percent = 0;       // how wide the pan opens to the sides
    std::int32_t fire_interval_ms = 0;  // crackle of burning buildings
};

// Recipe (index in recipes) of each event; -1 = no sound.
struct EventSounds {
    std::int32_t melee_hit = -1;   // espada, hacha
    std::int32_t blunt_hit = -1;   // lanza, maza, herramienta
    std::int32_t shot = -1;        // arco o ballesta que dispara
    std::int32_t ranged_hit = -1;  // flecha o virote que acierta
    std::int32_t siege_hit = -1;   // ariete o trabuquete
    std::int32_t death = -1;
    std::int32_t collapse = -1;    // a building falls
    std::int32_t fire = -1;
    std::int32_t chop = -1;        // talar
    std::int32_t mine = -1;        // picar piedra o mineral
    std::int32_t build = -1;       // obra
    std::int32_t alarm = -1;       // they attack you, something is burning
    std::int32_t ready = -1;       // unidad lista
    std::int32_t built = -1;       // edificio terminado
    std::int32_t order = -1;       // orden dada
};

// Ambience (F2): loops that play according to what is in view. Recipes with loop_ms (-1 = none).
enum class AmbientSlot : std::uint8_t { Wind, Water, Birds, Night };
inline constexpr std::size_t kAmbientCount = 4;

struct AmbientSounds {
    std::int32_t wind = -1;   // siempre
    std::int32_t water = -1;  // with water in view
    std::int32_t birds = -1;  // with forest in view, by day
    std::int32_t night = -1;  // de noche (grillos)
    std::int32_t wind_percent = 0;
    std::int32_t water_percent = 0;
    std::int32_t birds_percent = 0;
    std::int32_t night_percent = 0;
    // With this % of the view being water (or forest) it already plays at full volume.
    std::int32_t water_full_percent = 1;
    std::int32_t forest_full_percent = 1;
    std::int32_t fade_ms = 0;  // how long it takes to follow the camera
    std::vector<std::string> water_terrains;   // terrain names that count as water
    std::vector<std::string> forest_terrains;  // ... and as forest (besides the trees)
};

struct SoundSpec {
    AudioConfig config;
    std::vector<SoundRecipe> recipes;
    std::vector<MusicPiece> music;
    std::int32_t peace_music = -1;   // index in music
    std::int32_t battle_music = -1;
    EventSounds events;
    AmbientSounds ambient;
};

}  // namespace realms::audio
