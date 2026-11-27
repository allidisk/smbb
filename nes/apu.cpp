#include <cstdlib>
#include <string>
#include "nes/apu.hpp"

#include <cmath>

namespace smbg::nes {
namespace {

constexpr uint8_t kLength[32] = {10, 254, 20, 2,  40, 4,  80, 6,  160, 8,  60, 10, 14, 12, 26, 14,
                                 12, 16,  24, 18, 48, 20, 96, 22, 192, 24, 72, 26, 16, 28, 32, 30};
constexpr uint8_t kDuty[4][8] = {
    {0, 1, 0, 0, 0, 0, 0, 0}, {0, 1, 1, 0, 0, 0, 0, 0}, {0, 1, 1, 1, 1, 0, 0, 0}, {1, 0, 0, 1, 1, 1, 1, 1}};
constexpr uint8_t kTriangle[32] = {15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0,
                                   0,  1,  2,  3,  4,  5,  6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
constexpr uint16_t kNoisePeriod[16] = {4, 8, 16, 32, 64, 96, 128, 160, 202, 254, 380, 508, 762, 1016, 2034, 4068};
constexpr uint16_t kDmcRate[16] = {428, 380, 340, 320, 286, 254, 226, 214, 190, 160, 142, 128, 106, 84, 72, 54};

// Frame counter step points, in CPU cycles since the last reset.
constexpr uint32_t kStep1 = 7457, kStep2 = 14913, kStep3 = 22371, kStep4 = 29829, kStep4End = 29830;
constexpr uint32_t kStep5 = 37281, kStep5End = 37282;

struct MixTables {
    float pulse[31];
    float tnd[203];
    MixTables() {
        pulse[0] = 0;
        for (int i = 1; i < 31; ++i) pulse[i] = float(95.52 / (8128.0 / i + 100.0));
        tnd[0] = 0;
        for (int i = 1; i < 203; ++i) tnd[i] = float(163.67 / (24329.0 / i + 100.0));
    }
};
const MixTables kMix;

}  // namespace

// ---------------------------------------------------------------------------

void Apu::Envelope::clock() {
    if (start) {
        start = false;
        decay = 15;
        divider = period;
    } else if (divider == 0) {
        divider = period;
        if (decay) --decay;
        else if (loop) decay = 15;
    } else {
        --divider;
    }
}

uint16_t Apu::Pulse::target() const {
    const uint16_t change = uint16_t(period >> sweep_shift);
    if (sweep_negate) return uint16_t(period - change - (second ? 0 : 1));
    return uint16_t(period + change);
}

void Apu::Pulse::clock_timer() {
    if (timer == 0) {
        timer = period;
        seq = uint8_t((seq + 1) & 7);
    } else {
        --timer;
    }
}

void Apu::Pulse::clock_sweep() {
    if (sweep_divider == 0 && sweep_enabled && sweep_shift > 0 && !muted()) period = target();
    if (sweep_divider == 0 || sweep_reload) {
        sweep_divider = sweep_period;
        sweep_reload = false;
    } else {
        --sweep_divider;
    }
}

uint8_t Apu::Pulse::output() const {
    if (!enabled || length == 0 || muted() || !kDuty[duty][seq]) return 0;
    return env.volume();
}

void Apu::Triangle::clock_timer() {
    if (timer == 0) {
        timer = period;
        if (length > 0 && linear > 0) seq = uint8_t((seq + 1) & 31);
    } else {
        --timer;
    }
}

void Apu::Triangle::clock_linear() {
    if (linear_reload) linear = linear_period;
    else if (linear) --linear;
    if (!control) linear_reload = false;
}

uint8_t Apu::Triangle::output() const { return kTriangle[seq]; }

void Apu::Noise::clock_timer() {
    if (timer == 0) {
        timer = uint16_t(period - 1);
        const uint16_t fb = uint16_t((lfsr ^ (lfsr >> (mode ? 6 : 1))) & 1);
        lfsr = uint16_t((lfsr >> 1) | (fb << 14));
    } else {
        --timer;
    }
}

// ---------------------------------------------------------------------------

void Apu::power() {
    p1_ = Pulse{};
    p2_ = Pulse{};
    p2_.second = true;
    tri_ = Triangle{};
    noise_ = Noise{};
    dmc_ = Dmc{};
    mode5_ = irq_inhibit_ = frame_irq_ = dmc_irq_ = false;
    frame_cycle_ = 0;
    pending_4017_ = -1;
    cycle_ = 0;
    out_.clear();
}

void Apu::reset() {
    write(0x4015, 0);
    frame_irq_ = false;
    dmc_irq_ = false;
    pending_4017_value_ = uint8_t((mode5_ ? 0x80 : 0) | (irq_inhibit_ ? 0x40 : 0));
    pending_4017_ = 3;
}

void Apu::quarter_frame() {
    p1_.env.clock();
    p2_.env.clock();
    noise_.env.clock();
    tri_.clock_linear();
}

void Apu::half_frame() {
    if (!p1_.halt && p1_.length) --p1_.length;
    if (!p2_.halt && p2_.length) --p2_.length;
    if (!tri_.control && tri_.length) --tri_.length;
    if (!noise_.halt && noise_.length) --noise_.length;
    p1_.clock_sweep();
    p2_.clock_sweep();
}

void Apu::step_frame_counter() {
    if (pending_4017_ >= 0 && --pending_4017_ < 0) {
        mode5_ = pending_4017_value_ & 0x80;
        frame_cycle_ = 0;
        if (mode5_) {
            quarter_frame();
            half_frame();
        }
    }

    ++frame_cycle_;
    if (!mode5_) {
        switch (frame_cycle_) {
            case kStep1: quarter_frame(); break;
            case kStep2: quarter_frame(); half_frame(); break;
            case kStep3: quarter_frame(); break;
            case kStep4 - 1: if (!irq_inhibit_) frame_irq_ = true; break;
            case kStep4: quarter_frame(); half_frame(); if (!irq_inhibit_) frame_irq_ = true; break;
            case kStep4End: if (!irq_inhibit_) frame_irq_ = true; frame_cycle_ = 0; break;
            default: break;
        }
    } else {
        switch (frame_cycle_) {
            case kStep1: quarter_frame(); break;
            case kStep2: quarter_frame(); half_frame(); break;
            case kStep3: quarter_frame(); break;
            case kStep5: quarter_frame(); half_frame(); break;
            case kStep5End: frame_cycle_ = 0; break;
            default: break;
        }
    }
}

void Apu::step(float expansion) {
    ++cycle_;
    step_frame_counter();

    // Pulse and noise timers run at half the CPU rate; triangle and DMC at the full rate.
    if (cycle_ & 1) {
        p1_.clock_timer();
        p2_.clock_timer();
    }
    noise_.clock_timer();
    tri_.clock_timer();

    // DMC output unit
    if (dmc_.timer == 0) {
        dmc_.timer = uint16_t(dmc_.rate - 1);
        if (!dmc_.silence) {
            if (dmc_.shift & 1) {
                if (dmc_.level <= 125) dmc_.level = uint8_t(dmc_.level + 2);
            } else if (dmc_.level >= 2) {
                dmc_.level = uint8_t(dmc_.level - 2);
            }
        }
        dmc_.shift >>= 1;
        if (--dmc_.bits_left == 0) {
            dmc_.bits_left = 8;
            if (dmc_.buffer_empty) {
                dmc_.silence = true;
            } else {
                dmc_.silence = false;
                dmc_.shift = dmc_.buffer;
                dmc_.buffer_empty = true;
            }
        }
    } else {
        --dmc_.timer;
    }

    mix_and_output(expansion);
}

void Apu::dmc_deliver(uint8_t v) {
    dmc_.buffer = v;
    dmc_.buffer_empty = false;
    dmc_.addr = uint16_t(dmc_.addr == 0xFFFF ? 0x8000 : dmc_.addr + 1);
    if (--dmc_.bytes_left == 0) {
        if (dmc_.loop) {
            dmc_.addr = dmc_.start_addr;
            dmc_.bytes_left = dmc_.start_len;
        } else if (dmc_.irq_enabled) {
            dmc_irq_ = true;
        }
    }
}

void Apu::mix_and_output(float expansion) {
    // Debugging: SMBG_APU_SOLO=p1|p2|tri|noise|dmc plays only that channel.
    static const std::string solo = [] { const char* e = std::getenv("SMBG_APU_SOLO"); return std::string(e ? e : ""); }();
    if (!solo.empty()) {
        const int pulse = (solo == "p1" ? p1_.output() : 0) + (solo == "p2" ? p2_.output() : 0);
        const int tnd = (solo == "tri" ? 3 * tri_.output() : 0) + (solo == "noise" ? 2 * noise_.output() : 0) + (solo == "dmc" ? dmc_.level : 0);
        expansion = 0;
        const float s0 = kMix.pulse[pulse] + kMix.tnd[tnd];
        acc_ += s0;
        ++acc_n_;
        const double step0 = (out_hz_ / kCpuHz) * rate_adjust_;
        phase_ += step0;
        if (phase_ < 1.0) return;
        phase_ -= 1.0;
        float x0 = float(acc_ / acc_n_);
        acc_ = 0;
        acc_n_ = 0;
        out_.push_back(x0);
        return;
    }
    const int pulse = p1_.output() + p2_.output();
    const int tnd = 3 * tri_.output() + 2 * noise_.output() + dmc_.level;
    const float s = kMix.pulse[pulse] + kMix.tnd[tnd] + expansion;
    acc_ += s;
    ++acc_n_;

    const double step = (out_hz_ / kCpuHz) * rate_adjust_;
    phase_ += step;
    if (phase_ < 1.0) return;
    phase_ -= 1.0;

    float x = float(acc_ / acc_n_);
    acc_ = 0;
    acc_n_ = 0;

    // NES analog output: high-pass 90 Hz, high-pass 440 Hz, low-pass 14 kHz (first order).
    const float dt = float(1.0 / out_hz_);
    auto hp = [dt](float cutoff, float in, float& prev_in, float& prev_out) {
        const float rc = 1.0f / (2.0f * 3.14159265f * cutoff);
        const float a = rc / (rc + dt);
        const float out = a * (prev_out + in - prev_in);
        prev_in = in;
        prev_out = out;
        return out;
    };
    x = hp(90.0f, x, hp90_prev_in_, hp90_prev_out_);
    x = hp(440.0f, x, hp440_prev_in_, hp440_prev_out_);
    const float rc = 1.0f / (2.0f * 3.14159265f * 14000.0f);
    const float a = dt / (rc + dt);
    lp_prev_ = lp_prev_ + a * (x - lp_prev_);
    out_.push_back(lp_prev_);
}

// ---------------------------------------------------------------------------

uint8_t Apu::read_status() {
    uint8_t r = 0;
    if (p1_.length) r |= 0x01;
    if (p2_.length) r |= 0x02;
    if (tri_.length) r |= 0x04;
    if (noise_.length) r |= 0x08;
    if (dmc_.bytes_left) r |= 0x10;
    if (frame_irq_) r |= 0x40;
    if (dmc_irq_) r |= 0x80;
    frame_irq_ = false;
    return r;
}

void Apu::write(uint16_t addr, uint8_t v) {
    auto pulse_write = [&](Pulse& p, int reg) {
        switch (reg) {
            case 0:
                p.duty = v >> 6;
                p.halt = p.env.loop = v & 0x20;
                p.env.constant = v & 0x10;
                p.env.period = v & 0x0F;
                break;
            case 1:
                p.sweep_enabled = v & 0x80;
                p.sweep_period = (v >> 4) & 7;
                p.sweep_negate = v & 0x08;
                p.sweep_shift = v & 7;
                p.sweep_reload = true;
                break;
            case 2: p.period = uint16_t((p.period & 0x700) | v); break;
            case 3:
                p.period = uint16_t((p.period & 0xFF) | ((v & 7) << 8));
                if (p.enabled) p.length = kLength[v >> 3];
                p.seq = 0;
                p.env.start = true;
                break;
        }
    };

    switch (addr) {
        case 0x4000: case 0x4001: case 0x4002: case 0x4003: pulse_write(p1_, addr & 3); break;
        case 0x4004: case 0x4005: case 0x4006: case 0x4007: pulse_write(p2_, addr & 3); break;
        case 0x4008:
            tri_.control = v & 0x80;
            tri_.linear_period = v & 0x7F;
            break;
        case 0x400A: tri_.period = uint16_t((tri_.period & 0x700) | v); break;
        case 0x400B:
            tri_.period = uint16_t((tri_.period & 0xFF) | ((v & 7) << 8));
            if (tri_.enabled) tri_.length = kLength[v >> 3];
            tri_.linear_reload = true;
            break;
        case 0x400C:
            noise_.halt = noise_.env.loop = v & 0x20;
            noise_.env.constant = v & 0x10;
            noise_.env.period = v & 0x0F;
            break;
        case 0x400E:
            noise_.mode = v & 0x80;
            noise_.period = kNoisePeriod[v & 0x0F];
            break;
        case 0x400F:
            if (noise_.enabled) noise_.length = kLength[v >> 3];
            noise_.env.start = true;
            break;
        case 0x4010:
            dmc_.irq_enabled = v & 0x80;
            dmc_.loop = v & 0x40;
            dmc_.rate = kDmcRate[v & 0x0F];
            if (!dmc_.irq_enabled) dmc_irq_ = false;
            break;
        case 0x4011: dmc_.level = v & 0x7F; break;
        case 0x4012: dmc_.start_addr = uint16_t(0xC000 | (v << 6)); break;
        case 0x4013: dmc_.start_len = uint16_t((v << 4) | 1); break;
        case 0x4015:
            p1_.enabled = v & 0x01;
            p2_.enabled = v & 0x02;
            tri_.enabled = v & 0x04;
            noise_.enabled = v & 0x08;
            if (!p1_.enabled) p1_.length = 0;
            if (!p2_.enabled) p2_.length = 0;
            if (!tri_.enabled) tri_.length = 0;
            if (!noise_.enabled) noise_.length = 0;
            dmc_irq_ = false;
            if (!(v & 0x10)) {
                dmc_.bytes_left = 0;
            } else if (dmc_.bytes_left == 0) {
                dmc_.addr = dmc_.start_addr;
                dmc_.bytes_left = dmc_.start_len;
            }
            break;
        case 0x4017:
            irq_inhibit_ = v & 0x40;
            if (irq_inhibit_) frame_irq_ = false;
            pending_4017_value_ = v;
            pending_4017_ = (cycle_ & 1) ? 4 : 3;  // takes effect 3-4 cycles later
            break;
        default: break;
    }
}

}  // namespace smbg::nes
