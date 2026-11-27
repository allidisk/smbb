// The CPU's writes to the sound chip's ports (M6, independent music and sound effects for SMW;
// host/classic/snes_sound_split.cpp). Recorded with their time in the frame and the CPU's PC,
// so the voices can replay them at the same moments and tell the game's per-frame sound
// commands from its uploads.
#include <sfc/sfc.hpp>

#include "runtime/snes/runner.hpp"

namespace smbg::rt816 {
namespace {
std::vector<ApuWrite>* g_log = nullptr;

void on_write(uint port, uint8 data) {

    if (!g_log || SuperFamicom::system.runAhead) return;  // the frame run ahead doesn't count
    ApuWrite w;
    w.v = uint16_t(SuperFamicom::cpu.vcounter());
    w.h = uint16_t(SuperFamicom::cpu.hcounter());
    w.port = uint8_t(port);
    w.value = data;
    w.pc = SuperFamicom::cpu.r.pc.d;
    g_log->push_back(w);
}
}  // namespace

void set_apu_port_log(std::vector<ApuWrite>* log) {
    g_log = log;
    SuperFamicom::CPU::smbgApuWrite = log ? &on_write : nullptr;
}

const uint8_t* ipl_rom() { return SuperFamicom::smp.iplrom; }

}  // namespace smbg::rt816

namespace SuperFamicom {

// The real sound chip as a standard .spc file image (SPC700 registers, I/O, 64 KiB RAM, DSP
// registers), which blargg's sound chip loads.
struct SmbgSpcImage {
    static void build(std::vector<uint8_t>& o) {
        o.assign(0x10200, 0);
        const char* sig = "SNES-SPC700 Sound File Data v0.30";
        for (int i = 0; sig[i]; ++i) o[size_t(i)] = uint8_t(sig[i]);
        o[0x21] = 26;
        o[0x22] = 26;
        o[0x23] = 27;  // no ID666 tag
        o[0x24] = 30;
        o[0x25] = uint8_t(smp.r.pc.w);
        o[0x26] = uint8_t(smp.r.pc.w >> 8);
        o[0x27] = smp.r.ya.byte.l;  // A
        o[0x28] = smp.r.x;
        o[0x29] = smp.r.ya.byte.h;  // Y
        o[0x2A] = uint8_t(uint(smp.r.p));
        o[0x2B] = smp.r.s;
        uint8_t* ram = &o[0x100];
        for (int i = 0; i < 0x10000; ++i) ram[i] = dsp.apuram[i];
        // The I/O registers, as the RAM image's $F0-$FF.
        ram[0xF0] = 0x0A;
        ram[0xF1] = uint8_t(uint(smp.timer0.enable) | uint(smp.timer1.enable) << 1 | uint(smp.timer2.enable) << 2 |
                            uint(smp.io.iplromEnable) << 7);
        ram[0xF2] = smp.io.dspAddr;
        ram[0xF3] = dsp.read(smp.io.dspAddr & 0x7F);
        ram[0xF4] = smp.io.apu0;
        ram[0xF5] = smp.io.apu1;
        ram[0xF6] = smp.io.apu2;
        ram[0xF7] = smp.io.apu3;
        ram[0xF8] = smp.io.aux4;
        ram[0xF9] = smp.io.aux5;
        ram[0xFA] = smp.timer0.target;
        ram[0xFB] = smp.timer1.target;
        ram[0xFC] = smp.timer2.target;
        ram[0xFD] = smp.timer0.stage3;
        ram[0xFE] = smp.timer1.stage3;
        ram[0xFF] = smp.timer2.stage3;
        for (int i = 0; i < 128; ++i) o[size_t(0x10100 + i)] = dsp.read(uint8(i));
        for (int i = 0; i < 64; ++i) o[size_t(0x101C0 + i)] = dsp.apuram[0xFFC0 + i];  // the RAM under the boot ROM
    }
};

}  // namespace SuperFamicom

namespace smbg::rt816 {
void spc_image(std::vector<uint8_t>& out) { SuperFamicom::SmbgSpcImage::build(out); }
}  // namespace smbg::rt816
