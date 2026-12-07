#pragma once
// The enhanced Super NES renderer (Story Mode, M6; Super Mario World): draws a frame *between*
// the last two game frames, so the picture moves smoothly at any display refresh rate while
// the game runs at its own 60.1 Hz.
//
// Each game frame's snes::FrameCapture is rebuilt on the GPU by a pixel shader that follows
// the PPU rule for rule (the same rules as snes/compositor, which is proven exact against
// bsnes): backgrounds and sprites are decoded from video RAM, then windows, color math and
// brightness, all in the PPU's own 15-bit colors, then the same palette Classic Mode shows.
// Only positions are in between: every line's background scroll and every sprite are moved
// to their blended positions, at 4x resolution so they land on sub-pixels. Raw lines (the
// PPU's own pixels) are drawn as they are. No sprite limit per line (no flicker).
//
// Needs SDL's Direct3D 11 renderer (the shader is compiled at run time by Windows'
// d3dcompiler_47.dll). Without it, available() is false and Classic drawing is used.
#include <SDL3/SDL.h>

#include <memory>
#include <vector>

#include "app/sides.hpp"
#include "snes/capture.hpp"

namespace smbg {

class EnhancedSnesView {
public:
    EnhancedSnesView();
    ~EnhancedSnesView();

    struct Options {
        bool interpolate = true;
        int wide = 0;  // widescreen (M7): extra pixels on each side of the original 256 (0-72)
    };
    Options options;

    // Sets up the GPU side for this renderer (once); false if it can't run here.
    bool available(SDL_Renderer* r);

    // Frees the GPU side; call before the renderer is destroyed.
    void release_gpu();

    // A finished game frame.
    void push(const snes::FrameCapture& c);
    void clear() { have_ = 0; }
    bool ready() const { return have_ > 0; }

    // Draws the picture between the previous frame (alpha 0) and the latest one (alpha 1),
    // lines [crop_y, crop_y + crop_h) scaled into `dst` (window pixels).
    void draw(SDL_Renderer* r, const SDL_FRect& dst, double alpha, int crop_y, int crop_h);

private:
    struct Gpu;
    std::unique_ptr<Gpu> gpu_;
    // Over the finished picture: black outside the spotlight's circle (snes::Iris), as SMB3's.
    void draw_iris(SDL_Renderer* r, const SDL_FRect& out, double alpha, double shift, int ext, int crop_y, int crop_h);
    bool tried_ = false;

    snes::FrameCapture prev_, cur_;
    int have_ = 0;               // frames received (0, 1, 2+)
    bool frame_dirty_ = true;    // cur_'s VRAM / palettes / raw lines not uploaded yet
    SideFill fill_;
    std::vector<int> pair_;      // cur_ sprite -> prev_ sprite it moved from, or -1
};

}  // namespace smbg
