#include "classic/sound_split.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdint>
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
        } else if (kw == "music") {
            for (const auto& a : args) {
                if (!hex(a, v) || v >= 0x800) return fail("music <addr>...");
                out.music.push_back(uint16_t(v));
            }
        } else if (kw == "effects") {  // one effects voice: <addr>[&<mask>]...
            auto& voice = out.effects.emplace_back();
            for (const auto& a : args) {
                const auto amp = a.find('&');
                uint32_t mask = 0xFF;
                if (!hex(a.substr(0, amp), v) || v >= 0x800 || (amp != std::string::npos && (!hex(a.substr(amp + 1), mask) || mask > 0xFF)))
                    return fail("effects <addr>[&<mask>]...");
                voice.push_back({uint16_t(v), uint8_t(mask)});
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

std::vector<uint16_t> SoundSplitSpec::effect_addrs() const {
    std::vector<uint16_t> v;
    for (const auto& voice : effects)
        for (const auto& r : voice)
            if (std::find(v.begin(), v.end(), r.addr) == v.end()) v.push_back(r.addr);
    return v;
}

bool NesSoundSplit::init(const SoundSplitSpec& spec, const nes::CartInfo& cart, std::string* error) {
    spec_ = spec;
    effect_addrs_ = spec.effect_addrs();
    owned_.fill(false);
    for (const auto& [lo, hi] : spec.own)
        for (int a = lo; a <= hi; ++a) owned_[size_t(a)] = true;
    voice_.clear();
    for (size_t i = 0; i < 1 + spec.effects.size(); ++i) {
        auto v = std::make_unique<Voice>();
        if (!v->nes.load(cart, error)) return false;
        v->nes.audio_only = true;
        v->nes.apu().set_output_rate(48000);
        v->nes.power();
        voice_.push_back(std::move(v));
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
    Voice& v = *voice_[size_t(i)];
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
        // Only this voice's requests: the music voice none of the effects'; an effects voice
        // none of the music's, and of the effects' only its own bits.
        if (i == 0) {
            for (uint16_t a : effect_addrs_) ram[a] = 0;
        } else {
            for (uint16_t a : spec_.music) ram[a] = 0;
            const auto& mine = spec_.effects[size_t(i - 1)];
            for (uint16_t a : effect_addrs_) {
                uint8_t mask = 0;
                for (const auto& r : mine)
                    if (r.addr == a) mask |= r.mask;
                ram[a] &= mask;
            }
        }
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
    std::vector<size_t> before;
    for (const auto& v : voice_) before.push_back(v->pending.size());
    for (size_t i = 0; i < voice_.size(); ++i) run_voice(int(i), call, banks);
    static const char* dbg = std::getenv("SMBG_SPLIT_DEBUG");  // "lo-hi": per-voice loudness of those frames
    if (dbg) {
        int lo = 0, hi = -1;
        std::sscanf(dbg, "%d-%d", &lo, &hi);
        if (debug_frame_ >= lo && debug_frame_ <= hi) {
            double r[2] = {};  // music; all effects voices together
            std::string each;  // every effects voice's own loudness
            for (size_t i = 0; i < voice_.size(); ++i) {
                const auto& p = voice_[i]->pending;
                double m = 0, q = 0;
                const size_t n = p.size() - before[i];
                for (size_t k = before[i]; k < p.size(); ++k) m += p[k];
                m /= double(n ? n : 1);
                for (size_t k = before[i]; k < p.size(); ++k) q += (p[k] - m) * (p[k] - m);
                const double rms = std::sqrt(q / double(n ? n : 1));
                r[i ? 1 : 0] += rms;
                if (i) {
                    char b[16];
                    std::snprintf(b, sizeof(b), " %.4f", rms);
                    each += b;
                }
            }
            std::fprintf(stderr, "    frame %d: music %.4f effects %.4f [%s ]%s\n", debug_frame_, r[0], r[1], each.c_str(),
                         call ? "" : " (no call)");
        }
    }
    ++debug_frame_;
    if (call) synced_ = true;
    called_ = false;
    // Mix what all of them have.
    size_t m = SIZE_MAX;
    for (const auto& v : voice_) m = std::min(m, v->pending.size());
    const size_t at = out.size();
    out.resize(at + m, 0.0f);
    for (auto& v : voice_) {
        for (size_t k = 0; k < m; ++k) out[at + k] += v->pending[k];
        v->pending.erase(v->pending.begin(), v->pending.begin() + long(m));
    }
    return true;
}

std::unique_ptr<NesSoundSplit::State> NesSoundSplit::save() const {
    auto s = std::make_unique<State>();
    for (const auto& v : voice_) {
        s->voice.push_back(v->nes.save_state(false));  // (a voice's picture is never shown)
        s->debt.push_back(v->debt);
        s->pending.push_back(v->pending);
    }
    s->synced = synced_;
    return s;
}

void NesSoundSplit::load(const State& s) {
    for (size_t i = 0; i < voice_.size() && i < s.voice.size(); ++i) {
        if (s.voice[i]) voice_[i]->nes.load_state(*s.voice[i]);
        voice_[i]->debt = s.debt[i];
        voice_[i]->pending = s.pending[i];
    }
    synced_ = s.synced;
    called_ = false;
}

}  // namespace smbg
