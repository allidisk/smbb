#include "classic/sound_split.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>

extern "C" {
extern const unsigned char smbg_sound_smb1[], smbg_sound_smb2j[], smbg_sound_smb2u[], smbg_sound_smb3[];
extern const unsigned long smbg_sound_smb1_size, smbg_sound_smb2j_size, smbg_sound_smb2u_size, smbg_sound_smb3_size;
}

namespace smbg {

bool parse_sound_split(const std::string& text, SoundSplitSpec& out, std::string* error) {
    out = {};
    std::istringstream in(text);
    std::string line;
    int n = 0;
    auto fail = [&](const std::string& m) {
        if (error) *error = "line " + std::to_string(n) + ": " + m;
        return false;
    };
    auto hex = [](const std::string& s, uint32_t& v) {
        char* end = nullptr;
        v = uint32_t(std::strtoul(s.c_str(), &end, 16));
        return end && *end == 0 && !s.empty();
    };
    while (std::getline(in, line)) {
        ++n;
        if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw;
        if (!(ls >> kw)) continue;
        std::vector<std::string> args;
        for (std::string a; ls >> a;) args.push_back(a);
        uint32_t v = 0;
        if (kw == "play") {
            if (args.empty() || !hex(args[0], v)) return fail("play <addr> [rom offset]");
            out.play = uint16_t(v);
            if (args.size() > 1) {
                if (!hex(args[1], v)) return fail("bad rom offset");
                out.play_rom = int32_t(v);
            }
        } else if (kw == "own") {
            for (const auto& a : args) {
                const auto dash = a.find('-');
                uint32_t lo = 0, hi = 0;
                if (dash == std::string::npos ? !hex(a, lo) : (!hex(a.substr(0, dash), lo) || !hex(a.substr(dash + 1), hi)))
                    return fail("own <lo>-<hi>");
                if (dash == std::string::npos) hi = lo;
                if (lo > hi || hi >= 0x800) return fail("own: not internal RAM");
                out.own.push_back({uint16_t(lo), uint16_t(hi)});
            }
        } else if (kw == "music" || kw == "effects") {
            for (const auto& a : args) {
                if (!hex(a, v) || v >= 0x800) return fail(kw + " <addr>...");
                (kw == "music" ? out.music : out.effects).push_back(uint16_t(v));
            }
        } else {
            return fail("unknown keyword '" + kw + "'");
        }
    }
    if (!out.play) return fail("no play address");
    return true;
}

const SoundSplitSpec* sound_split_for(GameId game) {
    static const std::map<GameId, SoundSplitSpec> specs = [] {
        std::map<GameId, SoundSplitSpec> m;
        auto add = [&](GameId id, const unsigned char* p, unsigned long n) {
            SoundSplitSpec s;
            if (parse_sound_split(std::string(reinterpret_cast<const char*>(p), n), s, nullptr)) m[id] = s;
        };
        add(GameId::SMB1, smbg_sound_smb1, smbg_sound_smb1_size);
        add(GameId::LostLevels, smbg_sound_smb2j, smbg_sound_smb2j_size);
        add(GameId::SMB2USA, smbg_sound_smb2u, smbg_sound_smb2u_size);
        add(GameId::SMB3, smbg_sound_smb3, smbg_sound_smb3_size);
        return m;
    }();
    auto it = specs.find(game);
    return it == specs.end() ? nullptr : &it->second;
}

bool NesSoundSplit::init(const SoundSplitSpec& spec, const nes::CartInfo& cart, std::string* error) {
    spec_ = spec;
    owned_.fill(false);
    for (const auto& [lo, hi] : spec.own)
        for (int a = lo; a <= hi; ++a) owned_[size_t(a)] = true;
    for (auto& v : voice_) {
        if (!v.nes.load(cart, error)) return false;
        v.nes.audio_only = true;
        v.nes.apu().set_output_rate(48000);
        v.nes.power();
        v.debt = 0;
        v.pending.clear();
    }
    synced_ = false;
    called_ = false;
    return true;
}

void NesSoundSplit::game_calls(nes::Nes& game) {
    std::copy(game.ram(), game.ram() + 0x800, game_ram_.begin());
    game_mapper_ = game.mapper()->clone();
    if (!synced_) game_apu_ = std::make_unique<nes::Apu>(game.apu());
    called_ = true;
}

void NesSoundSplit::run_voice(int i, bool call, const nes::Mapper& banks) {
    Voice& v = voice_[i];
    nes::Nes& n = v.nes;
    nes::Cpu& cpu = n.cpu();
    const uint64_t start = n.cycles();
    v.debt += 29780.5;  // one NTSC frame of CPU time
    if (call) {
        // The game's RAM, except the sound routine's own (unless starting over: then all of
        // it, and the game's APU, so what is playing carries on).
        uint8_t* ram = n.ram();
        for (size_t a = 0; a < 0x800; ++a)
            if (!synced_ || !owned_[a]) ram[a] = game_ram_[a];
        if (!synced_ && game_apu_) {
            n.apu() = *game_apu_;
            n.apu().samples().clear();
        }
        // Only this voice's requests.
        for (uint16_t a : i == 0 ? spec_.effects : spec_.music) ram[a] = 0;
        n.take_mapper(*game_mapper_);
        // JSR to the sound routine with a return address of $FFFF: its RTS lands on $0000,
        // which the sound code never executes. No interrupts.
        cpu.p |= nes::Cpu::I;
        cpu.s = 0xFF;
        n.cpu_write(0x01FF, 0xFF);
        n.cpu_write(0x01FE, 0xFF);
        cpu.s = 0xFD;
        cpu.pc = spec_.play;
        for (int k = 0; k < 200'000 && cpu.pc != 0x0000; ++k) cpu.step();
    }
    n.take_mapper(banks);  // the rest of the frame with the banks the game plays it with
    // The rest of the frame: the APU plays on.
    while (double(n.cycles() - start) < v.debt) n.cpu_read(0x0000);
    v.debt -= double(n.cycles() - start);
    auto& s = n.apu().samples();
    for (float x : s) v.pending.push_back(x * 1.6f);  // Classic Mode's level
    s.clear();
}

bool NesSoundSplit::run_frame(std::vector<float>& out, const nes::Mapper& banks) {
    const bool call = called_ && game_mapper_;
    if (!call && !synced_) return false;  // not started yet: the game's own sound plays
    const size_t before[2] = {voice_[0].pending.size(), voice_[1].pending.size()};
    run_voice(0, call, banks);
    run_voice(1, call, banks);
    static const char* dbg = std::getenv("SMBG_SPLIT_DEBUG");  // "lo-hi": per-voice loudness of those frames
    if (dbg) {
        int lo = 0, hi = -1;
        std::sscanf(dbg, "%d-%d", &lo, &hi);
        if (debug_frame_ >= lo && debug_frame_ <= hi) {
            double r[2] = {};
            for (int i = 0; i < 2; ++i) {
                const auto& p = voice_[i].pending;
                double m = 0, q = 0;
                const size_t n = p.size() - before[i];
                for (size_t k = before[i]; k < p.size(); ++k) m += p[k];
                m /= double(n ? n : 1);
                for (size_t k = before[i]; k < p.size(); ++k) q += (p[k] - m) * (p[k] - m);
                r[i] = std::sqrt(q / double(n ? n : 1));
            }
            std::fprintf(stderr, "    frame %d: music %.4f effects %.4f%s\n", debug_frame_, r[0], r[1], call ? "" : " (no call)");
        }
    }
    ++debug_frame_;
    if (call) synced_ = true;
    called_ = false;
    // Mix what both have.
    auto& a = voice_[0].pending;
    auto& b = voice_[1].pending;
    const size_t m = std::min(a.size(), b.size());
    for (size_t k = 0; k < m; ++k) out.push_back(a[k] + b[k]);
    a.erase(a.begin(), a.begin() + long(m));
    b.erase(b.begin(), b.begin() + long(m));
    return true;
}

std::unique_ptr<NesSoundSplit::State> NesSoundSplit::save() const {
    auto s = std::make_unique<State>();
    for (int i = 0; i < 2; ++i) {
        s->voice[i] = voice_[i].nes.save_state();
        s->debt[i] = voice_[i].debt;
        s->pending[i] = voice_[i].pending;
    }
    s->synced = synced_;
    return s;
}

void NesSoundSplit::load(const State& s) {
    for (int i = 0; i < 2; ++i) {
        if (s.voice[i]) voice_[i].nes.load_state(*s.voice[i]);
        voice_[i].debt = s.debt[i];
        voice_[i].pending = s.pending[i];
    }
    synced_ = s.synced;
    called_ = false;
}

}  // namespace smbg
