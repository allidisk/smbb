// Ability backports (M7b) in Super Mario World: checks of each move.
//
//   smbg-tool moves-smw [--movie m] [--png prefix] [--verbose]
//       Plays the recording (default tests/movies/smw_yi2_bot_run.smbgmov) into a level, then sets
//       up a spot for each move (blocks in the level's Map16 data, an enemy, Mario's power-up) and
//       plays it with the ability on and off.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "classic/abilities.hpp"
#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
#include "miniz.h"
#include "runtime/snes/runner.hpp"

namespace fs = std::filesystem;

int cmd_moves_smw(int argc, char** argv) {
    std::string movie = "tests/movies/smw_yi2_bot_run.smbgmov";
    bool verbose = false;
    std::string prefix;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--verbose") verbose = true;
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie, &err)) {
        std::fprintf(stderr, "moves-smw: %s\n", err.c_str());
        return 2;
    }
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "moves-smw";
    std::error_code ec;
    fs::remove_all(saves, ec);
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) {
        std::fprintf(stderr, "moves-smw: %s\n", err.c_str());
        return 77;
    }
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    core->power();
    uint8_t* w = smbg::rt816::wram();
    uint8_t mask = smbg::kWallJump | smbg::kGroundPound | smbg::kStepDown;
    auto run = [&](uint16_t b) {
        core->set_buttons(uint16_t(b | core->ability_bits(mask)));
        core->run_frame();
        core->audio().clear();
    };
    enum : uint16_t { B = 0x01, Y = 0x02, Up = 0x10, Down = 0x20, Left = 0x40, Right = 0x80, A = 0x100 };
    // Into the level, and a little way in.
    size_t f = 0;
    for (; f < mv.frames.size() && !(w[0x0100] == 0x14 && w[0x71] == 0 && w[0x5E] > 4); ++f) {
        core->set_buttons(mv.frames[f].buttons);
        core->run_frame();
        core->audio().clear();
    }
    if (w[0x0100] != 0x14) {
        std::printf("moves-smw: the recording never reached a level\n");
        return 1;
    }
    for (int k = 0; k < 60; ++k) w[0x1497] = 0x40, run(0);
    // Every sprite gone, so nothing gets in the way.
    auto no_sprites = [&]() {
        for (int i = 0; i < 12; ++i) w[0x14C8 + i] = 0;
    };
    no_sprites();
    auto start = core->snapshot();
    auto x16 = [&](int a) { return w[a] | w[a + 1] << 8; };
    const int ground_y = x16(0x96);   // Mario standing (big or small: his position is the same)
    const int base_x = x16(0x94) + 48;
    // Map16 (layer 1, a horizontal level): $7EC800 low bytes, $7FC800 high; 16 x 27 tiles a screen.
    auto tile_at = [&](int x, int y) { return (x >> 8) * 0x1B0 + (y >> 4) * 16 + ((x >> 4) & 15); };
    auto set_tile = [&](int x, int y, int t) {
        const int i = tile_at(x, y);
        w[0xC800 + i] = uint8_t(t), w[0x1C800 + i] = uint8_t(t >> 8);
    };
    auto tile = [&](int x, int y) { const int i = tile_at(x, y); return w[0xC800 + i] | w[0x1C800 + i] << 8; };
    auto place = [&](int x, int y, int power) {
        core->restore(*start);
        no_sprites();
        w[0x94] = uint8_t(x), w[0x95] = uint8_t(x >> 8), w[0x96] = uint8_t(y), w[0x97] = uint8_t(y >> 8);
        w[0x7B] = w[0x7A] = w[0x7D] = w[0x7C] = 0;
        w[0x72] = 0x0B, w[0x19] = uint8_t(power), w[0x1497] = 0, w[0x140D] = 0;
    };
    int failed = 0;
    auto check = [&](const char* what, bool ok, const std::string& how = "") {
        std::printf("  %-58s %s %s\n", what, ok ? "ok" : "FAILED", ok ? "" : how.c_str());
        failed += !ok;
    };
    auto num = [](const char* n, int v) { return std::string(n) + " " + std::to_string(v) + " "; };
    auto fx = [&](int a) { return int8_t(w[a]); };
    // The picture, enlarged 2x (--png prefix_<name>.png).
    auto shot = [&](const std::string& name) {
        if (prefix.empty()) return;
        const auto v = core->video();
        const int W = v.width * 2, H = v.height * 2;
        std::vector<uint32_t> px(size_t(W) * size_t(H));
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const uint32_t c = v.pixels[size_t(y / 2) * size_t(v.pitch) + size_t(x / 2)];
                px[size_t(y) * size_t(W) + size_t(x)] = 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
            }
        size_t len = 0;
        void* png = tdefl_write_image_to_png_file_in_memory_ex(px.data(), W, H, 4, &len, 6, MZ_FALSE);
        if (!png) return;
        if (FILE* fp = std::fopen((prefix + "_" + name + ".png").c_str(), "wb")) {
            std::fwrite(png, 1, len, fp);
            std::fclose(fp);
        }
        mz_free(png);
    };

    // ---- the wall slide and the wall jump: a wall of cement blocks right of him, 6 tiles high
    for (int on = 1; on >= 0; --on) {
        mask = on ? 0x0E : 0;
        const int wall_x = (base_x & ~15) + 32;
        place(wall_x - 14, ground_y - 80, 1);
        for (int r = 1; r <= 8; ++r) set_tile(wall_x, ground_y + 16 - r * 16, 0x130);
        int slow = 0, frames = 0;
        for (int k = 0; k < 14; ++k) {
            run(Right);
            if (k >= 6) ++frames, slow += fx(0x7D) >= 0 && fx(0x7D) <= 0x10;
            if (on && k == 11) shot("slide");
            if (verbose) std::printf("    slide k%d x %d y %d ys %d xs %d blocked %02X air %02X pose %02X\n", k, x16(0x94), x16(0x96), fx(0x7D), fx(0x7B), w[0x77], w[0x72], w[0x13E0]);
        }
        check(on ? "against a wall in the air: a slow slide" : "(off) no slide", on ? slow == frames : slow < frames, num("slow frames", slow));
        const int x0 = x16(0x94);
        run(Right | B);
        int up = 0;
        for (int k = 0; k < 12; ++k) {
            run(Right | B);
            up = std::max(up, -fx(0x7D));
            if (on && k == 3) shot("walljump");
            if (verbose) std::printf("    jump k%d x %d y %d ys %d xs %d dir %d\n", k, x16(0x94), x16(0x96), fx(0x7D), fx(0x7B), w[0x76]);
        }
        const bool away = x16(0x94) < x0 - 12;
        check(on ? "B against it: up and away from it" : "(off) B does nothing", on ? up > 0x30 && away : up == 0 && !away, num("up speed", up) + num("moved", x16(0x94) - x0));
    }
    // A spin jump (A) off the wall
    {
        mask = 0x0E;
        const int wall_x = (base_x & ~15) + 32;
        place(wall_x - 14, ground_y - 80, 1);
        for (int r = 1; r <= 8; ++r) set_tile(wall_x, ground_y + 16 - r * 16, 0x130);
        for (int k = 0; k < 14; ++k) run(Right);
        run(Right | A);
        run(Right);
        check("A against it: a spin jump off it", w[0x140D] == 1 && fx(0x7D) < 0, num("spin", w[0x140D]) + num("ys", fx(0x7D)));
    }

    // The screen's left edge isn't a wall
    {
        mask = 0x0E;
        const int cam = x16(0x1462);
        place(cam + 8, ground_y - 80, 1);
        int slow = 0;
        for (int k = 0; k < 14; ++k) {
            run(Left);
            if (k >= 8) slow += fx(0x7D) >= 0 && fx(0x7D) <= 0x10;
        }
        check("at the screen's left edge: no slide", slow == 0, num("slow frames", slow) + num("x on screen", x16(0x94) - cam));
    }

    // ---- the ground pound
    for (int on = 1; on >= 0; --on) {
        mask = on ? 0x0E : 0;
        place(base_x, ground_y - 96, 1);
        run(0);
        const int y0 = x16(0x96);
        run(Down);
        int hang = 0, fast = 0, thud = 0, landed = -1;
        for (int k = 0; k < 60; ++k) {
            run(0);
            if (k < 10) hang += std::abs(x16(0x96) - y0) <= 2;
            fast = std::max(fast, int(fx(0x7D)));
            thud |= w[0x1DFC] == 0x25;
            if (landed < 0 && w[0x72] == 0) landed = k;
            if (on && k == 5) shot("pound_hang");
            if (on && k == 18) shot("pound_fall");
            if (verbose) std::printf("    pound k%d y %d ys %d pose %02X air %02X sfx %02X\n", k, x16(0x96), fx(0x7D), w[0x13E0], w[0x72], w[0x1DFC]);
        }
        check(on ? "Down in the air: it hangs, then falls fast, with a thud" : "(off) Down in the air: a plain fall", on ? hang >= 9 && fast >= 0x50 && thud : hang < 9 && fast < 0x50,
              num("hang", hang) + num("fastest", fast) + num("thud", thud));
    }
    // ... onto a turn block: big Mario breaks it and goes on, small Mario stops on it
    for (int big = 1; big >= 0; --big) {
        mask = 0x0E;
        place(base_x, ground_y - 112, big);
        const int bx = base_x + 8, by = ground_y - 16;
        set_tile(bx, by, 0x11E);
        run(Down);
        for (int k = 0; k < 70; ++k) run(0);
        const bool broken = tile(bx, by) != 0x11E;
        check(big ? "big, onto a turn block: breaks it" : "small, onto a turn block: stands on it", big ? broken : !broken, num("tile", tile(bx, by)));
    }
    // ... onto a ? block: it's hit (it becomes a used block), as from below
    for (int on = 1; on >= 0; --on) {
        mask = on ? 0x0E : 0;
        place(base_x, ground_y - 112, 0);
        const int bx = base_x + 8, by = ground_y - 16;
        set_tile(bx, by, 0x11F);
        if (on) run(Down);
        for (int k = 0; k < 70; ++k) run(k < 3 && !on ? Down : 0);
        const bool hit = tile(bx, by) != 0x11F;
        check(on ? "onto a ? block: hit" : "(off) onto a ? block: nothing", on ? hit : !hit, num("tile", tile(bx, by)));
    }
    // ... riding Yoshi: the same drop and thud
    {
        mask = 0x0E;
        place(base_x, ground_y - 96, 1);
        w[0x187A] = 1;
        run(0);
        const int y0 = x16(0x96);
        run(Down);
        int hang = 0, fast = 0, thud = 0;
        for (int k = 0; k < 60; ++k) {
            w[0x187A] = 1;
            run(0);
            if (k < 10) hang += std::abs(x16(0x96) - y0) <= 2;
            fast = std::max(fast, int(fx(0x7D)));
            thud |= w[0x1DFC] == 0x25;
            if (verbose) std::printf("    yoshi k%d y %d ys %d air %02X yoshi %d spin %d\n", k, x16(0x96), fx(0x7D), w[0x72], w[0x187A], w[0x140D]);
        }
        check("on Yoshi, Down in the air: it hangs, then falls fast", hang >= 9 && fast >= 0x50 && thud, num("hang", hang) + num("fastest", fast) + num("thud", thud));
    }
    // ---- Yoshi's flutter: holding jump as he starts to fall, a slow sink, then a lift a little
    // above where it started, with a soft flap now and then (SFX_SWIM); then the game's gravity
    for (int on = 1; on >= 0; --on) {
        mask = uint8_t(on ? 0x8E : 0x0E);
        place(base_x, ground_y - 112, 1);
        w[0x187A] = 1;
        const int y0 = x16(0x96);
        int sank = 0, top = y0 + 1000, flaps = 0, at60 = 0;
        for (int k = 0; k < 70; ++k) {
            w[0x187A] = 1;
            run(B);
            const int y = x16(0x96);
            if (k == 11) sank = y - y0;
            if (k > 11) top = std::min(top, y);
            if (k == 60) at60 = y - y0;
            flaps += w[0x1DF9] == 0x0E;
            if (verbose) std::printf("    flutter k%d y %d ys %d air %02X t %d sfx %02X\n", k, y, fx(0x7D), w[0x72], w[0xC100 + 8], w[0x1DF9]);
        }
        check(on ? "on Yoshi, holding jump as he falls: sinks, then a lift" : "(off) on Yoshi, holding jump: a plain fall",
              on ? sank > 0 && sank <= 20 && top < y0 && flaps >= 3 && at60 > 0 : top > y0 && !flaps,
              num("sank", sank) + num("top above start", y0 - top) + num("flaps", flaps) + num("down at 60", at60));
    }
    // ... onto a Galoomba: it's spun away
    {
        mask = 0x0E;
        place(base_x, ground_y - 96, 1);
        w[0x9E] = 0x0F, w[0x14C8] = 1, w[0x161A] = 0xFF;  // a Galoomba (set up next frame)
        // Its tweaker bytes, as LoadTweakerBytes ($07F7A0) sets them from the ROM's tables.
        const int tweak[6][2] = {{0x1656, 0x07F26C}, {0x1662, 0x07F335}, {0x166E, 0x07F3FE}, {0x167A, 0x07F4C7}, {0x1686, 0x07F590}, {0x190F, 0x07F659}};
        for (const auto& t : tweak) w[t[0]] = smbg::rt816::peek(uint32_t(t[1] + 0x0F));
        w[0x15F6] = uint8_t(w[0x166E] & 0x0F);
        const int ex = base_x, ey = ground_y + 16;
        w[0xE4] = uint8_t(ex), w[0x14E0] = uint8_t(ex >> 8), w[0xD8] = uint8_t(ey), w[0x14D4] = uint8_t(ey >> 8);
        run(Down);
        int state = 0;
        for (int k = 0; k < 50; ++k) {
            run(0);
            if (k < 30) w[0xE4] = uint8_t(ex), w[0x14E0] = uint8_t(ex >> 8);
            if (w[0x14C8] != 8 && w[0x14C8] != 1 && !state) state = w[0x14C8];
            if (verbose) std::printf("    galoomba k%d state %d at %d,%d mario %d ys %d spin %d\n", k, w[0x14C8], w[0xE4] | w[0x14E0] << 8, w[0xD8] | w[0x14D4] << 8, x16(0x96), fx(0x7D), w[0x140D]);
        }
        check("onto a Galoomba: spun away", state == 4, num("its state", state));
    }

    // ---- step-down damage: fire and cape Mario hit by a Spiny
    for (int power : {3, 2})
        for (int on = 1; on >= 0; --on) {
            mask = on ? 0x0E : 0;
            place(base_x, ground_y, power);
            w[0x72] = 0;
            w[0x9E] = 0x13, w[0x14C8] = 1;  // a Spiny, on him
            for (int k = 0; k < 20; ++k) {
                const int ex = x16(0x94), ey = x16(0x96) + 16;
                w[0xE4] = uint8_t(ex), w[0x14E0] = uint8_t(ex >> 8), w[0xD8] = uint8_t(ey), w[0x14D4] = uint8_t(ey >> 8);
                run(0);
                if (w[0x1497] || w[0x71]) break;
            }
            const std::string what = std::string(power == 3 ? "fire" : "cape") + (on ? " Mario hit: big, flashing" : " Mario hit (off): small");
            check(what.c_str(), on ? w[0x19] == 1 && w[0x71] == 0 && w[0x1497] > 0 : w[0x71] == 1 && w[0x19] == 0, num("power-up", w[0x19]) + num("animation", w[0x71]) + num("flash", w[0x1497]));
        }
    // Big Mario hit: small, as ever
    {
        mask = 0x0E;
        place(base_x, ground_y, 1);
        w[0x72] = 0;
        w[0x9E] = 0x13, w[0x14C8] = 1;
        for (int k = 0; k < 20 && !w[0x71]; ++k) {
            const int ex = x16(0x94), ey = x16(0x96) + 16;
            w[0xE4] = uint8_t(ex), w[0x14E0] = uint8_t(ex >> 8), w[0xD8] = uint8_t(ey), w[0x14D4] = uint8_t(ey >> 8);
            run(0);
        }
        check("big Mario hit: small, as ever", w[0x71] == 1 && w[0x19] == 0, num("power-up", w[0x19]) + num("animation", w[0x71]));
    }
    std::printf("moves-smw: %s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}
