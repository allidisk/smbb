#pragma once
// Runs a recompiled NES game.
//
// The generated code is ordinary nested C calls, so it can't simply "return" at the end
// of a video frame. It runs on its own coroutine (libco: a separate stack in one block of
// memory we own); when the PPU finishes a frame the runtime switches back to the host, and
// the next run_frame() switches back in exactly where it left off.
//
// Save states: between frames the game's coroutine is parked, so its whole state is the
// machine (Nes snapshot) plus the live part of that stack block and the runtime struct.
// Restoring copies them back into the same block, so every pointer on the stack stays
// valid. (In-session only: the stack holds code and object addresses of this run.)
#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "nes/nes.hpp"
#include "runtime/nes/rt6502.hpp"

namespace smbg::rt {

// What a generated module exports.
struct Module {
    const char* game_key;                 // "smb1"
    EntryFn (*lookup)(uint16_t addr, int32_t rom_offset, const uint8_t* wram);  // entry point, or null
    int function_count;
};

class Runner {
public:
    Runner() = default;
    ~Runner();
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    // `nes` must be loaded and powered on (its CPU has already fetched the reset vector).
    void attach(nes::Nes* nes, const Module& module);
    void run_frame();
    // Console reset: the CPU restarts at the reset vector, abandoning whatever the
    // recompiled code was in the middle of. Call from the host, never from game code.
    void reset();

    uint64_t fallbacks() const { return rt_.fallbacks; }
    uint64_t patched_runs() const { return rt_.patched_runs; }
    // Addresses that had to be interpreted (each logged once).
    const std::vector<uint16_t>& fallback_addresses() const { return fallback_addrs_; }
    // Each fallback with the ROM offset mapped there at the time (to add as entry points).
    struct FallbackSite {
        uint16_t addr;
        int32_t rom_offset;  // -1: code in RAM
        uint8_t sig[8];      // the code bytes there (identifies which disk file was loaded)
        bool operator==(const FallbackSite& o) const {
            return addr == o.addr && rom_offset == o.rom_offset && std::equal(sig, sig + 8, o.sig);
        }
    };
    const std::vector<FallbackSite>& fallback_sites() const { return fallback_sites_; }
    Rt& state() { return rt_; }  // for debugging (tracing)

    // The recompiled side of a save state (pair it with the Nes snapshot).
    struct Snapshot {
        std::vector<uint8_t> head, stack;  // coroutine register area, and the live stack
        size_t stack_at = 0;               // where the live stack starts in the block
        Rt rt;
        uint16_t start_pc = 0;
    };
    Snapshot save() const;
    void load(const Snapshot& s);

private:
    static void fiber_main();
    static void on_yield(Rt& r);
    static void on_fallback(Rt& r, uint16_t addr);
    void new_coroutine();

    static constexpr size_t kStack = 1 << 20;
    Rt rt_;
    void* host_ = nullptr;
    void* game_ = nullptr;
    std::unique_ptr<uint8_t[]> block_;  // the game coroutine's memory (registers + stack)
    uint16_t start_pc_ = 0;
    std::vector<uint16_t> fallback_addrs_;
    std::vector<FallbackSite> fallback_sites_;
};

}  // namespace smbg::rt
