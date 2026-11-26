#pragma once
// Turning the recompiled Super Mario World on and off inside bsnes, without pulling bsnes's
// headers into the caller. The recompiled code takes over bsnes's CPU coroutine; bsnes keeps
// running everything else (PPU, DMA, SPC700/DSP), so the core is driven exactly as before
// (retro_run once per frame).
#include <cstdint>
#include <vector>

namespace smbg::rt816 {

struct Module;
extern const Module kModule_smw;  // generated (games/smw); a stub if the ROM wasn't found

// Number of compiled functions in a module (0: stub).
int module_functions(const Module& m);

// Install before loading/powering the game (the hook is read by CPU::main()); pass null to
// go back to bsnes's interpreter.
void install(const Module* m);
bool installed();

// Unknown code that ran on the interpreter, and entry points discovered by it. Keys are
// make_key(pc, e, m, x) values (see rt65816.hpp).
uint64_t fallbacks();
// Runs of code the game built in RAM (can't be compiled ahead of time; interpreted on purpose).
uint64_t ram_runs();
const std::vector<uint32_t>& missing_entries();
void clear_stats();

// Instruction-address tracing (debugging): the last 256 instruction addresses.
void set_tracing(bool on, std::vector<uint32_t>* stream = nullptr);
std::vector<uint32_t> last_trace();

// Reference side: record the address of every instruction bsnes's own interpreter runs
// (through CPU::smbgTrace), with the flags it ran with. Null turns it off.
// Current PPU beam position (scanline << 16 | dot), for timing comparisons.
uint32_t beam_position();

void set_reference_tracer(void (*fn)(uint32_t key, void* ctx), void* ctx);

}  // namespace smbg::rt816
