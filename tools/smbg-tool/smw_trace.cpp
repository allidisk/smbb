// Super Mario World: a RAM trace (recompiled, muted).
//
//   smbg-tool smw-trace [--movie m] [--frames N] [--from F] [--to F] addr[,addr...]
//       Plays the recording (or nothing, from power-on, for --frames) and prints, from frame F
//       on, each frame where one of the RAM bytes (hex, e.g. 100 1433 DAE) changed. Y1602 is
//       a sprite table at Yoshi's slot ($18DF - 1). --yoshi: levels start with Yoshi ($0DC1).
//       --drive: in the first level, walk right and jump (B held 30 frames of every 70) instead.
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
#include "runtime/snes/runner.hpp"

namespace fs = std::filesystem;

int cmd_smw_trace(int argc, char** argv) {
    std::string movie;
    int frames = 0, from = 0, to = 1 << 30;
    bool yoshi = false, drive = false, moves = false;  // --moves: every ability on
    int entered = -1;
    std::vector<bool> per_yoshi;
    std::vector<int> addrs;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--from" && i + 1 < argc) from = std::atoi(argv[++i]);
        else if (a == "--to" && i + 1 < argc) to = std::atoi(argv[++i]);
        else if (a == "--yoshi") yoshi = true;
        else if (a == "--drive") drive = true;
        else if (a == "--moves") moves = true;
        else {
            per_yoshi.push_back(a[0] == 'Y');
            addrs.push_back(int(std::strtol(a.c_str() + (a[0] == 'Y'), nullptr, 16)));
        }
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!movie.empty() && !mv.load(movie, &err)) return 2;
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "smw-trace";
    std::error_code ec;
    fs::remove_all(saves, ec);
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) return 77;
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    core->power();
    uint8_t* w = smbg::rt816::wram();
    auto at = [&](size_t k) { return addrs[k] + (per_yoshi[k] && w[0x18DF] ? w[0x18DF] - 1 : 0); };
    std::vector<int> last(addrs.size(), -1);
    const size_t total = mv.frames.size() + size_t(frames);
    for (size_t f = 0; f < total && int(f) <= to; ++f) {
        if (yoshi && w[0x0100] != 0x14) w[0x0DC1] = 1;
        uint16_t b = f < mv.frames.size() ? mv.frames[f].buttons : 0;
        if (drive && entered < 0 && w[0x0100] == 0x14 && !w[0x0109] && !w[0x1426]) entered = int(f);
        if (drive && entered >= 0) {
            if (w[0x0100] != 0x14) break;  // (the intro level, $0109, is left to the recording)
            b = uint16_t(0x01 | ((int(f) - entered) % 70 < 30 ? 0x80 : 0));
        }
        core->set_buttons(uint16_t(b | (moves ? core->ability_bits(0xFF) : 0)));
        core->run_frame();
        core->audio().clear();
        if (int(f) < from) continue;
        bool changed = false;
        for (size_t k = 0; k < addrs.size(); ++k) changed |= w[at(k)] != last[k];
        if (!changed) continue;
        std::printf("%6zu:", f);
        for (size_t k = 0; k < addrs.size(); ++k) {
            last[k] = w[at(k)];
            std::printf(" %s%X=%02X", per_yoshi[k] ? "Y" : "", addrs[k], last[k]);
        }
        std::printf("\n");
    }
    return 0;
}
