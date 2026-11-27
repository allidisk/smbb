#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nes/apu.hpp"
#include "nes/cpu.hpp"
#include "nes/mapper.hpp"
#include "nes/ppu.hpp"

namespace smbg::nes {

// Standard controller bits (as read out of $4016: A first).
enum Button : uint8_t {
    kA = 0x01, kB = 0x02, kSelect = 0x04, kStart = 0x08,
    kUp = 0x10, kDown = 0x20, kLeft = 0x40, kRight = 0x80,
};

// The whole console: CPU bus, RAM, PPU, APU, controllers and the cartridge.
class Nes {
public:
    Nes();

    bool load(CartInfo cart, std::string* error);
    bool loaded() const { return mapper_ != nullptr; }
    void power();
    void reset();

    // Save states: a complete copy of the machine (CPU, PPU, APU, cartridge, RAM).
    struct Snapshot {
        Cpu cpu;
        Ppu ppu;
        Apu apu;
        std::unique_ptr<Mapper> mapper;
        std::array<uint8_t, 0x800> ram{};
        uint8_t open_bus = 0;
        uint64_t cycles = 0, master = 0, ppu_clock = 0;
        uint8_t buttons[2] = {}, shift[2] = {};
        bool strobe = false, in_dma = false, oam_dma_pending = false;
        uint8_t oam_dma_page = 0;
    };
    
    std::unique_ptr<Snapshot> save_state() const;
    void load_state(const Snapshot& s);

    // Runs until the PPU finishes a frame (enters vblank).
    void run_frame();

    void set_buttons(int port, uint8_t buttons) { buttons_[port & 1] = buttons; }

    // Video: palette indices (see Ppu::frame) and an RGBA conversion.
    const uint16_t* frame_indices() const { return ppu_.frame(); }
    void frame_rgba(uint32_t* out) const;  // 256x240, 0xAABBGGRR (RGBA32 byte order)

    Apu& apu() { return apu_; }
    Ppu& ppu() { return ppu_; }
    Cpu& cpu() { return cpu_; }
    Mapper* mapper() { return mapper_.get(); }
    uint8_t* ram() { return ram_.data(); }
    uint64_t cycles() const { return cycles_; }

    // CPU bus (each call is one CPU cycle)
    uint8_t cpu_read(uint16_t addr);
    // A read cycle of program ROM whose value the caller already knows (recompiled code
    // fetching its own opcode/operand bytes): identical timing, DMA and open-bus effects.
    void cpu_fetch_known(uint16_t addr, uint8_t v);

    // Called on every CPU write to `watch_addr` (or the range up to `watch_end`), when set:
    // debugging, and the Jukebox (which follows the sound registers).
    int32_t watch_addr = -1;
    int32_t watch_end = -1;
    void (*on_watch)(void* ctx, uint16_t addr, uint8_t v) = nullptr;
    void* on_watch_ctx = nullptr;
    void cpu_write(uint16_t addr, uint8_t v);

    // A copy of another machine's cartridge state (bank registers, its RAM, a disk's RAM),
    // attached to this machine: the sound voices (M6) run the game's sound code with the
    // game's current bank layout.
    void take_mapper(const Mapper& m);
    // Audio only: the PPU isn't run (the sound voices never draw; saves most of their time).
    bool audio_only = false;

private:
    // Each CPU cycle is 12 master clocks; the PPU (4 master clocks per dot) is caught up
    // in two parts around the bus access, like the real chips' phases.
    void begin_cycle(bool read);
    void end_cycle(bool read);
    void run_ppu();
    void oam_dma(uint16_t halted_addr);
    void dma_before_read(uint16_t addr);
    void dmc_dma();
    uint8_t read_raw(uint16_t addr);  // bus read without the cycle

    Cpu cpu_;
    Ppu ppu_;
    Apu apu_;
    std::unique_ptr<Mapper> mapper_;
    std::array<uint8_t, 0x800> ram_{};
    uint8_t open_bus_ = 0;
    uint64_t cycles_ = 0;
    uint64_t master_ = 0, ppu_clock_ = 0;

public:
    int ppu_offset = 1;  // master-clock alignment between CPU and PPU (power-on dependent)

private:

    uint8_t buttons_[2] = {0, 0};
    uint8_t shift_[2] = {0, 0};
    bool strobe_ = false;
    bool in_dma_ = false;
    bool oam_dma_pending_ = false;
    uint8_t oam_dma_page_ = 0;
};

// The 2C02's 64-color palette (generated from the NTSC signal model, with the
// 8 emphasis variants), as 0xAABBGGRR.
const std::array<uint32_t, 512>& palette_rgba();

}  // namespace smbg::nes
