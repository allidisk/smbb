// Frame capture from bsnes's accurate PPU (M6, see snes/capture.hpp). Two hooks patched into
// bsnes (cmake/bsnes.cmake): PPU::smbgLine at the start of every scanline (after the PPU's
// own per-line setup), and PPU::smbgWrite before every PPU register write.
#include <sfc/sfc.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "runtime/snes/runner.hpp"
#include "snes/capture.hpp"

namespace SuperFamicom {

struct SmbgPpuCapture {
    static inline smbg::snes::FrameCapture* out = nullptr;
    static inline smbg::snes::FrameCapture work;
    // Video RAM and OAM are copied when the frame is done. Writes to them while lines are drawn
    // (only possible in forced blank) mean the lines drawn before were drawn from older data.
    static inline int last_vram_line = -1, last_oam_line = -1;
    static inline bool cgram_dirty = true;  // palette written since it was last copied
    static inline bool pending[smbg::snes::kLines] = {};  // lines marked raw (applied when the frame is published)

    // Writes while a visible line is drawn (H 0-1095; HDMA runs after that) change it.
    static bool drawing(uint v, uint h) { return v >= 1 && v <= 224 && h < 1096; }

    static void mark_raw(uint v) {
        if (v >= 1 && v < uint(smbg::snes::kLines)) pending[v] = true;
    }

    static inline int frame_no = 0;

    // A register written while a line is drawn only matters if it changes something: the
    // line's registers are compared before the write and at the next hook (after it).
    static inline bool check_pending = false;
    static inline uint check_line = 0;
    static inline smbg::snes::LineRegs check_before;
    static void resolve_check() {
        if (!check_pending) return;
        check_pending = false;
        smbg::snes::LineRegs now;
        fill(now);
        if (std::memcmp(&now, &check_before, sizeof now) != 0) mark_raw(check_line);
    }

    static void write(uint addr, uint8 data) {
        const uint v = ppu.vcounter(), h = ppu.hcounter();
        if (static const char* e = std::getenv("SMBG_SNES_WRITELOG"); e && frame_no == std::atoi(e))  // debugging
            std::printf("    write $%04X = %02X at line %u h %u\n", addr & 0xffff, data, v, h);
        resolve_check();  // the previous write has landed now
        const uint a = addr & 0xffff;
        if (a == 0x2122) cgram_dirty = true;
        if (v > 224) return;  // vertical blank: before the next frame's lines start
        // Video RAM (only writable in forced blank while lines are drawn) and OAM: later lines
        // no longer match the frame's copies.
        if (a == 0x2118 || a == 0x2119) {
            if (ppu.io.displayDisable) last_vram_line = int(v);
            return;
        }
        if (a == 0x2104) {
            last_oam_line = int(v);
            return;
        }
        // Palette writes between lines are caught by the per-line palette compare.
        if (a == 0x2122) {
            if (drawing(v, h) && !ppu.io.displayDisable && h >= 88) mark_raw(v);
            return;
        }
        // Sprite settings: line v + 1's sprites are picked and fetched during line v.
        if (a == 0x2100 || a == 0x2101 || a == 0x2102 || a == 0x2103) mark_raw(v + 1);
        if (!drawing(v, h)) return;
        const bool render = a == 0x2100 || (a >= 0x2105 && a <= 0x2114) || (a >= 0x2123 && a <= 0x2133) ||
                            (a >= 0x211a && a <= 0x2120 && ppu.io.bgMode == 7);
        if (render) {
            fill(check_before);
            check_pending = true;
            check_line = v;
        }
    }

    static void fill(smbg::snes::LineRegs& L) {
        std::memset(&L, 0, sizeof L);  // padding too: two fills compare with memcmp
        L.force_blank = ppu.io.displayDisable;
        L.brightness = ppu.io.displayBrightness;
        L.bg_mode = ppu.io.bgMode;
        L.bg3_priority = ppu.io.bgPriority;
        L.pseudo_hires = ppu.io.pseudoHires;
        L.interlace = ppu.io.interlace;
        L.overscan = ppu.io.overscan;
        L.mosaic_size = ppu.mosaic.size;
        L.mosaic_voffset = uint8_t(ppu.mosaic.size - ppu.mosaic.vcounter);  // Mosaic::voffset()
        PPU::Background* bgs[4] = {&ppu.bg1, &ppu.bg2, &ppu.bg3, &ppu.bg4};
        for (int i = 0; i < 4; ++i) {
            const auto& b = *bgs[i];
            auto& o = L.bg[i];
            o.tiledata = b.io.tiledataAddress;
            o.screen = b.io.screenAddress;
            o.screen_size = b.io.screenSize;
            o.tile_size = b.io.tileSize;
            o.mode = uint8_t(b.io.mode);
            o.priority[0] = b.io.priority[0];
            o.priority[1] = b.io.priority[1];
            o.main = b.io.aboveEnable;
            o.sub = b.io.belowEnable;
            o.mosaic = b.mosaic.enable;
            o.hofs = b.io.hoffset;
            o.vofs = b.io.voffset;
        }
        const auto& ob = ppu.obj.io;
        L.obj_main = ob.aboveEnable;
        L.obj_sub = ob.belowEnable;
        L.obj_interlace = ob.interlace;
        L.obj_base_size = ob.baseSize;
        L.obj_nameselect = ob.nameselect;
        L.obj_tiledata = ob.tiledataAddress;
        L.obj_first = ppu.obj.latch.firstSprite;
        for (int i = 0; i < 4; ++i) L.obj_priority[i] = ob.priority[i];

        const auto& w = ppu.window.io;
        const decltype(w.bg1)* layers[5] = {&w.bg1, &w.bg2, &w.bg3, &w.bg4, &w.obj};
        for (int i = 0; i < 5; ++i) {
            auto& o = L.win[i];
            o.one_enable = layers[i]->oneEnable;
            o.one_invert = layers[i]->oneInvert;
            o.two_enable = layers[i]->twoEnable;
            o.two_invert = layers[i]->twoInvert;
            o.mask = layers[i]->mask;
            o.main = layers[i]->aboveEnable;
            o.sub = layers[i]->belowEnable;
        }
        L.col.one_enable = w.col.oneEnable;
        L.col.one_invert = w.col.oneInvert;
        L.col.two_enable = w.col.twoEnable;
        L.col.two_invert = w.col.twoInvert;
        L.col.mask = w.col.mask;
        L.col.main_mask = w.col.aboveMask;
        L.col.sub_mask = w.col.belowMask;
        L.w1_left = w.oneLeft;
        L.w1_right = w.oneRight;
        L.w2_left = w.twoLeft;
        L.w2_right = w.twoRight;

        const auto& s = ppu.screen.io;
        L.add_subscreen = s.blendMode;
        L.direct_color = s.directColor;
        L.subtract = s.colorMode;
        L.halve = s.colorHalve;
        L.math[0] = s.bg1.colorEnable;
        L.math[1] = s.bg2.colorEnable;
        L.math[2] = s.bg3.colorEnable;
        L.math[3] = s.bg4.colorEnable;
        L.math[4] = s.obj.colorEnable;
        L.math[5] = s.back.colorEnable;
        L.fixed_color = uint16_t(s.colorBlue << 10 | s.colorGreen << 5 | s.colorRed);

        L.m7a = int16_t(ppu.io.m7a);
        L.m7b = int16_t(ppu.io.m7b);
        L.m7c = int16_t(ppu.io.m7c);
        L.m7d = int16_t(ppu.io.m7d);
        L.m7x = int16_t(ppu.io.m7x);
        L.m7y = int16_t(ppu.io.m7y);
        L.m7hofs = int16_t(ppu.io.hoffsetMode7);
        L.m7vofs = int16_t(ppu.io.voffsetMode7);
        L.m7_repeat = ppu.io.repeatMode7;
        L.m7_hflip = ppu.io.hflipMode7;
        L.m7_vflip = ppu.io.vflipMode7;
    }

    static void line() {
        if (!out) return;
        resolve_check();
        const uint v = ppu.vcounter();
        if (v == 0) {
            // A new frame (video RAM and sprites are copied when it's done, see frame()).
            work.cgram.clear();
            work.raw_pixels.clear();
            last_vram_line = last_oam_line = -1;
            cgram_dirty = true;
            std::fill(std::begin(pending), std::end(pending), false);
        }
        if (v < uint(smbg::snes::kLines)) {
            auto& L = work.lines[v];
            fill(L);
            // The palette as this line starts (it can change between lines; it only changes
            // through $2122, so it's only copied after a write there).
            if (cgram_dirty || work.cgram.empty()) {
                cgram_dirty = false;
                std::array<uint16_t, 256> pal;
                for (int i = 0; i < 256; ++i) pal[size_t(i)] = ppu.screen.cgram[i];
                if (work.cgram.empty() || work.cgram.back() != pal) work.cgram.push_back(pal);
            }
            L.cgram = uint16_t(work.cgram.size() - 1);
            // Modes and effects the compositor doesn't rebuild.
            if (L.pseudo_hires || L.interlace || L.overscan || L.bg_mode == 2 || L.bg_mode == 4 || L.bg_mode == 5 ||
                L.bg_mode == 6)
                pending[v] = true;
        }
    }

    static void copy_memory() {
        work.vram.assign(ppu.vram.data, ppu.vram.data + 0x8000);
        for (int i = 0; i < 128; ++i) {
            const auto& o = ppu.obj.oam.object[i];
            auto& s = work.oam[size_t(i)];
            s.x = o.x;
            s.y = o.y;
            s.character = o.character;
            s.nameselect = o.nameselect;
            s.vflip = o.vflip;
            s.hflip = o.hflip;
            s.large = o.size;
            s.priority = o.priority;
            s.palette = o.palette;
        }
    }

    // The frame is drawn (called as the CPU reaches vertical blank, when bsnes hands the frame
    // to libretro): keep the PPU's own pixels for the raw lines, and publish.
    static void frame() {
        if (!out) return;
        resolve_check();
        {
            copy_memory();
            const bool drawn = !PPU::smbgNoDraw;
            for (int y = 1; y <= 224; ++y) {
                auto& L = work.lines[size_t(y)];
                // Drawn from older video RAM (backgrounds on this line, sprites on the line
                // before), or older sprites, than the copies.
                L.raw = pending[y] || y <= last_vram_line || y <= last_oam_line;
                // With the PPU's drawing off there are no pixels to keep: the line is rebuilt
                // from what is known (only transitions and effects SMW doesn't use get here).
                if (!drawn) L.raw = false;
                if (!L.raw) continue;
                L.raw_index = uint16_t(work.raw_pixels.size() / 256);
                const uint16* row = ppu.output + (y + 7) * 1024;
                for (int x = 0; x < 256; ++x) work.raw_pixels.push_back(row[x * 2 + 1]);
            }
            *out = work;
            ++frame_no;
        }
    }
};

}  // namespace SuperFamicom

namespace smbg::rt816 {

void set_ppu_capture(snes::FrameCapture* c) {
    using SuperFamicom::PPU;
    using SuperFamicom::SmbgPpuCapture;
    SmbgPpuCapture::out = c;
    PPU::smbgLine = c ? &SmbgPpuCapture::line : nullptr;
    PPU::smbgWrite = c ? &SmbgPpuCapture::write : nullptr;
    PPU::smbgFrame = c ? &SmbgPpuCapture::frame : nullptr;
}

void set_ppu_drawing(bool on) { SuperFamicom::PPU::smbgNoDraw = !on; }
void set_run_ahead_frame(bool on) { SuperFamicom::system.runAhead = on; }

}  // namespace smbg::rt816
