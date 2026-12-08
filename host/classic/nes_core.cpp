// ClassicCore for the NES / FDS games (our own emulator in nes/).
#include <algorithm>
#include <array>
#include <fstream>
#include <sstream>

#include "classic/core.hpp"
#include "classic/abilities.hpp"
#include "classic/fixes.hpp"
#include "classic/lives.hpp"
#include "classic/music_player.hpp"
#include "classic/widescreen.hpp"
#include "classic/no_slowdown.hpp"
#include "classic/sound_split.hpp"
#include "classic/nes_carts.hpp"
#include "nes/nes.hpp"
#include "runtime/nes/runner.hpp"
#include "runtime/snes/runner.hpp"

namespace fs = std::filesystem;

namespace smbg::rt {
// Generated from the user's ROMs at build time (build/generated); stubs if a ROM was missing.
extern const Module kModule_smb1;
extern const Module kModule_smb2u;
extern const Module kModule_smb3;
extern const Module kModule_smb2j;
}

namespace smbg {

std::unique_ptr<ClassicCore> make_snes_core(const RomSet& roms, GameId game, const fs::path& save_dir,
                                            bool recompiled, std::string* error);  // snes_core.cpp

namespace {

const rt::Module* recompilation_for(GameId game) {
    const rt::Module* m = nullptr;
    switch (game) {
        case GameId::SMB1: m = &rt::kModule_smb1; break;
        case GameId::SMB2USA: m = &rt::kModule_smb2u; break;
        case GameId::SMB3: m = &rt::kModule_smb3; break;
        case GameId::LostLevels: m = &rt::kModule_smb2j; break;
        default: break;
    }
    return (m && m->function_count > 0) ? m : nullptr;
}

class NesCore final : public ClassicCore {
public:
    // `module`: run this static recompilation instead of the interpreter (may be null).
    bool init(const RomSet& roms, GameId game, const fs::path& save_dir, const rt::Module* module,
              std::string* error) {
        module_ = module;
        game_ = game;
        nes::CartInfo cart;
        if (!make_nes_cart(roms, game, cart, error)) return false;
        if (module && (nes_abilities(game) & kSpinJump)) {
            static const std::vector<float> spin = jukebox::smb3_sound(roms, 0x04F2, 0xB0);  // (worked out once: it takes a moment)
            const std::vector<std::string> dirs = game == GameId::SMB3 ? std::vector<std::string>{"smb3", "smb1"} : game == GameId::LostLevels ? std::vector<std::string>{"smb2j", "smb1"} : game == GameId::SMB2USA ? std::vector<std::string>{"smb2u", "smb1"} : std::vector<std::string>{"smb1"};
            if (game != GameId::SMB3) sfx_[0].pcm = spin;  // (SMB3 plays it itself)
            sfx_[1].pcm = jukebox::sound_file(dirs, "spinjump_enemy");
            sfx_[2].pcm = jukebox::sound_file(dirs, "checkpointflag");
        }
        const KnownRom* info = find_known_by_id(game);
        return init_cart(std::move(cart), info ? info->key : "game", save_dir, error);
    }

    // Any cartridge (Vault games): `save_key` names its battery save file.
    bool init_cart(nes::CartInfo cart, const std::string& save_key, const fs::path& save_dir, std::string* error) {
        cart_ = cart;  // for the sound voices (independent sound)
        if (!nes_.load(std::move(cart), error)) return false;
        std::error_code ec;
        fs::create_directories(save_dir, ec);
        save_path_ = save_dir / (save_key + ".sav");
        std::ifstream f(save_path_, std::ios::binary);
        if (f) {
            std::vector<uint8_t> save((std::istreambuf_iterator<char>(f)), {});
            if (!save.empty()) nes_.mapper()->load_save_data(save);
        }
        nes_.apu().set_output_rate(48000);
        rgba_.assign(256 * 240, 0xFF000000u);
        // Independent music and sound effects: the voices follow the game from power-on, heard
        // or not. (Started later, both would inherit whatever is playing, and the effects voice
        // never gets the music request that changes or stops a song.)
        if (const SoundSplitSpec* spec = module_ ? sound_split_for(game_) : nullptr) {
            auto sp = std::make_unique<NesSoundSplit>();
            std::string err;
            if (sp->init(*spec, cart_, &err)) split_ = std::move(sp);
        }
        return true;
    }

    void power() override {
        nes_.power();
        if (module_) runner_.attach(&nes_, *module_), nes_install_fixes(game_, nes_);
        hook_sound();
        if (split_) split_->resync();
    }
    void reset() override {
        if (module_) runner_.reset();
        else nes_.reset();
    }
    void run_frame() override {
        if (module_) runner_.run_frame();
        else nes_.run_frame();
        if (module_ && nes_.ppu().capture) nes_ability_fill(game_, nes_, *nes_.ppu().capture);
        if (module_ && nes_.ppu().capture) nes_iris_fill(game_, nes_, *nes_.ppu().capture);
        if (wide_ && nes_.ppu().capture) nes_wide_fill(game_, nes_, *nes_.ppu().capture);
        auto& s = nes_.apu().samples();
        const size_t audio_from = audio_.size();
        // With the sound split heard, the game's own APU still runs, it just isn't heard.
        split_audio_.clear();
        const bool voices = split_ && !ahead_ && split_->run_frame(split_audio_, *nes_.mapper());
        if (voices && split_on_) audio_.insert(audio_.end(), split_audio_.begin(), split_audio_.end());
        else
            for (float v : s) audio_.push_back(v * 1.6f);  // the NES mix peaks well below full scale
        s.clear();
        // Sounds that aren't the game's own: the spin jump's (SMB3's tail swing), and files.
        uint8_t have = 0;
        for (size_t k = 0; k < sfx_.size(); ++k) {
            Sfx& f = sfx_[k];
            have |= uint8_t(f.pcm.empty() ? 0 : 1 << k);
            if (ahead_) continue;
            if (nes_.ppu().ability.sfx >> k & 1) f.at = 0;
            if (f.at >= f.pcm.size()) continue;
            const size_t count = std::min(audio_.size() - audio_from, f.pcm.size() - f.at);
            for (size_t i = 0; i < count; ++i) audio_[audio_from + i] += f.pcm[f.at + i];
            f.at += count;
        }
        nes_.ppu().ability.sfx_done = nes_.ppu().ability.sfx;
        nes_.ppu().ability.sfx = 0;
        nes_.ppu().ability.own_sfx = have;
        if (++frames_ % 60 == 0 && nes_.mapper()->save_dirty()) flush_save();
    }
    void set_buttons(uint16_t b) override {
        nes_.set_buttons(0, uint8_t(b));
        nes_.ppu().wide_scratch.view_ext = narrow_ ? 51 : 71;
        if (module_ && nes_abilities(game_)) nes_set_ability_input(game_, nes_, b);
    }
    uint8_t abilities() const override { return module_ ? nes_abilities(game_) : 0; }
    InputLayout input_layout() const override { return InputLayout::NES; }

    Video video() override {
        nes_.frame_rgba(rgba_.data());
        return Video{rgba_.data(), 256, 240, 256, PixelFormat::RGBA32};
    }
    Crop visible() const override { return Crop{0, 8, 256, 224}; }
    bool set_frame_capture(nes::FrameCapture* c) override {
        nes_.ppu().capture = c;
        return true;
    }  // TVs hid ~8 lines top and bottom
    double frame_hz() const override { return 1789773.0 / 29780.5; }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 1; }
    int audio_rate() const override { return 48000; }

    void flush_save() override {
        nes::Mapper* m = nes_.mapper();
        const std::vector<uint8_t> data = m->save_data();
        if (data.empty()) return;
        std::ofstream f(save_path_, std::ios::binary);
        if (f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()))) m->clear_save_dirty();
    }

    // Recompiled games too: the machine plus the recompiled code's parked call stack
    // (runtime/nes/runner.hpp). Kept in memory for this session.
    bool supports_states() const override { return true; }
    bool save_state() override {
        slot_ = nes_.save_state();
        if (module_) rt_slot_ = runner_.save();
        split_slot_ = split_ ? split_->save() : nullptr;
        return true;
    }
    bool load_state() override {
        if (!slot_) return false;
        nes_.load_state(*slot_);
        if (module_) runner_.load(rt_slot_);
        hook_sound();
        if (split_) {
            if (split_slot_) split_->load(*split_slot_);
            else split_->resync();
        }
        audio_.clear();
        return true;
    }
    bool has_state() const override { return slot_ != nullptr; }
    // Rewind: the same as a quick save, any number of them.
    struct Snap : Snapshot {
        std::unique_ptr<nes::Nes::Snapshot> m;
        rt::Runner::Snapshot rt;
        std::unique_ptr<NesSoundSplit::State> split;
        static size_t machine(const nes::Nes::Snapshot& s) {
            return sizeof(s) + (s.mapper ? s.mapper->state_bytes() : 0);
        }
        size_t bytes() const override {
            size_t n = sizeof(*this) + machine(*m) + rt.head.size() + rt.stack.size();
            if (split)
                for (const auto& v : split->voice)
                    if (v) n += machine(*v);
            return n;
        }
    };
    std::unique_ptr<Snapshot> snapshot() override {
        auto s = std::make_unique<Snap>();
        s->m = nes_.save_state(false);  // the frame run after restoring draws it
        if (module_) s->rt = runner_.save();
        if (split_) s->split = split_->save();
        return s;
    }
    bool restore(const Snapshot& base) override {
        const auto* s = dynamic_cast<const Snap*>(&base);
        if (!s || !s->m) return false;
        nes_.load_state(*s->m);
        if (module_) runner_.load(s->rt);
        hook_sound();
        if (split_) {
            if (s->split) split_->load(*s->split);
            else split_->resync();
        }
        audio_.clear();
        return true;
    }
    // The temporary state is run-ahead's: the frame between saving and loading it is the one
    // run ahead, which the sound voices sit out.
    bool save_temp_state() override {
        temp_ = nes_.save_state();
        if (module_) rt_temp_ = runner_.save();
        ahead_ = true;
        return true;
    }
    bool load_temp_state() override {
        ahead_ = false;
        if (!temp_) return false;
        nes_.load_state(*temp_);
        if (module_) runner_.load(rt_temp_);
        hook_sound();
        return true;
    }

    bool set_independent_sound(bool on) override {
        if (!split_) return false;
        split_on_ = on;
        return true;
    }
    bool independent_sound() const override { return split_ && split_on_; }
    bool set_no_slowdown(bool on) override {
        const std::vector<uint32_t>* loop = module_ ? wait_loop_for(game_) : nullptr;
        if (!loop) return false;
        nes_.set_no_slowdown(on, std::vector<uint16_t>(loop->begin(), loop->end()));
        return true;
    }
    bool no_slowdown() const override { return nes_.no_slowdown(); }
    // (Testing) frames that lagged since the game started being watched (set_no_slowdown).
    uint64_t lag_frames() const override { return nes_.lag_frames(); }
    bool set_infinite_lives(bool on) override {
        std::vector<uint16_t> pcs;
        nes::Nes::PcHook fn = nullptr;
        if (!module_ || !nes_lives_hooks(game_, pcs, fn)) return false;
        if (on) nes_.set_pc_hooks(std::move(pcs), fn, nullptr);
        else nes_.set_pc_hooks({}, nullptr, nullptr);
        if (on != lives_) patch_lives_data(on);
        lives_ = on;
        return true;
    }
    bool infinite_lives() const override { return lives_; }
    bool set_widescreen(bool on) override {
        if (!module_ || !nes_set_widescreen(game_, nes_, on)) return false;
        wide_ = on;
        return true;
    }
    bool widescreen() const override { return wide_; }
    void set_narrow_view(bool on) override { narrow_ = on; }
    std::vector<uint8_t> save_ram() override { return nes_.mapper()->save_data(); }
    bool load_save_ram(const std::vector<uint8_t>& d) override { return nes_.mapper()->load_save_data(d); }

    const uint8_t* system_ram(size_t* size) override {
        *size = 0x800;
        return nes_.ram();
    }

    nes::Nes* nes_machine() override { return &nes_; }

private:
    // Infinite lives' data patches (classic/lives.hpp): applied to the cartridge's program ROM,
    // or the original bytes put back.
    void patch_lives_data(bool on) {
        size_t size = 0;
        uint8_t* prg = nes_.mapper()->prg_rom(&size);
        if (!prg) return;
        if (!on) {
            for (const auto& [at, b] : lives_original_) prg[at] = b;
            lives_original_.clear();
            return;
        }
        for (const LivesDataPatch& p : nes_lives_data_patches(game_)) {
            std::vector<int> pat;
            std::istringstream ps(p.pattern);
            for (std::string t; ps >> t;) pat.push_back(t == "??" ? -1 : int(std::strtoul(t.c_str(), nullptr, 16)));
            for (size_t i = 0; i + pat.size() <= size; ++i) {
                bool ok = true;
                for (size_t j = 0; j < pat.size() && ok; ++j) ok = pat[j] < 0 || prg[i + j] == pat[j];
                if (!ok) continue;
                for (size_t k = 0; k < p.bytes.size(); ++k) {
                    const size_t at = i + size_t(p.at) + k;
                    lives_original_.emplace_back(at, prg[at]);
                    prg[at] = p.bytes[k];
                }
            }
        }
    }

    // The recompiled game calling its sound routine hands the voices its RAM and banks.
    void hook_sound() {
        if (!module_) return;
        rt::Rt& r = runner_.state();
        r.on_call = split_ ? &NesCore::on_sound_call : nullptr;
        r.call_watch = split_ ? split_->spec().play : 0;
        r.call_ctx = this;
    }
    static void on_sound_call(rt::Rt& r) {
        auto* self = static_cast<NesCore*>(r.call_ctx);
        if (!self || !self->split_ || self->ahead_) return;
        const SoundSplitSpec& sp = self->split_->spec();
        if (sp.play_rom >= 0 && self->nes_.mapper()->prg_offset(sp.play) != sp.play_rom) return;  // another bank there
        self->split_->game_calls(self->nes_);
    }

    GameId game_ = GameId::SMB1;
    nes::CartInfo cart_;
    std::unique_ptr<NesSoundSplit> split_;
    std::unique_ptr<NesSoundSplit::State> split_slot_;
    std::vector<float> split_audio_;
    bool split_on_ = false, ahead_ = false, lives_ = false, wide_ = false, narrow_ = false;
    std::vector<std::pair<size_t, uint8_t>> lives_original_;  // bytes the lives data patches replaced
    nes::Nes nes_;
    const rt::Module* module_ = nullptr;
    rt::Runner runner_;
    std::unique_ptr<nes::Nes::Snapshot> slot_;
    rt::Runner::Snapshot rt_slot_;
    std::unique_ptr<nes::Nes::Snapshot> temp_;  // run-ahead
    rt::Runner::Snapshot rt_temp_;
    std::vector<uint32_t> rgba_;
    std::vector<float> audio_;
    fs::path save_path_;
    uint64_t frames_ = 0;
    struct Sfx {
        std::vector<float> pcm;
        size_t at = size_t(-1);
    };
    std::array<Sfx, 3> sfx_;  // (bits of AbilityState::sfx)
};

}  // namespace

std::unique_ptr<ClassicCore> make_nes_vault_core(const std::vector<uint8_t>& ines, const std::string& key,
                                                 const fs::path& save_dir, std::string* error) {
    nes::CartInfo cart;
    if (!nes::parse_ines(ines, cart, error)) return nullptr;
    auto core = std::make_unique<NesCore>();
    if (!core->init_cart(std::move(cart), key, save_dir, error)) return nullptr;
    return core;
}

bool has_recompilation(GameId game) {
    if (game == GameId::SMW) return rt816::module_functions(rt816::kModule_smw) > 0;
    return recompilation_for(game) != nullptr;
}
const rt::Module* recompiled_module(GameId game) { return recompilation_for(game); }

std::unique_ptr<ClassicCore> make_classic_core(const RomSet& roms, GameId game, const fs::path& save_dir,
                                               bool recompiled, std::string* error) {
    if (game == GameId::SMW) return make_snes_core(roms, game, save_dir, recompiled, error);
    if (!is_nes_game(game)) {
        if (error) *error = "not a playable game";
        return nullptr;
    }
    auto core = std::make_unique<NesCore>();
    const rt::Module* module = recompiled ? recompilation_for(game) : nullptr;
    if (recompiled && !module) {
        if (error) *error = "no recompilation of this game was built";
        return nullptr;
    }
    if (!core->init(roms, game, save_dir, module, error)) return nullptr;
    return core;
}

}  // namespace smbg
