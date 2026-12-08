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

#if defined(__GNUC__)
#define SMBG_NES_INLINE inline __attribute__((always_inline))
#else
#define SMBG_NES_INLINE inline
#endif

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
    // No slowdown (M6, the recompiled games outside Classic): when a frame's vertical blank is
    // about to start and the game hasn't reached its wait-for-the-next-frame loop yet (a frame
    // that would lag), the PPU, APU and cartridge hardware wait while the CPU runs on, until it
    // gets there (or a cap). The picture and sound keep their pace; the game just never drops
    // a frame. The runtime reports each instruction's address (note_pc).
    struct Hold {
        bool active = false, done = false;  // holding now; already held at this vertical blank
        bool idle = false;                  // the CPU is in a wait loop
        int left = 0;                       // CPU cycles the hold may still last
        int frames_since_idle = 99;         // vertical blanks since a wait loop was last seen
    };
    // The game's wait-loop addresses (every instruction of each loop; empty: stop watching).
    // `on`: hold for it; off, frames that lag are only counted.
    void set_no_slowdown(bool on, const std::vector<uint16_t>& wait_loop);
    bool no_slowdown() const { return hold_enabled_; }
    // Frames that lagged (the game wasn't in its wait loop at vertical blank; with no
    // slowdown on, only holds that ran out of time) since the wait loop was set.
    uint64_t lag_frames() const { return lag_frames_; }
    // (Out of line: it is called at every instruction of the recompiled games while watching,
    // and inlining it there would bloat them.)
    void note_pc(uint16_t pc);

    // Instruction hooks (M6, infinite lives): `fn` runs just before the instruction at any of
    // `pcs` (CPU addresses; the hook checks the bank or the code bytes itself), and may change
    // registers and memory. Recompiled games only (their runtime reports each instruction).
    using PcHook = void (*)(void* ctx, Nes& nes, uint16_t pc);
    // Separate sets, so features can hook at once: infinite lives, widescreen, ability backports,
    // fixes to the games' own bugs (classic/fixes.hpp).
    enum HookSet { kHookLives = 0, kHookWide = 1, kHookMoves = 2, kHookFixes = 3, kHookSets = 4 };
    bool has_pc_hooks(int set) const { return !hooks_[set].pcs.empty(); }
    void set_pc_hooks(std::vector<uint16_t> pcs, PcHook fn, void* ctx) { set_pc_hooks(kHookLives, std::move(pcs), fn, ctx); }
    void set_pc_hooks(int set, std::vector<uint16_t> pcs, PcHook fn, void* ctx);
    // A write hook (widescreen: following the game's sprite buffer): `fn` sees every CPU write
    // to [lo, hi] as it happens. Null turns it off.
    using WriteHook = void (*)(void* ctx, Nes& nes, uint16_t addr, uint8_t v);
    void set_write_hook(uint16_t lo, uint16_t hi, WriteHook fn, void* ctx) {
        write_lo_ = lo, write_hi_ = hi, write_fn_ = fn, write_ctx_ = ctx;
    }
    uint64_t held_cycles() const { return held_cycles_; }  // (debugging) CPU cycles run while held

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
        Hold hold;
    };
    
    // `picture` false leaves the PPU's picture out (Ppu::drop_frame).
    std::unique_ptr<Snapshot> save_state(bool picture = true) const;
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
public:
    bool watch_pc_ = false;  // (read by the runtime's poll: report instructions to note_pc)
private:
    bool watch_lag_ = false, hold_enabled_ = false;
    struct Hooks {
        std::vector<uint16_t> pcs;
        PcHook fn = nullptr;
        void* ctx = nullptr;
    };
    Hooks hooks_[kHookSets];
    uint16_t write_lo_ = 0, write_hi_ = 0;
    WriteHook write_fn_ = nullptr;
    void* write_ctx_ = nullptr;
    std::vector<uint16_t> wait_loop_;
    std::vector<uint8_t> pc_bits_ = std::vector<uint8_t>(0x10000, 0);  // per address: a bit per hook set, 0x80 the wait loop
    void mark_pcs();
    Hold hold_;
    uint64_t held_cycles_ = 0, lag_frames_ = 0;
    uint16_t last_pc_ = 0;  // (debugging) the last instruction address noted
};

// The 2C02's 64-color palette (generated from the NTSC signal model, with the
// 8 emphasis variants), as 0xAABBGGRR.
const std::array<uint32_t, 512>& palette_rgba();

}  // namespace smbg::nes
