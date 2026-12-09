// Widescreen research and checks (M7).
//
//   smbg-tool nt-scan <nes game> --movie m [--png-at F prefix]
//       Replays a recording and reports where the game writes new nametable columns relative
//       to the screen's left edge (how far ahead and behind the level is drawn), and how far
//       back old columns survive. --png-at saves frame F's whole nametable plane, with the
//       visible 256 px outlined.
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "classic/nes_carts.hpp"
#include "miniz.h"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "rom/importer.hpp"
#include "runtime/snes/runner.hpp"
#include "snes/capture.hpp"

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
            if (ext > 0 && ox >= 0 && ox < 8 && (L.mask & 0x18) && !(L.mask & 0x02) && !L.raw &&
                (c.bg.pillars || (c.bg.valid && y >= c.bg.hud_line))) {
                row[x] = 0xFF000000u;  // original width: the column the game hides
                bgpix[size_t(x)] = 1;
                continue;
            }
            if (L.raw) {
                const bool strip = c.bg.valid && y >= c.bg.line_end && y < c.bg.hud_line;  // (repeats)
                if (strip || (ox >= 0 && ox < 256))
                    row[x] = smbg::nes::palette_rgba()[size_t(c.raw_pixels[L.raw_index][size_t(ox & 255)] & 0x1FF)];
                continue;
            }
            if (!s.bg || c.chr.empty()) continue;
            if (wide && y < c.wide.hud_top && (ox < 0 || ox >= 256)) continue;
            if (c.bg.valid && y < c.bg.line_end) {  // drawn from the level (the renderer's rule)
                const int lx = c.bg.view_left(ext) + x, on = lx - c.bg.level_x, k = (lx >> 3) - c.bg.col0;
                const int cy = (s.y >> 3) & 31, ly = ((s.y >> 8) & 1) * 240 + cy * 8 + (s.y & 7);
                if (lx < 0 || lx >= c.bg.level_w || k < 0 || k >= c.bg.cols || cy >= 30) {
                    row[x] = 0xFF000000u;
                    continue;
                }
                uint8_t p = 0, pl = 0;
                if (on >= 8 && on <= 240) {
                    smbg::nes::bg_pixel(c, y, s.x + on, s.y, &p, &pl);
                } else if ((ly >> 3) < smbg::nes::WideBg::kRows) {
                    const size_t at = size_t(k * smbg::nes::WideBg::kRows + (ly >> 3));
                    const auto& chr = c.chr[std::min<size_t>(c.bg.chr >= 0 ? size_t(c.bg.chr) : L.chr, c.chr.size() - 1)];
                    const int a = ((L.ctrl & 0x10) ? 0x1000 : 0) + c.bg.tile[at] * 16 + (ly & 7);
                    p = uint8_t(((chr[size_t(a)] >> (7 - (lx & 7))) & 1) | (((chr[size_t(a + 8)] >> (7 - (lx & 7))) & 1) << 1));
                    pl = c.bg.pal[at];
                }
                bgpix[size_t(x)] = p;
                if (p) row[x] = pal(L, pl * 4 + p);
                continue;
            }
            if ((c.bg.pillars || (c.bg.valid && y >= c.bg.hud_line)) && (ox < 0 || ox >= 256)) {
                row[x] = 0xFF000000u;
                continue;
            }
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
            const int sy = c.sprite_y(i, true), sx = c.sprite_x(i, true) + ext - ((c.wide.hud >> i & 1) ? 0 : c.bg.shift(ext));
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
                const double t = double(wx - x) / wx;  // the renderer's fade (0.6 at the edge, eased)
                const int keep = int(255 - 153 * t * t * (3 - 2 * t));
                auto ch = [&](int sh) { return uint32_t(((v >> sh) & 0xFF) * uint32_t(keep) / 255) << sh; };
                row[x] = 0xFF000000u | ch(0) | ch(8) | ch(16);
            }
        if (edges && ext > 0) row[ext - 1] = row[ext + 256] = 0xFF0000FF;
    }
    return px;
}

// Was any sprite where sprite i of `cap` is, at about the same place in the wide picture a frame ago?
// (Games that rotate their slots to flicker put another object's sprite in the same one.)
bool was_there(const smbg::nes::FrameCapture& cap, const smbg::nes::FrameCapture& prev, int i) {
    for (int k = 0; k < 64; ++k)
        if (prev.sprite_y(k, true) < 239 && std::abs(prev.sprite_y(k, true) - cap.sprite_y(i, true)) <= 8 && std::abs(prev.sprite_x(k, true) - cap.sprite_x(i, true)) <= 8)
            return true;
    return false;
}

}  // namespace

bool write_wide_png(const std::string& p, const smbg::nes::FrameCapture& c) { return write_rgba_png(p, wide_picture(c, 71, true), 398, 224); }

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
    int flips = 0, shown_ext = 0, out_there = 0, out_drawn = 0;
    for (size_t f = 0; f < mv.frames.size(); ++f) {
        if (mv.frames[f].flags & smbg::MovieFrame::kReset) core->reset();
        if (mv.frames[f].flags & smbg::MovieFrame::kSettings) {  // as it was played
            const uint8_t fl = mv.frames[f].flags;
            if (core->infinite_lives() != ((fl & smbg::MovieFrame::kInfiniteLives) != 0)) core->set_infinite_lives(fl & smbg::MovieFrame::kInfiniteLives);
            if (core->no_slowdown() != ((fl & smbg::MovieFrame::kNoSlowdown) != 0)) core->set_no_slowdown(fl & smbg::MovieFrame::kNoSlowdown);
            core->set_narrow_view(fl & smbg::MovieFrame::kNarrowView);
        }
        core->set_buttons(mv.frames[f].buttons);
        core->run_frame();
        core->audio().clear();
        if (key == "smb3" && cap.bg.valid && std::getenv("SMBG_LOG_OBJECTS")) {  // where objects appear and go
            size_t z = 0;
            const uint8_t* ram = core->system_ram(&z);
            static int was[5], wrel[5], wx0;
            static int wid[5];
            const int scroll = ram[0x12] * 256 + ram[0xFD], left = cap.bg.view_left(71);
            int used = 0;
            for (int o = 0; o < 5; ++o) used += ram[0x0661 + o] != 0;
            for (int o = 0; o < 5; ++o) {
                const int st = ram[0x0661 + o], at = ram[0x76 + o] * 256 + ram[0x91 + o];
                if (!was[o] && st) std::printf("f%zu + slot %d id %02X view %d (scroll %d dir %d dx %d) used %d\n", f, o, ram[0x0671 + o], at - left, scroll, ram[0x5B], scroll - wx0, used);
                if (was[o] && !st) std::printf("f%zu - slot %d id %02X state %d view %d (scroll %d) used %d\n", f, o, wid[o], was[o], wrel[o] - left, scroll, used);
                was[o] = st, wrel[o] = at, wid[o] = ram[0x0671 + o];
            }
            wx0 = scroll;
        }
        if (key == "smb3" && patch && cap.bg.valid) {  // SMB3: the objects in the extensions are drawn
            size_t z = 0;
            const uint8_t* ram = core->system_ram(&z);
            const int scroll = ram[0x12] * 256 + ram[0xFD], shift = cap.bg.shift(71);
            for (int o = 0; o < 5; ++o) {
                const int rel = ram[0x76 + o] * 256 + ram[0x91 + o] - scroll, y = ram[0x88 + o] * 256 + ram[0xA3 + o] - ram[0x0542] * 256 - ram[0x0543];
                if (ram[0x0661 + o] != 2 || ram[0x0671 + o] >= 0xA0 || y < 8 || y > 170) continue;  // (Piranha Plants hide)
                if (!(rel + 16 < 0 && rel > -56 + shift) && !(rel > 258 && rel < 306 + shift)) continue;
                bool any = false;
                for (int q = 0; q < 64; ++q) any |= cap.sprite_y(q, true) < 200 && std::abs(cap.sprite_x(q, true) - rel - 4) < 28 && std::abs(cap.sprite_y(q, true) - y) < 36;
                ++out_there, out_drawn += any;
            }
        }
        if (cap.wide.valid && prev.wide.valid && !cap.bg.pillars) {
            for (int i = 0; i < 64; ++i) {
                if (cap.sprite_y(i, true) >= 239 || prev.sprite_y(i, true) >= 239) continue;
                if (cap.oam[size_t(i * 4 + 1)] != prev.oam[size_t(i * 4 + 1)]) continue;
                const int d8 = int8_t(uint8_t(cap.oam[size_t(i * 4 + 3)] - prev.oam[size_t(i * 4 + 3)]));
                const int dw = cap.sprite_x(i, true) - prev.sprite_x(i, true);
                if (std::abs(d8) <= 8 && std::abs(dw) >= 128 && !was_there(cap, prev, i)) {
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
    if (out_there) std::printf("wide-shot %s: %d of %d objects (by frame) in the extensions drawn\n", key.c_str(), out_drawn, out_there);
    if (out_drawn * 10 < out_there * 9) return 1;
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

// smbg-tool wide-fire [--no-patch] [--png prefix]
//     SMB1 1-1 with fire Mario throwing fireballs to the right, then to the left: each must fly
//     out of the wide picture (the patches), or disappears at the original edge (--no-patch).
int cmd_wide_fire(int argc, char** argv) {
    bool patch = true;
    std::string prefix;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--no-patch") patch = false;
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-fire", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    if (patch) core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    int thrown = 0, reached[2] = {}, gone[2] = {}, last_rel[2] = {}, shots = 0;
    uint8_t was[2] = {};
    for (int f = 0; f < 1500; ++f) {
        uint16_t b = f >= 40 && f < 46 ? 0x08 : 0;
        const bool running = ram[0x0770] == 1 && ram[0x0772] == 3;
        if (running) {
            ram[0x0756] = 2, ram[0x0754] = 0, ram[0x079E] = 8;  // fire Mario, big, not hurt
            for (int i = 0; i < 5; ++i) ram[0x0F + i] = 0;       // no enemies in the way, and flat ground
            for (int a = 0x500; a < 0x6A0; ++a) ram[a] = (a - 0x500) % 0xD0 >= 11 * 16 ? 0x61 : 0;
            if (f < 420) b = f < 330 ? 0x80 : 0;                 // into the open (the first blocks), and stand
            else if (f < 900) b = f == 420 ? 0x80 : f % 30 < 4 ? 0x02 : 0;
            else b = f < 904 ? 0x40 : f % 30 < 4 ? 0x02 : 0;
        }
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
        if (!running) continue;
        for (int i = 0; i < 2; ++i) {
            const uint8_t st = ram[0x24 + i];
            const int rel = ram[0x74 + i] * 256 + ram[0x8D + i] - ram[0x071A] * 256 - ram[0x071C];
            const int side = f >= 900;
            thrown += st && !was[i];
            // (not burst on something)
            if (!st && was[i] && !(was[i] & 0x80)) ++(last_rel[i] < -60 || last_rel[i] > 316 ? reached[side] : gone[side]);
            if (st && rel > 270 && !prefix.empty() && shots < 8)
                write_rgba_png(prefix + "_" + std::to_string(shots++) + ".png", wide_picture(cap, 71, true), 398, 224);
            was[i] = st, last_rel[i] = rel;
        }
    }
    std::printf("wide-fire%s: %d thrown; to the right %d flew out of the wide picture, %d disappeared inside it; to the left %d, %d\n",
                patch ? "" : " (no patches)", thrown, reached[0], gone[0], reached[1], gone[1]);
    return patch ? (reached[0] > 0 && reached[1] > 0 && gone[0] + gone[1] == 0 ? 0 : 1) : 0;
}

// smbg-tool wide-play [--png prefix]
//     SMB1 1-1 with the patches: the player walks to both edges of the wide picture; an enemy out
//     there hurts him and can be stomped; and blocks hit from below are never out of the picture.
int cmd_wide_play(int argc, char** argv) {
    std::string prefix;
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--png" && i + 1 < argc) prefix = argv[++i];
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-play", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    auto left = [&]() { return ram[0x071A] * 256 + ram[0x071C]; };
    auto px = [&]() { return ram[0x6D] * 256 + ram[0x86]; };
    auto shot = [&](const char* name) {
        if (!prefix.empty()) write_rgba_png(prefix + name, wide_picture(cap, 71, true), 398, 224);
    };
    int failed = 0;
    auto check = [&](const char* what, bool ok, int a = 0, int b = 0) {
        std::printf("  %-64s %s (%d, %d)\n", what, ok ? "ok" : "FAILED", a, b);
        failed += !ok;
    };
    for (int f = 0; f < 320; ++f) {
        run(f >= 40 && f < 46 ? 0x08 : 0);
        if (f == 39) shot("_title.png");
    }
    shot("_start.png");
    check("the first screen starts 71 px along", left() == 71, left());
    for (int f = 0; f < 120; ++f) run(0x40);
    check("the player walks to the area's start", px() <= 1, px(), left());
    auto clear = [&]() {
        for (int i = 0; i < 5; ++i) ram[0x0F + i] = 0;
    };
    for (int f = 0; f < 400; ++f) clear(), run(uint16_t(0x80 | 0x02 | (f % 50 < 26 ? 1 : 0)));
    for (int f = 0; f < 60; ++f) clear(), run(0);
    for (int f = 0; f < 40; ++f) clear(), run(0x40);
    const int l0 = left();
    for (int f = 0; f < 400; ++f) clear(), run(uint16_t(0x40 | (f % 60 < 26 ? 1 : 0)));
    for (int f = 0; f < 60; ++f) clear(), run(0x40);
    check("... and, further on, to the picture's left edge", left() == l0 && px() >= l0 - 72 && px() <= l0 - 69, px() - l0, l0);
    shot("_left.png");
    for (int f = 0; f < 40; ++f) clear(), core->set_narrow_view(true), run(0x40);
    check("... a 16:10 picture's", px() - left() >= -52 && px() - left() <= -49, px() - left());
    core->set_narrow_view(false);
    auto spot = core->snapshot();
    auto flat = [&]() {  // ground everywhere, nothing else
        for (int c = 0; c < 32; ++c)
            for (int r = 0; r < 13; ++r) ram[0x500 + ((c >> 4) & 1) * 0xD0 + r * 16 + (c & 15)] = r >= 11 ? 0x61 : 0;
        ram[0x1D] = 0, ram[0xCE] = 0xB0, ram[0xB5] = 1, ram[0x57] = 0;
    };
    auto enemy = [&](int x, int y, uint8_t id) {
        clear();
        ram[0x0F] = 1, ram[0x16] = id, ram[0x1E] = 0, ram[0x6E] = uint8_t(x >> 8), ram[0x87] = uint8_t(x), ram[0xB6] = 1, ram[0xCF] = uint8_t(y);
        ram[0x58] = 0, ram[0xA0] = 0, ram[0x46] = 2, ram[0x049A] = 9, ram[0x0491] = 0;
    };
    // Hits: on the left, and (the player put there) on the right; none when it only looks near in 8 bits.
    for (int side = 0; side < 3; ++side) {
        auto place = [&]() {
            core->restore(*spot);
            flat();
            const int x = side == 1 ? left() + 290 : left() - 30;
            ram[0x6D] = uint8_t(x >> 8), ram[0x86] = uint8_t(x);
            return x;
        };
        const int x = place();
        enemy(side == 2 ? x + 256 : x + 8, 0xB8, 0x06);
        bool hurt = false;
        for (int f = 0; f < 12; ++f) run(0), hurt |= ram[0x0E] == 0x0B;
        static const char* const what[] = {"an enemy in the left extension hurts", "... in the right one", "one 256 px away doesn't"};
        check(what[side], hurt == (side != 2), px() - left(), ram[0x0E]);
        if (side == 2) continue;
        const int x2 = place();
        ram[0xCE] = 0x80, ram[0x1D] = 2, ram[0x9F] = 2;
        enemy(x2, 0xB8, 0x06);
        bool stomped = false;
        for (int f = 0; f < 30; ++f) run(0), stomped |= ram[0x1E] == 4 || ram[0x1E] == 2;
        check("... and is stomped there", stomped && ram[0x0E] == 8, ram[0x1E], ram[0x0E]);
    }
    // A Goomba walking off the left: all its sprites stay there (its x passes its y on the way).
    int stray = 0, seen = 0;
    for (int id : {0x06, 0x00, 0x02}) {
        core->restore(*spot);
        flat();
        const int x0 = left() + 120;
        ram[0x6D] = uint8_t(x0 >> 8), ram[0x86] = uint8_t(x0);
        enemy(left() - 40, 0xB8, uint8_t(id));
        ram[0x58] = 0xF8;
        for (int f = 0; f < 120 && ram[0x0F]; ++f) {
            run(0);
            if (ram[0x0F] != 1) break;
            for (int i = 0; i < 64; ++i) {
                const int y = cap.sprite_y(i, true), x = cap.sprite_x(i, true);
                if (y < 0xA0 || y >= 0xF0 || cap.oam[size_t(i * 4 + 1)] == 0xFC) continue;
                ++seen;
                stray += x > 0 && std::abs(x - 120) > 24;
            }
        }
    }
    check("an enemy walking off the left: no part of it elsewhere", stray == 0 && seen > 500, stray, seen);
    // Blocks: a brick hit while an old brick's second piece lies anywhere; its sprites must be where it is.
    int hits = 0, missing = 0;
    for (int n = 0; n < 60; ++n) {
        core->restore(*spot);
        flat();
        const int x0 = left() + 100;
        ram[0x6D] = uint8_t(x0 >> 8), ram[0x86] = uint8_t(x0);
        ram[0x0754] = 1, ram[0x0756] = 0;
        const int col = (x0 + 8) >> 4;
        ram[0x500 + ((col >> 4) & 1) * 0xD0 + 7 * 16 + (col & 15)] = 0x51;
        const int stale = std::max(0, col * 16 - 256 * (n % 3) + n * 4 - 100);
        ram[0x78] = ram[0x79] = uint8_t(stale >> 8), ram[0x91] = ram[0x92] = uint8_t(stale);
        bool hit = false;
        int was = 0;
        for (int f = 0; f < 50; ++f) {
            clear();
            run(f < 25 ? 0x01 : 0);
            const int state = ram[0x26] | ram[0x27];
            if (state && was) {  // (its sprites show from the second frame, like the game's)
                hit = true;
                const int x = col * 16 - left();
                int there = 0;
                for (int i = 0; i < 64; ++i)
                    if (std::abs(cap.sprite_y(i, true) - (7 * 16 + 28)) < 20 && (cap.sprite_x(i, true) == x || cap.sprite_x(i, true) == x + 8)) ++there;
                missing += there < 4;
            }
            was = state;
        }
        hits += hit;
    }
    check("a hit block's sprites are where the block is", hits == 60 && missing == 0, hits, missing);
    std::printf("wide-play: %s\n", failed ? "FAILED" : "all ok");
    return failed ? 1 : 0;
}

// smbg-tool wide-start
//     SMB1, every level's main areas, with and without the patches: standing at the start for 40
//     frames, every enemy the original has by then is there with the patches too; and the world
//     and lives screen before each has nothing else on it.
int cmd_wide_start(int, char**) {
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    std::map<int, std::multiset<std::pair<int, int>>> there[2];
    int bad_screens = 0, areas = 0;
    for (int wide = 0; wide < 2; ++wide) {
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMB1, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-start", true, &err);
        if (!core) return 77;
        smbg::nes::FrameCapture cap;
        core->set_frame_capture(&cap);
        if (wide) core->set_widescreen(true);
        core->power();
        size_t size = 0;
        uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
        auto* nes = core->nes_machine();
        auto run = [&](uint16_t b) {
            core->set_buttons(b);
            core->run_frame();
            core->audio().clear();
        };
        for (int f = 0; f < 60; ++f) run(f >= 40 && f < 46 ? 0x08 : 0);
        auto start = core->snapshot();
        static int area_ptr;
        nes->set_pc_hooks({0x9C22}, [](void*, smbg::nes::Nes& n, uint16_t pc) {
            if (n.mapper()->cpu_read(pc, 0) == 0xAD && n.mapper()->cpu_read(uint16_t(pc + 1), 0) == 0x50) n.ram()[0x0750] = uint8_t(area_ptr);
        }, nullptr);
        for (int k = 0; k < 36; ++k) {
            core->restore(*start);
            area_ptr = nes->mapper()->cpu_read(uint16_t(0x9CBC + k), 0) & 0x7F;
            ram[0x0760] = 0, ram[0x075C] = 0, ram[0x0751] = 0, ram[0x0752] = 0, ram[0x075B] = 0, ram[0x0757] = 1;
            ram[0x0770] = 1, ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0;
            for (int f = 0; f < 900 && !(f > 20 && ram[0x0772] == 3); ++f) {
                run(0);
                if (wide && cap.lines[100].mask & 8 && ram[0x0772] < 3 && (cap.extra_count || cap.wide.start_terrain)) ++bad_screens;
            }
            areas += wide;
            for (int f = 0; f < 40; ++f) {
                run(0);
                for (int i = 0; i < 5; ++i)
                    if (ram[0x0F + i] && ram[0x16 + i] < 0x30) {
                        // (each enemy once, by the place it was made at: the frame it appears)
                        static uint8_t was[5];
                        if (f == 0) was[i] = 0;
                        if (!was[i]) there[wide][k].insert({ram[0x16 + i], (ram[0x6E + i] * 256 + ram[0x87 + i]) / 32});
                        was[i] = 1;
                    }
            }
        }
    }
    int missing = 0;
    for (auto& [k, set] : there[0])
        for (auto& e : set) {
            bool found = false;
            for (auto& o : there[1][k]) found |= o.first == e.first && std::abs(o.second - e.second) <= 1;
            if (found) continue;
            ++missing;
            std::printf("  level area %d: enemy %02X at about x %d is missing\n", k, e.first, e.second * 32);
        }
    std::printf("wide-start: %d areas, %d enemies missing at the start, %d loading-screen frames with anything extra\n", areas, missing, bad_screens);
    return missing || bad_screens ? 1 : 0;
}

// smbg-tool wide-fire3 [--at X] [--png prefix]
//     SMB3 1-1 with fire Mario at the level's start and a Goomba held at level x X (default 300:
//     past the original screen): do his fireballs fly out there, and does one hit it?
int cmd_wide_fire3(int argc, char** argv) {
    int at = 300;
    std::string prefix;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--at" && i + 1 < argc) at = std::atoi(argv[++i]);
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-fire3", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
    ram[0x75] = 0x20, ram[0x77] = 0, ram[0x79] = 0x40;  // 1-1's space
    run(0);
    for (int f = 0; f < 4; ++f) run(0x01);
    for (int f = 0; f < 330; ++f) run(0);
    int thrown = 0, reached = 0, hit = -1, hit_rel = 0, slot = -1, shots = 0, burst = 0, gone = 0;
    uint8_t was[8] = {};
    for (int f = 0; f < 900 && hit < 0; ++f) {
        ram[0xED] = 2, ram[0x0552] = 0x20;  // fire Mario, not hurt
        if (slot < 0)
            for (int i = 0; i < 5; ++i)
                if (ram[0x0661 + i] == 2 && ram[0x0671 + i] == 0x72) slot = i;
        if (slot >= 0 && ram[0x0661 + slot] == 2) ram[0x91 + slot] = uint8_t(at), ram[0x76 + slot] = uint8_t(at >> 8);
        run(uint16_t(f % 24 < 4 ? 0x02 : 0));
        for (int p = 0; p < 2; ++p) {  // Mario's own two projectiles ($7CE1: 1 fireball, 3+ bursting)
            auto* m = core->nes_machine()->mapper();
            const uint8_t id = m->cpu_read(uint16_t(0x7CE1 + p), 0);
            const int rel = uint8_t(m->cpu_read(uint16_t(0x7CE5 + p), 0) - ram[0xFD]);
            thrown += id == 1 && was[p] != 1;
            if (id == 1) reached = std::max(reached, rel);
            if (rel > 225 || rel < 24) burst += id == 3 || (id > 3 && was[p] == 1), gone += id == 0 && was[p] == 1;
            if (id >= 4 && id < 8 && (rel > 225 || rel < 24) && !prefix.empty() && shots < 4)
                write_rgba_png(prefix + "_" + std::to_string(shots++) + ".png", wide_picture(cap, 71, true), 398, 224);
            was[p] = id;
        }
        if (slot >= 0 && ram[0x0661 + slot] != 2) hit = f, hit_rel = at - ram[0x12] * 256 - ram[0xFD];
    }
    std::printf("wide-fire3: Goomba %s at level x %d; %d fireballs, farthest at screen x %d; at the edges %d burst, %d just disappeared; %s%s\n",
                slot < 0 ? "NOT FOUND" : "held", at, thrown, reached, burst, gone, hit < 0 ? "never hit" : "hit", hit < 0 ? "" : (" at screen x " + std::to_string(hit_rel)).c_str());
    return slot >= 0 && hit >= 0 ? 0 : 1;  // on the original screen or past it
}

// smbg-tool wide-effects3 [--png prefix]
//     SMB3: in 1-1, a kicked shell hits a Goomba past each side of the original screen and on it:
//     are the hit flash and the points there?
int cmd_wide_effects3(int argc, char** argv) {
    std::string prefix;
    for (int i = 2; i < argc; ++i)
        if (std::string(argv[i]) == "--png" && i + 1 < argc) prefix = argv[++i];
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-effects3", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
    ram[0x75] = 0x20, ram[0x77] = 0, ram[0x79] = 0x40;  // 1-1's space
    run(0);
    for (int f = 0; f < 4; ++f) run(0x01);
    for (int f = 0; f < 330; ++f) run(0);
    auto clear = [&]() {
        for (int i = 0; i < 8; ++i) ram[0x0661 + i] = 0;
    };
    for (int f = 0; f < 130; ++f) clear(), ram[0x0552] = 0x20, run(0x80);  // (the view's ends are away)
    for (int f = 0; f < 40; ++f) clear(), run(0);
    auto here = core->snapshot();
    const uint8_t* prg = core->nes_machine()->mapper()->prg_rom(&size);
    std::vector<uint8_t> digits(prg + 7 * 0x2000 + 0xA4C, prg + 7 * 0x2000 + 0xA66);
    int failed = 0;
    for (int rel : {-50, 40, 190, 300}) {
        core->restore(*here);
        run(0);
        const int scroll = ram[0x12] * 256 + ram[0xFD], y = ram[0x87] * 256 + ram[0xA2] - 60;
        for (int k = 0; k < 2; ++k) {  // the Goomba; the shell, 12 px left of it
            const int x = scroll + rel - 12 * k;
            ram[0x0661 + k] = k ? 5 : 2, ram[0x0671 + k] = k ? 0x6C : 0x72, ram[0x0659 + k] = 0xFF;
            ram[0x76 + k] = uint8_t(x >> 8), ram[0x91 + k] = uint8_t(x), ram[0x88 + k] = uint8_t(y >> 8), ram[0xA3 + k] = uint8_t(y);
            ram[0xBE + k] = k ? 0x20 : 0, ram[0xD0 + k] = 0, ram[0x0651 + k] = 0, ram[0x0520 + k] = 0;
        }
        int flash = 0, points = 0, wrong = 0;
        for (int f = 0; f < 30; ++f) {
            run(0);
            int now = 0;
            for (int q = 0; q < 64; ++q) {
                if (cap.sprite_y(q, true) >= 200) continue;
                const uint8_t t = cap.oam[size_t(q * 4 + 1)];
                const bool is_flash = t == 0x57, is_points = std::find(digits.begin(), digits.end(), t) != digits.end() && (cap.oam[size_t(q * 4 + 2)] & 3) == 1;
                if (!is_flash && !is_points) continue;
                const bool there = std::abs(cap.sprite_x(q, true) - rel) < 48;
                flash += is_flash && there, now += is_points && there;
                wrong += std::abs(std::abs(cap.sprite_x(q, true) - rel) - 256) < 48;
            }
            points += now == 2;
            if (f == 8 && !prefix.empty()) write_rgba_png(prefix + std::to_string(rel) + ".png", wide_picture(cap, 71, true), 398, 224);
        }
        const bool ok = flash > 0 && points > 10 && wrong == 0;
        failed += !ok;
        std::printf("wide-effects3: hit at screen x %d: flash %d, points %d frames, on the other side %d: %s\n", rel, flash, points, wrong, ok ? "ok" : "FAILED");
    }
    for (int rel : {-40, 100, 180, 310}) {  // a kicked shell breaks a brick
        core->restore(*here);
        run(0);
        auto* m = core->nes_machine()->mapper();
        const int scroll = ram[0x12] * 256 + ram[0xFD], y = ram[0x87] * 256 + ram[0xA2];
        const int col = (scroll + rel) >> 4, row = (y + 24) >> 4;
        auto at = [&](int c, int q) { return uint16_t(0x6000 + (c >> 4) * 0x1B0 + q * 16 + (c & 15)); };
        const uint8_t sky = m->cpu_read(at(0, 5), 0), ground = m->cpu_read(at((ram[0x75] * 256 + ram[0x90]) >> 4, row + 1), 0);
        for (int c = col - 4; c <= col + 1; ++c)
            for (int q = row - 2; q <= row + 1; ++q) m->cpu_write(at(c, q), q > row ? ground : c == col ? (q == row ? 0x67 : sky) : sky);
        const int x = col * 16 - 34;
        ram[0x0661] = 5, ram[0x0671] = 0x6C, ram[0x0659] = 0xFF, ram[0x76] = uint8_t(x >> 8), ram[0x91] = uint8_t(x);
        ram[0x88] = uint8_t((row * 16 - 1) >> 8), ram[0xA3] = uint8_t(row * 16 - 1), ram[0xBE] = 0x20, ram[0xD0] = 0, ram[0x0651] = 0, ram[0x0520] = 0xFF;
        int pieces = 0, wrong = 0, gone = 0;
        for (int f = 0; f < 40; ++f) {
            run(0);
            const int now = ram[0x12] * 256 + ram[0xFD];
            gone += m->cpu_read(at(col, row), 0) != 0x67;
            for (int q = 0; q < 64; ++q) {
                if (cap.sprite_y(q, true) >= 200 || cap.oam[size_t(q * 4 + 1)] != 0x4B) continue;
                const int d = cap.sprite_x(q, true) - (col * 16 - now);
                pieces += std::abs(d) < 64, wrong += std::abs(std::abs(d) - 256) < 64;
            }
            if (gone == 10 && !prefix.empty()) write_rgba_png(prefix + "_brick" + std::to_string(rel) + ".png", wide_picture(cap, 71, true), 398, 224);
        }
        const bool ok = gone > 0 && pieces > 20 && wrong == 0;
        failed += !ok;
        std::printf("wide-effects3: brick at screen x %d: %s, pieces %d sprite-frames, on the other side %d: %s\n", rel, gone ? "broken" : "NOT BROKEN", pieces, wrong, ok ? "ok" : "FAILED");
    }
    return failed ? 1 : 0;
}

// smbg-tool wide-firew --movie m [--at X] [--no-patch]
//     SMW: in the recording's first level, fire Mario throws fireballs at a Koopa held X px from
//     the screen's left edge (default 300: past the original screen). Do they get there and hit?
int cmd_wide_firew(int argc, char** argv) {
    int at = 300;
    bool patch = true;
    std::string movie_path;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--at" && i + 1 < argc) at = std::atoi(argv[++i]);
        else if (a == "--movie" && i + 1 < argc) movie_path = argv[++i];
        else if (a == "--no-patch") patch = false;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-firew";
    std::error_code ec;
    fs::remove_all(saves, ec);  // (the recording starts without a save)
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) return 77;
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    if (patch) core->set_widescreen(true);
    core->power();
    uint8_t* w = smbg::rt816::wram();
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    size_t f = 0;
    for (; f < mv.frames.size() && !(w[0x0100] == 0x14 && w[0x5E] > 4); ++f) run(mv.frames[f].buttons);
    for (int k = 0; k < 30; ++k) run(1 << 7);
    // (Into the level, so the camera can scroll both ways.)
    for (int k = 0; k < 120; ++k) {
        w[0x1497] = 0x40;
        run(uint16_t((1 << 7) | (1 << 1) | (k % 40 < 20 ? 1 : 0)));
    }
    int thrown = 0, reached = -1, hit = -1, hit_id = 0, hit_state = 0;
    bool active = false;
    uint8_t was[2] = {};
    for (int k = 0; k < 600 && hit < 0; ++k) {
        w[0x19] = 3, w[0x1497] = 0x40;  // fire Mario, not hurt
        for (int i = 0; i < 12; ++i)
            if (i != 5) w[0x14C8 + i] = 0;  // only the Koopa
        const int l1 = w[0x1A] | w[0x1B] << 8, kx = l1 + at;
        if (k == 0) {
            w[0x9E + 5] = 4, w[0x14C8 + 5] = 1;  // a green Koopa, about to be set up
            w[0x161A + 5] = 0xFF;
        }
        if (k < 2 || w[0x14C8 + 5] == 8) {
            w[0xE4 + 5] = uint8_t(kx), w[0x14E0 + 5] = uint8_t(kx >> 8);
            const int ky = (w[0x96] | w[0x97] << 8) + 8;
            w[0xD8 + 5] = uint8_t(ky), w[0x14D4 + 5] = uint8_t(ky >> 8);
        }
        run(uint16_t(k % 24 < 4 ? 1 << 1 : 0));
        for (int i = 0; i < 2; ++i) {
            const uint8_t id = w[0x170B + 8 + i];
            if (id == 5) {
                thrown += was[i] != 5;
                reached = std::max(reached, (w[0x171F + 8 + i] | w[0x1733 + 8 + i] << 8) - (w[0x1A] | w[0x1B] << 8));
            }
            was[i] = id;
        }
        active |= w[0x14C8 + 5] == 8 && w[0x9E + 5] == 4;
        if (active && (w[0x14C8 + 5] != 8 || w[0x9E + 5] != 4)) hit = k, hit_id = w[0x9E + 5], hit_state = w[0x14C8 + 5];
    }
    std::printf("wide-firew%s: Koopa at screen x %d; %d fireballs, farthest at screen x %d; %s (sprite %02X state %02X after %d frames)\n", patch ? "" : " (no patches)", at,
                thrown, reached, hit < 0 ? "never changed" : "changed", hit_id, hit_state, hit);
    return thrown > 0 && hit_id == 0x21 ? 0 : 1;  // (a fireball makes it a coin)
}

// smbg-tool wide-clustersw --movie m [--no-patch]
//     SMW's cluster sprites in the wide view. Level 013 (a Boo ring centred at x 416): walking in
//     from the start, the ring is there whenever one of its Boos can be in view (the game removes
//     it 128 px past the original screen, so it came late). Level 01F: the candle flames are
//     marked to go on to the view's edges.
namespace {
int g_clusters_level = -1;
}
int cmd_wide_clustersw(int argc, char** argv) {
    bool patch = true;
    std::string movie_path;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie_path = argv[++i];
        else if (a == "--no-patch") patch = false;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-clustersw";
    std::error_code ec;
    fs::remove_all(saves, ec);
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) return 77;
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    if (patch) core->set_widescreen(true);
    static smbg::snes::FrameCapture cap;
    core->set_snes_capture(&cap);
    core->power();
    uint8_t* w = smbg::rt816::wram();
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    // Up to the overworld, where the recording enters its first level.
    size_t enter = 0;
    auto start = core->snapshot();
    for (size_t f = 0; f < mv.frames.size(); ++f) {
        const int before = w[0x0100];
        run(mv.frames[f].buttons);
        if (before == 0x0E && w[0x0100] == 0x0F) {
            enter = f;
            break;
        }
    }
    if (!enter) return 2;
    // (The level number the game looks up, $05D8B9, is the one asked for.)
    smbg::rt816::set_pc_hooks(
        {0x05D8B9},
        [](void*, uint32_t) {
            if (g_clusters_level < 0) return;
            smbg::rt816::wram()[0x0E] = uint8_t(g_clusters_level);
            smbg::rt816::wram()[0x0F] = uint8_t(g_clusters_level >> 8);
        },
        nullptr);
    auto into = [&](int level) {
        core->restore(*start);
        core->set_snes_capture(&cap);
        g_clusters_level = level;
        for (size_t f = 0; f <= enter; ++f) run(mv.frames[f].buttons);
        // (Through a castle or ghost house entrance into the level itself.)
        for (int k = 0, in = 0; k < 1500 && in < 30; ++k) {
            run(0);
            in = w[0x0100] == 0x14 ? in + 1 : 0;
        }
        g_clusters_level = -1;
        return w[0x0100] == 0x14;
    };
    int failed = 0;
    if (!into(0x013)) {
        std::printf("wide-clustersw: level 013 didn't load\n");
        return 1;
    }
    int in_view = 0, missing = 0, present = 0;
    for (int k = 0; k < 400 && w[0x0100] == 0x14; ++k) {
        w[0x1497] = 0x40;  // not hurt
        run(uint16_t(1 << 7));  // walking right
        smbg::snes::WideView v;
        v.level_x = w[0x1A] | w[0x1B] << 8;
        v.level_w = w[0x5E] * 256;
        const int left = v.view_left(71), centre = 416;
        bool ring = false;
        for (int i = 0; i < 20; ++i) ring |= w[0x1892 + i] == 4;
        present += ring;
        if (std::getenv("SMBG_CLUSTERS_DEBUG") && k % 40 == 0)
            std::printf("  frame %d: camera %d view %d mario %d screens %d dir %d slots used %d/%02X rings %d clusters %d ring %d\n", k, int(v.level_x), left, w[0x94] | w[0x95] << 8, w[0x5E],
                        w[0x55], [&] { int n = 0; for (int i = 0; i < 12; ++i) n += w[0x14C8 + i] != 0; return n; }(), w[0x1692], w[0x18BA], [&] { int n = 0; for (int i = 0; i < 20; ++i) n += w[0x1892 + i] != 0; return n; }(), ring);
        if (centre + 80 > left && centre - 80 < left + 398) {
            ++in_view;
            missing += !ring;
        }
    }
    const bool ring_ok = in_view > 50 && missing == 0;
    failed += !ring_ok;
    std::printf("wide-clustersw%s: level 013, Boo ring: %d frames where it reaches the view, missing in %d (there in %d): %s\n", patch ? "" : " (no patches)",
                in_view, missing, present, ring_ok ? "ok" : "FAILED");
    if (!into(0x01F)) {
        std::printf("wide-clustersw: level 01F didn't load\n");
        return 1;
    }
    int frames = 0, marked = 0, flames = 0;
    for (int k = 0; k < 200 && w[0x0100] == 0x14; ++k) {
        w[0x1497] = 0x40;
        run(0);
        if (!cap.wide.valid) continue;
        ++frames;
        marked += cap.wide.l2_sprites_first == 124 && cap.wide.l2_sprites_last == 127;
        for (int i = 124; i < 128; ++i) flames += cap.oam[size_t(i)].y < 224;
    }
    const bool candles_ok = frames > 100 && marked == frames && flames > 0;
    failed += !candles_ok;
    std::printf("wide-clustersw%s: level 01F, candles marked in %d of %d wide frames, flames drawn %d times: %s\n", patch ? "" : " (no patches)", marked, frames,
                flames, candles_ok ? "ok" : "FAILED");
    return failed ? 1 : 0;
}

// smbg-tool wide-effectsw --movie m [--no-patch]
//     SMW's small effects in the wide view. In the recording's first level, each kind is started
//     at screen x 300 (past the original screen), -40 (before it) and 100 (on it). Two frames
//     on, the sprites it adds (against the same frames without it) must be near that place, by
//     their 9-bit x, and none a screen off on the original screen.
int cmd_wide_effectsw(int argc, char** argv) {
    bool patch = true;
    std::string movie_path;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie_path = argv[++i];
        else if (a == "--no-patch") patch = false;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    const fs::path saves = fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-effectsw";
    std::error_code ec;
    fs::remove_all(saves, ec);
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, saves, true, &err);
    if (!core) return 77;
    if (!mv.save_ram.empty()) core->load_save_ram(mv.save_ram);
    if (patch) core->set_widescreen(true);
    static smbg::snes::FrameCapture cap;
    core->set_snes_capture(&cap);
    core->power();
    uint8_t* w = smbg::rt816::wram();
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    size_t f = 0;
    for (; f < mv.frames.size() && !(w[0x0100] == 0x14 && w[0x5E] > 4); ++f) run(mv.frames[f].buttons);
    for (int k = 0; k < 30; ++k) run(1 << 7);
    for (int k = 0; k < 150; ++k) {
        w[0x1497] = 0x40;
        run(uint16_t((1 << 7) | (1 << 1)));
    }
    for (int k = 0; k < 20; ++k) run(0);  // (standing)
    const auto base = core->snapshot();
    struct Kind {
        const char* name;
        void (*start)(uint8_t* w, int x, int y);
        bool source = false;  // smoke: something there that makes it (its screen is told by what's near)
    };
    const Kind kinds[] = {
        {"brick piece", [](uint8_t* w, int x, int y) {
             w[0x17F0] = 1, w[0x1808] = uint8_t(x), w[0x18EA] = uint8_t(x >> 8), w[0x17FC] = uint8_t(y), w[0x1814] = uint8_t(y >> 8);
             w[0x182C] = 0, w[0x1820] = 0xF8, w[0x1850] = 0;
         }},
        {"score (200)", [](uint8_t* w, int x, int y) {
             w[0x16E1] = 2, w[0x16ED] = uint8_t(x), w[0x16F3] = uint8_t(x >> 8), w[0x16E7] = uint8_t(y), w[0x16F9] = uint8_t(y >> 8);
             w[0x16FF] = 0x30, w[0x1705] = 0;
         }},
        {"smoke puff", [](uint8_t* w, int x, int y) {
             w[0x17C0] = 1, w[0x17C8] = uint8_t(x), w[0x17C4] = uint8_t(y), w[0x17CC] = 0x1B;
         }, true},
        {"contact star", [](uint8_t* w, int x, int y) {
             w[0x17C0] = 2, w[0x17C8] = uint8_t(x), w[0x17C4] = uint8_t(y), w[0x17CC] = 0x08;
         }, true},
        {"puff (extended)", [](uint8_t* w, int x, int y) {
             w[0x170B] = 1, w[0x171F] = uint8_t(x), w[0x1733] = uint8_t(x >> 8), w[0x1715] = uint8_t(y), w[0x1729] = uint8_t(y >> 8);
             w[0x176F] = 0x0F;
         }},
        {"bouncing block", [](uint8_t* w, int x, int y) {
             w[0x1699] = 1, w[0x16A5] = uint8_t(x), w[0x16AD] = uint8_t(x >> 8), w[0x16A1] = uint8_t(y), w[0x16A9] = uint8_t(y >> 8);
             w[0x16B1] = 0xC0, w[0x16B5] = 0, w[0x16C5] = 8, w[0x16C9] = 0, w[0x1901] = 0;
         }},
        {"block coin", [](uint8_t* w, int x, int y) {
             w[0x17D0] = 1, w[0x17E0] = uint8_t(x), w[0x17EC] = uint8_t(x >> 8), w[0x17D4] = uint8_t(y), w[0x17E8] = uint8_t(y >> 8);
             w[0x17D8] = 0xD0, w[0x17E4] = 0;
         }},
    };
    // The sprites drawn after two frames: (9-bit x as signed, y, tile).
    auto drawn = [&]() {
        std::vector<std::array<int, 3>> v;
        for (const auto& s : cap.oam) {
            if (s.y >= 224 && s.y < 240) continue;
            const int sx = s.x >= 512 - 160 ? int(s.x) - 512 : int(s.x);
            v.push_back({sx, s.y, s.character});
        }
        return v;
    };
    int failed = 0;
    for (const Kind& kd : kinds) {
        for (int rel : {300, -40, 100}) {
            core->restore(*base);
            core->set_snes_capture(&cap);
            const int l1 = w[0x1A] | w[0x1B] << 8, ly = w[0x1C] | w[0x1D] << 8;
            const int y = (w[0x96] | w[0x97] << 8) - 40;
            const int x = l1 + rel;
            auto koopa = [&] {  // (a green Koopa, about to be set up, at the place)
                w[0x9E + 5] = 4, w[0x14C8 + 5] = 1, w[0x161A + 5] = 0xFF;
                w[0xE4 + 5] = uint8_t(x), w[0x14E0 + 5] = uint8_t(x >> 8), w[0xD8 + 5] = uint8_t(y + 16), w[0x14D4 + 5] = uint8_t((y + 16) >> 8);
            };
            if (kd.source) koopa();
            kd.start(w, x, y);
            for (int k = 0; k < 2; ++k) w[0x1497] = 0x40, run(0);
            const auto with = drawn();
            core->restore(*base);
            core->set_snes_capture(&cap);
            if (kd.source) koopa();
            for (int k = 0; k < 2; ++k) w[0x1497] = 0x40, run(0);
            const auto without = drawn();
            int near = 0, wrong = 0;
            std::string seen;
            for (const auto& e : with) {
                if (std::find(without.begin(), without.end(), e) != without.end()) continue;
                seen += " " + std::to_string(e[0]);
                if (std::abs(e[0] - rel) <= 24 && std::abs(e[1] - (y - ly)) <= 40) ++near;
                else if (rel < 0 || rel >= 256 ? (e[0] >= 0 && e[0] < 256) : true) ++wrong;
            }
            // (Out in the extra space nothing must be on the original screen; on it, it must show.)
            const bool ok = wrong == 0 && near > 0;
            failed += !ok;
            std::printf("wide-effectsw%s: %-16s at screen x %4d: %d near, %d elsewhere (x:%s): %s\n", patch ? "" : " (no patches)", kd.name, rel, near, wrong,
                        seen.empty() ? " none" : seen.c_str(), ok ? "ok" : "FAILED");
        }
    }
    return failed ? 1 : 0;
}

// smbg-tool wide-far3
//     SMB3, in 1-1: things a whole screen apart look the same in the game's 8 bits. A cannonball
//     there doesn't hurt Mario (one beside him does), and a platform past the edge is whole while
//     an enemy stands where its far end would be in 8 bits.
int cmd_wide_far3(int, char**) {
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-far3", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto& nes = *core->nes_machine();
    auto wr = [&](int a, int v) { nes.mapper()->cpu_write(uint16_t(a), uint8_t(v)); };
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    for (int f = 0; f < 900; ++f) run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
    ram[0x75] = 0x20, ram[0x77] = 0, ram[0x79] = 0x40;  // 1-1's space
    run(0);
    for (int f = 0; f < 4; ++f) run(0x01);
    for (int f = 0; f < 420; ++f) ram[0x0552] = 0x20, run(0);
    if (ram[0x070A] == 0) {
        std::printf("wide-far3: not in a level\n");
        return 1;
    }
    auto entered = core->snapshot();  // (Mario's at the left: a screen away is in view)
    for (int f = 0; f < 150; ++f) ram[0x0552] = 0x20, run(0x80);  // (so there's a screen to the left)
    for (int f = 0; f < 60; ++f) ram[0x0552] = 0x20, run(0);
    auto start = core->snapshot();
    int failed = 0;
    auto check = [&](const char* what, bool ok, const std::string& how) {
        std::printf("  %-60s %s\n", what, ok ? "ok" : ("FAILED " + how).c_str());
        failed += !ok;
    };
    auto clear = [&]() {
        for (int i = 0; i < 8; ++i) ram[0x0661 + i] = 0, wr(0x7FC6 + i, 0);
    };
    for (int far = 0; far < 2; ++far) {
        core->restore(*entered);
        clear();
        ram[0x0552] = 0, ram[0xED] = 1, ram[0x0578] = 0;
        bool hurt = false;
        for (int f = 0; f < 12; ++f) {
            const int at = ram[0x75] * 256 + ram[0x90] + (far ? 256 : 0), y = int8_t(ram[0x87]) * 256 + ram[0xA2] + 12;
            auto& s = nes.ppu().wide_scratch;
            wr(0x7FC6 + 3, 0x0B), ram[0x05C9 + 3] = uint8_t(at), ram[0x05BF + 3] = uint8_t(y), wr(0x7FD5 + 3, y >> 8), ram[0x06C7 + 3] = 0;
            s.proj_id[3] = 0x0B, s.proj_x[3] = int16_t(at);
            run(0);
            hurt |= ram[0xED] == 0 || ram[0xF1] || ram[0x057A] || ram[0x0552] > 0x20;
        }
        check(far ? "a cannonball a screen away doesn't hurt" : "a cannonball beside him does", hurt != (far == 1), "");
    }
    {
        core->restore(*start);
        clear();
        int whole = 0, seen = 0;
        for (int f = 0; f < 40; ++f) {
            const int scroll = ram[0x12] * 256 + ram[0xFD], top = int8_t(ram[0x0542]) * 256 + ram[0x0543];
            auto object = [&](int slot, uint8_t id, int x, int y) {
                if (f == 0) ram[0x0661 + slot] = 2, ram[0x0671 + slot] = id, ram[0xBE + slot] = ram[0xD0 + slot] = 0, ram[0x0651 + slot] = 0;
                ram[0x76 + slot] = uint8_t(x >> 8), ram[0x91 + slot] = uint8_t(x), ram[0x88 + slot] = uint8_t(y >> 8), ram[0xA3 + slot] = uint8_t(y);
            };
            ram[0x0552] = 0x20;
            object(2, 0x36, scroll + 262, top + 60);       // a platform (48 px wide), just past the edge
            object(1, 0x72, scroll + 262 + 36 - 256, top + 60);  // a Goomba, where its end is in 8 bits
            run(0);
            if (f < 4) continue;
            bool any = false;
            for (int q = 0; q < 64; ++q) any |= std::abs(cap.sprite_y(q, true) - 60) < 6 && cap.sprite_x(q, true) >= 262 + 36 && cap.sprite_x(q, true) <= 262 + 44;
            ++seen, whole += any;
        }
        check("a platform past the edge is whole", whole == seen, std::to_string(whole) + " of " + std::to_string(seen) + " frames");
    }
    return failed ? 1 : 0;
}

// smbg-tool wide-log3 --movie m [--from F] [--to F] [--png prefix --at F,F-F/step] [--verbose] [--ram file]
//     SMB3: plays a recording as it was played and lists when Mario is hurt (with what's near), the
//     projectiles in view that aren't drawn, and objects' sprites that stand far from every object.
int cmd_wide_log3(int argc, char** argv) {
    std::string movie_path, prefix;
    size_t from = 0, to = size_t(-1);
    bool verbose = false;
    std::string ram_path;  // the 2 KB of RAM after each frame, one after the other
    std::vector<std::array<int, 3>> at;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--png" && next) prefix = argv[++i];
        else if (a == "--from" && next) from = size_t(std::atoi(argv[++i]));
        else if (a == "--to" && next) to = size_t(std::atoi(argv[++i]));
        else if (a == "--verbose") verbose = true;
        else if (a == "--ram" && next) ram_path = argv[++i];
        else if (a == "--at" && next) {
            std::string s = argv[++i];
            for (size_t p = 0; p < s.size();) {
                const size_t q = s.find(',', p);
                int lo = 0, hi = 0, step = 1;
                const int n = std::sscanf(s.substr(p, q - p).c_str(), "%d-%d/%d", &lo, &hi, &step);
                at.push_back({lo, n > 1 ? hi : lo, std::max(1, step)});
                p = q == std::string::npos ? s.size() : q + 1;
            }
        }
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    smbg::Movie mv;
    if (!mv.load(movie_path, &err)) return 2;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-log3", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_widescreen(true);
    core->power();
    size_t size = 0;
    const uint8_t* ram = core->system_ram(&size);
    auto& nes = *core->nes_machine();
    auto rd = [&](int a) { return nes.mapper()->cpu_read(uint16_t(a), 0); };
    int hurt_was = 0, dying_was = 0, suit_was = 0, hurts = 0, undrawn = 0, strays = 0, proj_frames = 0;
    std::map<std::string, int> kinds;
    FILE* ram_out = ram_path.empty() ? nullptr : std::fopen(ram_path.c_str(), "wb");
    std::array<int, 8> missing{}, id_was{}, x_was{};
    int fired = 0;
    for (size_t f = 0; f < mv.frames.size() && f <= to; ++f) {
        if (f == from) core->set_frame_capture(&cap);
        const uint8_t fl = mv.frames[f].flags;
        if (fl & smbg::MovieFrame::kReset) core->reset();
        if (fl & smbg::MovieFrame::kSettings) {
            if (core->infinite_lives() != ((fl & smbg::MovieFrame::kInfiniteLives) != 0)) core->set_infinite_lives(fl & smbg::MovieFrame::kInfiniteLives);
            if (core->no_slowdown() != ((fl & smbg::MovieFrame::kNoSlowdown) != 0)) core->set_no_slowdown(fl & smbg::MovieFrame::kNoSlowdown);
            core->set_narrow_view(fl & smbg::MovieFrame::kNarrowView);
        }
        core->set_buttons(mv.frames[f].buttons);
        core->run_frame();
        core->audio().clear();
        if (f < from) continue;
        if (ram_out) std::fwrite(ram, 1, 0x800, ram_out);
        for (const auto& r : at)
            if (int(f) >= r[0] && int(f) <= r[1] && (int(f) - r[0]) % r[2] == 0) write_rgba_png(prefix + "_" + std::to_string(f) + ".png", wide_picture(cap, 71, true), 398, 224);
        if (ram[0x070A] == 0) continue;
        const int scroll = ram[0x12] * 256 + ram[0xFD], top = int8_t(ram[0x0542]) * 256 + ram[0x0543];
        const int mx = ram[0x75] * 256 + ram[0x90], my = int8_t(ram[0x87]) * 256 + ram[0xA2];
        const auto& s = nes.ppu().wide_scratch;
        auto list = [&]() {
            std::string t;
            char b[128];
            for (int o = 0; o < 8; ++o)
                if (ram[0x0661 + o]) {
                    std::snprintf(b, sizeof b, "  obj%d id %02X st %d at %+d,%+d timer %02X vis %02X", o, ram[0x0671 + o], ram[0x0661 + o], int16_t(ram[0x76 + o] * 256 + ram[0x91 + o] - mx), int16_t(ram[0x88 + o] * 256 + ram[0xA3 + o] - my), ram[0x0518 + o], ram[0x0651 + o]);
                    t += b;
                }
            for (int p = 0; p < 8; ++p)
                if (rd(0x7FC6 + p)) {
                    std::snprintf(b, sizeof b, "  proj%d id %02X at %+d (8 bits %+d),%+d", p, rd(0x7FC6 + p), s.proj_x[size_t(p)] - mx, int8_t(uint8_t(ram[0x05C9 + p] - ram[0x90])), int(int16_t(rd(0x7FD5 + p) * 256 + ram[0x05BF + p] - my)));
                    t += b;
                }
            return t;
        };
        const int hurt = ram[0x0552], dying = ram[0xF1];
        if ((hurt > hurt_was + 8 && hurt_was == 0) || ram[0xED] < suit_was || (dying && !dying_was)) {
            ++hurts;
            std::printf("f%zu %s world %d tileset %d scroll %d mario %d,%d suit %d:%s\n", f, dying ? "DIES" : "HURT", ram[0x0727] + 1, ram[0x070A], scroll, mx - scroll, my - top, ram[0xED], list().c_str());
        }
        hurt_was = hurt, dying_was = dying, suit_was = ram[0xED];
        if (verbose) std::printf("f%zu scroll %d mario %d,%d cam %02X tileset %d chr %02X %02X %02X %02X %02X %02X:%s\n", f, scroll, mx - scroll, my - top, ram[0x05FC], ram[0x070A], ram[0x071B], ram[0x071C], ram[0x071D], ram[0x071E], ram[0x071F], ram[0x0720], list().c_str());
        const int left = cap.bg.valid ? cap.bg.view_left(71) : scroll - 71;
        for (int p = 0; p < 8; ++p) {
            const int id = rd(0x7FC6 + p), x = s.proj_x[size_t(p)], y = int16_t(rd(0x7FD5 + p) * 256 + ram[0x05BF + p]) - top;
            if (!id || x < left + 4 || x > left + 398 - 20 || y < 8 || y > 170) {
                missing[size_t(p)] = 0;
                id_was[size_t(p)] = id, x_was[size_t(p)] = x;
                continue;
            }
            ++proj_frames;
            if (id == 0x0B && (id_was[size_t(p)] != 0x0B || std::abs(x - x_was[size_t(p)]) > 12)) {  // just fired: from where?
                int best = 9999;
                for (int k = 0; k < 8; ++k)
                    if (rd(0x7A15 + k)) best = std::min(best, std::abs(rd(0x7A2D + k) * 256 + rd(0x7A35 + k) - x));
                ++fired;
                if (best > 40) ++strays, std::printf("f%zu proj%d starts %d px from any cannon, screen x %d y %d (was %d)\n", f, p, best, x - scroll, y, x_was[size_t(p)] - scroll);
            }
            id_was[size_t(p)] = id, x_was[size_t(p)] = x;
            bool any = false;
            for (int q = 0; q < 64; ++q) any |= cap.sprite_y(q, true) < 200 && std::abs(cap.sprite_x(q, true) - (x - scroll) - 4) < 20 && std::abs(cap.sprite_y(q, true) - y - 4) < 28;
            missing[size_t(p)] = any ? 0 : missing[size_t(p)] + 1;
            if (!any) {
                ++undrawn;
                ++kinds["id " + std::to_string(id) + (x - scroll < 0 || x - scroll > 248 ? " outside" : " inside")];
                if (missing[size_t(p)] == 4) std::printf("f%zu proj%d id %02X undrawn for 4 frames, screen x %d y %d (8 bits %d)\n", f, p, id, x - scroll, y, uint8_t(ram[0x05C9 + p] - ram[0xFD]));
            }
        }
    }
    for (const auto& [k, n] : kinds) std::printf("undrawn: %s: %d frames\n", k.c_str(), n);
    if (ram_out) std::fclose(ram_out);
    std::printf("wide-log3: %d cannonballs fired in view, %d away from every cannon\n", fired, strays);
    std::printf("wide-log3: hurt %d times; %d of %d projectile frames undrawn\n", hurts, undrawn, proj_frames);
    return 0;
}

// smbg-tool wide-survey [--world W] [--frames N] [--png prefix] [--no-patch]
//     SMB3: enters every space of every world map and plays a little (holding right), with the
//     widescreen patches. Reports each level: its kind, auto-scroll, how often the wide picture
//     was used, sprites placed on the wrong side, and how full the object slots got.
int cmd_wide_survey(int argc, char** argv) {
    int only = -1, frames = 420, screen = -1;  // screen: one map screen (0-3) only
    std::string prefix, maps;  // maps: a folder for a picture of each whole area instead
    bool patch = true, sweep = false;  // sweep: carried back and forth through the level at a run
    int pops = 0, unseen = 0, pops_full = 0, came = 0, paused = 0, pause_bad = 0, no_card = 0;
    std::map<std::string, int> full_of;  // what the slots hold while all are in use
    int lacking = 0;  // frames an object is absent because there was no slot
    std::map<int, int> absent;  // objects not there while their place was well in view (frames, by id)
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--world" && i + 1 < argc) only = std::atoi(argv[++i]) - 1;
        else if (a == "--screen" && i + 1 < argc) screen = std::atoi(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
        else if (a == "--no-patch") patch = false;
        else if (a == "--sweep") sweep = true;
        else if (a == "--maps" && i + 1 < argc) maps = argv[++i];
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    int levels = 0, bad = 0;
    smbg::nes::CartInfo cart;
    if (!smbg::make_nes_cart(roms, smbg::GameId::SMB3, cart, &err)) return 77;
    smbg::nes::Nes rom;  // (only for its program ROM)
    if (!rom.load(std::move(cart), &err)) return 2;
    size_t prg_size = 0;
    const uint8_t* prg = rom.mapper()->prg_rom(&prg_size);
    for (int world = 0; world < 8; ++world) {
        if (only >= 0 && world != only) continue;
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMB3, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-survey", true, &err);
        if (!core) return 77;
        smbg::nes::FrameCapture cap;
        core->set_frame_capture(&cap);
        if (patch) core->set_widescreen(true);
        core->power();
        size_t size = 0;
        uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
        auto run = [&](uint16_t b) {
            core->set_buttons(b);
            core->run_frame();
            core->audio().clear();
        };
        for (int f = 0; f < 900; ++f) {  // title screen, then the map
            run(f > 60 && f % 60 < 4 && f < 500 ? 0x08 : 0);
            ram[0x0727] = uint8_t(world);
        }
        auto map = core->snapshot();
        // The world's real entrances (PRG012): row << 4 | tileset, screen << 4 | column. Then its
        // airship, entered from the first one with the airship's pointers put in (kind 1), and
        // the other ships' table (kind 2).
        struct Entry {
            int sx, gx, gy, tileset, kind;
            uint16_t lay = 0, obj = 0;
        };
        std::vector<Entry> entries;
        {
            const uint8_t* b12 = prg + 12 * 0x2000 - 0xA000;  // bank 12 at $A000
            auto word = [&](int a) { return b12[a] | b12[a + 1] << 8; };
            const int rows = word(0xB3DC + world * 2), cols = word(0xB3EE + world * 2);
            for (int i = 0; i < cols - rows && i < 64; ++i)
                entries.push_back(Entry{b12[cols + i] >> 4, b12[cols + i] & 15, b12[rows + i] >> 4, b12[rows + i] & 15, 0});
            if (entries.empty()) continue;
            // Each level's other area (its header: the area's layout, objects and tileset), kind 3.
            const int layouts = word(0xB412 + world * 2);
            std::vector<Entry> others;
            for (size_t i = 0; i < entries.size(); ++i) {
                const int lay = word(layouts + int(i) * 2), ts = entries[i].tileset;
                if (ts == 7 || ts == 15 || lay < 0xA000 || lay >= 0xE000) continue;
                const size_t bank = prg[30 * 0x2000 + (lay >= 0xC000 ? 0x3D6 : 0x3E9) + ts];
                const uint8_t* h = prg + bank * 0x2000 + (lay & 0x1FFF);
                Entry o = entries[i];
                o.kind = 3, o.lay = uint16_t(h[0] | h[1] << 8), o.obj = uint16_t(h[2] | h[3] << 8), o.tileset = h[6] & 15;
                if (o.lay >= 0xA000 && o.lay < 0xE000 && o.obj >= 0xC000 && o.tileset) others.push_back(o);
            }
            Entry ship = entries[0];
            ship.kind = 1, ship.tileset = 10, ship.lay = uint16_t(word(0xB281 + world * 2)), ship.obj = uint16_t(word(0xB291 + world * 2));
            entries.push_back(ship);
            ship.kind = 2, ship.lay = uint16_t(word(0xB327 + world * 2)), ship.obj = uint16_t(word(0xB337 + world * 2));
            entries.push_back(ship);
            entries.insert(entries.end(), others.begin(), others.end());
        }
        for (const Entry& e : entries) {
            {
                {
                    const int sx = e.sx, gx = e.gx, gy = e.gy;
                    if (screen >= 0 && sx != screen) continue;
                    if (e.tileset == 7 || e.tileset == 15) continue;  // Toad houses, bonus panels
                    core->restore(*map);
                    ram[0x75] = uint8_t(gy * 16), ram[0x77] = uint8_t(sx), ram[0x79] = uint8_t(gx * 16);  // World_Map_Y / XHi / X
                    // Other levels than the entrance's own: put their pointers in where the game has
                    // just looked its own up (PRG030 $892A).
                    core->nes_machine()->set_pc_hooks(
                        {0x892A},
                        [](void* ctx, smbg::nes::Nes& n, uint16_t) {
                            const Entry& e = *static_cast<const Entry*>(ctx);
                            if (!e.kind || n.mapper()->cpu_read(0x892A, 0) != 0xAD || n.mapper()->cpu_read(0x892B, 0) != 0x27) return;
                            uint8_t* r = n.ram();
                            r[0x61] = uint8_t(e.lay), r[0x62] = uint8_t(e.lay >> 8), r[0x65] = uint8_t(e.obj), r[0x66] = uint8_t(e.obj >> 8);
                            r[0x070A] = uint8_t(e.tileset);
                        },
                        const_cast<Entry*>(&e));
                    const int map_tile = core->nes_machine()->mapper()->cpu_read(uint16_t(0x6110 + sx * 0x1B0 + ((gy - 2) * 16 & 0xF0) + gx), 0);
                    run(0);
                    for (int f = 0; f < 4; ++f) run(0x01);
                    int tileset = 0, wait = 0;
                    for (; wait < 200 && (tileset = ram[0x070A]) == 0; ++wait) run(0);
                    if (!tileset) continue;
                    // Wait until the level is on screen.
                    for (int f = 0; f < 260; ++f) run(0);
                    ++levels;
                    if (!maps.empty()) {
                        auto* m = core->nes_machine()->mapper();
                        const bool vert = ram[0x03EF] != 0;
                        const int screens = ram[0x22] + 1;
                        std::string objects;
                        for (int i = 0; i < 46; ++i) {
                            const uint8_t id = m->cpu_read(uint16_t(0x7B41 + 3 * i), 0);
                            if (id == 0xFF) break;
                            char o[32];
                            std::snprintf(o, sizeof o, " %02X@%d,%d", id, m->cpu_read(uint16_t(0x7B42 + 3 * i), 0), m->cpu_read(uint16_t(0x7B43 + 3 * i), 0) & 0x1F);
                            objects += o;
                        }
                        char name[96];
                        std::snprintf(name, sizeof name, "w%d_k%d_%d_%d_%d", world + 1, e.kind, sx, gx, gy);
                        std::printf("%s maptile %02X tileset %d screens %d%s auto %d mario %d,%d lay %02X%02X obj %02X%02X:%s\n", name, map_tile, ram[0x070A], screens, vert ? " VERTICAL" : "", int8_t(ram[0x05FC]), ram[0x75] * 256 + ram[0x90], int8_t(ram[0x87]) * 256 + ram[0xA2], ram[0x62], ram[0x61], ram[0x66], ram[0x65], objects.c_str());
                        const int ts = ram[0x070A];
                        if (!vert && ts > 0 && ts < 19 && !cap.chr.empty()) {
                            const size_t table = size_t(prg[30 * 0x2000 + 0x1AA7 + ts]) * 0x2000;
                            const auto& L = cap.lines[100];
                            const auto& chr = cap.chr[std::min<size_t>(L.chr, cap.chr.size() - 1)];
                            const int base = (L.ctrl & 0x10) ? 0x1000 : 0, W = screens * 256, H = 27 * 16;
                            std::vector<uint32_t> px(size_t(W * H));
                            for (int y = 0; y < H; ++y)
                                for (int x = 0; x < W; ++x) {
                                    const uint8_t t = m->cpu_read(uint16_t(0x6000 + (x >> 8) * 0x1B0 + (y >> 4) * 16 + ((x >> 4) & 15)), 0);
                                    const uint8_t tile = prg[table + size_t(((x >> 3) & 1) * 0x200 + ((y >> 3) & 1) * 0x100) + t];
                                    const size_t a = size_t(base + tile * 16 + (y & 7));
                                    const int bit = 7 - (x & 7), p = ((chr[a] >> bit) & 1) | (((chr[a + 8] >> bit) & 1) << 1);
                                    px[size_t(y * W + x)] = smbg::nes::palette_rgba()[size_t(L.palette[size_t(p ? (t >> 6) * 4 + p : 0)] & 0x3F)] | 0xFF000000u;
                                }
                            write_rgba_png(maps + "/" + name + ".png", px, W, H);
                        }
                        std::fflush(stdout);
                        continue;
                    }
                    int wide = 0, pillar = 0, autos = 0, drawn = 0, vert = 0, proj = 0, proj_in = 0, flips = 0, full = 0, ext_sprites = 0, seen = 0;
                    smbg::nes::FrameCapture prev;
                    std::string shot;
                    int was[5] = {}, last_left = 0;
                    for (int f = 0; f < frames; ++f) {
                        ram[0x0552] = 0x20;  // flashing: not hurt
                        if (sweep && ram[0x070A] && !ram[0x03EF]) {
                            const bool back = f % 400 >= 260;
                            const int x = std::clamp(ram[0x75] * 256 + ram[0x90] + (back ? -3 : 3), 24, (ram[0x22] + 1) * 256 - 32);
                            ram[0x75] = uint8_t(x >> 8), ram[0x90] = uint8_t(x), ram[0xBD] = back ? 0xD0 : 0x30, ram[0xCF] = 0, ram[0xD8] = 1;
                            ram[0x87] = 1, ram[0xA2] = 0x20;
                            run(back ? 0x42 : 0x82);
                        } else {
                            run(uint16_t(0x80 | (f % 50 < 20 ? 0x01 : 0)));
                        }
                        if (sweep && f % 200 == 150 && ram[0x070A] && cap.bg.valid) {  // paused: every letter where the game put it
                            auto here = core->snapshot();
                            for (int q = 0; q < 12; ++q) run(q == 2 ? 0x08 : 0);
                            int shown = 0, off = 0;
                            if (ram[0x0376])
                                for (int q = 0; q < 64; ++q)
                                    if (cap.oam[size_t(q * 4)] < 239) ++shown, off += cap.sprite_x(q, true) != cap.oam[size_t(q * 4 + 3)];
                            paused += shown >= 5, pause_bad += off > 0;
                            core->restore(*here);
                            run(0);
                        }
                        const int left = cap.bg.view_left(71);
                        if (sweep && f > 60 && cap.bg.valid && ram[0x070A] && !ram[0x03EF] && (ram[0x22] + 1) * 256 >= 398) {
                            auto* m = core->nes_machine()->mapper();
                            for (int i = 0; i < 46; ++i) {
                                const uint8_t id = m->cpu_read(uint16_t(0x7B41 + 3 * i), 0);
                                if (id == 0xFF) break;
                                const int at = m->cpu_read(uint16_t(0x7B42 + 3 * i), 0) * 16 - left;
                                if (id >= 0xB4 || at < 40 || at > 340 || (m->cpu_read(uint16_t(0x7B10 + i), 0) & 0x80)) continue;
                                if (!absent[id]++ && std::getenv("SMBG_LOG_ABSENT")) std::printf("  f %d: %02X (place %d) is absent at view %d (scroll %d)\n", f, id, i, at, left);
                                no_card += id == 0x41;
                                lacking += (core->nes_machine()->ppu().wide_scratch.box_r[size_t(i >> 5)] >> (i & 31)) & 1;
                            }
                        }
                        if (sweep && f > 60 && cap.bg.valid && ram[0x070A]) {
                            int used = 0;
                            for (int q = 0; q < 5; ++q) used += ram[0x0661 + q] != 0;
                            for (int q = 0; q < 5 && used == 5; ++q) {
                                const int x = ram[0x76 + q] * 256 + ram[0x91 + q] - left, y = int16_t(ram[0x88 + q] * 256 + ram[0xA3 + q]) - ram[0x0542] * 256 - ram[0x0543];
                                const int st = ram[0x0661 + q], id = ram[0x0671 + q];
                                std::string what = x < -24 || x > 400 ? "out of view, sideways" : y < -40 || y > 208 ? "in view sideways, above or below it" : id >= 0xA0 && id <= 0xA7 ? "in view: a plant" : "in view";
                                if (st != 2) what += " (state " + std::to_string(st) + ")";
                                ++full_of[what];
                            }
                        }
                        for (int i = 0; i < 5; ++i) {
                            const int at = ram[0x76 + i] * 256 + ram[0x91 + i] - left;
                            const uint8_t place = ram[0x0659 + i];
                            if (!was[i] && ram[0x0661 + i] && cap.bg.valid && f > 20 && place < 46 && std::abs(left - last_left) < 32) {
                                int used = 0;
                                for (int q = 0; q < 5; ++q) used += ram[0x0661 + q] != 0;
                                ++came;
                                const int oy = int16_t(ram[0x88 + i] * 256 + ram[0xA3 + i]) - ram[0x0542] * 256 - ram[0x0543];
                                const bool hidden = oy < -32 || oy > 192 || (ram[0x0671 + i] >= 0xA0 && ram[0x0671 + i] < 0xA8 && !(ram[0x0671 + i] & 1));  // (or an upright plant, in its pipe)
                                if (at > -16 && at < 396 && hidden) ++unseen;
                                if (at > -16 && at < 396 && !hidden) {
                                    ++pops, pops_full += used == 5;
                                    std::printf("  f %d: %02X (place %d) appears in view at %d (scroll %d, used %d)\n", f, ram[0x0671 + i], place, at, left, used);
                                }
                            }
                            was[i] = ram[0x0661 + i];
                        }
                        last_left = left;
                        ++seen;
                        wide += cap.bg.valid;
                        pillar += cap.bg.pillars;
                        drawn += smbg::nes::line_scroll(cap, 100).rendering;
                        vert += ram[0x03EF] != 0;
                        for (int p = 0; p < 8; ++p) {
                            const auto& ws = core->nes_machine()->ppu().wide_scratch;
                            if (!core->nes_machine()->mapper()->cpu_read(uint16_t(0x7FC6 + p), 0)) continue;
                            const int r = ws.proj_x[size_t(p)] - ram[0x12] * 256 - ram[0xFD];
                            ++(r < 0 || r >= 256 ? proj : proj_in);
                        }
                        autos += int8_t(ram[0x05FC]) > 0;
                        int used = 0;
                        for (int i = 0; i < 5; ++i) used += ram[0x0661 + i] != 0;
                        full += used == 5;
                        if (cap.bg.valid && cap.wide.valid && prev.wide.valid)
                            for (int i = 0; i < 64; ++i) {
                                const int wx = cap.sprite_x(i, true);
                                if (cap.sprite_y(i, true) >= 239) continue;
                                ext_sprites += wx < -8 || wx >= 256;
                                if (prev.sprite_y(i, true) >= 239 || cap.oam[size_t(i * 4 + 1)] != prev.oam[size_t(i * 4 + 1)]) continue;
                                const int d8 = int8_t(uint8_t(cap.oam[size_t(i * 4 + 3)] - prev.oam[size_t(i * 4 + 3)]));
                                if (std::abs(d8) <= 8 && std::abs(cap.sprite_y(i, true) - prev.sprite_y(i, true)) <= 8 &&
                                    std::abs(wx - prev.sprite_x(i, true)) >= 128) {
                                    ++flips;
                                    std::printf("  f %d sprite %d tile %02X y %d: x %d -> %d, scroll %d; objects (id state x):", f, i,
                                                cap.oam[size_t(i * 4 + 1)], cap.sprite_y(i, true), prev.sprite_x(i, true), wx, cap.bg.level_x);
                                    for (int o = 0; o < 8; ++o)
                                        if (ram[0x0661 + o])
                                            std::printf(" %02X/%d/%+d", ram[0x0671 + o], ram[0x0661 + o],
                                                        ram[0x76 + o] * 256 + ram[0x91 + o] - ram[0x12] * 256 - ram[0xFD]);
                                    std::printf("\n");
                                }
                            }
                        prev = cap;
                        if (!prefix.empty() && f == frames / 2) {
                            shot = prefix + "_w" + std::to_string(world + 1) + "_" + std::to_string(e.kind) + "_" + std::to_string(sx) + "_" + std::to_string(gx) + "_" + std::to_string(gy) + ".png";
                            write_rgba_png(shot, wide_picture(cap, 71, false), 398, 224);
                        }
                    }
                    bad += flips > 0;
                    std::printf("world %d %s %d,%d,%d: tileset %02d%s%s  drawn %3d%%  wide %3d%%  black sides %3d%%  sprites outside %d  wrong side %d  slots full %d  projectiles outside %d of %d%s\n",
                                world + 1, e.kind == 1 ? "airship" : e.kind == 2 ? "ship" : e.kind == 3 ? "other" : "map", sx, gx, gy, e.tileset, autos ? " AUTO-SCROLL" : "", vert ? " VERTICAL" : "", drawn * 100 / seen, wide * 100 / seen, pillar * 100 / seen, ext_sprites,
                                flips, full, proj, proj + proj_in, ram[0x070A] == 0 ? "  (left the level)" : "");
                    std::fflush(stdout);
                }
            }
        }
    }
    std::printf("wide-survey: %d levels, %d with sprites on the wrong side; %d objects came in, %d in view (%d with every slot then in use); paused %d times, %d with letters out of place; %d frames without the goal card; %d came in view unseen\n", levels, bad, came, pops, pops_full, paused, pause_bad, no_card, unseen);
    if (sweep) std::printf("wide-survey: %d frames an object is missing for want of a slot\n", lacking);
    for (const auto& [what, k] : full_of) std::printf("  slots full: %s: %d\n", what.c_str(), k);
    for (const auto& [id, k] : absent) std::printf("  %02X absent %d frames\n", id, k);
    if (sweep) return pause_bad || no_card || came < 100 || (pops - pops_full) * 50 > came ? 1 : 0;  // (Mario, carried along, wraps at auto-scroll edges)
    return bad ? 1 : 0;
}

// smbg-tool wide-survey2 [--level F-L] [--frames N] [--png prefix] [--no-patch] [--quiet] [--movie m]
//     SMB2: enters every area of every level (put in the game's own area transition), at every
//     second screen, and runs to the right, never hurt: are horizontal areas wide, does any
//     sprite show on the wrong side, does anything appear or vanish inside the extra space?
int cmd_wide_survey2(int argc, char** argv) {
    int first = 0, last = 19, frames = 260;
    std::string prefix, movie = "tests/movies/smb2u_crowds.smbgmov";
    bool patch = true, quiet = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--level" && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%d-%d", &first, &last) == 1) last = first;
        } else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
        else if (a == "--no-patch") patch = false;
        else if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--quiet") quiet = true;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, smbg::GameId::SMB2USA, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-survey2", true, &err);
    if (!core) return 77;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    if (patch) core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    // A recording's start, into 1-1.
    smbg::Movie mv;
    if (!mv.load(movie, &err)) return 2;
    for (size_t f = 0; f < 1250 && f < mv.frames.size(); ++f) run(mv.frames[f].buttons);
    auto start = core->snapshot();
    struct Target {
        int level = 0, area = 0, page = 0;
    } target;
    // The game has just read its own area transition (F6A1's RTS): ours instead.
    core->nes_machine()->set_pc_hooks(
        {0xF6BF},
        [](void* ctx, smbg::nes::Nes& n, uint16_t pc) {
            const Target& t = *static_cast<const Target*>(ctx);
            if (n.mapper()->cpu_read(pc, 0) != 0x60 || n.mapper()->cpu_read(uint16_t(pc - 3), 0) != 0x8D) return;
            n.ram()[0x0531] = uint8_t(t.level), n.ram()[0x0532] = uint8_t(t.area), n.ram()[0x0533] = uint8_t(t.page);
            n.ram()[0x0534] = 0;
            n.ram()[0x0635] = uint8_t(t.level / 3);
        },
        &target);
    std::set<uint64_t> seen_areas;
    int areas = 0, horizontal = 0, not_wide = 0, flips_all = 0, popped_all = 0, gone_all = 0, outside_all = 0;
    int at_view = 0, at_old = 0, faded = 0, at_old_by_slots[6] = {};  // level enemies appearing: at the view's edge, at the old 4:3 edge (by slots then in use)
    for (int level = first; level <= last; ++level)
        for (int area = 0; area < 10; ++area) {
            int pages = 0;
            for (int page = 0; page <= pages; page += 2) {
                core->restore(*start);
                target = Target{level, area, page};
                run(0);
                ram[0x0627] = 1;
                int wait = 0;
                for (; wait < 60 && ram[0x0627]; ++wait) run(0);
                for (int f = 0; f < 200; ++f) run(0);
                for (int f = 0; f < 150; ++f) run(!std::getenv("SMBG_NOPAUSE") && (f == 4 || f == 60) ? 0x08 : 0);  // pause and back (loads the world's graphics)
                if (std::getenv("SMBG_DBG")) std::printf("L%d A%d P%d: wait %d now %d %d %d state %d pages %d horiz %d\n", level, area, page, wait, ram[0x0531], ram[0x0532], ram[0x0533], ram[0x50], ram[0x053F], ram[0xEC]);
                if (ram[0x0531] != level || ram[0x0532] != area) continue;
                if (ram[0xEC] && ram[0x053F] < 10) pages = ram[0x053F];
                if (page == 0) {  // (many of the 10 areas are the same placeholder)
                    uint64_t hash = ram[0xEC];
                    for (int a = 0x6000; a < 0x6960; ++a) hash = hash * 1099511628211u + core->nes_machine()->mapper()->cpu_read(uint16_t(a), 0);
                    if (!seen_areas.insert(hash).second) break;
                }
                int wide = 0, pillar = 0, drawn = 0, seen = 0, flips = 0, popped = 0, gone = 0, outside = 0, slots = 0;
                uint8_t was[9] = {}, was_id[9] = {};
                int was_x[9] = {};
                for (int i = 0; i < 9; ++i) was[i] = ram[0x51 + i], was_id[i] = ram[0x90 + i];
                smbg::nes::FrameCapture prev;
                const int area0 = ram[0x0532];
                const bool horiz = ram[0xEC] != 0;
                int was_left = -1;
                for (int f = 0; f < frames; ++f) {
                    ram[0x04C2] = 0x1F, ram[0x0085] = 0x20;  // health, and flashing
                    run(uint16_t(0x80 | 0x40 | (f % 45 < 22 ? 0x01 : 0)));
                    if (ram[0x0532] != area0 || ram[0x50] >= 7 || ram[0x0628] != 0 || ram[0x0627] != 0) break;
                    ++seen;
                    wide += cap.bg.valid, pillar += cap.bg.pillars;
                    drawn += smbg::nes::line_scroll(cap, 100).rendering;
                    const int left = ram[0x04BE] * 256 + ram[0x04C0];
                    const int vl = cap.bg.valid ? cap.bg.view_left(71) : left;
                    int used = 0;
                    for (int i = 0; i < 9; ++i) {
                        const int x = ram[0x15 + i] * 256 + ram[0x29 + i];
                        const uint8_t st = ram[0x51 + i], id = ram[0x90 + i];
                        used += i < 5 && st;
                        const int rel = x - left, in = cap.bg.valid && left == was_left ? 1 : 1;
                        // In the extra space, well inside the view, on lines that show.
                        auto extra = [&](int wx) { return cap.bg.valid && in && (wx - left < -16 || wx - left > 264) && wx > vl + 8 && wx < vl + 382; };
                        if (st && !was[i] && i < 5 && f > 2 && horiz && cap.bg.valid && id < 0x32) {
                            int busy = 0;
                            for (int j = 0; j < 5; ++j) busy += j != i && ram[0x51 + j];
                            const bool old_edge = (rel >= 232 && rel < 300) || (rel > -60 && rel <= 8);
                            const bool fading = core->nes_machine()->ppu().wide_scratch.fade_in[size_t(i)] != 0;
                            if (old_edge) ++at_old, ++at_old_by_slots[busy], faded += fading;
                            else if (rel >= 300 || rel < -60) ++at_view;
                            if (old_edge && std::getenv("SMBG_EDGE")) {
                                std::printf("    %d-%d area %d f %d: id %02X at the old edge, x %d%s (%d slots busy:", level / 3 + 1, level % 3 + 1, area, f, id, rel, fading ? ", fading in" : "", busy);
                                for (int j = 0; j < 5; ++j)
                                    if (j != i && ram[0x51 + j]) std::printf(" %02X state %d at %d", ram[0x90 + j], ram[0x51 + j], ram[0x15 + j] * 256 + ram[0x29 + j] - left);
                                std::printf(")\n");
                            }
                        }
                        if (st && !was[i] && extra(x) && f > 2 && ram[0x1F + i] == 0 && ram[0x33 + i] < 0xE0 && id < 0x3A && id != 0x32) {
                            ++popped;
                            if (!quiet) std::printf("    f %d: id %02X appeared at screen x %d, y %d (view %d to %d)\n", f, id, rel, ram[0x33 + i], vl - left, vl + 398 - left);
                        }
                        if (!st && was[i] == 1 && extra(was_x[i]) && ram[0x1F + i] == 0 && ram[0x33 + i] < 0xE0 && was_id[i] < 0x3A) {
                            ++gone;
                            if (!quiet) std::printf("    f %d: id %02X vanished at screen x %d, y %d\n", f, was_id[i], was_x[i] - left, ram[0x33 + i]);
                        }
                        was[i] = st, was_id[i] = id, was_x[i] = x;
                    }
                    was_left = left;
                    if (std::getenv("SMBG_DBG") && horiz && !cap.bg.valid) std::printf("    f %d not wide: left %d pages %d sub %d state %d scroll %d rendering %d raw %d\n", f, left, ram[0x053F], ram[0x0628], ram[0x50], smbg::nes::line_scroll(cap, 100).x, smbg::nes::line_scroll(cap, 100).rendering, cap.lines[100].raw);
                    slots += used == 5;
                    if (cap.bg.valid && cap.wide.valid && prev.wide.valid)
                        for (int i = 0; i < 64; ++i) {
                            const int wx = cap.sprite_x(i, true);
                            if (cap.sprite_y(i, true) >= 239) continue;
                            outside += wx < -8 || wx >= 256;
                            if (prev.sprite_y(i, true) >= 239 || cap.oam[size_t(i * 4 + 1)] != prev.oam[size_t(i * 4 + 1)]) continue;
                            const int d8 = int8_t(uint8_t(cap.oam[size_t(i * 4 + 3)] - prev.oam[size_t(i * 4 + 3)]));
                            if (std::abs(d8) <= 8 && std::abs(cap.sprite_y(i, true) - prev.sprite_y(i, true)) <= 8 && std::abs(wx - prev.sprite_x(i, true)) >= 128 && !was_there(cap, prev, i)) {
                                ++flips;
                                if (!quiet) std::printf("    f %d: sprite %d tile %02X y %d: x %d -> %d\n", f, i, cap.oam[size_t(i * 4 + 1)], cap.sprite_y(i, true), prev.sprite_x(i, true), wx);
                            }
                        }
                    prev = cap;
                    if (!prefix.empty() && f == frames * 2 / 3) {
                        char name[64];
                        std::snprintf(name, sizeof name, "_%02d_%d_%d.png", level, area, page);
                        write_rgba_png(prefix + name, wide_picture(cap, 71, true), 398, 224);
                    }
                }
                if (!seen) continue;
                ++areas, horizontal += horiz;
                const bool narrow = horiz && pages > 0 && wide * 10 < drawn * 9;
                not_wide += narrow;
                flips_all += flips, popped_all += popped, gone_all += gone, outside_all += outside;
                std::printf("%d-%d area %d screen %d of %d: %s  %d frames  wide %d%%  kept %d%%  outside %d  wrong side %d  appeared %d  vanished %d  slots full %d%s\n", level / 3 + 1,
                            level % 3 + 1, area, page, pages + 1, horiz ? "horizontal" : "VERTICAL", seen, wide * 100 / seen, pillar * 100 / seen, outside, flips, popped, gone, slots,
                            narrow ? "  NOT WIDE" : "");
                std::fflush(stdout);
            }
        }
    std::printf("wide-survey2: level enemies came in %d times at the view's edge, %d at the old 4:3 edge, %d of them fading in (with 0-4 other slots busy: %d %d %d %d %d)\n", at_view, at_old,
                faded, at_old_by_slots[0], at_old_by_slots[1], at_old_by_slots[2], at_old_by_slots[3], at_old_by_slots[4]);
    std::printf("wide-survey2: %d entries (%d horizontal, %d of them not wide), %d sprite-frames in the extra space, %d on the wrong side, %d appeared and %d vanished there\n", areas,
                horizontal, not_wide, outside_all, flips_all, popped_all, gone_all);
    return flips_all || not_wide ? 1 : 0;
}

// smbg-tool wide-surveyj [--world F-L] [--frames N] [--png prefix] [--no-patch] [--quiet] [--movie m]
//     The Lost Levels: enters every level of worlds 1-9 and A-D (0-12), and the areas their pipes
//     and vines lead to, and runs right, never hurt: are sprites on the right side, does anything
//     appear or vanish inside the extra space, is anything inside terrain?
int cmd_wide_surveyj(int argc, char** argv) {
    const bool one = std::string(argv[1]) == "wide-survey1";  // SMB1
    int first = 0, last = one ? 7 : 12, frames = one ? 1500 : 900;
    std::string prefix, movie = "tests/movies/smb2j_bot_run.smbgmov";
    bool patch = true, quiet = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--world" && i + 1 < argc) {
            if (std::sscanf(argv[++i], "%d-%d", &first, &last) == 1) last = first;
        } else if (a == "--frames" && i + 1 < argc) frames = std::atoi(argv[++i]);
        else if (a == "--png" && i + 1 < argc) prefix = argv[++i];
        else if (a == "--movie" && i + 1 < argc) movie = argv[++i];
        else if (a == "--no-patch") patch = false;
        else if (a == "--quiet") quiet = true;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    std::string err;
    auto core = smbg::make_classic_core(roms, one ? smbg::GameId::SMB1 : smbg::GameId::LostLevels, fs::temp_directory_path() / "SuperMarioBeginnings" / "wide-surveyj", true, &err);
    if (!core) return 77;
    // The disk's program files, by name (the game loads them over its level data between worlds).
    std::map<std::string, std::pair<int, std::vector<uint8_t>>> files;
    if (!one) {
        const auto& d = roms.get(smbg::GameId::LostLevels)->data;
        for (size_t p = 58; p + 17 < d.size() && d[p] == 3;) {
            const std::string name(d.begin() + long(p) + 3, d.begin() + long(p) + 11);
            const size_t n = size_t(d[p + 13] | d[p + 14] << 8);
            files[name] = {d[p + 11] | d[p + 12] << 8, {d.begin() + long(p) + 17, d.begin() + long(p + 17 + n)}};
            p += 17 + n;
        }
    }
    if (!one && (!files.count("SM2DATA2") || !files.count("SM2DATA3") || !files.count("SM2DATA4"))) return 2;
    smbg::Movie mv;
    if (!one && !mv.load(movie, &err)) return 2;
    const uint16_t kLoad = one ? 0x9C22 : 0xC2C3, kWorlds = one ? 0x9CB4 : 0xC357, kAreas = one ? 0x9CBC : 0xC360;
    const int task = one ? 3 : 4;
    smbg::nes::FrameCapture cap;
    core->set_frame_capture(&cap);
    if (patch) core->set_widescreen(true);
    core->power();
    size_t size = 0;
    uint8_t* ram = const_cast<uint8_t*>(core->system_ram(&size));
    auto* nes = core->nes_machine();
    auto run = [&](uint16_t b) {
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
    };
    for (size_t f = 0; f < 1450 && f < mv.frames.size(); ++f) run(mv.frames[f].buttons);
    for (int f = 0; one && f < 60; ++f) run(f >= 40 && f < 46 ? 0x08 : 0);
    auto start = core->snapshot();
    struct Target {
        int world = 0, ptr = 0;
    } target;
    nes->set_pc_hooks(  // LoadAreaPointer's user: our area instead
        {kLoad},
        [](void* ctx, smbg::nes::Nes& n, uint16_t pc) {
            if (n.mapper()->cpu_read(pc, 0) == 0xAD && n.mapper()->cpu_read(uint16_t(pc + 1), 0) == 0x50) n.ram()[0x0750] = uint8_t(static_cast<const Target*>(ctx)->ptr);
        },
        &target);
    int areas = 0, flips_all = 0, popped_all = 0, gone_all = 0, outside_all = 0, inside_all = 0;
    for (int world = first; world <= last; ++world) {
        const bool hard = world >= 9;
        std::vector<int> todo;
        std::set<int> done;
        auto load = [&]() {
            core->restore(*start);
            auto put = [&](const char* name) {
                const auto& [at, bytes] = files[name];
                for (size_t i = 0; i < bytes.size(); ++i) nes->mapper()->cpu_write(uint16_t(at + int(i)), bytes[i]);
            };
            if (one) {}
            else if (hard) put("SM2DATA4");
            else if (world >= 4) put("SM2DATA2");
            if (world == 8) put("SM2DATA3");
            if (!one) ram[0x07F7] = 1, ram[0x07FB] = hard;
            ram[0x075F] = uint8_t(hard ? world - 9 : world);
        };
        load();
        const int w = hard ? world - 9 : world;
        auto byte = [&](int a) { return int(nes->mapper()->cpu_read(uint16_t(a), 0)); };
        const int from = byte(kWorlds + w), to = one && world == 7 ? from + 4 : hard ? from + 4 : world == 8 ? from + 4 : byte(kWorlds + w + 1);
        for (int k = from; k < to; ++k) todo.push_back(byte(kAreas + k) & 0x7F);
        for (size_t q = 0; q < todo.size(); ++q) {
            if (!done.insert(todo[q]).second) continue;
            load();
            target = Target{world, todo[q]};
            ram[0x0760] = 0, ram[0x075C] = 0, ram[0x0751] = 0, ram[0x0752] = 0, ram[0x075B] = 0;
            ram[0x0770] = 1, ram[0x0774] = 1, ram[0x0772] = 0, ram[0x0722] = 0, ram[0x073C] = 0;  // as the game changes areas
            for (int f = 0; f < 900 && !(f > 20 && ram[0x0772] == task && ram[0x0750] == todo[q]); ++f) run(0);
            if (std::getenv("SMBG_DBG")) std::printf("ptr %02X: now %02X mode %d task %d world %d\n", todo[q], ram[0x0750], ram[0x0770], ram[0x0772], ram[0x075F]);
            if (ram[0x0750] != todo[q] || ram[0x0770] != 1) continue;
            // The areas this one leads to.
            for (int a = ram[0xE9] | ram[0xEA] << 8, k = 0; k < 120 && byte(a) != 0xFF; ++k) {
                const bool go = (byte(a) & 15) == 14;
                if (go && (byte(a + 2) >> 5) == w) todo.push_back(byte(a + 1) & 0x7F);
                a += go ? 3 : 2;
            }
            int flips = 0, popped = 0, gone = 0, outside = 0, inside = 0, seen = 0, full = 0, far = 0, wind = 0, spawned = 0, shots = 0;
            uint8_t was[5] = {}, was_id[5] = {};
            int was_x[5] = {};
            for (int i = 0; i < 5; ++i) was[i] = ram[0x0F + i];
            smbg::nes::FrameCapture prev;
            for (int f = 0; f < frames; ++f) {
                ram[0x079E] = 8;  // InjuryTimer: never hurt
                ram[0x07F8] = 4;  // time
                // Run and jump; out of holes and over walls.
                if (ram[0xCE] > 0xC8 || ram[0xB5] > 1) ram[0xCE] = 0x40, ram[0xB5] = 1, ram[0x9F] = 0;
                if (f % 120 == 119 && ram[0xCE] > 0x50) ram[0xCE] = 0x30, ram[0xB5] = 1, ram[0x9F] = 0;
                run(uint16_t(0x80 | 0x02 | (f % 40 < 24 ? 0x01 : 0)));
                if (ram[0x0770] != 1 || ram[0x0772] != task || ram[0x0750] != todo[q]) break;
                ++seen;
                if (!one) wind += ram[0x07F9] != 0;
                const int left = ram[0x071A] * 256 + ram[0x071C];
                far = left;
                int used = 0;
                for (int i = 0; i < 5; ++i) {
                    const int x = ram[0x6E + i] * 256 + ram[0x87 + i], rel = x - left;
                    const uint8_t st = ram[0x0F + i] == (0x80 | i) ? 0 : ram[0x0F + i], id = ram[0x16 + i];
                    spawned += st && !was[i], shots += st && !was[i] && id == 0x33;
                    used += ram[0x0F + i] != 0;
                    auto extra = [](int r) { return (r < -8 && r > -79) || (r > 250 && r < 326); };
                    if (st && !was[i] && extra(rel) && f > 2 && id < 0x30) {
                        ++popped;
                        if (!quiet) std::printf("    f %d: id %02X appeared at screen x %d, y %d\n", f, id, rel, ram[0xCF + i]);
                    }
                    if (!st && was[i] && extra(was_x[i] - left) && was_id[i] < 0x30 && ram[0xB6 + i] == 1 && ram[0xCF + i] < 0xD0) {
                        ++gone;
                        if (!quiet) std::printf("    f %d: id %02X vanished at screen x %d, y %d\n", f, was_id[i], was_x[i] - left, ram[0xCF + i]);
                    }
                    // Walkers with their middle inside solid ground or blocks.
                    if (st && id <= 0x06 && id != 0x04 && ram[0xB6 + i] == 1) {
                        const int row = (ram[0xCF + i] + 12 - 32) / 16, cx = x + 8;
                        if (row >= 0 && row < 13 && rel > -90 && rel < 330) {
                            const uint8_t m = ram[0x500 + ((cx >> 8) & 1) * 0xD0 + row * 16 + ((cx >> 4) & 15)];
                            inside += m >= 0x51 && m < 0x56;
                        }
                    }
                    was[i] = st, was_id[i] = id, was_x[i] = x;
                }
                full += used == 5;
                if (cap.wide.valid && prev.wide.valid)
                    for (int i = 0; i < 64; ++i) {
                        const int wx = cap.sprite_x(i, true);
                        if (cap.sprite_y(i, true) >= 239 || cap.oam[size_t(i * 4 + 1)] == 0xFC) continue;  // ($FC is blank)
                        outside += wx < -8 || wx >= 256;
                        if (prev.sprite_y(i, true) >= 239 || cap.oam[size_t(i * 4 + 1)] != prev.oam[size_t(i * 4 + 1)]) continue;
                        const int d8 = int8_t(uint8_t(cap.oam[size_t(i * 4 + 3)] - prev.oam[size_t(i * 4 + 3)]));
                        if (std::abs(d8) <= 8 && std::abs(cap.sprite_y(i, true) - prev.sprite_y(i, true)) <= 8 && std::abs(wx - prev.sprite_x(i, true)) >= 128 && !was_there(cap, prev, i) && wx > -64 && wx < 311) {  // (at the very edge: another one coming in, in a slot that changed hands)
                            ++flips;
                            if (!quiet) std::printf("    f %d: sprite %d tile %02X y %d: x %d -> %d (OAM %d -> %d)\n", f, i, cap.oam[size_t(i * 4 + 1)], cap.sprite_y(i, true), prev.sprite_x(i, true), wx,
                                                    prev.oam[size_t(i * 4 + 3)], cap.oam[size_t(i * 4 + 3)]);
                        }
                    }
                prev = cap;
                if (!prefix.empty() && (f == 2 || f == 200 || f == frames * 2 / 3)) {
                    char name[64];
                    std::snprintf(name, sizeof name, "_%02d_%02X_%03d.png", world, todo[q], f);
                    write_rgba_png(prefix + name, wide_picture(cap, 71, true), 398, 224);
                }
            }
            if (!seen) continue;
            ++areas, flips_all += flips, popped_all += popped, gone_all += gone, outside_all += outside, inside_all += inside;
            std::printf("world %c area %02X (type %d)%s: %d frames, to x %d  outside %d  wrong side %d  appeared %d  vanished %d  in terrain %d  slots full %d  spawned %d  cannon shots %d%s\n", "123456789ABCD"[world], todo[q],
                        ram[0x074E], q < size_t(to - from) ? "" : " sub", seen, far, outside, flips, popped, gone, inside, full, spawned, shots, wind ? "  WIND" : "");
            std::fflush(stdout);
        }
    }
    std::printf("wide-survey%s: %d areas, %d sprite-frames in the extra space, %d on the wrong side, %d appeared and %d vanished there, %d walker-frames in terrain\n", patch ? "" : " (no patches)", areas,
                outside_all, flips_all, popped_all, gone_all, inside_all);
    return flips_all ? 1 : 0;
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
