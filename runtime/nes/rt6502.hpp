#pragma once
// Runtime for statically recompiled 6502 code.
//
// Generated code calls these helpers, one per original instruction. Each helper performs
// exactly the bus cycles the real CPU performs for that instruction, in the same order
// (opcode/operand fetches, dummy reads and writes, stack traffic), through the same Nes bus
// the interpreter uses. The PPU, APU, mapper and DMA therefore see identical timing, and a
// recompiled game can be checked against the interpreter frame by frame.
//
// Control flow is native C: branches become gotos, JSR becomes a C call, RTS/RTI return.
// Because 6502 code can manipulate its return addresses (jump tables, stack tricks), a
// return records the address it went back to ("unwinding"); each call site checks that it
// is the expected one and otherwise keeps returning until a frame that expects it.
#include <cstdint>

#include "nes/nes.hpp"
#include "nes/opcodes.hpp"

#if defined(__GNUC__)
#define SMBG_RT_INLINE inline __attribute__((always_inline))
#else
#define SMBG_RT_INLINE inline
#endif

namespace smbg::rt {

struct Rt;
using EntryFn = void (*)(Rt&);

struct Rt {
    nes::Nes* nes = nullptr;
    nes::Cpu* cpu = nullptr;

    // Unwinding state after RTS / RTI (see top of file).
    bool unwinding = false;
    uint16_t ret_target = 0;

    // Provided by the generated module: recompiled entry point for CPU address `addr`,
    // which the mapper currently maps to program-ROM `offset` (-1: not ROM), or null.
    // `wram` is the cartridge/RAM-adapter RAM at $6000 (FDS: picks which disk file's
    // code is loaded there).
    EntryFn (*lookup)(uint16_t addr, int32_t offset, const uint8_t* wram) = nullptr;

    // Host hooks
    void (*yield)(Rt& r) = nullptr;  // called when the PPU finishes a frame
    void* host = nullptr;
    uint64_t fallbacks = 0;            // entries that had to be interpreted (unknown code)
    uint64_t patched_runs = 0;         // code the game patched in RAM, run on the interpreter
    void (*on_fallback)(Rt& r, uint16_t addr) = nullptr;
    // Called when the game JSRs to `call_watch` (before the routine runs): the sound voices
    // (M6) take the game's RAM at the moment it calls its sound routine.
    uint16_t call_watch = 0;
    void (*on_call)(Rt& r) = nullptr;
    void* call_ctx = nullptr;

    // Debug trace: the last instruction boundaries (next PC values), when enabled.
    bool tracing = false;
    uint16_t trace[256] = {};
    uint8_t trace_pos = 0;
    SMBG_RT_INLINE void trace_pc(uint16_t pc) {
        if (tracing) trace[trace_pos++] = pc;
    }

    // ---- bus ----------------------------------------------------------------
    SMBG_RT_INLINE uint8_t rd(uint16_t a) { return nes->cpu_read(a); }
    SMBG_RT_INLINE void wr(uint16_t a, uint8_t v) { nes->cpu_write(a, v); }
    SMBG_RT_INLINE void known(uint16_t a, uint8_t v) { nes->cpu_fetch_known(a, v); }
    // An operand byte: compiled-in for ROM code, read from memory for code in RAM.
    template <bool RAM>
    SMBG_RT_INLINE uint8_t operand(uint16_t a, uint8_t compiled) {
        if constexpr (RAM) return rd(a);
        known(a, compiled);
        return compiled;
    }
    SMBG_RT_INLINE void push(uint8_t v) { wr(uint16_t(0x100 | cpu->s--), v); }
    SMBG_RT_INLINE uint8_t pull() { return rd(uint16_t(0x100 | ++cpu->s)); }

    // ---- flags --------------------------------------------------------------
    SMBG_RT_INLINE void zn(uint8_t v) {
        cpu->p = uint8_t((cpu->p & ~(nes::Cpu::Z | nes::Cpu::N)) | (v ? 0 : nes::Cpu::Z) | (v & nes::Cpu::N));
    }

    void check_frame() {
        if (nes->ppu().take_frame_ready() && yield) yield(*this);
    }

    // Runs the code at `addr`: a recompiled entry if there is one, else the interpreter.
    void call(uint16_t addr);
    void fallback(uint16_t addr);
    void run_patched(uint16_t addr);  // known code the game modified: interpret, not "unknown"
    void interpret(uint16_t addr);
};

using nes::Cpu;

// Instruction boundary: take a pending NMI/IRQ (running its handler), then stop for the
// frame if the PPU finished one. Mirrors the interpreter's step() + run_frame() order.
// Returns true if control is unwinding past the caller (it must return immediately).
SMBG_RT_INLINE bool poll(Rt& r, uint16_t next_pc) {
    r.trace_pc(next_pc);
    if (r.nes->watch_pc_) r.nes->note_pc(next_pc);  // (no slowdown's wait loop; instruction hooks)
    if (r.cpu->interrupt_due()) {
        const uint16_t handler = r.cpu->take_interrupt(next_pc);
        r.check_frame();
        r.call(handler);
        if (r.unwinding) {
            if (r.ret_target != next_pc) return true;
            r.unwinding = false;
        }
        return false;
    }
    r.check_frame();
    return false;
}

// ---- ALU helpers (identical to the interpreter) ------------------------------
SMBG_RT_INLINE void adc(Rt& r, uint8_t v) {
    Cpu& c = *r.cpu;
    const unsigned sum = unsigned(c.a) + v + (c.p & Cpu::C);
    const uint8_t res = uint8_t(sum);
    c.p = uint8_t((c.p & ~(Cpu::C | Cpu::V)) | (sum > 0xFF ? Cpu::C : 0) |
                  ((~(c.a ^ v) & (c.a ^ res) & 0x80) ? Cpu::V : 0));
    c.a = res;
    r.zn(c.a);
}
SMBG_RT_INLINE void cmp(Rt& r, uint8_t reg, uint8_t v) {
    r.cpu->p = uint8_t((r.cpu->p & ~Cpu::C) | (reg >= v ? Cpu::C : 0));
    r.zn(uint8_t(reg - v));
}
SMBG_RT_INLINE uint8_t asl(Rt& r, uint8_t v) {
    r.cpu->p = uint8_t((r.cpu->p & ~Cpu::C) | (v >> 7));
    v = uint8_t(v << 1);
    r.zn(v);
    return v;
}
SMBG_RT_INLINE uint8_t lsr(Rt& r, uint8_t v) {
    r.cpu->p = uint8_t((r.cpu->p & ~Cpu::C) | (v & 1));
    v >>= 1;
    r.zn(v);
    return v;
}
SMBG_RT_INLINE uint8_t rol(Rt& r, uint8_t v) {
    const uint8_t c = r.cpu->p & Cpu::C;
    r.cpu->p = uint8_t((r.cpu->p & ~Cpu::C) | (v >> 7));
    v = uint8_t((v << 1) | c);
    r.zn(v);
    return v;
}
SMBG_RT_INLINE uint8_t ror(Rt& r, uint8_t v) {
    const uint8_t c = uint8_t((r.cpu->p & Cpu::C) << 7);
    r.cpu->p = uint8_t((r.cpu->p & ~Cpu::C) | (v & 1));
    v = uint8_t((v >> 1) | c);
    r.zn(v);
    return v;
}

// ---- Straight-line instructions ---------------------------------------------
// Everything except control flow. OPC is the opcode byte; `pc` is the instruction's
// address; b1/b2 are the following two ROM bytes (operands, or the byte implied
// instructions dummy-read). RAM = the code lives in RAM (FDS): operands are read from
// memory at run time, because games may patch their own instructions there.
template <uint8_t OPC, bool RAM = false>
SMBG_RT_INLINE void exec(Rt& r, uint16_t pc, uint8_t b1, uint8_t b2) {
    using namespace nes::op6502;
    constexpr Op op = kOp[OPC];
    constexpr Mode mode = kMode[OPC];
    constexpr Kind kind = kind_of(op);
    Cpu& c = *r.cpu;

    if constexpr (RAM) r.rd(pc);  // (code in RAM: a real fetch)
    else r.known(pc, OPC);

    uint16_t addr = 0, base = 0;
    if constexpr (mode == IMP || mode == ACC) {
        if constexpr (op != PHA && op != PHP && op != PLA && op != PLP) b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
    } else if constexpr (mode == IMM) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        addr = uint16_t(pc + 1);
    } else if constexpr (mode == ZP) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        addr = b1;
    } else if constexpr (mode == ZPX || mode == ZPY) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        r.rd(b1);
        addr = uint8_t(b1 + (mode == ZPX ? c.x : c.y));
    } else if constexpr (mode == ABS) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        b2 = r.operand<RAM>(uint16_t(pc + 2), b2);
        addr = uint16_t(b1 | (b2 << 8));
    } else if constexpr (mode == ABX || mode == ABY) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        b2 = r.operand<RAM>(uint16_t(pc + 2), b2);
        base = uint16_t(b1 | (b2 << 8));
        addr = uint16_t(base + (mode == ABX ? c.x : c.y));
        if (kind != K_READ || ((addr ^ base) & 0xFF00)) r.rd(uint16_t((base & 0xFF00) | (addr & 0xFF)));
    } else if constexpr (mode == IZX) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        r.rd(b1);
        const uint8_t z = uint8_t(b1 + c.x);
        addr = r.rd(z);
        addr = uint16_t(addr | (r.rd(uint8_t(z + 1)) << 8));
    } else if constexpr (mode == IZY) {
        b1 = r.operand<RAM>(uint16_t(pc + 1), b1);
        base = r.rd(b1);
        base = uint16_t(base | (r.rd(uint8_t(b1 + 1)) << 8));
        addr = uint16_t(base + c.y);
        if (kind != K_READ || ((addr ^ base) & 0xFF00)) r.rd(uint16_t((base & 0xFF00) | (addr & 0xFF)));
    }

    if constexpr (kind == K_RMW) {
        uint8_t v;
        if constexpr (mode == ACC) {
            v = c.a;
        } else {
            v = r.rd(addr);
            r.wr(addr, v);
        }
        if constexpr (op == ASL) v = asl(r, v);
        else if constexpr (op == LSR) v = lsr(r, v);
        else if constexpr (op == ROL) v = rol(r, v);
        else if constexpr (op == ROR) v = ror(r, v);
        else if constexpr (op == INC) { v = uint8_t(v + 1); r.zn(v); }
        else if constexpr (op == DEC) { v = uint8_t(v - 1); r.zn(v); }
        else if constexpr (op == SLO) { v = asl(r, v); c.a |= v; r.zn(c.a); }
        else if constexpr (op == RLA) { v = rol(r, v); c.a &= v; r.zn(c.a); }
        else if constexpr (op == SRE) { v = lsr(r, v); c.a ^= v; r.zn(c.a); }
        else if constexpr (op == RRA) { v = ror(r, v); adc(r, v); }
        else if constexpr (op == DCP) { v = uint8_t(v - 1); cmp(r, c.a, v); }
        else if constexpr (op == ISC) { v = uint8_t(v + 1); adc(r, uint8_t(~v)); }
        if constexpr (mode == ACC) c.a = v;
        else r.wr(addr, v);
    } else if constexpr (kind == K_READ) {
        if constexpr (mode != IMP) {
            uint8_t v;
            if constexpr (mode == IMM) v = b1;  // the operand fetch above was the read
            else v = r.rd(addr);
            if constexpr (op == LDA) { c.a = v; r.zn(c.a); }
            else if constexpr (op == LDX) { c.x = v; r.zn(c.x); }
            else if constexpr (op == LDY) { c.y = v; r.zn(c.y); }
            else if constexpr (op == LAX) { c.a = c.x = v; r.zn(c.a); }
            else if constexpr (op == EOR) { c.a ^= v; r.zn(c.a); }
            else if constexpr (op == AND) { c.a &= v; r.zn(c.a); }
            else if constexpr (op == ORA) { c.a |= v; r.zn(c.a); }
            else if constexpr (op == ADC) adc(r, v);
            else if constexpr (op == SBC) adc(r, uint8_t(~v));
            else if constexpr (op == CMP) cmp(r, c.a, v);
            else if constexpr (op == CPX) cmp(r, c.x, v);
            else if constexpr (op == CPY) cmp(r, c.y, v);
            else if constexpr (op == BIT)
                c.p = uint8_t((c.p & ~(Cpu::Z | Cpu::V | Cpu::N)) | ((c.a & v) ? 0 : Cpu::Z) | (v & (Cpu::V | Cpu::N)));
            else if constexpr (op == LAS) { c.a = c.x = c.s = uint8_t(v & c.s); r.zn(c.a); }
            else if constexpr (op == ANC) { c.a &= v; r.zn(c.a); c.p = uint8_t((c.p & ~Cpu::C) | ((c.a & 0x80) ? Cpu::C : 0)); }
            else if constexpr (op == ALR) { c.a &= v; c.a = lsr(r, c.a); }
            else if constexpr (op == ARR) {
                c.a &= v;
                c.a = uint8_t((c.a >> 1) | ((c.p & Cpu::C) << 7));
                r.zn(c.a);
                c.p = uint8_t((c.p & ~(Cpu::C | Cpu::V)) | ((c.a & 0x40) ? Cpu::C : 0) |
                              ((((c.a >> 6) ^ (c.a >> 5)) & 1) ? Cpu::V : 0));
            } else if constexpr (op == AXS) {
                const uint8_t t = uint8_t(c.a & c.x);
                c.p = uint8_t((c.p & ~Cpu::C) | (t >= v ? Cpu::C : 0));
                c.x = uint8_t(t - v);
                r.zn(c.x);
            } else if constexpr (op == XAA) { c.a = uint8_t((c.a | 0xEE) & c.x & v); r.zn(c.a); }
        }
    } else if constexpr (kind == K_WRITE) {
        uint8_t v = 0;
        if constexpr (op == STA) v = c.a;
        else if constexpr (op == STX) v = c.x;
        else if constexpr (op == STY) v = c.y;
        else if constexpr (op == SAX) v = uint8_t(c.a & c.x);
        r.wr(addr, v);
    } else {
        auto unstable_store = [&](uint8_t reg) {
            const uint8_t v = uint8_t(reg & ((base >> 8) + 1));
            uint16_t target = addr;
            if ((base ^ addr) & 0xFF00) target = uint16_t((v << 8) | (addr & 0xFF));
            r.wr(target, v);
        };
        (void)unstable_store;
        if constexpr (op == CLC) c.p &= ~Cpu::C;
        else if constexpr (op == SEC) c.p |= Cpu::C;
        else if constexpr (op == CLI) c.p &= ~Cpu::I;
        else if constexpr (op == SEI) c.p |= Cpu::I;
        else if constexpr (op == CLV) c.p &= ~Cpu::V;
        else if constexpr (op == CLD) c.p &= ~Cpu::D;
        else if constexpr (op == SED) c.p |= Cpu::D;
        else if constexpr (op == TAX) { c.x = c.a; r.zn(c.x); }
        else if constexpr (op == TAY) { c.y = c.a; r.zn(c.y); }
        else if constexpr (op == TXA) { c.a = c.x; r.zn(c.a); }
        else if constexpr (op == TYA) { c.a = c.y; r.zn(c.a); }
        else if constexpr (op == TSX) { c.x = c.s; r.zn(c.x); }
        else if constexpr (op == TXS) c.s = c.x;
        else if constexpr (op == INX) { c.x++; r.zn(c.x); }
        else if constexpr (op == INY) { c.y++; r.zn(c.y); }
        else if constexpr (op == DEX) { c.x--; r.zn(c.x); }
        else if constexpr (op == DEY) { c.y--; r.zn(c.y); }
        else if constexpr (op == PHA) { r.rd(uint16_t(pc + 1)); r.push(c.a); }
        else if constexpr (op == PHP) { r.rd(uint16_t(pc + 1)); r.push(uint8_t(c.p | Cpu::B | Cpu::U)); }
        else if constexpr (op == PLA) { r.rd(uint16_t(pc + 1)); r.rd(uint16_t(0x100 | c.s)); c.a = r.pull(); r.zn(c.a); }
        else if constexpr (op == PLP) { r.rd(uint16_t(pc + 1)); r.rd(uint16_t(0x100 | c.s)); c.p = uint8_t((r.pull() & ~Cpu::B) | Cpu::U); }
        else if constexpr (op == SHA) unstable_store(uint8_t(c.a & c.x));
        else if constexpr (op == SHX) unstable_store(c.x);
        else if constexpr (op == SHY) unstable_store(c.y);
        else if constexpr (op == TAS) { c.s = uint8_t(c.a & c.x); unstable_store(c.s); }
        else static_assert(op != op, "control-flow opcode passed to exec<>");
    }
}

// ---- Control flow -------------------------------------------------------------
// Conditional branch. Returns true if taken.
template <uint8_t OPC>
SMBG_RT_INLINE bool branch(Rt& r, uint16_t pc, uint8_t off) {
    using namespace nes::op6502;
    constexpr Op op = kOp[OPC];
    Cpu& c = *r.cpu;
    r.known(pc, OPC);
    r.known(uint16_t(pc + 1), off);
    bool cond;
    if constexpr (op == BPL) cond = !(c.p & Cpu::N);
    else if constexpr (op == BMI) cond = c.p & Cpu::N;
    else if constexpr (op == BVC) cond = !(c.p & Cpu::V);
    else if constexpr (op == BVS) cond = c.p & Cpu::V;
    else if constexpr (op == BCC) cond = !(c.p & Cpu::C);
    else if constexpr (op == BCS) cond = c.p & Cpu::C;
    else if constexpr (op == BNE) cond = !(c.p & Cpu::Z);
    else cond = c.p & Cpu::Z;  // BEQ
    if (!cond) return false;
    const uint16_t next = uint16_t(pc + 2);
    const uint16_t target = uint16_t(next + int8_t(off));
    if ((target ^ next) & 0xFF00) {
        r.rd(next);
        r.rd(uint16_t((next & 0xFF00) | (target & 0xFF)));
    } else {
        c.branch_irq_quirk();
        r.rd(next);
    }
    return true;
}

SMBG_RT_INLINE void jmp_abs(Rt& r, uint16_t pc, uint8_t lo, uint8_t hi) {
    r.known(pc, 0x4C);
    r.known(uint16_t(pc + 1), lo);
    r.known(uint16_t(pc + 2), hi);
}

// JMP (ind): returns the target (with the real chip's page-wrap bug).
SMBG_RT_INLINE uint16_t jmp_ind(Rt& r, uint16_t pc, uint8_t lo, uint8_t hi) {
    r.known(pc, 0x6C);
    r.known(uint16_t(pc + 1), lo);
    r.known(uint16_t(pc + 2), hi);
    const uint16_t ptr = uint16_t(lo | (hi << 8));
    const uint8_t tl = r.rd(ptr);
    const uint8_t th = r.rd(uint16_t((ptr & 0xFF00) | ((ptr + 1) & 0xFF)));
    return uint16_t(tl | (th << 8));
}

// JSR's bus cycles. The pushed return address is pc+2 (RTS adds 1).
SMBG_RT_INLINE void jsr(Rt& r, uint16_t pc, uint8_t lo, uint8_t hi) {
    r.known(pc, 0x20);
    r.known(uint16_t(pc + 1), lo);
    r.rd(uint16_t(0x100 | r.cpu->s));
    const uint16_t ret = uint16_t(pc + 2);
    r.push(uint8_t(ret >> 8));
    r.push(uint8_t(ret));
    r.known(uint16_t(pc + 2), hi);
    if (r.on_call && uint16_t(hi << 8 | lo) == r.call_watch) r.on_call(r);
}

// After a call returns: true if this frame must keep unwinding (return immediately).
SMBG_RT_INLINE bool after_call(Rt& r, uint16_t expected) {
    if (!r.unwinding) return false;  // (never: calls always end in RTS/RTI)
    if (r.ret_target != expected) return true;
    r.unwinding = false;
    return false;
}

SMBG_RT_INLINE void rts(Rt& r, uint16_t pc, uint8_t b1) {
    r.known(pc, 0x60);
    r.known(uint16_t(pc + 1), b1);
    r.rd(uint16_t(0x100 | r.cpu->s));
    const uint8_t lo = r.pull();
    const uint8_t hi = r.pull();
    const uint16_t to = uint16_t(lo | (hi << 8));
    r.rd(to);
    const uint16_t next = uint16_t(to + 1);
    if (poll(r, next)) return;  // (an interrupt handler went elsewhere: keep that target)
    r.unwinding = true;
    r.ret_target = next;
}

SMBG_RT_INLINE void rti(Rt& r, uint16_t pc, uint8_t b1) {
    r.known(pc, 0x40);
    r.known(uint16_t(pc + 1), b1);
    r.rd(uint16_t(0x100 | r.cpu->s));
    r.cpu->p = uint8_t((r.pull() & ~Cpu::B) | Cpu::U);
    const uint8_t lo = r.pull();
    const uint8_t hi = r.pull();
    const uint16_t next = uint16_t(lo | (hi << 8));
    if (poll(r, next)) return;
    r.unwinding = true;
    r.ret_target = next;
}

// BRK: returns the handler address; the handler returns (RTI) to pc+2.
SMBG_RT_INLINE uint16_t brk(Rt& r, uint16_t pc, uint8_t b1) {
    Cpu& c = *r.cpu;
    r.known(pc, 0x00);
    r.known(uint16_t(pc + 1), b1);
    const uint16_t ret = uint16_t(pc + 2);
    r.push(uint8_t(ret >> 8));
    r.push(uint8_t(ret));
    const uint16_t vec = c.brk_vector();
    r.push(uint8_t(c.p | Cpu::B | Cpu::U));
    c.p |= Cpu::I;
    const uint8_t lo = r.rd(vec);
    const uint8_t hi = r.rd(uint16_t(vec + 1));
    c.suppress_interrupt_poll();
    return uint16_t(lo | (hi << 8));
}

// Code in RAM (FDS) can be patched by the game itself. Before each such instruction the
// compiled code checks - without a bus cycle - that its bytes are still the ones it was
// compiled from; if not, that stretch runs on the interpreter instead (Rt::fallback).
SMBG_RT_INLINE bool patched(Rt& r, uint16_t pc, uint8_t opc, int len, uint8_t b1, uint8_t b2) {
    nes::Mapper* m = r.nes->mapper();
    if (m->cpu_read(pc, 0) != opc) return true;
    if (len >= 2 && m->cpu_read(uint16_t(pc + 1), 0) != b1) return true;
    if (len >= 3 && m->cpu_read(uint16_t(pc + 2), 0) != b2) return true;
    return false;
}

// KIL/JAM: the CPU stops; the machine keeps running (frames still complete).
[[noreturn]] void jam(Rt& r);

}  // namespace smbg::rt
