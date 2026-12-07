// Super Mario World widescreen: where the tiles the wide view makes from the level's Map16 data
// differ from the game's own tilemap (on the screen itself, where the game's tiles are kept).
//
//   smbg-tool smw-wide-diff [--movie m]
//       Plays the recording with widescreen on and lists, per Map16 tile number, how often a
//       made tile differed and how (the tilemap word's bits that differ).
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
#include "runtime/snes/runner.hpp"
#include "snes/capture.hpp"

namespace fs = std::filesystem;

int cmd_smw_wide_diff(int argc, char** argv) {
    std::string movie = "tests/movies/smw_yi2_bot_run.smbgmov";
    static int level = -1;  // --level N: the first level entered is this one instead
    int frames = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--level" && i + 1 < argc) level = int(std::strtol(argv[++i], nullptr, 16));
        else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie, &err)) return 2;
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "smw-wide-diff";
    std::error_code ec;
    fs::remove_all(saves, ec);
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) return 77;
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    static smbg::snes::FrameCapture cap;
    core->set_snes_capture(&cap);
    core->set_widescreen(true);
    core->power();
    if (level >= 0)
        smbg::rt816::set_pc_hooks({0x05D8B7}, [](void*, uint32_t) {
            smbg::rt816::wram()[0x0E] = uint8_t(level), smbg::rt816::wram()[0x0F] = uint8_t(level >> 8);
        }, nullptr);
    int entered = -1;
    const uint8_t* w = smbg::rt816::wram();
    auto w16 = [&](int a) { return w[a] | w[a + 1] << 8; };
    struct Count {
        int seen = 0, differ = 0;
        std::map<int, int> how;  // xor -> times
        int game = 0, ours = 0;
    };
    std::map<int, Count> by_num;
    std::map<int, int> levels;
    for (size_t f = 0; f < mv.frames.size() + size_t(frames); ++f) {
        uint16_t b = f < mv.frames.size() ? mv.frames[f].buttons : 0;
        if (level >= 0 && w[0x0100] == 0x14 && entered < 0) entered = int(f);
        if (level >= 0 && entered >= 0) {
            // Walk right, jumping now and then (and running).
            const int k = int(f) - entered;
            b = uint16_t(0x80 | 0x02 | ((k % 50) < 20 ? 0x01 : 0));
            if (w[0x0100] != 0x14) {
                std::printf("left the level after %d frames (mode %02X, x %d)\n", k, w[0x0100], w16(0x94));
                break;
            }
        }
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
        if (!cap.wide.valid || cap.vram.size() < 0x8000) continue;
        const auto& b1 = cap.lines[120].bg[0];
        const int screens = w[0x5E], x8 = cap.wide.level_x >> 3, top = b1.vofs;
        levels[w[0x13BF]]++;
        for (int tx = x8 + 2; tx < x8 + 30; ++tx)
            for (int ty = (top >> 3) + 6; ty < (top >> 3) + 27; ++ty) {
                const int col = tx >> 1, row = ty >> 1;
                if (col < 0 || row < 0 || row >= 27 || (col >> 4) >= screens) continue;
                const int at = (col >> 4) * 0x1B0 + row * 16 + (col & 15);
                const int num = (w[0xC800 + at] | w[0x1C800 + at] << 8) & 0x3FFF;
                if (num >= 0x200) continue;
                uint32_t def = 0x0D0000u | uint32_t(w16(0x0FBE + num * 2));
                if (num >= 0x133 && num <= 0x13A) {  // (as widescreen_smw.cpp: pipes by screen)
                    const uint32_t set = 0x058776u + uint32_t((col >> 3) & 6);
                    def = 0x0D0000u | uint32_t((smbg::rt816::peek(set) | smbg::rt816::peek(set + 1) << 8) + (num - 0x133) * 8);
                }
                const uint32_t q = uint32_t((tx & 1) * 4 + (ty & 1) * 2);
                const int ours = smbg::rt816::peek(def + q) | smbg::rt816::peek(def + q + 1) << 8;
                int a = b1.screen + ((ty & 63) & 31) * 32 + ((tx & 63) & 31);
                if (tx & 32) a += 0x400;
                if (ty & 32) a += 0x800;
                const int game = cap.vram[size_t(a & 0x7FFF)];
                Count& c = by_num[num];
                ++c.seen;
                if (game != ours) {
                    ++c.differ;
                    ++c.how[game ^ ours];
                    c.game = game, c.ours = ours;
                }
            }
    }
    for (auto& [lv, n] : levels) std::printf("level %02X: %d frames\n", lv, n);
    for (auto& [num, c] : by_num) {
        if (num >= 0x133 && num <= 0x13E) std::printf("pipe tile %03X seen %d\n", num, c.seen);
        if (!c.differ) continue;
        std::printf("Map16 %03X: %d of %d differ (game %04X, ours %04X;", num, c.differ, c.seen, c.game, c.ours);
        for (auto& [x, n] : c.how) std::printf(" xor %04X x%d", x, n);
        std::printf(")\n");
    }
    return 0;
}
