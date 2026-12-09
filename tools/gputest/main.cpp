// smbg-gputest: checks the enhanced Super NES renderer's GPU compositor against the reference
// compositor (snes/compositor, itself proven identical to bsnes's PPU).
//
//   smbg-gputest [--movie m] [--frames N] [--png prefix]
//
// Plays Super Mario World (recompiled) with frame capture on, draws every frame with the
// enhanced renderer at alpha 1 (exactly the latest frame, no in-between) in a hidden Direct3D
// 11 window, reads the picture back and compares it with the reference, pixel for pixel.
// Frames where the hardware drops sprites over its per-line limit differ on purpose (the
// enhanced renderer draws them all) and are counted separately.
#include <SDL3/SDL.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <process.h>
#include <algorithm>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "app/enhanced_nes.hpp"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "app/enhanced_snes.hpp"
#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
#include "runtime/snes/runner.hpp"
#include "snes/compositor.hpp"

namespace fs = std::filesystem;

namespace {

// Lines where the PPU's own sprite limits (32 sprites, 34 tiles) dropped something.
bool sprite_limit_hit(const smbg::snes::FrameCapture& c) {
    for (int v = 1; v <= 224; ++v) {
        const auto& P = c.lines[size_t(v - 1)];
        if (P.force_blank || c.lines[size_t(v)].raw) continue;
        int items = 0, tiles = 0;
        for (int i = 0; i < 128; ++i) {
            const auto& o = c.oam[size_t(i)];
            const int w = smbg::snes::sprite_width(P.obj_base_size, o.large);
            const int h = smbg::snes::sprite_height(P.obj_base_size, o.large, P.obj_interlace);
            const unsigned ty = unsigned(v - 1);
            bool on = false;
            if (o.x > 256 && o.x + w - 1 < 512) on = false;
            else if (ty >= o.y && ty < unsigned(o.y + h)) on = true;
            else if (o.y + h >= 256 && ty < unsigned((o.y + h) & 255)) on = true;
            if (!on) continue;
            ++items;
            tiles += w / 8;
        }
        if (items > 32 || tiles > 34) return true;
    }
    return false;
}

}  // namespace

// --nes <game>: the enhanced NES renderer at alpha 1 (no sprite limit, as Story Mode draws)
// against the reference compositor (nes/compositor, proven identical to the PPU) with no sprite
// limit either: the visible 224 lines, pixel for pixel. This covers the PPU's sprite priority
// (a lower-numbered "behind" sprite hides higher-numbered front ones: SMB3's pipes and blocks).
int nes_test(SDL_Renderer* r, const std::string& game, const std::string& movie_path, int frames, const std::string& png_prefix) {
    smbg::GameId id;
    if (game == "smb1") id = smbg::GameId::SMB1;
    else if (game == "smb2j") id = smbg::GameId::LostLevels;
    else if (game == "smb2u") id = smbg::GameId::SMB2USA;
    else if (game == "smb3") id = smbg::GameId::SMB3;
    else return 2;
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    if (frames <= 0 || frames > int(mv.frames.size())) frames = int(mv.frames.size());
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / ("gputest-" + std::to_string(_getpid()));
    auto core = smbg::make_classic_core(roms, id, save_dir, true, &err);
    if (!core) return 77;
    static smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->power();
    smbg::EnhancedNesView view;
    view.options.no_flicker = true;
    view.options.iris = false;  // (compared with the game's own picture)
    std::vector<uint16_t> ref(256 * 240);
    const auto& npal = smbg::nes::palette_rgba();
    SDL_Texture* target = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 1024, 896);
    const SDL_FRect full{0, 0, 1024, 896};
    int same = 0, bad = 0, first_bad = -1, worst = 0, compared = 0;
    for (int f = 0; f < frames; ++f) {
        const auto& in = mv.frames[size_t(f)];
        if (in.flags & smbg::MovieFrame::kReset) core->reset();
        core->set_buttons(in.buttons);
        core->run_frame();
        core->audio().clear();
        if (f < 3) continue;
        view.push(cap);
        SDL_SetRenderTarget(r, target);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        view.draw(r, full, 1.0, 8, 224);
        SDL_Surface* s = SDL_RenderReadPixels(r, nullptr);
        SDL_SetRenderTarget(r, nullptr);
        if (!s) continue;
        SDL_Surface* got = SDL_ConvertSurface(s, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(s);
        smbg::nes::ComposeOptions co;
        co.sprite_limit = false;
        smbg::nes::compose(cap, ref.data(), co);
        std::vector<uint32_t> refrgba(256 * 240);
        for (int i = 0; i < 256 * 240; ++i) refrgba[size_t(i)] = npal[ref[size_t(i)] & 0x1FF];
        struct { int pitch = 256; } v;
        const uint32_t* ppu = refrgba.data();
        ++compared;
        int diff = 0, fx = -1, fy = -1;
        for (int y = 0; y < 224; ++y) {
            const auto* row = static_cast<const uint32_t*>(got->pixels) + size_t(y * 4 + 2) * (got->pitch / 4);
            for (int x = 0; x < 256; ++x)
                if ((row[x * 4 + 2] & 0xFFFFFF) != (ppu[(y + 8) * v.pitch + x] & 0xFFFFFF)) {
                    if (fx < 0) fx = x, fy = y + 8;
                    ++diff;
                }
        }
        std::vector<uint32_t> keep(256 * 224);
        for (int y = 0; y < 224; ++y)
            for (int x = 0; x < 256; ++x)
                keep[size_t(y * 256 + x)] = (static_cast<const uint32_t*>(got->pixels) + size_t(y * 4 + 2) * (got->pitch / 4))[x * 4 + 2];
        auto last_row_pixel = [&](int y, int x) { return keep[size_t(y * 256 + x)]; };
        SDL_DestroySurface(got);
        if (diff && std::getenv("SMBG_GPU_LINES")) {
            // the lines this frame differs on
            std::printf("  frame %d lines:", f);
            int last = -1;
            for (int y = 0; y < 224; ++y)
                for (int x = 0; x < 256; ++x)
                    if ((ppu[(y + 8) * v.pitch + x] & 0xFFFFFF) != (last_row_pixel(y, x) & 0xFFFFFF)) {
                        if (y != last) std::printf(" %d", y + 8), last = y;
                        break;
                    }
            std::printf("\n");
        }
        if (!diff) ++same;
        else {
            ++bad;
            worst = std::max(worst, diff);
            if (first_bad < 0) {
                first_bad = f;
                std::printf("  frame %d: %d pixels differ, first at line %d x=%d\n", f, diff, fy, fx);
                if (!png_prefix.empty()) {
                    SDL_Surface* a = SDL_CreateSurface(256, 224, SDL_PIXELFORMAT_RGBA32);
                    SDL_Surface* b = SDL_CreateSurface(256, 224, SDL_PIXELFORMAT_RGBA32);
                    for (int y = 0; y < 224; ++y)
                        for (int x = 0; x < 256; ++x) {
                            static_cast<uint32_t*>(a->pixels)[y * (a->pitch / 4) + x] = ppu[(y + 8) * v.pitch + x];
                            static_cast<uint32_t*>(b->pixels)[y * (b->pitch / 4) + x] = last_row_pixel(y, x);
                        }
                    for (int y = 0; y < 224; ++y)
                        for (int x = 0; x < 256; ++x)
                            if ((ppu[(y + 8) * v.pitch + x] & 0xFFFFFF) != (last_row_pixel(y, x) & 0xFFFFFF))
                                std::printf("    line %d x %d: PPU %06X enhanced %06X\n", y + 8, x, ppu[(y + 8) * v.pitch + x] & 0xFFFFFF, last_row_pixel(y, x) & 0xFFFFFF);
                    SDL_SavePNG(a, (png_prefix + "_ppu.png").c_str());
                    SDL_SavePNG(b, (png_prefix + "_enh.png").c_str());
                    SDL_DestroySurface(a);
                    SDL_DestroySurface(b);
                }
            }
        }
    }
    SDL_DestroyTexture(target);
    std::printf("smbg-gputest %s: %d of %d frames identical to the reference (no sprite limit)", game.c_str(), same, compared);
    if (bad) std::printf(" (%d differ, worst %d pixels; first at frame %d)", bad, worst, first_bad);
    std::printf("\n");
    std::error_code ec;
    fs::remove_all(save_dir, ec);
    return bad ? 1 : 0;
}

// --survey FIRST-LAST (hex level numbers) [--no-patch] [--png prefix] --movie m: SMW, every level
// in the range: loads it by number where the game looks its own up ($05D8B9), plays a little
// (right, jumping, not hurt) and reports how often the wide picture was used, sprites that
// appeared or vanished inside the extra space, and how full the sprite slots got.
int g_survey_level = -1;
int smw_survey(SDL_Renderer* r, smbg::EnhancedSnesView& view, smbg::ClassicCore& core, smbg::snes::FrameCapture& cap,
               const std::vector<smbg::MovieFrame>& input, int first, int last, bool patch, const std::string& prefix) {
    uint8_t* w = smbg::rt816::wram();
    if (patch) core.set_widescreen(true);
    core.power();
    auto run = [&](uint16_t b) {
        core.set_buttons(b);
        core.run_frame();
        core.audio().clear();
    };
    // Up to the overworld, just before the recording enters a level.
    size_t enter = 0;
    std::vector<std::unique_ptr<smbg::ClassicCore::Snapshot>> back;
    for (size_t f = 0; f < input.size(); ++f) {
        back.push_back(core.snapshot());
        if (back.size() > 90) back.erase(back.begin());
        const int before = w[0x0100];
        run(input[f].buttons);
        if (before == 0x0E && w[0x0100] == 0x0F) {
            enter = f;
            break;
        }
    }
    if (!enter) return 2;
    const size_t start = enter + 1 - back.size();
    smbg::rt816::set_pc_hooks(
        {0x05D8B9},
        [](void*, uint32_t) {
            if (g_survey_level < 0) return;
            smbg::rt816::wram()[0x0E] = uint8_t(g_survey_level);
            smbg::rt816::wram()[0x0F] = uint8_t(g_survey_level >> 8);
        },
        nullptr);
    SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
    const SDL_FRect all{0, 0, 398 * 2, 448};
    view.options.wide = 71;
    int levels = 0;
    for (int level = first; level <= last; ++level) {
        // (Unused level numbers share one test level's data.)
        const uint32_t ptr = 0x05E000u + uint32_t(level) * 3;
        if (level > 0 && smbg::rt816::peek(ptr) == smbg::rt816::peek(0x05E000u) && smbg::rt816::peek(ptr + 1) == smbg::rt816::peek(0x05E001u)) continue;
        core.restore(*back.front());
        g_survey_level = level;
        view.clear();
        for (size_t f = start; f <= enter; ++f) run(input[f].buttons);
        int wait = 0;
        for (; wait < 500 && w[0x0100] != 0x14; ++wait) run(0);
        g_survey_level = -1;
        if (w[0x0100] != 0x14) {
            std::printf("level %03X: did not load (mode %02X)\n", level, w[0x0100]);
            continue;
        }
        ++levels;
        int wide = 0, pillar = 0, seen = 0, full = 0, pop_in = 0, pop_out = 0, out_sprites = 0;
        uint8_t was[12] = {};
        int was_x[12] = {};
        const bool vertical = w[0x5B] & 1, l2_level = (w[0x5B] & 0x80) != 0;
        int scroll_cmd = 0, clusters = 0;  // (cluster sprite kinds seen, $1892: bit per kind)
        int entered = 0;  // (a castle or ghost house entrance goes on into the level itself)
        for (int f = 0; f < 420; ++f) {
            if (w[0x0100] != 0x14) {
                if (entered++ || !std::getenv("SMBG_SURVEY_ENTER")) break;
                g_survey_level = level;
                for (int k = 0; k < 600 && w[0x0100] != 0x14; ++k) run(0);
                g_survey_level = -1;
                if (w[0x0100] != 0x14) break;
            }
            for (int i = 0; i < 20; ++i) clusters |= w[0x1892 + i] < 16 ? 1 << w[0x1892 + i] : 0;
            w[0x1497] = 0x40;  // flashing: not hurt
            w[0x0DBE] = 5;
            const int l1 = w[0x1A] | w[0x1B] << 8;
            run(uint16_t((1 << 7) | (1 << 1) | (f % 50 < 22 ? 1 : 0)));
            ++seen;
            wide += cap.wide.valid;
            pillar += cap.wide.pillars;
            scroll_cmd |= w[0x143E] | w[0x143F];
            int used = 0;
            const int l1n = w[0x1A] | w[0x1B] << 8;
            smbg::snes::WideView v;
            v.level_x = l1n;
            v.level_w = w[0x5E] * 256;
            const int left = v.view_left(71);
            for (int i = 0; i < 12; ++i) {
                const int st = w[0x14C8 + i], x = w[0xE4 + i] | w[0x14E0 + i] << 8;
                used += st != 0;
                auto outside = [&](int at) { return (at < l1n - 8 || at >= l1n + 256) && at > left && at < left + 398 - 16; };
                if (f > 3 && !vertical && cap.wide.valid) {
                    out_sprites += st >= 8 && outside(x);
                    pop_in += st >= 1 && !was[i] && outside(x) && w[0x161A + i] != 0xFF;
                    pop_out += !st && was[i] >= 8 && outside(was_x[i]);
                }
                was[i] = uint8_t(st), was_x[i] = x;
            }
            (void)l1;
            full += used >= 10;
            view.push(cap);
            for (int i = 0; i < 12 && f == 100; ++i)  // (bosses outside mode 7: Koopa kids, Big Boo)
                if (w[0x14C8 + i] && (w[0x9E + i] == 0x29 || w[0x9E + i] == 0xC5))
                    std::printf("  level %03X: boss sprite %02X, sides %d, wide %d\n", level, w[0x9E + i], cap.wide.sides, cap.wide.valid);
            if (f == 200 && std::getenv("SMBG_SURVEY_OAM"))  // (debugging) what's drawn near the bottom
                for (int i = 0; i < 128; ++i)
                    std::printf("  sprite %d: x %d y %d tile %02X attr %02X, D9B %02X\n", i, w[0x200 + i * 4] | (w[0x420 + i] & 1) << 8, w[0x201 + i * 4],
                                w[0x202 + i * 4], w[0x203 + i * 4], w[0x0D9B]);
            // (SMBG_SURVEY_EVERY=n: a picture every n frames, <prefix>_<level>_<frame>.png)
            const char* every = std::getenv("SMBG_SURVEY_EVERY");
            const int n_every = every ? std::atoi(every) : 0;
            if ((n_every > 0 ? f % n_every == 0 : f == 200) && !prefix.empty()) {
                SDL_SetRenderTarget(r, wt);
                view.draw(r, all, 1.0, 0, 224);
                if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) {
                    char name[24];
                    if (n_every > 0) std::snprintf(name, sizeof name, "_%03X_%03d.png", level, f);
                    else std::snprintf(name, sizeof name, "_%03X.png", level);
                    SDL_SavePNG(s, (prefix + name).c_str());
                    SDL_DestroySurface(s);
                }
                SDL_SetRenderTarget(r, nullptr);
            }
        }
        std::printf("level %03X:%s%s%s%s mode $%02X  frames %d wide %3d%% black sides %3d%%  sprites outside %d  appeared there %d  vanished there %d  10+ slots %d",
                    level, vertical ? " VERTICAL" : "", l2_level ? " LAYER2" : "", scroll_cmd ? " SCROLL" : "", w[0x0D9B] ? " BOSS" : "",
                    w[0x1925], seen, seen ? wide * 100 / seen : 0, seen ? pillar * 100 / seen : 0, out_sprites, pop_in, pop_out, full);
        clusters &= ~1;
        if (clusters) std::printf("  clusters");
        for (int k = 1; k < 16; ++k)
            if (clusters >> k & 1) std::printf(" %d", k);
        std::printf("\n");
        std::fflush(stdout);
    }
    std::printf("survey: %d levels\n", levels);
    return 0;
}

// --nes game --movie m --wide F[,F...] --png prefix: wide pictures of a recording's frames, as played.
// SMBG_ALPHA: in between that frame and the one before.
int nes_wide(SDL_Renderer* r, const std::string& game, const std::string& movie_path, const std::vector<int>& at, const std::string& prefix) {
    smbg::GameId id{};
    for (const auto& k : smbg::known_roms())
        if (game == k.key) id = k.id;
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    auto core = smbg::make_classic_core(roms, id, fs::temp_directory_path() / "SuperMarioBeginnings" / "nes-wide", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    smbg::EnhancedNesView view;
    view.options.wide = 71;
    SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
    const SDL_FRect all{0, 0, 398 * 2, 448};
    const double alpha = std::getenv("SMBG_ALPHA") ? std::atof(std::getenv("SMBG_ALPHA")) : 1.0;
    const int last = *std::max_element(at.begin(), at.end());
    for (int f = 0; f <= last && f < int(mv.frames.size()); ++f) {
        const uint8_t fl = mv.frames[size_t(f)].flags;
        if (fl & smbg::MovieFrame::kReset) core->reset();
        if (fl & smbg::MovieFrame::kSettings) {
            if (core->infinite_lives() != ((fl & smbg::MovieFrame::kInfiniteLives) != 0)) core->set_infinite_lives(fl & smbg::MovieFrame::kInfiniteLives);
            if (core->no_slowdown() != ((fl & smbg::MovieFrame::kNoSlowdown) != 0)) core->set_no_slowdown(fl & smbg::MovieFrame::kNoSlowdown);
            core->set_narrow_view(fl & smbg::MovieFrame::kNarrowView);
        }
        core->set_buttons(mv.frames[size_t(f)].buttons);
        core->run_frame();
        core->audio().clear();
        bool want = false;
        for (int a : at) want |= f == a;
        view.push(cap);
        if (!want) continue;
        SDL_SetRenderTarget(r, wt);
        SDL_SetRenderDrawColor(r, 255, 0, 255, 255);
        SDL_RenderClear(r);
        view.draw(r, all, alpha, 8, 224);
        if (SDL_Surface* sf = SDL_RenderReadPixels(r, nullptr)) {
            SDL_SavePNG(sf, (prefix + "_" + std::to_string(f) + ".png").c_str());
            SDL_DestroySurface(sf);
        }
        SDL_SetRenderTarget(r, nullptr);
    }
    return 0;
}

// --smb3maps --png prefix: SMB3's world maps (and its title) in the wide picture, drawn by the real
// renderer: what fills their sides. --survey F-L: only some worlds (0-7).
int smb3_maps(SDL_Renderer* r, const std::string& prefix, int first, int last) {
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
    const SDL_FRect all{0, 0, 398 * 2, 448};
    for (int world = std::max(first, 0); world <= std::min(last, 7); ++world) {
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "smb3maps", true, &err);
        if (!core) return 77;
        smbg::nes::FrameCapture cap;
        core->set_frame_capture(&cap);
        core->set_widescreen(true);
        core->power();
        size_t size = 0;
        uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
        smbg::EnhancedNesView view;
        view.options.wide = 71;
        auto shot = [&](const std::string& name) {
            view.clear();
            view.push(cap);
            SDL_SetRenderTarget(r, wt);
            SDL_SetRenderDrawColor(r, 255, 0, 255, 255);
            SDL_RenderClear(r);
            view.draw(r, all, 1.0, 8, 224);
            if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) {
                SDL_SavePNG(s, (prefix + name + ".png").c_str());
                SDL_DestroySurface(s);
            }
            SDL_SetRenderTarget(r, nullptr);
        };
        for (int f = 0; f < 900; ++f) {
            core->set_buttons(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
            core->run_frame();
            core->audio().clear();
            ram[0x0727] = uint8_t(world);
            if (world == 0 && f == 200) shot("_title");
        }
        shot("_map" + std::to_string(world + 1));
        // The world's first Toad house and spade game, and its vertical levels (entrances and other
        // areas from the game's own tables, PRG012, as in smbg-tool wide-survey).
        {
            struct Entry {
                int sx, gx, gy, tileset;
                bool other;
                uint16_t lay = 0, obj = 0;
            };
            size_t prg_size = 0;
            const uint8_t* prg = core->nes_machine()->mapper()->prg_rom(&prg_size);
            const uint8_t* b12 = prg + 12 * 0x2000 - 0xA000;
            auto word = [&](int a) { return b12[a] | b12[a + 1] << 8; };
            const int rows = word(0xB3DC + world * 2), cols = word(0xB3EE + world * 2), layouts = word(0xB412 + world * 2);
            std::vector<Entry> entries;
            bool toad = false, spade = false;
            for (int i = 0; i < cols - rows && i < 64; ++i) {
                Entry e{b12[cols + i] >> 4, b12[cols + i] & 15, b12[rows + i] >> 4, b12[rows + i] & 15, false};
                if (e.tileset == 7 && std::exchange(toad, true)) continue;
                if (e.tileset == 15 && std::exchange(spade, true)) continue;
                entries.push_back(e);
                const int lay = word(layouts + i * 2);
                if (e.tileset == 7 || e.tileset == 15 || lay < 0xA000 || lay >= 0xE000) continue;
                const size_t bank = prg[30 * 0x2000 + (lay >= 0xC000 ? 0x3D6 : 0x3E9) + e.tileset];
                const uint8_t* h = prg + bank * 0x2000 + (lay & 0x1FFF);
                e.other = true, e.lay = uint16_t(h[0] | h[1] << 8), e.obj = uint16_t(h[2] | h[3] << 8), e.tileset = h[6] & 15;
                if (e.lay >= 0xA000 && e.lay < 0xE000 && e.obj >= 0xC000 && e.tileset) entries.push_back(e);
            }
            auto map = core->snapshot();
            auto run = [&](uint16_t b) {
                core->set_buttons(b);
                core->run_frame();
                core->audio().clear();
            };
            for (const Entry& e : entries) {
                core->restore(*map);
                ram[0x75] = uint8_t(e.gy * 16), ram[0x77] = uint8_t(e.sx), ram[0x79] = uint8_t(e.gx * 16);
                core->nes_machine()->set_pc_hooks(
                    smbg::nes::Nes::kHookLives, {0x892A},
                    [](void* ctx, smbg::nes::Nes& n, uint16_t) {
                        const Entry& e = *static_cast<const Entry*>(ctx);
                        if (!e.other || n.mapper()->cpu_read(0x892A, 0) != 0xAD || n.mapper()->cpu_read(0x892B, 0) != 0x27) return;
                        uint8_t* w = n.ram();
                        w[0x61] = uint8_t(e.lay), w[0x62] = uint8_t(e.lay >> 8), w[0x65] = uint8_t(e.obj), w[0x66] = uint8_t(e.obj >> 8);
                        w[0x070A] = uint8_t(e.tileset);
                    },
                    const_cast<Entry*>(&e));
                run(0);
                for (int f = 0; f < 4; ++f) run(0x01);
                int tileset = 0;
                for (int wait = 0; wait < 200 && (tileset = ram[0x070A]) == 0; ++wait) run(0);
                for (int f = 0; f < 320; ++f) {
                    ram[0x0552] = 0x20;  // flashing: not hurt
                    run(0);
                }
                const bool vertical = ram[0x03EF] != 0;
                if (ram[0x070A] == 0 || (e.tileset != 7 && e.tileset != 15 && !vertical && !cap.bg.pillars)) continue;
                const std::string name = (e.tileset == 7 ? "_toad" : e.tileset == 15 ? "_spade" : vertical ? "_vertical" : "_other") + std::to_string(world + 1) + "_" +
                                         std::to_string(e.sx) + std::to_string(e.gx) + std::to_string(e.gy) + (e.other ? "b" : "");
                shot(name);
                std::printf("  %s: tileset %d/%d pillars %d side_end %d rows_end %d level_w %d\n", name.c_str(), e.tileset, ram[0x070A], cap.bg.pillars,
                            cap.bg.side_end, cap.bg.rows_end, cap.bg.level_w);
                if (vertical || cap.bg.rows_end) {  // does Mario come out on the other side? (walking left, then right, hopping)
                    int wraps = 0, lo = 255, hi = 0;
                    for (int f = 0; f < 600; ++f) {
                        const int was = ram[0x90], hi_was = ram[0x75];
                        ram[0x0552] = 0x20;
                        run(uint16_t((f < 300 ? 0x40 : 0x80) | (f % 50 < 25 ? 0x01 : 0)));
                        if (ram[0x070A] == 0) break;
                        wraps += std::abs(ram[0x90] - was) > 128 && ram[0x75] == hi_was;
                        lo = std::min<int>(lo, ram[0x90]), hi = std::max<int>(hi, ram[0x90]);
                    }
                    std::printf("    walking: x %d to %d, came out on the other side %d times (screen %d)\n", lo, hi, wraps, ram[0x75]);
                }
                std::fflush(stdout);
            }
        }
        std::printf("world %d: pillars %d side pattern %s (tiles %02X %02X %02X %02X pal %d)\n", world + 1, cap.bg.pillars, cap.bg.side_end ? "yes" : "no",
                    cap.bg.side_tile[0], cap.bg.side_tile[1], cap.bg.side_tile[2], cap.bg.side_tile[3], cap.bg.side_pal);
    }
    return 0;
}

// --smb2rooms --png prefix --movie m: SMB2's one-screen places in the wide picture, drawn by the
// real renderer: menus, Subspace and jars of some areas, one-screen rooms. Walks in each to see
// whether the player comes out on the other side.
int smb2_rooms(SDL_Renderer* r, const std::string& prefix, const std::string& movie, int first, int last) {
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
    const SDL_FRect all{0, 0, 398 * 2, 448};
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB2USA, fs::temp_directory_path() / "SuperMarioBeginnings" / "smb2rooms", true, &err);
    if (!core) return 77;
    smbg::Movie mv;
    if (!mv.load(movie, &err)) return 2;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    smbg::EnhancedNesView view;
    view.options.wide = 71;
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    auto shot = [&](const std::string& name) {
        view.clear();
        view.push(cap);
        SDL_SetRenderTarget(r, wt);
        SDL_SetRenderDrawColor(r, 255, 0, 255, 255);
        SDL_RenderClear(r);
        view.draw(r, all, 1.0, 8, 224);
        if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) {
            SDL_SavePNG(s, (prefix + name + ".png").c_str());
            SDL_DestroySurface(s);
        }
        SDL_SetRenderTarget(r, nullptr);
    };
    for (size_t f = 0; f < 1250 && f < mv.frames.size(); ++f) {
        run(mv.frames[f].buttons);
        if (f == 60) shot("_title");
        if (f == 300) shot("_select");
        if (f == 420) shot("_card");
    }
    auto start = core->snapshot();
    struct Target {
        int level = 0, area = 0, page = 0;
    } target;
    core->nes_machine()->set_pc_hooks(
        smbg::nes::Nes::kHookLives, {0xF6BF},
        [](void* ctx, smbg::nes::Nes& n, uint16_t pc) {
            const Target& t = *static_cast<const Target*>(ctx);
            if (n.mapper()->cpu_read(pc, 0) != 0x60 || n.mapper()->cpu_read(uint16_t(pc - 3), 0) != 0x8D) return;
            n.ram()[0x0531] = uint8_t(t.level), n.ram()[0x0532] = uint8_t(t.area), n.ram()[0x0533] = uint8_t(t.page);
            n.ram()[0x0534] = 0;
            n.ram()[0x0635] = uint8_t(t.level / 3);
        },
        &target);
    auto walk = [&]() {
        int wraps = 0, lo = 255, hi = 0;
        for (int f = 0; f < 500; ++f) {
            const int was = ram[0x28], hi_was = ram[0x14], sub = ram[0x0628];
            ram[0x04C2] = 0x1F, ram[0x85] = 0x20, ram[0x0621] = 0;
            run(uint16_t((f < 250 ? 0x02 : 0x01) << 6 | (f % 45 < 22 ? 0x01 : 0)));
            if (ram[0x50] >= 2 || ram[0x0628] != sub) break;
            wraps += std::abs(ram[0x28] - was) > 128 && ram[0x14] == hi_was;
            lo = std::min<int>(lo, ram[0x28]), hi = std::max<int>(hi, ram[0x28]);
        }
        std::printf("    walking: x %d to %d, came out on the other side %d times\n", lo, hi, wraps);
        std::fflush(stdout);
    };
    for (int level = std::max(first, 0); level <= std::min(last, 19); ++level)
        for (int area = 0; area < 10; ++area) {
            core->restore(*start);
            target = Target{level, area, 0};
            run(0);
            ram[0x0627] = 1;
            for (int f = 0; f < 240; ++f) run(0);
            for (int f = 0; f < 150; ++f) run(f == 4 || f == 60 ? 0x08 : 0);
            if (ram[0x0531] != level || ram[0x0532] != area || area > 5) continue;
            const std::string name = "_" + std::to_string(level) + "_" + std::to_string(area);
            auto in = core->snapshot();
            if (ram[0xEC] && ram[0x053F] == 0) {
                shot(name);
                std::printf("level %d area %d: one screen, rows_end %d\n", level, area, cap.bg.rows_end);
                walk();
                continue;
            }
            for (int kind = 2; kind >= 1; --kind) {  // Subspace, a jar
                if (kind == 1 && area != 0) continue;
                core->restore(*in);
                ram[0x0628] = uint8_t(kind);
                for (int f = 0; f < 150; ++f) ram[0x04C2] = 0x1F, run(0);
                if (ram[0x0628] != kind) continue;
                shot(name + (kind == 2 ? "_sub" : "_jar"));
                std::printf("level %d area %d %s: horizontal %d, pillars %d rows_end %d left %d:%d\n", level, area, kind == 2 ? "Subspace" : "jar", ram[0xEC], cap.bg.pillars, cap.bg.rows_end,
                            ram[0x04BE], ram[0x04C0]);
                walk();
            }
        }
    return 0;
}

// --poses --png prefix: SMB1's ability backports drawn by the real renderer, small and big (poses, checkpoint flag).
int smb1_poses(SDL_Renderer* r, const std::string& prefix) {
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
    const SDL_FRect all{0, 0, 398 * 2, 448};
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "poses", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    smbg::PoseSheet poses;
    poses.load({fs::current_path() / "assets" / "backports" / "smb1"}, {0x16, 0x27, 0x18});
    smbg::EnhancedNesView view;
    view.options.wide = 71;
    view.options.poses = &poses;
    auto run = [&](uint16_t b) {
        core->set_buttons(uint16_t(b | 0x3F << 9));
        core->run_frame();
        core->audio().clear();
    };
    auto shot = [&](const std::string& name) {
        view.clear();
        view.push(cap);
        SDL_SetRenderTarget(r, wt);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        view.draw(r, all, 1.0, 8, 224);
        if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) {
            SDL_SavePNG(s, (prefix + name + ".png").c_str());
            SDL_DestroySurface(s);
        }
        SDL_SetRenderTarget(r, nullptr);
    };
    for (int f = 0; f < 46; ++f) run(f >= 40 ? 0x08 : 0);
    auto level = [&](uint8_t page) {
        ram[0x0750] = 0x25, ram[0x0760] = 0, ram[0x075C] = 0, ram[0x075F] = 0;
        ram[0x0770] = 1, ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0, ram[0x075B] = page, ram[0x0751] = 0, ram[0x0752] = 0;
        for (int f = 0; f < 300; ++f) run(0);
        ram[0x075B] = 0;
    };
    level(0);
    auto start = core->snapshot();
    const auto& st = core->nes_machine()->ppu().ability;
    for (int big = 0; big < 2; ++big) {
        const std::string sz = big ? "_big" : "_small";
        auto reset = [&]() {
            core->restore(*start);
            ram[0x0754] = big ? 0 : 1, ram[0x0756] = big ? 1 : 0;
            for (int f = 0; f < 30; ++f) run(0x80);
            for (int f = 0; f < 20; ++f) run(0);
        };
        reset();
        for (int f = 0, n = 0; f < 40 && n < 4; ++f) {
            run(0x100);
            if (st.spin && f > 8 && f % 2 == 0) shot("_spin" + std::to_string(n++) + sz);
        }
        reset();
        for (int f = 0; f < 34; ++f) run(f < 24 ? 0x01 : f < 26 ? 0x20 : 0);
        shot("_pound" + sz);
        reset();  // spinning onto a Goomba
        ram[0x0F] = 1, ram[0x16] = 6, ram[0x1E] = 0, ram[0x6E] = ram[0x6D], ram[0x87] = ram[0x86], ram[0xB6] = 1, ram[0xCF] = 0xB8, ram[0x58] = 0, ram[0x049A] = 9, ram[0x0491] = 0;
        ram[0xCE] = 0x70, ram[0x1D] = 2, ram[0x9F] = 1;
        for (int f = 0, n = 0; f < 60 && n < 4; ++f) {
            const_cast<uint8_t&>(st.spin) = 1;
            if (!st.clouds[0].age) ram[0x6E] = ram[0x6D], ram[0x87] = ram[0x86];
            run(0);
            if (st.clouds[0].age >= 2 && (st.clouds[0].age - 2) % 4 == 0) shot("_cloud" + std::to_string(n++) + sz);
        }
        reset();
        const int col = (ram[0x6D] * 256 + ram[0x86] + 40) >> 4;
        for (int row = 1; row < 11; ++row) ram[0x500 + ((col >> 4) & 1) * 0xD0 + row * 16 + (col & 15)] = 0x61;
        for (int f = 0; f < 100 && !st.slide; ++f) run(uint16_t(0x80 | (f < 30 ? 0x01 : 0)));
        for (int f = 0; f < 3; ++f) run(0x80);
        shot("_slide" + sz);
        reset();
        ram[0x0F] = 1, ram[0x16] = 0, ram[0x1E] = 4, ram[0x6E] = ram[0x6D], ram[0x87] = uint8_t(ram[0x86] + 18), ram[0xB6] = 1, ram[0xCF] = 0xB8, ram[0x0796] = 0x10;
        for (int f = 0; f < 10; ++f) run(0x82);
        shot("_carry_walk" + sz);
        for (int f = 0, seen = 0; f < 40; ++f) {
            run(0x82);
            if (cap.pose.id == 5 && !(seen >> cap.pose.frame & 1)) seen |= 1 << cap.pose.frame, shot("_carry_frame" + std::to_string(cap.pose.frame) + sz);
        }
        for (int f = 0; f < 40; ++f) run(0x02);
        shot("_carry" + sz);
    }
    level(4);
    bool a = false, b = false;
    for (int f = 0; f < 900 && !(a && b); ++f) {
        ram[0x079E] = 8;
        if (ram[0xCE] > 0xC8 || ram[0xB5] > 1 || f % 100 == 99) ram[0xCE] = 0x30, ram[0xB5] = 1, ram[0x9F] = 0;
        run(uint16_t(0x82 | (f % 40 < 24 ? 0x01 : 0)));
        if (!cap.extra_count || cap.extra[0].x > 250) continue;
        if (cap.extra[0].dim && !a) a = true, shot("_flag_off");
        if (!cap.extra[0].dim && !b) b = true, shot("_flag_on");
    }
    for (int f = 0; f < 60; ++f) {
        ram[0x079E] = 8;
        run(0);
        if (b && f % 10 == 4) shot("_flag_wave" + std::to_string(f / 10));
    }
    // SMB3's, in 2-1: ahead, going up, waving.
    std::string err3;
    core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "gputest-flags", true, &err3);
    if (!core) return 0;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    ram = const_cast<uint8_t*>(core->system_ram(&size));
    for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0), ram[0x0727] = 1;
    ram[0x75] = 0x60, ram[0x77] = 0, ram[0x79] = 0x40;
    run(0);
    for (int f = 0; f < 4; ++f) run(0x01);
    for (int f = 0; f < 420; ++f) run(0);
    auto put = [&](int x) { ram[0x75] = uint8_t(x >> 8), ram[0x90] = uint8_t(x), ram[0x87] = 1, ram[0xA2] = 0x50, ram[0xCF] = 0, ram[0xD8] = 1, ram[0x0552] = 0x20; };
    for (int f = 0; f < 500; ++f) put(std::min(108 * 16 - 60, 40 + f * 6)), run(0x80);
    for (int f = 0; f < 60; ++f) ram[0x0552] = 0x20, run(0);
    shot("_flag3_off");
    for (int f = 0, n = 0; f < 120; ++f) {
        ram[0x0552] = 0x20;
        run(f < 60 ? 0x80 : 0);
        const uint8_t rise = core->nes_machine()->ppu().ability.rise;
        if (rise && (rise < 16 ? rise % 5 == 2 : f % 8 == 0) && n < 9) shot("_flag3_" + std::to_string(n++));
    }
    return 0;
}

int main(int argc, char** argv) {
    std::string movie_path, png_prefix, nes_game;
    std::vector<int> wide_at;
    int survey_first = 0, survey_last = -1;
    bool survey_patch = true, smb3maps = false, smb2rooms = false, poses = false;
    int frames = 3000;
    bool m7_check = false;  // --m7: mode 7 smoothing, synthetically (after the run)
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--png" && next) png_prefix = argv[++i];
        else if (a == "--m7") m7_check = true;
        else if (a == "--nes" && next) nes_game = argv[++i];
        else if (a == "--no-patch") survey_patch = false;
        else if (a == "--smb3maps") smb3maps = true;
        else if (a == "--smb2rooms") smb2rooms = true;
        else if (a == "--poses") poses = true;
        else if (a == "--survey" && next) std::sscanf(argv[++i], "%x-%x", &survey_first, &survey_last);
        else if (a == "--wide" && next) {
            std::stringstream list(argv[++i]);
            for (std::string n; std::getline(list, n, ',');) wide_at.push_back(std::atoi(n.c_str()));
        }
    }
    std::vector<smbg::MovieFrame> input(static_cast<size_t>(frames));
    std::string err;
    if (!movie_path.empty()) {
        smbg::Movie mv;
        if (!mv.load(movie_path, &err)) {
            std::fprintf(stderr, "smbg-gputest: %s\n", err.c_str());
            return 2;
        }
        input = mv.frames;
        if (int(input.size()) < frames || frames <= 0) frames = int(input.size());
    }

    SDL_SetHint(SDL_HINT_RENDER_DRIVER, "direct3d11");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        std::printf("smbg-gputest: SDL_Init failed: %s\n", SDL_GetError());
        return 77;
    }
    SDL_Window* win = SDL_CreateWindow("smbg-gputest", 256, 224, SDL_WINDOW_HIDDEN);
    SDL_Renderer* r = win ? SDL_CreateRenderer(win, nullptr) : nullptr;
    if (!r) {
        std::printf("smbg-gputest: no renderer: %s\n", SDL_GetError());
        return 77;
    }
    if (poses) return smb1_poses(r, png_prefix);
    if (smb2rooms) return smb2_rooms(r, png_prefix, movie_path, survey_first, survey_last < 0 ? 19 : survey_last);
    if (smb3maps) return smb3_maps(r, png_prefix, survey_first, survey_last < 0 ? 7 : survey_last);
    if (!nes_game.empty() && !wide_at.empty()) return nes_wide(r, nes_game, movie_path, wide_at, png_prefix);
    if (!nes_game.empty()) {
        const int rc = nes_test(r, nes_game, movie_path, frames, png_prefix);
        SDL_DestroyRenderer(r);
        SDL_DestroyWindow(win);
        SDL_Quit();
        return rc;
    }
    smbg::EnhancedSnesView view;
    if (!view.available(r)) {
        std::printf("smbg-gputest: the enhanced renderer can't run here\n");
        return 77;
    }

    const smbg::RomSet roms =
        smbg::import_roms(smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path()));
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / ("gputest-" + std::to_string(_getpid()));
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, save_dir, true, &err);
    if (!core) {
        std::printf("%s\n", err.c_str());
        return 77;
    }
    static smbg::snes::FrameCapture cap;
    if (!core->set_snes_capture(&cap)) return 2;
    if (survey_last >= 0) return smw_survey(r, view, *core, cap, input, survey_first, survey_last, survey_patch, png_prefix);
    if (!wide_at.empty()) core->set_widescreen(true);
    core->power();

    std::vector<uint32_t> pal(32768);
    smbg::snes::libretro_palette(pal.data());
    std::vector<uint16_t> composed(256 * 224);
    SDL_Texture* target = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 1024, 896);
    const SDL_FRect full{0, 0, 1024, 896};
    int same = 0, limited = 0, bad = 0, first_bad = -1, worst = 0, compared = 0, m7_frames = 0, m7_saved = 0, spotlight = 0;
    for (int f = 0; f < frames; ++f) {
        const auto& in = input[size_t(f)];
        if (in.flags & smbg::MovieFrame::kReset) core->reset();
        if (in.flags & smbg::MovieFrame::kSettings) {  // F4 and F6 as they were in the session
            const bool ns = (in.flags & smbg::MovieFrame::kNoSlowdown) != 0, il = (in.flags & smbg::MovieFrame::kInfiniteLives) != 0;
            if (core->no_slowdown() != ns) core->set_no_slowdown(ns);
            if (core->infinite_lives() != il) core->set_infinite_lives(il);
        }
        core->set_buttons(in.buttons);
        core->run_frame();
        core->audio().clear();
        if (f < 2) continue;
        view.push(cap);
        // --wide F[,F...]: only the wide pictures of some frames (<prefix>_<frame>.png).
        if (!wide_at.empty()) {
            if (std::find(wide_at.begin(), wide_at.end(), f) == wide_at.end()) continue;
            static SDL_Texture* wt = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 398 * 2, 448);
            const SDL_FRect all{0, 0, 398 * 2, 448};
            view.options.wide = 71;
            SDL_SetRenderTarget(r, wt);
            view.draw(r, all, 1.0, 0, 224);
            if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) {
                SDL_SavePNG(s, (png_prefix + "_" + std::to_string(f) + ".png").c_str());
                SDL_DestroySurface(s);
            }
            std::printf("frame %d: wide %d pillars %d level x %d of %d\n", f, cap.wide.valid, cap.wide.pillars, cap.wide.level_x, cap.wide.level_w);
            continue;
        }
        SDL_SetRenderTarget(r, target);
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        SDL_RenderClear(r);
        view.draw(r, full, 1.0, 0, 224);
        SDL_Surface* s = SDL_RenderReadPixels(r, nullptr);
        // Mode 7 (M6 smoothing): count the frames that use it; SMBG_GPU_M7=<prefix> also saves an
        // in-between picture (alpha 0.5, blended mode 7) of the first few of them.
        bool m7 = false;
        for (const auto& L : cap.lines) m7 |= L.bg_mode == 7;
        if (m7) {
            ++m7_frames;
            static const char* m7_prefix = std::getenv("SMBG_GPU_M7");
            if (m7_prefix && m7_saved < 6 && m7_frames % 20 == 0) {
                SDL_SetRenderTarget(r, target);
                SDL_RenderClear(r);
                view.draw(r, full, 0.5, 0, 224);
                if (SDL_Surface* h = SDL_RenderReadPixels(r, nullptr)) {
                    SDL_SaveBMP(h, (std::string(m7_prefix) + "_" + std::to_string(f) + "_half.bmp").c_str());
                    SDL_DestroySurface(h);
                }
                if (s) SDL_SaveBMP(s, (std::string(m7_prefix) + "_" + std::to_string(f) + "_full.bmp").c_str());
                ++m7_saved;
            }
        }
        // SMBG_GPU_HALF=<first>-<last>/<step>:<prefix> (debugging): the in-between picture (alpha
        // 0.5) of every step-th frame from first to last, as BMPs.
        if (static const char* half = std::getenv("SMBG_GPU_HALF"); half) {
            int lo = 0, hi = -1, step = 1;
            char pre[512] = {};
            if (std::sscanf(half, "%d-%d/%d:%511s", &lo, &hi, &step, pre) == 4 && f >= lo && f <= hi && (f - lo) % std::max(1, step) == 0) {
                SDL_SetRenderTarget(r, target);
                SDL_RenderClear(r);
                view.draw(r, full, 0.5, 0, 224);
                if (SDL_Surface* h = SDL_RenderReadPixels(r, nullptr)) {
                    SDL_SaveBMP(h, (std::string(pre) + "_" + std::to_string(f) + ".bmp").c_str());
                    SDL_DestroySurface(h);
                }
                if (s) SDL_SaveBMP(s, (std::string(pre) + "_" + std::to_string(f) + "_full.bmp").c_str());
            }
        }
        SDL_SetRenderTarget(r, nullptr);
        if (!s) continue;
        SDL_Surface* rgba = SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888);
        SDL_DestroySurface(s);
        if (!rgba) continue;
        // (The spotlight: the renderer draws its own circle, the reference doesn't. Left out.)
        if (cap.iris.phase != 0) {
            ++spotlight;
            SDL_DestroySurface(rgba);
            continue;
        }
        smbg::snes::compose(cap, composed.data());
        ++compared;
        int diff = 0, fx = -1, fy = -1;
        for (int y = 0; y < 224; ++y) {
            const auto* row = static_cast<const uint32_t*>(rgba->pixels) + size_t(y * 4 + 2) * (rgba->pitch / 4);
            for (int x = 0; x < 256; ++x)
                if ((row[x * 4 + 2] & 0xFFFFFF) != pal[composed[size_t(y * 256 + x)] & 0x7fff]) {
                    if (fx < 0) fx = x, fy = y;
                    ++diff;
                }
        }
        if (!diff) {
            ++same;
        } else if (sprite_limit_hit(cap)) {
            ++limited;
        } else {
            ++bad;
            worst = std::max(worst, diff);
            if (first_bad < 0) {
                first_bad = f;
                std::printf("  frame %d: %d pixels differ, first at row %d x=%d\n", f, diff, fy, fx);
                if (!png_prefix.empty()) {
                    SDL_SaveBMP(rgba, (png_prefix + "_gpu.bmp").c_str());
                    SDL_Surface* ref = SDL_CreateSurface(256, 224, SDL_PIXELFORMAT_XRGB8888);
                    for (int i = 0; i < 256 * 224; ++i)
                        static_cast<uint32_t*>(ref->pixels)[(i / 256) * (ref->pitch / 4) + i % 256] = pal[composed[size_t(i)] & 0x7fff];
                    SDL_SaveBMP(ref, (png_prefix + "_ref.bmp").c_str());
                    SDL_DestroySurface(ref);
                }
            }
        }
        SDL_DestroySurface(rgba);
    }
    // --m7: mode 7 smoothing (M6), synthetically. Every line of the last frame becomes mode 7 (BG1
    // over whatever is in video RAM), rotated by θ, then θ+δ; the in-between picture at alpha 0.5
    // must match the reference drawn exactly at θ+δ/2, apart from rounding at tile edges.
    if (m7_check) {
        // A varied mode 7 picture: video RAM's low bytes are the 128x128 tile map, its high bytes
        // the 256 tiles' 8x8 pixels; every palette entry a different color.
        smbg::snes::FrameCapture base = cap;
        for (int i = 0; i < 0x4000 && i < int(base.vram.size()); ++i) {
            const int tx = i & 127, ty = i >> 7;
            const uint8_t tile = uint8_t((tx / 3) * 7 + (ty / 2) * 13);
            const int t = i >> 6, px = i & 7, py = (i >> 3) & 7;  // this word's char pixel
            const uint8_t pixel = uint8_t(t * 11 + px * 3 + py * 17) | 1;
            base.vram[size_t(i)] = uint16_t(tile | pixel << 8);
        }
        for (auto& pal_set : base.cgram)
            for (int k = 0; k < 256; ++k) pal_set[size_t(k)] = uint16_t((k * 1237) & 0x7fff);
        auto rotated = [&](double deg) {
            smbg::snes::FrameCapture c = base;
            const double t = deg * 3.14159265358979 / 180.0;
            for (auto& L : c.lines) {
                L.bg_mode = 7;
                L.raw = false;
                L.force_blank = false;
                L.brightness = 15;
                L.bg[0].main = true;
                L.bg[0].mode = smbg::snes::BgRegs::Mode7;
                L.bg[0].mosaic = false;
                for (int i = 1; i < 4; ++i) L.bg[i].main = L.bg[i].sub = false, L.bg[i].mode = smbg::snes::BgRegs::Inactive;
                L.obj_main = L.obj_sub = false;
                for (auto& m : L.math) m = false;
                L.m7a = int16_t(std::lround(std::cos(t) * 256));
                L.m7b = int16_t(std::lround(std::sin(t) * 256));
                L.m7c = int16_t(std::lround(-std::sin(t) * 256));
                L.m7d = int16_t(std::lround(std::cos(t) * 256));
                L.m7x = 128, L.m7y = 112, L.m7hofs = 0, L.m7vofs = 0;
                L.m7_repeat = 0;
                L.m7_hflip = L.m7_vflip = false;
            }
            return c;
        };
        const auto a = rotated(20.0), b = rotated(24.0), mid = rotated(22.0);
        smbg::EnhancedSnesView v2;
        v2.push(a);
        v2.push(b);
        SDL_SetRenderTarget(r, target);
        SDL_RenderClear(r);
        v2.draw(r, full, 0.5, 0, 224);
        SDL_Surface* s = SDL_RenderReadPixels(r, nullptr);
        SDL_SetRenderTarget(r, nullptr);
        SDL_Surface* rgba = s ? SDL_ConvertSurface(s, SDL_PIXELFORMAT_XRGB8888) : nullptr;
        int match = 0, match_a = 0, total = 0;
        if (rgba) {
            std::vector<uint16_t> ref_mid(256 * 224), ref_a(256 * 224);
            smbg::snes::compose(mid, ref_mid.data());
            smbg::snes::compose(a, ref_a.data());
            for (int y = 0; y < 224; ++y) {
                const auto* row = static_cast<const uint32_t*>(rgba->pixels) + size_t(y * 4 + 2) * (rgba->pitch / 4);
                for (int x = 0; x < 256; ++x, ++total) {
                    const uint32_t px = row[x * 4 + 2] & 0xFFFFFF;
                    match += px == pal[ref_mid[size_t(y * 256 + x)] & 0x7fff];
                    match_a += px == pal[ref_a[size_t(y * 256 + x)] & 0x7fff];
                }
            }
            if (!png_prefix.empty()) SDL_SaveBMP(rgba, (png_prefix + "_m7_half.bmp").c_str());
            SDL_DestroySurface(rgba);
        }
        if (s) SDL_DestroySurface(s);
        std::printf("smbg-gputest --m7: the in-between picture matches the exact one at the halfway angle in %.1f%% of pixels "
                    "(the start angle's: %.1f%%)\n",
                    100.0 * match / std::max(total, 1), 100.0 * match_a / std::max(total, 1));
        if (match * 10 < total * 6 || match_a * 5 > total) bad = std::max(bad, 1);  // (60%+ halfway, under 20% the start: it moved)
    }
    core->set_snes_capture(nullptr);
    if (std::getenv("SMBG_GPU_BENCH")) {  // what one in-between refresh costs (drawn, then waited for)
        SDL_SetRenderTarget(r, target);
        const uint64_t t0 = SDL_GetTicksNS();
        for (int k = 0; k < 300; ++k) view.draw(r, full, (k % 3 + 1) / 3.0, 0, 224);
        if (SDL_Surface* s = SDL_RenderReadPixels(r, nullptr)) SDL_DestroySurface(s);
        std::printf("  one refresh: %.2f ms\n", double(SDL_GetTicksNS() - t0) / 1e6 / 300);
        SDL_SetRenderTarget(r, nullptr);
    }
    std::printf("smbg-gputest: %d of %d frames identical to the reference (%d with mode 7)", same, compared, m7_frames);
    if (limited) std::printf(", %d differ where the PPU's sprite limit dropped sprites", limited);
    if (bad) std::printf(", %d differ otherwise (worst %d pixels; first at frame %d)", bad, worst, first_bad);
    if (spotlight) std::printf("; %d with the spotlight left out", spotlight);
    std::printf("\n");
    SDL_DestroyTexture(target);
    view.release_gpu();
    SDL_DestroyRenderer(r);
    SDL_DestroyWindow(win);
    SDL_Quit();
    std::error_code ec;
    fs::remove_all(save_dir, ec);
    return bad ? 1 : 0;
}
