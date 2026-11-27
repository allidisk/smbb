#include "snes/compositor.hpp"

#include <cmath>
#include <cstring>

namespace smbg::snes {
namespace {

// bsnes's own arithmetic: `uint` is 32-bit unsigned, and several mode 7 expressions mix it
// with int (so they wrap and shift as unsigned). Kept literally.
using uint = unsigned;

int sext(uint v, int bits) {
    const uint m = 1u << (bits - 1);
    v &= (1u << bits) - 1;
    return int((v ^ m) - m);
}

uint16_t vram_at(const FrameCapture& c, uint addr) { return c.vram[addr & 0x7fff]; }

}  // namespace

int sprite_width(uint8_t base_size, bool large) {
    static const int small[] = {8, 8, 8, 16, 16, 32, 16, 16};
    static const int big[] = {16, 32, 64, 32, 64, 64, 32, 32};
    return large ? big[base_size & 7] : small[base_size & 7];
}

int sprite_height(uint8_t base_size, bool large, bool interlace) {
    static const int small[] = {8, 8, 8, 16, 16, 32, 32, 32};
    static const int big[] = {16, 32, 64, 32, 64, 64, 64, 32};
    if (!large && interlace && (base_size & 7) >= 6) return 16;  // hardware quirk
    return large ? big[base_size & 7] : small[base_size & 7];
}

uint16_t apply_brightness(uint16_t color, int brightness) {
    // bsnes's lightTable: each channel scaled by brightness / 15 and rounded, with the top and
    // bottom channels swapped (its output is R in the top bits, which libretro expects).
    const double luma = double(brightness) / 15.0;
    const uint hi = color >> 10 & 31, mid = color >> 5 & 31, lo = color & 31;
    const uint a_hi = uint(luma * hi + 0.5), a_mid = uint(luma * mid + 0.5), a_lo = uint(luma * lo + 0.5);
    return uint16_t(a_lo << 10 | a_mid << 5 | a_hi);
}

void bg_row(const FrameCapture& c, int v, int bg, int hofs, int vofs, int x0, int n, LayerPixel* out) {
    const LineRegs& L = c.lines[size_t(v)];
    const BgRegs& B = L.bg[bg];
    std::memset(out, 0, sizeof(LayerPixel) * size_t(n));
    if (B.mode > BgRegs::Bpp8) return;

    const uint mode = B.mode;
    uint vpixel = uint(v);
    if (B.mosaic) vpixel -= L.mosaic_voffset;
    const uint hsize = 256u << B.tile_size << (B.screen_size & 1);
    const uint vsize = 256u << B.tile_size << (B.screen_size >> 1 & 1);
    const uint voffset0 = (vpixel + uint(vofs)) & (vsize - 1);
    const uint tiles = 3 + B.tile_size;
    const uint vtile = voffset0 >> tiles;
    const uint hscreen = (B.screen_size & 1) ? 32u << 5 : 0;
    const uint vscreen = (B.screen_size & 2) ? 32u << (5 + (B.screen_size & 1)) : 0;
    const uint char_mask = 0x7fffu >> (3 + mode);
    const uint char_index = uint(B.tiledata) >> (3 + mode);
    const uint pal_offset = L.bg_mode == 0 ? uint(bg) << 5 : 0;
    const uint pal_size = 2u << mode;
    const int msize = L.mosaic_size;

    for (int i = 0; i < n; ++i) {
        int sx = x0 + i;
        if (B.mosaic && msize > 1) sx -= ((sx % msize) + msize) % msize;  // latched every msize columns from column 0
        const uint p = uint(sx + hofs) & (hsize - 1);
        const uint htile = p >> tiles;
        uint offset = (htile & 31) | (vtile & 31) << 5;
        if (htile & 0x20) offset += hscreen;
        if (vtile & 0x20) offset += vscreen;
        const uint16_t attr = vram_at(c, uint16_t(B.screen + offset));
        uint character = attr & 0x3ff;
        const uint group = attr >> 10 & 7;
        const bool hm = attr & 0x4000, vm = attr & 0x8000;
        if (tiles == 4 && bool(p & 8) != hm) character = (character + 1) & 0x3ff;
        if (tiles == 4 && bool(voffset0 & 8) != vm) character = (character + 16) & 0x3ff;
        const uint origin = (character + char_index) & char_mask;
        uint row = voffset0 & 7;
        if (vm) row ^= 7;
        const uint16_t addr = uint16_t((origin << (3 + mode)) + row);
        const uint px = p & 7;
        const uint bit = hm ? px : 7 - px;
        uint color = 0;
        for (uint k = 0; k < (1u << mode); ++k) {
            const uint16_t w = vram_at(c, uint(addr) + (k << 3));
            color |= ((w >> bit) & 1u) << (2 * k) | ((w >> (8 + bit)) & 1u) << (2 * k + 1);
        }
        if (!color) continue;
        out[i].priority = B.priority[attr >> 13 & 1];
        out[i].palette = uint8_t(uint8_t(pal_offset + (group << pal_size)) + color);
        out[i].group = uint8_t(group);
        if (!out[i].palette) out[i].priority = 0;
    }
}

void mode7_row(const FrameCapture& c, int v, int bg, LayerPixel* out) {
    const LineRegs& L = c.lines[size_t(v)];
    const BgRegs& B = L.bg[bg];
    std::memset(out, 0, sizeof(LayerPixel) * 256);
    const int a = L.m7a, b = L.m7b, cc = L.m7c, d = L.m7d;
    const int hcenter = sext(uint16_t(L.m7x), 13), vcenter = sext(uint16_t(L.m7y), 13);
    const int hoffset = sext(uint16_t(L.m7hofs), 13), voffset = sext(uint16_t(L.m7vofs), 13);
    auto clip = [](int n) { return n & 0x2000 ? (n | ~1023) : (n & 1023); };
    uint mh = 0;  // mosaic.hoffset
    uint hcounter = L.mosaic_size;
    for (int col = 0; col < 256; ++col) {
        uint x = mh;
        uint y = uint(v);
        if (L.bg[0].mosaic) y -= L.mosaic_voffset;  // BG2's vertical mosaic follows BG1's enable
        if (!B.mosaic) {
            mh += 1;
        } else if (--hcounter == 0) {
            hcounter = L.mosaic_size;
            mh += L.mosaic_size;
        }
        if (L.m7_hflip) x = 255 - x;
        if (L.m7_vflip) y = 255 - y;
        const int originX = (a * clip(hoffset - hcenter) & ~63) + (b * clip(voffset - vcenter) & ~63) + (b * y & ~63) + (hcenter << 8);
        const int originY = (cc * clip(hoffset - hcenter) & ~63) + (d * clip(voffset - vcenter) & ~63) + (d * y & ~63) + (vcenter << 8);
        const int pixelX = originX + a * x >> 8;
        const int pixelY = originY + cc * x >> 8;
        const uint16_t pal_addr = uint16_t((pixelY & 7) << 3 | (pixelX & 7));
        const uint tileX = uint(pixelX >> 3) & 127, tileY = uint(pixelY >> 3) & 127;
        const uint16_t tile_addr = uint16_t(tileY << 7 | tileX);
        const bool oob = (pixelX | pixelY) & ~1023;
        const uint8_t tile = L.m7_repeat == 3 && oob ? 0 : uint8_t(vram_at(c, tile_addr));
        uint8_t palette = L.m7_repeat == 2 && oob ? 0 : uint8_t(vram_at(c, uint(tile) << 6 | pal_addr) >> 8);
        uint priority;
        if (bg == 0) {
            priority = B.priority[0];
        } else {
            priority = B.priority[palette >> 7];
            palette &= 0x7f;
        }
        if (!palette) continue;
        out[col].priority = uint8_t(priority);
        out[col].palette = palette;
        out[col].group = 0;
    }
}

void obj_row(const FrameCapture& c, int v, LayerPixel* out) {
    std::memset(out, 0, sizeof(LayerPixel) * 256);
    if (v < 1) return;
    const LineRegs& P = c.lines[size_t(v - 1)];  // picked and fetched during the line before
    const LineRegs& R = c.lines[size_t(v)];
    const uint ty = uint(v - 1);
    if (P.force_blank || ty >= 224) return;

    // Evaluation: the first 32 sprites on the line, from the first sprite on.
    int items[32];
    int item_count = 0;
    for (int index = 0; index < 128; ++index) {
        if (item_count > 32) break;
        const int s = (P.obj_first + index) & 127;
        const Sprite& o = c.oam[size_t(s)];
        const uint w = uint(sprite_width(P.obj_base_size, o.large));
        const uint h = uint(sprite_height(P.obj_base_size, o.large, P.obj_interlace)) >> P.obj_interlace;
        bool on = false;
        if (o.x > 256 && o.x + w - 1 < 512) on = false;
        else if (ty >= o.y && ty < o.y + h) on = true;
        else if (o.y + h >= 256 && ty < ((o.y + h) & 255)) on = true;
        if (!on) continue;
        if (item_count++ < 32) items[item_count - 1] = s;
    }
    const int valid = item_count < 32 ? item_count : 32;

    // Fetch: items in reverse order, at most 34 tiles.
    struct Tile {
        uint x;
        uint8_t priority, palette;
        bool hflip;
        uint32_t data;
    } tiles[34];
    uint tile_count = 0;
    for (int i = valid - 1; i >= 0; --i) {
        const Sprite& o = c.oam[size_t(items[i])];
        const uint w = uint(sprite_width(P.obj_base_size, o.large));
        const uint h = uint(sprite_height(P.obj_base_size, o.large, P.obj_interlace));
        const uint tile_width = w >> 3;
        int x = o.x;
        int y = int((ty - o.y) & 0xff);
        if (P.obj_interlace) y <<= 1;
        if (o.vflip) {
            if (w == h) y = int(h) - 1 - y;
            else if (y < int(w)) y = int(w) - 1 - y;
            else y = int(w) + (int(w) - 1) - (y - int(w));
        }
        x &= 511;
        y &= 255;
        uint16_t tiledata = P.obj_tiledata;
        if (o.nameselect) tiledata = uint16_t(tiledata + ((1 + P.obj_nameselect) << 12));
        const uint16_t chrx = o.character & 15;
        const uint16_t chry = uint16_t((((o.character >> 4) + (y >> 3)) & 15) << 4);
        for (uint tx = 0; tx < tile_width; ++tx) {
            const uint sx = uint(x + int(tx << 3)) & 511;
            if (x != 256 && sx >= 256 && sx + 7 < 512) continue;
            if (tile_count++ >= 34) break;
            Tile& t = tiles[tile_count - 1];
            t.x = sx;
            t.priority = o.priority;
            t.palette = uint8_t(128 + (o.palette << 4));
            t.hflip = o.hflip;
            const uint mx = !o.hflip ? tx : tile_width - 1 - tx;
            const uint16_t pos = uint16_t(tiledata + ((chry + ((chrx + mx) & 15)) << 4));
            const uint16_t address = uint16_t((pos & 0xfff0) + (y & 7));
            t.data = uint32_t(vram_at(c, address)) | uint32_t(vram_at(c, uint16_t(address + 8))) << 16;
        }
    }
    const uint n_tiles = tile_count < 34 ? tile_count : 34;

    // Drawing: later tiles (lower-numbered sprites) overwrite earlier ones.
    for (uint n = 0; n < n_tiles; ++n) {
        const Tile& t = tiles[n];
        const int tx = sext(t.x, 9);
        for (int x = 0; x < 256; ++x) {
            const int px = x - tx;
            if (px & ~7) continue;
            const uint shift = t.hflip ? uint(px) : uint(7 - px);
            uint color = 0;
            color += t.data >> (shift + 0) & 1;
            color += t.data >> (shift + 7) & 2;
            color += t.data >> (shift + 14) & 4;
            color += t.data >> (shift + 21) & 8;
            if (!color) continue;
            out[x].palette = uint8_t(t.palette + color);
            out[x].priority = R.obj_priority[t.priority];
        }
    }
}

namespace {
bool window_test(bool one_enable, bool one, bool two_enable, bool two, uint mask) {
    if (!one_enable) return two && two_enable;
    if (!two_enable) return one;
    if (mask == 0) return one | two;
    if (mask == 1) return one & two;
    return (one ^ two) == bool(3 - mask);
}
}  // namespace

bool window_masks(const LineRegs& L, int layer, int x) {
    const bool one = x >= L.w1_left && x <= L.w1_right;
    const bool two = x >= L.w2_left && x <= L.w2_right;
    const WindowLayer& w = L.win[layer];
    return window_test(w.one_enable, one ^ w.one_invert, w.two_enable, two ^ w.two_invert, w.mask);
}

bool color_window(const LineRegs& L, int x) {
    const bool one = x >= L.w1_left && x <= L.w1_right;
    const bool two = x >= L.w2_left && x <= L.w2_right;
    return window_test(L.col.one_enable, one ^ L.col.one_invert, L.col.two_enable, two ^ L.col.two_invert, L.col.mask);
}

namespace {

uint16_t direct_color(uint8_t palette, uint8_t group) {
    return uint16_t((palette << 7 & 0x6000) + (group << 10 & 0x1000) + (palette << 4 & 0x0380) + (group << 5 & 0x0040) +
                    (palette << 2 & 0x001c) + (group << 1 & 0x0002));
}

uint16_t blend(uint x, uint y, bool subtract, bool halve) {
    if (!subtract) {
        if (!halve) {
            const uint sum = x + y;
            const uint carry = (sum - ((x ^ y) & 0x0421)) & 0x8420;
            return uint16_t(((sum - carry) | (carry - (carry >> 5))) & 0x7fff);
        }
        return uint16_t(((x + y - ((x ^ y) & 0x0421)) >> 1) & 0x7fff);
    }
    const uint diff = x - y + 0x8420;
    const uint borrow = (diff - ((x ^ y) & 0x8420)) & 0x8420;
    if (!halve) return uint16_t(((diff - borrow) & (borrow - (borrow >> 5))) & 0x7fff);
    return uint16_t(((((diff - borrow) & (borrow - (borrow >> 5))) & 0x7bde) >> 1) & 0x7fff);
}

}  // namespace

void compose(const FrameCapture& c, uint16_t* out) {
    LayerPixel bgp[4][256], objp[256];
    for (int v = 1; v <= 224; ++v) {
        uint16_t* row = out + (v - 1) * 256;
        const LineRegs& L = c.lines[size_t(v)];
        if (L.raw) {
            std::memcpy(row, &c.raw_pixels[size_t(L.raw_index) * 256], 256 * sizeof(uint16_t));
            continue;
        }
        if (L.force_blank) {
            std::memset(row, 0, 256 * sizeof(uint16_t));
            continue;
        }
        const auto& cg = c.cgram[L.cgram];
        for (int i = 0; i < 4; ++i) {
            if (L.bg[i].mode == BgRegs::Mode7) mode7_row(c, v, i, bgp[i]);
            else bg_row(c, v, i, L.bg[i].hofs, L.bg[i].vofs, 0, 256, bgp[i]);
        }
        obj_row(c, v, objp);
        const bool direct = L.direct_color && (L.bg_mode == 3 || L.bg_mode == 4 || L.bg_mode == 7);

        for (int x = 0; x < 256; ++x) {
            // Each layer's pixel on the main and sub screens, after its windows.
            LayerPixel mainp[5], subp[5];
            for (int i = 0; i < 5; ++i) {
                const LayerPixel& p = i < 4 ? bgp[i][x] : objp[x];
                const bool en_main = i < 4 ? L.bg[i].main : L.obj_main;
                const bool en_sub = i < 4 ? L.bg[i].sub : L.obj_sub;
                mainp[i] = en_main ? p : LayerPixel{};
                subp[i] = en_sub ? p : LayerPixel{};
                if (window_masks(L, i, x)) {
                    if (L.win[i].main) mainp[i].priority = 0;
                    if (L.win[i].sub) subp[i].priority = 0;
                }
            }
            const bool cw = color_window(L, x);
            const bool arr[4] = {true, cw, !cw, false};
            const bool win_main = arr[L.col.main_mask & 3], win_sub = arr[L.col.sub_mask & 3];

            // Sub screen.
            uint priority = 0;
            uint16_t sub_color = 0;
            for (int i = 0; i < 5; ++i) {
                if (subp[i].priority > priority || (i == 0 && subp[0].priority)) {
                    priority = subp[i].priority;
                    sub_color = (i == 0 && direct) ? direct_color(subp[0].palette, subp[0].group) : cg[subp[i].palette];
                }
            }
            const bool transparent = priority == 0;
            if (transparent) sub_color = cg[0];

            // Main screen.
            priority = 0;
            uint16_t main_color = 0;
            bool math = false;
            for (int i = 0; i < 5; ++i) {
                if (mainp[i].priority > priority || (i == 0 && mainp[0].priority)) {
                    priority = mainp[i].priority;
                    main_color = (i == 0 && direct) ? direct_color(mainp[0].palette, mainp[0].group) : cg[mainp[i].palette];
                    math = i < 4 ? L.math[i] : (L.math[4] && mainp[4].palette >= 192);
                }
            }
            if (priority == 0) {
                main_color = cg[0];
                math = L.math[5];
            }
            if (!win_sub) math = false;
            uint16_t color;
            if (!math) {
                color = win_main ? main_color : 0;
            } else {
                bool add_sub, halve;
                if (L.add_subscreen && transparent) {
                    add_sub = false;
                    halve = false;
                } else {
                    add_sub = L.add_subscreen;
                    halve = L.halve && win_main;
                }
                color = blend(win_main ? main_color : 0, add_sub ? sub_color : L.fixed_color, L.subtract, halve);
            }
            row[x] = apply_brightness(color, L.brightness);
        }
    }
}

void libretro_palette(uint32_t* out) {
    // target-libretro/program.cpp, updateVideoPalette (luminance and saturation 1, gamma 1.5).
    const double gamma = 1.5, reciprocal = 1.0 / 32767.0;
    for (uint color = 0; color < 32768; ++color) {
        uint ch[3] = {color >> 10 & 31, color >> 5 & 31, color & 31};
        for (uint& v : ch) {
            v = v << 3 | v >> 2;
            v = (v << 8 | v) & 0xffff;
            if (v <= 32767) v = uint16_t(32767 * std::pow(v * reciprocal, gamma));
        }
        out[color] = (ch[0] >> 8) << 16 | (ch[1] >> 8) << 8 | (ch[2] >> 8);
    }
}

}  // namespace smbg::snes
