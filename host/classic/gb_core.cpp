// Game Boy / Game Boy Color for the Vault: SameBoy (MIT), the copy bundled with bsnes.
// Boots through the real boot ROMs (ROMs/BIOS) for the authentic startup screens.
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "gb.h"  // SameBoy (bsnes/gb/Core)

namespace fs = std::filesystem;

namespace smbg {
namespace {

constexpr int kWidth = 160, kHeight = 144;
constexpr double kFrameHz = 4194304.0 / 70224.0;  // ~59.73

class GbCore final : public ClassicCore {
public:
    ~GbCore() override {
        if (gb_) {
            flush_save();
            GB_free(gb_);
            GB_dealloc(gb_);
        }
    }

    bool init(const std::vector<uint8_t>& rom, bool color, const std::vector<uint8_t>& boot, const std::string& key,
              const fs::path& save_dir, std::string* error) {
        if (boot.empty()) {
            if (error)
                *error = color ? "needs the Game Boy Color boot ROM (ROMs\\BIOS\\GBC.bin)"
                               : "needs the Game Boy boot ROM (ROMs\\BIOS\\GB.bin)";
            return false;
        }
        boot_ = boot;
        rom_ = rom;
        gb_ = GB_init(GB_alloc(), color ? GB_MODEL_CGB_E : GB_MODEL_DMG_B);
        GB_set_user_data(gb_, this);
        GB_set_boot_rom_load_callback(gb_, &GbCore::boot_cb);
        GB_set_rgb_encode_callback(gb_, &GbCore::rgb_cb);
        GB_set_pixels_output(gb_, frame_.data());
        GB_set_sample_rate(gb_, 48000);
        GB_apu_set_sample_callback(gb_, &GbCore::sample_cb);
        GB_set_highpass_filter_mode(gb_, GB_HIGHPASS_ACCURATE);
        GB_set_color_correction_mode(gb_, GB_COLOR_CORRECTION_MODERN_BALANCED);
        if (!color) GB_set_palette(gb_, &GB_PALETTE_DMG);  // the original green-tinted screen
        GB_set_border_mode(gb_, GB_BORDER_NEVER);
        GB_load_boot_rom_from_buffer(gb_, boot_.data(), boot_.size());
        GB_load_rom_from_buffer(gb_, rom_.data(), rom_.size());

        std::error_code ec;
        fs::create_directories(save_dir, ec);
        save_path_ = save_dir / (key + ".sav");
        std::ifstream f(save_path_, std::ios::binary);
        if (f) {
            std::vector<uint8_t> s((std::istreambuf_iterator<char>(f)), {});
            if (!s.empty()) GB_load_battery_from_buffer(gb_, s.data(), s.size());
        }
        snapshot_battery();
        return true;
    }

    void power() override { GB_reset(gb_); }
    void reset() override { GB_reset(gb_); }
    void run_frame() override {
        GB_run_frame(gb_);
        if (++frames_ % 60 == 0) flush_save();
    }

    void set_buttons(uint16_t b) override {
        // SNES-style bits, positional: B (bottom) = GB B, A (right) = GB A; Y/X as extras.
        auto bit = [&](int n) { return (b >> n) & 1; };
        GB_set_key_state(gb_, GB_KEY_B, bit(0) || bit(1));
        GB_set_key_state(gb_, GB_KEY_A, bit(8) || bit(9));
        GB_set_key_state(gb_, GB_KEY_SELECT, bit(2));
        GB_set_key_state(gb_, GB_KEY_START, bit(3));
        GB_set_key_state(gb_, GB_KEY_UP, bit(4));
        GB_set_key_state(gb_, GB_KEY_DOWN, bit(5));
        GB_set_key_state(gb_, GB_KEY_LEFT, bit(6));
        GB_set_key_state(gb_, GB_KEY_RIGHT, bit(7));
    }

    Video video() override { return Video{frame_.data(), kWidth, kHeight, kWidth, PixelFormat::XRGB8888}; }
    Crop visible() const override { return Crop{0, 0, kWidth, kHeight}; }
    double display_aspect() const override { return 10.0 / 9.0; }
    double frame_hz() const override { return kFrameHz; }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 2; }
    int audio_rate() const override { return 48000; }

    void flush_save() override {
        const int n = GB_save_battery_size(gb_);
        if (n <= 0) return;
        std::vector<uint8_t> buf(static_cast<size_t>(n));
        GB_save_battery_to_buffer(gb_, buf.data(), buf.size());
        if (buf == last_battery_) return;
        std::ofstream f(save_path_, std::ios::binary | std::ios::trunc);
        if (f.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()))) last_battery_ = buf;
    }

    bool supports_states() const override { return true; }
    bool save_state() override {
        slot_.resize(GB_get_save_state_size(gb_));
        GB_save_state_to_buffer(gb_, slot_.data());
        return true;
    }
    bool load_state() override {
        if (slot_.empty() || GB_load_state_from_buffer(gb_, slot_.data(), slot_.size()) != 0) return false;
        audio_.clear();
        return true;
    }
    bool has_state() const override { return !slot_.empty(); }

    const uint8_t* system_ram(size_t* size) override {
        uint16_t bank = 0;
        return static_cast<const uint8_t*>(GB_get_direct_access(gb_, GB_DIRECT_ACCESS_RAM, size, &bank));
    }

private:
    void snapshot_battery() {
        const int n = GB_save_battery_size(gb_);
        if (n <= 0) return;
        last_battery_.resize(size_t(n));
        GB_save_battery_to_buffer(gb_, last_battery_.data(), last_battery_.size());
    }

    static GbCore* self(GB_gameboy_t* gb) { return static_cast<GbCore*>(GB_get_user_data(gb)); }
    static void boot_cb(GB_gameboy_t* gb, GB_boot_rom_t) {
        // Whatever boot ROM SameBoy asks for, use the user's real one.
        GbCore* s = self(gb);
        GB_load_boot_rom_from_buffer(gb, s->boot_.data(), s->boot_.size());
    }
    static uint32_t rgb_cb(GB_gameboy_t*, uint8_t r, uint8_t g, uint8_t b) {
        return (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;  // XRGB8888
    }
    static void sample_cb(GB_gameboy_t* gb, GB_sample_t* s) {
        auto& a = self(gb)->audio_;
        a.push_back(s->left / 32768.0f);
        a.push_back(s->right / 32768.0f);
    }

    GB_gameboy_t* gb_ = nullptr;
    std::vector<uint8_t> rom_, boot_;
    std::vector<uint32_t> frame_ = std::vector<uint32_t>(kWidth * kHeight);
    std::vector<float> audio_;
    fs::path save_path_;
    std::vector<uint8_t> last_battery_, slot_;
    uint64_t frames_ = 0;
};

}  // namespace

std::unique_ptr<ClassicCore> make_gb_core(const std::vector<uint8_t>& rom, bool color,
                                          const std::vector<uint8_t>& boot_rom, const std::string& key,
                                          const fs::path& save_dir, std::string* error) {
    auto core = std::make_unique<GbCore>();
    if (!core->init(rom, color, boot_rom, key, save_dir, error)) return nullptr;
    return core;
}

}  // namespace smbg
