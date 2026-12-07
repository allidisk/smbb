// Super Mario World: Yoshi's "thank you" message, remembered per file (snes_core.cpp,
// remember_yoshi_message).
//
//   smbg-tool smw-yoshi-message [--movie m]
//       The game shows the message when Yoshi hatches on the main map while $0EF8 is clear, then
//       sets it ($01EC2D). No recording hatches him there, so this plays one into a level three
//       times, each from the save RAM the one before left (as turning the game off and on):
//         1. a file with exits; $0EF8 is set in the level (as the message would): it's kept;
//         2. the same file again: $0EF8 is set by itself (no message);
//         3. a new file in that slot (no exits): it stays clear (the message would show).
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "rom/importer.hpp"
#include "runtime/snes/runner.hpp"

namespace fs = std::filesystem;

int cmd_smw_yoshi_message(int argc, char** argv) {
    std::string movie = "tests/movies/smw_yi1_bot_run.smbgmov";
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--movie" && i + 1 < argc) movie = argv[++i];
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie, &err)) {
        std::printf("smw-yoshi-message: %s\n", err.c_str());
        return 2;
    }
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "smw-yoshi-message";
    std::vector<uint8_t> sram = mv.save_ram;
    if (sram.size() > 0x7F2) sram[0x7F0] = sram[0x7F1] = sram[0x7F2] = 0xFF;  // as the game leaves it
    constexpr size_t kSeen = 0x7F0;  // (as snes_core.cpp)
    struct Out { bool in_level = false, flag = false; uint8_t seen = 0; };
    // Plays the recording up to 120 frames into the level.
    auto play = [&](bool exits, bool hatch, Out& o) -> int {
        std::error_code ec;
        fs::remove_all(saves, ec);
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
        if (!core) return 77;
        if (!sram.empty()) core->load_save_ram(sram);
        core->power();
        uint8_t* w = smbg::rt816::wram();
        int in_level = 0;
        for (size_t f = 0; f < mv.frames.size() && in_level < 120; ++f) {
            if (w[0x0100] >= 0x0C && w[0x0100] <= 0x14) w[0x1F2E] = exits ? 1 : 0;
            if (hatch && in_level == 60) w[0x0EF8] = 1;
            core->set_buttons(mv.frames[f].buttons);
            core->run_frame();
            core->audio().clear();
            if (w[0x0100] == 0x14) ++in_level;
        }
        sram = core->save_ram();
        o.in_level = in_level >= 120;
        o.flag = w[0x0EF8] != 0;
        o.seen = sram.size() > kSeen + 2 ? sram[kSeen + w[0x010A]] : 0;
        return 0;
    };
    struct Step { const char* what; bool exits, hatch, expect; };
    const Step steps[] = {
        {"hatched: remembered for the file", true, true, true},
        {"the same file, turned on again: no message", true, false, true},
        {"a new file in that slot: the message again", false, false, false},
    };
    bool ok = true;
    for (const Step& s : steps) {
        Out o;
        if (const int r = play(s.exits, s.hatch, o)) return r;
        const bool good = o.in_level && o.flag == s.expect && (o.seen == 0x5A) == s.expect;
        ok = ok && good;
        std::printf("  %-46s %s (in level %d, $0EF8 %d, saved %d)\n", s.what, good ? "ok" : "FAILED", o.in_level, o.flag, o.seen);
    }
    std::printf("smw-yoshi-message: %s\n", ok ? "all ok" : "FAILED");
    return ok ? 0 : 1;
}
