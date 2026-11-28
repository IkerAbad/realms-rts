#pragma once

// Own sound (F2): everything is synthesised in code from the recipes in data/sound.toml.
// Nothing is loaded from outside. Pure: no SDL or I/O; it produces floating-point PCM samples
// (mono, -1..1) that the mixer plays.

#include <cstdint>
#include <string>
#include <vector>

namespace realms::audio {

enum class Wave : std::uint8_t { Sine, Triangle, Square, Saw, Noise };

// One layer of a sound: an oscillator with its envelope and its filter.
struct Layer {
    Wave wave = Wave::Sine;
    std::int32_t freq_start_hz = 0;  // the pitch glides from start to end during the layer
    std::int32_t freq_end_hz = 0;
    std::int32_t delay_ms = 0;       // starts after this delay
    std::int32_t attack_ms = 0;      // linear attack
    std::int32_t decay_ms = 0;       // exponential decay down to silence (-60 dB)
    std::int32_t volume_percent = 0;
    std::int32_t lowpass_hz = 0;     // 0 = no filter
    std::int32_t highpass_hz = 0;
    std::int32_t vibrato_hz = 0;
    std::int32_t vibrato_cents = 0;
    std::int32_t repeats = 1;        // repeated hits (crackle, footsteps)
    std::int32_t repeat_ms = 0;      // average spacing between hits
    std::int32_t jitter_cents = 0;   // on each hit, the pitch moved at random up to this (birds, drops)
    // Only in looping ambiences (SoundRecipe::loop_ms > 0):
    bool sustain = false;            // plays across the whole loop at a fixed volume (wind, murmur of water)
    std::int32_t tremolo_ms = 0;     // period of the volume ripple (0 = none)
    std::int32_t tremolo_percent = 0;  // how far the volume falls in the trough (100 = down to silence)
};

struct SoundRecipe {
    std::string name;
    std::vector<Layer> layers;
    std::int32_t volume_percent = 100;
    std::int32_t variants = 1;          // versions with a slightly changed pitch (so it does not sound cloned)
    std::int32_t variant_cents = 0;     // pitch spacing between versions
    std::int32_t cooldown_ms = 0;       // the same sound is not repeated sooner
    // > 0: looping ambience of this length. It repeats without a break: whatever goes past the end
    // comes back at the start and the sustained layers crossfade with themselves.
    std::int32_t loop_ms = 0;
};

// Samples of the recipe, with the pitch shifted by cents (100 = a semitone). seed varies the
// noise and the timings of repeats; same seed, same samples. A looping ambience
// gives exactly loop_ms of samples.
[[nodiscard]] std::vector<float> render(const SoundRecipe& recipe, std::int32_t sample_rate, std::int32_t cents,
                                        std::uint32_t seed);

// Own music: modal pieces (like the medieval music played today) with a drone,
// a flute melody and a tabor, composed by a seeded generator.
struct MusicPiece {
    std::string name;
    std::uint32_t seed = 0;
    std::int32_t tempo_bpm = 0;
    std::int32_t root_hz = 0;
    std::vector<std::int32_t> mode;  // semitones of the scale from the tonic (e.g. Dorian)
    std::int32_t bars = 0;
    std::int32_t beats_per_bar = 0;
    std::int32_t melody_percent = 0;
    std::int32_t drone_percent = 0;
    std::int32_t drum_percent = 0;
    std::int32_t drum_density_percent = 0;  // tabor hits off the first beat
};

// One whole turn of the piece (meant to repeat without a break).
[[nodiscard]] std::vector<float> compose(const MusicPiece& piece, std::int32_t sample_rate);

}  // namespace realms::audio
