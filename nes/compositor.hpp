#pragma once
// Re-renders a captured NES frame (FrameCapture) outside the PPU.
//
// This is the reference: it follows the PPU's rules for one scanline at a time and must
// reproduce the PPU's own picture exactly (smbg-tool compose-test checks that). The
// enhanced renderer builds on the same scene description to draw in-between frames
// (interpolation at high refresh rates) and, later, wider frames.
#include <cstdint>
#include <vector>

#include "nes/ppu.hpp"

namespace smbg::nes {

struct ComposeOptions {
    bool sprite_limit = true;  // the PPU's 8 sprites per line (off: "no flicker")
};

// Output: 256x240 PPU pixels (6-bit palette index | emphasis bits << 6), like Ppu::frame().
void compose(const FrameCapture& c, uint16_t* out, const ComposeOptions& o = {});

// One scanline's background source, decoded from the capture: where in the nametable
// plane the line starts (x: 0-511 including fine scroll; y: 256 lines per nametable, the
// PPU's own layout with rows 30/31 being attributes), and whether it shows.
struct LineScroll {
    int x = 0, y = 0;      // plane position of the line's first pixel
    bool bg = false, sprites = false, rendering = false;
};
LineScroll line_scroll(const FrameCapture& c, int line);

// One background tile's 8 pixels (0-3) and palette on a line; tile_x 0-63 across the plane.
void bg_tile_row(const FrameCapture& c, int line, int tile_x, int plane_y, uint8_t* pix8, uint8_t* pal);

// The background pixel (0-3, 0 = transparent) and palette (0-3) at a plane position,
// using a line's pattern table and CHR set.
void bg_pixel(const FrameCapture& c, int line, int plane_x, int plane_y, uint8_t* pix, uint8_t* pal);

}  // namespace smbg::nes

namespace smbg::nes {

// Pairs each sprite of `cur` with the sprite of `prev` it most likely moved from (the
// enhanced renderer blends between the two). out[i] = previous OAM index, or -1 (none
// within 16 px: drawn where it is). Touching sprites form an object, and an object gets one
// move: the one that lines up the most of its sprites with the previous frame. So identical
// mirrored halves 8 px apart (a Goomba, a Koopa shell) can't swap partners when they move
// fast, and Mario's rows can't pair with the row below while he jumps. Each previous sprite
// pairs once, best-matching objects first.
void pair_sprites(const FrameCapture& prev, const FrameCapture& cur, int out[64], bool use_wide = false);

}  // namespace smbg::nes
