#include "app/enhanced_nes.hpp"

#include <algorithm>
#include <cstdlib>
#include <cmath>

#include "nes/compositor.hpp"
#include "nes/nes.hpp"

namespace smbg {

namespace {
// Widescreen (M7): up to kMaxExt extra pixels on each side of the original 256.
constexpr int kMaxExt = 72, kMaxW = 256 + 2 * kMaxExt;
constexpr int kRowW = kMaxW + 8;      // a line's background (texture pitch), plus 8 spare pixels for the sub-pixel shift
constexpr int kStripH = 244;          // a band strip: its lines plus padding rows
constexpr int kCellW = 10, kCellH = 18;  // a sprite cell: 8x16 plus a transparent border
// The scene is drawn into a picture at exactly kScale times the NES resolution with plain
// nearest-neighbour sampling, so every quad lands on whole pixels (no seams between bands
// or sprites, no shimmer) while positions still move in 1/kScale-pixel steps. That one
// picture is then scaled to the window with pixel-art filtering.
constexpr int kScale = 4;
// Widescreen: how dark the area past a hard boundary gets at the picture's edge (alpha).
constexpr float kFadeMax = 0.6f;

uint8_t pal_entry(const nes::FrameCapture::Line& l, int i) {
    i &= 0x1F;
    if ((i & 0x13) == 0x10) i &= ~0x10;
    return l.palette[size_t(i)] & 0x3F;
}
uint32_t rgba(const nes::FrameCapture::Line& l, uint8_t col) {
    const uint8_t grey = (l.mask & 1) ? 0x30 : 0x3F;
    return nes::palette_rgba()[size_t(((col & grey) | ((l.mask & 0xE0) << 1)) & 0x1FF)];
}
// Linear vertical plane position (two nametables of 240 lines) of a line's first pixel;
// -1 when the line sits in the attribute rows (no sensible blend).
int linear_y(const nes::LineScroll& s) {
    const int cy = (s.y >> 3) & 31;
    if (cy >= 30) return -1;
    return ((s.y >> 8) & 1) * 240 + cy * 8 + (s.y & 7);
}
int to_ppu_y(int lin) {  // back to the PPU layout (256 per nametable)
    lin = ((lin % 480) + 480) % 480;
    const int nty = lin >= 240 ? 1 : 0;
    return nty * 256 + (lin - nty * 240);
}
int wrap(int d, int m) {  // signed difference in [-m/2, m/2)
    d %= m;
    if (d < -m / 2) d += m;
    if (d >= m / 2) d -= m;
    return d;
}
double frac(double v) { return v - std::floor(v); }
}  // namespace

EnhancedNesView::~EnhancedNesView() {
    for (SDL_Texture* t : strips_) SDL_DestroyTexture(t);
    for (SDL_Texture* t : masked_tex_)
        if (t) SDL_DestroyTexture(t);
    for (SDL_Texture* t : {back_, sprites_, scene_, side_tex_})
        if (t) SDL_DestroyTexture(t);
}

void EnhancedNesView::push(const nes::FrameCapture& c) {
    const bool iris = options.iris && c.iris.phase == 1;
    if (iris && have_ > 0 && cur_.iris.phase == 0) frozen_ = cur_, frozen_ok_ = true;
    prev_ = std::move(cur_);
    if (iris && frozen_ok_) cur_ = frozen_, cur_.iris = c.iris;
    else cur_ = c;
    have_ = std::min(have_ + 1, 2);
    if (have_ >= 2) nes::pair_sprites(prev_, cur_, pair_, options.wide > 0);
}

// Over the finished picture (window pixels): black outside a circle.
void EnhancedNesView::draw_iris(SDL_Renderer* r, const SDL_FRect& out, double alpha, double shift, int ext, int crop_y, int crop_h) {
    const auto& I = cur_.iris;
    if (!options.iris || I.phase == 0) return;
    const bool same = have_ >= 2 && prev_.iris.phase == I.phase;
    const double from = same ? prev_.iris.t : I.phase == 1 ? 0.0 : 1.0;
    const double t = I.phase == 2 ? 1.0 : from + (I.t - from) * alpha;
    SDL_Rect whole{int(std::floor(out.x)), int(std::floor(out.y)), int(std::ceil(out.x + out.w)) - int(std::floor(out.x)), int(std::ceil(out.y + out.h)) - int(std::floor(out.y))};
    SDL_SetRenderClipRect(r, &whole);
    SDL_SetRenderDrawBlendMode(r, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    const double s = out.h / crop_h;
    const double cx = out.x + (I.x + ext - shift) * s, cy = out.y + (I.y - crop_y) * s;
    // To the farthest corner, and a little more; it slows down as it closes on him, and starts slowly as it opens.
    const double far_x = std::max(cx - out.x, out.x + out.w - cx), far_y = std::max(cy - out.y, out.y + out.h - cy);
    const double full = std::hypot(far_x, far_y) + 4;
    const double k = 1.0 - t, radius = t >= 1.0 ? 0.0 : full * k * k * (1.0 + 0.35 * t);
    if (radius < 0.75) {
        SDL_RenderFillRect(r, &out);
    } else if (radius < full) {
        // Two rings: a soft edge of about a pixel and a half, then black far past the corners.
        constexpr int kN = 180;
        std::vector<SDL_Vertex> v;
        std::vector<int> idx;
        const double rings[3] = {radius - 0.75, radius + 0.75, full * 2.5};
        for (int i = 0; i <= kN; ++i) {
            const double a = i * 2 * 3.14159265358979 / kN, c = std::cos(a), sn = std::sin(a);
            for (int q = 0; q < 3; ++q)
                v.push_back(SDL_Vertex{{float(cx + c * rings[q]), float(cy + sn * rings[q])}, {0, 0, 0, q ? 1.0f : 0.0f}, {0, 0}});
            if (i == kN) break;
            for (int q = 0; q < 2; ++q) {
                const int a0 = i * 3 + q, b0 = a0 + 3;
                idx.insert(idx.end(), {a0, a0 + 1, b0, b0, a0 + 1, b0 + 1});
            }
        }
        SDL_RenderGeometry(r, nullptr, v.data(), int(v.size()), idx.data(), int(idx.size()));
    }
    SDL_SetRenderClipRect(r, nullptr);
}

SDL_Texture* EnhancedNesView::make_texture(int w, int h) {
    SDL_Texture* t = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (t) {
        SDL_SetTextureScaleMode(t, SDL_SCALEMODE_NEAREST);  // drawn at a whole-number scale (kScale)
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
    }
    return t;
}

void EnhancedNesView::ensure_textures(SDL_Renderer* r) {
    if (renderer_ == r && back_) return;
    renderer_ = r;
    back_ = make_texture(1, 240);
    scene_ = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_TARGET, kMaxW * kScale, 240 * kScale);
    if (scene_) SDL_SetTextureScaleMode(scene_, SDL_SCALEMODE_PIXELART);  // sharp at any window scale
    sprites_ = make_texture(kCellW, kCellH * kCells);
    back_px_.assign(240, 0);
    sp_px_.assign(size_t(kCellW * kCellH * kCells), 0);
    strip_px_.assign(size_t(kRowW * kStripH), 0);
}

void EnhancedNesView::draw(SDL_Renderer* r, const SDL_FRect& dst, double alpha, int crop_y, int crop_h) {
    if (!have_) return;
    ensure_textures(r);
    alpha = std::clamp(alpha, 0.0, 1.0);
    const bool blend = options.interpolate && have_ >= 2;
    const auto& C = cur_;
    const auto& P = prev_;
    // Everything below draws into scene_ at kScale; the last step scales it into dst.
    const SDL_FRect out = dst;
    SDL_Texture* prev_target = SDL_GetRenderTarget(r);
    SDL_SetRenderTarget(r, scene_);
    SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
    SDL_RenderClear(r);
    const double sx = kScale, sy = kScale, top = 0;
    // Widescreen: `ext` more pixels on each side; scene x 0 is the original left edge - ext.
    const int ext = std::clamp(options.wide, 0, kMaxExt), W = 256 + 2 * ext, row_w = W + 8;
    const bool wide = ext > 0 && C.wide.valid;  // the game's patch layer placed the sprites
    // Games that keep the whole level (WideBg): the view stops at the level's ends, so near
    // them it's shifted from the screen-centred one (blended between frames like the scroll).
    const bool level = ext > 0 && C.bg.valid;
    double shift = level ? C.bg.shift(ext) : 0;
    if (level && blend && P.bg.valid && std::abs(C.bg.level_x - P.bg.level_x) <= 16)
        shift = P.bg.shift(ext) + (shift - P.bg.shift(ext)) * alpha;
    const SDL_FRect area{0, 0, float(W * kScale), float(240 * kScale)};
    auto q = [](double v) { return float(std::lround(v)); };  // whole scene pixels

    // ---- per line: blended scroll, backdrop
    LinePos pos[240];
    for (int y = 0; y < 240; ++y) {
        const auto& cl = C.lines[size_t(y)];
        LinePos& lp = pos[y];
        lp.raw = cl.raw && cl.raw_index < C.raw_pixels.size();
        const nes::LineScroll sc = nes::line_scroll(C, y);
        const int ly_c = linear_y(sc);
        lp.x = sc.x;
        lp.y = ly_c >= 0 ? ly_c : -1;
        lp.ppu_y = sc.y;
        lp.snap = true;
        if (blend && !lp.raw && sc.rendering && ly_c >= 0 && !P.lines[size_t(y)].raw) {
            const nes::LineScroll sp = nes::line_scroll(P, y);
            const int ly_p = linear_y(sp);
            if (sp.rendering && ly_p >= 0) {
                const int dx = wrap(sc.x - sp.x, 512), dy = wrap(ly_c - ly_p, 480);
                if (std::abs(dx) <= 16 && std::abs(dy) <= 16) {
                    lp.snap = false;
                    lp.x = sp.x + dx * alpha;
                    lp.y = ly_p + dy * alpha;
                }
            }
        }
        if (level && y < C.bg.line_end) lp.x += shift;
        // (Raw lines cover it with their own pixels, except in a widescreen extension.)
        back_px_[size_t(y)] = (cl.mask & 0x18) && (!lp.raw || options.wide > 0) ? rgba(cl, pal_entry(cl, 0)) : rgba(cl, cl.off_color);
    }

    // One line's background row (W + 8 px) at its blended integer position; `dy` rows below
    // it for padding. Raw lines: the PPU's own pixels (opaque; their extensions show the
    // backdrop). Widescreen: a status bar's extensions are left out (the backdrop shows), and
    // left of where the area starts there's no level: its first 16 px repeat there instead
    // (the ground and sky go on).
    const int hud_top = wide ? C.wide.hud_top : 0;
    const bool area_edge = wide && C.wide.area_start != nes::WideInfo::kNone && C.wide.area_start > -ext;
    auto fill_row = [&](uint32_t* row, int line, int dy) {
        std::fill(row, row + kRowW, 0u);
        const auto& cl = C.lines[size_t(line)];
        if (pos[line].raw) {
            const auto& src = C.raw_pixels[cl.raw_index];
            // A strip with its own scroll (water): 256 px in memory, repeating.
            if (level && line >= C.bg.line_end && line < C.bg.hud_line) {
                for (int x = 0; x < row_w; ++x) row[x] = nes::palette_rgba()[size_t(src[size_t((x - ext) & 255)] & 0x1FF)];
                return;
            }
            const int at = ext - (level && line < C.bg.line_end ? int(std::lround(shift)) : 0);
            for (int x = 0; x < 264; ++x)
                if (at + x >= 0 && at + x < row_w && (x < 256 || !level)) row[at + x] = nes::palette_rgba()[size_t(src[size_t(std::min(x, 255))] & 0x1FF)];
            return;
        }
        if (C.chr.empty() || !(cl.mask & 0x08)) return;
        const int ix = int(std::floor(pos[line].x)) - ext;
        const int py = pos[line].y >= 0 ? to_ppu_y(int(std::floor(pos[line].y)) + dy) : pos[line].ppu_y;
        int cur_tile = -1;
        uint8_t pix[8] = {}, tpal = 0;
        if (level && line < C.bg.line_end) {
            // Inside the screen (but for its edge columns, which the game is redrawing): the
            // nametable, like always. Around it: the level itself.
            const int scroll = nes::line_scroll(C, line).x;
            const int lx0 = C.bg.level_x + wrap(int(std::floor(pos[line].x)) - scroll, 512) - ext;
            const int ly = ((((py >> 8) & 1) * 240 + (py & 255)) % 480 + 480) % 480, r8 = ly >> 3;
            const auto& chr = C.chr[std::min<size_t>(C.bg.chr >= 0 ? size_t(C.bg.chr) : cl.chr, C.chr.size() - 1)];
            const int base = (cl.ctrl & 0x10) ? 0x1000 : 0;
            int cur = INT32_MIN;
            for (int x = 0; x < row_w; ++x) {
                const int lx = lx0 + x;
                if (lx < 0 || lx >= C.bg.level_w) {
                    row[x] = 0xFF000000u;  // past the level's ends
                    continue;
                }
                if ((lx >> 3) != cur) {
                    cur = lx >> 3;
                    const int sx8 = cur * 8 - C.bg.level_x, k = cur - C.bg.col0;
                    if (sx8 >= 8 && sx8 <= 240) {
                        nes::bg_tile_row(C, line, ((scroll + sx8) >> 3) & 63, py, pix, &tpal);
                    } else if (k >= 0 && k < C.bg.cols && r8 < nes::WideBg::kRows) {
                        const size_t at = size_t(k * nes::WideBg::kRows + r8);
                        const int a = base + C.bg.tile[at] * 16 + (ly & 7);
                        tpal = C.bg.pal[at];
                        for (int b = 0; b < 8; ++b)
                            pix[b] = uint8_t(((chr[size_t(a)] >> (7 - b)) & 1) | (((chr[size_t(a + 8)] >> (7 - b)) & 1) << 1));
                    } else {
                        std::fill(std::begin(pix), std::end(pix), uint8_t(0));
                    }
                }
                if (const uint8_t p = pix[lx & 7]) row[x] = rgba(cl, pal_entry(cl, tpal * 4 + p));
            }
            return;
        }
        int x0 = 0, x1 = row_w;
        if (ext > 0 && C.bg.pillars && line < C.bg.rows_end) {
            // A one-screen room: what touches its edges goes on, mirrored, up to the first empty tile.
            const int scroll = int(std::floor(pos[line].x));
            const int ly = ((((py >> 8) & 1) * 240 + (py & 255)) % 480 + 480) % 480;
            for (int side = 0; side < 2; ++side) {
                if (const int every = (ly >> 4) < 27 ? C.bg.row_repeat[size_t(side)][size_t(ly >> 4)] : 0) {
                    for (int t = 0; t * 8 < ext; ++t) {
                        const int at = side ? 32 - every / 8 + t % (every / 8) : every / 8 - 1 - t % (every / 8);
                        uint8_t tpix[8], tp = 0;
                        nes::bg_tile_row(C, line, (scroll >> 3) + at, py, tpix, &tp);
                        for (int k = 0; k < 8; ++k) {
                            const int x = (side ? ext + 256 + t * 8 : ext - 8 - t * 8) + k;
                            if (x >= 0 && x < row_w && tpix[k]) row[x] = rgba(cl, pal_entry(cl, tp * 4 + tpix[k]));
                        }
                    }
                    continue;
                }
                for (int t = 0; t * 8 < ext; ++t) {
                    const int col = (scroll >> 3) + (side ? 31 - t : t);
                    uint8_t tpix[8], tp = 0;
                    bool empty = true;
                    if (C.bg.mirror_on) {
                        if (t >= 32 || !(C.bg.mirror[size_t(side)][size_t(std::min(ly >> 3, 53))] >> t & 1)) continue;
                        empty = false;
                    }
                    for (int k = 0; k < 8 && empty; ++k) {
                        nes::bg_tile_row(C, line, col, (py & ~7) | k, tpix, &tp);
                        empty = std::all_of(tpix, tpix + 8, [](uint8_t p) { return p == 0; });
                    }
                    if (empty) break;
                    nes::bg_tile_row(C, line, col, py, tpix, &tp);
                    for (int k = 0; k < 8; ++k) {
                        const int x = side ? ext + 256 + t * 8 + k : ext - 1 - t * 8 - k;
                        const uint8_t p = tpix[side ? 7 - k : k];
                        if (x >= 0 && x < row_w && p) row[x] = rgba(cl, pal_entry(cl, tp * 4 + p));
                    }
                }
            }
            x0 = ext, x1 = ext + 256;
        }
        if (line < hud_top) x0 = ext, x1 = ext + 264;
        const bool edge = area_edge && line >= hud_top;
        const int start = edge ? (nes::line_scroll(C, line).x + C.wide.area_start) & 511 : 0;  // the area's x 0 in the plane
        for (int x = x0; x < x1; ++x) {
            int px = (ix + x) & 511;
            if (edge) {
                // Left of the start: at most the extension (plus the row's spare) before it.
                const int d = (px - start) & 511;
                if (d >= 512 - (ext + 16)) {
                    if (!((C.wide.start_terrain >> (line >> 4)) & 1)) continue;  // sky (the backdrop)
                    px = (start + (d & 15)) & 511;
                }
            }
            if ((px >> 3) != cur_tile) {
                cur_tile = px >> 3;
                nes::bg_tile_row(C, line, cur_tile, py, pix, &tpal);
            }
            if (const uint8_t p = pix[px & 7]) row[x] = rgba(cl, pal_entry(cl, tpal * 4 + p));
        }
    };

    // ---- bands: runs of lines with the same sub-pixel offset (and raw-ness)
    struct Band {
        int y0, y1;
        double fx, fy;
        bool raw;
        SDL_Texture* tex;
    };
    std::vector<Band> bands;
    for (int y0 = crop_y; y0 < crop_y + crop_h;) {
        const double fx = pos[y0].raw ? 0 : frac(pos[y0].x), fy = pos[y0].raw || pos[y0].y < 0 ? 0 : frac(pos[y0].y);
        int y1 = y0 + 1;
        while (y1 < crop_y + crop_h && pos[y1].raw == pos[y0].raw) {
            const double gx = pos[y1].raw ? 0 : frac(pos[y1].x), gy = pos[y1].raw || pos[y1].y < 0 ? 0 : frac(pos[y1].y);
            if (std::fabs(gx - fx) > 1e-6 || std::fabs(gy - fy) > 1e-6) break;
            ++y1;
        }
        bands.push_back(Band{y0, y1, fx, fy, pos[y0].raw, nullptr});
        y0 = y1;
    }
    // Strip textures: row 0 repeats the first line, rows 1..n are the band, then two rows
    // continuing below it (the sub-pixel shift shows a sliver of the next row).
    while (strips_.size() < bands.size()) strips_.push_back(make_texture(kRowW, kStripH));
    for (size_t b = 0; b < bands.size(); ++b) {
        Band& bd = bands[b];
        bd.tex = strips_[b];
        const int n = bd.y1 - bd.y0;
        fill_row(&strip_px_[0], bd.y0, 0);
        for (int i = 0; i < n; ++i) fill_row(&strip_px_[size_t((1 + i) * kRowW)], bd.y0 + i, 0);
        for (int k = 1; k <= 2; ++k) fill_row(&strip_px_[size_t((n + k) * kRowW)], bd.y1 - 1, bd.raw ? 0 : k);
        SDL_Rect rows{0, 0, kRowW, n + 3};
        SDL_UpdateTexture(bd.tex, &rows, strip_px_.data(), kRowW * 4);
    }

    // ---- sprites: pair each with the previous frame's, blend positions
    struct Spr {
        double x, y;
        int idx;
        bool behind;
    };
    std::vector<Spr> spr;
    const int h = (C.lines[120].ctrl & 0x20) ? 16 : 8;
    std::fill(sp_px_.begin(), sp_px_.end(), 0u);
    for (int i = 0; i < 64; ++i) {
        const int y = C.sprite_y(i, wide);
        if (y >= 239) continue;
        const uint8_t tile = C.oam[size_t(i * 4 + 1)], attr = C.oam[size_t(i * 4 + 2)];
        const int x = C.sprite_x(i, wide);
        if (!level && (x <= -8 - ext || x >= 256 + ext)) continue;
        double bx = x, by = y;
        if (blend) {
            const int best = pair_[i];  // see nes::pair_sprites (computed once per game frame)
            if (best >= 0) {
                const int px = P.sprite_x(best, wide), py = P.sprite_y(best, wide);
                bx = px + (x - px) * alpha;
                by = py + (y - py) * alpha;
            }
        }
        bx += (wide && (C.wide.hud >> i & 1)) ? ext : ext - shift;  // into scene coordinates
        // Its pixels: each row with the palette and CHR banks of the line it's drawn on, as the
        // PPU fetches them (SMB3 switches banks for its status bar, where a sprite's lower rows
        // then come out blank).
        if (C.chr.empty() || !(C.lines[size_t(std::min(239, y + 1))].mask & 0x10)) continue;
        // A custom pose: its part of the cell instead of the tile, in this sprite's palette.
        const PoseSheet::Cell* pose = nullptr;
        if (options.poses && C.pose.id && h == 8 && i >= C.pose.slot && i < C.pose.slot + 8) pose = options.poses->cell(C.pose.id, C.pose.big);
        const PoseSheet::Cell* own = pose && C.pose.id == 5 ? options.poses->carry(C.pose.frame, C.pose.big) : nullptr;
        if (own) pose = own;  // (a drawing for this very frame)
        // Carrying: a pose that stops above his feet goes on with the game's own legs (which walk).
        const bool legs = pose && C.pose.id == 5 && pose->end < PoseSheet::kH;
        if (pose && !own && C.pose.moving && !legs) pose = nullptr;
        const int pose_rows = !pose ? 0 : legs ? std::clamp(pose->end - ((i - C.pose.slot) >> 1) * 8, 0, 8) : 8;
        for (int rr0 = 0; rr0 < pose_rows; ++rr0) {
            const auto& cl = C.lines[size_t(std::min(239, y + 1 + rr0))];
            const int part = i - C.pose.slot;
            for (int px = 0; px < 8; ++px) {
                const int cx = (part & 1) * 8 + px, cy = (part >> 1) * 8 + rr0;
                const int col = pose->px[size_t(cy * PoseSheet::kW + (C.pose.mirror ? 15 - cx : cx))];
                if (col) sp_px_[size_t((i * kCellH + 1 + rr0) * kCellW + 1 + px)] = rgba(cl, pal_entry(cl, 16 + (attr & 3) * 4 + col));
            }
        }
        for (int rr0 = pose_rows; rr0 < h; ++rr0) {
            const auto& cl = C.lines[size_t(std::min(239, y + 1 + rr0))];
            const auto& chr = C.chr[std::min<size_t>(cl.chr, C.chr.size() - 1)];
            const int rr = (attr & 0x80) ? h - 1 - rr0 : rr0;
            int addr;
            if (h == 16) addr = ((tile & 1) ? 0x1000 : 0) | ((tile & 0xFE) << 4) | ((rr & 8) << 1) | (rr & 7);
            else addr = ((cl.ctrl & 0x08) ? 0x1000 : 0) | (tile << 4) | (rr & 7);
            const uint8_t lo = chr[size_t(addr)], hi = chr[size_t(addr + 8)];
            uint8_t cols[8];
            for (int px = 0; px < 8; ++px) {
                const int bit = (attr & 0x40) ? px : 7 - px;
                cols[px] = uint8_t(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
            }
            if (legs && i >= C.pose.slot && i < C.pose.slot + 8) {
                // The game's own hands (skin) below the pose: gone, or trousers where they're in front of them.
                const bool right = (i - C.pose.slot) & 1;
                bool inside = false;
                for (int k = 0; k < 8; ++k) {
                    uint8_t& v = cols[right ? 7 - k : k];
                    if (v == 2) v = inside ? 1 : 0;
                    else inside |= v != 0;
                }
            }
            for (int px = 0; px < 8; ++px) {
                const uint8_t col = cols[px];
                if (col)
                    sp_px_[size_t((i * kCellH + 1 + rr0) * kCellW + 1 + px)] = rgba(cl, pal_entry(cl, 16 + (attr & 3) * 4 + col));
            }
        }
        if (wide && C.wide.fade[size_t(i)]) {  // fading in: see-through (never fully, so it still counts as drawn)
            const uint32_t a = uint32_t(std::max(1, 255 - C.wide.fade[size_t(i)])) << 24;
            for (int rr0 = 0; rr0 < h; ++rr0)
                for (int px = 0; px < 8; ++px) {
                    uint32_t& v = sp_px_[size_t((i * kCellH + 1 + rr0) * kCellW + 1 + px)];
                    if (v >> 24) v = (v & 0x00FFFFFFu) | a;
                }
        }
        spr.push_back(Spr{bx, by, i, (attr & 0x20) != 0});
    }
    if (!options.no_flicker) {
        // The PPU's 8-per-line limit: drop sprites beyond the 8th on any of their lines.
        int count[240] = {};
        std::vector<Spr> kept;
        for (const auto& s : spr) {
            bool ok = true;
            const int y0 = C.oam[size_t(s.idx * 4)] + 1;
            for (int y = y0; y < y0 + h && y < 240; ++y) ok &= count[y] < 8;
            if (!ok) continue;
            for (int y = y0; y < y0 + h && y < 240; ++y) ++count[y];
            kept.push_back(s);
        }
        spr = kept;
    }
    // The patch layer's own sprites (checkpoint flags), behind the game's.
    for (int k = 0; k < C.extra_count && !C.chr.empty(); ++k) {
        const auto& e = C.extra[size_t(k)];
        if (e.y < 0 || e.y > 231 || e.x <= -8 - ext - 16 || e.x >= 256 + ext + 16) continue;
        double bx = e.x, by = e.y;
        if (blend && k < P.extra_count && (P.extra[size_t(k)].tile == e.tile || e.flag) && P.extra[size_t(k)].flag == e.flag && !P.extra[size_t(k)].cloud == !e.cloud && std::abs(P.extra[size_t(k)].x - e.x) <= 16) {
            bx = P.extra[size_t(k)].x + (bx - P.extra[size_t(k)].x) * alpha;
            by = P.extra[size_t(k)].y + (by - P.extra[size_t(k)].y) * alpha;
        }
        for (int rr = 0; e.cloud && options.poses && rr < 8; ++rr)
            for (int px = 0; px < 8; ++px)
                if (const uint32_t v = options.poses->cloud((e.cloud - 1) >> 2, ((e.cloud - 1) & 1) * 8 + px, (((e.cloud - 1) >> 1) & 1) * 8 + rr))
                    sp_px_[size_t(((64 + k) * kCellH + 1 + rr) * kCellW + 1 + px)] = v;
        for (int rr = 0; e.flag && options.poses && rr < 8; ++rr)
            for (int px = 0; px < 8; ++px)
                if (const uint32_t v = options.poses->flags().at(e.palette, e.tile, ((e.flag - 1) % 3) * 8 + px, ((e.flag - 1) / 3) * 8 + rr))
                    sp_px_[size_t(((64 + k) * kCellH + 1 + rr) * kCellW + 1 + px)] = v;
        for (int rr = 0; !e.cloud && !e.flag && rr < 8; ++rr) {
            const auto& cl = C.lines[size_t(std::min(239, e.y + rr))];
            const auto& chr = C.chr[std::min<size_t>(cl.chr, C.chr.size() - 1)];
            const int addr = (((cl.ctrl & (e.bg ? 0x10 : 0x08)) ? 0x1000 : 0) | (e.tile << 4)) + rr;
            for (int px = 0; px < 8; ++px) {
                const int col = ((chr[size_t(addr)] >> (7 - px)) & 1) | (((chr[size_t(addr + 8)] >> (7 - px)) & 1) << 1);
                if (!col) continue;
                uint32_t v = rgba(cl, pal_entry(cl, (e.bg ? 0 : 16) + e.palette * 4 + col));
                if (e.dim) v = (v & 0xFF000000u) | ((v >> 1) & 0x007F7F7Fu);
                sp_px_[size_t(((64 + k) * kCellH + 1 + rr) * kCellW + 1 + px)] = v;
            }
        }
        spr.push_back(Spr{bx + ext - shift, by, 64 + k, false});
    }
    // Which sprite is in front: the lower sprite number, as the PPU has it, or (for a game that
    // rotates its objects' sprites every frame) a steady order from the patch layer, so that
    // overlapping objects don't swap places each frame. The patch layer's own sprites stay behind.
    const auto key = [&](const Spr& o) {
        if (o.idx >= 64) return 64 * 256 + o.idx;
        return (wide && C.wide.ranked ? C.wide.rank[size_t(o.idx)] * 64 : 0) + o.idx;
    };
    std::stable_sort(spr.begin(), spr.end(), [&](const Spr& a, const Spr& b) { return key(a) < key(b); });
    SDL_UpdateTexture(back_, nullptr, back_px_.data(), 4);
    SDL_UpdateTexture(sprites_, nullptr, sp_px_.data(), kCellW * 4);

    // ---- draw, clipped to the destination
    SDL_Rect clip{0, crop_y * kScale, W * kScale, crop_h * kScale};
    SDL_SetRenderClipRect(r, &clip);
    SDL_RenderTexture(r, back_, nullptr, &area);
    // The PPU's sprite priority: at each pixel the lowest-numbered sprite with a solid pixel
    // wins, and only then does its priority decide against the background. So a "behind"
    // sprite also hides higher-numbered front sprites there, letting the background show
    // through: SMB3 hides things coming out of blocks and going into pipes this way. Drawing
    // by layer can't do that, so a front sprite overlapping a lower-numbered behind sprite is
    // drawn from a copy (at scene resolution) with those pixels taken out.
    const int cw = kCellW * kScale, ch = (h + 2) * kScale;  // a sprite cell in scene pixels
    auto cell_x = [&](const Spr& o) { return int(q((o.x - 1) * sx)); };
    auto cell_y = [&](const Spr& o) { return int(q(o.y * sy)); };
    bool masked[kCells] = {};  // OAM slots drawn from a masked copy
    for (size_t a = 0; a < spr.size(); ++a) {
        const Spr& f = spr[a];
        if (f.behind) continue;
        const int fx = cell_x(f), fy = cell_y(f);
        bool any = false;
        for (const Spr& b : spr) {
            if (!b.behind || key(b) >= key(f)) continue;
            const int bx = cell_x(b), by = cell_y(b);
            if (bx < fx + cw && fx < bx + cw && by < fy + ch && fy < by + ch) any = true;
        }
        static const bool off = std::getenv("SMBG_NO_SPRITE_PRIORITY") != nullptr;  // testing: drawing by layer only
        if (!any || off) continue;
        if (!masked_tex_[size_t(f.idx)]) {
            masked_tex_[size_t(f.idx)] = SDL_CreateTexture(r, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, kCellW * kScale, kCellH * kScale);
            SDL_SetTextureScaleMode(masked_tex_[size_t(f.idx)], SDL_SCALEMODE_NEAREST);
            SDL_SetTextureBlendMode(masked_tex_[size_t(f.idx)], SDL_BLENDMODE_BLEND);
        }
        mask_px_.assign(size_t(kCellW * kScale * kCellH * kScale), 0u);
        for (int v = 0; v < ch; ++v)
            for (int u = 0; u < cw; ++u) {
                const uint32_t px = sp_px_[size_t((f.idx * kCellH + v / kScale) * kCellW + u / kScale)];
                if (!(px >> 24)) continue;
                bool hidden = false;
                for (const Spr& b : spr) {
                    if (!b.behind || key(b) >= key(f)) continue;
                    const int ub = fx + u - cell_x(b), vb = fy + v - cell_y(b);
                    if (ub < 0 || vb < 0 || ub >= cw || vb >= ch) continue;
                    if (sp_px_[size_t((b.idx * kCellH + vb / kScale) * kCellW + ub / kScale)] >> 24) {
                        hidden = true;
                        break;
                    }
                }
                if (!hidden) mask_px_[size_t(v * kCellW * kScale + u)] = px;
            }
        SDL_UpdateTexture(masked_tex_[size_t(f.idx)], nullptr, mask_px_.data(), kCellW * kScale * 4);
        masked[f.idx] = true;
    }
    // Sprites only show on lines where the game has them switched on (PPUMASK bit 4): SMB3 turns
    // them off for its status bar, so anything falling past the playfield's bottom edge is cut
    // off there. Drawn once per run of such lines, clipped to it.
    std::vector<std::pair<int, int>> sprite_lines;  // [first, last] lines
    for (int y = crop_y; y < crop_y + crop_h; ++y) {
        if (!(C.lines[size_t(y)].mask & 0x10)) continue;
        if (!sprite_lines.empty() && sprite_lines.back().second == y - 1) sprite_lines.back().second = y;
        else sprite_lines.push_back({y, y});
    }
    auto draw_sprites = [&](bool behind) {
        for (const auto& [y0, y1] : sprite_lines) {
            const int ya = int(std::lround(top + y0 * sy)), yb = int(std::lround(top + (y1 + 1) * sy));
            SDL_Rect run{clip.x, ya, clip.w, yb - ya}, both;
            if (!SDL_GetRectIntersection(&run, &clip, &both)) continue;
            SDL_SetRenderClipRect(r, &both);
            for (auto it = spr.rbegin(); it != spr.rend(); ++it) {  // lower slots on top
                if (it->behind != behind) continue;
                SDL_FRect d{q((it->x - 1) * sx), q(it->y * sy), float(kCellW * sx), float((h + 2) * sy)};
                if (!behind && masked[it->idx]) {
                    const SDL_FRect s{0, 0, float(cw), float(ch)};
                    SDL_RenderTexture(r, masked_tex_[size_t(it->idx)], &s, &d);
                    continue;
                }
                SDL_FRect s{0, float(it->idx * kCellH), float(kCellW), float(h + 2)};
                SDL_RenderTexture(r, sprites_, &s, &d);
            }
        }
        SDL_SetRenderClipRect(r, &clip);
    };
    auto draw_bands = [&](bool raw) {
        for (const Band& bd : bands) {
            if (bd.raw != raw) continue;
            // Band edges on whole screen pixels, so neighbouring bands meet without a seam.
            const int ya = int(std::lround(top + bd.y0 * sy)), yb = int(std::lround(top + bd.y1 * sy));
            SDL_Rect band{clip.x, ya, clip.w, yb - ya}, both;
            if (!SDL_GetRectIntersection(&band, &clip, &both)) continue;
            SDL_SetRenderClipRect(r, &both);
            const int n = bd.y1 - bd.y0;
            SDL_FRect s{0, 1, float(row_w), float(n + 1)};
            SDL_FRect d{q(-bd.fx * sx), q((bd.y0 - bd.fy) * sy), float(row_w * sx), float((n + 1) * sy)};
            SDL_RenderTexture(r, bd.tex, &s, &d);
        }
        SDL_SetRenderClipRect(r, &clip);
    };
    draw_sprites(true);
    draw_bands(false);
    draw_sprites(false);
    // Left-column masking (the games hide the leftmost 8 pixels while scrolling). Not in
    // widescreen: the column is inside the picture there, and the level is drawn past it.
    for (int y = crop_y; y < crop_y + crop_h; ++y) {
        const auto& cl = C.lines[size_t(y)];
        const bool joined = ext > 0 && C.bg.pillars && (y < C.bg.rows_end || (C.bg.side_top == 0 && y < C.bg.side_end));  // (the sides meet it)
        const bool original = !joined && (ext == 0 || C.bg.pillars || (level && y >= C.bg.hud_line));  // these lines keep the original width
        if (original && (cl.mask & 0x18) && !(cl.mask & 0x02) && !pos[y].raw) {
            const int ya = int(std::lround(top + y * sy)), yb = int(std::lround(top + (y + 1) * sy));
            SDL_FRect d{float(ext * sx), float(ya), float(8 * sx), float(yb - ya)};
            if (ext > 0) back_px_[size_t(y)] = 0xFF000000u;  // beside black sides: black too
            SDL_SetRenderDrawColor(r, Uint8(back_px_[size_t(y)] & 0xFF), Uint8((back_px_[size_t(y)] >> 8) & 0xFF),
                                   Uint8((back_px_[size_t(y)] >> 16) & 0xFF), 255);
            SDL_RenderFillRect(r, &d);
        }
    }
    draw_bands(true);  // raw lines: exactly as the PPU drew them, over everything
    // Black sides: beside the status bar, and where this game has no wide picture (map, vertical levels).
    if (ext > 0 && (C.bg.pillars || level)) {
        const int y0 = level ? C.bg.hud_line : C.bg.rows_end;
        SDL_SetRenderDrawColor(r, 0, 0, 0, 255);
        for (int x : {0, ext + 256}) {
            const SDL_FRect side{float(x * kScale), float(y0 * kScale), float(ext * kScale), float((240 - y0) * kScale)};
            if (y0 < 240) SDL_RenderFillRect(r, &side);
        }
        // A pattern of the place's own (a world map's scenery), out of reach and fading.
        if (C.bg.pillars && C.bg.side_end > 0 && !C.chr.empty()) {
            if (!side_tex_) side_tex_ = make_texture(16, 16);
            const auto& sl = C.lines[size_t(C.bg.side_line)];
            const auto& chr = C.chr[std::min<size_t>(sl.chr, C.chr.size() - 1)];
            const int base = (sl.ctrl & 0x10) ? 0x1000 : 0;
            uint32_t px16[256];
            for (int py = 0; py < 16; ++py)
                for (int px = 0; px < 16; ++px) {
                    const int a = base + C.bg.side_tile[size_t((px >> 3) * 2 + (py >> 3))] * 16 + (py & 7), bit = 7 - (px & 7);
                    const int p = ((chr[size_t(a)] >> bit) & 1) | (((chr[size_t(a + 8)] >> bit) & 1) << 1);
                    px16[py * 16 + px] = rgba(sl, pal_entry(sl, p ? C.bg.side_pal * 4 + p : 0)) | 0xFF000000u;
                }
            SDL_UpdateTexture(side_tex_, nullptr, px16, 16 * 4);
            // In step with the picture's own rows.
            const int lin = linear_y(nes::line_scroll(C, C.bg.side_line));
            const int first = -(((lin - C.bg.side_line) % 16 + 16) % 16);
            const SDL_Rect lines_only{0, 0, W * kScale, C.bg.side_end * kScale};
            for (int side = 0; side < 2; ++side) {
                // (A map's: as high as its frame.)
                SDL_Rect area2{side ? (ext + 256) * kScale : 0, C.bg.side_top * kScale, ext * kScale, (C.bg.side_end - C.bg.side_top) * kScale};
                SDL_SetRenderClipRect(r, &area2);
                for (int y = first; y < C.bg.side_end; y += 16)
                    for (int k = 0; k * 16 < ext + 16; ++k) {
                        const int x = side ? ext + 256 + k * 16 : ext - 16 - k * 16;
                        const SDL_FRect d{float(x * kScale), float(y * kScale), float(16 * kScale), float(16 * kScale)};
                        SDL_RenderTexture(r, side_tex_, nullptr, &d);
                    }
            }
            SDL_SetRenderClipRect(r, &lines_only);
            SideFill::fade(r, 0, float(ext * kScale), 0, float(C.bg.side_end * kScale), 0.8f);
            SideFill::fade(r, float(W * kScale), float((ext + 256) * kScale), 0, float(C.bg.side_end * kScale), 0.8f);
            SDL_SetRenderClipRect(r, &clip);
        }
        if (C.bg.pillars && C.bg.rows_end > 0) {
            SideFill::fade(r, 0, float(ext * kScale), 0, float(C.bg.rows_end * kScale), 0.7f);
            SideFill::fade(r, float(W * kScale), float((ext + 256) * kScale), 0, float(C.bg.rows_end * kScale), 0.7f);
        }
        // The few lines where the game switches to its status bar are half playfield: black.
        int y1 = y0;
        while (level && y1 < 240 && y1 < y0 + 6 && pos[y1].raw) ++y1;
        if (C.bg.mirror_on && C.bg.rows_end > 0)  // (a room's: its last one isn't always the first)
            for (int y = y0; y < 240 && y < y0 + 6; ++y)
                if (pos[y].raw) y1 = y + 1;
        const SDL_FRect split{0, float(y0 * kScale), float(W * kScale), float((y1 - y0) * kScale)};
        if (y1 > y0) SDL_RenderFillRect(r, &split);
    }
    // Widescreen: past a hard left boundary (where Mario can't go), the picture fades darker
    // toward the outer edge: clear at the boundary, darkest at the picture's edge.
    // (`from`: the picture's edge, `to`: the boundary, scene pixels.)
    auto fade = [&](float from, float to) {
        const float top_y = float(crop_y * kScale), bot_y = float((level ? std::min(crop_y + crop_h, C.bg.hud_line) : crop_y + crop_h) * kScale);
        SideFill::fade(r, from, to, top_y, bot_y, kFadeMax);
    };
    if (wide && !C.bg.pillars) {
        const double l = ext + C.wide.wall_left - shift, rr = ext + C.wide.wall_right - shift;
        if (C.wide.wall_left != nes::WideInfo::kNone && l > 0) fade(0, float(std::min<double>(W, l) * kScale));
        if (C.wide.wall_right != nes::WideInfo::kNone && rr < W) fade(float(W * kScale), float(std::max(0.0, rr) * kScale));
    }
    SDL_SetRenderClipRect(r, nullptr);

    // The finished picture, cropped to the visible lines, into the window.
    SDL_SetRenderTarget(r, prev_target);
    if (ext > 0 && C.bg.pillars && C.bg.side_end == 0 && C.bg.rows_end == 0) {
        // No design for this one: the picture on a blurred copy of itself.
        const float s1 = out.w / float(W);
        // Without the black edges some screens have: the hidden left column, and lines at the bottom
        // with nothing on them under a picture (not under a status bar, which is on black anyway).
        int hidden = 0, y1 = crop_y + crop_h;
        for (int y = crop_y; y < y1; ++y) hidden += (C.lines[size_t(y)].mask & 0x18) && !(C.lines[size_t(y)].mask & 0x02);
        const int x0 = hidden > crop_h * 3 / 4 ? 8 : 0;
        auto lit = [&](int y) {  // how much of the line isn't black
            fill_row(&strip_px_[0], y, 0);
            int k = 0;
            for (int x = x0; x < 256; ++x) {
                const uint32_t p = strip_px_[size_t(ext + x)];
                k += ((p ? p : back_px_[size_t(y)]) & 0xFFFFFFu) != 0;
            }
            return k;
        };
        while (x0 && y1 > crop_y + crop_h - 12 && lit(y1 - 1) == 0) --y1;
        if (lit(y1 - 3) < 60) y1 = crop_y + crop_h;
        const SDL_FRect mid{float((ext + x0) * kScale), float(crop_y * kScale), float((256 - x0) * kScale), float((y1 - crop_y) * kScale)};
        const float s2 = s1 * float(crop_h) / float(y1 - crop_y), mid_w = (256 - x0) * s2;
        const SDL_FRect at{out.x + (out.w - mid_w) / 2, out.y, mid_w, out.h};
        SDL_Rect whole{int(std::floor(out.x)), int(std::floor(out.y)), int(std::ceil(out.w)), int(std::ceil(out.h))};
        SDL_SetRenderClipRect(r, &whole);
        fill_.blurred(r, scene_, mid, out);
        SDL_SetRenderClipRect(r, nullptr);
        SDL_RenderTexture(r, scene_, &mid, &at);
        draw_iris(r, out, alpha, shift, ext, crop_y, crop_h);
        return;
    }
    const SDL_FRect src{0, float(crop_y * kScale), float(W * kScale), float(crop_h * kScale)};
    SDL_RenderTexture(r, scene_, &src, &out);
    draw_iris(r, out, alpha, shift, ext, crop_y, crop_h);
}

}  // namespace smbg
