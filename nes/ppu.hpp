#pragma once
#include <array>
#include <cstdint>

namespace smbg::nes {

class Mapper;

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

    std::array<uint16_t, kWidth * kHeight> frame_{};
};

}  // namespace smbg::nes
