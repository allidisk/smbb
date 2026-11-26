#include "app/audio.hpp"

#include <vector>

namespace smbg {

bool Audio::init() {
    SDL_AudioSpec spec{SDL_AUDIO_F32, 1, kSampleRate};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (!stream_) {
        SDL_Log("Audio: no output device (%s). Continuing without sound.", SDL_GetError());
        return false;
    }
    SDL_ResumeAudioStreamDevice(stream_);
    return true;
}

void Audio::shutdown() {
    if (stream_) SDL_DestroyAudioStream(stream_);
    stream_ = nullptr;
}

void Audio::tone(float start_hz, float end_hz, float ms, float volume, bool clear_queue) {
    if (!stream_) return;
    const int n = int(kSampleRate * ms / 1000.0f);
    std::vector<float> buf(static_cast<size_t>(n));
    float phase = 0.0f;
    for (int i = 0; i < n; ++i) {
        const float t = float(i) / float(n);
        const float hz = start_hz + (end_hz - start_hz) * t;
        phase += hz / kSampleRate;
        if (phase >= 1.0f) phase -= 1.0f;
        const float env = (1.0f - t) * (1.0f - t);
        buf[size_t(i)] = (phase < 0.5f ? 1.0f : -1.0f) * volume * env;
    }
    if (clear_queue) SDL_ClearAudioStream(stream_);
    SDL_PutAudioStreamData(stream_, buf.data(), int(buf.size() * sizeof(float)));
}

void Audio::ui_move() { tone(880.0f, 880.0f, 35.0f, 0.12f, true); }

void Audio::ui_confirm() {
    tone(660.0f, 660.0f, 45.0f, 0.14f, true);
    tone(990.0f, 990.0f, 90.0f, 0.14f, false);
}

void Audio::ui_back() { tone(520.0f, 300.0f, 90.0f, 0.12f, true); }

}  // namespace smbg
