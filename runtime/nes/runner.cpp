#include "runtime/nes/runner.hpp"

#include <algorithm>

#include <cstring>

#include "libco.h"

namespace smbg::rt {

// ---------------------------------------------------------------------------
// Rt out-of-line pieces

void Rt::call(uint16_t addr) {
    // Banked games: what's at `addr` depends on the bank mapped there right now.
    nes::Mapper* m = nes->mapper();
    if (EntryFn f = lookup ? lookup(addr, m->prg_offset(addr), m->work_ram()) : nullptr) {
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
    interpret(addr);
}

void Rt::run_patched(uint16_t addr) {
    ++patched_runs;
    interpret(addr);
}

void Rt::interpret(uint16_t addr) {
    nes::Cpu& c = *cpu;
    c.pc = addr;
    const uint8_t entry_s = c.s;
    for (;;) {
        // Peek the opcode without a bus cycle (program ROM reads have no side effects).
        const uint8_t op = nes->mapper()->cpu_read(c.pc, 0);
        const bool returns = op == 0x60 || op == 0x40;
        const bool indirect = returns || op == 0x6C;
        // A call to the watched routine (the sound split's) counts here too, as in rt::jsr.
        if (op == 0x20 && on_call &&
            uint16_t(nes->mapper()->cpu_read(uint16_t(c.pc + 1), 0) | nes->mapper()->cpu_read(uint16_t(c.pc + 2), 0) << 8) == call_watch)
            on_call(*this);
        c.step();  // one instruction, plus any interrupt sequence it triggers
        if (nes->watch_wait_) nes->note_pc(c.pc);
        // Where RTS/RTI/JMP (ind) lead are places compiled code would have to dispatch to:
        // log them too, so one run discovers a whole chain of them for the recompiler.
        if (indirect && on_fallback) on_fallback(*this, c.pc);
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

namespace {
Runner* g_current = nullptr;  // the runner whose coroutine is starting (libco entry has no argument)
// amd64 libco keeps the saved registers at the start of the block (stack pointer first).
constexpr size_t kHead = 256;
}  // namespace

Runner::~Runner() = default;

void Runner::new_coroutine() {
    if (!block_) block_ = std::make_unique<uint8_t[]>(kStack);
    g_current = this;
    game_ = co_derive(block_.get(), unsigned(kStack), &Runner::fiber_main);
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
    new_coroutine();
}

void Runner::reset() {
    nes::Nes* nes = rt_.nes;
    nes->reset();  // runs the CPU's 7-cycle reset sequence and loads the reset vector
    rt_.unwinding = false;
    start_pc_ = nes->cpu().pc;
    new_coroutine();  // drop the abandoned call stack
}

void Runner::run_frame() {
    host_ = co_active();
    g_current = this;
    co_switch(game_);
}

void Runner::on_yield(Rt& r) {
    auto* self = static_cast<Runner*>(r.host);
    co_switch(self->host_);
}

Runner::Snapshot Runner::save() const {
    Snapshot s;
    s.rt = rt_;
    s.start_pc = start_pc_;
    s.head.assign(block_.get(), block_.get() + kHead);
    // The parked coroutine's stack pointer is the first saved register: copy from just
    // below it (red zone / alignment slack) to the top of the block.
    uint64_t sp = 0;
    std::memcpy(&sp, block_.get(), sizeof sp);
    const uintptr_t base = reinterpret_cast<uintptr_t>(block_.get());
    size_t at = (sp > base + kHead + 256 && sp < base + kStack) ? size_t(sp - base) - 256 : kHead;
    s.stack_at = at;
    s.stack.assign(block_.get() + at, block_.get() + kStack);
    return s;
}

void Runner::load(const Snapshot& s) {
    rt_ = s.rt;
    start_pc_ = s.start_pc;
    std::memcpy(block_.get(), s.head.data(), s.head.size());
    std::memcpy(block_.get() + s.stack_at, s.stack.data(), s.stack.size());
    game_ = block_.get();  // the handle is the block
}

void Runner::on_fallback(Rt& r, uint16_t addr) {
    auto* self = static_cast<Runner*>(r.host);
    auto& v = self->fallback_addrs_;
    if (std::find(v.begin(), v.end(), addr) == v.end()) v.push_back(addr);
    const int32_t off = r.nes->mapper()->prg_offset(addr);
    FallbackSite site{addr, off, {}};
    for (int i = 0; i < 8; ++i) site.sig[i] = r.nes->mapper()->cpu_read(uint16_t(addr + i), 0);  // no side effects in RAM/ROM
    auto& f = self->fallback_sites_;
    if (std::find(f.begin(), f.end(), site) == f.end()) f.push_back(site);
}

void Runner::fiber_main() {
    Runner* self = g_current;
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
