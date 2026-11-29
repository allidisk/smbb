#include "app/input.hpp"

#include <algorithm>

namespace smbg {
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
                case SDLK_ESCAPE:
                    if (!e.key.repeat) {
                        out.push_back(MenuAction::Back);
                        out.push_back(MenuAction::Pause);
                    }
                    break;
                case SDLK_M:
                    if (!e.key.repeat) out.push_back(MenuAction::Alt);
                    break;
                case SDLK_BACKSPACE: case SDLK_X:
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
                case SDL_GAMEPAD_BUTTON_NORTH:
                    out.push_back(MenuAction::Alt);
                    break;
                case SDL_GAMEPAD_BUTTON_GUIDE:
                    out.push_back(MenuAction::Pause);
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

uint16_t Input::poll_nes_buttons(bool spin) const {
    uint16_t b = 0;
    int n = 0;
    const bool* k = SDL_GetKeyboardState(&n);
    auto key = [&](SDL_Scancode s) { return int(s) < n && k[s]; };
    if (key(SDL_SCANCODE_X) || key(SDL_SCANCODE_K)) b |= 0x01;              // A
    if (spin && (key(SDL_SCANCODE_C) || key(SDL_SCANCODE_L))) b |= 0x100;   // spin jump
    if (key(SDL_SCANCODE_Z) || key(SDL_SCANCODE_J)) b |= 0x02;              // B
    if (key(SDL_SCANCODE_RSHIFT) || key(SDL_SCANCODE_TAB)) b |= 0x04;       // Select
    if (key(SDL_SCANCODE_RETURN) || key(SDL_SCANCODE_KP_ENTER)) b |= 0x08;  // Start
    if (key(SDL_SCANCODE_UP) || key(SDL_SCANCODE_W)) b |= 0x10;
    if (key(SDL_SCANCODE_DOWN) || key(SDL_SCANCODE_S)) b |= 0x20;
    if (key(SDL_SCANCODE_LEFT) || key(SDL_SCANCODE_A)) b |= 0x40;
    if (key(SDL_SCANCODE_RIGHT) || key(SDL_SCANCODE_D)) b |= 0x80;

    for (const auto& p : pads_) {
        SDL_Gamepad* g = p.handle;
        auto btn = [&](SDL_GamepadButton x) { return SDL_GetGamepadButton(g, x); };
        if (btn(SDL_GAMEPAD_BUTTON_SOUTH)) b |= 0x01;
        if (btn(SDL_GAMEPAD_BUTTON_EAST)) b |= spin ? 0x100 : 0x01;
        if (spin && btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) b |= 0x100;
        if (btn(SDL_GAMEPAD_BUTTON_WEST) || btn(SDL_GAMEPAD_BUTTON_NORTH)) b |= 0x02;
        if (btn(SDL_GAMEPAD_BUTTON_BACK)) b |= 0x04;
        if (btn(SDL_GAMEPAD_BUTTON_START)) b |= 0x08;
        const int lx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        const int ly = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
        constexpr int kDead = 16000;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_UP) || ly < -kDead) b |= 0x10;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ly > kDead) b |= 0x20;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || lx < -kDead) b |= 0x40;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || lx > kDead) b |= 0x80;
    }
    // A real D-pad can't press opposite directions at once; some games glitch if it happens.
    if ((b & 0x30) == 0x30) b &= uint16_t(~0x30);
    if ((b & 0xC0) == 0xC0) b &= uint16_t(~0xC0);
    return b;
}

uint16_t Input::poll_snes_buttons() const {
    enum : uint16_t {
        kB = 1 << 0, kY = 1 << 1, kSelect = 1 << 2, kStart = 1 << 3, kUp = 1 << 4, kDown = 1 << 5,
        kLeft = 1 << 6, kRight = 1 << 7, kA = 1 << 8, kX = 1 << 9, kL = 1 << 10, kR = 1 << 11,
    };
    uint16_t b = 0;
    int n = 0;
    const bool* k = SDL_GetKeyboardState(&n);
    auto key = [&](SDL_Scancode s) { return int(s) < n && k[s]; };
    if (key(SDL_SCANCODE_X) || key(SDL_SCANCODE_K)) b |= kB;
    if (key(SDL_SCANCODE_Z) || key(SDL_SCANCODE_J)) b |= kY;
    if (key(SDL_SCANCODE_C) || key(SDL_SCANCODE_L)) b |= kA;
    if (key(SDL_SCANCODE_V) || key(SDL_SCANCODE_I)) b |= kX;
    if (key(SDL_SCANCODE_Q) || key(SDL_SCANCODE_U)) b |= kL;
    if (key(SDL_SCANCODE_E) || key(SDL_SCANCODE_O)) b |= kR;
    if (key(SDL_SCANCODE_RSHIFT) || key(SDL_SCANCODE_TAB)) b |= kSelect;
    if (key(SDL_SCANCODE_RETURN) || key(SDL_SCANCODE_KP_ENTER)) b |= kStart;
    if (key(SDL_SCANCODE_UP) || key(SDL_SCANCODE_W)) b |= kUp;
    if (key(SDL_SCANCODE_DOWN) || key(SDL_SCANCODE_S)) b |= kDown;
    if (key(SDL_SCANCODE_LEFT) || key(SDL_SCANCODE_A)) b |= kLeft;
    if (key(SDL_SCANCODE_RIGHT) || key(SDL_SCANCODE_D)) b |= kRight;

    for (const auto& p : pads_) {
        SDL_Gamepad* g = p.handle;
        auto btn = [&](SDL_GamepadButton x) { return SDL_GetGamepadButton(g, x); };
        if (btn(SDL_GAMEPAD_BUTTON_SOUTH)) b |= kB;
        if (btn(SDL_GAMEPAD_BUTTON_EAST)) b |= kA;
        if (btn(SDL_GAMEPAD_BUTTON_WEST)) b |= kY;
        if (btn(SDL_GAMEPAD_BUTTON_NORTH)) b |= kX;
        if (btn(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER)) b |= kL;
        if (btn(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) b |= kR;
        if (btn(SDL_GAMEPAD_BUTTON_BACK)) b |= kSelect;
        if (btn(SDL_GAMEPAD_BUTTON_START)) b |= kStart;
        const int lx = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX);
        const int ly = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY);
        constexpr int kDead = 16000;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_UP) || ly < -kDead) b |= kUp;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || ly > kDead) b |= kDown;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || lx < -kDead) b |= kLeft;
        if (btn(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || lx > kDead) b |= kRight;
    }
    if ((b & (kUp | kDown)) == (kUp | kDown)) b &= uint16_t(~(kUp | kDown));
    if ((b & (kLeft | kRight)) == (kLeft | kRight)) b &= uint16_t(~(kLeft | kRight));
    return b;
}

bool Input::pause_combo_held() const {
    for (const auto& p : pads_)
        if (SDL_GetGamepadButton(p.handle, SDL_GAMEPAD_BUTTON_BACK) &&
            SDL_GetGamepadButton(p.handle, SDL_GAMEPAD_BUTTON_START))
            return true;
    return false;
}

bool Input::rewind_held() const {
    if (SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_R]) return true;
    for (const auto& p : pads_)
        if (SDL_GetGamepadAxis(p.handle, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > 16000) return true;
    return false;
}

}  // namespace smbg
