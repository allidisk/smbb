#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <string>
#include <vector>

#include "app/audio.hpp"
#include "app/classic_session.hpp"
#include "app/manual_viewer.hpp"
#include "classic/jukebox.hpp"
#include "classic/music_player.hpp"
#include "classic/vault.hpp"
#include "app/input.hpp"
#include "app/logo.hpp"
#include "app/settings.hpp"
#include "app/text.hpp"
#include "rom/importer.hpp"

namespace smbg {

struct AppOptions {
    std::vector<std::filesystem::path> rom_dirs;  // empty = default search
    std::string screenshot_path;                  // save the window to .png/.bmp and exit
    int screenshot_delay_ms = 0;                  // wait this long before the screenshot
    // splash (default) | main | romcheck | story | classic | remix | freeplay | settings
    // splash1 / splash2 = show that splash card frozen fully visible (for screenshots)
    // play:smb1 | play:smb2j | play:smb2u | play:smb3 | play:smw | play:smb1-recomp
    std::string start_screen = "splash";
    int window_w = 1280, window_h = 720;
    bool fullscreen = false;  // start in fullscreen
    std::string movie_path;  // testing: play this recording's input instead of the controller
};

enum class Screen { Splash, MainMenu, RomCheck, ModeInfo, ClassicSelect, Playing, Extras, Vault, Manuals, ManualView, Jukebox, JukeboxTracks, Settings };
enum class Mode { Story, Classic, Remix, Freeplay };

class App {
public:
    int run(const AppOptions& opts);

private:
    bool init(const AppOptions& opts);
    void shutdown();
    void rescan_roms();
    void on_action(MenuAction a);
    bool is_fullscreen() const;
    void toggle_fullscreen();  // and remembers it in the settings
    void update_view_size();

    // `apply_settings`: the RC entries take the Settings menu's enhancements (not for test runs).
    void start_classic(GameId game, bool recompiled = false, bool apply_settings = true);
    void apply_settings();
    void stop_classic();
    void update_display_hz();

    void advance_splash();
    void update_splash();

    void render();
    void draw_splash();
    void draw_background(const SDL_FRect& area);  // full window resolution, under the UI canvas
    void draw_main_menu();
    void draw_rom_check();
    void draw_mode_info();
    void draw_footer_status();
    void draw_classic_select();
    void draw_extras();
    void draw_vault();
    void draw_manuals();
    void draw_manual_overlay();
    // Jukebox (app.cpp, end)
    void draw_jukebox();
    void draw_jukebox_tracks();
    void jukebox_action(MenuAction a);
    void jukebox_play(int index);
    void jukebox_step(int dir);
    void jukebox_stop();
    void jukebox_tick(double dt);
    void collect_heard();
    void rescan_extras();
    void start_vault(int index);
    void open_manual(int index, Screen back_to);
    void draw_list(const std::vector<std::string>& rows, const std::vector<std::string>& tags,
                   const std::vector<bool>& dim, int selected, float top, int visible_rows);
    void draw_pause();
    void draw_settings();
    void settings_action(MenuAction a);
    void draw_toast();
    bool do_save_state();
    bool do_load_state();
    void show_toast(std::string text);
    bool toast_visible() const;

    SDL_Window* window_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* target_ = nullptr;  // internal-resolution canvas
    int view_w_ = 384;

    Font font_;        // Press Start 2P: all regular text
    LogoFont logo_;    // Super Mario 256: logo and screen titles
    LogoFont splash_;  // Pretendo: the "Nintendo EPD" splash card
    std::vector<unsigned char> logo_ttf_, splash_ttf_;  // (their files; Press Start 2P if missing)
    Audio audio_;
    Input input_;

    std::vector<std::filesystem::path> rom_dirs_;
    RomSet roms_;

    ClassicSession classic_;
    Extras extras_;
    ManualViewer manual_viewer_;
    int extras_index_ = 0, vault_index_ = 0, manual_index_ = 0;
    Screen manual_back_ = Screen::Manuals;  // where Back from the manual viewer goes
    Screen return_screen_ = Screen::ClassicSelect;  // where Quit (pause menu) and Back (manual) go
    std::filesystem::path save_dir_;
    std::filesystem::path movie_dir_;
    double display_hz_ = 60.0;
    int classic_index_ = 0;
    bool paused_ = false;
    bool focus_pause_ = true;  // pause when the window loses focus (off for test runs: recordings, screenshots)
    int pause_index_ = 0;
    static constexpr int kPauseItems = 6;
    Settings settings_;
    int settings_index_ = 0;
    Screen settings_back_ = Screen::MainMenu;  // where Back from Settings goes
    std::string toast_;  // short message over the game ("STATE SAVED")
    uint64_t toast_until_ms_ = 0;
    bool pause_combo_prev_ = false;
    bool rewind_prev_ = false;  // rewind held last frame
    std::string message_;  // last error to show on the Classic select screen

    // Jukebox
    jukebox::Unlocks unlocks_;
    int jb_game_ = 0, jb_track_ = 0, jb_playing_ = -1;
    bool jb_forever_ = false;
    double jb_acc_ = 0;
    std::unique_ptr<jukebox::MusicPlayer> jb_player_;
    std::string jb_player_key_;
    jukebox::Playback jb_playback_;
    SDL_AudioStream* jb_stream_ = nullptr;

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

}  // namespace smbg
