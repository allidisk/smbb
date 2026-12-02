#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace smbg::nes {

enum class Mirroring { Horizontal, Vertical, SingleA, SingleB, FourScreen };

// Everything needed to build a cartridge (or the FDS RAM adapter).
struct CartInfo {
    int mapper = 0;
    Mirroring mirroring = Mirroring::Horizontal;
    std::vector<uint8_t> prg;
    std::vector<uint8_t> chr;   // empty = 8 KB CHR RAM
    size_t prg_ram = 0x2000;    // $6000-$7FFF work RAM
    bool battery = false;

    // FDS only
    bool fds = false;
    std::vector<uint8_t> fds_bios;   // 8 KB; empty = use the built-in HLE BIOS (later)
    std::vector<uint8_t> fds_disk;   // headerless .fds image (one or more 65500-byte sides)
};

// Parses an iNES / NES 2.0 file (test ROMs and homebrew).
bool parse_ines(const std::vector<uint8_t>& file, CartInfo& out, std::string* error);

class Mapper {
public:
    virtual ~Mapper() = default;

    // Full copy of the cartridge state (save states).
    virtual std::unique_ptr<Mapper> clone() const = 0;
    // Memory a clone holds (rewind keeps many): ROM shared between copies doesn't count.
    virtual size_t state_bytes() const { return 0; }

    virtual void power() {}
    virtual void reset() {}

    // CPU $4020-$FFFF. `open_bus` is the last value on the data bus.
    virtual uint8_t cpu_read(uint16_t addr, uint8_t open_bus) = 0;
    virtual void cpu_write(uint16_t addr, uint8_t v) = 0;

    // PPU pattern space $0000-$1FFF.
    virtual uint8_t chr_read(uint16_t addr) = 0;
    virtual void chr_write(uint16_t addr, uint8_t v) { (void)addr; (void)v; }
    virtual uint8_t chr_peek(uint16_t addr) { return chr_read(addr); }
    // A fingerprint of the CHR bank layout (bank registers): changes whenever what
    // chr_peek returns can change by banking. 0 for boards without CHR banking.
    virtual uint64_t chr_key() const { return 0; }

    // Called for every PPU bus address (lets MMC3 watch A12).
    virtual void ppu_bus_notify(uint16_t addr) { (void)addr; }

    virtual void cpu_cycle() {}
    virtual bool irq() const { return false; }
    virtual float expansion_audio() { return 0.0f; }

    // Maps a CPU address to an offset in PRG ROM (or -1), for coverage logging.
    virtual int32_t prg_offset(uint16_t addr) const { (void)addr; return -1; }
    // The program ROM itself, for patching game data (M6: the lives counter's fixed tiles), or
    // null. Copied with the mapper (clone), so a patch is part of every state.
    virtual uint8_t* prg_rom(size_t* size) {
        *size = 0;
        return nullptr;
    }

    virtual const uint8_t* chr_rom(size_t* size) const {
        *size = 0;
        return nullptr;
    }

    // Battery / disk saves. Empty = nothing to save.
    virtual std::vector<uint8_t> save_data() const { return {}; }
    virtual bool load_save_data(const std::vector<uint8_t>& d) { (void)d; return false; }
    virtual bool save_dirty() const { return false; }
    virtual void clear_save_dirty() {}

    // PPU bus entry points (pattern tables + nametables).
    uint8_t ppu_read(uint16_t addr) {
        ppu_bus_notify(addr);
        if (addr < 0x2000) return chr_read(addr);
        return ciram_[nt_index(addr)];
    }
    void ppu_write(uint16_t addr, uint8_t v) {
        ppu_bus_notify(addr);
        if (addr < 0x2000) chr_write(addr, v);
        else ciram_[nt_index(addr)] = v;
    }

    // A nametable byte without bus side effects (frame capture).
    uint8_t ppu_peek_nt(uint16_t addr) const { return ciram_[nt_index(addr)]; }

    Mirroring mirroring = Mirroring::Horizontal;
    const uint64_t* ppu_dots = nullptr;  // PPU clock, for A12 filtering
    const uint64_t* cpu_cycles = nullptr;

    // Direct access for debuggers / RAM comparisons
    uint8_t* ciram() { return ciram_; }
    virtual uint8_t* work_ram() { return nullptr; }
    virtual size_t work_ram_size() const { return 0; }

protected:
    size_t nt_index(uint16_t addr) const {
        const unsigned a = (addr - 0x2000) & 0x0FFF;
        const unsigned table = a >> 10, off = a & 0x3FF;
        switch (mirroring) {
            case Mirroring::Horizontal: return ((table >> 1) << 10) | off;
            case Mirroring::Vertical: return ((table & 1) << 10) | off;
            case Mirroring::SingleA: return off;
            case Mirroring::SingleB: return 0x400 | off;
            case Mirroring::FourScreen: return ((table & 1) << 10) | off;  // (4-screen RAM not needed)
        }
        return off;
    }
    uint8_t ciram_[0x800] = {};
};

std::unique_ptr<Mapper> make_mapper(CartInfo info, std::string* error);

}  // namespace smbg::nes
