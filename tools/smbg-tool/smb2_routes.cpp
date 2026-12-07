// SMB2 (USA): what the ability backports could do to its levels (M7b, before they're built).
//
//   smbg-tool smb2-dump --out dir [--movie m]
//       Enters every area of every level (as wide-survey2 does) and writes its decoded tiles
//       (cartridge RAM $6000, 15 x 16 tiles a page) to dir/L<level>_A<area>.txt: a header line,
//       then one line of two-digit hex tile numbers per row.
//   smbg-tool smb2-jumps [--movie m]
//       Each character's jumps on a flat floor written into 1-1: standing, running, and charged
//       (ducking first); how high (px) and how far (px, until he's back down).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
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
