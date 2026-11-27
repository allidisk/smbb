// ClassicCore for the NES / FDS games (our own emulator in nes/).
#include <fstream>

#include "classic/core.hpp"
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
        nes::CartInfo cart;
        if (!make_nes_cart(roms, game, cart, error)) return false;
        const KnownRom* info = find_known_by_id(game);
        return init_cart(std::move(cart), info ? info->key : "game", save_dir, error);
    }

    // Any cartridge (Vault games): `save_key` names its battery save file.
    bool init_cart(nes::CartInfo cart, const std::string& save_key, const fs::path& save_dir, std::string* error) {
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
        return true;
    }

    void power() override {
        nes_.power();
        if (module_) runner_.attach(&nes_, *module_);
    }
    void reset() override {
        if (module_) runner_.reset();
        else nes_.reset();
    }
    void run_frame() override {
        if (module_) runner_.run_frame();
        else nes_.run_frame();
        auto& s = nes_.apu().samples();
        for (float v : s) audio_.push_back(v * 1.6f);  // the NES mix peaks well below full scale
        s.clear();
        if (++frames_ % 60 == 0 && nes_.mapper()->save_dirty()) flush_save();
    }
    void set_buttons(uint16_t b) override { nes_.set_buttons(0, uint8_t(b)); }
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
        return true;
    }
    bool load_state() override {
        if (!slot_) return false;
        nes_.load_state(*slot_);
        if (module_) runner_.load(rt_slot_);
        audio_.clear();
        return true;
    }
    bool has_state() const override { return slot_ != nullptr; }
    bool save_temp_state() override {
        temp_ = nes_.save_state();
        if (module_) rt_temp_ = runner_.save();
        return true;
    }
    bool load_temp_state() override {
        if (!temp_) return false;
        nes_.load_state(*temp_);
        if (module_) runner_.load(rt_temp_);
        return true;
    }

    const uint8_t* system_ram(size_t* size) override {
        *size = 0x800;
        return nes_.ram();
    }

    nes::Nes& nes() { return nes_; }

private:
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
