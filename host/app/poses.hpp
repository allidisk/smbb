#pragma once
// Custom poses for the ability backports (M7b): assets/backports/<game>/poses.png, a sheet of
// 16x32 cells, drawn facing right. Columns: spin front, spin back, wall slide (the wall is on
// the left, behind him), ground pound, carrying (standing). Rows: big, small (the lower 16 lines).
// Three colours and transparency: each colour becomes the nearest of the player's three (so fire
// and Luigi recolour by themselves). A cell left empty takes the one in poses-placeholder.png
// (smbg-tool pose-sheet makes it from the player's own ROM), and without that the game's own pose.
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "nes/nes.hpp"

namespace smbg {

class PoseSheet {
public:
    static constexpr int kPoses = 5, kW = 16, kH = 32;
    struct Cell {
        bool present = false;
        std::array<uint8_t, kW * kH> px{};  // 0 transparent, 1-3
    };

    void clear() { cells_ = {}; }
    // `dirs`: the folders to look in, the first one that has a cell wins.
    void load(const std::vector<std::filesystem::path>& dirs, const std::array<uint8_t, 3>& nes_colours) {
        clear();
        for (const auto& d : dirs)
            for (const char* name : {"poses.png", "poses-placeholder.png"}) add(d / name, nes_colours);
    }
    // Pose 1-5; null: none drawn.
    const Cell* cell(int pose, bool big) const {
        if (pose < 1 || pose > kPoses) return nullptr;
        const Cell& c = cells_[size_t((pose - 1) * 2 + (big ? 0 : 1))];
        return c.present ? &c : nullptr;
    }

private:
    void add(const std::filesystem::path& file, const std::array<uint8_t, 3>& nes_colours) {
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) return;
        SDL_Surface* raw = SDL_LoadPNG(reinterpret_cast<const char*>(file.u8string().c_str()));
        if (!raw) {
            SDL_Log("%s: %s", file.string().c_str(), SDL_GetError());
            return;
        }
        SDL_Surface* s = SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32);
        SDL_DestroySurface(raw);
        if (!s) return;
        if (s->w < kPoses * kW || s->h < 2 * kH) {
            SDL_Log("%s: needs %d x %d pixels", file.string().c_str(), kPoses * kW, 2 * kH);
            SDL_DestroySurface(s);
            return;
        }
        for (int p = 0; p < kPoses; ++p)
            for (int row = 0; row < 2; ++row) {
                Cell& c = cells_[size_t(p * 2 + row)];
                if (c.present) continue;
                for (int y = 0; y < kH; ++y)
                    for (int x = 0; x < kW; ++x) {
                        const auto* px = static_cast<const uint8_t*>(s->pixels) + (row * kH + y) * s->pitch + (p * kW + x) * 4;
                        uint8_t v = 0;
                        if (px[3] >= 128) {
                            int best = 1 << 30;
                            for (int k = 0; k < 3; ++k) {
                                const uint32_t q = nes::palette_rgba()[nes_colours[size_t(k)]];
                                const int dr = px[0] - int(q & 255), dg = px[1] - int(q >> 8 & 255), db = px[2] - int(q >> 16 & 255);
                                const int d = dr * dr + dg * dg + db * db;
                                if (d < best) best = d, v = uint8_t(k + 1);
                            }
                        }
                        c.px[size_t(y * kW + x)] = v;
                        c.present |= v != 0;
                    }
            }
        SDL_DestroySurface(s);
    }
    std::array<Cell, kPoses * 2> cells_{};
};

}  // namespace smbg
