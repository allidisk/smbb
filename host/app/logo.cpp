#include "app/logo.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

#include "stb_truetype.h"  // implementation lives in text.cpp

namespace smbg {
namespace {

constexpr Color kLetterColors[] = {
    {232, 48, 40},   // red
    {248, 192, 24},  // gold
    {56, 176, 72},   // green
    {40, 112, 224},  // blue
};
constexpr Color kGoldFill{248, 192, 24};
constexpr Color kWhiteFill{248, 248, 248};
constexpr Color kNintendoRed{230, 0, 18};
constexpr Color kOutline{8, 8, 16};
constexpr Color kShadow{0, 0, 0, 150};
constexpr int kOutlinePx = 1;
constexpr int kShadowDx = 2, kShadowDy = 2;

Color lighten(Color c, float t) {
    auto mix = [&](uint8_t v) { return uint8_t(v + (255 - v) * t); };
    return Color{mix(c.r), mix(c.g), mix(c.b), c.a};
}

Color darken(Color c, float t) {
    auto mix = [&](uint8_t v) { return uint8_t(v * (1.0f - t)); };
    return Color{mix(c.r), mix(c.g), mix(c.b), c.a};
}

}  // namespace

bool LogoFont::init(SDL_Renderer* renderer, const unsigned char* ttf) {
    renderer_ = renderer;
    auto* info = new stbtt_fontinfo;
    if (!stbtt_InitFont(info, ttf, stbtt_GetFontOffsetForIndex(ttf, 0))) {
        delete info;
        SDL_Log("LogoFont: failed to parse embedded font");
        return false;
    }
    info_ = info;
    return true;
}

void LogoFont::shutdown() {
    for (auto& [k, img] : cache_)
        if (img.tex) SDL_DestroyTexture(img.tex);
    cache_.clear();
    delete static_cast<stbtt_fontinfo*>(info_);
    info_ = nullptr;
}

const LogoFont::Img& LogoFont::get(std::string_view text, int px, LogoStyle style) {
    std::string key = std::string(text) + "|" + std::to_string(px) + "|" + std::to_string(int(style));
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;
    return cache_.emplace(key, rasterize(text, px, style)).first->second;
}

LogoFont::Img LogoFont::rasterize(std::string_view text, int px, LogoStyle style) {
    Img img;
    auto* info = static_cast<stbtt_fontinfo*>(info_);
    if (!info || text.empty()) return img;

    const float scale = stbtt_ScaleForPixelHeight(info, float(px));
    int ascent, descent, gap;
    stbtt_GetFontVMetrics(info, &ascent, &descent, &gap);
    const int baseline = int(std::lround(ascent * scale));
    const int pad = kOutlinePx + std::max(kShadowDx, kShadowDy) + 1;

    // Pass 1: measure.
    float pen = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        int adv, lsb;
        stbtt_GetCodepointHMetrics(info, (unsigned char)text[i], &adv, &lsb);
        pen += adv * scale;
        if (i + 1 < text.size())
            pen += stbtt_GetCodepointKernAdvance(info, (unsigned char)text[i], (unsigned char)text[i + 1]) * scale;
    }
    const int w = int(std::ceil(pen)) + pad * 2 + 2;
    const int h = int(std::lround((ascent - descent) * scale)) + pad * 2;

    // Pass 2: per-pixel letter index (-1 = empty), thresholded.
    std::vector<int> letter(size_t(w * h), -1);
    std::vector<int> top, bottom;  // per letter vertical extent, for shading
    std::vector<uint8_t> glyph;
    pen = float(pad);
    int letter_no = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const int cp = (unsigned char)text[i];
        int adv, lsb;
        stbtt_GetCodepointHMetrics(info, cp, &adv, &lsb);
        int x0, y0, x1, y1;
        stbtt_GetCodepointBitmapBoxSubpixel(info, cp, scale, scale, pen - std::floor(pen), 0, &x0, &y0, &x1, &y1);
        const int gw = x1 - x0, gh = y1 - y0;
        if (cp != ' ' && gw > 0 && gh > 0) {
            glyph.assign(size_t(gw * gh), 0);
            stbtt_MakeCodepointBitmapSubpixel(info, glyph.data(), gw, gh, gw, scale, scale,
                                              pen - std::floor(pen), 0, cp);
            int t = h, b = -1;
            for (int y = 0; y < gh; ++y)
                for (int x = 0; x < gw; ++x) {
                    if (glyph[size_t(y * gw + x)] < 128) continue;
                    const int px_ = int(std::floor(pen)) + x0 + x, py = pad + baseline + y0 + y;
                    if (px_ < 0 || px_ >= w || py < 0 || py >= h) continue;
                    letter[size_t(py * w + px_)] = letter_no;
                    t = std::min(t, py);
                    b = std::max(b, py);
                }
            top.push_back(t);
            bottom.push_back(b);
            ++letter_no;
        }
        pen += adv * scale;
        if (i + 1 < text.size())
            pen += stbtt_GetCodepointKernAdvance(info, cp, (unsigned char)text[i + 1]) * scale;
    }

    auto filled = [&](int x, int y) { return x >= 0 && y >= 0 && x < w && y < h && letter[size_t(y * w + x)] >= 0; };
    auto near_fill = [&](int x, int y) {
        for (int dy = -kOutlinePx; dy <= kOutlinePx; ++dy)
            for (int dx = -kOutlinePx; dx <= kOutlinePx; ++dx)
                if (filled(x + dx, y + dy)) return true;
        return false;
    };

    // Ink bounds (filled pixels only).
    int ix0 = w, iy0 = h, ix1 = -1, iy1 = -1;
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (letter[size_t(y * w + x)] >= 0) {
                ix0 = std::min(ix0, x); iy0 = std::min(iy0, y);
                ix1 = std::max(ix1, x); iy1 = std::max(iy1, y);
            }
    if (ix1 >= 0) img.ink = SDL_Rect{ix0, iy0, ix1 - ix0 + 1, iy1 - iy0 + 1};

    // Pass 3: compose shadow -> outline -> fill.
    SDL_Surface* surf = SDL_CreateSurface(w, h, SDL_PIXELFORMAT_RGBA32);
    if (!surf) return img;
    SDL_FillSurfaceRect(surf, nullptr, 0);
    auto put = [&](int x, int y, Color c) {
        auto* p = static_cast<uint8_t*>(surf->pixels) + y * surf->pitch + x * 4;
        p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = c.a;
    };
    const bool plain = style == LogoStyle::PlainRed;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const int li = letter[size_t(y * w + x)];
            if (plain) {
                if (li >= 0) put(x, y, kNintendoRed);
                continue;
            }
            if (li >= 0) {
                Color base = style == LogoStyle::Multicolor ? kLetterColors[li % 4]
                           : style == LogoStyle::Gold     ? kGoldFill
                                                          : kWhiteFill;
                const int t = top[size_t(li)], b = bottom[size_t(li)];
                const float rel = b > t ? float(y - t) / float(b - t) : 0.5f;
                // Two-band shading: lighter top, darker bottom edge.
                Color c = rel < 0.38f ? lighten(base, 0.28f) : (rel > 0.85f ? darken(base, 0.22f) : base);
                put(x, y, c);
            } else if (near_fill(x, y)) {
                put(x, y, kOutline);
            } else if (near_fill(x - kShadowDx, y - kShadowDy)) {
                put(x, y, kShadow);
            }
        }
    }

    img.tex = SDL_CreateTextureFromSurface(renderer_, surf);
    SDL_DestroySurface(surf);
    if (img.tex) {
        SDL_SetTextureScaleMode(img.tex, SDL_SCALEMODE_NEAREST);
        SDL_SetTextureBlendMode(img.tex, SDL_BLENDMODE_BLEND);
        img.w = w;
        img.h = h;
    }
    return img;
}

void LogoFont::draw(float x, float y, std::string_view text, int px, LogoStyle style) {
    const Img& img = get(text, px, style);
    if (!img.tex) return;
    SDL_FRect dst{std::floor(x), std::floor(y), float(img.w), float(img.h)};
    SDL_RenderTexture(renderer_, img.tex, nullptr, &dst);
}

LogoFont::Extent LogoFont::measure(std::string_view text, int px, LogoStyle style) {
    const Img& img = get(text, px, style);
    return Extent{img.w, img.h, img.ink};
}

int LogoFont::draw_centered(float center_x, float y, std::string_view text, int px, LogoStyle style) {
    const Img& img = get(text, px, style);
    if (!img.tex) return 0;
    SDL_FRect dst{std::floor(center_x - img.w * 0.5f), std::floor(y), float(img.w), float(img.h)};
    SDL_RenderTexture(renderer_, img.tex, nullptr, &dst);
    return img.h;
}

}  // namespace smbg
