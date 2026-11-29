#pragma once
// Turning the recompiled Super Mario World on and off inside bsnes, without pulling bsnes's
// headers into the caller. The recompiled code takes over bsnes's CPU coroutine; bsnes keeps
// running everything else (PPU, DMA, SPC700/DSP), so the core is driven exactly as before
// (retro_run once per frame).
#include <cstdint>
#include <vector>

namespace smbg::snes { struct FrameCapture; }

namespace smbg::rt816 {

struct Module;
extern const Module kModule_smw;  // generated (games/smw); a stub if the ROM wasn't found

// Number of compiled functions in a module (0: stub).
int module_functions(const Module& m);

// Install before loading/powering the game (the hook is read by CPU::main()); pass null to
// go back to bsnes's interpreter.
void install(const Module* m);
bool installed();

// The runtime's own part of a save state (the rest is bsnes's, coroutine stacks included).
struct RtState {
    bool unwinding = false;
    uint32_t ret_target = 0;
};
RtState rt_state();
void set_rt_state(const RtState& s);

// Unknown code that ran on the interpreter, and entry points discovered by it. Keys are
// make_key(pc, e, m, x) values (see rt65816.hpp).
uint64_t fallbacks();
// Runs of code the game built in RAM (can't be compiled ahead of time; interpreted on purpose).
uint64_t ram_runs();
const std::vector<uint32_t>& missing_entries();
void clear_stats();

// Instruction-address tracing (debugging): the last 256 instruction addresses.
void set_tracing(bool on, std::vector<uint32_t>* stream = nullptr);

// No slowdown (M6): the game's wait-for-the-next-frame loop (24-bit addresses; empty: stop
// watching). On: frames that would lag hold the clock for the CPU (cmake/bsnes.cmake's
// smbgHold patch); off: they're only counted.
void set_no_slowdown(bool on, const std::vector<uint32_t>& wait_loop);
bool no_slowdown();
uint64_t lag_frames();  // since the wait loop was set: lagged (on: holds that ran out of time)

// Instruction hooks (M6, infinite lives): `fn` runs just before the instruction at any of
// `pcs` (24-bit addresses) and may change registers and memory (with these accessors).
using PcHook = void (*)(void* ctx, uint32_t pc);
void set_pc_hooks(std::vector<uint32_t> pcs, PcHook fn, void* ctx);
void set_wide_hooks(std::vector<uint32_t> pcs, PcHook fn);  // (a second set: widescreen)
uint16_t& cpu_a();  // (8-bit A: the low byte)
uint16_t& cpu_x();
uint16_t& cpu_y();
uint8_t* wram();                 // 128 KiB of work RAM ($7E0000)
uint8_t peek(uint32_t addr);     // a byte on the CPU bus, without side effects (ROM, code)
std::vector<uint32_t> last_trace();

// Reference side: record the address of every instruction bsnes's own interpreter runs
// (through CPU::smbgTrace), with the flags it ran with. Null turns it off.
// Jukebox: replace the game's CPU with a tiny music-only program. It uploads a music bank
// with the game's own routine (a bank-0 address, or 0 for none), requests `song` on APU port
// 2, then idles while the SPC700 plays. Takes effect when the CPU next (re)starts, e.g. on a
// state load; install(nullptr) removes it.
void install_music_hook(uint32_t upload_routine, uint8_t song);

// Current PPU beam position (scanline << 16 | dot), for timing comparisons.
uint32_t beam_position();

// Frame capture (M6): every frame bsnes's accurate PPU draws is described into *c (see
// snes/capture.hpp); null turns it off.
void set_ppu_capture(snes::FrameCapture* c);
// The PPU's own drawing off (the enhanced renderer draws from the capture instead); what the
// game's code can see of the PPU is unchanged.
void set_ppu_drawing(bool on);
// A frame run ahead (and stepped back): no sound into the resampler (whose state isn't part of
// a save state, so feeding it would change the real sound) and no picture to libretro. bsnes's
// own run-ahead flag.
void set_run_ahead_frame(bool on);

// CPU writes to the sound chip's ports (M6, independent sound): appended to *log as they
// happen (not during a frame run ahead); null turns it off.
struct ApuWrite {
    uint16_t v = 0, h = 0;  // when: scanline and H position (master clocks)
    uint8_t port = 0, value = 0;
    uint32_t pc = 0;        // the CPU's PC at the write
};
void set_apu_port_log(std::vector<ApuWrite>* log);
// The real sound chip as an .spc file image (0x10200 bytes): registers, I/O, RAM, DSP.
void spc_image(std::vector<uint8_t>& out);
// The sound chip's 64-byte boot ROM.
const uint8_t* ipl_rom();

void set_reference_tracer(void (*fn)(uint32_t key, void* ctx), void* ctx);

}  // namespace smbg::rt816
