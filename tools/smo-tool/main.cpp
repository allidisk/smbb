// smo-tool: console companion to the game.
//   smo-tool check-roms [--roms <dir>]...   verify ROMs, exit 0 if all required ROMs are present
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "rom/importer.hpp"

namespace fs = std::filesystem;

static int usage() {
    std::puts("usage: smo-tool check-roms [--roms <dir>]...");
    return 2;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    std::string cmd = argv[1];
    if (cmd != "check-roms") return usage();

    std::vector<fs::path> dirs;
    for (int i = 2; i < argc; ++i) {
        if (std::strcmp(argv[i], "--roms") == 0 && i + 1 < argc) {
            dirs.emplace_back(argv[++i]);
        } else {
            return usage();
        }
    }
    if (dirs.empty()) {
        fs::path exe_dir = fs::absolute(argv[0]).parent_path();
        dirs = smo::default_search_dirs(exe_dir, fs::current_path());
    }

    smo::RomSet set = smo::import_roms(dirs);
    std::fputs(smo::format_report(set).c_str(), stdout);
    return set.all_required() ? 0 : 1;
}
