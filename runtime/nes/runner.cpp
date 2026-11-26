#include "runtime/nes/runner.hpp"

#include <algorithm>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

namespace smbg::rt {

// ---------------------------------------------------------------------------
// Rt out-of-line pieces

void Rt::call(uint16_t addr) {
    if (EntryFn f = lookup ? lookup(addr) : nullptr) {
        f(*this);
    } else {
        fallback(addr);
    }
}

// Code the recompiler didn't know about: run it on the interpreter until it returns
// past where it was entered (RTS/RTI popping above the entry stack depth).
void Rt::fallback(uint16_t addr) {
    ++fallbacks;
    if (on_fallback) on_fallback(*this, addr);
    nes::Cpu& c = *cpu;
    c.pc = addr;
    const uint8_t entry_s = c.s;
    for (;;) {
        // Peek the opcode without a bus cycle (program ROM reads have no side effects).
        const uint8_t op = nes->mapper()->cpu_read(c.pc, 0);
        const bool returns = op == 0x60 || op == 0x40;
        c.step();  // one instruction, plus any interrupt sequence it triggers
        check_frame();
        if (returns && int8_t(c.s - entry_s) > 0) {
            unwinding = true;
            ret_target = c.pc;
            return;
        }
    }
}

void jam(Rt& r) {
    for (;;) {
        r.rd(0xFFFF);
        r.check_frame();
    }
}

// ---------------------------------------------------------------------------
// Runner

Runner::~Runner() {
    if (game_fiber_) DeleteFiber(game_fiber_);
}

void Runner::attach(nes::Nes* nes, const Module& module) {
    rt_ = Rt{};
    rt_.nes = nes;
    rt_.cpu = &nes->cpu();
    rt_.lookup = module.lookup;
    rt_.yield = &Runner::on_yield;
    rt_.on_fallback = &Runner::on_fallback;
    rt_.host = this;
    start_pc_ = nes->cpu().pc;  // reset vector target
    if (game_fiber_) DeleteFiber(game_fiber_);
    game_fiber_ = CreateFiber(1 << 20, reinterpret_cast<LPFIBER_START_ROUTINE>(&Runner::fiber_main), this);
}

void Runner::reset() {
    nes::Nes* nes = rt_.nes;
    nes->reset();  // runs the CPU's 7-cycle reset sequence and loads the reset vector
    rt_.unwinding = false;
    start_pc_ = nes->cpu().pc;
    if (game_fiber_) DeleteFiber(game_fiber_);  // drop the abandoned call stack
    game_fiber_ = CreateFiber(1 << 20, reinterpret_cast<LPFIBER_START_ROUTINE>(&Runner::fiber_main), this);
}

void Runner::run_frame() {
    host_fiber_ = IsThreadAFiber() ? GetCurrentFiber() : ConvertThreadToFiber(nullptr);
    SwitchToFiber(game_fiber_);
}

void Runner::on_yield(Rt& r) {
    auto* self = static_cast<Runner*>(r.host);
    SwitchToFiber(self->host_fiber_);
}

void Runner::on_fallback(Rt& r, uint16_t addr) {
    auto* self = static_cast<Runner*>(r.host);
    auto& v = self->fallback_addrs_;
    if (std::find(v.begin(), v.end(), addr) == v.end()) v.push_back(addr);
}

void Runner::fiber_main(void* p) {
    auto* self = static_cast<Runner*>(p);
    Rt& r = self->rt_;
    // Trampoline: if control unwinds past the outermost frame (a return address that no
    // C frame expects), just continue executing at that address.
    uint16_t pc = self->start_pc_;
    for (;;) {
        r.call(pc);
        pc = r.ret_target;
        r.unwinding = false;
    }
}

}  // namespace smbg::rt
