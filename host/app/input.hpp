#pragma once
#include <SDL3/SDL.h>

#include <vector>

namespace smo {

enum class MenuAction { Up, Down, Left, Right, Confirm, Back, Pause };

// Turns keyboard and gamepad events into menu actions. Gamepads hot-plug.
// Gameplay input is polled separately (poll_nes_buttons) so held buttons work.
class Input {
public:
    void shutdown();
    void handle_event(const SDL_Event& e, std::vector<MenuAction>& out);

    // Current NES controller state from the keyboard and every connected gamepad.
    //   Keyboard: arrows or WASD, X/K = A (jump), Z/J = B (run), Enter = Start, Right Shift/Tab = Select
    //   Gamepad:  D-pad or left stick, South/East = A, West/North = B, Start, Back = Select
    uint8_t poll_nes_buttons() const;
    // True while Back+Start are both held on any pad (the pause combo).
    bool pause_combo_held() const;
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

}  // namespace smo
