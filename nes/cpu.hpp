#pragma once
#include <cstdint>

namespace smbg::nes {

class Nes;

// Ricoh 2A03 CPU core (6502 without decimal mode).
// Every bus access is exactly one CPU cycle; the bus (Nes) advances the PPU,
// APU and mapper on each one, so timing falls out of the access pattern.
// Dummy reads/writes are performed like the real chip.
class Cpu {
public:
    enum Flag : uint8_t { C = 0x01, Z = 0x02, I = 0x04, D = 0x08, B = 0x10, U = 0x20, V = 0x40, N = 0x80 };

    void attach(Nes* bus) { bus_ = bus; }
    void power();
    void reset();
    void step();  // one instruction, then any pending interrupt

    // Called by the bus at the end of every CPU cycle (interrupt line sampling).
    void end_cycle(bool nmi_line, bool irq_line) {
        prev_need_nmi_ = need_nmi_;
        if (nmi_line && !nmi_prev_line_) need_nmi_ = true;
        nmi_prev_line_ = nmi_line;
        prev_run_irq_ = run_irq_;
        run_irq_ = irq_line && !(p & I);
    }

    bool jammed() const { return jammed_; }

    // ---- Used by recompiled code (runtime/nes), so it shares this exact logic ----
    // An NMI/IRQ is due at this instruction boundary.
    bool interrupt_due() const { return prev_need_nmi_ || prev_run_irq_; }
    // Runs the 7-cycle interrupt sequence pushing `return_pc`; returns the handler address.
    uint16_t take_interrupt(uint16_t return_pc) {
        pc = return_pc;
        interrupt();
        return pc;
    }
    // A taken branch without a page cross ignores an IRQ raised during its last cycle.
    void branch_irq_quirk() {
        if (run_irq_ && !prev_run_irq_) run_irq_ = false;
    }
    // BRK's vector (an NMI arriving during BRK hijacks it). Clears the NMI if taken.
    uint16_t brk_vector() {
        if (need_nmi_) {
            need_nmi_ = false;
            return 0xFFFA;
        }
        return 0xFFFE;
    }
    void suppress_interrupt_poll() {
        prev_need_nmi_ = false;
        prev_run_irq_ = false;
    }

    // Registers (public for debuggers, tests and save states)
    uint16_t pc = 0;
    uint8_t a = 0, x = 0, y = 0, s = 0xFD, p = 0x24;

    // Optional instruction-fetch hook (coverage logging for the recompiler).
    void (*on_exec)(void* ctx, uint16_t pc) = nullptr;
    void* on_exec_ctx = nullptr;

private:
    uint8_t rd(uint16_t a);
    void wr(uint16_t a, uint8_t v);
    uint8_t fetch() { return rd(pc++); }
    void push(uint8_t v) { wr(0x100 | s--, v); }
    uint8_t pull() { return rd(0x100 | ++s); }
    void set_zn(uint8_t v) { p = uint8_t((p & ~(Z | N)) | (v ? 0 : Z) | (v & N)); }

    void interrupt();  // NMI or IRQ sequence
    void execute(uint8_t op);

    // ALU helpers
    void adc(uint8_t v);
    void cmp(uint8_t r, uint8_t v);
    uint8_t asl(uint8_t v);
    uint8_t lsr(uint8_t v);
    uint8_t rol(uint8_t v);
    uint8_t ror(uint8_t v);
    void branch(bool cond);

    Nes* bus_ = nullptr;
    bool need_nmi_ = false, prev_need_nmi_ = false, nmi_prev_line_ = false;
    bool run_irq_ = false, prev_run_irq_ = false;
    bool jammed_ = false;
};

}  // namespace smbg::nes
