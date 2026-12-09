// SMB2 (USA): what the ability backports could do to its levels (M7b, before they're built).
//
//   smbg-tool smb2-dump --out dir [--movie m]
//       Enters every area of every level (as wide-survey2 does) and writes its decoded tiles
//       (cartridge RAM $6000, 15 x 16 tiles a page) to dir/L<level>_A<area>.txt: a header line,
//       then one line of two-digit hex tile numbers per row.
//   smbg-tool smb2-area-shots --out dir, smbg-tool checkpoints-smb2: the midway flags (below).
//   smbg-tool smb2-jumps [--movie m]
//       Each character's jumps on a flat floor written into 1-1: standing, running, and charged
//       (ducking first); how high (px) and how far (px, until he's back down).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "miniz.h"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;

namespace {

struct Smb2 {
    std::unique_ptr<smbg::ClassicCore> core;
    uint8_t* ram = nullptr;
    std::unique_ptr<smbg::ClassicCore::Snapshot> start;
    struct Target {
        int level = 0, area = 0, page = 0;
    } target;

    bool open(const std::string& movie) {
        const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
        std::string err;
        core = smbg::make_classic_core(roms, smbg::GameId::SMB2USA, fs::temp_directory_path() / "SuperMarioBeginnings" / "smb2-routes", true, &err);
        if (!core) return false;
        core->power();
        size_t size = 0;
        ram = const_cast<uint8_t*>(core->system_ram(&size));
        smbg::Movie mv;
        if (!mv.load(movie, &err)) return false;
        for (size_t f = 0; f < 1250 && f < mv.frames.size(); ++f) run(mv.frames[f].buttons);  // into 1-1
        start = core->snapshot();
        // The game has just read its own area transition (F6A1's RTS): ours instead.
        core->nes_machine()->set_pc_hooks(
            {0xF6BF},
            [](void* ctx, smbg::nes::Nes& n, uint16_t pc) {
                const Target& t = *static_cast<const Target*>(ctx);
                if (n.mapper()->cpu_read(pc, 0) != 0x60 || n.mapper()->cpu_read(uint16_t(pc - 3), 0) != 0x8D) return;
                n.ram()[0x0531] = uint8_t(t.level), n.ram()[0x0532] = uint8_t(t.area), n.ram()[0x0533] = uint8_t(t.page);
                n.ram()[0x0534] = 0;
                n.ram()[0x0635] = uint8_t(t.level / 3);
            },
            &target);
        return true;
    }
    void run(uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    }
    uint8_t rd(int a) { return core->nes_machine()->mapper()->cpu_read(uint16_t(a), 0); }
    void wr(int a, int v) { core->nes_machine()->mapper()->cpu_write(uint16_t(a), uint8_t(v)); }
    // Into an area; false if the game went somewhere else.
    bool enter(int level, int area) {
        core->restore(*start);
        target = Target{level, area, 0};
        run(0);
        ram[0x0627] = 1;
        for (int wait = 0; wait < 60 && ram[0x0627]; ++wait) run(0);
        for (int f = 0; f < 120; ++f) run(0);
        return ram[0x0531] == level && ram[0x0532] == area;
    }
    int px() { return ram[0x14] * 256 + ram[0x28]; }
    int py() { return ram[0x1E] * 256 + ram[0x32]; }
};

}  // namespace


int cmd_smb2_dump(int argc, char** argv) {
    std::string out, movie = "tests/movies/smb2u_crowds.smbgmov";
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--movie" && i + 1 < argc) movie = argv[++i];
    }
    if (out.empty()) return 2;
    Smb2 g;
    if (!g.open(movie)) return 77;
    std::error_code ec;
    fs::create_directories(out, ec);
    std::set<uint64_t> seen;
    int written = 0;
    for (int level = 0; level < 20; ++level)
        for (int area = 0; area < 10; ++area) {
            if (!g.enter(level, area)) continue;
            const bool horiz = g.ram[0xEC] != 0;
            const int pages = g.ram[0x053F] + 1;
            if (pages < 1 || pages > 10) continue;
            uint64_t hash = horiz;
            for (int a = 0x6000; a < 0x6000 + pages * 0xF0; ++a) hash = hash * 1099511628211u + g.rd(a);
            if (!seen.insert(hash).second) continue;  // (many of the 10 areas are the same placeholder)
            char name[64];
            std::snprintf(name, sizeof name, "L%02d_A%d.txt", level, area);
            FILE* f = std::fopen((fs::path(out) / name).string().c_str(), "w");
            if (!f) return 1;
            std::fprintf(f, "level %d area %d world %d-%d horizontal %d pages %d start %d %d char %d\n", level, area, level / 3 + 1, level % 3 + 1, horiz, pages, g.px(), g.py(), g.ram[0x8F]);
            const int rows = horiz ? 15 : pages * 15, cols = horiz ? pages * 16 : 16;
            for (int r = 0; r < rows; ++r) {
                for (int c = 0; c < cols; ++c) {
                    const int page = horiz ? c / 16 : r / 15, rr = horiz ? r : r % 15, cc = c % 16;
                    std::fprintf(f, "%02X", g.rd(0x6000 + page * 0xF0 + rr * 16 + cc));
                }
                std::fputc('\n', f);
            }
            std::fclose(f);
            ++written;
            std::printf("%s: %s, %d pages, start %d,%d\n", name, horiz ? "horizontal" : "vertical", pages, g.px(), g.py());
        }
    std::printf("smb2-dump: %d areas\n", written);
    return written ? 0 : 1;
}

// smbg-tool smb2-area-shots --out dir [--min-pages n] [--only L:A] [--movie m]
//     Every area of at least n pages (default 7) as one picture: the game enters it at each page
//     in turn (as a door would) and the screens are put side by side (or one under another in a
//     vertical area). dir/L<level>_A<area>.png.
int cmd_smb2_area_shots(int argc, char** argv) {
    std::string out, movie = "tests/movies/smb2u_crowds.smbgmov";
    int min_pages = 7, only_l = -1, only_a = -1;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--out" && i + 1 < argc) out = argv[++i];
        else if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--min-pages" && i + 1 < argc) min_pages = std::atoi(argv[++i]);
        else if (a == "--only" && i + 1 < argc) std::sscanf(argv[++i], "%d:%d", &only_l, &only_a);
    }
    if (out.empty()) return 2;
    Smb2 g;
    if (!g.open(movie)) return 77;
    std::error_code ec;
    fs::create_directories(out, ec);
    std::set<uint64_t> seen;
    int written = 0;
    for (int level = 0; level < 20; ++level)
        for (int area = 0; area < 10; ++area) {
            if (only_l >= 0 && (level != only_l || area != only_a)) continue;
            if (!g.enter(level, area)) continue;
            const bool horiz = g.ram[0xEC] != 0;
            const int pages = g.ram[0x053F] + 1;
            if (pages < min_pages || pages > 10) continue;
            uint64_t hash = horiz;
            for (int a = 0x6000; a < 0x6000 + pages * 0xF0; ++a) hash = hash * 1099511628211u + g.rd(a);
            if (!seen.insert(hash).second) continue;
            const int w = horiz ? pages * 256 : 256, h = horiz ? 240 : pages * 240;
            std::vector<uint32_t> img(size_t(w) * h, 0xFF000000u);
            std::vector<uint32_t> px(256 * 240);
            for (int p = 0; p < pages; ++p) {
                g.core->restore(*g.start);
                g.target = {level, area, p};
                g.run(0);
                g.ram[0x0627] = 1;
                for (int wait = 0; wait < 60 && g.ram[0x0627]; ++wait) g.run(0);
                for (int f = 0; f < 90; ++f) g.run(0);
                g.core->nes_machine()->frame_rgba(px.data());
                const int ox = horiz ? p * 256 : 0, oy = horiz ? 0 : p * 240;
                for (int y = 0; y < 240; ++y)
                    for (int x = 0; x < 256; ++x) img[size_t(oy + y) * w + ox + x] = px[size_t(y) * 256 + x];
            }
            char name[64];
            std::snprintf(name, sizeof name, "L%02d_A%d.png", level, area);
            size_t len = 0;
            void* png = tdefl_write_image_to_png_file_in_memory_ex(img.data(), w, h, 4, &len, 6, MZ_FALSE);
            if (!png) return 1;
            FILE* f = std::fopen((fs::path(out) / name).string().c_str(), "wb");
            if (f) std::fwrite(png, 1, len, f), std::fclose(f);
            mz_free(png);
            ++written;
            std::printf("%s: world %d-%d, %s, %d pages\n", name, level / 3 + 1, level % 3 + 1, horiz ? "horizontal" : "vertical", pages);
        }
    std::printf("smb2-area-shots: %d areas\n", written);
    return written ? 0 : 1;
}

// smbg-tool checkpoints-smb2 [--movie m] [--verbose]
//     Each midway flag (abilities_smb2.cpp): the area is entered at the flag's screen, the player
//     put by the flag (it goes up), then a life is lost: he must start again beside it, standing,
//     flashing, and still be fine two seconds later. Once without touching it: the area's start.
int cmd_checkpoints_smb2(int argc, char** argv) {
    std::string movie = "tests/movies/smb2u_crowds.smbgmov";
    bool verbose = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--verbose") verbose = true;
    }
    Smb2 g;
    if (!g.open(movie)) return 77;
    const uint16_t bits = g.core->ability_bits(0x7F);
    auto run = [&](uint16_t b) { g.run(uint16_t(b | bits)); };
    struct Spot { int level, area, x, ground; const char* name; };
    // (as kSpots in abilities_smb2.cpp)
    const Spot spots[] = {
        {3, 0, 1124, 160, "2-1"}, {4, 1, 1608, 160, "2-2"}, {5, 1, 1184, 160, "2-3"}, {6, 5, 1320, 112, "3-1"},
        {7, 1, 1440, 208, "3-2"}, {8, 3, 128, 1584, "3-3 tower"}, {9, 0, 1336, 112, "4-1"}, {9, 1, 1120, 176, "4-1 second"},
        {10, 1, 1280, 144, "4-2 bridge"}, {10, 2, 1392, 144, "4-2 whales"}, {11, 1, 1400, 96, "4-3 hill"}, {11, 3, 96, 928, "4-3 tower"},
        {12, 1, 1272, 96, "5-1"}, {13, 1, 1340, 176, "5-2"}, {14, 1, 1480, 208, "5-3"}, {14, 4, 1392, 144, "5-3 dark"},
        {15, 0, 1296, 208, "6-1"}, {16, 1, 1288, 128, "6-2"}, {17, 2, 1200, 96, "6-3 cave"}, {17, 3, 40, 1424, "6-3 vines"},
        {18, 1, 1144, 176, "7-1"},
    };
    auto& ability = g.core->nes_machine()->ppu().ability;
    smbg::nes::FrameCapture cap;
    g.core->set_frame_capture(&cap);
    // Into the area at a page, as a door would.
    auto enter = [&](int level, int area, int page) {
        g.core->restore(*g.start);
        g.core->set_frame_capture(&cap);
        g.target = {level, area, page};
        run(0);
        g.ram[0x0627] = 1;
        for (int wait = 0; wait < 60 && g.ram[0x0627]; ++wait) run(0);
        for (int f = 0; f < 90; ++f) run(0);
        return g.ram[0x0531] == level && g.ram[0x0532] == area;
    };
    // A life lost (PlayerState 7, dying); back when he can move again. False if it never came.
    auto lose_life = [&](int& lives_before) {
        g.ram[0x04ED] = 3;
        lives_before = 3;
        g.ram[0x50] = 7;
        // (falls off the screen: a life is lost)
        bool down = false;
        uint8_t areas = 0;
        for (int f = 0; f < 900; ++f) {
            run(0);
            if (!down && g.ram[0x04ED] < lives_before) down = true, areas = g.ram[0x04AE];
            if (down && g.ram[0x04AE] != areas) {  // the area starts again (its objects): he moves soon
                for (int k = 0; k < 200 && g.ram[0x85] == 0; ++k) run(0);  // (flashing: placed)
                return true;
            }
        }
        return false;
    };
    int failures = 0;
    for (size_t i = 0; i < sizeof spots / sizeof spots[0]; ++i) {
        const Spot& s = spots[i];
        const bool horizontal_guess = s.ground < 240;
        const int page = horizontal_guess ? s.x >> 8 : std::max(0, (s.ground - 32) / 240);
        std::string why;
        // Drawn (an extra of 15 parts), and whether it's up.
        auto flag = [&]() { return cap.extra_count >= 15 && cap.extra[0].flag ? (cap.extra[0].dim ? 1 : 2) : 0; };
        if (!enter(s.level, s.area, page)) why = "not entered";
        else if (flag() == 0) why = "the flag isn't shown";  // (down; up if he landed on it)
        if (why.empty()) {  // by the flag, dropped onto the ground
            const int x = s.x - 8, y = s.ground - 48;
            g.ram[0x14] = uint8_t(x >> 8), g.ram[0x28] = uint8_t(x), g.ram[0x1E] = uint8_t(y >> 8), g.ram[0x32] = uint8_t(y);
            g.ram[0x3C] = g.ram[0x46] = 0, g.ram[0x99] = 1;
            for (int f = 0; f < 40; ++f) run(0);
            if (ability.reached[0] != i + 1) why = "the flag didn't go up (reached " + std::to_string(ability.reached[0]) + ", at " + std::to_string(g.px()) + "," + std::to_string(g.py()) + ")";
        }
        int lives = 0, flash = 0;
        if (why.empty() && !lose_life(lives)) why = "no new life";
        if (why.empty()) {
            flash = g.ram[0x85];
            const int dx = g.px() + 8 - s.x, feet = g.py() + 32;
            if (g.ram[0x0531] != s.level || g.ram[0x0532] != s.area) why = "another area";
            else if (std::abs(dx) > 40) why = "started " + std::to_string(dx) + " px from the flag";
            else if (flash == 0) why = "not flashing";
            else if (flag() != 2) why = "the flag isn't shown up (" + std::to_string(flag()) + ")";
            else if (((cap.extra[0].x - (s.x - 4 - (horizontal_guess ? smbg::nes::line_scroll(cap, 100).x : 0))) & 255) != 0)  // (as the picture is scrolled)
                why = "the flag is drawn at " + std::to_string(cap.extra[0].x);
        }
        if (why.empty()) {
            for (int f = 0; f < 120; ++f) run(0);
            const int feet = g.py() + 32;
            if (g.ram[0x50] != 0 || g.ram[0x04ED] != lives - 1) why = "lost again";
            else if (g.ram[0x99] || std::abs(feet - s.ground) > 2) why = "not standing on the ground (feet " + std::to_string(feet) + ")";
            // (Not where he started, necessarily: 6-3's cloud has a shyguy that pushes him while he flashes.)
        }
        if (verbose || !why.empty())
            std::printf("  %-12s %s  x %d y %d flash %d\n", s.name, why.empty() ? "ok" : ("FAILED: " + why).c_str(), g.px(), g.py(), flash);
        failures += !why.empty();
    }
    // Not touched: the area's own start (2-1, entered at its start).
    {
        int lives = 0;
        std::string why;
        if (!enter(3, 0, 0)) why = "not entered";
        else if (!lose_life(lives)) why = "no new life";
        else if (g.px() > 200) why = "started at " + std::to_string(g.px());
        if (verbose || !why.empty()) std::printf("  %-12s %s  x %d\n", "untouched", why.empty() ? "ok" : ("FAILED: " + why).c_str(), g.px());
        failures += !why.empty();
    }
    std::printf("checkpoints-smb2: %d flags, %d failed\n", int(sizeof spots / sizeof spots[0]), failures);
    return failures ? 1 : 0;
}

int cmd_smb2_jumps(int argc, char** argv) {
    std::string movie = "tests/movies/smb2u_crowds.smbgmov";
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--movie" && i + 1 < argc) movie = argv[++i];
    Smb2 g;
    if (!g.open(movie)) return 77;
    if (!g.enter(0, 2)) return 1;
    auto base = g.core->snapshot();
    const bool horiz = g.ram[0xEC] != 0;
    const int pages = g.ram[0x053F] + 1;
    std::printf("smb2-jumps: 1-1 area 2 is %s, %d pages\n", horiz ? "horizontal" : "vertical", pages);
    static const char* names[4] = {"Mario", "Peach", "Toad", "Luigi"};
    enum : uint16_t { A = 0x01, B = 0x02, Down = 0x20, Left = 0x40, Right = 0x80 };
    for (int who = 0; who < 4; ++who)
        for (int kind = 0; kind < 3; ++kind) {
            g.core->restore(*base);
            // A floor: everything sky, the last two rows of each page solid.
            for (int p = 0; p < pages; ++p)
                for (int r = 0; r < 15; ++r)
                    for (int c = 0; c < 16; ++c) {
                        const int a = horiz ? 0x6000 + p * 0xF0 + r * 16 + c : 0x6000 + p * 0xF0 + r * 16 + c;
                        const bool floor = horiz ? r >= 13 : (p == pages - 1 && r >= 13);
                        g.wr(a, floor ? 0x19 : 0x40);
                    }
            g.ram[0x8F] = uint8_t(who);
            // Their stats (CharacterStatsRAM $0546, 23 bytes; the game copies them from its
            // CharacterStats table, PRG A/B, when the character is chosen): from the 7th, jump
            // speeds (still, still carrying, charged, charged carrying, running, running
            // carrying, quicksand), float time, gravity without and with the jump button.
            static const uint8_t kJump[4][10] = {
                {0xB0, 0xB0, 0x98, 0x98, 0xA6, 0xAA, 0xE0, 0x00, 0x07, 0x04},  // Mario
                {0xB3, 0xB3, 0x98, 0x98, 0xAC, 0xB3, 0xE0, 0x3C, 0x07, 0x04},  // Peach
                {0xB2, 0xB2, 0x98, 0x98, 0xAD, 0xAD, 0xE0, 0x00, 0x07, 0x04},  // Toad
                {0xD6, 0xD6, 0xC9, 0xC9, 0xD0, 0xD4, 0xE0, 0x00, 0x02, 0x01},  // Luigi
            };
            for (int i = 0; i < 10; ++i) g.ram[0x054C + i] = kJump[who][i];
            g.ram[0x04C2] = 0x1F;  // 2 hearts: big
            const int x0 = horiz ? 40 : 40, floor_y = horiz ? 13 * 16 : ((pages - 1) * 15 + 13) * 16;
            g.ram[0x14] = uint8_t(x0 >> 8), g.ram[0x28] = uint8_t(x0);
            g.ram[0x1E] = uint8_t((floor_y - 32) >> 8), g.ram[0x32] = uint8_t(floor_y - 32);
            for (int f = 0; f < 40; ++f) g.run(0);
            // Running start (or ducking to charge).
            if (kind == 1)
                for (int f = 0; f < 30; ++f) g.ram[0x3C] = 0x18, g.run(Right);  // (B would pick things up)
            if (kind == 2)
                for (int f = 0; f < 70; ++f) g.run(Down);
            const int y0 = g.py(), xs = g.px();
            int top = y0, f = 0, landed = -1;
            for (; f < 200; ++f) {
                if (kind == 1 && f < 2) g.ram[0x3C] = 0x18;
                g.run(uint16_t(A | (kind == 1 ? B | Right : kind == 2 ? 0 : 0)));
                top = std::min(top, g.py());
                if (std::getenv("SMBG_DBG")) std::printf("    f%d x %d y %d air %d state %d\n", f, g.px(), g.py(), g.ram[0x99], g.ram[0x50]);
                if (f > 4 && !g.ram[0x99]) {
                    landed = f;
                    break;
                }
            }
            std::printf("  %-6s %-9s up %3d px (%.1f tiles)  across %4d px  in the air %d frames\n", names[who], kind == 0 ? "standing" : kind == 1 ? "running" : "charged", y0 - top,
                        (y0 - top) / 16.0, g.px() - xs, landed);
        }
    return 0;
}

// (exploring) the objects alive in each area of the first levels.
int cmd_smb2_objects(int argc, char** argv) {
    std::string movie = "tests/movies/smb2u_crowds.smbgmov";
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--movie" && i + 1 < argc) movie = argv[++i];
    Smb2 g;
    if (!g.open(movie)) return 77;
    for (int level = 0; level < 6; ++level)
        for (int area = 0; area < 5; ++area) {
            if (!g.enter(level, area)) continue;
            std::printf("level %d area %d %s:", level, area, g.ram[0xEC] ? "horizontal" : "vertical");
            for (int i = 0; i < 9; ++i)
                if (g.ram[0x51 + i]) std::printf(" [%d] type %02X state %d x %d y %d", i, g.ram[0x90 + i], g.ram[0x51 + i], g.ram[0x15 + i] * 256 + g.ram[0x29 + i], g.ram[0x1F + i] * 256 + g.ram[0x33 + i]);
            std::printf("  player %d %d\n", g.px(), g.py());
        }
    return 0;
}

// A coin pulled from the grass in Subspace just as Subspace ends (classic/fixes.hpp): the game
// carries a held object over into the area it goes back to, and a coin is held while it's being
// pulled; one flying off is lost. In an area of 1-1 with grass written along the ground, a potion
// is pulled and thrown and its door taken; in Subspace, Subspace is made to end at each frame of
// a pull and the coin's flight.
//
//   smbg-tool smb2-subspace-coin [--movie m] [--no-fix]  (--no-fix: as the original game, classic/fixes.cpp off)
int cmd_smb2_subspace_coin(int argc, char** argv) {
    std::string movie = "tests/movies/smb2u_crowds.smbgmov";
    bool fix = true;
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (std::string(argv[i]) == "--no-fix") fix = false;
    Smb2 g;
    if (!g.open(movie)) return 77;
    if (!fix) g.core->nes_machine()->set_pc_hooks(smbg::nes::Nes::kHookFixes, {}, nullptr, nullptr);
    if (!g.enter(0, 2)) return 1;
    const bool horiz = g.ram[0xEC] != 0;
    auto set = [&](int col, int row, int t) {
        g.wr(horiz ? 0x6000 + (col >> 4) * 0xF0 + row * 16 + (col & 15) : 0x6000 + (row / 15) * 0xF0 + (row % 15) * 16 + col, t);
    };
    // Standing still on the ground first, with grass all along the ground (Subspace is this
    // screen, mirrored).
    for (int f = 0; f < 60 && g.ram[0x99]; ++f) g.run(0);
    for (int i = 0; i < 9; ++i) g.ram[0x51 + i] = 0;
    const int row = (g.py() + 16) >> 4;
    for (int c = 0; c < (g.ram[0x053F] + 1) * 16; ++c) set(c, row, 0x45);
    // A potion pulled from the grass where the player stands, thrown, and in through its door.
    set((g.px() + 8) >> 4, row, 0x49);
    for (int f = 0; f < 60; ++f) g.run(f < 2 ? 0x02 : 0);
    for (int f = 0; f < 90; ++f) g.run(f < 2 ? 0x02 : 0);
    int door = -1;
    for (int i = 0; i < 9; ++i)
        if (g.ram[0x51 + i] == 1 && g.ram[0x90 + i] == 0x3C) door = i;
    std::printf("  the door: slot %d\n", door);
    if (door < 0) return 1;
    const int door_x = g.ram[0x14 + door] * 256 + g.ram[0x28 + door];
    for (int f = 0; f < 240 && std::abs(g.px() - door_x) > 3; ++f) g.run(g.px() < door_x ? 0x80 : 0x40);
    for (int f = 0; f < 20; ++f) g.run(0);
    for (int f = 0; f < 240 && g.ram[0x0628] != 2; ++f) g.run(f < 4 ? 0x10 : 0);  // (Up)
    for (int f = 0; f < 120; ++f) g.run(0);
    std::printf("  in Subspace %d, player %d %d, its timer %d\n", g.ram[0x0628], g.px(), g.py(), g.ram[0x04B7]);
    if (g.ram[0x0628] != 2) return 1;
    auto base = g.core->snapshot();
    int carried = 0, lost = 0, left = 0, leads = 0;
    for (int lead = 1; lead <= 48; ++lead) {
        g.core->restore(*base);
        g.ram[0x0621] = 0;  // (first visit: the coin counts)
        const int coins = g.ram[0x062B];
        int over = 0, coin_seen = 0;
        for (int f = 0; f < 300; ++f) {
            // Subspace ends `lead` frames after B is pressed (its timer counts down every 4th frame).
            g.ram[0x04B7] = f < lead - 4 ? 20 : g.ram[0x04B7] > 1 && f == lead - 4 ? 1 : g.ram[0x04B7];
            g.run(f < 4 ? 0x02 : 0);
            if (g.ram[0x04AF]) over = g.ram[0x04AF];
            // In the area afterwards: a coin about (frames).
            for (int i = 0; i < 9; ++i)
                if (!g.ram[0x0628] && g.ram[0x51 + i] == 1 && g.ram[0x90 + i] == 0x36) ++coin_seen;
        }
        ++leads;
        const int got = g.ram[0x062B] - coins;
        if (over == 0x36) ++carried;
        if (got < 1) ++lost;
        if (coin_seen) ++left;
        std::printf("  Subspace ends %2d frames into the pull: %s, coin %s afterwards (%d frames), %d coin%s for the slot machine\n", lead,
                    over == 0x36 ? "carried over" : "not carried over", coin_seen ? "in the area" : "not in the area", coin_seen, got, got == 1 ? "" : "s");
    }
    std::printf("smb2-subspace-coin%s: of %d, %d carried over, %d left a coin in the area, %d lost the coin\n", fix ? "" : " (no fix)", leads, carried, left, lost);
    return fix && (carried || left || lost) ? 1 : 0;
}

// SMB2's moves (abilities_smb2.cpp): each set up on a floor written into an area of 1-1 (and the
// vertical one for its side walls), played with the ability on and off.
//
//   smbg-tool moves-smb2 [--movie m] [--verbose]
int cmd_moves_smb2(int argc, char** argv) {
    std::string movie = "tests/movies/smb2u_crowds.smbgmov";
    bool verbose = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--verbose") verbose = true;
    }
    Smb2 g;
    if (!g.open(movie)) return 77;
    enum : uint16_t { A = 0x01, B = 0x02, Up = 0x10, Down = 0x20, Left = 0x40, Right = 0x80, Spin = 0x100 };
    uint8_t mask = 0;
    auto run = [&](uint16_t b) { g.run(uint16_t(b | (mask ? g.core->ability_bits(mask) : 0))); };
    int failures = 0, checks = 0;
    auto check = [&](const char* what, bool ok, const std::string& detail) {
        ++checks;
        if (!ok) ++failures;
        std::printf("  %-52s %s %s\n", what, ok ? "ok" : "FAILED", ok && !verbose ? "" : detail.c_str());
    };
    auto num = [](const char* k, int v) { return std::string(k) + " " + std::to_string(v) + " "; };
    auto yvel = [&]() { return int(int8_t(g.ram[0x46])); };
    // An area with only a floor (rows 13-14 solid ground), and tiles written into it.
    int pages = 0;
    bool horiz = true;
    auto set = [&](int col, int row, int t) {  // (level columns and rows)
        const int a = horiz ? 0x6000 + (col >> 4) * 0xF0 + row * 16 + (col & 15) : 0x6000 + (row / 15) * 0xF0 + (row % 15) * 16 + col;
        g.wr(a, t);
    };
    auto at = [&](int col, int row) {
        const int a = horiz ? 0x6000 + (col >> 4) * 0xF0 + row * 16 + (col & 15) : 0x6000 + (row / 15) * 0xF0 + (row % 15) * 16 + col;
        return int(g.rd(a));
    };
    auto area = [&](int level, int a) {
        if (!g.enter(level, a)) return false;
        horiz = g.ram[0xEC] != 0, pages = g.ram[0x053F] + 1;
        const int rows = horiz ? 15 : pages * 15, cols = horiz ? pages * 16 : 16;
        for (int r = 0; r < rows; ++r)
            for (int c = 0; c < cols; ++c) set(c, r, r >= rows - 2 ? 0x19 : 0x40);
        for (int i = 0; i < 9; ++i)
            if (g.ram[0x90 + i] != 0x01) g.ram[0x51 + i] = 0;  // (only the shyguys stay)
        return true;
    };
    auto place = [&](int x, int y) {
        g.ram[0x14] = uint8_t(x >> 8), g.ram[0x28] = uint8_t(x);
        g.ram[0x1E] = uint8_t(y >> 8), g.ram[0x32] = uint8_t(y);
        g.ram[0x3C] = g.ram[0x46] = 0;
    };
    auto out = [&](const char* tag, int k) {
        if (verbose) std::printf("    %s k%d x %d y %d yv %d air %d state %d\n", tag, k, g.px(), g.py(), yvel(), g.ram[0x99], g.ram[0x50]);
    };
    if (!area(0, 2)) return 1;
    auto base = g.core->snapshot();
    const int floor_y = 13 * 16;  // the floor's top
    // The shyguy used below: parked far off.
    int guy = -1;
    for (int i = 0; i < 9; ++i)
        if (g.ram[0x90 + i] == 0x01 && g.ram[0x51 + i] == 1) guy = i;
    if (guy < 0) {
        std::printf("moves-smb2: no shyguy in 1-1's area\n");
        return 1;
    }

    // ---- Spin jump: the spin button jumps
    for (int on = 1; on >= 0; --on) {
        g.core->restore(*base);
        mask = on ? 0x07 : 0;
        place(40, floor_y - 32);
        for (int k = 0; k < 20; ++k) run(0);
        int air = 0;
        for (int k = 0; k < 12; ++k) run(Spin), air |= g.ram[0x99], out("spin", k);
        check(on ? "the spin button: a jump" : "(off) the spin button: nothing", on ? air : !air, num("air", air));
    }
    // ... onto a shyguy: knocked away, and he bounces; (a plain jump) stood on. Onto an Ostro: stood on.
    for (int kind = 0; kind < 3; ++kind) {
        g.core->restore(*base);
        mask = kind == 1 ? 0 : 0x07;
        place(40, floor_y - 32);
        g.ram[0x90 + guy] = kind == 2 ? 0x08 : 0x01;
        for (int k = 0; k < 20; ++k) run(0);
        int stood = 0, bounced = 0, gone = 0, top = g.py();
        for (int k = 0; k < 70; ++k) {
            // The enemy waits off to the side, then is under him as he comes down.
            const bool under = k > 8;
            const int ex = under ? g.px() : g.px() + 64, ey = floor_y - 16;  // (off the screen it would be gone)
            if (g.ram[0x51 + guy] == 1 && !(g.ram[0x5B + guy] & 0x10)) {
                g.ram[0x15 + guy] = uint8_t(ex >> 8), g.ram[0x29 + guy] = uint8_t(ex);
                g.ram[0x1F + guy] = uint8_t(ey >> 8), g.ram[0x33 + guy] = uint8_t(ey);
                g.ram[0x3D + guy] = 0;
            }
            run(kind == 1 ? (k < 10 ? A : 0) : k < 10 ? Spin : 0);
            top = std::min(top, g.py());
            if (under && !g.ram[0x99] && g.py() + 28 <= ey + 2 && g.ram[0x51 + guy] == 1) stood = 1;  // (he stands 28 px above its top)
            if (under && yvel() < -8 && g.py() > top + 8) bounced = 1;
            gone |= g.ram[0x51 + guy] != 1 || (g.ram[0x5B + guy] & 0x10);
            out(kind == 0 ? "kill" : kind == 1 ? "stand" : "ostro", k);
        }
        if (kind == 0) check("spin onto a shyguy: knocked away, a bounce", gone && bounced && !stood, num("gone", gone) + num("bounced", bounced) + num("stood", stood));
        else if (kind == 1) check("(off) jumping onto a shyguy: stood on", stood && !gone, num("gone", gone) + num("stood", stood));
        else check("spin onto an Ostro: stood on (it's ridden)", stood && !gone, num("gone", gone) + num("stood", stood));
    }
    // ---- The charged jump (Down held until he flashes, then A, Down still held, or let go
    // first): as high with the moves on as off
    int charged[2][2] = {};
    for (int on = 1; on >= 0; --on)
        for (int keep = 0; keep < 2; ++keep) {
            g.core->restore(*base);
            mask = on ? 0x07 : 0;
            place(40, floor_y - 32);
            for (int k = 0; k < 20; ++k) run(0);
            for (int k = 0; k < 70; ++k) run(Down);
            const int y0 = g.py();
            int top = y0;
            for (int k = 0; k < 60; ++k) {
                run(uint16_t((k < 20 ? A : 0) | (keep ? Down : 0)));
                top = std::min(top, g.py());
                out(keep ? "charged-down" : "charged", k);
            }
            charged[on][keep] = y0 - top;
        }
    for (int keep = 0; keep < 2; ++keep)
        check(keep ? "charged jump, Down still held: as high as without the moves" : "charged jump: as high as without the moves",
              charged[1][keep] == charged[0][keep] && charged[0][keep] > 80, num("on", charged[1][keep]) + num("off", charged[0][keep]));

    // ---- Ground pound: Down in the air hangs, then a fast fall
    for (int on = 1; on >= 0; --on) {
        g.core->restore(*base);
        mask = on ? 0x07 : 0;
        place(40, 40);
        run(0);
        const int y0 = g.py();
        run(Down);
        int hang = 0, fastest = 0, landed = -1;
        for (int k = 0; k < 60; ++k) {
            run(0);
            if (k < 10) hang += std::abs(g.py() - y0) <= 2;
            fastest = std::max(fastest, yvel());
            if (landed < 0 && !g.ram[0x99]) landed = k;
            out("pound", k);
        }
        check(on ? "Down in the air: it hangs, then falls fast" : "(off) Down in the air: a plain fall", on ? hang >= 9 && fastest >= 0x48 && landed > 0 : hang < 5 && fastest < 0x40,
              num("hang", hang) + num("fastest", fastest) + num("landed", landed));
    }
    // ... onto sand: dug through to the floor
    for (int on = 1; on >= 0; --on) {
        g.core->restore(*base);
        mask = on ? 0x07 : 0;
        for (int r = 10; r <= 12; ++r) set(2, r, 0x93);
        place(32, 40);
        run(0);
        run(Down);
        for (int k = 0; k < 120; ++k) run(on ? 0 : Down), out("sand", k);
        int left = 0;
        for (int r = 10; r <= 12; ++r) left += at(2, r) == 0x93;
        check(on ? "onto sand: dug through to the floor" : "(off) onto sand: lands on it", on ? left == 0 && g.py() == floor_y - 32 : left == 3 && g.py() == 10 * 16 - 32,
              num("sand left", left) + num("y", g.py()));
    }
    // ---- Wall jump: falling, holding toward a wall: a slow slide; A: up and away
    for (int on = 1; on >= 0; --on) {
        g.core->restore(*base);
        mask = on ? 0x07 : 0;
        for (int r = 0; r <= 12; ++r) set(6, r, 0x18);
        place(6 * 16 - 16, 40);
        int slow = 0;
        for (int k = 0; k < 30; ++k) {
            run(Right);
            if (k > 15) slow += yvel() <= 0x10;
            out("wall", k);
        }
        const int x0 = g.px();
        int up = 0;
        for (int k = 0; k < 16; ++k) run(k < 2 ? A | Right : Right), up = std::min(up, yvel()), out("walljump", k);
        const int away = x0 - g.px();
        check(on ? "against a wall in the air: a slow slide" : "(off) against a wall: a plain fall", on ? slow >= 12 : slow < 4, num("slow frames", slow));
        check(on ? "A against it: up and away from it" : "(off) A against it: nothing", on ? up < -0x20 && away > 16 : up == 0 && away <= 0, num("up", up) + num("away", away));
    }
    // ---- In a vertical area (its own layout; the spot around where he stands is cleared): its
    // side walls don't count, a wall inside it does
    if (g.enter(2, 1) && !g.ram[0xEC]) {
        horiz = false;
        for (int k = 0; k < 60; ++k) run(0);
        const int ground = (g.py() + 32) >> 4;  // (the row he stands on)
        auto vbase = g.core->snapshot();
        mask = 0x07;
        for (int side = 0; side < 2; ++side) {
            g.core->restore(*vbase);
            const int col = side ? 15 : 8;
            for (int r = ground - 9; r < ground; ++r) {
                for (int c = col - 2; c < col; ++c) set(c, r, 0x40);
                set(col, r, 0x18);
            }
            for (int c = col - 2; c < col; ++c) set(c, ground, 0x19);
            place(col * 16 - 16, (ground - 8) * 16);
            int slow = 0, air = 0;
            for (int k = 0; k < 30; ++k) {
                run(Right);
                if (k > 4) slow += g.ram[0x99] && yvel() <= 0x10, air += g.ram[0x99] != 0;
                out(side ? "side" : "inner", k);
            }
            check(side ? "a vertical area's side wall: no slide" : "a wall inside a vertical area: a slide", side ? slow < 4 && air > 4 : slow >= 12,
                  num("slow frames", slow) + num("in the air", air));
        }
    }
    std::printf("moves-smb2: %s (%d checks)\n", failures ? "FAILED" : "all ok", checks);
    return failures ? 1 : 0;
}
