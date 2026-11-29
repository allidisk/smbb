#include "nes/ppu.hpp"

#include <algorithm>

#include "nes/mapper.hpp"

namespace smbg::nes {

namespace {
constexpr int kSprLo = 4, kSprHi = 6;  // pattern fetch phases within a sprite slot
}

void Ppu::power() {
    ctrl_ = mask_ = status_ = oam_addr_ = 0;
    v_ = t_ = 0;
    fine_x_ = 0;
    w_ = false;
    read_buffer_ = io_latch_ = 0;
    oam_.fill(0);
    wide = {};
    wide_scratch = {};
    ability = {};
    pose = {};
    // Typical power-on palette contents (any values are valid on hardware).
    static constexpr uint8_t kBootPalette[32] = {
        0x09, 0x01, 0x00, 0x01, 0x00, 0x02, 0x02, 0x0D, 0x08, 0x10, 0x08, 0x24, 0x00, 0x00, 0x04, 0x2C,
        0x09, 0x01, 0x34, 0x03, 0x00, 0x04, 0x00, 0x14, 0x08, 0x3A, 0x00, 0x02, 0x00, 0x20, 0x2C, 0x08};
    std::copy(std::begin(kBootPalette), std::end(kBootPalette), palette_.begin());
    scanline_ = 0;
    dot_ = 0;
    odd_frame_ = false;
    frame_ready_ = false;
    cur_count_ = 0;
    std::fill(frame_.begin(), frame_.end(), uint16_t(0x0F));
}

void Ppu::reset() {
    ctrl_ = mask_ = 0;
    w_ = false;
    read_buffer_ = 0;
    odd_frame_ = false;
    ability = {};
    wide_scratch = {};  // (widescreen) the game starts over: no objects drawn yet
}

// ---------------------------------------------------------------------------
// Memory

uint8_t Ppu::bus_read(uint16_t addr) { return mapper_->ppu_read(addr & 0x3FFF); }

void Ppu::bus_write(uint16_t addr, uint8_t v) {
    addr &= 0x3FFF;
    if (addr >= 0x3F00) {
        palette_write(addr, v);
        mapper_->ppu_bus_notify(addr);
    } else {
        mapper_->ppu_write(addr, v);
    }
}

static inline int palette_index(uint16_t addr) {
    int i = addr & 0x1F;
    if ((i & 0x13) == 0x10) i &= ~0x10;  // $3F10/14/18/1C mirror $3F00/04/08/0C
    return i;
}

uint8_t Ppu::palette_read(uint16_t addr) const { return palette_[size_t(palette_index(addr))] & 0x3F; }
void Ppu::palette_write(uint16_t addr, uint8_t v) { palette_[size_t(palette_index(addr))] = v & 0x3F; }

// ---------------------------------------------------------------------------
// Registers

uint8_t Ppu::read_reg(uint16_t addr) {
    switch (addr & 7) {
        case 2: {
            const uint8_t r = uint8_t((status_ & 0xE0) | (io_latch_ & 0x1F));
            status_ &= ~0x80;
            w_ = false;
            // Reading right as vblank begins suppresses the flag (and its NMI) this frame.
            if (scanline_ == 241 && dot_ == 1) suppress_vbl_ = true;
            io_latch_ = r;
            return r;
        }
        case 4: {
            uint8_t r = oam_[oam_addr_];
            if ((oam_addr_ & 3) == 2) r &= 0xE3;  // unimplemented attribute bits read as 0
            io_latch_ = r;
            return r;
        }
        case 7: {
            uint8_t r;
            const uint16_t a = v_ & 0x3FFF;
            if (a >= 0x3F00) {
                r = uint8_t((palette_read(a) & ((mask_ & 1) ? 0x30 : 0x3F)) | (io_latch_ & 0xC0));
                read_buffer_ = bus_read(uint16_t(a - 0x1000));  // buffer gets the nametable underneath
            } else {
                r = read_buffer_;
                read_buffer_ = bus_read(a);
            }
            if (rendering() && (scanline_ < 240 || scanline_ == 261)) {
                increment_x();
                increment_y();
            } else {
                v_ = uint16_t((v_ + ((ctrl_ & 0x04) ? 32 : 1)) & 0x7FFF);
                mapper_->ppu_bus_notify(v_ & 0x3FFF);
            }
            io_latch_ = r;
            return r;
        }
        default:
            return io_latch_;
    }
}

void Ppu::write_reg(uint16_t addr, uint8_t v) {
    io_latch_ = v;
    // Frame capture: a write that changes the picture while a line is being drawn makes that
    // line raw (status-bar splits, mid-frame VRAM writes). Writes that only matter from the
    // next line on (nametable select, sprite settings, NMI enable: SMB1 rewrites $2000 at the
    // end of its frame logic, on whatever line that is) are captured with that line.
    if (capture && scanline_ < 240 && dot_ >= 1 && dot_ <= 256) {
        bool changes = false;
        switch (addr & 7) {
            case 0: changes = ((v ^ ctrl_) & 0x10) != 0; break;          // background pattern table
            case 1: changes = v != mask_; break;                          // rendering, clipping, color
            case 5: changes = !w_ && (v & 7) != fine_x_; break;           // fine X applies at once
            case 6: changes = w_; break;                                  // second write: v = t now
            case 7: changes = true; break;                                // VRAM write mid-frame
            default: break;
        }
        if (changes) capturing_.lines[size_t(scanline_)].raw = true;
    }
    // During the next line's tile prefetch (dots 321-340, after its setup was captured at
    // dot 320): a change to what those first tiles are fetched from makes the next line raw
    // (SMB3's status-bar IRQ writes here).
    if (capture && (scanline_ < 239 || scanline_ == 261) && dot_ >= 321) {
        const bool changes = ((addr & 7) == 0 && ((v ^ ctrl_) & 0x10)) || ((addr & 7) == 6 && w_) || (addr & 7) == 7;
        if (changes) capturing_.lines[size_t(scanline_ == 261 ? 0 : scanline_ + 1)].raw = true;
    }
    switch (addr & 7) {
        case 0:
            ctrl_ = v;
            t_ = uint16_t((t_ & ~0x0C00) | ((v & 3) << 10));
            break;
        case 1: mask_ = v; break;
        case 3: oam_addr_ = v; break;
        case 4:
            if (rendering() && (scanline_ < 240 || scanline_ == 261)) {
                oam_addr_ = uint8_t(oam_addr_ + 4);  // writes during rendering only bump the address
            } else {
                oam_[oam_addr_++] = v;
            }
            break;
        case 5:
            if (!w_) {
                t_ = uint16_t((t_ & ~0x001F) | (v >> 3));
                fine_x_ = v & 7;
            } else {
                t_ = uint16_t((t_ & ~0x73E0) | ((v & 0x07) << 12) | ((v & 0xF8) << 2));
            }
            w_ = !w_;
            break;
        case 6:
            if (!w_) {
                t_ = uint16_t((t_ & 0x00FF) | ((v & 0x3F) << 8));
            } else {
                t_ = uint16_t((t_ & 0xFF00) | v);
                v_ = t_;
                mapper_->ppu_bus_notify(v_ & 0x3FFF);
            }
            w_ = !w_;
            break;
        case 7:
            bus_write(v_, v);
            if (rendering() && (scanline_ < 240 || scanline_ == 261)) {
                increment_x();
                increment_y();
            } else {
                v_ = uint16_t((v_ + ((ctrl_ & 0x04) ? 32 : 1)) & 0x7FFF);
                mapper_->ppu_bus_notify(v_ & 0x3FFF);
            }
            break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Scrolling

void Ppu::increment_x() {
    if ((v_ & 0x001F) == 31) {
        v_ &= ~0x001F;
        v_ ^= 0x0400;
    } else {
        v_++;
    }
}

void Ppu::increment_y() {
    if ((v_ & 0x7000) != 0x7000) {
        v_ += 0x1000;
    } else {
        v_ &= ~0x7000;
        int y = (v_ & 0x03E0) >> 5;
        if (y == 29) {
            y = 0;
            v_ ^= 0x0800;
        } else if (y == 31) {
            y = 0;
        } else {
            y++;
        }
        v_ = uint16_t((v_ & ~0x03E0) | (y << 5));
    }
}

// ---------------------------------------------------------------------------
// Background

void Ppu::load_bg_shifters() {
    sh_lo_ = uint16_t((sh_lo_ & 0xFF00) | bg_lo_);
    sh_hi_ = uint16_t((sh_hi_ & 0xFF00) | bg_hi_);
    sh_at_lo_ = uint16_t((sh_at_lo_ & 0xFF00) | ((at_ & 1) ? 0xFF : 0x00));
    sh_at_hi_ = uint16_t((sh_at_hi_ & 0xFF00) | ((at_ & 2) ? 0xFF : 0x00));
}

void Ppu::fetch_bg(int dot) {
    // 8-dot cycle: nametable, attribute, pattern low, pattern high (2 dots each).
    // The read happens on the first dot of each pair, when the address is driven;
    // that is when a mapper watching A12 (MMC3) sees it.
    switch (dot & 7) {
        case 1:
            load_bg_shifters();
            nt_ = bus_read(uint16_t(0x2000 | (v_ & 0x0FFF)));
            break;
        case 3:
            at_ = bus_read(uint16_t(0x23C0 | (v_ & 0x0C00) | ((v_ >> 4) & 0x38) | ((v_ >> 2) & 0x07)));
            if (v_ & 0x40) at_ >>= 4;  // coarse Y bit 1
            if (v_ & 0x02) at_ >>= 2;  // coarse X bit 1
            at_ &= 3;
            break;
        case 5:
            fetch_addr_ = uint16_t(((ctrl_ & 0x10) ? 0x1000 : 0) | (nt_ << 4) | ((v_ >> 12) & 7));
            bg_lo_ = bus_read(fetch_addr_);
            break;
        case 7: bg_hi_ = bus_read(uint16_t(fetch_addr_ + 8)); break;
        case 0: increment_x(); break;
        default: break;
    }
}

// ---------------------------------------------------------------------------
// Sprites

void Ppu::evaluate_sprites() {
    cur_count_ = 0;
    sec_count_ = 0;
    sec_has_zero_ = false;
    if (scanline_ == 261) return;  // pre-render line: no sprites on scanline 0
    const int h = (ctrl_ & 0x20) ? 16 : 8;
    const int limit = no_sprite_limit ? 64 : 8;
    for (int i = 0; i < 64; ++i) {
        const int dy = scanline_ - oam_[size_t(i * 4)];
        if (dy < 0 || dy >= h) continue;
        if (sec_count_ < limit) {
            for (int k = 0; k < 4; ++k) sec_oam_[size_t(sec_count_ * 4 + k)] = oam_[size_t(i * 4 + k)];
            if (i == 0) sec_has_zero_ = true;
            ++sec_count_;
        }
        if (sec_count_ >= 8 && !no_sprite_limit && i < 63) {
            // Look for a 9th sprite to set the overflow flag.
            for (int j = i + 1; j < 64; ++j) {
                const int dy2 = scanline_ - oam_[size_t(j * 4)];
                if (dy2 >= 0 && dy2 < h) {
                    status_ |= 0x20;
                    break;
                }
            }
            break;
        }
    }
}

void Ppu::fetch_sprite_slot(int slot, int phase) {
    // Each 8-dot slot: garbage nametable, garbage attribute, pattern low, pattern high.
    // The address goes out on the first dot of each 2-dot access.
    if (phase != kSprLo && phase != kSprHi) {
        if (phase == 0 || phase == 2) bus_read(uint16_t(0x2000 | (v_ & 0x0FFF)));
        return;
    }
    const int h = (ctrl_ & 0x20) ? 16 : 8;
    const bool real = slot < sec_count_;
    const uint8_t y = real ? sec_oam_[size_t(slot * 4 + 0)] : 0xFF;
    const uint8_t tile = real ? sec_oam_[size_t(slot * 4 + 1)] : 0xFF;
    const uint8_t attr = real ? sec_oam_[size_t(slot * 4 + 2)] : 0xFF;
    const uint8_t sx = real ? sec_oam_[size_t(slot * 4 + 3)] : 0xFF;
    int row = real ? (scanline_ - y) : 0;
    if (real && (attr & 0x80)) row = h - 1 - row;

    uint16_t addr;
    if (h == 16) {
        addr = uint16_t(((tile & 1) ? 0x1000 : 0) | ((tile & 0xFE) << 4) | ((row & 8) << 1) | (row & 7));
    } else {
        addr = uint16_t(((ctrl_ & 0x08) ? 0x1000 : 0) | (tile << 4) | (row & 7));
    }
    if (phase == kSprHi) addr = uint16_t(addr + 8);
    uint8_t bits = bus_read(addr);
    if (!real) return;

    if (attr & 0x40) {  // horizontal flip
        bits = uint8_t(((bits * 0x0802LU & 0x22110LU) | (bits * 0x8020LU & 0x88440LU)) * 0x10101LU >> 16);
    }
    Sprite& s = cur_[size_t(slot)];
    if (phase == kSprLo) {
        s.lo = bits;
    } else {
        s.hi = bits;
        s.attr = attr;
        s.x = sx;
        cur_count_ = std::max(cur_count_, slot + 1);
        if (slot == 0) cur_zero_ = sec_has_zero_;
    }
}

// ---------------------------------------------------------------------------
// Output

void Ppu::render_pixel() {
    const int x = dot_ - 2;
    const int y = scanline_;

    uint8_t bg = 0, bg_pal = 0;
    if ((mask_ & 0x08) && (x >= 8 || (mask_ & 0x02))) {
        const int bit = 15 - fine_x_;
        bg = uint8_t(((sh_lo_ >> bit) & 1) | (((sh_hi_ >> bit) & 1) << 1));
        bg_pal = uint8_t(((sh_at_lo_ >> bit) & 1) | (((sh_at_hi_ >> bit) & 1) << 1));
    }

    uint8_t spr = 0, spr_pal = 0;
    bool spr_behind = false;
    if ((mask_ & 0x10) && (x >= 8 || (mask_ & 0x04))) {
        for (int i = 0; i < cur_count_; ++i) {
            const Sprite& s = cur_[size_t(i)];
            const int off = x - s.x;
            if (off < 0 || off > 7) continue;
            const int b = 7 - off;
            const uint8_t c = uint8_t(((s.lo >> b) & 1) | (((s.hi >> b) & 1) << 1));
            if (!c) continue;
            if (i == 0 && cur_zero_ && bg && x != 255) status_ |= 0x40;  // sprite 0 hit
            spr = c;
            spr_pal = uint8_t((s.attr & 3) + 4);
            spr_behind = s.attr & 0x20;
            break;
        }
    }

    uint8_t idx;
    if (!bg && !spr) idx = 0;
    else if (!bg) idx = uint8_t(spr_pal * 4 + spr);
    else if (!spr) idx = uint8_t(bg_pal * 4 + bg);
    else idx = spr_behind ? uint8_t(bg_pal * 4 + bg) : uint8_t(spr_pal * 4 + spr);

    const uint8_t color = uint8_t(palette_[size_t(palette_index(uint16_t(idx)))] & ((mask_ & 1) ? 0x30 : 0x3F));
    frame_[size_t(y * kWidth + x)] = uint16_t(color | ((mask_ & 0xE0) << 1));
}

// Frame capture: at dot 320 of the line before `next_line` (pre-render line for line 0),
// v holds where that line's first tile will be fetched from.
void Ppu::capture_line_setup(int next_line) {
    FrameCapture& c = capturing_;
    if (next_line == 0) {
        // A new frame: OAM, palette and nametables as they'll be drawn, and fresh CHR.
        c.chr.clear();
        capture_key_ = ~0ull;
        c.oam = oam_;
        c.wide = wide;
        c.pose = pose;
        c.palette = palette_;
        for (unsigned a = 0; a < 0x1000; ++a) c.nt[a] = mapper_->ppu_peek_nt(uint16_t(0x2000 + a));
        for (auto& l : c.lines) l = FrameCapture::Line{};
    }
    const uint64_t key = mapper_->chr_key();
    if (key != capture_key_ || c.chr.empty()) {
        capture_key_ = key;
        c.chr.emplace_back();
        auto& t = c.chr.back();
        for (unsigned a = 0; a < 0x2000; ++a) t[a] = mapper_->chr_peek(uint16_t(a));
    }
    FrameCapture::Line& l = c.lines[size_t(next_line)];
    l.v = v_;
    l.ctrl = ctrl_;
    l.mask = mask_;
    l.chr = uint8_t(c.chr.size() - 1);
}

void Ppu::step() {
    ++total_dots_;
    const bool rendering_delayed = rendering_prev_;  // $2001 changes reach this logic a dot late
    rendering_prev_ = rendering();
    const bool visible = scanline_ < 240;
    const bool pre = scanline_ == 261;

    if (visible || pre) {
        if (rendering()) {
            const bool pixel_range = (dot_ >= 2 && dot_ <= 257) || (dot_ >= 322 && dot_ <= 337);
            const bool fetch_range = (dot_ >= 1 && dot_ <= 256) || (dot_ >= 321 && dot_ <= 336);
            if (pixel_range) {
                if (visible && dot_ <= 257) render_pixel();
                sh_lo_ <<= 1;
                sh_hi_ <<= 1;
                sh_at_lo_ <<= 1;
                sh_at_hi_ <<= 1;
            }
            if (fetch_range) fetch_bg(dot_);
            if (dot_ == 256) increment_y();
            if (dot_ == 257) {
                load_bg_shifters();
                copy_x();
                evaluate_sprites();
            }
            if (dot_ >= 257 && dot_ <= 320) {
                oam_addr_ = 0;
                fetch_sprite_slot((dot_ - 257) / 8, (dot_ - 257) % 8);
                if (dot_ == 320 && sec_count_ > 8) {
                    // Sprite limit removed (enhanced modes): fetch extra sprites without bus side effects.
                    for (int slot = 8; slot < sec_count_; ++slot) {
                        const int h = (ctrl_ & 0x20) ? 16 : 8;
                        const uint8_t sy = sec_oam_[size_t(slot * 4)], tile = sec_oam_[size_t(slot * 4 + 1)];
                        const uint8_t attr = sec_oam_[size_t(slot * 4 + 2)];
                        int row = scanline_ - sy;
                        if (attr & 0x80) row = h - 1 - row;
                        uint16_t a = h == 16 ? uint16_t(((tile & 1) ? 0x1000 : 0) | ((tile & 0xFE) << 4) | ((row & 8) << 1) | (row & 7))
                                             : uint16_t(((ctrl_ & 0x08) ? 0x1000 : 0) | (tile << 4) | (row & 7));
                        uint8_t lo = mapper_->chr_peek(a), hi = mapper_->chr_peek(uint16_t(a + 8));
                        if (attr & 0x40) {
                            auto rev = [](uint8_t b) { return uint8_t(((b * 0x0802LU & 0x22110LU) | (b * 0x8020LU & 0x88440LU)) * 0x10101LU >> 16); };
                            lo = rev(lo);
                            hi = rev(hi);
                        }
                        cur_[size_t(slot)] = Sprite{lo, hi, attr, sec_oam_[size_t(slot * 4 + 3)]};
                    }
                    cur_count_ = sec_count_;
                }
            }
            if (dot_ == 337 || dot_ == 339) bus_read(uint16_t(0x2000 | (v_ & 0x0FFF)));
            if (pre && dot_ >= 280 && dot_ <= 304) copy_y();
            if (capture && visible && dot_ == 1) {
                // Rendering came on after the previous line's tile prefetch: the first tiles come
                // from stale shift registers, which the capture can't describe.
                if (!capture_prefetched_) capturing_.lines[size_t(scanline_)].raw = true;
                // CHR banks switched during the prefetch (after the dot-320 snapshot).
                if (mapper_->chr_key() != capture_key_) capturing_.lines[size_t(scanline_)].raw = true;
                capturing_.lines[size_t(scanline_)].fine_x = fine_x_;
                capturing_.lines[size_t(scanline_)].mask = mask_;
                capturing_.lines[size_t(scanline_)].palette = palette_;
            }
        } else if (visible && dot_ >= 1 && dot_ <= 256) {
            if (capture && dot_ == 1) {  // rendering off on this line
                auto& cl = capturing_.lines[size_t(scanline_)];
                cl.mask = mask_;
                cl.raw = true;
                cl.palette = palette_;
                const uint16_t pa = v_ & 0x3FFF;
                cl.off_color = pa >= 0x3F00 ? palette_read(pa) : palette_read(0x3F00);
            }
            // Rendering off: the backdrop (or the palette entry v points at) is shown.
            const uint16_t a = v_ & 0x3FFF;
            const uint8_t c = a >= 0x3F00 ? palette_read(a) : palette_read(0x3F00);
            frame_[size_t(scanline_ * kWidth + dot_ - 1)] =
                uint16_t((c & ((mask_ & 1) ? 0x30 : 0x3F)) | ((mask_ & 0xE0) << 1));
        }
    }

    // (Whether or not rendering is on, so every frame and line is captured.)
    if (capture && (visible || pre) && dot_ == 320 && (pre || scanline_ < 239)) capture_line_setup(pre ? 0 : scanline_ + 1);
    // Both prefetched tiles need rendering on for the whole prefetch (dots 321-336): rendering
    // switched on mid-prefetch leaves the second tile half-fetched.
    if (capture && (visible || pre) && dot_ == 321) capture_prefetched_ = rendering();
    if (capture && (visible || pre) && dot_ == 336) capture_prefetched_ = capture_prefetched_ && rendering();
    // CHR banks switched while the line was being drawn (after its setup at dot 320 of the
    // line before): its pixels mix two bank layouts, so keep the PPU's own.
    if (capture && visible && dot_ == 256 && mapper_->chr_key() != capture_key_) capturing_.lines[size_t(scanline_)].raw = true;

    if (scanline_ == 241 && dot_ == 1) {
        if (!suppress_vbl_) status_ |= 0x80;
        suppress_vbl_ = false;
        frame_ready_ = true;
        ++frame_count_;
        if (capture) {
            capturing_.frame = frame_count_;
            capturing_.raw_pixels.clear();
            for (int y = 0; y < 240; ++y) {
                auto& cl = capturing_.lines[size_t(y)];
                if (!cl.raw) continue;
                cl.raw_index = uint16_t(capturing_.raw_pixels.size());
                capturing_.raw_pixels.emplace_back();
                std::copy(frame_.begin() + y * kWidth, frame_.begin() + (y + 1) * kWidth, capturing_.raw_pixels.back().begin());
            }
            *capture = capturing_;
        }
    }
    if (pre && dot_ == 1) status_ &= ~0xE0;

    ++dot_;
    if (pre && dot_ == 340 && odd_frame_ && rendering_delayed) dot_ = 341;  // odd frames are one dot shorter
    if (dot_ > 340) {
        dot_ = 0;
        if (++scanline_ > 261) {
            scanline_ = 0;
            odd_frame_ = !odd_frame_;
        }
    }
}

}  // namespace smbg::nes
