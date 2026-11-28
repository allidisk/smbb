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
#include <string>
#include <vector>

#include "app/enhanced_nes.hpp"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "app/enhanced_snes.hpp"
#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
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

int main(int argc, char** argv) {
    std::string movie_path, png_prefix, nes_game;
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
    core->power();

    std::vector<uint32_t> pal(32768);
    smbg::snes::libretro_palette(pal.data());
    std::vector<uint16_t> composed(256 * 224);
    SDL_Texture* target = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_TARGET, 1024, 896);
    const SDL_FRect full{0, 0, 1024, 896};
    int same = 0, limited = 0, bad = 0, first_bad = -1, worst = 0, compared = 0, m7_frames = 0, m7_saved = 0;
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
