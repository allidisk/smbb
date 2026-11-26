#include "app/app.hpp"

#include <algorithm>
#include <cmath>

#include "app/view.hpp"

namespace fs = std::filesystem;

extern "C" {
extern const unsigned char smo_font_super_mario_256[];
extern const unsigned char smo_font_pretendo[];
}

namespace smo {
namespace {

// Palette for the shell UI (our own colors; no game assets).
constexpr Color kWhite{248, 248, 248};
constexpr Color kGrey{150, 156, 178};
constexpr Color kDim{96, 102, 128};
constexpr Color kGold{248, 200, 56};
constexpr Color kGreen{96, 220, 120};
constexpr Color kRed{240, 88, 72};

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
    {"STORY MODE", "Play all five games in order, joined by cutscenes, with widescreen and smooth high frame rates."},
    {"CLASSIC MODE", "The original games, emulated exactly. Glitches and all."},
    {"REMIX MODE", "Crossover power-ups, missions and remixed levels."},
    {"FREEPLAY", "Play any level you have reached, from any game."},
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
        {"STORY MODE", "All five games in order, with dialogue-free cutscenes between them.",
         "Arrives in M8 (enhancements in M6-M7).", true},
        {"CLASSIC MODE", "Each game emulated exactly as the original hardware plays it.",
         "NES games in M1, Super Mario World in M2.", false},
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
    const uint64_t start_ms = SDL_GetTicks();

    while (running_) {
        SDL_Event e;
        actions.clear();
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) running_ = false;
            if (e.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) update_view_size();
            if (e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat &&
                (e.key.key == SDLK_F11 || (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)))) {
                toggle_fullscreen();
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
        for (MenuAction a : actions) on_action(a);
        if (screen_ == Screen::Splash) update_splash();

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
    SDL_SetAppMetadata("Super Mario Origins", "0.0.1", "local.supermarioorigins");

    window_ = SDL_CreateWindow("Super Mario Origins", opts.window_w, opts.window_h,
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
    SDL_SetRenderDrawBlendMode(renderer_, SDL_BLENDMODE_BLEND);

    target_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET,
                                view::kMaxWidth, view::kHeight);
    if (!target_) {
        SDL_Log("Render target failed: %s", SDL_GetError());
        return false;
    }
    SDL_SetTextureScaleMode(target_, SDL_SCALEMODE_PIXELART);

    if (!font_.init(renderer_)) return false;
    if (!logo_.init(renderer_, smo_font_super_mario_256)) return false;
    if (!splash_.init(renderer_, smo_font_pretendo)) return false;
    audio_.init();  // optional
    update_view_size();

    if (opts.rom_dirs.empty()) {
        const char* base = SDL_GetBasePath();
        fs::path exe_dir = base ? fs::path(base) : fs::current_path();
        rom_dirs_ = default_search_dirs(exe_dir, fs::current_path());
    } else {
        rom_dirs_ = opts.rom_dirs;
    }
    rescan_roms();

    splash_start_ms_ = SDL_GetTicks();
    if (opts.start_screen == "splash") screen_ = Screen::Splash;
    else if (opts.start_screen == "splash1" || opts.start_screen == "splash2") {
        screen_ = Screen::Splash;
        splash_card_ = opts.start_screen == "splash1" ? 0 : 1;
        splash_frozen_ = true;
    }
    else if (opts.start_screen == "romcheck") screen_ = Screen::RomCheck;
    else if (opts.start_screen == "story") { screen_ = Screen::ModeInfo; mode_ = Mode::Story; }
    else if (opts.start_screen == "classic") { screen_ = Screen::ModeInfo; mode_ = Mode::Classic; }
    else if (opts.start_screen == "remix") { screen_ = Screen::ModeInfo; mode_ = Mode::Remix; }
    else if (opts.start_screen == "freeplay") { screen_ = Screen::ModeInfo; mode_ = Mode::Freeplay; }
    return true;
}

void App::shutdown() {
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

void App::toggle_fullscreen() {
    const bool fs_now = (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
    SDL_SetWindowFullscreen(window_, !fs_now);
}

void App::update_view_size() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(window_, &w, &h);
    view_w_ = view::width_for_window(w, h);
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
                if (menu_index_ <= 3) {
                    mode_ = Mode(menu_index_);
                    screen_ = Screen::ModeInfo;
                } else if (menu_index_ == 4) {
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
    // Draw the UI at internal resolution...
    SDL_SetRenderTarget(renderer_, target_);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    if (screen_ != Screen::Splash) draw_background();
    switch (screen_) {
        case Screen::Splash: draw_splash(); break;
        case Screen::MainMenu: draw_main_menu(); break;
        case Screen::RomCheck: draw_rom_check(); break;
        case Screen::ModeInfo: draw_mode_info(); break;
    }

    // ...then scale it to the window with black bars where the aspect ratio doesn't match.
    SDL_SetRenderTarget(renderer_, nullptr);
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    int ww = 0, wh = 0;
    SDL_GetCurrentRenderOutputSize(renderer_, &ww, &wh);
    SDL_FRect src{0, 0, float(view_w_), float(view::kHeight)};
    SDL_FRect dst = view::fit_rect(ww, wh, view_w_, view::kHeight);
    SDL_RenderTexture(renderer_, target_, &src, &dst);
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

void App::draw_background() {
    // Slowly drifting checkerboard of 16px tiles in two night-sky blues.
    const int tile = 16;
    const int off = int(frame_ / 2) % (tile * 2);
    fill_rect(renderer_, 0, 0, float(view_w_), float(view::kHeight), Color{24, 26, 58});
    for (int y = -tile * 2; y < view::kHeight + tile; y += tile) {
        for (int x = -tile * 2; x < view_w_ + tile; x += tile) {
            const int tx = (x + tile * 64) / tile, ty = (y + tile * 64) / tile;
            if ((tx + ty) & 1) continue;
            fill_rect(renderer_, float(x + off), float(y + off), tile, tile, Color{32, 36, 76});
        }
    }
}

void App::draw_footer_status() {
    const float y = view::kHeight - 14;
    fill_rect(renderer_, 0, y - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    char buf[64];
    const bool all = roms_.all_required();
    SDL_snprintf(buf, sizeof(buf), "ROMS %d/%d", roms_.required_found(), roms_.required_total());
    font_.draw(renderer_, 8, y, buf, all ? kGreen : kRed);
    if (!all) font_.draw(renderer_, 8 + Font::width(buf) + 8, y, "SEE ROM CHECK", kGrey);
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("M0")), y, "M0", kDim);
}

void App::draw_main_menu() {
    const float cx = view_w_ * 0.5f;
    logo_.draw_centered(cx, 4, "SUPER MARIO", 30, LogoStyle::Multicolor);
    logo_.draw_centered(cx, 34, "ORIGINS", 30, LogoStyle::Gold);
    font_.draw_centered(renderer_, cx, 70, "THE 2D COLLECTION", kGrey);

    const float panel_w = 200, top = 90, step = 14;
    fill_rect(renderer_, cx - panel_w / 2, top - 6, panel_w, step * kMainCount + 8, Color{8, 8, 24, 170});
    for (int i = 0; i < kMainCount; ++i) {
        const bool sel = (i == menu_index_);
        const float y = top + i * step;
        const float x = cx - panel_w / 2 + 28;
        font_.draw(renderer_, x, y, kMainItems[i].label, sel ? kWhite : kGrey);
        if (sel && (frame_ / 20) % 3 != 2) font_.draw(renderer_, x - 14, y, ">", kGold);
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
            SDL_snprintf(buf, sizeof(buf), "+%d more (smo-tool check-roms lists all)",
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
    font_.draw_centered(renderer_, cx, y, m.needs_all ? "NEEDS ALL FIVE GAMES:" : "PLAYS ANY GAME YOU HAVE:", kDim);
    y += 14;
    const float col = cx - 110;
    for (int i = 0; i < int(GameId::FdsBios); ++i) {
        const bool have = roms_.has(GameId(i));
        font_.draw(renderer_, col, y, have ? "OK" : "--", have ? kGreen : kRed);
        font_.draw(renderer_, col + 28, y, short_name(GameId(i)), have ? kWhite : kGrey);
        y += 11;
    }

    const float fy = view::kHeight - 14;
    fill_rect(renderer_, 0, fy - 4, float(view_w_), 18, Color{12, 12, 30, 220});
    font_.draw(renderer_, float(view_w_ - 8 - Font::width("BACK: MENU")), fy, "BACK: MENU", kGrey);
}

}  // namespace smo
