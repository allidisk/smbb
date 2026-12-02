#pragma once
// The checkpoint flags (M7b), 24 x 40 pixels: a star pennant on a bolted base (SMB3), and a white
// flag with the player's letter on a green pole (SMB1 and the Lost Levels). Frames: 0 not reached,
// 1-4 going up, 5-8 waving. The pole's foot is at x 8, the ground at y 40.
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>

#include "nes/nes.hpp"

namespace smbg {

class FlagArt {
public:
    static constexpr int kW = 24, kH = 40, kFrames = 9;
    enum Design : int { kPennant, kMario, kLuigi, kDesigns };

    FlagArt() {
        for (int d = 0; d < kDesigns; ++d)
            for (int f = 0; f < kFrames; ++f) draw(px_[size_t(d * kFrames + f)], d, f);
    }
    uint32_t at(int design, int frame, int x, int y) const {  // RGBA; 0: transparent
        if (design < 0 || design >= kDesigns || frame < 0 || frame >= kFrames) return 0;
        return px_[size_t(design * kFrames + frame)][size_t(y * kW + x)];
    }

private:
    using Cell = std::array<uint32_t, kW * kH>;
    static uint32_t colour(char c) {
        int i = 0x0F;
        switch (c) {
            case 'W': i = 0x30; break;
            case 'L': i = 0x10; break;
            case 'D': i = 0x00; break;
            case 'R': i = 0x16; break;
            case 'G': i = 0x27; break;
            case 'Y': i = 0x28; break;
            case 'T': i = 0x37; break;
            case 'N': i = 0x29; break;
            case 'E': i = 0x19; break;
            default: break;
        }
        return nes::palette_rgba()[size_t(i)] | 0xFF000000u;
    }
    static void set(Cell& c, int x, int y, uint32_t v) {
        if (x >= 0 && x < kW && y >= 0 && y < kH) c[size_t(y * kW + x)] = v;
    }
    static void rect(Cell& c, int x, int y, int w, int h, char col) {
        for (int j = y; j < y + h; ++j)
            for (int i = x; i < x + w; ++i) set(c, i, j, colour(col));
    }
    template <size_t N>
    static void bits(Cell& c, int x, int y, const std::array<std::string_view, N>& rows, char col) {
        for (size_t j = 0; j < N; ++j)
            for (size_t i = 0; i < rows[j].size(); ++i)
                if (rows[j][i] == '#') set(c, x + int(i), y + int(j), colour(col));
    }
    static void draw(Cell& c, int design, int frame) {
        static constexpr std::array<std::string_view, 7> star{"...#...", "...#...", "#######", ".#####.", "..###..", ".##.##.", ".#...#."};
        static constexpr std::array<std::string_view, 5> m{"#...#", "##.##", "#.#.#", "#...#", "#...#"};
        static constexpr std::array<std::string_view, 5> l{"#....", "#....", "#....", "#....", "#####"};
        static constexpr std::array<std::string_view, 9> disc{"..#####..", ".#######.", "#########", "#########", "#########", "#########", "#########", ".#######.", "..#####.."};
        c.fill(0);
        const bool on = frame > 0;
        const int up = frame >= 5 ? 0 : frame ? 12 - frame * 3 : 0;  // how far it still has to go
        const double phase = frame >= 5 ? (frame - 5) * 1.5707963 : frame;
        if (design == kPennant) {
            rect(c, 3, 31, 12, 8, 'T');
            for (int x : {4, 12})
                for (int y : {32, 36}) rect(c, x, y, 2, 2, 'W'), set(c, x, y, colour('K')), set(c, x + 1, y + 1, colour('K'));
            rect(c, 8, 6, 1, 25, 'W'), rect(c, 9, 6, 1, 25, 'L');
            rect(c, 7, 2, 4, 4, on ? 'G' : 'L'), set(c, 8, 3, colour('W'));
            if (!on) {  // folded
                for (int j = 0; j < 14; ++j) rect(c, 10, 12 + j, j < 4 ? 3 : j < 11 ? 4 : 2, 1, j % 4 == 3 ? 'D' : 'L');
            } else {
                auto wave = [&](int i) { return int(std::lround(std::sin(i / 2.2 - phase) * (frame >= 5 ? 1.0 : 0.6))); };
                for (int i = 0; i < 13; ++i)
                    for (int j = 0; j < 12; ++j) {
                        if (i > 9 && std::abs(j - 5.5) < (i - 9) * 1.6) continue;
                        set(c, 10 + i, 7 + j + wave(i) + up, colour('R'));
                    }
                bits(c, 11, 9 + wave(4) + up, star, 'Y');
            }
        } else {
            rect(c, 4, 36, 10, 3, 'N'), rect(c, 5, 33, 8, 3, 'N');
            rect(c, 8, 6, 1, 27, 'N'), rect(c, 9, 6, 1, 27, 'E');
            rect(c, 7, 2, 4, 4, on ? 'Y' : 'L'), set(c, 8, 3, colour('W'));
            const int top = on ? 7 + up : 18;
            auto sag = [&](int i) { return on ? int(std::lround(std::sin(i / 2.6 - phase))) : int(std::lround(i / 4.0)); };
            for (int i = 0; i < 13; ++i)
                for (int j = 0; j < 11; ++j) set(c, 10 + i, top + j + sag(i), colour(on ? 'W' : 'L'));
            const int s = sag(5);
            bits(c, 12, top + 1 + s, disc, !on ? 'D' : design == kMario ? 'R' : 'E');
            bits(c, 14, top + 3 + s, design == kMario ? m : l, on ? 'W' : 'L');
        }
        const Cell plain = c;  // a black outline around everything
        for (int y = 0; y < kH; ++y)
            for (int x = 0; x < kW; ++x) {
                if (plain[size_t(y * kW + x)]) continue;
                for (auto [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
                    const int a = x + dx, b = y + dy;
                    if (a >= 0 && a < kW && b >= 0 && b < kH && plain[size_t(b * kW + a)]) set(c, x, y, colour('K'));
                }
            }
    }
    std::array<Cell, size_t(kDesigns * kFrames)> px_{};
};

}  // namespace smbg
