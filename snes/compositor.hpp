#pragma once
// Re-renders a captured Super NES frame (snes::FrameCapture) outside the PPU.
//
// This is the reference: it follows bsnes's accurate PPU rule for rule (backgrounds, mode 7,
// sprites with their per-line limits, windows, color math, mosaic, brightness) and must
// reproduce the PPU's own picture exactly (smbg-tool snes-compose-test checks that). The
// enhanced renderer uses the same pieces to draw layers at in-between positions.
#include <cstdint>

#include "snes/capture.hpp"

namespace smbg::snes {

// Output: 256x224 pixels, BGR555 with the line's brightness applied (what bsnes's PPU puts in
// its output buffer, and what libretro turns into RGB).
void compose(const FrameCapture& c, uint16_t* out);

// One layer pixel before the screens are combined.
struct LayerPixel {
    uint8_t priority = 0;  // 0: transparent; else the PPU's priority value (higher wins)
    uint8_t palette = 0;   // CGRAM index
    uint8_t group = 0;     // palette group (direct color)
};

// A background's pixels on PPU line `v` (1-224) for screen columns x0 .. x0+n-1 (any range,
// so the enhanced renderer can draw past the edges), scrolled by (hofs, vofs) instead of the
// line's own scroll registers. Mosaic, if on, is relative to screen column 0. Mode 7 isn't
// handled here (see mode7_row).
void bg_row(const FrameCapture& c, int v, int bg, int hofs, int vofs, int x0, int n, LayerPixel* out);

// A mode 7 background (BG1, or BG2 with EXTBG) on line v, columns 0-255.
void mode7_row(const FrameCapture& c, int v, int bg, LayerPixel* out);

// The sprites line v shows (columns 0-255), exactly as the PPU picks them: at most 32 sprites
// and 34 tiles per line, the lowest-numbered sprite on top.
void obj_row(const FrameCapture& c, int v, LayerPixel* out);

// Whether a window hides `layer` (0-3 BG, 4 OBJ) at column x on a line.
bool window_masks(const LineRegs& L, int layer, int x);
// The color window at column x.
bool color_window(const LineRegs& L, int x);

// Sprite sizes (width, height) for a sprite table entry under OBSEL's base size.
int sprite_width(uint8_t base_size, bool large);
int sprite_height(uint8_t base_size, bool large, bool interlace);

// The PPU's brightness table: a BGR555 color at brightness 0-15.
uint16_t apply_brightness(uint16_t color, int brightness);

// What libretro shows for a PPU output color (bsnes's video palette: 5 to 8 bits per channel,
// gamma 1.5 on the darker half), as 0x00RRGGBB. 32768 entries.
void libretro_palette(uint32_t* out);

}  // namespace smbg::snes
