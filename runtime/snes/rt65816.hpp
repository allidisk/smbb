#pragma once
// Runtime for statically recompiled 65816 code (Super Mario World).
//
// The hardware is bsnes itself: its PPU, DMA/HDMA, timers, SPC700 and DSP, and its CPU bus
// (memory timing, DMA stalls, interrupt lines). The recompiled code runs on bsnes's CPU
// coroutine in place of CPU::main() (cmake/bsnes.cmake patches in the hook).
//
// Each original instruction is executed by bsnes's *own* routine for that opcode, picked
// at compile time for the instruction's known 8/16-bit mode: I<0xA9, 1, 1>(cpu) performs the
// opcode fetch and then calls instructionImmediateRead8(&algorithmLDA8), exactly what the
// interpreter does after decoding. Bus cycles, timing and results therefore match the
// reference by construction. What the recompiler compiles is the control flow: branches
// become gotos, JSR/JSL become C calls, RTS/RTL/RTI return, and the M/X flag state is
// known statically, so the decoder never has to look it up.
//
// Interrupts are taken at instruction boundaries exactly where CPU::main() would take them
// (CPU::smbgService). Returns use "unwinding" like the NES runtime: a return records where it
// went, and each call site continues only if that is its own continuation.
#include <cstdint>
#include <vector>

#include <sfc/sfc.hpp>

#if defined(__GNUC__)
#define SMBG_RT_INLINE inline __attribute__((always_inline))
#else
#define SMBG_RT_INLINE inline
#endif

namespace smbg::rt816 {

struct Rt;
using Fn = void (*)(Rt&);

// Lookup key: 24-bit PC plus the E/M/X flags the code was compiled for.
constexpr uint32_t make_key(uint32_t pc, bool e, bool m, bool x) {
    return (pc & 0xFFFFFFu) | (uint32_t(e) << 26) | (uint32_t(m) << 25) | (uint32_t(x) << 24);
}

// What a generated module exports.
struct Module {
    const char* game_key;
    Fn (*lookup)(uint32_t key);  // compiled code for (PC, flags), or null
    int function_count;
};

struct Rt {
    SuperFamicom::CPU* c = nullptr;
    const Module* module = nullptr;

    bool unwinding = false;
    uint32_t ret_target = 0;

    uint64_t fallbacks = 0;                         // unknown ROM code run on the interpreter
    uint64_t ram_runs = 0;                          // code in RAM (built by the game), interpreted on purpose
    void (*on_fallback)(Rt&, uint32_t key) = nullptr;  // each dispatch miss / discovered target
    void* host = nullptr;

    bool tracing = false;
    // Per-instruction hook on (tracing, or watching for the wait loop: no slowdown).
    bool watching = false;
    std::vector<uint32_t> wait_loop;  // no slowdown: the game's wait-for-the-next-frame loop
    void note_pc(uint32_t pc);        // (out of line: called from every instruction while watching)
    uint32_t trace[256] = {};
    uint8_t trace_pos = 0;
    std::vector<uint32_t>* stream = nullptr;  // every traced address (debugging)
    SMBG_RT_INLINE void trace_pc(uint32_t pc) {
        trace[trace_pos++] = pc;
        if (stream) {
            stream->push_back(pc);
            stream->push_back(uint32_t(c->vcounter()) << 16 | uint32_t(c->hcounter()));
        }
    }

    uint32_t key_now() const { return make_key(c->r.pc.d, c->r.e, c->r.p.m, c->r.p.x); }

    // Slow path of the instruction-boundary poll: services what CPU::main() would (WAI,
    // NMI, IRQ, reset), running interrupt handlers. Returns true if control is unwinding
    // past the caller (it must return immediately).
    bool service();
    void fallback();   // interpret the code at PC until it returns past its entry
    void interpret();
};

extern Rt g_rt;

// Runs the code at the current PC with the current flags: compiled if there is a
// function for it, else the interpreter.
void dispatch(Rt& rt);

// The hook installed as CPU::smbgHook: the top of the recompiled program (never returns;
// bsnes recreates the coroutine on power/reset).
void hook_main();

// ---- one instruction, through bsnes's own routine ------------------------------
// The table in processor/wdc65816/instruction.hpp is bsnes's opcode list, written as macros;
// here the macros select the routine for a constant opcode and a constant M/X state, the
// way bsnes's interpreter does for its runtime opcode and flags.
#include <processor/wdc65816/registers.hpp>  // (defines PC, A, CF, ... as bsnes uses them)
template <uint8_t OP, bool M8, bool X8>
SMBG_RT_INLINE void I(SuperFamicom::CPU& cpu) {
    using Processor::WDC65816;
    using r16 = WDC65816::r16;
    auto& r = cpu.r;
    cpu.read(r.pc.b << 16 | r.pc.w++);  // the opcode fetch cycle (its value is OP)
#define fetch() OP
#define opA(id, name, ...) \
    case id:               \
        return cpu.instruction##name(__VA_ARGS__);
    if constexpr (M8) {
#define opM(id, name, ...) \
    case id:               \
        return cpu.instruction##name##8(__VA_ARGS__);
#define m(name) &WDC65816::algorithm##name##8
        if constexpr (X8) {
#define opX(id, name, ...) \
    case id:               \
        return cpu.instruction##name##8(__VA_ARGS__);
#define x(name) &WDC65816::algorithm##name##8
#include <processor/wdc65816/instruction.hpp>
#undef opX
#undef x
        } else {
#define opX(id, name, ...) \
    case id:               \
        return cpu.instruction##name##16(__VA_ARGS__);
#define x(name) &WDC65816::algorithm##name##16
#include <processor/wdc65816/instruction.hpp>
#undef opX
#undef x
        }
#undef opM
#undef m
    } else {
#define opM(id, name, ...) \
    case id:               \
        return cpu.instruction##name##16(__VA_ARGS__);
#define m(name) &WDC65816::algorithm##name##16
        if constexpr (X8) {
#define opX(id, name, ...) \
    case id:               \
        return cpu.instruction##name##8(__VA_ARGS__);
#define x(name) &WDC65816::algorithm##name##8
#include <processor/wdc65816/instruction.hpp>
#undef opX
#undef x
        } else {
#define opX(id, name, ...) \
    case id:               \
        return cpu.instruction##name##16(__VA_ARGS__);
#define x(name) &WDC65816::algorithm##name##16
#include <processor/wdc65816/instruction.hpp>
#undef opX
#undef x
        }
#undef opM
#undef m
    }
#undef opA
#undef fetch
}
#include <processor/wdc65816/registers.hpp>  // (undefines them again)

}  // namespace smbg::rt816

// ---- what generated code uses -------------------------------------------------------
// Instruction boundary: take a pending interrupt (as CPU::main() would) before the next
// instruction; `return` if control unwinds past this function.
#define SMBG_POLL()                                         \
    do {                                                    \
        if (c.interruptPending() && rt.service()) return;   \
    } while (0)
// Debug tracing of instruction addresses (off unless a tool turns it on).
#define SMBG_T(pc)                     \
    do {                               \
        if (rt.watching) rt.note_pc(pc); \
    } while (0)
// After RTS/RTL/RTI: poll, then report where control went.
#define SMBG_RETURN()                                          \
    do {                                                       \
        if (!(c.interruptPending() && rt.service())) {         \
            rt.unwinding = true;                               \
            rt.ret_target = uint32_t(c.r.pc.d);                \
        }                                                      \
        return;                                                \
    } while (0)
// After a call returns, its flags may differ from the caller's (a routine can return in
// 16-bit mode after being called in 8-bit). Code compiled for other flags is looked up.
#define SMBG_FLAGS_ARE(E_, M_, X_) (c.r.e == (E_) && c.r.p.m == (M_) && c.r.p.x == (X_))
// After a call returns: continue here only if it returned to `cont`.
#define SMBG_AFTER_CALL(cont)                                  \
    do {                                                       \
        if (rt.unwinding) {                                    \
            if (rt.ret_target != (cont)) return;               \
            rt.unwinding = false;                              \
        }                                                      \
    } while (0)
