#pragma once

// Audio output (F2) with SDL3. No threads of its own: the main loop calls pump()
// every frame and just enough is mixed to keep latency of sound queued.

#include <cstdint>
#include <optional>
#include <vector>

#include "audio/mixer.hpp"

struct SDL_AudioStream;

namespace realms::platform {

class AudioOut {
public:
    // Opens the default device (stereo, floating point). nullopt if there is no audio
    // (machines without a sound card, CI): the game carries on in silence.
    static std::optional<AudioOut> open(std::int32_t sample_rate, std::int32_t latency_ms);

    AudioOut(AudioOut&& o) noexcept;
    AudioOut& operator=(AudioOut&&) = delete;
    AudioOut(const AudioOut&) = delete;
    AudioOut& operator=(const AudioOut&) = delete;
    ~AudioOut();

    void pump(audio::Mixer& mixer);

private:
    AudioOut(SDL_AudioStream* stream, std::int32_t target_frames) : stream_(stream), target_frames_(target_frames) {}

    SDL_AudioStream* stream_ = nullptr;
    std::int32_t target_frames_ = 0;
    std::vector<float> buffer_;
};

}  // namespace realms::platform
