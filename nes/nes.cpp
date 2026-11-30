#include "nes/nes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace smbg::nes {

Nes::Nes() { cpu_.attach(this); }

bool Nes::load(CartInfo cart, std::string* error) {
    mapper_ = make_mapper(std::move(cart), error);
    if (!mapper_) return false;
    mapper_->ppu_dots = ppu_.total_dots_ptr();
    mapper_->cpu_cycles = &cycles_;
    ppu_.attach(mapper_.get());
    return true;
}

void Nes::power() {
    // Typical power-on RAM pattern; games must not depend on it, but some peek.
    for (size_t i = 0; i < ram_.size(); ++i) ram_[i] = (i & 4) ? 0xFF : 0x00;
    open_bus_ = 0;
    master_ = ppu_clock_ = 0;
    strobe_ = false;
    shift_[0] = shift_[1] = 0;
    mapper_->power();
    ppu_.power();
    apu_.power();
    cpu_.power();
}

void Nes::reset() {
    mapper_->reset();
    ppu_.reset();
    apu_.reset();
    cpu_.reset();
}

std::unique_ptr<Nes::Snapshot> Nes::save_state(bool picture) const {
    auto s = std::make_unique<Snapshot>();
    s->cpu = cpu_;
    s->ppu = ppu_;
    if (!picture) s->ppu.drop_frame();
    s->apu = apu_;
    s->apu.samples().clear();
    s->mapper = mapper_->clone();
    s->ram = ram_;
    s->open_bus = open_bus_;
    s->cycles = cycles_;
    s->master = master_;
    s->ppu_clock = ppu_clock_;
    for (int i = 0; i < 2; ++i) {
        s->buttons[i] = buttons_[i];
        s->shift[i] = shift_[i];
    }
    s->strobe = strobe_;
    s->in_dma = in_dma_;
    s->oam_dma_pending = oam_dma_pending_;
    s->oam_dma_page = oam_dma_page_;
    s->hold = hold_;
    return s;
}

void Nes::load_state(const Snapshot& s) {
    cpu_ = s.cpu;
    ppu_.load_from(s.ppu);
    apu_ = s.apu;
    mapper_ = s.mapper->clone();
    // Re-point the copies at this machine's live parts.
    cpu_.attach(this);
    mapper_->ppu_dots = ppu_.total_dots_ptr();
    mapper_->cpu_cycles = &cycles_;
    ppu_.attach(mapper_.get());
    ram_ = s.ram;
    open_bus_ = s.open_bus;
    cycles_ = s.cycles;
    master_ = s.master;
    ppu_clock_ = s.ppu_clock;
    for (int i = 0; i < 2; ++i) {
        buttons_[i] = s.buttons[i];
        shift_[i] = s.shift[i];
    }
    strobe_ = s.strobe;
    in_dma_ = s.in_dma;
    oam_dma_pending_ = s.oam_dma_pending;
    oam_dma_page_ = s.oam_dma_page;
    hold_ = s.hold;
}

void Nes::take_mapper(const Mapper& m) {
    mapper_ = m.clone();
    mapper_->ppu_dots = ppu_.total_dots_ptr();
    mapper_->cpu_cycles = &cycles_;
    ppu_.attach(mapper_.get());
}

void Nes::run_frame() {
    // Safety bound: a frame is ~29780 CPU cycles; stop after ~4 frames' worth regardless.
    const uint64_t limit = cycles_ + 120000;
    while (!ppu_.take_frame_ready() && cycles_ < limit) cpu_.step();
}

// ---------------------------------------------------------------------------

void Nes::set_no_slowdown(bool on, const std::vector<uint16_t>& wait_loop) {
    watch_lag_ = !wait_loop.empty();
    bool any = false;
    for (const Hooks& k : hooks_) any |= !k.pcs.empty();
    watch_pc_ = watch_lag_ || any;
    hold_enabled_ = on && watch_lag_;
    if (wait_loop != wait_loop_) {
        wait_loop_ = wait_loop;
        lag_frames_ = held_cycles_ = 0;
    }
    mark_pcs();
    hold_ = {};
}

void Nes::set_pc_hooks(int set, std::vector<uint16_t> pcs, PcHook fn, void* ctx) {
    Hooks& h = hooks_[set];
    h.pcs = fn ? std::move(pcs) : std::vector<uint16_t>{};
    h.fn = fn;
    h.ctx = ctx;
    bool any = false;
    for (const Hooks& k : hooks_) any |= !k.pcs.empty();
    watch_pc_ = watch_lag_ || any;
    mark_pcs();
}

void Nes::mark_pcs() {
    std::fill(pc_bits_.begin(), pc_bits_.end(), uint8_t(0));
    for (int set = 0; set < kHookSets; ++set)
        for (uint16_t a : hooks_[set].pcs) pc_bits_[a] |= uint8_t(1 << set);
    for (uint16_t a : wait_loop_) pc_bits_[a] |= 0x80;
}

void Nes::note_pc(uint16_t pc) {
    const uint8_t bits = pc_bits_[pc];
    if (bits & 0x7F)
        for (int set = 0; set < kHookSets; ++set)
            if (bits >> set & 1) hooks_[set].fn(hooks_[set].ctx, *this, pc);
    if (!watch_lag_) return;
    const bool idle = (bits & 0x80) != 0;
    hold_.idle = idle;
    last_pc_ = pc;
    if (idle) hold_.frames_since_idle = 0;
}

void Nes::run_ppu() {
    if (audio_only) {
        ppu_clock_ = master_;
        return;
    }
    while (ppu_clock_ + 4 + uint64_t(ppu_offset) <= master_) {
        if (watch_lag_ && ppu_.scanline() == 241 && ppu_.dot() == 1) {
            // Vertical blank is next. A game that reached its wait loop recently but isn't in it
            // now would lag this frame: everything but the CPU waits for it (begin_cycle).
            if (!hold_.done) {
                hold_.done = true;
                if (++hold_.frames_since_idle <= 2 && !hold_.idle) {
                    if (!hold_enabled_) {
                        ++lag_frames_;
                    } else {
                        hold_.active = true;
                        hold_.left = 2 * 29781;  // at most two frames' worth
                        return;
                    }
                }
            }
        } else {
            hold_.done = false;
        }
        ppu_.step();
        ppu_clock_ += 4;
    }
}

void Nes::begin_cycle(bool read) {
    if (hold_.active) {
        if (hold_.idle || --hold_.left <= 0) {
            hold_.active = false;  // the game is ready (or out of time): on with the frame
            if (!hold_.idle) {
                ++lag_frames_;
                if (std::getenv("SMBG_LAG_DEBUG")) std::fprintf(stderr, "lag: hold ran out at frame %llu, pc %04X\n", (unsigned long long)ppu_.frame_count(), last_pc_);
            }
        } else {
            ++held_cycles_;
            return;  // only the CPU runs
        }
    }
    master_ += read ? 5 : 7;
    run_ppu();
    ++cycles_;
    mapper_->cpu_cycle();
    apu_.step(mapper_->expansion_audio());
}

void Nes::end_cycle(bool read) {
    if (hold_.active) {
        cpu_.end_cycle(ppu_.nmi_line(), apu_.irq() || mapper_->irq());
        return;
    }
    master_ += read ? 7 : 5;
    run_ppu();
    cpu_.end_cycle(ppu_.nmi_line(), apu_.irq() || mapper_->irq());
}

uint8_t Nes::read_raw(uint16_t addr) {
    if (addr < 0x2000) return ram_[addr & 0x7FF];
    if (addr < 0x4000) return ppu_.read_reg(addr);
    if (addr < 0x4020) {
        switch (addr) {
            case 0x4015: return uint8_t(apu_.read_status() | (open_bus_ & 0x20));
            case 0x4016:
            case 0x4017: {
                const int port = addr & 1;
                uint8_t bit;
                if (strobe_) {
                    bit = buttons_[port] & 1;
                } else {
                    bit = shift_[port] & 1;
                    shift_[port] = uint8_t((shift_[port] >> 1) | 0x80);  // reads 1 after 8 bits
                }
                return uint8_t((open_bus_ & 0xE0) | bit);
            }
            default: return open_bus_;
        }
    }
    return mapper_->cpu_read(addr, open_bus_);
}

void Nes::dma_before_read(uint16_t addr) {
    if (oam_dma_pending_ && !in_dma_) oam_dma(addr);  // sprite DMA halts the CPU on its next read
    if (!in_dma_ && apu_.dmc_wants_byte()) {
        // DMC DMA: the CPU is halted; on the halt/alignment cycles it repeats its read
        // (that's the real controller/$2007 double-read bug), then the sample byte is fetched.
        in_dma_ = true;
        for (int i = 0; i < 3; ++i) {
            begin_cycle(true);
            read_raw(addr);
            end_cycle(true);
        }
        begin_cycle(true);
        const uint8_t sample = read_raw(apu_.dmc_address());
        apu_.dmc_deliver(sample);
        end_cycle(true);
        in_dma_ = false;
    }
}

uint8_t Nes::cpu_read(uint16_t addr) {
    dma_before_read(addr);
    begin_cycle(true);
    const uint8_t v = read_raw(addr);
    open_bus_ = v;
    end_cycle(true);
    return v;
}

void Nes::cpu_fetch_known(uint16_t addr, uint8_t v) {
    // Same cycle as cpu_read(addr) of program ROM (which has no read side effects),
    // but the value is already known to the caller.
    dma_before_read(addr);
    begin_cycle(true);
    open_bus_ = v;
    end_cycle(true);
}

void Nes::cpu_write(uint16_t addr, uint8_t v) {
    if (write_fn_ && addr >= write_lo_ && addr <= write_hi_) write_fn_(write_ctx_, *this, addr, v);
    if (on_watch && int32_t(addr) >= watch_addr && int32_t(addr) <= std::max(watch_addr, watch_end))
        on_watch(on_watch_ctx, addr, v);
    begin_cycle(false);
    open_bus_ = v;
    if (addr < 0x2000) {
        ram_[addr & 0x7FF] = v;
    } else if (addr < 0x4000) {
        ppu_.write_reg(addr, v);
    } else if (addr < 0x4020) {
        if (addr == 0x4016) {
            const bool was = strobe_;
            strobe_ = v & 1;
            if (strobe_ || was) {
                shift_[0] = buttons_[0];
                shift_[1] = buttons_[1];
            }
        } else if (addr <= 0x4017 && addr != 0x4014) {
            apu_.write(addr, v);
        }
    } else {
        mapper_->cpu_write(addr, v);
    }
    end_cycle(false);
    if (addr == 0x4014) {
        oam_dma_page_ = v;
        oam_dma_pending_ = true;
    }
}

void Nes::oam_dma(uint16_t halted_addr) {
    oam_dma_pending_ = false;
    in_dma_ = true;
    const uint8_t page = oam_dma_page_;
    auto idle = [&]() {
        begin_cycle(true);
        read_raw(halted_addr);  // the halted CPU keeps repeating its read
        end_cycle(true);
    };
    idle();                  // halt
    if (cycles_ & 1) idle();  // alignment: reads happen on "get" cycles
    for (int i = 0; i < 256; ++i) {
        begin_cycle(true);
        const uint8_t v = read_raw(uint16_t((page << 8) | i));
        end_cycle(true);
        begin_cycle(false);
        ppu_.write_reg(0x2004, v);
        end_cycle(false);
    }
    in_dma_ = false;
}

// ---------------------------------------------------------------------------

void Nes::frame_rgba(uint32_t* out) const {
    const auto& pal = palette_rgba();
    const uint16_t* f = ppu_.frame();
    for (int i = 0; i < Ppu::kWidth * Ppu::kHeight; ++i) out[i] = pal[f[i] & 0x1FF];
}

const std::array<uint32_t, 512>& palette_rgba() {
    // Generated from a model of the 2C02's composite signal (after Bisqwit's well-known
    // NTSC palette generator), including color emphasis.
    static const std::array<uint32_t, 512> table = [] {
        std::array<uint32_t, 512> t{};
        constexpr float kBlack = 0.518f, kWhite = 1.962f, kAtten = 0.746f;
        constexpr float kLevels[8] = {0.350f, 0.518f, 0.962f, 1.550f, 1.094f, 1.506f, 1.962f, 1.962f};
        for (int px = 0; px < 512; ++px) {
            const int color = px & 0x0F, level = (color < 0x0E) ? (px >> 4) & 3 : 1, emph = px >> 6;
            const float lo = kLevels[level + 4 * (color == 0x0)];
            const float hi = kLevels[level + 4 * (color < 0x0D)];
            float y = 0, i = 0, q = 0;
            auto in_phase = [&](int c, int p) { return (c + p + 8) % 12 < 6; };
            for (int p = 0; p < 12; ++p) {
                float spot = in_phase(color, p) ? hi : lo;
                if (((emph & 1) && in_phase(0, p)) || ((emph & 2) && in_phase(4, p)) || ((emph & 4) && in_phase(8, p)))
                    spot *= kAtten;
                const float v = (spot - kBlack) / (kWhite - kBlack);
                y += v / 12.0f;
                i += v * std::cos(3.14159265f * float(p) / 6.0f) / 12.0f;
                q += v * std::sin(3.14159265f * float(p) / 6.0f) / 12.0f;
            }
            auto gamma = [](float f) { return f <= 0 ? 0.0f : std::pow(f, 2.2f / 1.8f); };
            auto to8 = [&](float f) { return uint32_t(std::clamp(gamma(f) * 255.0f, 0.0f, 255.0f)); };
            const uint32_t r = to8(y + 0.946882f * i + 0.623557f * q);
            const uint32_t g = to8(y - 0.274788f * i - 0.635691f * q);
            const uint32_t b = to8(y - 1.108545f * i + 1.709007f * q);
            t[size_t(px)] = 0xFF000000u | (b << 16) | (g << 8) | r;
        }
        return t;
    }();
    return table;
}

}  // namespace smbg::nes
