#pragma once
// What fills the sides of pictures that keep their original width (M7): a blurred, darkened copy
// of the picture behind it, for places without a design of their own; and the fade toward the
// outer edge that marks what Mario can't reach.
#include <SDL3/SDL.h>

namespace smbg {

class SideFill {
public:
    ~SideFill() { release(); }
    void release() {
        for (SDL_Texture*& t : levels_) {
            if (t) SDL_DestroyTexture(t);
            t = nullptr;
        }
    }

    // Fills `dst` with a blurred copy of `src` (part of `scene`). Draws to the current target.
    void blurred(SDL_Renderer* r, SDL_Texture* scene, const SDL_FRect& src, const SDL_FRect& dst) {
        SDL_Texture* target = SDL_GetRenderTarget(r);
        SDL_ScaleMode mode = SDL_SCALEMODE_NEAREST;
        SDL_GetTextureScaleMode(scene, &mode);
        SDL_SetTextureScaleMode(scene, SDL_SCALEMODE_LINEAR);
        // Halved again and again: each step averages, so nothing shimmers.
        SDL_Texture* from = scene;
        SDL_FRect part = src;
        for (int i = 0; i < kLevels; ++i) {
            const int w = 256 >> i, h = 224 >> i;
            if (!levels_[i]) {
                levels_[i] = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, w, h);
                if (!levels_[i]) return;
                SDL_SetTextureScaleMode(levels_[i], SDL_SCALEMODE_LINEAR);
                SDL_SetTextureBlendMode(levels_[i], SDL_BLENDMODE_NONE);
            }
            SDL_SetRenderTarget(r, levels_[i]);
            SDL_RenderTexture(r, from, &part, nullptr);
            from = levels_[i];
            part = SDL_FRect{0, 0, float(w), float(h)};
        }
        SDL_SetTextureScaleMode(scene, mode);
        SDL_SetRenderTarget(r, target);
        // Slightly enlarged, in a few small offsets (softens the blocks), and dark.
        SDL_Texture* last = levels_[kLevels - 1];
        const float ox = dst.w * 0.02f, oy = dst.h * 0.03f;
        const float at[4][2] = {{-1, -1}, {1, -1}, {-1, 1}, {1, 1}};
        SDL_SetTextureColorMod(last, 120, 120, 120);
        for (int k = 0; k < 4; ++k) {
            SDL_SetTextureBlendMode(last, k ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
            SDL_SetTextureAlphaMod(last, k ? Uint8(255 / (k + 1)) : 255);
            const SDL_FRect d{dst.x - ox + at[k][0] * ox, dst.y - oy + at[k][1] * oy, dst.w + 2 * ox, dst.h + 2 * oy};
            SDL_RenderTexture(r, last, nullptr, &d);
        }
        SDL_SetTextureColorMod(last, 255, 255, 255);
        SDL_SetTextureAlphaMod(last, 255);
        SDL_SetTextureBlendMode(last, SDL_BLENDMODE_NONE);
    }

    // Darkens from nothing at `to` (the boundary) to alpha `at_edge` at `from` (the outer edge).
    // Eased: it starts without any slope, so no line shows where it begins.
    static void fade(SDL_Renderer* r, float from, float to, float top, float bottom, float at_edge) {
        constexpr int kSteps = 24;
        SDL_Vertex v[(kSteps + 1) * 2];
        int idx[kSteps * 6];
        for (int i = 0; i <= kSteps; ++i) {
            const float t = float(i) / kSteps, x = to + (from - to) * t;
            const SDL_FColor c{0, 0, 0, at_edge * t * t * (3 - 2 * t)};
            v[i * 2] = SDL_Vertex{{x, top}, c, {0, 0}};
            v[i * 2 + 1] = SDL_Vertex{{x, bottom}, c, {0, 0}};
        }
        for (int i = 0; i < kSteps; ++i) {
            const int a = i * 2, quad[6] = {a, a + 1, a + 3, a, a + 3, a + 2};
            for (int k = 0; k < 6; ++k) idx[i * 6 + k] = quad[k];
        }
        SDL_BlendMode old;
        SDL_GetRenderDrawBlendMode(r, &old);
        SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
        SDL_RenderGeometry(r, nullptr, v, (kSteps + 1) * 2, idx, kSteps * 6);
        SDL_SetRenderDrawBlendMode(r, old);
    }

private:
    static constexpr int kLevels = 5;  // 256x224 down to 16x14
    SDL_Texture* levels_[kLevels] = {};
};

}  // namespace smbg
