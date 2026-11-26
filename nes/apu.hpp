#pragma once
#include <cstdint>
#include <vector>

namespace smbg::nes {

// 2A03 audio: 2 pulse, triangle, noise, DMC, frame counter. Clocked once per CPU cycle.
// Produces mono float samples at a host rate (resampled with box filtering plus the
// console's analog high/low-pass stages).
class Apu {
public:
    static constexpr double kCpuHz = 1789773.0;  // NTSC

    void power();
    void reset();
    void step(float expansion);  // one CPU cycle; `expansion` = cartridge audio (FDS) in 0..1

    uint8_t read_status();             // $4015
    void write(uint16_t addr, uint8_t v);  // $4000-$4013, $4015, $4017

    bool irq() const { return frame_irq_ || dmc_irq_; }

    // DMC memory reader (the bus performs the DMA and stalls the CPU).
    bool dmc_wants_byte() const { return dmc_.buffer_empty && dmc_.bytes_left > 0; }
    uint16_t dmc_address() const { return dmc_.addr; }
    void dmc_deliver(uint8_t v);

    // Audio output
    void set_output_rate(double hz) { out_hz_ = hz; }
    void set_rate_adjust(double ratio) { rate_adjust_ = ratio; }  // tiny speed nudges for sync
    std::vector<float>& samples() { return out_; }

    bool odd_cycle() const { return cycle_ & 1; }

private:
    struct Envelope {
        bool start = false, loop = false, constant = false;
        uint8_t period = 0, divider = 0, decay = 0;
        void clock();
        uint8_t volume() const { return constant ? period : decay; }
    };
    struct Pulse {
        bool second = false;  // pulse 2 uses two's complement sweep negate
        bool enabled = false;
        uint8_t duty = 0, seq = 0, length = 0;
        bool halt = false;
        Envelope env;
        uint16_t period = 0, timer = 0;
        bool sweep_enabled = false, sweep_negate = false, sweep_reload = false;
        uint8_t sweep_period = 0, sweep_shift = 0, sweep_divider = 0;
        uint16_t target() const;
        bool muted() const { return period < 8 || target() > 0x7FF; }
        void clock_timer();
        void clock_sweep();
        uint8_t output() const;
    };
    struct Triangle {
        bool enabled = false, control = false, linear_reload = false;
        uint8_t length = 0, linear = 0, linear_period = 0, seq = 0;
        uint16_t period = 0, timer = 0;
        void clock_timer();
        void clock_linear();
        uint8_t output() const;
    };
    struct Noise {
        bool enabled = false, halt = false, mode = false;
        uint8_t length = 0;
        Envelope env;
        uint16_t period = 4, timer = 0, lfsr = 1;
        void clock_timer();
        uint8_t output() const { return (!enabled || length == 0 || (lfsr & 1)) ? 0 : env.volume(); }
    };
    struct Dmc {
        bool irq_enabled = false, loop = false;
        uint16_t rate = 428, timer = 428;
        uint8_t level = 0;
        uint16_t start_addr = 0xC000, start_len = 1;
        uint16_t addr = 0xC000, bytes_left = 0;
        uint8_t buffer = 0;
        bool buffer_empty = true;
        uint8_t shift = 0, bits_left = 8;
        bool silence = true;
    };

    void quarter_frame();
    void half_frame();
    void step_frame_counter();
    void mix_and_output(float expansion);

    Pulse p1_, p2_;
    Triangle tri_;
    Noise noise_;
    Dmc dmc_;

    // Frame counter
    bool mode5_ = false, irq_inhibit_ = false, frame_irq_ = false, dmc_irq_ = false;
    uint32_t frame_cycle_ = 0;
    int pending_4017_ = -1;  // cycles until a $4017 write takes effect
    uint8_t pending_4017_value_ = 0;
    uint64_t cycle_ = 0;

    // Output
    double out_hz_ = 48000.0, rate_adjust_ = 1.0, phase_ = 0.0;
    double acc_ = 0.0;
    int acc_n_ = 0;
    float hp90_prev_in_ = 0, hp90_prev_out_ = 0, hp440_prev_in_ = 0, hp440_prev_out_ = 0, lp_prev_ = 0;
    std::vector<float> out_;
};

}  // namespace smbg::nes
