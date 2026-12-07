#pragma once
#include <cstdint>
#include <filesystem>

namespace smbg {

// The player's settings (M6): saves/settings.cfg, one "name on|off" per line.
// The enhancements are for Story, Freeplay and Remix; until those exist they apply to the
// recompiled (RC) entries, which stand in for them. Classic's emulated games stay original.
struct Settings {
    bool fullscreen = false;     // the window, for the whole app (F11 and Alt+Enter change it too)

    bool smooth = true;          // enhanced renderer: in-between frames at the display's rate, no flicker
    bool run_ahead = true;       // one frame of run-ahead with it (cancels its frame of latency)
    bool widescreen = true;      // (M7) with it: more of the level on 16:9 / 16:10 screens, for the games with patches
    bool separate_sound = true;  // music and sound effects never cut each other out
    bool no_slowdown = true;     // crowded screens keep full speed
    bool infinite_lives = true;  // no game overs; 1-Ups become coins and the like

    // Ability backports (M7b; classic/abilities.hpp).
    bool spin_jump = true, wall_jump = true, ground_pound = true, step_down = true, checkpoints = true, carry_shells = true, high_bounce = true, flutter = true;
    uint8_t abilities() const {  // as bits of Ability
        return uint8_t((spin_jump ? 1 : 0) | (wall_jump ? 2 : 0) | (ground_pound ? 4 : 0) | (step_down ? 8 : 0) | (checkpoints ? 16 : 0) | (carry_shells ? 32 : 0) | (high_bounce ? 64 : 0) | (flutter ? 128 : 0));
    }

    void load(const std::filesystem::path& file);
    bool save() const;

private:
    std::filesystem::path file_;
};

}  // namespace smbg
