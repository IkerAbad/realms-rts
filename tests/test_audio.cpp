// Own sound (F2): synthesis, music, mixer, sound director and data.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include <doctest/doctest.h>

#include "audio/bank.hpp"
#include "audio/mixer.hpp"
#include "audio/synth.hpp"
#include "game/config.hpp"
#include "game/sound_director.hpp"

using realms::audio::Layer;
using realms::audio::Mixer;
using realms::audio::SoundRecipe;
using realms::audio::Wave;

namespace {

constexpr std::int32_t kRate = 48000;

const realms::game::GameData& game_data() {
    static const realms::game::GameData data = [] {
        auto d = realms::game::load_game_data(REALMS_DATA_DIR);
        REQUIRE_MESSAGE(d.has_value(), (d ? std::string() : d.error()));
        return std::move(*d);
    }();
    return data;
}

SoundRecipe tone(Wave wave, std::int32_t hz, std::int32_t decay_ms) {
    SoundRecipe r;
    r.name = "test";
    Layer l;
    l.wave = wave;
    l.freq_start_hz = hz;
    l.freq_end_hz = hz;
    l.attack_ms = 1;
    l.decay_ms = decay_ms;
    l.volume_percent = 50;
    r.layers.push_back(l);
    return r;
}

// Upward zero crossings: twice the frequency per second of a pure tone... once.
std::int32_t rising_crossings(const std::vector<float>& s) {
    std::int32_t n = 0;
    for (std::size_t i = 1; i < s.size(); ++i) {
        n += s[i - 1] < 0.0f && s[i] >= 0.0f ? 1 : 0;
    }
    return n;
}

}  // namespace

TEST_CASE("Synthesis: the requested pitch, without going past ±1, and the same every time") {
    const auto r = tone(Wave::Sine, 440, 1000);
    const auto a = realms::audio::render(r, kRate, 0, 7);
    const auto b = realms::audio::render(r, kRate, 0, 7);
    CHECK(a == b);
    CHECK(a.size() >= static_cast<std::size_t>(kRate));  // 1 ms of attack + 1 s of decay
    CHECK(std::ranges::all_of(a, [](float x) { return x >= -1.0f && x <= 1.0f; }));
    // One second of 440 Hz: about 440 upward zero crossings.
    const std::vector<float> first_second(a.begin(), a.begin() + kRate);
    CHECK(std::abs(rising_crossings(first_second) - 440) <= 2);
    // An octave up (1200 cents), twice as many.
    const auto up = realms::audio::render(r, kRate, 1200, 7);
    const std::vector<float> up_second(up.begin(), up.begin() + kRate);
    CHECK(std::abs(rising_crossings(up_second) - 880) <= 3);
    // The envelope decays: the end is almost silence.
    CHECK(std::abs(a[a.size() - 10]) < 0.01f);
}

TEST_CASE("Synthesis: the noise changes with the seed; the low-pass filter dampens it") {
    const auto r = tone(Wave::Noise, 0, 200);
    CHECK(realms::audio::render(r, kRate, 0, 1) != realms::audio::render(r, kRate, 0, 2));
    auto low = r;
    low.layers[0].lowpass_hz = 200;
    const auto raw = realms::audio::render(r, kRate, 0, 1);
    const auto filtered = realms::audio::render(low, kRate, 0, 1);
    const auto energy = [](const std::vector<float>& s) {
        double e = 0.0;
        for (const float x : s) {
            e += static_cast<double>(x) * static_cast<double>(x);
        }
        return e;
    };
    CHECK(energy(filtered) < energy(raw) * 0.5);
}

TEST_CASE("Music: it lasts what its bars say, is deterministic and does not clip") {
    const auto& d = game_data();
    REQUIRE(d.sound.music.size() >= 2);
    for (const auto& m : d.sound.music) {
        CAPTURE(m.name);
        const auto a = realms::audio::compose(m, kRate);
        const double seconds = 60.0 / m.tempo_bpm * m.beats_per_bar * m.bars;
        CHECK(std::abs(static_cast<double>(a.size()) / kRate - seconds) < 0.01);
        CHECK(std::ranges::all_of(a, [](float x) { return std::isfinite(x) && x >= -1.0f && x <= 1.0f; }));
        // It plays (it is not silence) and does not stay pinned to the ceiling.
        const auto loud = std::ranges::count_if(a, [](float x) { return std::abs(x) > 0.99f; });
        CHECK(loud < static_cast<std::ptrdiff_t>(a.size() / 100));
        CHECK(std::ranges::any_of(a, [](float x) { return std::abs(x) > 0.1f; }));
    }
    CHECK(realms::audio::compose(d.sound.music[0], kRate) == realms::audio::compose(d.sound.music[0], kRate));
    // Two different pieces do not sound alike.
    CHECK(realms::audio::compose(d.sound.music[0], kRate) != realms::audio::compose(d.sound.music[1], kRate));
}

TEST_CASE("Mixer: pan, stealing the weakest voice, and music that repeats and crossfades") {
    Mixer mixer(2);
    const auto one = mixer.add(std::vector<float>(100, 0.5f));
    mixer.play(one, 1.0f, -1.0f);  // all the way left
    std::vector<float> out(20);
    mixer.mix(out);
    CHECK(out[0] > 0.4f);
    CHECK(std::abs(out[1]) < 1e-6f);
    // With two voices full, a louder third one replaces the weakest; a
    // weaker one is dropped.
    Mixer m2(2);
    const auto s = m2.add(std::vector<float>(1000, 0.1f));
    m2.play(s, 0.2f, 0.0f);
    m2.play(s, 0.3f, 0.0f);
    m2.play(s, 0.1f, 0.0f);  // weaker than all: out
    CHECK(m2.active_voices() == 2);
    std::vector<float> before(2);
    m2.mix(before);
    m2.play(s, 0.9f, 0.0f);  // replaces the 0.2 one
    std::vector<float> after(2);
    m2.mix(after);
    CHECK(after[0] > before[0]);
    // A voice ends on its own.
    std::vector<float> rest(4000);
    m2.mix(rest);
    CHECK(m2.active_voices() == 0);
    // Music: it repeats when it ends and the change of piece crossfades without jumps in volume.
    Mixer m3(1);
    const auto a = m3.add(std::vector<float>(10, 0.5f));
    const auto b = m3.add(std::vector<float>(10, -0.5f));
    m3.set_music(a, 1);
    std::vector<float> loop(60);
    m3.mix(loop);
    CHECK(loop[58] > 0.3f);  // still playing after several turns
    m3.set_music(b, 20);
    std::vector<float> fade(60);
    m3.mix(fade);
    CHECK(fade[0] > 0.0f);           // at the start, almost all the old one
    CHECK(std::abs(fade[20]) < 0.1f);  // halfway, they balance out
    CHECK(fade[58] < -0.3f);         // at the end, the new one
}

TEST_CASE("Bank: each recipe with its versions, which rotate") {
    const auto& d = game_data();
    Mixer mixer(8);
    realms::audio::Bank bank(d.sound, mixer, false);
    CHECK(bank.piece(0) == -1);  // the music is not there yet
    bank.add_music(mixer, {std::vector<float>(10, 0.1f), std::vector<float>(10, 0.2f)});
    CHECK(bank.piece(0) >= 0);
    CHECK(bank.piece(1) >= 0);
    bank.play(mixer, {d.sound.events.melee_hit, 1.0f, 0.0f});
    bank.play(mixer, {d.sound.events.melee_hit, 1.0f, 0.0f});
    CHECK(mixer.active_voices() == 2);
}

TEST_CASE("Sound director: what is seen plays, with pan; what is far does not; waits; battle music") {
    const auto& d = game_data();
    realms::game::SoundDirector dir(d.sound, d);
    const realms::render::Vec2 screen{1000.0f, 600.0f};
    // Map position = screen position in x (for the test).
    const realms::game::SoundDirector::Locate locate =
        [](realms::sim::Position p) -> std::optional<realms::render::Vec2> {
        if (p.y.raw() < 0) {
            return std::nullopt;  // under the fog
        }
        return realms::render::Vec2{
            static_cast<float>(p.x.raw()) / static_cast<float>(realms::sim::Fixed::from_int(1).raw()), 300.0f};
    };
    const auto pos = [](std::int32_t x, std::int32_t y) {
        return realms::sim::Position{realms::sim::Fixed::from_int(x), realms::sim::Fixed::from_int(y)};
    };
    realms::sim::Snapshot prev;
    realms::sim::Snapshot curr;
    // A villager (hammer: a dull blow) to the right; a blow off screen; one under the fog.
    curr.hits.push_back({pos(900, 0), 0, false});
    curr.hits.push_back({pos(5000, 0), 0, false});
    curr.hits.push_back({pos(500, -1), 0, false});
    double now = 100000.0;
    CHECK(dir.music(now) == d.sound.peace_music);
    dir.on_tick(prev, curr, 0, locate, screen, now);
    auto cues = dir.take();
    REQUIRE(cues.size() == 1);
    CHECK(cues[0].recipe == d.sound.events.blunt_hit);
    CHECK(cues[0].pan > 0.5f);
    CHECK(static_cast<double>(cues[0].volume) == doctest::Approx(1.0));
    CHECK(dir.music(now) == d.sound.battle_music);  // combat in view
    // Within the wait, the same blow is not repeated.
    dir.on_tick(prev, curr, 0, locate, screen, now + 1.0);
    CHECK(dir.take().empty());
    // Once the battle wait has passed, the peace music comes back.
    CHECK(dir.music(now + d.sound.config.battle_hold_ms + 1.0) == d.sound.peace_music);
    // A little off screen it can still be heard, more quietly.
    realms::sim::Snapshot near;
    near.hits.push_back({pos(1000 + d.sound.config.hearing_margin_px / 2, 0), 0, false});
    now += 10000.0;
    dir.on_tick(prev, near, 0, locate, screen, now);
    cues = dir.take();
    REQUIRE(cues.size() == 1);
    CHECK(static_cast<double>(cues[0].volume) == doctest::Approx(0.5).epsilon(0.05));

    // Casualties, collapses and finished construction.
    realms::sim::Snapshot a;
    realms::sim::Snapshot b;
    realms::sim::SnapshotEntity e;
    e.id = 7;
    e.pos = pos(300, 0);
    a.entities.push_back(e);  // no longer in b: a casualty
    realms::sim::SnapshotObject wall;
    wall.id = 1;
    wall.kind = realms::sim::ObjectKind::Building;
    wall.origin = {300, 0};
    a.objects.push_back(wall);  // no longer in b: a collapse
    realms::sim::SnapshotObject house;
    house.id = 2;
    house.kind = realms::sim::ObjectKind::Building;
    house.complete = false;
    house.owner = 0;
    a.objects.push_back(house);
    house.complete = true;
    b.objects.push_back(house);
    now += 10000.0;
    dir.on_tick(a, b, 0, locate, screen, now);
    cues = dir.take();
    const auto has = [&](std::int32_t recipe) {
        return std::ranges::any_of(cues, [&](const realms::audio::SoundCue& c) { return c.recipe == recipe; });
    };
    CHECK(has(d.sound.events.death));
    CHECK(has(d.sound.events.collapse));
    CHECK(has(d.sound.events.built));

    // Alerts, orders, work and fire.
    now += 10000.0;
    dir.on_alert(realms::game::AlertKind::UnderAttack, now);
    dir.on_alert(realms::game::AlertKind::UnitReady, now);
    dir.on_order(now);
    dir.on_work(realms::game::WorkSound::Chop, {500.0f, 300.0f}, screen, now);
    dir.on_fires({{100.0f, 100.0f}, {500.0f, 300.0f}}, screen, now);
    cues = dir.take();
    CHECK(has(d.sound.events.alarm));
    CHECK(has(d.sound.events.ready));
    CHECK(has(d.sound.events.order));
    CHECK(has(d.sound.events.chop));
    CHECK(has(d.sound.events.fire));
}

TEST_CASE("Sound data: clear errors in sound.toml") {
    const auto& d = game_data();
    const auto file = std::ranges::find(d.files, std::string("sound.toml"), &realms::game::DataFile::path);
    REQUIRE(file != d.files.end());
    REQUIRE(realms::game::parse_sound_spec(file->text).has_value());
    const auto replaced = [&](std::string_view from, std::string_view to) {
        std::string t = file->text;
        const auto at = t.find(from);
        REQUIRE(at != std::string::npos);
        t.replace(at, from.size(), to);
        return realms::game::parse_sound_spec(t);
    };
    const auto bad_wave = replaced("wave = \"sine\"", "wave = \"flute\"");
    REQUIRE_FALSE(bad_wave.has_value());
    CHECK(bad_wave.error().find("flute") != std::string::npos);
    const auto bad_event = replaced("melee_hit = \"sword\"", "melee_hit = \"laud\"");
    REQUIRE_FALSE(bad_event.has_value());
    CHECK(bad_event.error().find("laud") != std::string::npos);
    const auto bad_mode = replaced("mode = [0, 2, 3, 5, 7, 9, 10]", "mode = [2, 3, 5]");
    REQUIRE_FALSE(bad_mode.has_value());
    CHECK(bad_mode.error().find("mode") != std::string::npos);
    // Ambience: only looping recipes, and sustain or ripple only in them.
    const auto not_loop = replaced("wind = \"wind\"", "wind = \"sword\"");
    REQUIRE_FALSE(not_loop.has_value());
    CHECK(not_loop.error().find("loop_ms") != std::string::npos);
    const auto sustain_once = replaced("name = \"sword\"", "name = \"sword\"\nloop_ms = 0");
    REQUIRE(sustain_once.has_value());  // loop_ms = 0 is a normal sound
    const auto bad_sustain = replaced("{ wave = \"sine\", freq_start_hz = 2400", "{ wave = \"sine\", sustain = true, freq_start_hz = 2400");
    REQUIRE_FALSE(bad_sustain.has_value());
    CHECK(bad_sustain.error().find("looping") != std::string::npos);
}

namespace {

double rms(const std::vector<float>& s, std::size_t from = 0, std::size_t to = 0) {
    to = to == 0 ? s.size() : to;
    double e = 0.0;
    for (std::size_t i = from; i < to; ++i) {
        e += static_cast<double>(s[i]) * static_cast<double>(s[i]);
    }
    return to > from ? std::sqrt(e / static_cast<double>(to - from)) : 0.0;
}

// Largest jump between two consecutive samples within the loop (not counting the seam).
float max_step(const std::vector<float>& s) {
    float m = 0.0f;
    for (std::size_t i = 1; i < s.size(); ++i) {
        m = std::max(m, std::abs(s[i] - s[i - 1]));
    }
    return m;
}

}  // namespace

TEST_CASE("Ambience: a loop lasts what it says and closes without a jump") {
    // A sustained 437.5 Hz sine does not fit a whole number of times in 1 s: without the
    // crossfade, the seam would give a click.
    SoundRecipe r;
    r.name = "zumbido";
    r.loop_ms = 1000;
    Layer l;
    l.wave = Wave::Sine;
    l.freq_start_hz = 437;
    l.freq_end_hz = 437;
    l.sustain = true;
    l.volume_percent = 50;
    r.layers.push_back(l);
    const auto a = realms::audio::render(r, kRate, 50, 3);
    REQUIRE(a.size() == static_cast<std::size_t>(kRate));
    const float seam = std::abs(a.front() - a.back());
    CHECK(seam <= max_step(a) * 1.5f);
    CHECK(rms(a) > 0.2);  // it plays across the whole loop, not only at the start
    CHECK(rms(a, a.size() - kRate / 10) > 0.2);
    CHECK(a == realms::audio::render(r, kRate, 50, 3));
}

TEST_CASE("Ambience: hits that go past the end play at the start; the ripple reaches silence") {
    SoundRecipe r;
    r.name = "gota";
    r.loop_ms = 1000;
    Layer l;
    l.wave = Wave::Sine;
    l.freq_start_hz = 900;
    l.freq_end_hz = 900;
    l.delay_ms = 950;  // starts 50 ms from the end and lasts 201 ms
    l.attack_ms = 1;
    l.decay_ms = 200;
    l.volume_percent = 60;
    r.layers.push_back(l);
    const auto a = realms::audio::render(r, kRate, 0, 1);
    REQUIRE(a.size() == static_cast<std::size_t>(kRate));
    CHECK(rms(a, 0, kRate / 20) > 0.01);           // the tail, at the start
    CHECK(rms(a, kRate / 2, kRate / 2 + kRate / 10) < 1e-6);  // in the middle, nothing

    SoundRecipe w;
    w.name = "rafagas";
    w.loop_ms = 2000;
    Layer n;
    n.wave = Wave::Noise;
    n.sustain = true;
    n.volume_percent = 50;
    n.tremolo_ms = 1000;
    n.tremolo_percent = 100;
    w.layers.push_back(n);
    const auto b = realms::audio::render(w, kRate, 0, 1);
    // Two turns per loop (a sine): crests at 1/8 and 5/8, troughs at 3/8 and 7/8.
    const std::size_t e = b.size() / 8;
    const std::size_t win = b.size() / 200;
    CHECK(rms(b, e - win, e + win) > 10.0 * rms(b, 3 * e - win, 3 * e + win));
    CHECK(rms(b, 5 * e - win, 5 * e + win) > 10.0 * rms(b, 7 * e - win, 7 * e + win));
}

TEST_CASE("Ambience: each hit with its own pitch if it asks for it (jitter), without touching what does not") {
    auto plain = tone(Wave::Sine, 1000, 30);
    plain.layers[0].repeats = 8;
    plain.layers[0].repeat_ms = 50;
    auto jittered = plain;
    jittered.layers[0].jitter_cents = 600;
    CHECK(realms::audio::render(plain, kRate, 0, 5) != realms::audio::render(jittered, kRate, 0, 5));
    // Without jitter, the timings of the hits do not change: the same sound as before.
    CHECK(realms::audio::render(plain, kRate, 0, 5) == realms::audio::render(plain, kRate, 0, 5));
}

TEST_CASE("Ambience: the loops of the data last as they should, close without a jump and do not clip") {
    const auto& d = game_data();
    const auto& a = d.sound.ambient;
    for (const std::int32_t i : {a.wind, a.water, a.birds, a.night}) {
        REQUIRE(i >= 0);
        const auto& rec = d.sound.recipes[static_cast<std::size_t>(i)];
        CAPTURE(rec.name);
        REQUIRE(rec.loop_ms > 0);
        const auto s = realms::audio::render(rec, kRate, 0, 11);
        CHECK(s.size() == static_cast<std::size_t>(static_cast<std::int64_t>(rec.loop_ms) * kRate / 1000));
        CHECK(std::ranges::all_of(s, [](float x) { return std::isfinite(x) && x >= -1.0f && x <= 1.0f; }));
        CHECK(std::abs(s.front() - s.back()) <= max_step(s));
        // An ambience: it is heard, but below the effects (never pinned to the ceiling).
        const double level = rms(s);
        MESSAGE(rec.name, ": level ", level);
        CHECK(level > 0.005);
        CHECK(level < 0.3);
        CHECK(std::ranges::count_if(s, [](float x) { return std::abs(x) > 0.99f; }) == 0);
    }
}

TEST_CASE("Mixer: ambiences come in without a jump, play with the effects and fall silent") {
    Mixer mixer(4);
    mixer.set_gains(1.0f, 0.5f, 1.0f);
    std::vector<float> loop(1000, 0.0f);
    for (std::size_t i = 0; i < loop.size(); ++i) {
        loop[i] = i < 500 ? 0.4f : 0.2f;  // the right reads half a loop ahead
    }
    const auto id = mixer.add(loop);
    mixer.set_ambient(0, id, 1.0f);
    std::vector<float> out(200);  // 100 frames
    mixer.mix(out);
    // Ramp from silence up to the requested volume, through the effects (0.5).
    CHECK(out[0] < 0.01f);
    CHECK(out[198] == doctest::Approx(0.4 * 0.5).epsilon(0.02));
    CHECK(out[199] == doctest::Approx(0.2 * 0.5).epsilon(0.02));
    mixer.mix(out);
    CHECK(out[0] == doctest::Approx(0.2).epsilon(0.02));  // already at its volume
    mixer.set_ambient(0, id, 0.0f);
    mixer.mix(out);
    CHECK(std::abs(out[198]) < 0.01f);
    mixer.mix(out);
    CHECK(std::ranges::all_of(out, [](float x) { return x == 0.0f; }));
    // An out-of-range slot or a sound that does not exist do nothing.
    mixer.set_ambient(99, id, 1.0f);
    mixer.set_ambient(1, 12345, 1.0f);
    mixer.mix(out);
    CHECK(std::ranges::all_of(out, [](float x) { return x == 0.0f; }));
}

TEST_CASE("Sound director: the ambience follows what is in view and the light, without jumps") {
    const auto& d = game_data();
    realms::game::SoundDirector dir(d.sound, d);
    const auto& a = d.sound.ambient;
    const auto slot = [&](realms::audio::AmbientSlot s) { return dir.ambient()[static_cast<std::size_t>(s)]; };
    using realms::audio::AmbientSlot;
    // Water and forest, by day: wind, water and birds; no crickets.
    realms::game::AmbientView day{100, 40, 50, 100};
    dir.on_view(day, 0.0);  // the first view is taken as it is
    CHECK(slot(AmbientSlot::Wind) == doctest::Approx(a.wind_percent / 100.0));
    CHECK(slot(AmbientSlot::Water) == doctest::Approx(a.water_percent / 100.0));
    CHECK(slot(AmbientSlot::Birds) == doctest::Approx(a.birds_percent / 100.0));
    CHECK(slot(AmbientSlot::Night) == doctest::Approx(0.0));
    // The camera moves to a field with no water or forest: halfway through fade_ms, halfway there.
    realms::game::AmbientView field{100, 0, 0, 100};
    dir.on_view(field, a.fade_ms / 2.0);
    CHECK(slot(AmbientSlot::Water) == doctest::Approx(a.water_percent / 200.0).epsilon(0.01));
    dir.on_view(field, a.fade_ms * 2.0);
    CHECK(slot(AmbientSlot::Water) == doctest::Approx(0.0));
    CHECK(slot(AmbientSlot::Birds) == doctest::Approx(0.0));
    // Dead of night over the forest: crickets and not birds.
    realms::game::AmbientView night{100, 0, 50, d.engine.world.vision.night_sight_percent};
    dir.on_view(night, a.fade_ms * 10.0);
    CHECK(slot(AmbientSlot::Birds) == doctest::Approx(0.0));
    CHECK(slot(AmbientSlot::Night) == doctest::Approx(a.night_percent / 100.0));
    // With nothing explored in view, only the wind.
    dir.on_view({0, 0, 0, 100}, a.fade_ms * 20.0);
    CHECK(slot(AmbientSlot::Water) == doctest::Approx(0.0));
    CHECK(slot(AmbientSlot::Wind) == doctest::Approx(a.wind_percent / 100.0));
    // Ambience terrains, by name in the data.
    for (std::size_t t = 0; t < d.terrain.types.size(); ++t) {
        const auto& name = d.terrain.types[t].name;
        CHECK(dir.water_terrain(static_cast<realms::sim::TerrainId>(t)) ==
              (name == "water" || name == "deep_water" || name == "ford"));
        CHECK(dir.forest_terrain(static_cast<realms::sim::TerrainId>(t)) == (name == "forest"));
    }
}
