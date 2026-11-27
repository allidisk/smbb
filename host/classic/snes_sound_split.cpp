#include "classic/snes_sound_split.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#include "Snes_Spc.h"

extern "C" {
extern const unsigned char smbg_sound_smw[];
extern const unsigned long smbg_sound_smw_size;
}

namespace smbg {
namespace {

constexpr double kMasterHz = 21477272.7273;  // NTSC Super NES master clock
constexpr double kSpcHz = 32040.0 * 32.0;    // the sound chip's clock as bsnes runs it (32040 samples/s)
constexpr double kFrameMaster = 262.0 * 1364.0;
constexpr int kBufShorts = 8192;

}  // namespace

bool parse_snes_sound_split(const std::string& text, SnesSoundSplitSpec& out, std::string* error) {
    out = {};
    std::istringstream in(text);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw;
        if (!(ls >> kw)) continue;
        std::vector<uint32_t>* dst = kw == "music-command" ? &out.music_commands : kw == "effect-command" ? &out.effect_commands : nullptr;
        if (!dst) {
            if (error) *error = "line " + std::to_string(n) + ": unknown keyword '" + kw + "'";
            return false;
        }
        for (std::string a; ls >> a;) dst->push_back(uint32_t(std::strtoul(a.c_str(), nullptr, 16)));
    }
    return !out.music_commands.empty() && !out.effect_commands.empty();
}

const SnesSoundSplitSpec* snes_sound_split_smw() {
    static const SnesSoundSplitSpec spec = [] {
        SnesSoundSplitSpec s;
        parse_snes_sound_split(std::string(reinterpret_cast<const char*>(smbg_sound_smw), smbg_sound_smw_size), s, nullptr);
        return s;
    }();
    return spec.music_commands.empty() ? nullptr : &spec;
}

SnesSoundSplit* SnesSoundSplit::debug_instance = nullptr;
SnesSoundSplit::SnesSoundSplit() { debug_instance = this; }
const uint8_t* SnesSoundSplit::voice_ram(int i) const { return voice_[i]->smp_ram(); }
SnesSoundSplit::~SnesSoundSplit() = default;

bool SnesSoundSplit::init(const SnesSoundSplitSpec& spec, const uint8_t* ipl) {
    spec_ = spec;
    for (int i = 0; i < 2; ++i) {
        voice_[i] = std::make_unique<Snes_Spc>();
        if (voice_[i]->init()) return false;
        voice_[i]->init_rom(ipl);
        buf_[i].assign(kBufShorts, 0);
    }
    reset();
    return true;
}

void SnesSoundSplit::reset() {
    for (int i = 0; i < 2; ++i) {
        voice_[i]->reset();
        voice_[i]->set_output(buf_[i].data(), kBufShorts);
    }
    debt_ = 0;
    phase_ = 1.0;
    hist_.assign(6, 0.0f);
}

bool SnesSoundSplit::is_music(uint32_t pc) const {
    return std::find(spec_.music_commands.begin(), spec_.music_commands.end(), pc) != spec_.music_commands.end();
}
bool SnesSoundSplit::is_effect(uint32_t pc) const {
    return std::find(spec_.effect_commands.begin(), spec_.effect_commands.end(), pc) != spec_.effect_commands.end();
}

bool SnesSoundSplit::uploads(const std::vector<rt816::ApuWrite>& writes) const {
    for (const auto& w : writes)
        if (!is_music(w.pc) && !is_effect(w.pc)) return true;
    return false;
}

void SnesSoundSplit::run_frame(const std::vector<rt816::ApuWrite>& writes, const std::vector<uint8_t>* image,
                               std::vector<float>& out) {
    const double per_master = kSpcHz / kMasterHz;
    debt_ += kFrameMaster * per_master;
    const int clocks = int(debt_);
    debt_ -= clocks;
    if (image) {
        // An upload: the real chip is busy with it (and silent). The voices make silence for this
        // frame, then take the real chip's state.
        silent_clocks_ += clocks;
        const int pairs = silent_clocks_ / 32;
        silent_clocks_ -= pairs * 32;
        std::vector<float> c = hist_;
        c.resize(hist_.size() + size_t(pairs) * 2, 0.0f);
        for (int i = 0; i < 2; ++i) {
            voice_[i]->load_spc(image->data(), long(image->size()));
            voice_[i]->set_output(buf_[i].data(), kBufShorts);
        }
        resample(c, out);
        return;
    }
    // The frame starts as the CPU reaches vertical blank (line 225): place each write by its
    // distance from there.
    for (const auto& w : writes) {
        const double pos = double((int(w.v) + 262 - 225) % 262) * 1364.0 + w.h;
        const int t = std::clamp(int(pos * per_master), 0, clocks - 1);
        static const bool raw = std::getenv("SMBG_SPLIT_RAW") != nullptr;  // debugging: no filtering
        const bool music = !raw && is_music(w.pc), effect = !raw && is_effect(w.pc);
        voice_[0]->write_port(t, w.port, effect ? 0 : w.value);  // the music voice: no effect commands
        voice_[1]->write_port(t, w.port, music ? 0 : w.value);   // the effects voice: no music commands
    }
    for (auto& v : voice_) v->end_frame(clocks);

    // Mix (both voices made the same number of samples), then resample.
    const int n = std::min(voice_[0]->sample_count(), voice_[1]->sample_count()) & ~1;
    if (std::getenv("SMBG_SPLIT_DEBUG")) {  // per-voice loudness of every frame (debugging)
        static int frame = 0;
        double r[2] = {};
        for (int i = 0; i < 2; ++i) {
            double q = 0;
            for (int k = 0; k < n; ++k) q += double(buf_[i][size_t(k)]) * buf_[i][size_t(k)];
            r[i] = n ? std::sqrt(q / n) / 32768.0 : 0.0;
        }
        std::fprintf(stderr, "    frame %d: music %.4f effects %.4f\n", frame++, r[0], r[1]);
    }
    std::vector<float> c = hist_;
    c.reserve(hist_.size() + size_t(n));
    for (int k = 0; k < n; ++k) c.push_back((float(buf_[0][size_t(k)]) + float(buf_[1][size_t(k)])) / 32768.0f);
    for (int i = 0; i < 2; ++i) voice_[i]->set_output(buf_[i].data(), kBufShorts);
    resample(c, out);
}

// 32040 -> 48000 Hz (cubic Hermite), continuing from the last frame's samples. `c` starts with
// hist_ (the last three stereo pairs).
void SnesSoundSplit::resample(const std::vector<float>& c, std::vector<float>& out) {
    const int pairs = int(c.size() / 2);
    const double step = kSpcHz / 32.0 / 48000.0;
    double p = phase_;
    while (int(p) + 2 < pairs) {
        const int i = int(p);
        const float f = float(p - i);
        for (int ch = 0; ch < 2; ++ch) {
            const float x0 = c[size_t((i - 1) * 2 + ch)], x1 = c[size_t(i * 2 + ch)];
            const float x2 = c[size_t((i + 1) * 2 + ch)], x3 = c[size_t((i + 2) * 2 + ch)];
            const float a = -0.5f * x0 + 1.5f * x1 - 1.5f * x2 + 0.5f * x3;
            const float b = x0 - 2.5f * x1 + 2.0f * x2 - 0.5f * x3;
            const float cc = -0.5f * x0 + 0.5f * x2;
            out.push_back(((a * f + b) * f + cc) * f + x1);
        }
        p += step;
    }
    hist_.assign(c.end() - 6, c.end());  // the last three pairs
    phase_ = p - (pairs - 3);
}

std::unique_ptr<SnesSoundSplit::State> SnesSoundSplit::save() const {
    auto s = std::make_unique<State>();
    for (int i = 0; i < 2; ++i) {
        const auto* p = reinterpret_cast<const uint8_t*>(voice_[i].get());
        s->voice[i].assign(p, p + sizeof(Snes_Spc));
    }
    s->debt = debt_;
    s->phase = phase_;
    s->hist = hist_;
    return s;
}

void SnesSoundSplit::load(const State& s) {
    for (int i = 0; i < 2; ++i) {
        if (s.voice[i].size() != sizeof(Snes_Spc)) continue;
        std::memcpy(static_cast<void*>(voice_[i].get()), s.voice[i].data(), sizeof(Snes_Spc));
        voice_[i]->set_output(buf_[i].data(), kBufShorts);
    }
    debt_ = s.debt;
    phase_ = s.phase;
    hist_ = s.hist;
}

}  // namespace smbg
