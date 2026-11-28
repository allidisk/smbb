#include "nes/compositor.hpp"

#include "common/sprite_pairing.hpp"

#include <algorithm>
#include <cstdlib>

namespace smbg::nes {

namespace {
uint8_t palette(const FrameCapture::Line& l, int i) {
    i &= 0x1F;
    if ((i & 0x13) == 0x10) i &= ~0x10;  // $3F10/14/18/1C mirror $3F00/04/08/0C
    return l.palette[size_t(i)] & 0x3F;
}
}  // namespace

// One background tile's 8 pixels on a line (tile_x: 0-63 across the two nametables).
void bg_tile_row(const FrameCapture& c, int line, int tile_x, int plane_y, uint8_t* pix8, uint8_t* pal) {
    const FrameCapture::Line& l = c.lines[size_t(line)];
    tile_x &= 63;
    const int ntx = tile_x >> 5, cx = tile_x & 31;
    const int yy = plane_y & 511;
    const int nty = yy >> 8, cy = (yy >> 3) & 31, fy = yy & 7;
    const int nt = nty * 2 + ntx;
    const uint8_t tile = c.nt[size_t(nt * 0x400 + cy * 32 + cx)];
    const uint8_t attr = c.nt[size_t(nt * 0x400 + 0x3C0 + (cy >> 2) * 8 + (cx >> 2))];
    *pal = (attr >> (((cy & 2) << 1) | (cx & 2))) & 3;
    const auto& chr = c.chr[std::min<size_t>(l.chr, c.chr.size() - 1)];
    const int base = (l.ctrl & 0x10) ? 0x1000 : 0;
    const uint8_t lo = chr[size_t(base + tile * 16 + fy)], hi = chr[size_t(base + tile * 16 + fy + 8)];
    for (int k = 0; k < 8; ++k) pix8[k] = uint8_t(((lo >> (7 - k)) & 1) | (((hi >> (7 - k)) & 1) << 1));
}

LineScroll line_scroll(const FrameCapture& c, int line) {
    const FrameCapture::Line& l = c.lines[size_t(line)];
    LineScroll s;
    s.rendering = (l.mask & 0x18) != 0;
    s.bg = (l.mask & 0x08) != 0;
    s.sprites = (l.mask & 0x10) != 0;
    // loopy v: yyy NN YYYYY XXXXX
    const int cx = l.v & 0x1F, cy = (l.v >> 5) & 0x1F, fy = (l.v >> 12) & 7;
    const int ntx = (l.v >> 10) & 1, nty = (l.v >> 11) & 1;
    s.x = ntx * 256 + cx * 8 + l.fine_x;
    // y in the PPU's own layout: 256 lines per nametable (32 rows of 8, rows 30/31 being the
    // attribute bytes, which a game can start a frame in: SMB3 does).
    s.y = nty * 256 + cy * 8 + fy;
    return s;
}

void bg_pixel(const FrameCapture& c, int line, int plane_x, int plane_y, uint8_t* pix, uint8_t* pal) {
    const FrameCapture::Line& l = c.lines[size_t(line)];
    plane_x &= 511;
    const int ntx = plane_x >> 8, cx = (plane_x >> 3) & 31;
    // y in the PPU's layout (see line_scroll): nametable, coarse row 0-31, fine row.
    const int yy = plane_y & 511;
    const int nty = yy >> 8, cy = (yy >> 3) & 31, fy = yy & 7;
    const int nt = nty * 2 + ntx;
    const uint8_t tile = c.nt[size_t(nt * 0x400 + cy * 32 + cx)];
    const uint8_t attr = c.nt[size_t(nt * 0x400 + 0x3C0 + (cy >> 2) * 8 + (cx >> 2))];
    *pal = (attr >> (((cy & 2) << 1) | (cx & 2))) & 3;
    const auto& chr = c.chr.empty() ? std::array<uint8_t, 0x2000>{} : c.chr[std::min<size_t>(l.chr, c.chr.size() - 1)];
    const int base = (l.ctrl & 0x10) ? 0x1000 : 0;
    const uint8_t lo = chr[size_t(base + tile * 16 + fy)], hi = chr[size_t(base + tile * 16 + fy + 8)];
    const int bit = 7 - (plane_x & 7);
    *pix = uint8_t(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
}

void compose(const FrameCapture& c, uint16_t* out, const ComposeOptions& o) {
    static const std::array<uint8_t, 0x2000> kNoChr{};
    for (int line = 0; line < 240; ++line) {
        const FrameCapture::Line& l = c.lines[size_t(line)];
        uint16_t* row = out + line * 256;
        const uint16_t emph = uint16_t((l.mask & 0xE0) << 1);
        const uint8_t grey = (l.mask & 1) ? 0x30 : 0x3F;
        if (l.raw && l.raw_index < c.raw_pixels.size()) {
            std::copy(c.raw_pixels[l.raw_index].begin(), c.raw_pixels[l.raw_index].end(), row);
            continue;
        }
        const LineScroll s = line_scroll(c, line);
        if (!s.rendering || c.chr.empty()) {
            const uint16_t px = uint16_t((l.off_color & grey) | emph);
            std::fill(row, row + 256, px);
            continue;
        }
        const auto& chr = c.chr[std::min<size_t>(l.chr, c.chr.size() - 1)];

        // Sprites on this line (evaluated from OAM in order, as on the previous line).
        uint8_t sp_pix[256] = {}, sp_attr[256] = {};
        if (s.sprites && line > 0) {
            const int h = (l.ctrl & 0x20) ? 16 : 8;
            int found = 0;
            for (int i = 0; i < 64; ++i) {
                const int y = c.oam[size_t(i * 4)];
                int r = (line - 1) - y;  // evaluated on the line before (none on line 0)
                if (r < 0 || r >= h) continue;
                if (o.sprite_limit && ++found > 8) break;
                const uint8_t tile = c.oam[size_t(i * 4 + 1)], attr = c.oam[size_t(i * 4 + 2)];
                const int sx = c.oam[size_t(i * 4 + 3)];
                if (attr & 0x80) r = h - 1 - r;
                int addr;
                if (h == 16) addr = ((tile & 1) ? 0x1000 : 0) | ((tile & 0xFE) << 4) | ((r & 8) << 1) | (r & 7);
                else addr = ((l.ctrl & 0x08) ? 0x1000 : 0) | (tile << 4) | (r & 7);
                const uint8_t lo = chr[size_t(addr)], hi = chr[size_t(addr + 8)];
                for (int px = 0; px < 8; ++px) {
                    const int x = sx + px;
                    if (x > 255) break;
                    if (sp_pix[x]) continue;  // a lower-numbered sprite already owns this pixel
                    const int bit = (attr & 0x40) ? px : 7 - px;
                    const uint8_t col = uint8_t(((lo >> bit) & 1) | (((hi >> bit) & 1) << 1));
                    if (!col) continue;
                    if (x < 8 && !(l.mask & 0x04)) continue;
                    sp_pix[x] = col;
                    sp_attr[x] = attr;
                }
            }
        }

        int cur_tile = -1;
        uint8_t tile_pix[8] = {}, tile_pal = 0;
        for (int x = 0; x < 256; ++x) {
            uint8_t bp = 0, bpal = 0;
            if (s.bg && (x >= 8 || (l.mask & 0x02))) {
                // Decode each tile once per line (the same tile covers 8 pixels).
                const int px = (s.x + x) & 511;
                if ((px >> 3) != cur_tile) {
                    cur_tile = px >> 3;
                    bg_tile_row(c, line, cur_tile, s.y, tile_pix, &tile_pal);
                }
                bp = tile_pix[px & 7];
                bpal = tile_pal;
            }
            uint8_t col;
            if (sp_pix[x] && (!(sp_attr[x] & 0x20) || bp == 0)) col = palette(l, 16 + (sp_attr[x] & 3) * 4 + sp_pix[x]);
            else col = bp ? palette(l, bpal * 4 + bp) : palette(l, 0);
            row[x] = uint16_t((col & grey) | emph);
        }
    }
    (void)kNoChr;
}

}  // namespace smbg::nes

namespace smbg::nes {

void pair_sprites(const FrameCapture& prev, const FrameCapture& cur, int out[64], bool use_wide) {
    const int h = (cur.lines[120].ctrl & 0x20) ? 16 : 8;
    auto list = [&](const FrameCapture& c) {
        std::vector<PairSprite> v(64);
        for (int i = 0; i < 64; ++i) {
            auto& s = v[size_t(i)];
            s.x = c.sprite_x(i, use_wide);
            s.y = c.sprite_y(i, use_wide);
            s.w = 8;
            s.h = h;
            s.tile = c.oam[size_t(i * 4 + 1)];
            s.shown = s.y < 239;
        }
        return v;
    };
    std::vector<int> o;
    smbg::pair_sprites(list(prev), list(cur), o);
    for (int i = 0; i < 64; ++i) out[i] = o[size_t(i)];
}

}  // namespace smbg::nes
