#include "app/input.hpp"

#include <algorithm>

namespace smo {
namespace {
constexpr int kStickPress = 20000;
constexpr int kStickRelease = 12000;
}  // namespace

void Input::shutdown() {
    for (auto& p : pads_) SDL_CloseGamepad(p.handle);
    pads_.clear();
}

void Input::handle_event(const SDL_Event& e, std::vector<MenuAction>& out) {
    switch (e.type) {
        case SDL_EVENT_KEY_DOWN:
            switch (e.key.key) {
                case SDLK_UP: case SDLK_W: out.push_back(MenuAction::Up); break;
                case SDLK_DOWN: case SDLK_S: out.push_back(MenuAction::Down); break;
                case SDLK_LEFT: case SDLK_A: out.push_back(MenuAction::Left); break;
                case SDLK_RIGHT: case SDLK_D: out.push_back(MenuAction::Right); break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE: case SDLK_Z:
                    if (!e.key.repeat) out.push_back(MenuAction::Confirm);
                    break;
                case SDLK_ESCAPE: case SDLK_BACKSPACE: case SDLK_X:
                    if (!e.key.repeat) out.push_back(MenuAction::Back);
                    break;
                default: break;
            }
            break;

        case SDL_EVENT_GAMEPAD_ADDED: {
            SDL_Gamepad* g = SDL_OpenGamepad(e.gdevice.which);
            if (g) {
                pads_.push_back({e.gdevice.which, g});
                SDL_Log("Gamepad connected: %s", SDL_GetGamepadName(g));
            }
            break;
        }
        case SDL_EVENT_GAMEPAD_REMOVED: {
            auto it = std::find_if(pads_.begin(), pads_.end(),
                                   [&](const Pad& p) { return p.id == e.gdevice.which; });
            if (it != pads_.end()) {
                SDL_CloseGamepad(it->handle);
                pads_.erase(it);
            }
            break;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            switch (e.gbutton.button) {
                case SDL_GAMEPAD_BUTTON_DPAD_UP: out.push_back(MenuAction::Up); break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN: out.push_back(MenuAction::Down); break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT: out.push_back(MenuAction::Left); break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: out.push_back(MenuAction::Right); break;
                case SDL_GAMEPAD_BUTTON_SOUTH: case SDL_GAMEPAD_BUTTON_START:
                    out.push_back(MenuAction::Confirm);
                    break;
                case SDL_GAMEPAD_BUTTON_EAST: case SDL_GAMEPAD_BUTTON_BACK:
                    out.push_back(MenuAction::Back);
                    break;
                default: break;
            }
            break;

        case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
            auto it = std::find_if(pads_.begin(), pads_.end(),
                                   [&](const Pad& p) { return p.id == e.gaxis.which; });
            if (it == pads_.end()) break;
            const int v = e.gaxis.value;
            auto edge = [&](int& state, MenuAction neg, MenuAction pos) {
                if (state == 0) {
                    if (v <= -kStickPress) { state = -1; out.push_back(neg); }
                    else if (v >= kStickPress) { state = 1; out.push_back(pos); }
                } else if (v > -kStickRelease && v < kStickRelease) {
                    state = 0;
                }
            };
            if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) edge(it->stick_dir_y, MenuAction::Up, MenuAction::Down);
            if (e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) edge(it->stick_dir_x, MenuAction::Left, MenuAction::Right);
            break;
        }
        default: break;
    }
}

}  // namespace smo
