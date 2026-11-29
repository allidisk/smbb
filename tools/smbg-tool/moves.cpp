// Ability backports (M7b): checks of each move.
//
//   smbg-tool moves <smb1|smb2j> [--movie m] [--png prefix] [--verbose]
//       Sets up a spot for each move (blocks in the level's block buffer, an enemy, the player's
//       size) and plays it with the ability on and off. --movie (the Lost Levels): a recording
//       whose first 1450 frames lead into 1-1.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include "classic/abilities.hpp"
#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "classic/nes_carts.hpp"
#include "miniz.h"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;

int cmd_moves(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string game = argv[2];
    std::string movie;
    bool verbose = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--verbose") verbose = true;
    }
    const bool lost = game == "smb2j";
    if (!lost && game != "smb1") return 2;
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, lost ? smbg::GameId::LostLevels : smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "moves", true, &err);
    if (!core) {
        std::fprintf(stderr, "moves: %s\n", err.c_str());
        return 77;
    }
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    uint8_t mask = 0x3F;
    auto run = [&](uint16_t b) {
        core->set_buttons(uint16_t(b | mask << smbg::kAbilityShift));
        core->run_frame();
        core->audio().clear();
    };
    enum : uint16_t { A = 0x01, B = 0x02, Down = 0x20, Left = 0x40, Right = 0x80, Spin = smbg::kSpinButton };
    const int play = lost ? 4 : 3;
    if (lost) {
        smbg::Movie mv;
        if (!mv.load(movie, &err)) return 2;
        for (size_t f = 0; f < 1450 && f < mv.frames.size(); ++f) run(mv.frames[f].buttons);
    } else {
        for (int f = 0; f < 46; ++f) run(f >= 40 ? 0x08 : 0);
    }
    // 1-1 again, from its start.
    ram[0x0750] = lost ? 0x20 : 0x25, ram[0x0760] = 0, ram[0x075C] = 0, ram[0x075F] = 0;
    ram[0x0770] = 1, ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0, ram[0x075B] = 0, ram[0x0751] = 0, ram[0x0752] = 0;
    for (int f = 0; f < 400; ++f) run(0);
    if (ram[0x0770] != 1 || ram[0x0772] != play || ram[0x0E] != 8) {
        std::printf("moves %s: not in 1-1 (mode %d task %d routine %d)\n", game.c_str(), ram[0x0770], ram[0x0772], ram[0x0E]);
        return 1;
    }
    auto start = core->snapshot();
    auto* nes = core->nes_machine();
    auto& st = nes->ppu().ability;
    const uint8_t brick = lost ? 0x4F : 0x51, stone = lost ? 0x62 : 0x61;
    auto block = [&](int col, int row) -> uint8_t& { return ram[0x500 + ((col >> 4) & 1) * 0xD0 + row * 16 + (col & 15)]; };
    auto px = [&]() { return ram[0x6D] * 256 + ram[0x86]; };
    auto place = [&](int x, int y) {
        ram[0x6D] = uint8_t(x >> 8), ram[0x86] = uint8_t(x), ram[0xB5] = 1, ram[0xCE] = uint8_t(y);
        ram[0x1D] = 2, ram[0x9F] = 0, ram[0x57] = 0, ram[0x0433] = 0, ram[0x0709] = ram[0x070A] = 0x70;
    };
    // A clean spot: no enemies, flat ground (rows 11-12), nothing else.
    auto reset = [&](bool big, uint8_t m) {
        core->restore(*start);
        mask = m;
        for (int c = 0; c < 32; ++c)
            for (int r = 0; r < 13; ++r) block(c, r) = r >= 11 ? stone : 0;
        for (int i = 0; i < 6; ++i) ram[0x0F + i] = 0;
        ram[0x0754] = big ? 0 : 1, ram[0x0756] = big ? 1 : 0;
        place(100, 0xB0);
        for (int f = 0; f < 10; ++f) {
            run(0);
            for (int i = 0; i < 6; ++i) ram[0x0F + i] = 0;
        }
    };
    auto enemy = [&](int slot, uint8_t id, uint8_t state, int x, int y) {
        ram[0x0F + slot] = 1, ram[0x16 + slot] = id, ram[0x1E + slot] = state;
        ram[0x6E + slot] = uint8_t(x >> 8), ram[0x87 + slot] = uint8_t(x), ram[0xB6 + slot] = 1, ram[0xCF + slot] = uint8_t(y);
        ram[0x58 + slot] = 0, ram[0xA0 + slot] = 0, ram[0x46 + slot] = 2, ram[0x049A + slot] = 3, ram[0x0796 + slot] = 0x10;
    };
    int failed = 0;
    auto check = [&](const char* what, bool ok, const std::string& detail = {}) {
        std::printf("  %-58s %s  %s\n", what, ok ? "ok" : "FAILED", ok && !verbose ? "" : detail.c_str());
        failed += !ok;
    };
    auto num = [](const char* n, int v) { return std::string(n) + " " + std::to_string(v) + "  "; };

    // ---- spin jump
    int top[2] = {255, 255};
    for (int spin = 0; spin < 2; ++spin) {
        reset(false, 0x3F);
        bool spun = false;
        for (int f = 0; f < 80; ++f) {
            run(f >= 2 && f < 30 ? (spin ? Spin : A) : 0);
            top[spin] = std::min<int>(top[spin], ram[0xCE]);
            spun |= st.spin != 0;
        }
        if (spin) check("spin jump: spins, lands and stops spinning", spun && !st.spin && ram[0x1D] == 0);
        else check("a plain jump doesn't spin", !spun);
    }
    check("spin jump: as high as a jump", top[0] == top[1] && top[0] < 0x90, num("jump", top[0]) + num("spin", top[1]));
    reset(false, 0);
    int t = 255;
    for (int f = 0; f < 40; ++f) run(f >= 2 && f < 30 ? Spin : 0), t = std::min<int>(t, ram[0xCE]);
    check("spin button with the ability off: nothing", t == 0xB0, num("top", t));
    for (int on = 0; on < 2; ++on) {
        reset(true, on ? 0x3F : 0x3E);
        bool bounced = false, hurt = false, fell = false;
        for (int f = 0; f < 70; ++f) {
            if (f == 2) enemy(0, 0x12, 0, px(), 0xB8);
            if (f >= 2) ram[0x6E] = ram[0x6D], ram[0x87] = ram[0x86], ram[0x58] = 0;  // under the player
            if (f < 2 || ram[0xCE] < 0x80 || f < 12) ram[0x0F] = f >= 2 && ram[0x9F] < 0x80 && ram[0xCE] < 0x90 ? 1 : 0;
            if (f >= 2 && ram[0x9F] < 0x80 && ram[0x1D]) ram[0x0F] = 1, ram[0xCF] = 0xB8, ram[0x16] = 0x12;
            run(f >= 2 && f < 22 ? (on ? Spin : A) : 0);
            bounced |= fell && ram[0x9F] >= 0xF8;
            fell |= f > 10 && ram[0x1D] != 0 && ram[0x9F] < 0x80 && ram[0x9F] > 1;
            hurt |= ram[0x0756] == 0;
            if (bounced || hurt) break;
        }
        check(on ? "spin jump: bounces off a Spiny" : "a plain jump on a Spiny hurts", on ? bounced && !hurt : hurt, num("bounced", bounced) + num("hurt", hurt));
        if (on) check("... and the injury timer is as it was", ram[0x079E] == 0, num("timer", ram[0x079E]));
    }
    for (int big = 0; big < 2; ++big) {
        reset(big, 0x3F);
        const int col = (px() + 8) >> 4;
        for (int c = col - 2; c <= col + 2; ++c) block(c, 8) = brick;
        place(col * 16, 0x50);
        bool spun = false;
        for (int f = 0; f < 90; ++f) {
            if (f < 4) st.spin = 1;
            run(Spin);
            spun |= st.spin != 0;
        }
        const bool gone = block(col, 8) == 0;
        check(big ? "spin jump: breaks the brick below when big" : "... not when small", gone == (big != 0), num("brick", block(col, 8)) + num("y", ram[0xCE]));
    }

    // ---- wall jump
    for (int on = 0; on < 2; ++on) {
        for (int dir = 0; dir < 2; ++dir) {
            reset(false, on ? 0x3F : 0x3D);
            const int x0 = 100, wall_col = dir ? (x0 >> 4) - 3 : (x0 >> 4) + 3;
            for (int r = 1; r < 11; ++r) block(wall_col, r) = stone;
            place(dir ? wall_col * 16 + 20 : wall_col * 16 - 18, 0x50);
            const uint16_t toward = dir ? Left : Right;
            int fell = 0, slid = 0;
            for (int f = 0; f < (on ? 40 : 20); ++f) {
                const int y = ram[0xCE];
                run(toward);
                if (f >= (on ? 25 : 8) && f < (on ? 35 : 18)) fell += ram[0xCE] - y, slid += st.slide != 0;
            }
            const int x = px(), y = ram[0xCE];
            run(uint16_t(toward | A));
            int high = 255, far = 0;
            for (int f = 0; f < 30; ++f) {
                run(uint16_t(f < 8 ? A : 0));
                high = std::min<int>(high, ram[0xCE]);
                far = std::max(far, std::abs(px() - x));
            }
            const std::string d = num("fell", fell) + num("slid", slid) + num("up", y - high) + num("away", far);
            const char* side = dir ? " (left wall)" : " (right wall)";
            if (on) {
                check((std::string("wall slide: slow") + side).c_str(), slid == 10 && fell >= 8 && fell <= 16, d);
                check((std::string("wall jump: up and away") + side).c_str(), y - high >= 20 && far >= 24 && (dir ? px() > x : px() < x), d);
            } else {
                check((std::string("ability off: no slide, no jump") + side).c_str(), slid == 0 && fell >= 25 && high >= y, d);
            }
        }
    }
    reset(false, 0x3F);
    {  // a hidden block and the screen's left edge aren't walls
        block(9, 8) = 0x5F, block(9, 9) = 0x60;
        place(9 * 16 - 14, 0x90);
        int slid = 0;
        for (int f = 0; f < 12; ++f) run(Right), slid += st.slide != 0;
        place(2, 0x60);
        for (int f = 0; f < 20; ++f) run(Left), slid += st.slide != 0;
        check("no slide on hidden blocks or the screen's edge", slid == 0, num("slid", slid));
    }

    // ---- ground pound
    for (int big = 0; big < 2; ++big) {
        reset(big, 0x3F);
        const int col = (px() + 8) >> 4;
        for (int c = col - 1; c <= col + 1; ++c) block(c, 7) = brick, block(c, 9) = brick;
        place(col * 16, 0x30);
        int hang = 0, landed = 0;
        for (int f = 0; f < 90; ++f) {
            const int y = ram[0xCE];
            run(f >= 3 && f < 60 ? Down : 0);
            hang += st.pound == 1 && ram[0xCE] - y <= 1;
            landed |= st.pound == 3;
        }
        const bool g7 = block(col, 7) == 0, g9 = block(col, 9) == 0;
        const std::string d = num("hang", hang) + num("brick 7", block(col, 7)) + num("brick 9", block(col, 9)) + num("y", ram[0xCE]);
        check(big ? "ground pound: hangs, breaks both bricks when big, lands" : "... lands on them when small", hang >= 8 && landed && g7 == (big != 0) && g9 == (big != 0), d);
        check("... and the player can walk after it", st.pound == 0 && ram[0x1D] == 0, num("pound", st.pound) + num("state", ram[0x1D]));
    }
    reset(false, 0x3B);
    place(100, 0x30);
    for (int f = 0; f < 10; ++f) run(f >= 3 ? Down : 0);
    check("ground pound off: nothing", st.pound == 0);

    // ---- step-down damage
    for (int on = 0; on < 2; ++on) {
        reset(true, on ? 0x3F : 0x37);
        ram[0x0756] = 2;
        enemy(0, 0x06, 0, px() + 4, 0xB8);
        for (int f = 0; f < 8; ++f) run(0);
        const uint8_t s = ram[0x0756], sz = ram[0x0754];
        for (int f = 0; f < 90; ++f) ram[0x0F] = 0, run(0);
        const std::string d = num("status", s) + num("size", sz) + num("later", ram[0x0756]) + num("routine", ram[0x0E]) + num("timer", ram[0x079E]);
        if (on) check("a hit: Fire to Big, still in control", s == 1 && ram[0x0756] == 1 && ram[0x0754] == 0 && ram[0x0E] == 8 && ram[0x079E] > 0, d);
        else check("ability off: Fire to small", s == 0 && ram[0x0754] == 1, d);
    }
    reset(true, 0x3F);
    enemy(0, 0x06, 0, px() + 4, 0xB8);
    for (int f = 0; f < 8; ++f) run(0);
    check("a hit: Big to small as before", ram[0x0756] == 0);

    // ---- carrying shells
    for (int on = 0; on < 2; ++on) {
        reset(false, on ? 0x3F : 0x1F);
        enemy(0, 0x00, 4, px() + 40, 0xB8);
        int near = 0;
        for (int f = 0; f < 70; ++f) {
            run(Right | B);
            if (f >= 40) near += std::abs(ram[0x6E] * 256 + ram[0x87] - px()) <= 16 && ram[0x0F] == 1 && !(ram[0x1E] & 0x80);
        }
        if (!on) {
            check("ability off: not carried", near == 0, num("near", near));
            continue;
        }
        check("carries a still shell while Run is held", near == 30 && st.carry == 1, num("near", near) + num("state", ram[0x1E]));
        bool dead = false;
        for (int f = 0; f < 30; ++f) run(0), dead |= ram[0x0E] != 8;
        const int d = ram[0x6E] * 256 + ram[0x87] - px();
        check("... and kicks it when Run is let go", !dead && st.carry == 0 && (ram[0x1E] & 0x80) && d > 30, num("dx", d) + num("state", ram[0x1E]) + num("dead", dead));
    }
    {  // a still shell touched without Run is kicked, as always
        reset(false, 0x3F);
        enemy(0, 0x00, 4, px() + 30, 0xB8);
        bool kicked = false;
        for (int f = 0; f < 60; ++f) run(Right), kicked |= (ram[0x1E] & 0x80) != 0;
        check("without Run: kicked as before", kicked && st.carry == 0);
    }

    // ---- checkpoint flag
    auto at_page = [&](uint8_t page) {
        core->restore(*start);
        mask = 0x3F;
        ram[0x0750] = lost ? 0x20 : 0x25;
        ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0, ram[0x075B] = page;
        for (int f = 0; f < 300; ++f) run(0);
    };
    const int page = lost ? 6 : 5;
    at_page(uint8_t(page - 1));
    ram[0x075B] = 0;
    bool unlit = false, lit = false;
    for (int f = 0; f < 600; ++f) {
        ram[0x079E] = 8;
        if (ram[0xCE] > 0xC8 || ram[0xB5] > 1 || f % 100 == 99) ram[0xCE] = 0x30, ram[0xB5] = 1, ram[0x9F] = 0;
        run(uint16_t(Right | B | (f % 40 < 24 ? A : 0)));
        if (verbose && f % 100 == 0) std::printf("    f %d: screen %d:%d player %d,%d routine %d area %02X level %d extras %d halfway %d\n", f, ram[0x071A], ram[0x071C], px(), ram[0xCE], ram[0x0E], ram[0x0750], ram[0x075C], cap.extra_count, ram[0x075B]);
        if (cap.extra_count) (cap.extra[0].dim ? unlit : lit) = true;
    }
    check("checkpoint flag: shown, and lights up when passed", unlit && lit, num("unlit", unlit) + num("lit", lit) + num("screen", ram[0x071A]));

    std::printf("moves %s: %s\n", game.c_str(), failed ? (std::to_string(failed) + " FAILED").c_str() : "all ok");
    return failed ? 1 : 0;
}

// smbg-tool pose-sheet <smb1> [--out dir] [--scale N]
//     Placeholder poses (app/poses.hpp) put together from the game's own sprites, for drawing over:
//     poses-placeholder.png (the size the game loads, never committed), the same enlarged with a
//     grid, and the game's own poses as a reference.
int cmd_pose_sheet(int argc, char** argv) {
    if (argc < 3 || std::string(argv[2]) != "smb1") return 2;
    fs::path out = "assets/backports/smb1";
    int scale = 8;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--scale" && i + 1 < argc) scale = std::atoi(argv[++i]);
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::nes::CartInfo cart;
    if (!smbg::make_nes_cart(roms, smbg::GameId::SMB1, cart, &err)) {
        std::fprintf(stderr, "pose-sheet: %s\n", err.c_str());
        return 77;
    }
    using Cell = std::array<uint8_t, 16 * 32>;  // colours 0-3
    // A frame of PlayerGraphicsTable ($EE17): 8 tiles, 2 across and 4 down. Some use one tile for
    // both halves, the right one flipped (as the game does).
    auto frame = [&](int offset) {
        Cell c{};
        const uint8_t* t = &cart.prg[0x6E17 + size_t(offset)];
        for (int k = 0; k < 8; ++k) {
            if (t[k] == 0xFC) continue;
            const bool flip = (k & 1) && t[k] == t[k - 1];
            for (int y = 0; y < 8; ++y)
                for (int x = 0; x < 8; ++x) {
                    const size_t at = size_t(t[k]) * 16 + size_t(y);
                    const int bit = flip ? x : 7 - x;
                    c[size_t(((k >> 1) * 8 + y) * 16 + (k & 1) * 8 + x)] = uint8_t(((cart.chr[at] >> bit) & 1) | (((cart.chr[at + 8] >> bit) & 1) << 1));
                }
        }
        return c;
    };
    auto mirrored = [](const Cell& s, bool right) {  // both halves from one
        Cell c{};
        for (int y = 0; y < 32; ++y)
            for (int x = 0; x < 8; ++x) {
                const uint8_t v = s[size_t(y * 16 + (right ? 8 + x : x))];
                c[size_t(y * 16 + x)] = c[size_t(y * 16 + 15 - x)] = v;
            }
        return c;
    };
    auto back_of = [](Cell c, int top, int bottom) {  // hair where the face is
        for (int y = top; y < bottom; ++y)
            for (int x = 0; x < 16; ++x)
                if (c[size_t(y * 16 + x)] == 2) c[size_t(y * 16 + x)] = 3;
        return c;
    };
    auto squashed = [](const Cell& s) {  // shorter: without some of the legs' lines
        Cell c{};
        int to = 31;
        for (int y = 31; y >= 16; --y) {
            if (y == 27 || y == 28 || y == 29) continue;
            for (int x = 0; x < 16; ++x) c[size_t(to * 16 + x)] = s[size_t(y * 16 + x)];
            --to;
        }
        return c;
    };
    // PlayerGfxTblOffsets ($EE07): big jump, swim, stand, skid, walk, climb, crouch, throw; small the same.
    const uint8_t* ofs = &cart.prg[0x6E07];
    const Cell big_stand = frame(ofs[2]), big_skid = frame(ofs[3]), big_crouch = frame(ofs[6]), big_walk = frame(ofs[4]);
    const Cell small_stand = frame(ofs[10]), small_skid = frame(ofs[11]), small_walk = frame(ofs[12]);
    const Cell cells[2][5] = {
        {mirrored(big_stand, false), back_of(mirrored(big_stand, false), 4, 12), big_skid, big_crouch, big_walk},
        {frame(ofs[14]), back_of(mirrored(small_stand, false), 18, 24), small_skid, squashed(small_stand), small_walk},
    };
    const uint8_t colours[4] = {0, 0x16, 0x27, 0x18};
    auto rgba = [&](uint8_t v) { return v ? (smbg::nes::palette_rgba()[colours[v]] | 0xFF000000u) : 0u; };
    std::error_code ec;
    fs::create_directories(out, ec);
    auto write = [&](const fs::path& p, const std::vector<uint32_t>& px, int w, int h) {
        size_t len = 0;
        void* png = tdefl_write_image_to_png_file_in_memory_ex(px.data(), w, h, 4, &len, 6, MZ_FALSE);
        FILE* f = png ? _wfopen(p.wstring().c_str(), L"wb") : nullptr;
        const bool ok = f && std::fwrite(png, 1, len, f) == len;
        if (f) std::fclose(f);
        mz_free(png);
        std::printf("%s%s\n", p.string().c_str(), ok ? "" : ": could not write");
        return ok;
    };
    auto sheet = [&](const std::vector<std::vector<Cell>>& rows, int k, bool grid) {
        const int cols = int(rows[0].size()), W = cols * 16 * k, H = int(rows.size()) * 32 * k;
        std::vector<uint32_t> px(size_t(W * H), 0);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                const int cx = x / k, cy = y / k;
                uint32_t v = rgba(rows[size_t(cy / 32)][size_t(cx / 16)][size_t((cy % 32) * 16 + cx % 16)]);
                if (grid && !v) v = ((cx ^ cy) & 1) ? 0xFFE8E8E8u : 0xFFF8F8F8u;
                if (grid && (x % (16 * k) == 0 || y % (32 * k) == 0)) v = 0xFF808080u;
                px[size_t(y * W + x)] = v;
            }
        return px;
    };
    const std::vector<std::vector<Cell>> poses{{std::begin(cells[0]), std::end(cells[0])}, {std::begin(cells[1]), std::end(cells[1])}};
    std::vector<std::vector<Cell>> own(2);
    for (int size = 0; size < 2; ++size)
        for (int k : {2, 4, 0, 3, 6, 5, 7}) own[size_t(size)].push_back(frame(ofs[size * 8 + k]));
    bool ok = write(out / "poses-placeholder.png", sheet(poses, 1, false), 80, 64);
    ok &= write(out / "poses-placeholder-large.png", sheet(poses, scale, true), 80 * scale, 64 * scale);
    ok &= write(out / "poses-placeholder-reference.png", sheet(own, scale, true), int(own[0].size()) * 16 * scale, 64 * scale);
    return ok ? 0 : 1;
}
