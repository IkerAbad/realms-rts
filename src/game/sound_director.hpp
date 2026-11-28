#pragma once

// What plays at each moment (F2). It translates what happens in the match (blows, shots,
// casualties, collapses, construction, fire, alerts, orders) into sounds with volume and pan
// according to where it happens on screen, and chooses the music: peace, or battle if there is combat
// in view. Pure: it does not touch SDL; what it decides is collected with take().

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "audio/bank.hpp"
#include "audio/sound_spec.hpp"
#include "game/alerts.hpp"
#include "game/config.hpp"
#include "render/projection.hpp"
#include "sim/world.hpp"

namespace realms::game {

enum class WorkSound : std::uint8_t { Chop, Mine, Build };

// What is in view, for the ambience: explored tiles on screen and how many are water or
// forest (terrain or tree), and the daylight.
struct AmbientView {
    std::int32_t tiles = 0;
    std::int32_t water = 0;
    std::int32_t forest = 0;
    std::int32_t daylight_percent = 100;
};

class SoundDirector {
public:
    // Screen position of a map point, or nothing if the player does not see it.
    using Locate = std::function<std::optional<render::Vec2>(sim::Position)>;

    SoundDirector(const audio::SoundSpec& spec, const GameData& data);

    // After each tick: blows, shots, casualties, collapses and finished construction of player me.
    void on_tick(const sim::Snapshot& prev, const sim::Snapshot& curr, sim::PlayerId me, const Locate& locate,
                 render::Vec2 screen, double now_ms);
    void on_alert(AlertKind kind, double now_ms);
    void on_order(double now_ms);
    // Tool stroke of a working figure.
    void on_work(WorkSound kind, render::Vec2 at, render::Vec2 screen, double now_ms);
    // Crackle of the burning buildings in view (screen positions).
    void on_fires(const std::vector<render::Vec2>& burning, render::Vec2 screen, double now_ms);

    [[nodiscard]] std::vector<audio::SoundCue> take();
    // Piece playing now (index in SoundSpec::music).
    [[nodiscard]] std::int32_t music(double now_ms) const noexcept;

    // Ambience: which terrains count as water or forest, and the volume 0..1 of each loop
    // (by AmbientSlot), which follows what is in view over fade_ms.
    [[nodiscard]] bool water_terrain(sim::TerrainId t) const noexcept { return t < water_.size() && water_[t] != 0; }
    [[nodiscard]] bool forest_terrain(sim::TerrainId t) const noexcept { return t < forest_.size() && forest_[t] != 0; }
    void on_view(const AmbientView& view, double now_ms);
    [[nodiscard]] const std::array<float, audio::kAmbientCount>& ambient() const noexcept { return ambient_; }

private:
    void cue(std::int32_t recipe, float volume, float pan, double now_ms);
    void cue_at(std::int32_t recipe, render::Vec2 at, render::Vec2 screen, double now_ms);
    [[nodiscard]] std::int32_t hit_sound(const sim::SnapshotHit& h) const;

    const audio::SoundSpec* spec_;
    const GameData* data_;
    std::vector<double> last_played_;  // per recipe: last time (ms)
    std::vector<audio::SoundCue> cues_;
    double last_combat_ms_ = -1.0e9;
    std::vector<std::uint8_t> water_;   // per terrain
    std::vector<std::uint8_t> forest_;
    std::array<float, audio::kAmbientCount> ambient_{};
    double last_view_ms_ = -1.0;
};

}  // namespace realms::game
