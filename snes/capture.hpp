#pragma once
// What the Super NES PPU drew a frame from (M6, the enhanced SMW renderer), captured from
// bsnes's accurate PPU by runtime/snes/ppu_capture.cpp.
//
// The PPU draws each scanline from its registers, video RAM, palette RAM (CGRAM) and the
// sprite table (OAM). Every line's registers are recorded as they stand when the line
// starts (after the previous line's HDMA), plus the frame's VRAM and OAM and every palette
// the frame used. snes/compositor rebuilds the frame from this and must match the PPU
// exactly; the enhanced renderer redraws it with layers and sprites moved to in-between
// positions.
//
// Lines the capture can't describe are "raw": a register was written while the line was
// being drawn, or video RAM / OAM changed during the frame (in forced blank). For those the
// PPU's own pixels are kept.
//
// Plain data, no bsnes types. Names follow the hardware: "main" is bsnes's "above" screen,
// "sub" its "below" screen.
#include <array>
#include <cstdint>
#include <vector>

namespace smbg::snes {

constexpr int kLines = 225;  // PPU lines 0-224; line v is picture row v - 1 (line 0 isn't shown)

struct BgRegs {
    enum Mode : uint8_t { Bpp2, Bpp4, Bpp8, Mode7, Inactive };
    uint16_t tiledata = 0;     // character base (word address)
    uint16_t screen = 0;       // tilemap base (word address)
    uint8_t screen_size = 0;   // 0: 32x32, 1: 64x32, 2: 32x64, 3: 64x64 tiles
    uint8_t tile_size = 0;     // 0: 8x8, 1: 16x16
    uint8_t mode = Inactive;
    uint8_t priority[2] = {};  // priority value for tiles with the priority bit clear / set
    bool main = false, sub = false;
    bool mosaic = false;
    uint16_t hofs = 0, vofs = 0;
};

struct WindowLayer {
    bool one_enable = false, one_invert = false, two_enable = false, two_invert = false;
    uint8_t mask = 0;  // 0 OR, 1 AND, 2 XOR, 3 XNOR
    bool main = false, sub = false;  // window masks this layer on the main / sub screen
};

struct LineRegs {
    bool force_blank = false;
    uint8_t brightness = 0;  // 0-15
    uint8_t bg_mode = 0;
    bool bg3_priority = false;
    bool pseudo_hires = false, interlace = false, overscan = false;

    uint8_t mosaic_size = 1;     // 1-16
    uint8_t mosaic_voffset = 0;  // vertical mosaic offset on this line
    BgRegs bg[4];

    // Sprites. The PPU picks and fetches the sprites for line v during line v - 1, so these
    // settings (from the line before) decide which sprites line v shows.
    bool obj_main = false, obj_sub = false, obj_interlace = false;
    uint8_t obj_base_size = 0, obj_nameselect = 0, obj_first = 0;
    uint16_t obj_tiledata = 0;
    uint8_t obj_priority[4] = {};

    // Windows: BG1-BG4, OBJ, and the color window.
    WindowLayer win[5];
    struct ColorWindow {
        bool one_enable = false, one_invert = false, two_enable = false, two_invert = false;
        uint8_t mask = 0;
        uint8_t main_mask = 0;  // 0 always, 1 inside, 2 outside, 3 never (the main color shows)
        uint8_t sub_mask = 0;   // same, for allowing color math
    } col;
    uint8_t w1_left = 0, w1_right = 0, w2_left = 0, w2_right = 0;

    // Color math.
    bool add_subscreen = false;  // CGWSEL bit 1: add the sub screen (else the fixed color)
    bool direct_color = false;
    bool subtract = false, halve = false;
    bool math[6] = {};  // BG1-BG4, OBJ (palettes 4-7 only), backdrop
    uint16_t fixed_color = 0;  // BGR555

    // Mode 7.
    int16_t m7a = 0, m7b = 0, m7c = 0, m7d = 0, m7x = 0, m7y = 0, m7hofs = 0, m7vofs = 0;
    uint8_t m7_repeat = 0;
    bool m7_hflip = false, m7_vflip = false;

    uint16_t cgram = 0;  // index into FrameCapture::cgram (the palette this line used)
    bool raw = false;
    uint16_t raw_index = 0;  // into raw_pixels, when raw
};

struct Sprite {
    uint16_t x = 0;  // 9 bits
    uint8_t y = 0, character = 0;
    bool nameselect = false, vflip = false, hflip = false, large = false;
    uint8_t priority = 0, palette = 0;
};

// Widescreen (M7): the level around the screen. Filled in after the frame by the game's patch
// layer (classic/widescreen_smw.cpp), which also writes the level's tiles around the screen
// into the captured tilemap of layer 1.
struct WideView {
    bool valid = false;
    bool pillars = false;  // widescreen is on, but not for this picture (map, title, boss rooms): the sides are filled
    // Places only a screen wide whose own scenery goes on at the sides, out of reach and fading:
    // 1 the layers as they are (one-screen rooms, whose ground the patch layer extends), 2 boss
    // rooms (their wall and lava are sprites, repeated 256 px to each side), 3 the title (the
    // frame's outermost 16 px repeat on each side), 4 the overworld (its left 16 px, both sides).
    // 5 Bowser's room (the roof, every 96 px).
    int sides = 0;
    bool walls = false;  // an auto-scroller: Mario is held on the original screen (the rest fades)
    int level_x = 0;       // level x at the screen's left edge
    int level_w = 0;       // the level's width: the view stays inside it
    int hud_lines = 0;     // picture rows from the top with the status bar (layer 3 keeps its width there)
    float rate2 = 1;       // how far layer 2 scrolls per pixel of layer 1
    // OAM sprites placed by layer 2 that go on every 256 px with it, out to the view's edges
    // (SMW's castle candle flames, which the game keeps on its own screen): first to last.
    int l2_sprites_first = 0, l2_sprites_last = -1;
    // Level x of the picture's left edge for `ext` more pixels on each side.
    int view_left(int ext) const {
        const int w = 256 + 2 * ext, left = level_x - ext;
        if (level_w < w) return left;
        return left < 0 ? 0 : left > level_w - w ? level_w - w : left;
    }
    int shift(int ext) const { return valid ? view_left(ext) - (level_x - ext) : 0; }
};

// A circle closing or opening on a point (SMW's spotlight, drawn smoothly over the whole
// picture instead of the game's window; classic/widescreen_smw.cpp, smw_iris_fill).
struct Iris {
    uint8_t phase = 0;         // 0 none, 1 closing, 2 black, 3 opening
    float t = 0;               // 0 (all of the picture) to 1 (none)
    int16_t x = 128, y = 112;  // its centre, on the original screen
};

struct FrameCapture {
    WideView wide;
    Iris iris;
    std::array<LineRegs, kLines> lines{};
    std::vector<uint16_t> vram;                     // 32K words
    std::vector<std::array<uint16_t, 256>> cgram;   // the palettes the frame used
    std::array<Sprite, 128> oam{};
    std::vector<uint16_t> raw_pixels;               // 256 per raw line: the PPU's output (BGR555, brightness applied)
};

}  // namespace smbg::snes
