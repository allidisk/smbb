#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace smbg::nes {

class Mapper;

// What the PPU used to draw one frame, for re-rendering it outside the PPU (the enhanced
// renderer: interpolation at high refresh rates, and later widescreen). Per scanline: the
// scroll it started from and the registers and CHR banks in effect; per frame: OAM, palette
// and nametables. Mid-line changes (rare) aren't captured.
struct FrameCapture {
    struct Line {
        uint16_t v = 0;      // loopy v when the line's first tile was fetched
        uint8_t fine_x = 0;  // at the line's first pixel
        uint8_t ctrl = 0, mask = 0;
        uint8_t chr = 0;     // index into chr
        uint8_t off_color = 0;  // rendering off: the color shown (backdrop, or palette entry at v)
        // Raw: the line can't be rebuilt from this description (rendering off, or a PPU
        // register written while it was being drawn, e.g. a status-bar split). Its pixels
        // are then copied from the PPU (`raw_pixels`), and it's never interpolated.
        bool raw = false;
        uint16_t raw_index = 0;  // into raw_pixels
        std::array<uint8_t, 32> palette{};  // at the line's first pixel (games change it mid-frame)
    };
    std::array<Line, 240> lines{};
    std::array<uint8_t, 256> oam{};
    std::array<uint8_t, 32> palette{};
    std::array<uint8_t, 0x1000> nt{};  // the 4 logical nametables, mirroring resolved
    std::vector<std::array<uint8_t, 0x2000>> chr;  // pattern tables as seen by each line
    std::vector<std::array<uint16_t, 256>> raw_pixels;  // the PPU's own pixels of raw lines
    uint64_t frame = 0;
};

// Ricoh 2C02 PPU, stepped one dot at a time. Background and sprite fetches happen
// on the real dots through the mapper, so mapper IRQ counters (MMC3) see the same
// address-line activity as hardware.
class Ppu {
public:
    static constexpr int kWidth = 256, kHeight = 240;

    void attach(Mapper* m) { mapper_ = m; }
    void power();
    void reset();
    void step();  // one dot

    uint8_t read_reg(uint16_t addr);
    void write_reg(uint16_t addr, uint8_t v);

    bool nmi_line() const { return (ctrl_ & 0x80) && (status_ & 0x80); }

    // Output: 6-bit palette index | emphasis bits << 6, one per pixel.
    const uint16_t* frame() const { return frame_.data(); }
    // States without the picture (rewind, the sound voices): most of a state's size, and the
    // next frame draws it again. Loading one keeps the picture that is there.
    void drop_frame() { std::vector<uint16_t>().swap(frame_); }
    void load_from(const Ppu& s) {
        if (!s.frame_.empty()) {
            *this = s;
            return;
        }
        std::vector<uint16_t> keep = std::move(frame_);
        *this = s;
        frame_ = std::move(keep);
        if (frame_.size() != size_t(kWidth) * kHeight) frame_.assign(size_t(kWidth) * kHeight, 0x0F);
    }
    bool take_frame_ready() {
        const bool r = frame_ready_;
        frame_ready_ = false;
        return r;
    }

    int scanline() const { return scanline_; }
    int dot() const { return dot_; }
    uint64_t frame_count() const { return frame_count_; }
    uint64_t total_dots() const { return total_dots_; }
    const uint64_t* total_dots_ptr() const { return &total_dots_; }
    bool rendering() const { return mask_ & 0x18; }

    // Frame capture (enhanced renderer): when set, the PPU fills `capturing` during each
    // frame and copies it to `*capture` when the frame is done. Costs nothing when null.
    FrameCapture* capture = nullptr;

    // Options (enhanced modes only; Classic leaves these off)
    bool no_sprite_limit = false;

private:
    uint8_t bus_read(uint16_t addr);
    void bus_write(uint16_t addr, uint8_t v);
    uint8_t palette_read(uint16_t addr) const;
    void palette_write(uint16_t addr, uint8_t v);

    void increment_x();
    void increment_y();
    void copy_x() { v_ = uint16_t((v_ & ~0x041F) | (t_ & 0x041F)); }
    void copy_y() { v_ = uint16_t((v_ & ~0x7BE0) | (t_ & 0x7BE0)); }
    void load_bg_shifters();
    void fetch_bg(int dot);
    void evaluate_sprites();
    void fetch_sprite_slot(int slot, int phase);
    void render_pixel();

    Mapper* mapper_ = nullptr;

    // Registers
    uint8_t ctrl_ = 0, mask_ = 0, status_ = 0, oam_addr_ = 0;
    uint16_t v_ = 0, t_ = 0;
    uint8_t fine_x_ = 0;
    bool w_ = false;
    uint8_t read_buffer_ = 0;
    uint8_t io_latch_ = 0;

    // Memory
    std::array<uint8_t, 256> oam_{};
    std::array<uint8_t, 32> palette_{};

    // Background pipeline
    uint16_t fetch_addr_ = 0;
    uint8_t nt_ = 0, at_ = 0, bg_lo_ = 0, bg_hi_ = 0;
    uint16_t sh_lo_ = 0, sh_hi_ = 0, sh_at_lo_ = 0, sh_at_hi_ = 0;

    // Sprites: secondary OAM (evaluated at dot 257) and the fetched set.
    std::array<uint8_t, 64 * 4> sec_oam_{};  // room for 64 when the sprite limit is off
    int sec_count_ = 0;
    bool sec_has_zero_ = false;
    struct Sprite {
        uint8_t lo, hi, attr, x;
    };
    std::array<Sprite, 64> cur_{};  // sprites for the line being drawn (refilled at dots 257-320)
    int cur_count_ = 0;
    bool cur_zero_ = false;

    // Timing
    int scanline_ = 261, dot_ = 0;
    bool odd_frame_ = false;
    bool frame_ready_ = false;
    bool suppress_vbl_ = false;
    bool rendering_prev_ = false;
    uint64_t frame_count_ = 0, total_dots_ = 0;

    std::vector<uint16_t> frame_ = std::vector<uint16_t>(size_t(kWidth) * kHeight, 0x0F);
    // Frame capture (see FrameCapture)
    void capture_line_setup(int next_line);
    FrameCapture capturing_;
    uint64_t capture_key_ = ~0ull;
    bool capture_prefetched_ = true;  // rendering was on for the last tile prefetch (dots 321-336)
};

}  // namespace smbg::nes
