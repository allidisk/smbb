#pragma once
// Custom poses for the ability backports (M7b): assets/backports/<game>/poses.png, a sheet of
// 16x32 cells, drawn facing right. Columns: spin front, spin back, wall slide (the wall is on
// the left, behind him), ground pound, carrying. Rows: big, small (the lower 16 lines).
// Three colours and transparency: each colour becomes the nearest of the player's three (so fire
// and Luigi recolour by themselves). A cell left empty takes the one in poses-placeholder.png
// (smbg-tool pose-sheet makes it from the player's own ROM), and without that the game's own pose.
// poses-carrying-walk.png (optional): carrying, a drawing per frame. The same cells, 4 or 5 columns: standing,
// walking 1-3, jumping and the like (left out or empty: walking 1 again). Frames left empty take
// poses.png's one. Either can stop above the feet: the game's own legs go on below.
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

#include "app/flag_art.hpp"
#include "nes/nes.hpp"

namespace smbg {

class PoseSheet {
public:
    static constexpr int kPoses = 5, kCarry = 5, kW = 16, kH = 32;
    struct Cell {
        bool present = false;
        int end = 0;  // its last line with anything on it, + 1 (carrying: the game's own legs go on below it)
        std::array<uint8_t, kW * kH> px{};  // 0 transparent, 1-3
    };

    PoseSheet() { draw_clouds(); }
    void clear() {
        cells_ = {}, carry_ = {};
        draw_clouds();
    }
    // `dirs`: the folders to look in, the first one that has a cell wins.
    void load(const std::vector<std::filesystem::path>& dirs, const std::array<uint8_t, 3>& nes_colours) {
        clear();
        for (auto d = dirs.rbegin(); d != dirs.rend(); ++d) add_clouds(*d / "clouds.png");  // (the first dir wins)
        for (const auto& d : dirs) {
            for (const char* name : {"poses.png", "poses-placeholder.png"}) add(d / name, nes_colours, cells_.data(), kPoses, kPoses);
            add(d / "poses-carrying-walk.png", nes_colours, carry_.data(), kCarry, kCarry - 1);
        }
    }
    // Carrying, in one of the game's frames (PoseInfo::frame); null: not drawn for it.
    const Cell* carry(int frame, bool big) const {
        if (frame < 0 || frame >= kCarry) return nullptr;
        const Cell& c = carry_[size_t(frame * 2 + (big ? 0 : 1))];
        if (c.present) return &c;
        return frame == kCarry - 1 ? carry(1, big) : nullptr;
    }
    // A pixel (RGBA) of the cloud an enemy vanishes in: four 16x16 frames, from clouds.png (64 x 16)
    // or drawn here.
    uint32_t cloud(int frame, int x, int y) const { return clouds_[size_t((frame & 3) * 256 + y * 16 + x)]; }
    const FlagArt& flags() const { return flags_; }
    // Pose 1-5; null: none drawn.
    const Cell* cell(int pose, bool big) const {
        if (pose < 1 || pose > kPoses) return nullptr;
        const Cell& c = cells_[size_t((pose - 1) * 2 + (big ? 0 : 1))];
        return c.present ? &c : nullptr;
    }

private:
    // White puffs with a grey rim: together, then apart and smaller.
    void draw_clouds() {
        struct Puff {
            float x, y, r;
        };
        static const std::vector<Puff> frames[4] = {
            {{8, 8, 4.2f}, {5.5f, 9, 2.8f}, {10.5f, 9, 2.8f}, {8, 6, 2.8f}},
            {{5, 9.5f, 3.6f}, {11, 9.5f, 3.6f}, {8, 5.5f, 3.8f}, {8, 10, 3.6f}},
            {{3.5f, 11, 2.7f}, {12.5f, 11, 2.7f}, {4.5f, 4.5f, 2.5f}, {11.5f, 4.5f, 2.5f}},
            {{2.2f, 12.6f, 1.5f}, {13.8f, 12.6f, 1.5f}, {3.2f, 2.8f, 1.4f}, {12.8f, 2.8f, 1.4f}},
        };
        const uint32_t white = nes::palette_rgba()[0x30] | 0xFF000000u, grey = nes::palette_rgba()[0x10] | 0xFF000000u;
        for (int f = 0; f < 4; ++f)
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) {
                    float in = -1;  // how far inside the nearest puff
                    for (const Puff& p : frames[f]) {
                        const float dx = float(x) + 0.5f - p.x, dy = float(y) + 0.5f - p.y;
                        in = std::max(in, p.r - std::sqrt(dx * dx + dy * dy));
                    }
                    clouds_[size_t(f * 256 + y * 16 + x)] = in < 0 ? 0 : in < 0.9f ? grey : white;
                }
    }
    void add_clouds(const std::filesystem::path& file) {
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) return;
        SDL_Surface* raw = SDL_LoadPNG(reinterpret_cast<const char*>(file.u8string().c_str()));
        SDL_Surface* s = raw ? SDL_ConvertSurface(raw, SDL_PIXELFORMAT_RGBA32) : nullptr;
        if (raw) SDL_DestroySurface(raw);
        if (!s || s->w < 64 || s->h < 16) {
            SDL_Log("%s: needs 64 x 16 pixels", file.string().c_str());
            if (s) SDL_DestroySurface(s);
            return;
        }
        for (int f = 0; f < 4; ++f)
            for (int y = 0; y < 16; ++y)
                for (int x = 0; x < 16; ++x) {
                    const auto* px = static_cast<const uint8_t*>(s->pixels) + y * s->pitch + (f * 16 + x) * 4;
                    clouds_[size_t(f * 256 + y * 16 + x)] = px[3] < 128 ? 0 : 0xFF000000u | uint32_t(px[2]) << 16 | uint32_t(px[1]) << 8 | px[0];
                }
        SDL_DestroySurface(s);
    }
    std::array<uint32_t, 4 * 256> clouds_{};
    FlagArt flags_;
    // `cells`: up to `most` columns (the file needs `least`) of two rows.
    void add(const std::filesystem::path& file, const std::array<uint8_t, 3>& nes_colours, Cell* cells, int most, int least) {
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
        if (s->w < least * kW || s->h < 2 * kH) {
            SDL_Log("%s: needs %d x %d pixels", file.string().c_str(), least * kW, 2 * kH);
            SDL_DestroySurface(s);
            return;
        }
        for (int p = 0; p < most && (p + 1) * kW <= s->w; ++p)
            for (int row = 0; row < 2; ++row) {
                Cell& c = cells[p * 2 + row];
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
                        if (v) c.end = y + 1;
                    }
            }
        SDL_DestroySurface(s);
        SDL_Log("Poses: %s", file.string().c_str());
    }
    std::array<Cell, kPoses * 2> cells_{};
    std::array<Cell, kCarry * 2> carry_{};
};

}  // namespace smbg
