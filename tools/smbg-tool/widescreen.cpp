// Widescreen research and checks (M7).
//
//   smbg-tool nt-scan <nes game> --movie m [--png-at F prefix]
//       Replays a recording and reports where the game writes new nametable columns relative
//       to the screen's left edge (how far ahead and behind the level is drawn), and how far
//       back old columns survive. --png-at saves frame F's whole nametable plane, with the
//       visible 256 px outlined.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "classic/nes_carts.hpp"
#include "miniz.h"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;

namespace {

bool write_rgba_png(const fs::path& p, const std::vector<uint32_t>& px, int w, int h) {
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(px.data(), w, h, 4, &len, 6, MZ_FALSE);
    if (!png) return false;
    FILE* f = _wfopen(p.wstring().c_str(), L"wb");
    bool ok = f && std::fwrite(png, 1, len, f) == len;
    if (f) std::fclose(f);
    mz_free(png);
    return ok;
}

// A wide picture of a captured frame, drawn in software the way the enhanced renderer does
// (no interpolation): the background `ext` pixels past each side, sprites where the patch
// layer placed them. Lines 8-231 (the visible part). Red: the original screen's edges.
std::vector<uint32_t> wide_picture(const smbg::nes::FrameCapture& c, int ext, bool edges) {
    const int W = 256 + 2 * ext, H = 224;
    std::vector<uint32_t> px(size_t(W * H));
    const bool wide = c.wide.valid;
    auto pal = [&](const smbg::nes::FrameCapture::Line& l, int i) {
        i &= 0x1F;
        if ((i & 0x13) == 0x10) i &= ~0x10;
        return smbg::nes::palette_rgba()[size_t(l.palette[size_t(i)] & 0x3F)];
    };
    const int h = (c.lines[120].ctrl & 0x20) ? 16 : 8;
    for (int y = 8; y < 232; ++y) {
        const auto& L = c.lines[size_t(y)];
        const smbg::nes::LineScroll s = smbg::nes::line_scroll(c, y);
        uint32_t* row = &px[size_t((y - 8) * W)];
        std::vector<uint8_t> bgpix(size_t(W), 0);
        for (int x = 0; x < W; ++x) {
            row[x] = pal(L, 0);
            const int ox = x - ext;  // original screen x
            if (L.raw) {
                if (ox >= 0 && ox < 256) row[x] = smbg::nes::palette_rgba()[size_t(c.raw_pixels[L.raw_index][size_t(ox)] & 0x1FF)];
                continue;
            }
            if (!s.bg || c.chr.empty()) continue;
            if (wide && y < c.wide.hud_top && (ox < 0 || ox >= 256)) continue;
            int sx_ = ox;  // left of the area's start: its first 16 px repeat
            if (wide && c.wide.area_start != smbg::nes::WideInfo::kNone && y >= c.wide.hud_top && ox < c.wide.area_start) {
                if (!((c.wide.start_terrain >> (y >> 4)) & 1)) continue;
                sx_ = c.wide.area_start + (((ox - c.wide.area_start) % 16) + 16) % 16;
            }
            uint8_t p = 0, pl = 0;
            smbg::nes::bg_pixel(c, y, s.x + sx_, s.y, &p, &pl);
            bgpix[size_t(x)] = p;
            if (p) row[x] = pal(L, pl * 4 + p);
        }
        if (!s.sprites || c.chr.empty() || L.raw) continue;
        const auto& chr = c.chr[std::min<size_t>(L.chr, c.chr.size() - 1)];
        for (int i = 63; i >= 0; --i) {  // lower slots on top
            const int sy = c.sprite_y(i, true), sx = c.sprite_x(i, true) + ext;
            if (sy >= 239) continue;
            const int r0 = y - (sy + 1);
            if (r0 < 0 || r0 >= h) continue;
            const uint8_t tile = c.oam[size_t(i * 4 + 1)], attr = c.oam[size_t(i * 4 + 2)];
            const int rr = (attr & 0x80) ? h - 1 - r0 : r0;
            const int addr = h == 16 ? (((tile & 1) ? 0x1000 : 0) | ((tile & 0xFE) << 4) | ((rr & 8) << 1) | (rr & 7))
                                     : (((L.ctrl & 0x08) ? 0x1000 : 0) | (tile << 4) | (rr & 7));
            for (int k = 0; k < 8; ++k) {
                const int x = sx + k;
                if (x < 0 || x >= W) continue;
                const int bit = (attr & 0x40) ? k : 7 - k;
                const int col = ((chr[size_t(addr)] >> bit) & 1) | (((chr[size_t(addr + 8)] >> bit) & 1) << 1);
                if (!col || ((attr & 0x20) && bgpix[size_t(x)])) continue;
                row[x] = pal(L, 16 + (attr & 3) * 4 + col);
            }
        }
        if (wide && c.wide.wall_left != smbg::nes::WideInfo::kNone)  // dimmed past the wall
            for (int x = 0, wx = std::min(W, ext + c.wide.wall_left); x < wx; ++x) {
                const uint32_t v = row[x];
                const int keep = 255 - 153 * (wx - x) / wx;  // the renderer's fade (kFadeMax 0.6 at the edge)
                auto ch = [&](int sh) { return uint32_t(((v >> sh) & 0xFF) * uint32_t(keep) / 255) << sh; };
                row[x] = 0xFF000000u | ch(0) | ch(8) | ch(16);
            }
        if (edges && ext > 0) row[ext - 1] = row[ext + 256] = 0xFF0000FF;
    }
    return px;
}

}  // namespace

// smbg-tool wide-shot <nes game> --movie m --at F[,F...] --png prefix [--ext N] [--no-patch] [--every N]
//     Plays a recording on the recompiled game with the widescreen patches and saves wide
//     pictures of some frames (<prefix>_<frame>.png).
int cmd_wide_shot(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string key = argv[2];
    std::string movie_path, prefix = "wide";
    std::vector<int> at;
    int ext = 71, every = 0, sheet = 0;  // sheet: N pictures per row, all in one <prefix>_sheet.png
    std::vector<std::vector<uint32_t>> sheet_px;
    bool patch = true, edges = true;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--png" && next) prefix = argv[++i];
        else if (a == "--ext" && next) ext = std::atoi(argv[++i]);
        else if (a == "--every" && next) every = std::atoi(argv[++i]);
        else if (a == "--sheet" && next) sheet = std::atoi(argv[++i]);
        else if (a == "--no-patch") patch = false;
        else if (a == "--no-edges") edges = false;
        else if (a == "--at" && next) {
            std::string s = argv[++i];
            for (size_t p = 0; p < s.size();) {
                const size_t q = s.find(',', p);
                at.push_back(std::atoi(s.substr(p, q - p).c_str()));
                p = q == std::string::npos ? s.size() : q + 1;
            }
        }
    }
    smbg::GameId id{};
    bool found = false;
    for (const auto& k : smbg::known_roms())
        if (key == k.key && smbg::is_nes_game(k.id)) id = k.id, found = true;
    if (!found) return 2;
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) {
        std::fprintf(stderr, "wide-shot: %s\n", err.c_str());
        return 2;
    }
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-shot";
    auto core = smbg::make_classic_core(roms, id, save_dir, true, &err);
    if (!core) {
        std::fprintf(stderr, "wide-shot: %s\n", err.c_str());
        return 77;
    }
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    if (patch && !core->set_widescreen(true)) std::printf("wide-shot: no widescreen patches for this game\n");
    core->power();
    // Check: a shown sprite that stays in its slot with the same tile and moves a few pixels
    // in OAM must not move a whole screen in the wide picture (placed on the wrong side).
    smbg::nes::FrameCapture prev;
    int flips = 0, shown_ext = 0;
    for (size_t f = 0; f < mv.frames.size(); ++f) {
        if (mv.frames[f].flags & smbg::MovieFrame::kReset) core->reset();
        core->set_buttons(mv.frames[f].buttons);
        core->run_frame();
        core->audio().clear();
        if (cap.wide.valid && prev.wide.valid) {
            for (int i = 0; i < 64; ++i) {
                if (cap.sprite_y(i, true) >= 239 || prev.sprite_y(i, true) >= 239) continue;
                if (cap.oam[size_t(i * 4 + 1)] != prev.oam[size_t(i * 4 + 1)]) continue;
                const int d8 = int8_t(uint8_t(cap.oam[size_t(i * 4 + 3)] - prev.oam[size_t(i * 4 + 3)]));
                const int dw = cap.sprite_x(i, true) - prev.sprite_x(i, true);
                if (std::abs(d8) <= 8 && std::abs(dw) >= 128) {
                    if (flips < 12)
                        std::printf("  frame %zu: sprite %d (tile %02X) x %d -> %d (OAM %d -> %d)\n", f, i, cap.oam[size_t(i * 4 + 1)],
                                    prev.sprite_x(i, true), cap.sprite_x(i, true), prev.oam[size_t(i * 4 + 3)], cap.oam[size_t(i * 4 + 3)]);
                    ++flips;
                }
            }
            for (int i = 0; i < 64; ++i)
                if (cap.sprite_y(i, true) < 239 && (cap.sprite_x(i, true) < -8 || cap.sprite_x(i, true) >= 256)) ++shown_ext;
        }
        prev = cap;
        const bool want = std::find(at.begin(), at.end(), int(f)) != at.end() || (every > 0 && f % size_t(every) == 0 && f > 0);
        if (!want) continue;
        if (std::getenv("SMBG_BLOCKS")) {  // (research) SMB1's block buffer, first 2 columns
            size_t n = 0;
            const uint8_t* ram = core->system_ram(&n);
            std::printf("frame %zu block buffer col 0/1:", f);
            for (int r = 0; r < 13; ++r) std::printf(" %02X/%02X", ram[0x500 + r * 16], ram[0x501 + r * 16]);
            std::printf("\n");
        }
        const auto px = wide_picture(cap, ext, edges);
        if (sheet > 0) {
            sheet_px.push_back(px);
            continue;
        }
        const std::string name = prefix + "_" + std::to_string(f) + ".png";
        write_rgba_png(name, px, 256 + 2 * ext, 224);
        std::printf("frame %zu: %s (scroll x %d, wide info %s)\n", f, name.c_str(), smbg::nes::line_scroll(cap, 200).x,
                    cap.wide.valid ? "yes" : "no");
    }
    if (sheet > 0 && !sheet_px.empty()) {
        const int w = 256 + 2 * ext, h = 224, gap = 4, cols = sheet;
        const int rows = int((sheet_px.size() + size_t(cols) - 1) / size_t(cols));
        const int SW = cols * (w + gap), SH = rows * (h + gap);
        std::vector<uint32_t> all(size_t(SW * SH), 0xFF000000);
        for (size_t k = 0; k < sheet_px.size(); ++k) {
            const int ox = int(k % size_t(cols)) * (w + gap), oy = int(k / size_t(cols)) * (h + gap);
            for (int y = 0; y < h; ++y)
                std::copy_n(&sheet_px[k][size_t(y * w)], w, &all[size_t((oy + y) * SW + ox)]);
        }
        write_rgba_png(prefix + "_sheet.png", all, SW, SH);
        std::printf("sheet: %zu pictures in %s_sheet.png\n", sheet_px.size(), prefix.c_str());
    }
    std::printf("wide-shot %s: %zu frames, %d sprite-frames in the extensions, %d placed on the wrong side\n", key.c_str(),
                mv.frames.size(), shown_ext, flips);
    return flips ? 1 : 0;
}

// smbg-tool wide-12 [--no-patch] [--frames N] [--ground] [--png prefix]
//     SMB1 World 1-2 with the patches: holds right (on the ceiling, or --ground), never hurt,
//     and reports enemies as they appear, whether they appear inside terrain, and the warp zone.
int cmd_wide_12(int argc, char** argv) {
    bool patch = true, ground = false;
    int frames = 4200;
    std::string prefix;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--no-patch") patch = false;
        else if (a == "--ground") ground = true;
        else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-12", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    if (patch) core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    uint8_t was[6] = {};
    int lock = -1, warp = -1, full = 0, inside = 0, spawned = 0, last_left = 0, embedded = 0;
    bool placed = false, warp_seen = false;
    for (int f = 0; f < frames; ++f) {
        uint16_t b = 0;
        if (f >= 40 && f < 46) b = 0x08;
        const bool game = ram[0x0770] == 1, running = game && ram[0x0772] == 3;
        if (game && !running && f < 400) ram[0x0750] = 0xC0, ram[0x075C] = 1, ram[0x0760] = 2;
        if (running) {
            b = 0x80 | ((f % 40) < 24 ? 0x01 : 0);
            ram[0x079E] = 8;  // InjuryTimer: never hurt
            if (!ground && ram[0x071A] >= 1 && !placed) ram[0xCE] = 0x10, ram[0xB5] = 1, placed = true;  // onto the ceiling
            if (ram[0x00CE] > 0xC8 || ram[0xB5] > 1) ram[0xCE] = ground ? 0x60 : 0x10, ram[0xB5] = 1, ram[0x9F] = 0;
        }
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
        if (!running) continue;
        const int left = ram[0x071A] * 256 + ram[0x071C];
        last_left = left;
        int used = 0;
        for (int i = 0; i < 5; ++i) used += ram[0x0F + i] != 0;
        full += used == 5;
        for (int i = 0; i < 6; ++i) {
            if (ram[0x0F + i] && !was[i]) {
                const int x = ram[0x6E + i] * 256 + ram[0x87 + i], y = ram[0xCF + i], id = ram[0x16 + i];
                const int col = (x + 8) / 16, row = (y + 12 - 32) / 16;
                const int cell = row >= 0 && row < 13 ? ram[0x0500 + ((col >> 4) & 1) * 0xD0 + row * 16 + (col & 15)] : 0;
                ++spawned;
                if (cell) ++inside;
                std::printf("  f %d left %d: slot %d id %02X at x %d (right edge %+d) y %d%s\n", f, left, i, id, x, x - (left + 255), y,
                            cell ? "  INSIDE TERRAIN" : "");
            }
            was[i] = ram[0x0F + i];
            // Walking enemies whose middle is inside terrain (in the loaded part of the level).
            if (i < 5 && ram[0x0F + i] && ram[0x16 + i] <= 0x06 && ram[0xB6 + i] == 1) {
                const int x = ram[0x6E + i] * 256 + ram[0x87 + i] + 8, row = (ram[0xCF + i] + 12 - 32) / 16;
                if (row >= 0 && row < 13 && x > left - 100 && x < left + 340 &&
                    ram[0x0500 + ((x >> 8) & 1) * 0xD0 + row * 16 + ((x >> 4) & 15)] >= 0x50 &&
                    ram[0x0500 + ((x >> 8) & 1) * 0xD0 + row * 16 + ((x >> 4) & 15)] < 0x60)
                    ++embedded;
            }
        }
        if (ram[0x0723] != lock || ram[0x06D6] != warp) {
            lock = ram[0x0723], warp = ram[0x06D6];
            warp_seen |= warp != 0 && lock == 0;
            std::printf("  f %d left %d: scroll lock %d, warp zone %d, Mario x %d y %d (high %d), slots used %d\n", f, left, lock, warp,
                        ram[0x6D] * 256 + ram[0x86], ram[0xCE], ram[0xB5], used);
        }
        if (!prefix.empty() && f % 300 == 0) write_rgba_png(prefix + "_" + std::to_string(f) + ".png", wide_picture(cap, 71, true), 398, 224);
    }
    std::printf("wide-12%s: %d appeared, %d inside terrain, all 5 slots full for %d frames, reached left %d, area %02X; enemy-frames inside bricks or ground %d; warp zone %s\n",
                patch ? "" : " (no patches)", spawned, inside, full, last_left, ram[0x0750], embedded, warp_seen ? "opened" : "NEVER OPENED");
    return warp_seen ? 0 : 1;
}

int cmd_nt_scan(int argc, char** argv) {
    if (argc < 3) return 2;
    const std::string key = argv[2];
    std::string movie_path, png_prefix;
    int png_at = -1, status_rows = 4;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--png-at" && i + 2 < argc) png_at = std::atoi(argv[++i]), png_prefix = argv[++i];
        else if (a == "--status-rows" && next) status_rows = std::atoi(argv[++i]);
    }
    smbg::GameId id{};
    bool found = false;
    for (const auto& k : smbg::known_roms())
        if (key == k.key && smbg::is_nes_game(k.id)) id = k.id, found = true;
    if (!found) return 2;
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    smbg::nes::CartInfo cart;
    std::string err;
    if (!smbg::make_nes_cart(roms, id, cart, &err)) {
        std::fprintf(stderr, "nt-scan: %s\n", err.c_str());
        return 77;
    }
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) {
        std::fprintf(stderr, "nt-scan: %s\n", err.c_str());
        return 2;
    }
    smbg::nes::Nes nes;
    if (!nes.load(std::move(cart), &err)) return 2;
    smbg::nes::FrameCapture cap, prev;
    nes.ppu().capture = &cap;
    nes.power();
    // Offset (tile column - screen's left tile column, -32..31) of each written column.
    std::map<int, int> written;
    // For every frame: the plane's tile columns as last written, and when.
    std::vector<int> col_frame(64, -1);
    std::map<int, int> age_hist;  // how far left of the screen columns are still unchanged since they were on screen
    for (size_t f = 0; f < mv.frames.size(); ++f) {
        if (mv.frames[f].flags & smbg::MovieFrame::kReset) nes.reset();
        nes.set_buttons(0, uint8_t(mv.frames[f].buttons));
        nes.run_frame();
        if (f < 3) {
            prev = cap;
            continue;
        }
        const smbg::nes::LineScroll s = smbg::nes::line_scroll(cap, 200);
        if (!s.rendering) {
            prev = cap;
            continue;
        }
        const int left_col = (s.x >> 3) & 63;
        for (int col = 0; col < 64; ++col) {
            const int nt = col >> 5, cx = col & 31;
            bool changed = false;
            for (int row = status_rows; row < 30 && !changed; ++row)
                changed = cap.nt[size_t(nt * 0x400 + row * 32 + cx)] != prev.nt[size_t(nt * 0x400 + row * 32 + cx)];
            if (!changed) continue;
            int off = ((col - left_col) % 64 + 64) % 64;
            if (off >= 48) off -= 64;  // columns just left of the screen
            ++written[off];
        }
        if (int(f) == png_at) {
            std::vector<uint32_t> px(512 * 240);
            for (int y = 0; y < 240; ++y) {
                const auto& L = cap.lines[size_t(y)];
                const smbg::nes::LineScroll ls = smbg::nes::line_scroll(cap, y);
                const int py = (ls.y & 0x100) | (y & 0xFF);
                for (int x = 0; x < 512; ++x) {
                    uint8_t pix = 0, pal = 0;
                    smbg::nes::bg_pixel(cap, y, x, py < 240 ? y : py, &pix, &pal);
                    const uint8_t col = L.palette[size_t(pix ? pal * 4 + pix : 0)] & 0x3F;
                    px[size_t(y * 512 + x)] = smbg::nes::palette_rgba()[col];
                }
                for (int e : {s.x & 511, (s.x + 255) & 511}) px[size_t(y * 512 + e)] = 0xFF0000FF;
            }
            write_rgba_png(png_prefix + "_plane.png", px, 512, 240);
            std::printf("frame %d: scroll x %d\n", png_at, s.x);
        }
        prev = cap;
    }
    std::printf("columns written, by tile column relative to the screen's left edge (0-31 on screen):\n");
    for (const auto& [off, n] : written) std::printf("  %+3d (%+4d px): %d\n", off, off * 8, n);
    return 0;
}
