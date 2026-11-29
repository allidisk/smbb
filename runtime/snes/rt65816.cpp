#include "runtime/snes/rt65816.hpp"
#include "runtime/snes/runner.hpp"

namespace smbg::rt816 {

Rt g_rt;

void dispatch(Rt& rt) {
    if (Fn f = rt.module ? rt.module->lookup(rt.key_now()) : nullptr) {
        [[clang::musttail]] return f(rt);
    }
    rt.fallback();
}

bool Rt::service() {
    const uint32_t expect = uint32_t(c->r.pc.d);
    for (;;) {
        const int k = c->smbgService();
        if (k == 0) return false;
        if (k != 1) continue;
        // Entered an NMI/IRQ handler. Before its first instruction, CPU::main() runs once
        // more: that clears the pending flag (which changes the timing of an instruction
        // like SEI) or takes another interrupt first. Do the same, then run the handler;
        // its RTI should come back to `expect`.
        if (service()) {
            if (ret_target != expect) return true;
            unwinding = false;
            continue;
        }
        if (on_fallback && !(module && module->lookup(key_now()))) on_fallback(*this, key_now());
        dispatch(*this);
        if (unwinding) {
            if (ret_target != expect) return true;
            unwinding = false;
        }
    }
}

// Is pc in ROM? (LoROM: $8000-$FFFF of banks other than $7E/$7F.) Code anywhere else
// lives in RAM and only exists once the game has written it.
static bool in_rom(uint32_t pc) { return (pc & 0x8000) && ((pc >> 16) & 0x7F) < 0x7E; }

void Rt::fallback() {
    if (in_rom(uint32_t(c->r.pc.d))) ++fallbacks;
    else ++ram_runs;
    if (on_fallback) on_fallback(*this, key_now());
    interpret();
}

// Unknown code: bsnes's own interpreter, one instruction at a time, with the same
// interrupt handling as CPU::main(), until a return pops above the entry stack depth.
namespace {
// Instruction hooks (set_pc_hooks): here, not in Rt, so the generated code needn't change.
std::vector<uint32_t> g_hook_pcs;
PcHook g_hook_fn = nullptr;
void* g_hook_ctx = nullptr;
std::vector<uint32_t> g_wide_pcs;
PcHook g_wide_fn = nullptr;
}  // namespace

void Rt::note_pc(uint32_t pc) {
    if (tracing) trace_pc(pc);
    for (uint32_t a : g_hook_pcs)
        if (a == pc) {
            g_hook_fn(g_hook_ctx, pc);
            break;
        }
    for (uint32_t a : g_wide_pcs)
        if (a == pc) {
            g_wide_fn(nullptr, pc);
            break;
        }
    if (wait_loop.empty()) return;
    bool idle = false;
    for (uint32_t a : wait_loop) idle |= a == pc;
    c->smbgIdle = idle;
    if (idle) c->smbgSinceIdle = 0;
}

void Rt::interpret() {
    const uint16_t entry_s = uint16_t(c->r.s.w);
    for (;;) {
        while (int k = c->smbgService()) {
            if (k == 1 && on_fallback) on_fallback(*this, key_now());
        }
        const uint8_t op = c->readDisassembler(uint32_t(c->r.pc.d));  // peek: no bus cycle
        if (watching) note_pc(uint32_t(c->r.pc.d));
        c->instruction();
        switch (op) {
            case 0x60: case 0x6B: case 0x40:  // RTS RTL RTI
                if (int16_t(uint16_t(c->r.s.w) - entry_s) > 0) {
                    // Back to compiled code: take a pending interrupt at this boundary first,
                    // exactly like SMBG_RETURN (compiled code doesn't poll on arrival).
                    if (!(c->interruptPending() && service())) {
                        unwinding = true;
                        ret_target = uint32_t(c->r.pc.d);
                    }
                    return;
                }
                break;
            // Where these lead are places compiled code dispatches to: log them, so one
            // run discovers whole chains of entry points for the recompiler.
            case 0x6C: case 0x7C: case 0xDC:  // JMP (a)  JMP (a,x)  JML [a]
            case 0xFC:                        // JSR (a,x)
            case 0x28: case 0xFB:             // PLP  XCE (flags known only at run time)
                if (on_fallback) on_fallback(*this, key_now());
                break;
            default: break;
        }
    }
}

void hook_main() {
    Rt& rt = g_rt;
    rt.c = &SuperFamicom::cpu;
    rt.unwinding = false;
    for (;;) {
        while (rt.c->smbgService()) {}  // reset entry, WAI/STP, interrupts at the top level
        dispatch(rt);
        // Returned (or unwound) past every C frame: just continue at the new PC.
        rt.unwinding = false;
    }
}

}  // namespace smbg::rt816

// ---- runner.hpp ------------------------------------------------------------------
#include <algorithm>

#include "runtime/snes/runner.hpp"

namespace smbg::rt816 {
namespace {
std::vector<uint32_t> g_missing;
void log_missing(Rt&, uint32_t k) {
    if (std::find(g_missing.begin(), g_missing.end(), k) == g_missing.end()) g_missing.push_back(k);
}
bool g_tracing = false;
std::vector<uint32_t> g_wait_loop;
void update_watching();
std::vector<uint32_t>* g_stream = nullptr;
void (*g_ref_fn)(uint32_t, void*) = nullptr;
void* g_ref_ctx = nullptr;
void ref_trace() {
    const auto& r = SuperFamicom::cpu.r;
    g_ref_fn(make_key(uint32_t(r.pc.d), r.e, r.p.m, r.p.x), g_ref_ctx);
}
}  // namespace

uint32_t beam_position() { return uint32_t(SuperFamicom::cpu.vcounter()) << 16 | uint32_t(SuperFamicom::cpu.hcounter()); }

int module_functions(const Module& m) { return m.lookup ? m.function_count : 0; }

RtState rt_state() { return RtState{g_rt.unwinding, g_rt.ret_target}; }
void set_rt_state(const RtState& s) {
    g_rt.unwinding = s.unwinding;
    g_rt.ret_target = s.ret_target;
}

void install(const Module* m) {
    // (Uninstalling keeps the statistics, so tools can read them after the game unloads.)
    if (m) {
        const uint64_t fb = g_rt.fallbacks, rr = g_rt.ram_runs;
        g_rt = Rt{};
        g_rt.fallbacks = fb;
        g_rt.ram_runs = rr;
        g_rt.module = m;
        g_rt.c = &SuperFamicom::cpu;
        g_rt.on_fallback = &log_missing;
        g_rt.tracing = g_tracing;
        g_rt.stream = g_stream;
        g_rt.wait_loop = g_wait_loop;
        update_watching();
    }
    SuperFamicom::CPU::smbgHook = m ? &hook_main : nullptr;
}
bool installed() { return SuperFamicom::CPU::smbgHook != nullptr; }

uint64_t fallbacks() { return g_rt.fallbacks; }
uint64_t ram_runs() { return g_rt.ram_runs; }
const std::vector<uint32_t>& missing_entries() { return g_missing; }
void clear_stats() {
    g_rt.fallbacks = 0;
    g_rt.ram_runs = 0;
    g_missing.clear();
}

void set_tracing(bool on, std::vector<uint32_t>* stream) {
    g_rt.tracing = g_tracing = on;
    g_rt.stream = g_stream = stream;
    update_watching();
}

void set_no_slowdown(bool on, const std::vector<uint32_t>& wait_loop) {
    auto& c = SuperFamicom::cpu;
    if (wait_loop != g_wait_loop) c.smbgLagFrames = 0;
    g_rt.wait_loop = g_wait_loop = wait_loop;
    update_watching();
    c.smbgWatchWait = !wait_loop.empty();
    c.smbgHoldOn = on && c.smbgWatchWait;
    c.smbgHold = c.smbgIdle = false;
    c.smbgHoldLeft = 0;
    c.smbgSinceIdle = 99;
}
bool no_slowdown() { return SuperFamicom::cpu.smbgHoldOn; }

namespace {
void update_watching() { g_rt.watching = g_tracing || !g_wait_loop.empty() || !g_hook_pcs.empty() || !g_wide_pcs.empty(); }
}  // namespace

void set_pc_hooks(std::vector<uint32_t> pcs, PcHook fn, void* ctx) {
    g_hook_pcs = fn ? std::move(pcs) : std::vector<uint32_t>{};
    g_hook_fn = fn;
    g_hook_ctx = ctx;
    update_watching();
}
void set_wide_hooks(std::vector<uint32_t> pcs, PcHook fn) {
    g_wide_pcs = fn ? std::move(pcs) : std::vector<uint32_t>{};
    g_wide_fn = fn;
    update_watching();
}
uint16_t& cpu_a() { return SuperFamicom::cpu.r.a.w; }
uint16_t& cpu_x() { return SuperFamicom::cpu.r.x.w; }
uint16_t& cpu_y() { return SuperFamicom::cpu.r.y.w; }
uint8_t* wram() { return SuperFamicom::cpu.wram; }
uint8_t peek(uint32_t addr) { return uint8_t(SuperFamicom::cpu.readDisassembler(addr)); }
uint64_t lag_frames() { return SuperFamicom::cpu.smbgLagFrames; }
std::vector<uint32_t> last_trace() {
    std::vector<uint32_t> v;
    for (int i = 0; i < 256; ++i) v.push_back(g_rt.trace[uint8_t(g_rt.trace_pos + i)]);
    return v;
}

void set_reference_tracer(void (*fn)(uint32_t, void*), void* ctx) {
    g_ref_fn = fn;
    g_ref_ctx = ctx;
    SuperFamicom::CPU::smbgTrace = fn ? &ref_trace : nullptr;
}

}  // namespace smbg::rt816

// ---- Jukebox: a music-only CPU program ---------------------------------------------
namespace smbg::rt816 {
namespace {
uint32_t g_music_upload = 0;
uint8_t g_music_song = 0;

// Runs on bsnes's CPU coroutine in place of the game: optionally uploads a music bank with
// the game's own routine (called like a JSR, run on bsnes's interpreter with interrupts
// left alone), asks the SPC700 for the song on APU port 2, then idles while it plays.
void music_main() {
    auto& c = SuperFamicom::cpu;
    if (g_music_upload) {
        c.r.e = false;
        c.r.p.m = c.r.p.x = true;  // the routines start with 8-bit A/X/Y
        c.r.d = 0;
        c.r.b = 0;
        c.r.s = 0x01FF;
        c.write(0x01FF, 0xFF);  // return address $FFFF: RTS lands on $0000 (never code)
        c.write(0x01FE, 0xFF);
        c.r.s = 0x01FD;
        c.r.pc.d = g_music_upload;
        for (int i = 0; i < 20'000'000 && c.r.pc.d != 0x000000; ++i) c.instruction();
    }
    // The sound driver only reacts to a *new* number: clear the port for a couple of frames
    // first (the title theme, song 1 of its bank, is what was playing at the snapshot).
    c.write(0x2142, 0x00);
    for (int i = 0; i < 120'000; ++i) c.idle();
    c.write(0x2142, g_music_song);
    for (;;) c.idle();
}
}  // namespace

void install_music_hook(uint32_t upload_routine, uint8_t song) {
    g_music_upload = upload_routine;
    g_music_song = song;
    SuperFamicom::CPU::smbgHook = &music_main;
}
}  // namespace smbg::rt816
