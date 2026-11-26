#pragma once
#include <SDL3/SDL.h>

#include <vector>

namespace smo {

enum class MenuAction { Up, Down, Left, Right, Confirm, Back };

// Turns keyboard and gamepad events into menu actions. Gamepads hot-plug.
// (Gameplay input with rebinding arrives with the first playable game in M1.)
class Input {
public:
    void shutdown();
    void handle_event(const SDL_Event& e, std::vector<MenuAction>& out);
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
