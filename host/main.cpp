// Super Mario Beginnings: entry point.
//
// Command line (mostly for development and testing):
//   --roms <dir>          search this folder for ROMs (repeatable; replaces the default search)
//   --screen <name>       start on: splash (default) | splash1 | splash2 | main | romcheck |
//                         story | classic | remix | freeplay
//   --screenshot <file>   render a few frames, save the window (.png or .bmp), and exit
//   --screenshot-delay <ms>  wait before taking the screenshot (e.g. to test the splash timing)
//   --size <w>x<h>        initial window size (default 1280x720)
#include <SDL3/SDL_main.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "app/app.hpp"

int main(int argc, char** argv) {
    smbg::AppOptions opts;
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        const bool has_next = i + 1 < argc;
        if (!std::strcmp(a, "--roms") && has_next) {
            opts.rom_dirs.emplace_back(argv[++i]);
        } else if (!std::strcmp(a, "--screen") && has_next) {
            opts.start_screen = argv[++i];
        } else if (!std::strcmp(a, "--fullscreen")) {
            opts.fullscreen = true;
        } else if (!std::strcmp(a, "--movie") && has_next) {
            opts.movie_path = argv[++i];
        } else if (!std::strcmp(a, "--screenshot") && has_next) {
            opts.screenshot_path = argv[++i];
        } else if (!std::strcmp(a, "--screenshot-delay") && has_next) {
            opts.screenshot_delay_ms = std::atoi(argv[++i]);
        } else if (!std::strcmp(a, "--size") && has_next) {
            int w = 0, h = 0;
            if (std::sscanf(argv[++i], "%dx%d", &w, &h) == 2 && w > 0 && h > 0) {
                opts.window_w = w;
                opts.window_h = h;
            }
        }
    }
    smbg::App app;
    return app.run(opts);
}
