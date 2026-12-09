#include "app/app.hpp"

#include <algorithm>
#include <cmath>

#include "app/view.hpp"
#include "classic/nes_carts.hpp"

namespace fs = std::filesystem;

extern "C" {
extern const unsigned char smbg_font_press_start_2p[];
}

namespace smbg {
namespace {

// A font that isn't in the repo (assets/fonts/<name>), the first found; empty if none.
std::vector<unsigned char> optional_font(const std::vector<fs::path>& dirs, const char* name) {
    for (const auto& d : dirs) {
        SDL_IOStream* io = SDL_IOFromFile((d / "fonts" / name).string().c_str(), "rb");
        if (!io) continue;
        std::vector<unsigned char> out;
        const Sint64 n = SDL_GetIOSize(io);
        if (n > 0) {
            out.resize(size_t(n));
            if (SDL_ReadIO(io, out.data(), out.size()) != out.size()) out.clear();
        }
        SDL_CloseIO(io);
        if (!out.empty()) return out;
    }
    return {};
}

// Palette for the shell UI (our own colors; no game assets).
constexpr Color kWhite{248, 248, 248};
constexpr Color kGrey{150, 156, 178};
constexpr Color kDim{96, 102, 128};
constexpr Color kGold{248, 200, 56};
constexpr Color kGreen{96, 220, 120};
constexpr Color kRed{240, 88, 72};

// Shown in the menu footer: the milestone this build belongs to.
constexpr const char* kBuildLabel = "M7";

// Menu motion, in real time (not frames) so it looks the same at 60, 144 or 180 Hz.
constexpr uint64_t kBackgroundMsPerPixel = 125;  // background grid drift: 8 px per second
constexpr uint64_t kCursorBlinkMs = 333;         // cursor blink: on 2 beats, off 1

struct ClassicEntry {
    GameId id;
    const char* title;
    const char* about;
    bool recompiled;
};

// Classic Mode's game list. The RECOMPILED test entries only appear once the build has
// produced each recompilation from your ROM.
std::vector<ClassicEntry> classic_entries() {
    std::vector<ClassicEntry> v = {
        {GameId::SMB1, "SUPER MARIO BROS.", "1985 - NES", false},
        {GameId::LostLevels, "THE LOST LEVELS", "1986 - Famicom Disk System", false},
        {GameId::SMB2USA, "SUPER MARIO BROS. 2", "1988 - NES", false},
        {GameId::SMB3, "SUPER MARIO BROS. 3", "1988 - NES", false},
        {GameId::SMW, "SUPER MARIO WORLD", "1990 - Super NES", false},
    };
    // Dev entries (M3/M4 testing): the static recompilations, where the build made them.
    if (has_recompilation(GameId::SMB1))
        v.push_back({GameId::SMB1, "SMB1 RECOMPILED", "Test build: the static recompilation", true});
    if (has_recompilation(GameId::LostLevels))
        v.push_back({GameId::LostLevels, "LOST LVLS RECOMPILED", "Test build: the static recompilation", true});
    if (has_recompilation(GameId::SMB2USA))
        v.push_back({GameId::SMB2USA, "SMB2 RECOMPILED", "Test build: the static recompilation", true});
    if (has_recompilation(GameId::SMB3))
        v.push_back({GameId::SMB3, "SMB3 RECOMPILED", "Test build: the static recompilation", true});
    if (has_recompilation(GameId::SMW))
        v.push_back({GameId::SMW, "SMW RECOMPILED", "Test build: the static recompilation", true});
    return v;
}

bool cursor_visible() { return (SDL_GetTicks() / kCursorBlinkMs) % 3 != 2; }

// Splash cards: fade in, hold, fade out. Any button skips to the next card.
constexpr uint64_t kSplashFadeMs = 450;
constexpr uint64_t kSplashHoldMs = 1500;
constexpr uint64_t kSplashTotalMs = kSplashFadeMs * 2 + kSplashHoldMs;
constexpr int kSplashCards = 2;

struct MenuItem {
    const char* label;
    const char* description;
};

constexpr MenuItem kMainItems[] = {
    {"STORY MODE", "SMB1 to Super Mario World in order, joined by cutscenes, in widescreen and smooth high frame rates."},
    {"CLASSIC MODE", "The original games, emulated exactly. Glitches and all."},
    {"REMIX MODE", "Crossover power-ups, missions and remixed levels."},
    {"FREEPLAY", "Play any level you have reached, from any game."},
    {"EXTRAS", "The Vault of more Mario games, and the original instruction manuals."},
    {"SETTINGS", "Fullscreen, smooth picture, infinite lives and more."},
    {"ROM CHECK", "See which game files were found, and what is missing."},
    {"QUIT", "Close the collection."},
};
constexpr int kMainCount = int(std::size(kMainItems));

struct ModeInfo {
    const char* title;
    const char* summary;
    const char* arrives;
    bool needs_all;  // false = any single game is enough
};

const ModeInfo& mode_info(Mode m) {
    static const ModeInfo kInfo[] = {
        {"STORY MODE", "SMB1, SMB2, SMB3 and Super Mario World, joined by dialogue-free cutscenes. Finish SMB1 to unlock The Lost Levels bonus adventure.",
         "Arrives in M8 (enhancements in M6-M7).", true},
        {"CLASSIC MODE", "Each game emulated exactly as the original hardware plays it.",
         "All five games are playable.", false},
        {"REMIX MODE", "Crossover power-ups, missions, remixed levels and character select.",
         "Arrives in M10.", true},
        {"FREEPLAY", "Any level from any game, unlocked by reaching it in Story or Classic.",
         "Arrives in M9.", true},
    };
    return kInfo[int(m)];
}

const char* short_name(GameId id) {
    switch (id) {
        case GameId::SMB1: return "Super Mario Bros.";
        case GameId::LostLevels: return "The Lost Levels (FDS)";
        case GameId::SMB2USA: return "Super Mario Bros. 2";
        case GameId::SMB3: return "Super Mario Bros. 3";
        case GameId::SMW: return "Super Mario World";
        case GameId::FdsBios: return "FDS BIOS (optional)";
        default: return "?";
    }
}

// "C:\...\ROMs\foo.zip > foo.nes"  ->  "foo.zip > foo.nes"
std::string short_source(const std::string& source) {
    auto split = source.find(" > ");
    std::string file = source.substr(0, split);
    std::string rest = split == std::string::npos ? "" : source.substr(split);
    return fs::path(file).filename().string() + rest;
}

void fill_rect(SDL_Renderer* r, float x, float y, float w, float h, Color c) {
    SDL_SetRenderDrawColor(r, c.r, c.g, c.b, c.a);
    SDL_FRect rc{x, y, w, h};
    SDL_RenderFillRect(r, &rc);
}

// Half-width of a stadium (rectangle with fully rounded ends) at row `y`,
// measured from its center line. Returns -1 if the row is outside the shape.
float stadium_half_width(float y, float top, float w, float h) {
    const float r = h * 0.5f;
    const float dy = (y + 0.5f) - (top + r);
    if (std::fabs(dy) > r) return -1.0f;
    return (w * 0.5f - r) + std::sqrt(r * r - dy * dy);
}

// Pixel-crisp stadium outline (the racetrack shape around the classic Nintendo logo),
// drawn as at most two horizontal spans per row.
void draw_stadium_ring(SDL_Renderer* rd, float x, float y, int w, int h, int thickness, Color c) {
    SDL_SetRenderDrawColor(rd, c.r, c.g, c.b, c.a);
    const float cx = x + w * 0.5f;
    const int t = thickness;
    for (int row = 0; row < h; ++row) {
        const float ry = y + float(row);
        const float outer = stadium_half_width(float(row), 0.0f, float(w), float(h));
        if (outer < 0) continue;
        const float inner = stadium_half_width(float(row), float(t), float(w - 2 * t), float(h - 2 * t));
        const float ol = std::round(cx - outer), orr = std::round(cx + outer);
        if (inner < 0) {
            SDL_FRect span{ol, ry, orr - ol, 1};
            SDL_RenderFillRect(rd, &span);
        } else {
            const float il = std::round(cx - inner), ir = std::round(cx + inner);
            SDL_FRect left{ol, ry, il - ol, 1};
            SDL_FRect right{ir, ry, orr - ir, 1};
            SDL_RenderFillRect(rd, &left);
            SDL_RenderFillRect(rd, &right);
        }
    }
}

}  // namespace

// ---------------------------------------------------------------------------

int App::run(const AppOptions& opts) {
    if (!init(opts)) {
        shutdown();
        return 1;
    }

    std::vector<MenuAction> actions;
    const bool screenshot = !opts.screenshot_path.empty();
    focus_pause_ = !screenshot && opts.movie_path.empty();
    classic_.set_muted(!focus_pause_);  // test runs play silently
    const uint64_t start_ms = SDL_GetTicks();
    uint64_t last_counter = SDL_GetPerformanceCounter();
    const double counter_hz = double(SDL_GetPerformanceFrequency());

    while (running_) {
        const uint64_t now = SDL_GetPerformanceCounter();
        const double dt = double(now - last_counter) / counter_hz;
        last_counter = now;

        SDL_Event e;
        actions.clear();
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running_ = false;
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) update_view_size();
            if (e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED) update_display_hz();
            if (e.type == SDL_EVENT_WINDOW_FOCUS_LOST && screen_ == Screen::Playing && !paused_ && focus_pause_) {
                paused_ = true;  // don't keep playing (or lose a life) while the window is in the background
                pause_index_ = 0;
                classic_.set_paused(true);
            }
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
                toggle_fullscreen();
                continue;
            }
            // Quick save / load while a game is running: F5 saves, F8 loads.
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat && screen_ == Screen::Playing &&
                (e.key.key == SDLK_F5 || e.key.key == SDLK_F8)) {
                if (e.key.key == SDLK_F5) do_save_state();
                else do_load_state();
                continue;
            }
            if (screen_ == Screen::Splash) {
                // Any key, button or click skips the current card.
                const bool press = (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat) ||
                                   e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN ||
                                   e.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                if (press) {
                    advance_splash();
                    continue;
                }
            }
            input_.handle_event(e, actions);
        }
        // Gamepad pause combo (Back + Start), on the press edge.
        const bool combo = input_.pause_combo_held();
        if (combo && !pause_combo_prev_ && screen_ == Screen::Playing) actions.push_back(MenuAction::Pause);
        pause_combo_prev_ = combo;

        for (MenuAction a : actions) on_action(a);
        if (screen_ == Screen::Splash) update_splash();
        if (screen_ == Screen::Playing && !paused_) {
            // While the combo is held, don't also send Select+Start to the game.
            const uint16_t buttons = combo ? 0
                                   : (classic_.uses_nes_layout() ? input_.poll_nes_buttons((classic_.abilities() & 1) != 0)
                                                                 : input_.poll_snes_buttons());
            // Rewind (M6): held R or left trigger.
            const bool rw = input_.rewind_held();
            if (rw && !rewind_prev_) {
                if (classic_.set_rewinding(true)) show_toast("REWIND");
                else show_toast("REWIND: NOT FOR THIS GAME");
            } else if (!rw && classic_.rewinding()) {
                classic_.set_rewinding(false);
            }
            rewind_prev_ = rw;

            classic_.update(dt, display_hz_, buttons);
            collect_heard();
        }
        jukebox_tick(dt);

        render();

        if (screenshot && frame_ >= 3 && SDL_GetTicks() - start_ms >= uint64_t(opts.screenshot_delay_ms)) {
            // Read back the full window (including any black bars) and save it.
            SDL_Surface* shot = SDL_RenderReadPixels(renderer_, nullptr);
            const std::string& p = opts.screenshot_path;
            const bool png = p.size() > 4 && SDL_strcasecmp(p.c_str() + p.size() - 4, ".png") == 0;
            bool ok = shot && (png ? SDL_SavePNG(shot, p.c_str()) : SDL_SaveBMP(shot, p.c_str()));
            if (shot) SDL_DestroySurface(shot);
            if (!ok) SDL_Log("Screenshot failed: %s", SDL_GetError());
            running_ = false;
        }
        SDL_RenderPresent(renderer_);
        ++frame_;
    }

    shutdown();
    return 0;
}

bool App::init(const AppOptions& opts) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMEPAD)) {
        SDL_Log("SDL_Init failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetAppMetadata("Super Mario Beginnings", "0.0.1", "local.supermariobeginnings");

    const char* base = SDL_GetBasePath();
    // (SDL's base path ends in a separator; without it, parent_path is the folder above)
    fs::path exe_dir = base ? fs::path(base) : fs::current_path();
    if (!exe_dir.has_filename()) exe_dir = exe_dir.parent_path();
    save_dir_ = exe_dir / "saves";    // portable: saves live next to the exe
    settings_.load(save_dir_ / "settings.cfg");

    window_ = SDL_CreateWindow("Super Mario Beginnings", opts.window_w, opts.window_h,
                               SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!window_) {
        SDL_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return false;
    }
    renderer_ = SDL_CreateRenderer(window_, nullptr);
    if (!renderer_) {
        SDL_Log("SDL_CreateRenderer failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetRenderVSync(renderer_, 1);
    // Test runs (screenshots, recordings) keep the window size they ask for.
    const bool test_run = !opts.screenshot_path.empty() || !opts.movie_path.empty();
    if ((opts.fullscreen || (settings_.fullscreen && !test_run)) && !SDL_SetWindowFullscreen(window_, true))
        SDL_Log("Fullscreen failed: %s", SDL_GetError());
    {
        int vs = 0;
        SDL_GetRenderVSync(renderer_, &vs);
        SDL_Log("Renderer: %s, vsync %d", SDL_GetRendererName(renderer_), vs);
    }
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    target_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                view::kMaxWidth, view::kHeight);
    if (!target_) {
        SDL_Log("Render target failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetTextureScaleMode(target_, SDL_SCALEMODE_PIXELART);

    if (!font_.init(renderer_)) return false;
    {
        // Not in the repo: if they're missing, Press Start 2P stands in.
        std::error_code ec;
        const std::vector<fs::path> dirs{exe_dir / "assets", exe_dir.parent_path() / "assets", fs::current_path(ec) / "assets"};
        logo_ttf_ = optional_font(dirs, "SuperMario256.ttf");
        splash_ttf_ = optional_font(dirs, "Pretendo.ttf");
    }
    if (!logo_.init(renderer_, logo_ttf_.empty() ? smbg_font_press_start_2p : logo_ttf_.data())) return false;
    if (!splash_.init(renderer_, splash_ttf_.empty() ? smbg_font_press_start_2p : splash_ttf_.data())) return false;
    audio_.init();  // optional
    update_view_size();
    update_display_hz();

    if (opts.rom_dirs.empty()) {
        rom_dirs_ = default_search_dirs(exe_dir, fs::current_path());
    } else {
        rom_dirs_ = opts.rom_dirs;
    }
    unlocks_.load(save_dir_ / "jukebox.cfg");
    {
        std::error_code ec;
        jukebox::set_asset_dirs({exe_dir / "assets", exe_dir.parent_path() / "assets", fs::current_path(ec) / "assets"});
        classic_.set_pose_dirs({exe_dir / "assets" / "backports", exe_dir.parent_path() / "assets" / "backports", fs::current_path(ec) / "assets" / "backports"});
    }
    movie_dir_ = exe_dir / "movies";  // input recordings of every Classic session
    rescan_roms();
    rescan_extras();

    splash_start_ms_ = SDL_GetTicks();
    if (opts.start_screen == "splash") screen_ = Screen::Splash;
    else if (opts.start_screen == "splash1" || opts.start_screen == "splash2") {
        screen_ = Screen::Splash;
        splash_card_ = opts.start_screen == "splash1" ? 0 : 1;
        splash_frozen_ = true;
    }
    else if (opts.start_screen == "romcheck") screen_ = Screen::RomCheck;
    else if (opts.start_screen == "extras") screen_ = Screen::Extras;
    else if (opts.start_screen == "vault") screen_ = Screen::Vault;
    else if (opts.start_screen == "manuals") screen_ = Screen::Manuals;
    else if (opts.start_screen == "jukebox") screen_ = Screen::Jukebox;
    else if (opts.start_screen.rfind("jukebox:", 0) == 0) {
        // jukebox:<game index>[:<track to play>]
        jb_game_ = std::atoi(opts.start_screen.c_str() + 8);
        screen_ = Screen::JukeboxTracks;
        if (const char* t = SDL_strchr(opts.start_screen.c_str() + 8, ':')) jukebox_play(jb_track_ = std::atoi(t + 1));
    }
    else if (opts.start_screen.rfind("manual:", 0) == 0) open_manual(std::atoi(opts.start_screen.c_str() + 7), Screen::Manuals);
    else if (opts.start_screen.rfind("vault:", 0) == 0) start_vault(std::atoi(opts.start_screen.c_str() + 6));
    else if (opts.start_screen == "story") { screen_ = Screen::ModeInfo; mode_ = Mode::Story; }
    else if (opts.start_screen == "classic") { screen_ = Screen::ClassicSelect; }
    else if (opts.start_screen.rfind("play:", 0) == 0) {
        std::string key = opts.start_screen.substr(5);
        // Test suffixes: +enh (enhanced renderer), +split (independent music and effects),
        // +noslow, +lives, +wide.
        auto suffix = [&](const std::string& sfx) {
            const auto at = key.find(sfx);
            if (at == std::string::npos) return false;
            key.erase(at, sfx.size());
            return true;
        };
        const bool enh = suffix("+enh");
        const bool split = suffix("+split");
        const bool fast = suffix("+noslow");
        const bool lives = suffix("+lives");
        const bool wide = suffix("+wide");  // widescreen (with +enh)
        for (const auto& k : known_roms())
            if (key == k.key && k.id != GameId::FdsBios) start_classic(k.id);
        // Test runs (screenshots, recordings) take only the +suffixes, not the saved settings.
        if (key == "smb1-recomp") start_classic(GameId::SMB1, true, false);
        if (key == "smb2j-recomp") start_classic(GameId::LostLevels, true, false);
        if (key == "smb2u-recomp") start_classic(GameId::SMB2USA, true, false);
        if (key == "smb3-recomp") start_classic(GameId::SMB3, true, false);
        if (key == "smw-recomp") start_classic(GameId::SMW, true, false);
        if (enh) classic_.set_enhanced(true);
        if (split) classic_.set_independent_sound(true);
        if (fast) classic_.set_no_slowdown(true);
        if (lives) classic_.set_infinite_lives(true);
        if (wide) classic_.set_widescreen(true);
        if (!opts.movie_path.empty()) {
            Movie mv;
            std::string err;
            if (mv.load(opts.movie_path, &err)) classic_.play_movie(mv.frames);
        }
    }
    else if (opts.start_screen == "settings") screen_ = Screen::Settings;
    else if (opts.start_screen == "remix") { screen_ = Screen::ModeInfo; mode_ = Mode::Remix; }
    else if (opts.start_screen == "freeplay") { screen_ = Screen::ModeInfo; mode_ = Mode::Freeplay; }
    return true;
}

void App::shutdown() {
    classic_.stop();  // writes any pending save
    jb_player_.reset();
    if (jb_stream_) SDL_DestroyAudioStream(jb_stream_);
    jb_stream_ = nullptr;
    input_.shutdown();
    audio_.shutdown();
    logo_.shutdown();
    font_.shutdown();
    if (target_) SDL_DestroyTexture(target_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    target_ = nullptr;
    renderer_ = nullptr;
    window_ = nullptr;
    SDL_Quit();
}

void App::rescan_roms() {
    roms_ = import_roms(rom_dirs_);
    SDL_Log("ROM check: %d/%d required ROMs found", roms_.required_found(), roms_.required_total());
}

bool App::is_fullscreen() const { return (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0; }

void App::toggle_fullscreen() {
    const bool on = !is_fullscreen();
    if (!SDL_SetWindowFullscreen(window_, on)) {
        SDL_Log("Fullscreen failed: %s", SDL_GetError());
        return;
    }
    settings_.fullscreen = on;
    settings_.save();
}

void App::update_view_size() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    view_w_ = view::width_for_window(w, h);
}

void App::update_display_hz() {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetDisplayForWindow(window_));
    display_hz_ = (mode && mode->refresh_rate > 0) ? double(mode->refresh_rate) : 60.0;
    SDL_Log("Display refresh: %.3f Hz", display_hz_);
}

void App::start_classic(GameId game, bool recompiled, bool apply) {
    std::string err;
    if (!classic_.start(renderer_, roms_, game, save_dir_, movie_dir_, recompiled, &err)) {
        message_ = std::string("Could not start: ") + err;
        SDL_Log("%s", message_.c_str());
        screen_ = Screen::ClassicSelect;
        return;
    }
    message_.clear();
    paused_ = false;
    pause_index_ = 0;
    return_screen_ = Screen::ClassicSelect;
    screen_ = Screen::Playing;
    if (recompiled && apply) apply_settings();
}

// The Settings menu's enhancements, on the running game. Only the RC entries take them (they
// stand in for Story Mode until it exists); Classic's emulated games and the Vault stay original.
void App::apply_settings() {
    if (!classic_.active() || !classic_.recompiled()) return;
    if (classic_.enhanced() != settings_.smooth) classic_.set_enhanced(settings_.smooth);
    classic_.set_run_ahead(settings_.run_ahead);
    classic_.set_independent_sound(settings_.separate_sound);
    classic_.set_no_slowdown(settings_.no_slowdown);
    classic_.set_infinite_lives(settings_.infinite_lives);
    classic_.set_abilities(settings_.abilities());
    classic_.set_widescreen(settings_.smooth && settings_.widescreen);
}

void App::stop_classic() {
    classic_.stop();
    paused_ = false;
    screen_ = return_screen_;
}

void App::rescan_extras() {
    std::vector<fs::path> roots;
    for (const auto& d : rom_dirs_)
        if (d.filename() != "ROMs") roots.push_back(d);  // the search roots (not their ROMs/ subfolders)
    extras_ = scan_extras(roots);
    SDL_Log("Extras: %zu Vault games, %zu manuals, BIOS: GB %s, GBC %s, GBA %s", extras_.vault.size(),
            extras_.manuals.size(), extras_.bios.gb.empty() ? "no" : "yes", extras_.bios.gbc.empty() ? "no" : "yes",
            extras_.bios.gba.empty() ? "no" : "yes");
}

void App::start_vault(int index) {
    const VaultGame& g = extras_.vault[size_t(index)];
    std::string err;
    auto core = make_vault_core(g, extras_.bios, save_dir_, &err);
    if (!core || !classic_.start_core(renderer_, std::move(core), "vault-" + g.key, movie_dir_)) {
        message_ = "Can't start " + g.title + ": " + err;
        audio_.ui_back();
        return;
    }
    message_.clear();
    audio_.ui_confirm();
    return_screen_ = Screen::Vault;
    paused_ = false;
    pause_index_ = 0;
    screen_ = Screen::Playing;
}

void App::open_manual(int index, Screen back_to) {
    if (index < 0 || size_t(index) >= extras_.manuals.size()) return;
    std::string err;
    if (!manual_viewer_.open(renderer_, extras_.manuals[size_t(index)].path, &err)) {
        message_ = "Can't open the manual: " + err;
        audio_.ui_back();
        return;
    }
    message_.clear();
    audio_.ui_confirm();
    manual_back_ = back_to;
    screen_ = Screen::ManualView;
}

// ---------------------------------------------------------------------------

void App::advance_splash() {
    splash_frozen_ = false;
    ++splash_card_;
    splash_start_ms_ = SDL_GetTicks();
    if (splash_card_ >= kSplashCards) screen_ = Screen::MainMenu;
}

void App::update_splash() {
    if (splash_frozen_) return;
    if (SDL_GetTicks() - splash_start_ms_ >= kSplashTotalMs) advance_splash();
}

void App::on_action(MenuAction a) {
    switch (screen_) {
        case Screen::Splash:
            break;  // handled directly from raw events
        case Screen::MainMenu:
            if (a == MenuAction::Up || a == MenuAction::Down) {
                const int d = (a == MenuAction::Up) ? -1 : 1;
                menu_index_ = (menu_index_ + d + kMainCount) % kMainCount;
                audio_.ui_move();
            } else if (a == MenuAction::Confirm) {
                audio_.ui_confirm();
                if (menu_index_ == 1) {
                    screen_ = Screen::ClassicSelect;
                    message_.clear();
                } else if (menu_index_ <= 3) {
                    mode_ = Mode(menu_index_);
                    screen_ = Screen::ModeInfo;
                } else if (menu_index_ == 4) {
                    screen_ = Screen::Extras;
                    message_.clear();
                } else if (menu_index_ == 5) {
                    settings_back_ = Screen::MainMenu;
                    settings_index_ = 0;
                    screen_ = Screen::Settings;
                } else if (menu_index_ == 6) {
                    screen_ = Screen::RomCheck;
                } else {
                    running_ = false;
                }
            } else if (a == MenuAction::Back) {
                if (menu_index_ != kMainCount - 1) {
                    menu_index_ = kMainCount - 1;  // jump to QUIT
                    audio_.ui_move();
                }
            }
            break;

        case Screen::ClassicSelect: {
            const auto entries = classic_entries();
            const int kGames = int(entries.size());
            if (a == MenuAction::Up || a == MenuAction::Down) {
                const int d = (a == MenuAction::Up) ? -1 : 1;
                classic_index_ = (classic_index_ + d + kGames) % kGames;
                message_.clear();
                audio_.ui_move();
            } else if (a == MenuAction::Confirm) {
                const ClassicEntry& e = entries[size_t(classic_index_)];
                if (!roms_.has(e.id)) {
                    audio_.ui_back();
                    message_ = "This game's ROM wasn't found. See ROM Check.";
                } else {
                    audio_.ui_confirm();
                    start_classic(e.id, e.recompiled);
                }
            } else if (a == MenuAction::Alt) {
                const int m = manual_for_game(extras_, entries[size_t(classic_index_)].id);
                if (m >= 0) open_manual(m, Screen::ClassicSelect);
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                screen_ = Screen::MainMenu;
            }
            break;
        }

        case Screen::Extras:
            if (a == MenuAction::Up || a == MenuAction::Down) {
                extras_index_ = (extras_index_ + (a == MenuAction::Up ? 2 : 1)) % 3;
                audio_.ui_move();
            } else if (a == MenuAction::Confirm) {
                audio_.ui_confirm();
                message_.clear();
                screen_ = extras_index_ == 0 ? Screen::Vault : extras_index_ == 1 ? Screen::Manuals : Screen::Jukebox;
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                screen_ = Screen::MainMenu;
            }
            break;

        case Screen::Vault: {
            const int n = int(extras_.vault.size());
            if ((a == MenuAction::Up || a == MenuAction::Down) && n > 0) {
                vault_index_ = (vault_index_ + (a == MenuAction::Up ? -1 : 1) + n) % n;
                message_.clear();
                audio_.ui_move();
            } else if (a == MenuAction::Confirm && n > 0) {
                start_vault(vault_index_);
            } else if (a == MenuAction::Alt && n > 0) {
                open_manual(extras_.vault[size_t(vault_index_)].manual, Screen::Vault);
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                screen_ = Screen::Extras;
            }
            break;
        }

        case Screen::Manuals: {
            const int n = int(extras_.manuals.size());
            if ((a == MenuAction::Up || a == MenuAction::Down) && n > 0) {
                manual_index_ = (manual_index_ + (a == MenuAction::Up ? -1 : 1) + n) % n;
                audio_.ui_move();
            } else if (a == MenuAction::Confirm && n > 0) {
                open_manual(manual_index_, Screen::Manuals);
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                screen_ = Screen::Extras;
            }
            break;
        }

        case Screen::Settings:
            settings_action(a);
            break;

        case Screen::Jukebox:
        case Screen::JukeboxTracks:
            jukebox_action(a);
            break;

        case Screen::ManualView:
            if (a == MenuAction::Right) manual_viewer_.next_page();
            else if (a == MenuAction::Left) manual_viewer_.prev_page();
            else if (a == MenuAction::Down) { if (manual_viewer_.zoomed()) manual_viewer_.scroll(0.2f); else manual_viewer_.next_page(); }
            else if (a == MenuAction::Up) { if (manual_viewer_.zoomed()) manual_viewer_.scroll(-0.2f); else manual_viewer_.prev_page(); }
            else if (a == MenuAction::Confirm) manual_viewer_.toggle_zoom();
            else if (a == MenuAction::Alt) {
                // Open in the system's PDF reader instead.
                const std::string url = "file:///" + fs::absolute(manual_viewer_.path()).generic_string();
                SDL_OpenURL(url.c_str());
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                manual_viewer_.close();
                screen_ = manual_back_;
            }
            break;

        case Screen::Playing:
            if (!paused_) {
                if (a == MenuAction::Pause) {
                    paused_ = true;
                    pause_index_ = 0;
                    classic_.set_paused(true);
                    audio_.ui_confirm();
                }
                break;
            }
            // Pause menu: RESUME, SAVE STATE, LOAD STATE, RESET, SETTINGS, QUIT TO MENU
            if (a == MenuAction::Up || a == MenuAction::Down) {
                const int d = (a == MenuAction::Up) ? -1 : 1;
                pause_index_ = (pause_index_ + d + kPauseItems) % kPauseItems;
                audio_.ui_move();
            } else if (a == MenuAction::Back || a == MenuAction::Pause ||
                       (a == MenuAction::Confirm && pause_index_ == 0)) {
                paused_ = false;
                classic_.set_paused(false);
            } else if (a == MenuAction::Confirm && pause_index_ == 1) {
                if (do_save_state()) {  // resume right away, like a quick save
                    paused_ = false;
                    classic_.set_paused(false);
                }
            } else if (a == MenuAction::Confirm && pause_index_ == 2) {
                if (do_load_state()) {
                    paused_ = false;
                    classic_.set_paused(false);
                }
            } else if (a == MenuAction::Confirm && pause_index_ == 3) {
                classic_.reset();
                paused_ = false;
                classic_.set_paused(false);
            } else if (a == MenuAction::Confirm && pause_index_ == 4) {
                audio_.ui_confirm();
                settings_back_ = Screen::Playing;
                settings_index_ = 0;
                screen_ = Screen::Settings;  // (the game stays paused)
            } else if (a == MenuAction::Confirm && pause_index_ == 5) {
                audio_.ui_back();
                stop_classic();
            }
            break;

        case Screen::RomCheck:
            if (a == MenuAction::Up || a == MenuAction::Down) {
                const int d = (a == MenuAction::Up) ? -1 : 1;
                rom_index_ = (rom_index_ + d + kGameCount) % kGameCount;
                audio_.ui_move();
            } else if (a == MenuAction::Confirm) {
                audio_.ui_confirm();
                rescan_roms();
            } else if (a == MenuAction::Back) {
                audio_.ui_back();
                screen_ = Screen::MainMenu;
            }
            break;

        case Screen::ModeInfo:
            if (a == MenuAction::Back || a == MenuAction::Confirm) {
                audio_.ui_back();
                screen_ = Screen::MainMenu;
            }
            break;
    }
}

// ---------------------------------------------------------------------------

void App::render() {
    const bool playing = screen_ == Screen::Playing;

    // Draw the UI at internal resolution onto a transparent canvas. It goes over the
    // menu background (drawn at full window resolution) or over the game picture.
    SDL_SetRenderTarget(renderer_, target_);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 0);
    SDL_RenderClear(renderer_);
    switch (screen_) {
        case Screen::Splash: draw_splash(); break;
        case Screen::MainMenu: draw_main_menu(); break;
        case Screen::RomCheck: draw_rom_check(); break;
        case Screen::ModeInfo: draw_mode_info(); break;
        case Screen::Settings: draw_settings(); break;
        case Screen::ClassicSelect: draw_classic_select(); break;
        case Screen::Extras: draw_extras(); break;
        case Screen::Vault: draw_vault(); break;
        case Screen::Manuals: draw_manuals(); break;
        case Screen::ManualView: draw_manual_overlay(); break;
        case Screen::Jukebox: draw_jukebox(); break;
        case Screen::JukeboxTracks: draw_jukebox_tracks(); break;
        case Screen::Playing: if (paused_) draw_pause(); break;
    }
    if (screen_ == Screen::Playing) draw_toast();

    // Scale to the window with black bars where the aspect ratio doesn't match.
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    int ww = 0, wh = 0;
    SDL_GetCurrentRenderOutputSize(renderer_, &ww, &wh);
    const SDL_FRect dst = view::fit_rect(ww, wh, view_w_, view::kHeight);
    if (playing) classic_.draw(renderer_, ww, wh);
    else if (screen_ == Screen::ManualView) {
        // Leave room for the title bar and the controls bar (each ~18/240 of the view).
        const float bar = dst.h * 18.0f / 240.0f;
        manual_viewer_.draw(renderer_, SDL_FRect{dst.x, dst.y + bar, dst.w, dst.h - 2 * bar});
    } else if (screen_ != Screen::Splash) draw_background(dst);
    if (!playing || paused_ || toast_visible()) {
        // Drawing translucent shapes onto a cleared (transparent) canvas leaves its colors
        // already multiplied by alpha, so composite it as premultiplied: exact colors.
        SDL_SetTextureBlendMode(target_, SDL_BLENDMODE_BLEND_PREMULTIPLIED);
        SDL_FRect src{0, 0, float(view_w_), float(view::kHeight)};
        SDL_RenderTexture(renderer_, target_, &src, &dst);
    }
}

void App::draw_classic_select() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 8, "CLASSIC MODE", 24, LogoStyle::Gold);
    font_.draw_centered(renderer_, cx, 40, "The originals, exactly as they played.", kGrey);

    const auto kGames = classic_entries();
    const int count = int(kGames.size());
    if (classic_index_ >= count) classic_index_ = 0;

    // Up to 10 entries: tighten the spacing when the recompiled test entries are present.
    const float panel_w = 250, top = count > 6 ? 56.0f : 58.0f, step = count > 6 ? 14.0f : 16.0f;
    fill_rect(renderer_, cx - panel_w / 2, top - 6, panel_w, step * float(count) + 8, Color{8, 8, 24, 170});
    for (int i = 0; i < count; ++i) {
        const ClassicEntry& g = kGames[size_t(i)];
        const bool sel = i == classic_index_;
        const bool avail = roms_.has(g.id);
        const float y = top + i * step;
        const float x = cx - panel_w / 2 + 26;
        if (sel) fill_rect(renderer_, cx - panel_w / 2, y - 4, panel_w, step, Color{60, 64, 120, 200});
        font_.draw(renderer_, x, y, g.title, sel ? kWhite : (avail ? kGrey : kDim));
        if (!roms_.has(g.id)) font_.draw(renderer_, cx + panel_w / 2 - 8 - Font::width("--"), y, "--", kRed);
        else if (g.recompiled) font_.draw(renderer_, cx + panel_w / 2 - 8 - Font::width("RC"), y, "RC", kGold);
        if (sel && cursor_visible()) font_.draw(renderer_, x - 14, y, ">", kGold);
    }

    float y = top + step * float(count) + 10;
    font_.draw_centered(renderer_, cx, y, kGames[size_t(classic_index_)].about, kGrey);
    y += 14;
    if (!message_.empty()) {
        for (auto& line : Font::wrap(message_, size_t((view_w_ - 24) / Font::kCell))) {
            font_.draw_centered(renderer_, cx, y, line, kRed);
            y += 10;
        }
    }

    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: PLAY", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK: MENU")), fy, "BACK: MENU", kGrey);
}

bool App::do_save_state() {
    if (!classic_.supports_states()) {
        audio_.ui_back();
        show_toast("SAVE STATES: NOT IN RECOMPILED GAMES");
        return false;
    }
    if (!classic_.save_state()) {
        audio_.ui_back();
        show_toast("COULDN'T SAVE STATE");
        return false;
    }
    audio_.ui_confirm();
    show_toast("STATE SAVED");
    return true;
}

bool App::do_load_state() {
    if (!classic_.supports_states()) {
        audio_.ui_back();
        show_toast("SAVE STATES: NOT IN RECOMPILED GAMES");
        return false;
    }
    if (!classic_.has_state()) {
        audio_.ui_back();
        show_toast("NO STATE SAVED YET (F5 SAVES)");
        return false;
    }
    if (!classic_.load_state()) {
        audio_.ui_back();
        show_toast("COULDN'T LOAD STATE");
        return false;
    }
    audio_.ui_confirm();
    show_toast("STATE LOADED");
    return true;
}

void App::show_toast(std::string text) {
    toast_ = std::move(text);
    toast_until_ms_ = SDL_GetTicks() + 1600;
}

bool App::toast_visible() const { return !toast_.empty() && SDL_GetTicks() < toast_until_ms_; }

void App::draw_toast() {
    if (!toast_visible()) return;
    const float w = float(Font::width(toast_) + 16), h = 16;
    const float x = std::floor((view_w_ - w) * 0.5f), y = 10;
    fill_rect(renderer_, x, y, w, h, Color{12, 12, 34, 225});
    fill_rect(renderer_, x, y + h - 2, w, 2, kGold);
    font_.draw(renderer_, x + 8, y + 4, toast_, kWhite);
}

void App::draw_list(const std::vector<std::string>& rows, const std::vector<std::string>& tags,
                    const std::vector<bool>& dim, int selected, float top, int visible_rows) {
    const float cx = view_w_ * 0.5f, panel_w = float(view_w_ - 20), step = 14;
    const int n = int(rows.size());
    int first = 0;
    if (n > visible_rows) first = std::clamp(selected - visible_rows / 2, 0, n - visible_rows);
    const int shown = std::min(n, visible_rows);
    fill_rect(renderer_, cx - panel_w / 2, top - 5, panel_w, step * float(shown) + 6, Color{8, 8, 24, 170});
    for (int k = 0; k < shown; ++k) {
        const int i = first + k;
        const float y = top + float(k) * step;
        const bool sel = i == selected;
        if (sel) fill_rect(renderer_, cx - panel_w / 2, y - 4, panel_w, step, Color{60, 64, 120, 200});
        const float x = cx - panel_w / 2 + 20;
        std::string label = rows[size_t(i)];
        // Fit the title in the space left of its tag.
        const size_t room = size_t(std::max(4.0f, (panel_w - 36 - float(Font::width(tags[size_t(i)]))) / Font::kCell));
        if (label.size() > room) label = label.substr(0, room - 1) + ".";
        font_.draw(renderer_, x, y, label, dim[size_t(i)] ? kDim : (sel ? kWhite : kGrey));
        const std::string& tag = tags[size_t(i)];
        if (!tag.empty()) font_.draw(renderer_, cx + panel_w / 2 - 8 - Font::width(tag), y, tag, sel ? kGold : kDim);
        if (sel && cursor_visible()) font_.draw(renderer_, x - 14, y, ">", kGold);
    }
    if (first > 0) font_.draw_centered(renderer_, cx, top - 14, "^", kDim);
    if (first + shown < n) font_.draw_centered(renderer_, cx, top + step * float(shown) + 2, "v", kDim);
}

void App::draw_extras() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 8, "EXTRAS", 24, LogoStyle::Gold);
    static constexpr const char* kItems[3] = {"VAULT", "MANUALS", "JUKEBOX"};
    char vault_info[64], manual_info[64], jukebox_info[96];
    SDL_snprintf(vault_info, sizeof(vault_info), "%zu more Mario games, emulated as they are.", extras_.vault.size());
    SDL_snprintf(manual_info, sizeof(manual_info), "%zu original instruction manuals.", extras_.manuals.size());
    {
        int heard = 0, total = 0;
        for (const auto& c : jukebox::catalogs())
            if (c.driver != "none") {
                heard += unlocks_.count(c.key);
                total += int(c.tracks.size());
            }
        SDL_snprintf(jukebox_info, sizeof(jukebox_info), "Every song, unlocked by hearing it in the game. %d of %d heard.",
                     heard, total);
    }
    const char* kInfo[3] = {vault_info, manual_info, jukebox_info};
    const float panel_w = 200, top = 64, step = 22;
    fill_rect(renderer_, cx - panel_w / 2, top - 8, panel_w, step * 3 + 6, Color{8, 8, 24, 170});
    for (int i = 0; i < 3; ++i) {
        const bool sel = i == extras_index_;
        const float y = top + i * step;
        font_.draw_centered(renderer_, cx, y, kItems[i], sel ? kWhite : kGrey, 1);
        if (sel && cursor_visible()) font_.draw(renderer_, cx - 60, y, ">", kGold);
    }
    const size_t max_chars = size_t((view_w_ - 24) / Font::kCell);
    float y = 140;
    for (auto& line : Font::wrap(kInfo[extras_index_], max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kGrey);
        y += 11;
    }
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: OPEN", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK: MENU")), fy, "BACK: MENU", kGrey);
}

void App::draw_vault() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 6, "VAULT", 24, LogoStyle::Gold);
    if (extras_.vault.empty()) {
        font_.draw_centered(renderer_, cx, 90, "No games found.", kGrey);
        font_.draw_centered(renderer_, cx, 104, "Put them in ROMs\\Bonus and come back.", kDim);
    } else {
        std::vector<std::string> rows, tags;
        std::vector<bool> dim;
        for (const auto& g : extras_.vault) {
            rows.push_back(g.title);
            tags.push_back(g.problem.empty() ? system_name(g.system) : "--");
            dim.push_back(!g.problem.empty());
        }
        draw_list(rows, tags, dim, vault_index_, 44, 10);
        const VaultGame& g = extras_.vault[size_t(vault_index_)];
        const size_t max_chars = size_t((view_w_ - 24) / Font::kCell);
        float y = 192;
        std::string info = !message_.empty() ? message_
                         : !g.problem.empty() ? "Can't play: " + g.problem
                         : g.file_name;
        for (auto& line : Font::wrap(info, max_chars)) {
            if (y > 206) break;
            font_.draw_centered(renderer_, cx, y, line, !message_.empty() || !g.problem.empty() ? kRed : kDim);
            y += 10;
        }
    }
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: PLAY", kGrey);
    const bool has_manual = !extras_.vault.empty() && extras_.vault[size_t(vault_index_)].manual >= 0;
    if (has_manual) font_.draw_centered(renderer_, cx, fy, "M/Y: MANUAL", kGold);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK")), fy, "BACK", kGrey);
}

void App::draw_manuals() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 6, "MANUALS", 24, LogoStyle::Gold);
    if (extras_.manuals.empty()) {
        font_.draw_centered(renderer_, cx, 90, "No manuals found.", kGrey);
        font_.draw_centered(renderer_, cx, 104, "Put the PDFs in EXTRAS\\Manuals.", kDim);
    } else {
        std::vector<std::string> rows, tags;
        std::vector<bool> dim;
        for (const auto& m : extras_.manuals) {
            rows.push_back(m.title);
            char size[16];
            SDL_snprintf(size, sizeof(size), "%.1fMB", double(m.size) / (1024.0 * 1024.0));
            tags.push_back(size);
            dim.push_back(false);
        }
        draw_list(rows, tags, dim, manual_index_, 44, 10);
        if (!message_.empty()) font_.draw_centered(renderer_, cx, 192, message_, kRed);
    }
    // Credit, as asked: the scans come from Vimm's Lair.
    font_.draw_centered(renderer_, cx, 204, "Manual scans: Vimm's Lair (vimm.net)", kGold);
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: READ", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK")), fy, "BACK", kGrey);
}

void App::draw_manual_overlay() {
    // Title bar and controls bar around the page (drawn at full resolution underneath).
    fill_rect(renderer_, 0, 0, float(view_w_), 18, Color{12, 12, 30, 235});
    std::string title = manual_viewer_.path().stem().string();
    if (title.size() > 30) title = title.substr(0, 29) + ".";
    font_.draw(renderer_, 8, 5, title, kWhite);
    char page[32];
    SDL_snprintf(page, sizeof(page), "%d / %d", manual_viewer_.page() + 1, manual_viewer_.page_count());
    font_.draw(renderer_, float(view_w_ - 8 - Font::width(page)), 5, page, kGold);
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 235});
    font_.draw(renderer_, 8, fy, manual_viewer_.zoomed() ? "<> PAGE  ^v SCROLL" : "<> PAGE  A: ZOOM", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("vimm.net")), fy, "vimm.net", kDim);
}

// ---- Settings ---------------------------------------------------------------

namespace {
struct SettingRow {
    const char* label;
    bool Settings::*field;
    const char* about;
};
constexpr SettingRow kSettingRows[] = {
    {"FULLSCREEN", &Settings::fullscreen, "Fills the screen. F11 and Alt+Enter change it at any time."},
    {"SMOOTH PICTURE", &Settings::smooth,
     "In-between frames at your display's refresh rate, and no sprite flicker."},
    {"RUN-AHEAD", &Settings::run_ahead,
     "Shows the game one frame ahead, so the smooth picture adds no delay. Only with Smooth Picture."},
    {"WIDESCREEN", &Settings::widescreen,
     "Shows more of the level on 16:9 and 16:10 screens (all five games). Only with Smooth Picture."},
    {"SEPARATE SOUND", &Settings::separate_sound,
     "Music and sound effects play side by side: an effect never cuts out the music."},
    {"NO SLOWDOWN", &Settings::no_slowdown, "Crowded screens keep full speed instead of slowing down."},
    {"INFINITE LIVES", &Settings::infinite_lives, "No game overs. 1-Ups become coins and the like."},
    {"SPIN JUMP", &Settings::spin_jump,
     "C or L, or the right face button: a jump that bounces off spiky enemies and breaks bricks below when big. In SMB2 it knocks away what it lands on. SMB1, Lost Levels, SMB2 and SMB3 (SMW has its own)."},
    {"WALL JUMP", &Settings::wall_jump, "Hold toward a wall while falling to slide down it, and jump off. SMB1, Lost Levels, SMB2, SMB3 and SMW."},
    {"GROUND POUND", &Settings::ground_pound, "Down in the air. Breaks bricks below when big, and hits blocks; digs sand in SMB2. SMB1, Lost Levels, SMB2, SMB3 and SMW (on Yoshi too)."},
    {"STEP-DOWN DAMAGE", &Settings::step_down, "A hit with the fire flower (or SMW's cape) leaves you big. SMB1, Lost Levels and SMW so far."},
    {"CHECKPOINT FLAGS", &Settings::checkpoints,
     "A flag shows each level's checkpoint (drawn with Smooth Picture on). SMB2 and SMB3 get new ones in their longest stretches. SMB1, Lost Levels, SMB2 and SMB3."},
    {"CARRY SHELLS", &Settings::carry_shells, "Hold Run to pick up a still shell, let go to kick it. SMB1 and Lost Levels so far."},
    {"HIGH BOUNCE", &Settings::high_bounce, "Hold jump as you land on an enemy to bounce as high as a jump. SMB1 (and spin jumps in the Lost Levels) so far."},
    {"FLUTTER JUMP", &Settings::flutter, "On Yoshi, keep holding jump as you start to fall: he kicks his legs, sinks a moment, then lifts a little higher. Once a jump. SMW."},
};
constexpr int kSettingCount = int(std::size(kSettingRows)), kSettingRowsShown = 7;
}  // namespace

void App::settings_action(MenuAction a) {
    if (a == MenuAction::Up || a == MenuAction::Down) {
        settings_index_ = (settings_index_ + (a == MenuAction::Up ? -1 : 1) + kSettingCount) % kSettingCount;
        audio_.ui_move();
    } else if (a == MenuAction::Confirm || a == MenuAction::Left || a == MenuAction::Right) {
        audio_.ui_confirm();
        const auto field = kSettingRows[settings_index_].field;
        if (field == &Settings::fullscreen) {
            toggle_fullscreen();
            return;
        }
        settings_.*field = !(settings_.*field);
        settings_.save();
        if (settings_back_ == Screen::Playing) apply_settings();  // the paused game takes it now
    } else if (a == MenuAction::Back || a == MenuAction::Pause) {
        audio_.ui_back();
        screen_ = settings_back_;
    }
}

void App::draw_settings() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 6, "SETTINGS", 24, LogoStyle::Gold);
    const bool in_game = settings_back_ == Screen::Playing;
    const bool whole_app = kSettingRows[settings_index_].field == &Settings::fullscreen;
    const char* note = whole_app ? "FOR THE WHOLE APP."
                       : in_game && !classic_.recompiled()
                           ? "THIS GAME PLAYS AS THE ORIGINAL. THESE ARE FOR THE RC GAMES."
                           : "STORY MODE ENHANCEMENTS. FOR NOW, THE RC GAMES IN CLASSIC MODE USE THEM.";
    const size_t max_chars = size_t((view_w_ - 24) / Font::kCell);
    float y = 40;
    for (auto& line : Font::wrap(note, max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kDim);
        y += 10;
    }
    std::vector<std::string> rows, tags;
    std::vector<bool> dim;
    for (const SettingRow& r : kSettingRows) {
        rows.push_back(r.label);
        const bool on = r.field == &Settings::fullscreen ? is_fullscreen() : settings_.*r.field;
        tags.push_back(on ? "ON" : "OFF");
        dim.push_back((r.field == &Settings::run_ahead || r.field == &Settings::widescreen) && !settings_.smooth);
    }
    draw_list(rows, tags, dim, settings_index_, 72, kSettingRowsShown);
    y = 72 + 14.0f * kSettingRowsShown + 16;
    for (auto& line : Font::wrap(kSettingRows[settings_index_].about, max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kGrey);
        y += 11;
    }
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: CHANGE", kGrey);
    const char* back = in_game ? "BACK: GAME" : "BACK: MENU";
    font_.draw(renderer_, float(view_w_ - 8 - Font::width(back)), fy, back, kGrey);
}

void App::draw_pause() {
    const float cx = view_w_ * 0.5f, cy = view::kHeight * 0.5f;
    const float w = 196, h = 138;
    fill_rect(renderer_, 0, 0, float(view_w_), float(view::kHeight), Color{0, 0, 0, 120});
    fill_rect(renderer_, cx - w / 2, cy - h / 2, w, h, Color{12, 12, 34, 235});
    fill_rect(renderer_, cx - w / 2, cy - h / 2, w, 2, kGold);
    logo_.draw_centered(cx, cy - h / 2 + 6, "PAUSED", 20, LogoStyle::Gold);
    static constexpr const char* kItems[kPauseItems] = {"RESUME", "SAVE STATE", "LOAD STATE", "RESET", "SETTINGS",
                                                        "QUIT TO MENU"};
    static constexpr const char* kKeys[kPauseItems] = {"", "F5", "F8", "", "", ""};
    const bool states = classic_.supports_states();
    for (int i = 0; i < kPauseItems; ++i) {
        const float y = cy - 24 + i * 14;
        const bool sel = i == pause_index_;
        const bool dim = (i == 1 || i == 2) && (!states || (i == 2 && !classic_.has_state()));
        const float x = cx - 70;
        font_.draw(renderer_, x, y, kItems[i], dim ? kDim : (sel ? kWhite : kGrey));
        if (kKeys[i][0] && states) font_.draw(renderer_, cx + 70 - Font::width(kKeys[i]), y, kKeys[i], kDim);
        if (sel) font_.draw(renderer_, x - 14, y, ">", kGold);
    }
}

void App::draw_splash() {
    const float cx = view_w_ * 0.5f;
    const float vw = float(view_w_), vh = float(view::kHeight);

    if (splash_card_ == 0) {
        fill_rect(renderer_, 0, 0, vw, vh, Color{0, 0, 0});
        logo_.draw_centered(cx, 86, "FLINTDISK", 34, LogoStyle::White);
        font_.draw_centered(renderer_, cx, 134, "presents...", kGrey);
    } else {
        fill_rect(renderer_, 0, 0, vw, vh, Color{255, 255, 255});

        // Text framed by the racetrack oval, proportioned like the classic logo:
        // padding and stroke scale with the letters' actual height.
        constexpr const char* kText = "Nintendo EPD";
        constexpr int kPx = 32;
        constexpr Color kRedInk{230, 0, 18};
        const LogoFont::Extent ext = splash_.measure(kText, kPx, LogoStyle::PlainRed);
        const int ink_w = ext.ink.w, ink_h = ext.ink.h;
        const int thick = std::max(2, int(std::lround(ink_h * 0.16f)));
        const int pad_x = int(std::lround(ink_h * 0.55f));
        const int pad_y = int(std::lround(ink_h * 0.40f));
        const int ring_w = ink_w + 2 * (pad_x + thick);
        const int ring_h = ink_h + 2 * (pad_y + thick);
        const float ring_x = std::floor(cx - ring_w * 0.5f);
        const float ring_y = std::floor(102.0f - ring_h * 0.5f);

        draw_stadium_ring(renderer_, ring_x, ring_y, ring_w, ring_h, thick, kRedInk);
        const float tx = ring_x + std::floor((ring_w - ink_w) * 0.5f) - float(ext.ink.x);
        const float ty = ring_y + std::floor((ring_h - ink_h) * 0.5f) - float(ext.ink.y);
        splash_.draw(tx, ty, kText, kPx, LogoStyle::PlainRed);

        font_.draw_centered(renderer_, cx, ring_y + ring_h + 12, "Production Group No. 10",
                            Color{112, 112, 112});
    }

    // Fade from and to black.
    float visible = 1.0f;
    if (!splash_frozen_) {
        const uint64_t t = SDL_GetTicks() - splash_start_ms_;
        if (t < kSplashFadeMs)
            visible = float(t) / kSplashFadeMs;
        else if (t > kSplashFadeMs + kSplashHoldMs)
            visible = 1.0f - float(t - kSplashFadeMs - kSplashHoldMs) / kSplashFadeMs;
        visible = std::clamp(visible, 0.0f, 1.0f);
    }
    if (visible < 1.0f)
        fill_rect(renderer_, 0, 0, vw, vh, Color{0, 0, 0, uint8_t((1.0f - visible) * 255.0f)});
}

void App::draw_background(const SDL_FRect& area) {
    // Slowly drifting checkerboard of 16px tiles in two night-sky blues.
    // Drawn at the window's full resolution (not the 240-line UI canvas), so it moves
    // one real screen pixel at a time and glides smoothly instead of stepping.
    const float tile = 16.0f;
    const float scale = area.w / float(view_w_);  // window pixels per UI pixel
    // Time-based so the speed is the same at any refresh rate.
    const float off = std::fmod(float(SDL_GetTicks()) / float(kBackgroundMsPerPixel), tile * 2.0f);

    SDL_Rect clip{int(area.x), int(area.y), int(area.w), int(area.h)};
    SDL_SetRenderClipRect(renderer_, &clip);
    fill_rect(renderer_, area.x, area.y, area.w, area.h, Color{24, 26, 58});
    SDL_SetRenderDrawColor(renderer_, 32, 36, 76, 255);
    for (int y = -2; y * tile < view::kHeight + tile; ++y) {
        for (int x = -2; x * tile < view_w_ + tile; ++x) {
            if ((x + y) & 1) continue;
            // Round both edges to whole window pixels: no seams, no shimmering widths.
            const float l = std::round(area.x + (x * tile + off) * scale);
            const float t = std::round(area.y + (y * tile + off) * scale);
            const float r = std::round(area.x + ((x + 1) * tile + off) * scale);
            const float b = std::round(area.y + ((y + 1) * tile + off) * scale);
            SDL_FRect rc{l, t, r - l, b - t};
            SDL_RenderFillRect(renderer_, &rc);
        }
    }
    SDL_SetRenderClipRect(renderer_, nullptr);
}

void App::draw_footer_status() {
    const float y = view::kHeight - 14;
    fill_rect(renderer_, 0, y - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    char buf[64];
    const bool all = roms_.all_required();
    SDL_snprintf(buf, sizeof(buf), "ROMS %d/%d", roms_.required_found(), roms_.required_total());
    font_.draw(renderer_, 8, y, buf, all ? kGreen : kRed);
    if (!all) font_.draw(renderer_, 8 + Font::width(buf) + 8, y, "SEE ROM CHECK", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width(kBuildLabel)), y, kBuildLabel, kDim);
}

void App::draw_main_menu() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 4, "SUPER MARIO", 30, LogoStyle::Multicolor);
    logo_.draw_centered(cx, 34, "BEGINNINGS", 30, LogoStyle::Gold);
    font_.draw_centered(renderer_, cx, 70, "THE 2D COLLECTION", kGrey);

    const float panel_w = 200, top = 84, step = 12;  // 8 items
    fill_rect(renderer_, cx - panel_w / 2, top - 6, panel_w, step * kMainCount + 8, Color{8, 8, 24, 170});
    for (int i = 0; i < kMainCount; ++i) {
        const bool sel = (i == menu_index_);
        const float y = top + i * step;
        const float x = cx - panel_w / 2 + 28;
        font_.draw(renderer_, x, y, kMainItems[i].label, sel ? kWhite : kGrey);
        if (sel && cursor_visible()) font_.draw(renderer_, x - 14, y, ">", kGold);
    }

    const size_t max_chars = size_t((view_w_ - 24) / Font::kCell);
    auto lines = Font::wrap(kMainItems[menu_index_].description, max_chars);
    float y = 186;
    for (size_t i = 0; i < lines.size() && i < 3; ++i, y += 11)
        font_.draw_centered(renderer_, cx, y, lines[i], kGrey);

    draw_footer_status();
}

void App::draw_rom_check() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 6, "ROM CHECK", 24, LogoStyle::Gold);

    const float left = 16, right = float(view_w_ - 16), top = 40, step = 15;
    fill_rect(renderer_, left - 6, top - 5, right - left + 12, step * kGameCount + 6, Color{8, 8, 24, 170});
    for (int i = 0; i < kGameCount; ++i) {
        const GameId id = GameId(i);
        const KnownRom* k = find_known_by_id(id);
        const bool sel = (i == rom_index_);
        const bool have = roms_.has(id);
        const float y = top + i * step;
        if (sel) fill_rect(renderer_, left - 6, y - 4, right - left + 12, step, Color{60, 64, 120, 200});
        font_.draw(renderer_, left + 4, y, short_name(id), sel ? kWhite : kGrey);
        const char* status = have ? "OK" : (k && k->required ? "MISSING" : "NOT FOUND");
        const Color sc = have ? kGreen : (k && k->required ? kRed : kDim);
        font_.draw(renderer_, right - 4 - Font::width(status), y, status, sc);
    }

    // Details for the selected entry.
    const size_t max_chars = size_t((view_w_ - 32) / Font::kCell);
    const GameId id = GameId(rom_index_);
    const KnownRom* k = find_known_by_id(id);
    float y = top + step * kGameCount + 10;
    if (const LoadedRom* r = roms_.get(id)) {
        font_.draw(renderer_, left, y, "Using:", kDim);
        y += 11;
        for (auto& line : Font::wrap(short_source(r->source), max_chars)) {
            font_.draw(renderer_, left, y, line, kWhite);
            y += 10;
        }
    } else if (k) {
        font_.draw(renderer_, left, y, "Expected:", kDim);
        y += 11;
        for (auto& line : Font::wrap(k->dump_name, max_chars)) {
            font_.draw(renderer_, left, y, line, kWhite);
            y += 10;
        }
        y += 2;
        const char* hint = k->required ? "Put it in the ROMs folder, then rescan."
                                       : "Optional: Classic Mode uses a built-in BIOS without it.";
        for (auto& line : Font::wrap(hint, max_chars)) {
            font_.draw(renderer_, left, y, line, kGrey);
            y += 10;
        }
    }

    // Files that were looked at but not used (bootleg, duplicates, wrong dumps...).
    std::vector<const FileReport*> skipped;
    for (const auto& f : roms_.files)
        if (f.verdict != FileVerdict::Accepted) skipped.push_back(&f);
    if (!skipped.empty()) {
        std::string line = "Skipped (" + verdict_name(skipped[0]->verdict) + "): " +
                           fs::path(skipped[0]->source.substr(0, skipped[0]->source.find(" > ")))
                               .filename()
                               .string();
        if (line.size() > max_chars) line = line.substr(0, max_chars - 3) + "...";
        font_.draw(renderer_, left, view::kHeight - 36, line, kDim);
        if (skipped.size() > 1) {
            char buf[48];
            SDL_snprintf(buf, sizeof(buf), "+%d more (smbg-tool check-roms lists all)",
                         int(skipped.size() - 1));
            font_.draw(renderer_, left, view::kHeight - 26, buf, kDim);
        }
    }

    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: RESCAN", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK: MENU")), fy, "BACK: MENU", kGrey);
}

void App::draw_mode_info() {
    const ModeInfo& m = mode_info(mode_);
    const float cx = view_w_ * 0.5f;
    const size_t max_chars = size_t((view_w_ - 40) / Font::kCell);

    logo_.draw_centered(cx, 8, m.title, 24, LogoStyle::Gold);
    float y = 44;
    for (auto& line : Font::wrap(m.summary, max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kWhite);
        y += 11;
    }
    y += 8;
    font_.draw_centered(renderer_, cx, y, "NOT BUILT YET", kRed);
    y += 12;
    for (auto& line : Font::wrap(m.arrives, max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kGrey);
        y += 11;
    }

    y += 10;
    font_.draw_centered(renderer_, cx, y, m.needs_all ? "USES THESE GAMES:" : "PLAYS ANY GAME YOU HAVE:", kDim);
    y += 14;
    const float col = cx - 110;
    for (int i = 0; i < int(GameId::FdsBios); ++i) {
        const bool have = roms_.has(GameId(i));
        font_.draw(renderer_, col, y, have ? "OK" : "--", have ? kGreen : kRed);
        // In Story Mode The Lost Levels is the bonus adventure, not part of the main story.
        const bool bonus = mode_ == Mode::Story && GameId(i) == GameId::LostLevels;
        font_.draw(renderer_, col + 28, y, bonus ? "The Lost Levels (bonus)" : short_name(GameId(i)),
                   have ? (bonus ? kGrey : kWhite) : kGrey);
        y += 11;
    }

    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK: MENU")), fy, "BACK: MENU", kGrey);
}

// ---- Jukebox (Extras > Jukebox) ------------------------------------------------
namespace {
// The games with a Jukebox list (the Lost Levels shares Super Mario Bros.'s).
std::vector<const jukebox::Catalog*> jukebox_games() {
    std::vector<const jukebox::Catalog*> v;
    for (const auto& c : jukebox::catalogs())
        if (c.driver != "none") v.push_back(&c);
    return v;
}
}  // namespace

void App::jukebox_stop() {
    jb_playback_.stop();
    jb_playing_ = -1;
    if (jb_stream_) SDL_ClearAudioStream(jb_stream_);
}

void App::jukebox_play(int index) {
    const auto games = jukebox_games();
    if (jb_game_ < 0 || jb_game_ >= int(games.size())) return;
    const jukebox::Catalog& c = *games[size_t(jb_game_)];
    if (index < 0 || index >= int(c.tracks.size()) || !unlocks_.has(c.key, index)) return;
    std::string err;
    if (!jb_player_ || jb_player_key_ != c.key) {
        jb_player_ = jukebox::make_player(c, roms_, &err);
        jb_player_key_ = jb_player_ ? c.key : std::string();
        if (!jb_player_) {
            message_ = "Can't play: " + err;
            return;
        }
    }
    if (!jb_player_->start(c.tracks[size_t(index)], &err)) {
        message_ = "Can't play: " + err;
        return;
    }
    if (!jb_stream_) {
        SDL_AudioSpec spec{SDL_AUDIO_F32, jb_player_->audio_channels(), jb_player_->audio_rate()};
        jb_stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (jb_stream_) SDL_ResumeAudioStreamDevice(jb_stream_);
    }
    if (jb_stream_) SDL_ClearAudioStream(jb_stream_);
    jb_playback_.start(jb_player_.get(), c.tracks[size_t(index)], jb_forever_);
    jb_playing_ = index;
    jb_acc_ = 0;
    message_.clear();
}

// Next/previous *unlocked* track (dir = +1 / -1), from the selection.
void App::jukebox_step(int dir) {
    const auto games = jukebox_games();
    if (jb_game_ < 0 || jb_game_ >= int(games.size())) return;
    const jukebox::Catalog& c = *games[size_t(jb_game_)];
    const int n = int(c.tracks.size());
    for (int k = 1; k <= n; ++k) {
        const int i = ((jb_track_ + dir * k) % n + n) % n;
        if (unlocks_.has(c.key, i)) {
            jb_track_ = i;
            jukebox_play(i);
            return;
        }
    }
}

void App::jukebox_tick(double dt) {
    if (jb_playing_ < 0 || !jb_player_) return;
    // Real-time pacing with a small audio cushion (the Jukebox has no picture to lock to).
    jb_acc_ = std::min(jb_acc_ + dt, 0.25);
    const double frame = 1.0 / jb_player_->frame_hz();
    const int ch = jb_player_->audio_channels();
    const double cushion = 4 * jb_player_->audio_rate() * ch * sizeof(float) * frame;
    while (jb_acc_ >= frame || (jb_stream_ && SDL_GetAudioStreamQueued(jb_stream_) < cushion)) {
        if (jb_acc_ >= frame) jb_acc_ -= frame;
        if (!jb_playback_.run_frame()) {
            jb_playing_ = -1;  // finished
            break;
        }
        auto& a = jb_playback_.audio();
        if (jb_stream_ && !a.empty()) {
            for (float& v : a) v = std::clamp(v, -1.0f, 1.0f);
            SDL_PutAudioStreamData(jb_stream_, a.data(), int(a.size() * sizeof(float)));
        }
        a.clear();
        if (!jb_stream_) break;
    }
}

void App::jukebox_action(MenuAction a) {
    const auto games = jukebox_games();
    if (screen_ == Screen::Jukebox) {
        const int n = int(games.size());
        if ((a == MenuAction::Up || a == MenuAction::Down) && n > 0) {
            jb_game_ = (jb_game_ + (a == MenuAction::Up ? -1 : 1) + n) % n;
            audio_.ui_move();
        } else if (a == MenuAction::Confirm && n > 0) {
            audio_.ui_confirm();
            jb_track_ = 0;
            message_.clear();
            screen_ = Screen::JukeboxTracks;
        } else if (a == MenuAction::Back) {
            audio_.ui_back();
            screen_ = Screen::Extras;
        }
        return;
    }
    // Track list
    const jukebox::Catalog& c = *games[size_t(jb_game_)];
    const int n = int(c.tracks.size());
    if ((a == MenuAction::Up || a == MenuAction::Down) && n > 0) {
        jb_track_ = (jb_track_ + (a == MenuAction::Up ? -1 : 1) + n) % n;
        if (jb_playing_ < 0) audio_.ui_move();
    } else if (a == MenuAction::Confirm) {
        if (unlocks_.has(c.key, jb_track_)) jukebox_play(jb_track_);
        else if (jb_playing_ < 0) audio_.ui_back();
    } else if (a == MenuAction::Right) {
        jukebox_step(+1);
    } else if (a == MenuAction::Left) {
        jukebox_step(-1);
    } else if (a == MenuAction::Alt) {
        jb_forever_ = !jb_forever_;
        if (jb_playing_ >= 0) jb_playback_.set_forever(jb_forever_);
    } else if (a == MenuAction::Back) {
        if (jb_playing_ >= 0) {
            jukebox_stop();
        } else {
            audio_.ui_back();
            jb_player_.reset();  // frees the emulator
            jb_player_key_.clear();
            screen_ = Screen::Jukebox;
        }
    }
}

void App::draw_jukebox() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 6, "JUKEBOX", 24, LogoStyle::Gold);
    const auto games = jukebox_games();
    std::vector<std::string> rows, tags;
    std::vector<bool> dim;
    for (const auto* c : games) {
        rows.push_back(c->title);
        char t[32];
        SDL_snprintf(t, sizeof t, "%d/%zu", unlocks_.count(c->key), c->tracks.size());
        tags.push_back(t);
        dim.push_back(false);
    }
    if (jb_game_ >= int(games.size())) jb_game_ = 0;
    draw_list(rows, tags, dim, jb_game_, 44, 10);
    const size_t max_chars = size_t((view_w_ - 24) / Font::kCell);
    float y = 186;
    for (auto& line : Font::wrap("Every song, unlocked by hearing it in the game. The Lost Levels shares Super Mario Bros.'s songs.",
                                 max_chars)) {
        font_.draw_centered(renderer_, cx, y, line, kDim);
        y += 10;
    }
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: OPEN", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK")), fy, "BACK", kGrey);
}

void App::draw_jukebox_tracks() {
    const float cx = view_w_ * 0.5f;
    const auto games = jukebox_games();
    const jukebox::Catalog& c = *games[size_t(jb_game_)];
    font_.draw_centered(renderer_, cx, 8, c.title, kGold);
    char prog[48];
    SDL_snprintf(prog, sizeof prog, "%d of %zu heard", unlocks_.count(c.key), c.tracks.size());
    font_.draw_centered(renderer_, cx, 20, prog, kDim);

    std::vector<std::string> rows, tags;
    std::vector<bool> dim;
    for (const auto& t : c.tracks) {
        const bool have = unlocks_.has(c.key, t.index);
        char num[8];
        SDL_snprintf(num, sizeof num, "%02d ", t.index + 1);
        rows.push_back(std::string(num) + (have ? t.name : "???"));
        tags.push_back(t.index == jb_playing_ ? ">>" : have ? (t.jingle ? "JINGLE" : "SONG") : "");
        dim.push_back(!have);
    }
    draw_list(rows, tags, dim, jb_track_, 40, 10);

    // Now playing / the selected track's details.
    const float by = 194;
    fill_rect(renderer_, 10, by - 4, float(view_w_ - 20), 26, Color{8, 8, 24, 200});
    if (!message_.empty()) {
        font_.draw_centered(renderer_, cx, by + 4, message_, kRed);
    } else if (jb_playing_ >= 0) {
        const auto& t = c.tracks[size_t(jb_playing_)];
        font_.draw_centered(renderer_, cx, by, "NOW PLAYING: " + t.name, kWhite);
        char sub[64];
        const int secs = int(jb_playback_.frames() / 60.0);
        if (t.jingle) SDL_snprintf(sub, sizeof sub, "%d:%02d", secs / 60, secs % 60);
        else
            SDL_snprintf(sub, sizeof sub, "%d:%02d  -  %s%s", secs / 60, secs % 60,
                         jb_forever_ ? "loop forever" : (jb_playback_.loops() > 1 ? "second time through" : "first time through"),
                         jb_playback_.fading() ? ", fading out" : "");
        font_.draw_centered(renderer_, cx, by + 11, sub, kGrey);
    } else {
        const auto& t = c.tracks[size_t(jb_track_)];
        const bool have = unlocks_.has(c.key, t.index);
        font_.draw_centered(renderer_, cx, by, have ? t.where : "Not heard yet", have ? kGrey : kDim);
        font_.draw_centered(renderer_, cx, by + 11, jb_forever_ ? "Songs loop forever (M/Y)" : "Songs play twice, then fade (M/Y)",
                            kDim);
    }
    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, 8, fy, "CONFIRM: PLAY", kGrey);
    font_.draw_centered(renderer_, cx, fy, "LEFT/RIGHT: SKIP", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width(jb_playing_ >= 0 ? "BACK: STOP" : "BACK")), fy,
               jb_playing_ >= 0 ? "BACK: STOP" : "BACK", kGrey);
}

// Songs heard in Classic Mode: unlock them, with a short note over the game.
void App::collect_heard() {
    const jukebox::Catalog* target = classic_.jukebox_target();
    for (int h : classic_.take_heard()) {
        if (!target || h < 0 || h >= int(target->tracks.size())) continue;
        if (unlocks_.add(target->key, h)) show_toast("JUKEBOX: " + target->tracks[size_t(h)].name);
    }
}


}  // namespace smbg
