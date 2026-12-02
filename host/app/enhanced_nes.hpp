#pragma once
// The enhanced NES renderer (Story Mode, M6): draws a frame *between* the last two game
// frames, so the picture moves smoothly at any display refresh rate while the game runs at
// its own 60.1 Hz.
//
// Each game frame's FrameCapture (nes/ppu.hpp) is rebuilt like nes/compositor does, but with
// every scanline's scroll and every sprite's position blended between the previous and the
// latest frame, drawn at screen resolution so the in-between positions land on sub-pixels.
// Lines the capture can't describe (raw lines: status-bar splits, rendering off) are drawn
// exactly as the PPU made them. Sprites have no 8-per-line limit (no flicker).
#include <SDL3/SDL.h>

#include <memory>
#include <vector>

#include "app/poses.hpp"
#include "app/sides.hpp"
#include "nes/ppu.hpp"

namespace smbg {

class EnhancedNesView {
public:
    ~EnhancedNesView();

    struct Options {
        bool interpolate = true;
        bool no_flicker = true;  // draw every sprite (no 8-per-line limit)
        // Widescreen (M7): extra pixels drawn on each side of the original 256 (0-72). The
        // picture is then 256 + 2 * wide pixels wide (draw's `dst` should have that shape).
        int wide = 0;
        bool iris = true;  // the frames' circle (FrameCapture::iris) instead of the game's own effect
        const PoseSheet* poses = nullptr;  // custom poses (ability backports)
    };
    Options options;

    // A finished game frame.
    void push(const nes::FrameCapture& c);
    void clear() { have_ = 0, frozen_ok_ = false; }
    bool ready() const { return have_ > 0; }

    // Draws the picture between the previous frame (alpha 0) and the latest one (alpha 1),
    // lines [crop_y, crop_y + crop_h) scaled into `dst` (window pixels).
    void draw(SDL_Renderer* r, const SDL_FRect& dst, double alpha, int crop_y, int crop_h);

private:
    static constexpr int kCells = 64 + nes::FrameCapture::kExtras;  // sprite cells: the OAM's, then the extras
    struct LinePos {
        bool snap = true;      // no blend: use the latest frame as is
        bool raw = false;
        double x = 0, y = 0;   // blended plane position of the line's first pixel (x: 0-511, y: linear rows, -1 none)
        int ppu_y = 0;         // the latest frame's y in the PPU layout (attribute-row starts)
    };
    void draw_iris(SDL_Renderer* r, const SDL_FRect& out, double alpha, double shift, int ext, int crop_y, int crop_h);
    void ensure_textures(SDL_Renderer* r);
    SDL_Texture* make_texture(int w, int h);

    nes::FrameCapture prev_, cur_;
    nes::FrameCapture frozen_;  // the picture a circle closes over: the last before it started
    bool frozen_ok_ = false;
    int have_ = 0;  // frames received (0, 1, 2+)
    int pair_[64] = {};  // cur_ sprite -> prev_ sprite it moved from, or -1
    std::vector<SDL_Texture*> strips_;  // one per band of lines (padded, see draw)
    SDL_Texture* back_ = nullptr;       // 1x240: the backdrop color per line
    SDL_Texture* scene_ = nullptr;      // render target: the picture at kScale x NES resolution
    SDL_Texture* sprites_ = nullptr;    // 64 padded cells of 8x16
    SDL_Renderer* renderer_ = nullptr;
    std::vector<uint32_t> strip_px_, back_px_, sp_px_;
    SDL_Texture* masked_tex_[kCells] = {};  // front sprites with pixels hidden by the PPU's sprite priority
    std::vector<uint32_t> mask_px_;
    SDL_Texture* side_tex_ = nullptr;   // a world map's side pattern
    SideFill fill_;
};

}  // namespace smbg
