#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <string>
#include <vector>

#include "app/audio.hpp"
#include "app/input.hpp"
#include "app/logo.hpp"
#include "app/text.hpp"
#include "rom/importer.hpp"

namespace smo {

struct AppOptions {
    std::vector<std::filesystem::path> rom_dirs;  // empty = default search
    std::string screenshot_path;                  // save the window to .png/.bmp and exit
    int screenshot_delay_ms = 0;                  // wait this long before the screenshot
    // splash (default) | main | romcheck | story | classic | remix | freeplay
    // splash1 / splash2 = show that splash card frozen fully visible (for screenshots)
    std::string start_screen = "splash";
    int window_w = 1280, window_h = 720;
};

enum class Screen { Splash, MainMenu, RomCheck, ModeInfo };
enum class Mode { Story, Classic, Remix, Freeplay };

class App {
public:
    int run(const AppOptions& opts);

private:
    bool init(const AppOptions& opts);
    void shutdown();
    void rescan_roms();
    void on_action(MenuAction a);
    void toggle_fullscreen();
    void update_view_size();

    void advance_splash();
    void update_splash();

    void render();
    void draw_splash();
    void draw_background();
    void draw_main_menu();
    void draw_rom_check();
    void draw_mode_info();
    void draw_footer_status();

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* target_ = nullptr;  // internal-resolution canvas
    int view_w_ = 384;

    Font font_;        // Press Start 2P: all regular text
    LogoFont logo_;    // Super Mario 256: logo and screen titles
    LogoFont splash_;  // Pretendo: the "Nintendo EPD" splash card
    Audio audio_;
    Input input_;

    std::vector<std::filesystem::path> rom_dirs_;
    RomSet roms_;

    Screen screen_ = Screen::MainMenu;
    int splash_card_ = 0;           // 0 = Flintdisk presents, 1 = Nintendo EPD
    uint64_t splash_start_ms_ = 0;  // when the current card started
    bool splash_frozen_ = false;    // screenshot mode: hold the card fully visible
    Mode mode_ = Mode::Story;
    int menu_index_ = 0;
    int rom_index_ = 0;
    uint64_t frame_ = 0;
    bool running_ = true;
};

}  // namespace smo
