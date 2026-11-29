#pragma once
#include <SDL3/SDL.h>

#include <vector>

namespace smbg {

enum class MenuAction { Up, Down, Left, Right, Confirm, Back, Pause, Alt };  // Alt: M key / North button

// Turns keyboard and gamepad events into menu actions. Gamepads hot-plug.
// Gameplay input is polled separately (poll_nes_buttons) so held buttons work.
class Input {
public:
    void shutdown();
    void handle_event(const SDL_Event& e, std::vector<MenuAction>& out);

    // Current NES controller state from the keyboard and every connected gamepad.
    //   Keyboard: arrows or WASD, X/K = A (jump), Z/J = B (run), Enter = Start, Right Shift/Tab = Select
    //   Gamepad:  D-pad or left stick, South/East = A, West/North = B, Start, Back = Select
    // With `spin` (the ability backports' spin jump), a button of its own, bit 8: C or L, East or
    // the right shoulder (East is then no longer A).
    uint16_t poll_nes_buttons(bool spin = false) const;
    // Current SNES controller state as libretro joypad bits (B=0, Y=1, Select=2, Start=3,
    // Up/Down/Left/Right=4-7, A=8, X=9, L=10, R=11). Positional, like the real pad:
    //   Keyboard: arrows or WASD, X/K = B, Z/J = Y, C/L = A, V/I = X, Q/U = L, E/O = R
    //   Gamepad:  South = B, East = A, West = Y, North = X, shoulders = L/R
    uint16_t poll_snes_buttons() const;
    // True while Back+Start are both held on any pad (the pause combo).
    bool pause_combo_held() const;
    // True while rewind is held (M6): R on the keyboard, or the left trigger on any pad.
    bool rewind_held() const;
    int gamepad_count() const { return int(pads_.size()); }

private:
    struct Pad {
        SDL_JoystickID id;
        SDL_Gamepad* handle;
        int stick_dir_y = 0;  // last left-stick direction, for edge detection
        int stick_dir_x = 0;
    };
    std::vector<Pad> pads_;
};

}  // namespace smbg
