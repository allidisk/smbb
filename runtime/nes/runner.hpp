#pragma once
// Runs a recompiled NES game.
//
// The generated code is ordinary nested C calls, so it can't simply "return" at the end
// of a video frame. It runs on its own fiber (a separate stack); when the PPU finishes a
// frame the runtime switches back to the host, and the next run_frame() switches back in
// exactly where it left off.
#include <cstdint>
#include <string>
#include <vector>

#include "nes/nes.hpp"
#include "runtime/nes/rt6502.hpp"

namespace smbg::rt {

// What a generated module exports.
struct Module {
    const char* game_key;                 // "smb1"
    EntryFn (*lookup)(uint16_t addr);     // entry point for an address, or null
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
    // Addresses that had to be interpreted (each logged once).
    const std::vector<uint16_t>& fallback_addresses() const { return fallback_addrs_; }

private:
    static void fiber_main(void* self);
    static void on_yield(Rt& r);
    static void on_fallback(Rt& r, uint16_t addr);

    Rt rt_;
    void* host_fiber_ = nullptr;
    void* game_fiber_ = nullptr;
    uint16_t start_pc_ = 0;
    std::vector<uint16_t> fallback_addrs_;
};

}  // namespace smbg::rt
