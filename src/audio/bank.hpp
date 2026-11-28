#pragma once

// Sound bank (F2): all the recipes and pieces of a SoundSpec synthesised once
// and stored in the mixer. play() picks the next version of each recipe.

#include <cstdint>
#include <vector>

#include "audio/mixer.hpp"
#include "audio/sound_spec.hpp"

namespace realms::audio {

// A sound to play: recipe (index in SoundSpec::recipes), volume 0..1 and pan.
struct SoundCue {
    std::int32_t recipe = -1;
    float volume = 0.0f;
    float pan = 0.0f;
};

class Bank {
public:
    // With with_music = false, the pieces are not composed here: compose_music() can
    // do it on another thread and add_music() hands them over later.
    Bank(const SoundSpec& spec, Mixer& mixer, bool with_music = true);

    [[nodiscard]] static std::vector<std::vector<float>> compose_music(const SoundSpec& spec);
    void add_music(Mixer& mixer, std::vector<std::vector<float>> pieces);

    void play(Mixer& mixer, const SoundCue& cue);
    // Number in the mixer of the piece (index in SoundSpec::music); -1 if it does not exist.
    [[nodiscard]] std::int32_t piece(std::int32_t index) const noexcept;
    // Number in the mixer of the recipe (its first version; looping ambiences have
    // one); -1 if it does not exist.
    [[nodiscard]] std::int32_t sound(std::int32_t recipe) const noexcept;

private:
    std::vector<std::vector<std::int32_t>> variants_;  // per recipe: numbers in the mixer
    std::vector<std::size_t> next_;
    std::vector<std::int32_t> pieces_;
};

}  // namespace realms::audio
