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
#include "classic/music_player.hpp"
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
    int heard = 0;  // the sounds from outside the game that started (from the state before they're taken)
    auto run = [&](uint16_t b) {
        core->set_buttons(uint16_t(b | mask << smbg::kAbilityShift));
        core->run_frame();
        heard = core->nes_machine()->ppu().ability.sfx_done;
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
    for (int waits = 0; waits < 2; ++waits) {  // 1-2's warp zone, opened but not loaded: no digging into it
        reset(true, 0x7F);
        ram[0x06D6] = waits ? 1 : 4;
        const int col = (px() + 8) >> 4;
        for (int c = col - 1; c <= col + 1; ++c) block(c, 7) = brick;
        place(col * 16, 0x30);
        for (int f = 0; f < 60; ++f) run(f >= 3 && f < 10 ? Down : 0);
        check(waits ? "warp zone not loaded yet: its bricks hold" : "... once it is, they break", (block(col, 7) == 0) == !waits, num("brick", block(col, 7)));
    }
    if (!lost) {
        for (int on = 0; on < 2; ++on) {  // its pipe: World 4, 3 or 2 by where it is (the minus world's table: -1, 5, -1)
            reset(true, on ? 0x7F : 0);
            const int col = (px() + 8) >> 4;
            block(col, 10) = 0x10, block(col + 1, 10) = 0x11;
            place(col * 16 + 8, 0x98);
            for (int f = 0; f < 20; ++f) ram[0x06D6] = 1, run(0);
            for (int f = 0; f < 90 && ram[0x075F] == 0; ++f) run(Down);
            check(on ? "... a pipe in it leads to a world all the same" : "... (moves off: the minus table's, as ever)", ram[0x075F] == (on ? 2 : 4), num("world", ram[0x075F] + 1));
        }
    }
    reset(false, 0x3B);
    place(100, 0x30);
    for (int f = 0; f < 10; ++f) run(f >= 3 ? Down : 0);
    check("ground pound off: nothing", st.pound == 0);

    for (const char* name : {"spinjump_enemy", "checkpointflag"}) {
        const std::vector<float> snd = smbg::jukebox::sound_file({"smb1"}, name);
        float peak = 0;
        for (float v : snd) peak = std::max(peak, std::abs(v));
        if (!snd.empty()) check((std::string("sound file ") + name).c_str(), snd.size() > 2000 && peak > 0.1f && peak <= 0.5f, num("samples", int(snd.size())) + num("peak %", int(peak * 100)));
    }
    // ---- spinning onto enemies, and its own sound
    for (int kind = 0; kind < 4; ++kind) {
        // A Koopa; its shell; a Goomba; and (off) a plain stomp, which leaves the shell.
        reset(false, kind == 3 ? 0x3E : 0x3F);
        enemy(0, kind == 2 ? 0x06 : 0x00, kind == 1 ? 4 : 0, px() + 30, 0xB8);
        place(ram[0x6E] * 256 + ram[0x87], 0x60);
        if (kind != 3) st.spin = 1;
        bool puff = false, bounce = false, spinning = false;
        int sounds = 0;
        for (int f = 0; f < 50 && !bounce; ++f) {
            if (f < 3 && kind != 3) st.spin = 1;
            ram[0x6E] = ram[0x6D], ram[0x87] = ram[0x86], ram[0x58] = 0;
            run(0);
            puff |= st.clouds[0].age != 0;
            sounds |= heard;
            bounce = ram[0x9F] >= 0x80, spinning = st.spin;
        }
        const std::string d = num("flag", ram[0x0F]) + num("state", ram[0x1E]) + num("puff", puff) + num("bounce", bounce) + num("status", ram[0x0E]);
        static const char* const what[] = {"spin jump: a Koopa is gone, shell and all", "... its shell too", "... and a Goomba", "a plain stomp leaves the shell"};
        check(what[kind], kind == 3 ? ram[0x0F] == 1 && ram[0x1E] == 4 && bounce : ram[0x0F] == 0 && puff && bounce && spinning && ram[0x0E] == 8 && (sounds & 2 || !(st.own_sfx & 2)), d + num("sounds", sounds));
    }

    // ---- bouncing higher with the button held
    for (int spin = 0; spin < 2; ++spin) {
        int up[3] = {};
        for (int k = 0; k < 3; ++k) {  // let go; held; held with the ability off
            reset(false, k == 2 ? 0x3F : 0x7F);
            place(px(), 0x50);
            enemy(0, 0x06, 0, px(), 0xB8);
            if (spin) st.spin = 1;
            int from = 0, top = 255;
            for (int f = 0; f < 110; ++f) {
                if (spin && f < 3) st.spin = 1;
                if (!from) ram[0x6E] = ram[0x6D], ram[0x87] = ram[0x86], ram[0x58] = 0;
                run(uint16_t(f >= 4 && k ? (spin ? Spin : A) : 0));
                if (!from && f > 4 && ram[0x9F] >= 0x80) from = ram[0xCE];
                if (from) top = std::min<int>(top, ram[0xCE]);
            }
            up[k] = from ? from - top : -1;
        }
        const std::string d = num("let go", up[0]) + num("held", up[1]) + num("off", up[2]);
        if (spin) check("high bounce: a spin jump's, with the button held", up[1] >= 55 && up[0] >= 0 && up[0] < 12 && up[2] == up[0], d);
        else if (lost) check("... the Lost Levels' own stomps as they were", up[0] == up[1] && up[1] == up[2], d);
        else check("high bounce: a stomp's, with jump held", up[1] >= 55 && up[0] >= 14 && up[0] <= 18 && up[2] == up[0], d);
    }

    // ---- ground pound: blocks that hold something
    {
        const int list = lost ? 0x89C9 : 0xBDF8;
        const int table = nes->mapper()->cpu_read(uint16_t(list + 1), 0) | nes->mapper()->cpu_read(uint16_t(list + 2), 0) << 8;
        const uint8_t power = nes->mapper()->cpu_read(uint16_t(table), 0), coin = nes->mapper()->cpu_read(uint16_t(table + (lost ? 2 : 1)), 0), multi = lost ? 0x56 : 0x58;
        for (int big = 0; big < 2; ++big) {
            reset(big, 0x3F);
            const int col = (px() + 8) >> 4;
            block(col, 6) = coin;
            place(col * 16, 0x20);
            const int before = ram[0x075E];
            bool below = false;
            for (int f = 0; f < 70; ++f) {
                run(f >= 3 && f < 10 ? Down : 0);
                for (int i = 6; i < 9; ++i) below |= ram[0x2A + i] == 1 && ram[0xDB + i] > 6 * 16 + 48;
            }
            check(big ? "ground pound: a coin block's coin comes out below" : "... when small too", ram[0x075E] == before + 1 && below && block(col, 6) >= 0xC3 && ram[0xCE] <= 0x68,
                  num("coins", ram[0x075E] - before) + num("below", below) + num("block", block(col, 6)) + num("y", ram[0xCE]));
        }
        for (int hold = 0; hold < 2; ++hold) {
            reset(true, 0x3F);
            const int col = (px() + 8) >> 4;
            block(col, 6) = multi;
            place(col * 16, 0x20);
            const int before = ram[0x075E];
            for (int f = 0; f < 420; ++f) run(f >= 3 && f < (hold ? 420 : 10) ? Down : 0);
            const int got = (ram[0x075E] - before + 100) % 100;
            check(hold ? "... a many-coin brick: held, coin after coin, till it's empty" : "... let go: one coin", hold ? got >= 5 && block(col, 6) >= 0xC3 : got == 1, num("coins", got) + num("block", block(col, 6)));
            check("... and the player can walk after it", st.pound == 0, num("pound", st.pound));
        }
        for (int fire = 0; fire < 2; ++fire) {
            reset(fire, 0x3F);
            const int col = (px() + 8) >> 4;
            block(col, 5) = power;
            place(col * 16, 0x10);
            int top = 255, last = 0;
            bool out = false;
            for (int f = 0; f < 130; ++f) {
                run(f >= 3 && f < 10 ? Down : 0);
                if (verbose && f > 20 && f < 60) std::printf("   f %d y %d pound %d bump %d flag %d id %02X state %02X y %d x %d below %d block %02X\n", f, ram[0xCE], st.pound, st.bump, ram[0x14], ram[0x1B], ram[0x23], ram[0xD4], ram[0x8C], st.below, block(col, 5));
                if (ram[0x14] && ram[0x1B] == 0x2E) out = true, top = std::min<int>(top, ram[0xD4]), last = ram[0xD4];
            }
            check(fire ? "... and a flower falls to the ground" : "... a mushroom comes out below", out && top >= 5 * 16 + 40 && last >= 0xB7 && last <= 0xB8, num("out", out) + num("top", top) + num("last", last) + num("type", ram[0x39]));
        }
    }

    {
        const std::vector<float> snd = smbg::jukebox::smb3_sound(roms, 0x04F2, 0xB0);
        float peak = 0;
        for (float v : snd) peak = std::max(peak, std::abs(v));
        if (roms.get(smbg::GameId::SMB3)) check("the spin jump's sound (SMB3's)", snd.size() > 4000 && snd.size() < 48000 && peak > 0.02f, num("samples", int(snd.size())) + num("peak %", int(peak * 100)));
    }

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
    {  // carrying: which of the game's frames he's in (for the drawings)
        reset(false, 0x3F);
        enemy(0, 0x00, 4, px() + 30, 0xB8);
        auto alone = [&]() {
            for (int i = 1; i < 5; ++i) ram[0x0F + i] = 0;
        };
        int frames = 0;
        for (int f = 0; f < 60; ++f) {
            alone(), run(Right | B);
            if (nes->ppu().pose.id == 5) frames |= 1 << nes->ppu().pose.frame;
        }
        for (int f = 0; f < 60; ++f) alone(), run(B);
        check("carrying: the three walking frames, and standing", (frames & 0x0E) == 0x0E && nes->ppu().pose.id == 5 && nes->ppu().pose.frame == 0,
              num("frames", frames) + num("stood", nes->ppu().pose.frame) + num("pose", nes->ppu().pose.id));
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
    {  // starting there he can't be hurt for a while; at the level's own start he can
        int most[2] = {}, flashing[2] = {};
        for (int at = 0; at < 2; ++at) {
            core->restore(*start);
            mask = 0x3F;
            ram[0x0750] = lost ? 0x20 : 0x25;
            ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0, ram[0x075B] = uint8_t(at ? page - 1 : 0);
            for (int f = 0; f < 600; ++f) {
                run(0);
                if (ram[0x0E] == 8 && ram[0x079E]) ++flashing[at];
                if (ram[0x0E] == 8 && ram[0x079E] > most[at]) most[at] = ram[0x079E];
            }
        }
        check("starting at the checkpoint: can't be hurt for a while, then can", most[0] == 0 && most[1] == 8 && flashing[1] > 140 && flashing[1] < 190 && ram[0x079E] == 0,
              num("start", most[0]) + num("checkpoint", most[1]) + num("frames", flashing[1]));
    }
    at_page(uint8_t(page - 1));
    ram[0x075B] = 0;
    bool unlit = false, lit = false, sound = false;
    uint8_t last_fe = 0;
    for (int f = 0; f < 600; ++f) {
        ram[0x079E] = 8;
        if (ram[0xCE] > 0xC8 || ram[0xB5] > 1 || f % 100 == 99) ram[0xCE] = 0x30, ram[0xB5] = 1, ram[0x9F] = 0;
        run(uint16_t(Right | B | (f % 40 < 24 ? A : 0)));
        if (verbose && f % 100 == 0) std::printf("    f %d: screen %d:%d player %d,%d routine %d area %02X level %d extras %d halfway %d\n", f, ram[0x071A], ram[0x071C], px(), ram[0xCE], ram[0x0E], ram[0x0750], ram[0x075C], cap.extra_count, ram[0x075B]);
        const bool was_lit = lit;
        if (cap.extra_count) (cap.extra[0].dim ? unlit : lit) = true;
        if (lit && !was_lit) sound = (heard & 4) || ram[0xF2] == 0x20 || ram[0xFE] == 0x20 || last_fe == 0x20;  // (Square2SoundBuffer or the request)
        last_fe = ram[0xFE];
        sound |= lit && f < 600 && (heard & 4);
    }
    check("... with a sound", sound);
    check("checkpoint flag: shown, and lights up when passed", unlit && lit, num("unlit", unlit) + num("lit", lit) + num("screen", ram[0x071A]));

    std::printf("moves %s: %s\n", game.c_str(), failed ? (std::to_string(failed) + " FAILED").c_str() : "all ok");
    return failed ? 1 : 0;
}

bool write_wide_png(const std::string& p, const smbg::nes::FrameCapture& c);

// smbg-tool checkpoints3 [--png prefix] [--only N]
//     SMB3's midway flags: enters each one's level from the map, touches the flag, dies, and enters
//     again: does he start there, standing, with the right part of the level shown? And in 2-1:
//     cleared, the checkpoint is gone.
int cmd_checkpoints3(int argc, char** argv) {
    std::string prefix;
    int only = 0;
    for (int i = 2; i < argc; ++i) {
        if (std::string(argv[i]) == "--png" && i + 1 < argc) prefix = argv[++i];
        else if (std::string(argv[i]) == "--only" && i + 1 < argc) only = std::atoi(argv[++i]);
    }
    struct Level {
        const char* name;
        int world, sx, gx, gy, col, row;
        bool other;  // in another area than the level's first (or there's no straight way there, in 8-2): only coming back is tested
    };
    static constexpr Level levels[] = {
        {"2-1", 2, 0, 4, 6, 108, 26, false}, {"world 2 fortress", 2, 0, 8, 6, 82, 11, false}, {"quicksand", 2, 1, 0, 4, 100, 26, false}, {"pyramid", 2, 1, 4, 8, 4, 25, true},
        {"3-4", 3, 0, 12, 4, 93, 25, false}, {"4-3", 4, 1, 8, 4, 90, 21, true}, {"4-6", 4, 0, 12, 4, 100, 26, false}, {"4-6, through its doors", 4, 0, 12, 4, 100, 26, true},
        {"5-2", 5, 0, 4, 2, 145, 21, false}, {"6-4", 6, 1, 0, 8, 91, 24, false}, {"6-6", 6, 1, 4, 6, 151, 12, true}, {"6-8", 6, 1, 12, 6, 79, 25, false},
        {"6-10", 6, 2, 4, 8, 67, 26, false}, {"world 6 last fortress", 6, 2, 2, 6, 79, 25, false}, {"7-8", 7, 1, 10, 5, 99, 26, false}, {"8-1", 8, 2, 4, 7, 98, 26, false},
        {"8-2", 8, 2, 2, 9, 103, 25, true}, {"Bowser's castle", 8, 3, 12, 7, 70, 25, false}};
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    int failed = 0, number = 0;
    for (const Level& l : levels) {
        ++number;
        if (only && number != only) continue;
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "checkpoints3", true, &err);
        if (!core) return 77;
        smbg::nes::FrameCapture cap;
        core->set_frame_capture(&cap);
        core->set_widescreen(true);
        core->power();
        size_t size = 0;
        uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
        auto& st = core->nes_machine()->ppu().ability;
        auto run = [&](uint16_t b) {
            core->set_buttons(uint16_t(b | 0x7F << smbg::kAbilityShift));
            core->run_frame();
            core->audio().clear();
        };
        auto px = [&]() { return ram[0x75] * 256 + ram[0x90]; };
        auto py = [&]() { return int8_t(ram[0x87]) * 256 + ram[0xA2]; };
        for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0), ram[0x0727] = uint8_t(l.world - 1);
        auto map = core->snapshot();
        int flash = 0;  // how long he couldn't be hurt, at most
        auto enter = [&]() {
            ram[0x75] = uint8_t(l.gy * 16), ram[0x77] = uint8_t(l.sx), ram[0x79] = uint8_t(l.gx * 16);
            run(0);
            for (int f = 0; f < 4; ++f) run(0x01);
            for (int f = 0; f < 220 && ram[0x070A] == 0; ++f) run(0);
            flash = 0;
            for (int f = 0; f < 200; ++f) {
                run(0);
                flash = std::max(flash, int(ram[0x0552]));
                ram[0x0552] = std::max<uint8_t>(ram[0x0552], 0x20);
            }
            return ram[0x070A] != 0;
        };
        auto shot = [&](const char* what) {
            if (!prefix.empty()) write_wide_png(prefix + std::to_string(number) + what + ".png", cap);
        };
        std::string bad;
        auto need = [&](bool ok, const std::string& what) {
            if (!ok) bad += (bad.empty() ? "" : "; ") + what;
        };
        need(enter(), "level not entered");
        need(flash <= 0x20, "can't be hurt at the level's start");
        need(st.reached[0] == 0, "reached at once");
        if (!l.other) {
            const int x = l.col * 16 - 60, y = l.row * 16 - 60;  // beside it, then onto it
            auto put = [&](int at) { ram[0x75] = uint8_t(at >> 8), ram[0x90] = uint8_t(at), ram[0x87] = uint8_t(y >> 8), ram[0xA2] = uint8_t(y), ram[0xCF] = 0, ram[0xD8] = 1, ram[0x0552] = 0x20; };
            bool unlit = false, lit = false;
            // (The camera follows at its own speed.)
            for (int f = 0; f < 500; ++f) put(std::min(x, 40 + f * 6)), run(0x80);
            for (int f = 0; f < 3; ++f) put(x), run(0), unlit |= cap.extra_count >= 15 && cap.extra[0].flag && cap.extra[0].dim;
            for (int f = 0; f < 30; ++f) put(l.col * 16), run(0), lit |= cap.extra_count >= 15 && cap.extra[0].flag && !cap.extra[0].dim;
            shot("_touched");
            const int on = l.row * 16 - ram[0x0542] * 256 - ram[0x0543];  // (some are above what the camera shows yet)
            if (on > 0 && on < 200) need(unlit, "flag not shown before"), need(lit, "flag not up after");
            need(st.reached[0] == number, "not reached (" + std::to_string(st.reached[0]) + ", at " + std::to_string(px()) + "," + std::to_string(py()) + ")");
        }
        st.reached[0] = uint8_t(number);
        const int lives = ram[0x0736];
        ram[0x0552] = 0;
        for (int f = 0; f < 900 && ram[0x070A]; ++f) {  // out of time
            ram[0x05EE] = ram[0x05EF] = ram[0x05F0] = 0;
            run(0);
        }
        need(ram[0x070A] == 0, "didn't die");
        for (int f = 0; f < 300; ++f) run(0);
        need(ram[0x0736] == lives - 1, "lives " + std::to_string(lives) + " -> " + std::to_string(ram[0x0736]));
        need(st.reached[0] == number, "forgotten");
        const auto kept = st.reached;  // (he goes back to the map's start: from where he was, for the test)
        core->restore(*map);
        st.reached = kept;
        need(enter(), "not entered again");
        need(flash >= 160, "can be hurt at the checkpoint (" + std::to_string(flash) + ")");
        const int x0 = px(), y0 = py();
        need(std::abs(x0 - l.col * 16) <= 4, "starts at x " + std::to_string(x0)), need(std::abs(y0 - (l.row * 16 - 32)) <= 2, "at y " + std::to_string(y0) + " not " + std::to_string(l.row * 16 - 32));
        need(ram[0xD8] == 0, "in the air"), need(cap.bg.valid || l.col < 10, "picture not wide");
        need(cap.extra_count >= 15 && !cap.extra[0].dim, "flag not up");
        const int scroll = ram[0x12] * 256 + ram[0xFD];
        need(std::abs(scroll - std::max(0, l.col * 16 - 128)) < 24, "scroll " + std::to_string(scroll));
        shot("_start");
        if (bad.empty() && (number == 4 || number == 6 || number == 11)) {  // out through the pipe at the end
            const int pipe_x = number == 4 ? 125 * 16 + 8 : number == 6 ? 173 * 16 + 8 : 189 * 16 + 8, pipe_y = (number == 4 ? 13 : number == 6 ? 17 : 6) * 16;
            const uint16_t was = st.layout;
            int f = 0;
            for (; f < 900 && px() < pipe_x - 4 && st.layout == was; ++f) {  // (the camera follows)
                const int at = std::min(px() + 4, pipe_x);
                ram[0x75] = uint8_t(at >> 8), ram[0x90] = uint8_t(at), ram[0x87] = uint8_t((pipe_y + 2) >> 8), ram[0xA2] = uint8_t(pipe_y + 2), ram[0xCF] = 0, ram[0xD8] = 1, ram[0x0552] = 0x20;
                run(0x80);
            }
            for (f = 0; f < 600 && st.layout == was && ram[0x070A]; ++f) {
                if (!ram[0x0571]) ram[0x75] = uint8_t(pipe_x >> 8), ram[0x90] = uint8_t(pipe_x);
                ram[0x0552] = 0x20;
                run(uint16_t(0x10 | (f % 40 < 25 ? 0x01 : 0)));
            }
            for (f = 0; f < 200; ++f) ram[0x0552] = 0x20, run(0);
            need(st.layout != was && ram[0x070A], "the pipe out");
            need(ram[0xF1] == 0 && py() < 0x1B0 && px() > 16, "out of the pipe at " + std::to_string(px()) + "," + std::to_string(py()));
            char t[64];
            std::snprintf(t, sizeof t, "  (out to %04X at %d,%d)", st.layout, px(), py());
            std::puts(t);
            shot("_out");
        }
        std::printf("checkpoints3: %2d %-24s %s\n", number, l.name, bad.empty() ? "ok" : ("FAILED: " + bad).c_str());
        std::fflush(stdout);
        if (number == 1 && bad.empty()) {  // to the goal
            const int goal = 182 * 16;
            for (int f = 0; f < 600 && px() < goal; ++f) {
                const int at = std::min(px() + 4, goal);
                ram[0x75] = uint8_t(at >> 8), ram[0x90] = uint8_t(at), ram[0x87] = 1, ram[0xA2] = 0x30, ram[0xCF] = 0, ram[0xD8] = 1, ram[0x0552] = 0x20;
                run(0x80);
            }
            for (int f = 0; f < 1500 && ram[0x070A]; ++f) ram[0x0552] = 0x20, run(f % 60 < 20 ? 0x81 : 0x80);
            for (int f = 0; f < 200; ++f) run(0);
            const bool ok = ram[0x070A] == 0 && st.reached[0] == 0;
            std::printf("checkpoints3: cleared, it's gone: %s (map %d, reached %d)\n", ok ? "ok" : "FAILED", ram[0x070A] == 0, st.reached[0]);
            failed += !ok;
        }
        failed += !bad.empty();
    }
    return failed ? 1 : 0;
}

// smbg-tool moves3 [--png prefix] [--verbose]
//     SMB3's moves in 1-1, on a floor of our own in the level's tiles.
int cmd_moves3(int argc, char** argv) {
    bool verbose = false;
    std::string prefix;
    for (int i = 2; i < argc; ++i) {
        verbose |= std::string(argv[i]) == "--verbose";
        if (std::string(argv[i]) == "--png" && i + 1 < argc) prefix = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "moves3", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto* nes = core->nes_machine();
    auto& st = nes->ppu().ability;
    uint8_t mask = 0x7F;
    auto run = [&](uint16_t b) {
        core->set_buttons(uint16_t(b | mask << smbg::kAbilityShift));
        core->run_frame();
        core->audio().clear();
    };
    enum : uint16_t { A = 0x01, B = 0x02, Down = 0x20, Left = 0x40, Right = 0x80, Spin = smbg::kSpinButton };
    for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
    ram[0x75] = 0x20, ram[0x77] = 0, ram[0x79] = 0x40;  // 1-1's space
    run(0);
    for (int f = 0; f < 4; ++f) run(0x01);
    for (int f = 0; f < 330; ++f) run(0);
    if (ram[0x070A] == 0 || ram[0xD8]) {
        std::printf("moves3: not in 1-1 (tileset %d air %d)\n", ram[0x070A], ram[0xD8]);
        return 1;
    }
    auto m = [&]() { return nes->mapper(); };  // (a restore replaces it)
    auto tile = [&](int col, int row) { return m()->cpu_read(uint16_t(0x6000 + (col >> 4) * 0x1B0 + row * 16 + (col & 15)), 0); };
    auto put = [&](int col, int row, uint8_t t) { m()->cpu_write(uint16_t(0x6000 + (col >> 4) * 0x1B0 + row * 16 + (col & 15)), t); };
    auto py = [&]() { return int8_t(ram[0x87]) * 256 + ram[0xA2]; };
    auto px = [&]() { return ram[0x75] * 256 + ram[0x90]; };
    const int floor_row = (py() + 32) >> 4;
    const uint8_t blank = tile(3, floor_row - 6), ground = tile(px() >> 4, floor_row);
    const uint8_t stone = 0x79;
    if (verbose) std::printf("  Mario at %d,%d; floor row %d, ground tile %02X, blank %02X\n", px(), py(), floor_row, ground, blank);
    auto start = core->snapshot();
    auto place = [&](int x, int y) { ram[0x75] = uint8_t(x >> 8), ram[0x90] = uint8_t(x), ram[0x87] = uint8_t(y >> 8), ram[0xA2] = uint8_t(y), ram[0xD8] = 1, ram[0xCF] = 0, ram[0xBD] = 0; };
    const int ground_y = floor_row * 16 - 32;
    auto alone = [&]() {
        for (int i = 0; i < 5; ++i) ram[0x0661 + i] = 0;
    };
    auto reset = [&](int suit, uint8_t on) {
        core->restore(*start);
        mask = on;
        for (int c = 0; c < 32; ++c)
            for (int r = 4; r < floor_row; ++r) put(c, r, blank);
        ram[0xED] = uint8_t(suit);
        place(100, ground_y - 8);
        for (int f = 0; f < 12; ++f) alone(), run(0);
    };
    auto goomba = [&](uint8_t id, int x) {
        ram[0x0661] = 2, ram[0x0671] = id, ram[0x76] = uint8_t(x >> 8), ram[0x91] = uint8_t(x), ram[0x88] = uint8_t((ground_y + 16) >> 8), ram[0xA3] = uint8_t(ground_y + 16);
        ram[0xBE] = 0, ram[0xD0] = 0, ram[0x0520] = 0, ram[0x0651] = 0, ram[0x0659] = 0;
    };
    if (!prefix.empty()) {  // pictures of the poses, each suit (no checks)
        auto shot = [&](const std::string& name) {
            const auto v = core->video();
            size_t len = 0;
            void* png = tdefl_write_image_to_png_file_in_memory_ex(v.pixels, 256, 240, 4, &len, 6, MZ_FALSE);
            if (FILE* o = png ? std::fopen((prefix + name + ".png").c_str(), "wb") : nullptr) std::fwrite(png, 1, len, o), std::fclose(o);
            mz_free(png);
        };
        for (int suit : {0, 1, 2, 3, 5, 6}) {
            const std::string sz = "_" + std::to_string(suit);
            reset(suit, 0x7F);
            for (int f = 0, n = 0; f < 40 && n < 4; ++f) {
                alone(), run(f < 30 ? Spin : 0);
                if (st.spin && f > 8 && (f & 1) == 0) shot("_spin" + std::to_string(n++) + sz);
            }
            reset(suit, 0x7F);
            place(100, ground_y - 90);
            for (int f = 0; f < 24; ++f) alone(), run(f >= 3 ? Down : 0);
            shot("_pound" + sz);
            reset(suit, 0x7F);
            for (int r = 4; r < floor_row; ++r) put(10, r, stone);
            place(142, ground_y - 140);
            for (int f = 0; f < 30; ++f) alone(), run(Right);
            shot("_slide" + sz);
        }
        return 0;
    }
    int failed = 0;
    auto check = [&](const std::string& what, bool ok, const std::string& detail = {}) {
        std::printf("  %-58s %s  %s\n", what.c_str(), ok ? "ok" : "FAILED", ok && !verbose ? "" : detail.c_str());
        failed += !ok;
    };
    auto num = [](const char* n, int v) { return std::string(n) + " " + std::to_string(v) + "  "; };

    int top[2] = {9999, 9999};
    for (int spin = 0; spin < 2; ++spin) {
        reset(1, 0x7F);
        bool spun = false;
        for (int f = 0; f < 90; ++f) alone(), run(f >= 2 && f < 30 ? (spin ? Spin : A) : 0), top[spin] = std::min(top[spin], py()), spun |= st.spin != 0;
        check(spin ? "spin jump: spins, lands and stops" : "a plain jump doesn't spin", spin ? spun && !st.spin && ram[0xD8] == 0 : !spun, num("spun", spun) + num("air", ram[0xD8]));
    }
    check("spin jump: as high as a jump", top[0] == top[1] && top[0] < ground_y - 40, num("jump", top[0]) + num("spin", top[1]) + num("ground", ground_y));
    reset(1, 0);
    int t = 9999;
    for (int f = 0; f < 40; ++f) alone(), run(f >= 2 && f < 30 ? Spin : 0), t = std::min(t, py());
    check("spin button with the ability off: nothing", t >= ground_y - 1, num("top", t) + num("ground", ground_y));
    for (int kind = 0; kind < 4; ++kind) {  // Goomba, green Koopa, Spiny; a plain stomp on a Koopa
        static const uint8_t ids[] = {0x72, 0x6C, 0x71, 0x6C};
        reset(1, kind == 3 ? 0 : 0x7F);
        place(100, ground_y - 60);
        goomba(ids[kind], 100);
        bool bounce = false, cloud = false, hurt = false;
        int sounds = 0, state = 0;
        for (int f = 0; f < 60 && !bounce && !hurt; ++f) {
            if (kind != 3) st.spin = 1;
            for (int i = 1; i < 5; ++i) ram[0x0661 + i] = 0;
            if (ram[0x0661] == 2) ram[0x76] = ram[0x75], ram[0x91] = ram[0x90], ram[0xBE] = 0;
            run(0);
            bounce = f > 4 && ram[0xCF] >= 0x80, cloud |= st.clouds[0].age != 0, sounds |= st.sfx_done;
            hurt = ram[0xED] == 0 || ram[0xF1];
            state = ram[0x0661];
        }
        const std::string d = num("bounce", bounce) + num("cloud", cloud) + num("state", state) + num("hurt", hurt) + num("sounds", sounds);
        static const char* const what[] = {"spin jump: a Goomba is gone", "... a Koopa, shell and all", "... bounces off a Spiny, which stays", "a plain stomp leaves the shell"};
        check(what[kind], bounce && !hurt && (kind < 2 ? state == 0 && cloud : kind == 2 ? state == 2 && !cloud : state == 3 && !cloud), d);
    }
    reset(1, 0);  // off: a Spiny hurts
    place(100, ground_y - 60);
    goomba(0x71, 100);
    bool hurt = false;
    for (int f = 0; f < 60 && !hurt; ++f) ram[0x76] = ram[0x75], ram[0x91] = ram[0x90], run(0), hurt = ram[0xED] == 0;
    check("ability off: a Spiny hurts", hurt);
    for (int pound = 0; pound < 2; ++pound)
        for (int suit = 0; suit < 2; ++suit) {
            reset(suit, 0x7F);
            for (int c = 4; c < 10; ++c) put(c, floor_row - 5, 0x67);
            place(100, ground_y - 5 * 16 - 60);
            const int bricks = [&] { int k = 0; for (int c = 4; c < 10; ++c) k += tile(c, floor_row - 5) == 0x67; return k; }();
            for (int f = 0; f < 100; ++f) {
                alone();
                if (!pound && f < 30) st.spin = 1;
                run(uint16_t(pound ? (f >= 3 && f < 40 ? Down : 0) : Spin));
            }
            int left = 0;
            for (int c = 4; c < 10; ++c) left += tile(c, floor_row - 5) == 0x67;
            const bool broke = left < bricks;
            check(std::string(pound ? "ground pound" : "spin jump") + (suit ? ": breaks bricks below when big, goes through" : ": ... not when small"), broke == (suit == 1) && (suit ? py() >= ground_y - 8 : py() < ground_y - 60),
                  num("bricks", left) + num("y", py()) + num("ground", ground_y));
            if (pound) check("... and the player can walk after it", st.pound == 0, num("pound", st.pound));
        }
    reset(1, 0x7F & ~smbg::kGroundPound);
    place(100, ground_y - 80);
    for (int f = 0; f < 12; ++f) alone(), run(f >= 3 ? Down : 0);
    check("ground pound off: nothing", st.pound == 0);
    for (int hold = 0; hold < 2; ++hold) {  // a coin block from above
        reset(1, 0x7F);
        for (int c = 5; c < 9; ++c) put(c, floor_row - 5, 0x63);
        place(100, ground_y - 5 * 16 - 60);
        const int coins = m()->cpu_read(0x7DA2, 0);
        for (int f = 0; f < 100; ++f) alone(), run(f >= 3 && f < (hold ? 90 : 8) ? Down : 0);
        int left = 0;
        for (int c = 5; c < 9; ++c) left += tile(c, floor_row - 5) == 0x63;
        check(hold ? "... held" : "ground pound: a ? block is hit from above", left < 4, num("left", left) + num("coins", m()->cpu_read(0x7DA2, 0) - coins) + num("pound", st.pound));
    }
    for (int hold = 0; hold < 2; ++hold) {  // a many-coin brick
        reset(1, 0x7F);
        for (int c = 5; c < 9; ++c) put(c, floor_row - 5, 0x6D);
        place(100, ground_y - 5 * 16 - 60);
        const int coins = m()->cpu_read(0x7DA2, 0);
        for (int f = 0; f < 420; ++f) alone(), run(f >= 3 && f < (hold ? 400 : 8) ? Down : 0);
        const int got = m()->cpu_read(0x7DA2, 0) - coins;
        check(hold ? "... held: coin after coin" : "ground pound: a many-coin brick gives one", hold ? got >= 5 && st.pound == 0 : got == 1, num("coins", got) + num("pound", st.pound) + num("tile", tile(6, floor_row - 5)));
    }
    for (int leaf = 0; leaf < 2; ++leaf) {  // a power-up comes out below
        reset(leaf, 0x7F);
        for (int c = 5; c < 9; ++c) put(c, floor_row - 5, 0x60);
        place(100, ground_y - 5 * 16 - 60);
        int out = 0, low = 0, high = 9999;
        for (int f = 0; f < 110; ++f) {
            run(f >= 3 && f < 8 ? Down : 0);
            for (int i = 0; i < 8; ++i)
                if (ram[0x0661 + i] && (ram[0x0671 + i] == 0x0D || ram[0x0671 + i] == 0x19 || ram[0x0671 + i] == 0x0B)) {
                    const int y = int8_t(ram[0x88 + i]) * 256 + ram[0xA3 + i];
                    ++out, low = std::max(low, y), high = std::min(high, y);
                }
        }
        check(leaf ? "... big: a flower comes out" : "... small: a mushroom comes out below", out > 0 && (leaf || low > (floor_row - 5) * 16 + 8), num("frames", out) + num("highest", high) + num("lowest", low) + num("block", (floor_row - 5) * 16));
    }
    for (int on = 0; on < 2; ++on)
        for (int dir = 0; dir < 2; ++dir) {
            reset(1, on ? 0x7F : 0x7F & ~smbg::kWallJump);
            const int wall_col = dir ? 4 : 10;
            for (int r = 4; r < floor_row; ++r) put(wall_col, r, stone);
            place(dir ? wall_col * 16 + 18 : wall_col * 16 - 18, ground_y - 140);
            const uint16_t toward = dir ? Left : Right;
            int fell = 0, slid = 0, at = 0;
            for (int f = 0; f < 40; ++f) {
                const int y = py();
                alone(), run(toward);
                if (f >= 25 && f < 35) fell += py() - y, slid += st.slide != 0;
                at = px();
            }
            if (!on) {
                check(std::string("ability off: no slide") + (dir ? " (left)" : " (right)"), slid == 0 && fell > 15, num("fell", fell) + num("x", at));
                continue;
            }
            const int x = px(), y = py();
            run(uint16_t(toward | A));
            int high = 9999, far = 0;
            for (int f = 0; f < 30; ++f) alone(), run(uint16_t(f < 8 ? A : 0)), high = std::min(high, py()), far = std::max(far, std::abs(px() - x));
            check(std::string("wall slide and jump") + (dir ? " (left wall)" : " (right wall)"), slid == 10 && fell >= 8 && fell <= 14 && y - high >= 20 && far >= 24 && (dir ? px() > x : px() < x),
                  num("slid", slid) + num("fell", fell) + num("x", at) + num("up", y - high) + num("away", far));
        }
    std::printf("moves3: %s\n", failed ? (std::to_string(failed) + " FAILED").c_str() : "all ok");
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
    // Standing and the three walking frames, in the order the game plays them.
    const std::vector<std::vector<Cell>> walk{{big_stand, frame(ofs[4]), frame(ofs[4] + 8), frame(ofs[4] + 16)},
                                              {small_stand, frame(ofs[12]), frame(ofs[12] + 8), frame(ofs[12] + 16)}};
    write(out / "poses-placeholder-walk.png", sheet(walk, 1, false), 64, 64);
    write(out / "poses-placeholder-walk-large.png", sheet(walk, scale, true), 64 * scale, 64 * scale);
    bool ok = write(out / "poses-placeholder.png", sheet(poses, 1, false), 80, 64);
    ok &= write(out / "poses-placeholder-large.png", sheet(poses, scale, true), 80 * scale, 64 * scale);
    ok &= write(out / "poses-placeholder-reference.png", sheet(own, scale, true), int(own[0].size()) * 16 * scale, 64 * scale);
    return ok ? 0 : 1;
}
