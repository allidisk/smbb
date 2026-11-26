#include "app/text.hpp"

#include <algorithm>
#include <cmath>

#define STB_TRUETYPE_IMPLEMENTATION

#include "stb_truetype.h"

extern "C" {
extern const unsigned char smbg_font_press_start_2p[];
extern const unsigned long smbg_font_press_start_2p_size;
}

namespace smbg {
namespace {
constexpr int kFirst = 32, kLast = 126;
constexpr int kCols = 16;
constexpr int kRows = (kLast - kFirst + 1 + kCols - 1) / kCols;
}  // namespace

bool Font::init(SDL_Renderer* renderer) {
    stbtt_fontinfo info;
    const unsigned char* data = smbg_font_press_start_2p;
    if (!stbtt_InitFont(&info, data, stbtt_GetFontOffsetForIndex(data, 0))) {
        SDL_Log("Font: failed to parse embedded font");
        return false;
    }
    const float scale = stbtt_ScaleForMappingEmToPixels(&info, float(kCell));
    int ascent = 0, descent = 0, gap = 0;
    stbtt_GetFontVMetrics(&info, &ascent, &descent, &gap);
    const int baseline = int(std::lround(ascent * scale));

    const int aw = kCols * kCell, ah = kRows * kCell;
    std::vector<uint8_t> alpha(size_t(aw * ah), 0);
    std::vector<uint8_t> glyph(size_t(kCell * 4 * kCell * 4));

    for (int cp = kFirst; cp <= kLast; ++cp) {
        const int idx = cp - kFirst;
        const int cx = (idx % kCols) * kCell, cy = (idx / kCols) * kCell;
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBox(&info, cp, scale, scale, &x0, &y0, &x1, &y1);
        const int gw = x1 - x0, gh = y1 - y0;
        if (gw <= 0 || gh <= 0 || gw > kCell * 4 || gh > kCell * 4) continue;
        std::fill(glyph.begin(), glyph.end(), 0);
        stbtt_MakeCodepointBitmap(&info, glyph.data(), gw, gh, kCell * 4, scale, scale, cp);
        for (int y = 0; y < gh; ++y) {
            for (int x = 0; x < gw; ++x) {
                const int px = x0 + x, py = baseline + y0 + y;
                if (px < 0 || px >= kCell || py < 0 || py >= kCell) continue;
                // Hard threshold: the font is designed on an 8px grid, keep it crisp.
                if (glyph[size_t(y * kCell * 4 + x)] >= 128) alpha[size_t((cy + py) * aw + cx + px)] = 255;
            }
        }
    }

    SDL_Surface* surf = SDL_CreateSurface(aw, ah, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return false;
    for (int y = 0; y < ah; ++y) {
        auto* row = static_cast<uint8_t*>(surf->pixels) + y * surf->pitch;
        for (int x = 0; x < aw; ++x) {
            row[x * 4 + 0] = 255;
            row[x * 4 + 1] = 255;
            row[x * 4 + 2] = 255;
            row[x * 4 + 3] = alpha[size_t(y * aw + x)];
        }
    }
    atlas_ = SDL_CreateTextureFromSurface(renderer, surf);
    SDL_DestroySurface(surf);
    if (!atlas_) return false;
    SDL_SetTextureScaleMode(atlas_, SDL_SCALEMODE_NEAREST);
    SDL_SetTextureBlendMode(atlas_, SDL_BLENDMODE_BLEND);
    return true;
}

void Font::shutdown() {
    if (atlas_) SDL_DestroyTexture(atlas_);
    atlas_ = nullptr;
}

void Font::draw(SDL_Renderer* r, float x, float y, std::string_view text, Color c, int scale) const {
    if (!atlas_) return;
    SDL_SetTextureColorMod(atlas_, c.r, c.g, c.b);
    SDL_SetTextureAlphaMod(atlas_, c.a);
    const float s = float(kCell * scale);
    float pen = x;
    for (char ch : text) {
        int cp = static_cast<unsigned char>(ch);
        if (cp < kFirst || cp > kLast) cp = '?';
        if (cp != ' ') {
            const int idx = cp - kFirst;
            SDL_FRect src{float((idx % kCols) * kCell), float((idx / kCols) * kCell), float(kCell),
                          float(kCell)};
            SDL_FRect dst{std::floor(pen), std::floor(y), s, s};
            SDL_RenderTexture(r, atlas_, &src, &dst);
        }
        pen += s;
    }
}

void Font::draw_shadowed(SDL_Renderer* r, float x, float y, std::string_view text, Color c,
                         int scale) const {
    draw(r, x + float(scale), y + float(scale), text, Color{0, 0, 0, uint8_t(c.a * 3 / 4)}, scale);
    draw(r, x, y, text, c, scale);
}

void Font::draw_centered(SDL_Renderer* r, float center_x, float y, std::string_view text, Color c,
                         int scale, bool shadow) const {
    const float x = std::floor(center_x - width(text, scale) * 0.5f);
    if (shadow)
        draw_shadowed(r, x, y, text, c, scale);
    else
        draw(r, x, y, text, c, scale);
}

std::vector<std::string> Font::wrap(std::string_view text, size_t max_chars) {
    std::vector<std::string> lines;
    std::string line;
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find(' ', i);
        if (j == std::string_view::npos) j = text.size();
        std::string_view word = text.substr(i, j - i);
        if (!line.empty() && line.size() + 1 + word.size() > max_chars) {
            lines.push_back(line);
            line.clear();
        }
        if (!line.empty()) line += ' ';
        line += word;
        i = j + 1;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

}  // namespace smbg
