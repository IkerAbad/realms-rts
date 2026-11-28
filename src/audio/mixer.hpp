#pragma once

// Mixer (F2): effect voices with volume and pan, and a music track that
// repeats and crossfades on change. Pure: it is called by the main thread, which hands what is mixed
// to the platform's audio output.

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace realms::audio {

class Mixer {
public:
    explicit Mixer(std::int32_t max_voices) : max_voices_(static_cast<std::size_t>(max_voices)) {}

    // Stores some samples (mono) and returns their number for play() or set_music().
    std::int32_t add(std::vector<float> samples);

    // Plays once. volume 0..1; pan -1 (left) .. 1 (right). If no more voices
    // fit, it replaces the weakest one if this one is louder; otherwise, it is dropped.
    void play(std::int32_t sound, float volume, float pan);

    // Looping music; -1 silences it. The change crossfades over fade_frames.
    void set_music(std::int32_t sound, std::int32_t fade_frames);

    // Looping ambiences (wind, water, birds...): kAmbientSlots at a time, each with its
    // volume 0..1, which changes without jumps over the next mix. They play with the
    // effects; the right channel reads the loop half a loop ahead (a sense of space).
    static constexpr std::size_t kAmbientSlots = 4;
    void set_ambient(std::size_t slot, std::int32_t sound, float volume);
    [[nodiscard]] std::int32_t music() const noexcept { return music_.sound; }

    void set_gains(float master, float effects, float music) noexcept {
        master_ = master;
        effects_ = effects;
        music_gain_ = music;
    }

    // Mixes out.size() / 2 interleaved stereo frames (left, right).
    void mix(std::span<float> out);

    [[nodiscard]] std::size_t active_voices() const noexcept { return voices_.size(); }

private:
    struct Voice {
        std::int32_t sound = 0;
        std::size_t pos = 0;
        float left = 0.0f;
        float right = 0.0f;
    };
    struct Track {
        std::int32_t sound = -1;
        std::size_t pos = 0;
    };
    struct AmbientTrack {
        std::int32_t sound = -1;
        std::size_t pos = 0;
        float volume = 0.0f;  // the current one
        float target = 0.0f;  // the one it moves to in the next mix
    };

    std::size_t max_voices_;
    std::vector<std::vector<float>> sounds_;
    std::vector<Voice> voices_;
    Track music_;
    Track fading_;          // the track fading out
    std::array<AmbientTrack, kAmbientSlots> ambient_{};
    std::int32_t fade_total_ = 0;
    std::int32_t fade_left_ = 0;
    float master_ = 1.0f;
    float effects_ = 1.0f;
    float music_gain_ = 1.0f;
};

}  // namespace realms::audio
