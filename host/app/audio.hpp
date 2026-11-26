#pragma once
#include <SDL3/SDL.h>

namespace smbg {

// Minimal audio output for M0: confirms the device works and gives menus some feedback.
// Later milestones feed emulated APU/SPC output through the same device.
class Audio {
public:
    static constexpr int kSampleRate = 48000;

    bool init();
    void shutdown();
    bool ok() const { return stream_ != nullptr; }

    // Short square-wave blips (original sounds, synthesized here).
    void ui_move();
    void ui_confirm();
    void ui_back();

private:
    void tone(float start_hz, float end_hz, float ms, float volume, bool clear_queue);
    SDL_AudioStream* stream_ = nullptr;
};

}  // namespace smbg
