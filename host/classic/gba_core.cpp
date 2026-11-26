// Game Boy Advance for the Vault: mGBA (MPL-2.0), built as a library (cmake/mgba.cmake).
// Boots through the real BIOS (ROMs/BIOS/GBA.bin) for the authentic startup screen.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "classic/core.hpp"

#undef __USE_MINGW_ANSI_STDIO  // mGBA sets its own
#include <mgba/core/blip_buf.h>
#include <mgba/core/core.h>
#include <mgba/core/log.h>
#include <mgba/gba/core.h>
#include <mgba-util/vfs.h>

namespace fs = std::filesystem;

namespace smbg {
namespace {

constexpr int kWidth = 240, kHeight = 160;
constexpr int kRate = 48000;
constexpr double kFrameHz = 16777216.0 / 280896.0;  // ~59.73

// mGBA logs every stubbed I/O write; keep only real errors.
void quiet_log(mLogger*, int, mLogLevel level, const char* fmt, va_list args) {
    if (!(level & (mLOG_FATAL | mLOG_ERROR))) return;
    std::fputs("mGBA: ", stderr);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
}
mLogger g_quiet_logger{quiet_log, nullptr};

class GbaCore final : public ClassicCore {
public:
    ~GbaCore() override {
        if (core_) {
            flush_save();
            core_->deinit(core_);
        }
    }

    bool init(const std::vector<uint8_t>& rom, const std::vector<uint8_t>& bios, const std::string& key,
              const fs::path& save_dir, std::string* error) {
        if (bios.empty()) {
            if (error) *error = "needs the Game Boy Advance BIOS (ROMs\\BIOS\\GBA.bin)";
            return false;
        }
        mLogSetDefaultLogger(&g_quiet_logger);
        core_ = GBACoreCreate();
        if (!core_ || !core_->init(core_)) {
            core_ = nullptr;
            if (error) *error = "mGBA failed to start";
            return false;
        }
        mCoreInitConfig(core_, nullptr);  // in-memory only: nothing read from or written to disk
        core_->opts.skipBios = false;
        core_->opts.useBios = true;
        core_->setVideoBuffer(core_, raw_.data(), kWidth);
        core_->setAudioBufferSize(core_, 2048);
        for (int ch = 0; ch < 2; ++ch) blip_set_rates(core_->getAudioChannel(core_, ch), core_->frequency(core_), kRate);

        // mGBA keeps its own copies of these (VFileMemChunk copies).
        if (!core_->loadROM(core_, VFileMemChunk(rom.data(), rom.size()))) {
            if (error) *error = "mGBA couldn't load the ROM";
            return false;
        }
        if (!core_->loadBIOS(core_, VFileMemChunk(bios.data(), bios.size()), 0)) {
            if (error) *error = "mGBA rejected the BIOS";
            return false;
        }

        std::error_code ec;
        fs::create_directories(save_dir, ec);
        save_path_ = save_dir / (key + ".sav");
        std::vector<uint8_t> s;
        if (std::ifstream f(save_path_, std::ios::binary); f) s.assign(std::istreambuf_iterator<char>(f), {});
        // The save lives in a growable memory file; flush_save() writes it out when it changes.
        core_->loadSave(core_, VFileMemChunk(s.empty() ? nullptr : s.data(), s.size()));
        last_save_ = s;
        core_->reset(core_);
        return true;
    }

    void power() override { core_->reset(core_); }
    void reset() override { core_->reset(core_); }

    void run_frame() override {
        core_->runFrame(core_);
        // mGBA writes 0x00BBGGRR; the session wants 0x00RRGGBB.
        for (size_t i = 0; i < frame_.size(); ++i) {
            const uint32_t c = raw_[i];
            frame_[i] = ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
        }
        blip_t* l = core_->getAudioChannel(core_, 0);
        blip_t* r = core_->getAudioChannel(core_, 1);
        const int n = blip_samples_avail(l);
        if (n > 0) {
            pcm_.resize(size_t(n) * 2);
            blip_read_samples(l, pcm_.data(), n, 1);
            blip_read_samples(r, pcm_.data() + 1, n, 1);
            for (int16_t v : pcm_) audio_.push_back(v / 32768.0f);
        }
        if (++frames_ % 60 == 0) flush_save();
    }

    void set_buttons(uint16_t b) override {
        // SNES-style bits, laid out like the NES games: bottom/right face buttons (SNES B/A)
        // = GBA A (jump), left/top (SNES Y/X) = GBA B (run); shoulders = L/R.
        auto bit = [&](int n) { return uint32_t((b >> n) & 1); };
        uint32_t keys = 0;
        keys |= (bit(0) | bit(8)) << 0;   // A
        keys |= (bit(1) | bit(9)) << 1;   // B
        keys |= bit(2) << 2;              // Select
        keys |= bit(3) << 3;              // Start
        keys |= bit(7) << 4;              // Right
        keys |= bit(6) << 5;              // Left
        keys |= bit(4) << 6;              // Up
        keys |= bit(5) << 7;              // Down
        keys |= bit(11) << 8;             // R
        keys |= bit(10) << 9;             // L
        core_->setKeys(core_, keys);
    }

    Video video() override { return Video{frame_.data(), kWidth, kHeight, kWidth, PixelFormat::XRGB8888}; }
    Crop visible() const override { return Crop{0, 0, kWidth, kHeight}; }
    double display_aspect() const override { return 3.0 / 2.0; }
    double frame_hz() const override { return kFrameHz; }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 2; }
    int audio_rate() const override { return kRate; }

    void flush_save() override {
        void* data = nullptr;
        const size_t n = core_->savedataClone(core_, &data);
        if (!data) return;
        std::vector<uint8_t> buf(static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + n);
        std::free(data);
        if (buf.empty() || buf == last_save_) return;
        std::ofstream f(save_path_, std::ios::binary | std::ios::trunc);
        if (f.write(reinterpret_cast<const char*>(buf.data()), std::streamsize(buf.size()))) last_save_ = std::move(buf);
    }

    bool supports_states() const override { return true; }
    bool save_state() override {
        slot_.resize(core_->stateSize(core_));
        return core_->saveState(core_, slot_.data());
    }
    bool load_state() override {
        if (slot_.empty() || !core_->loadState(core_, slot_.data())) return false;
        audio_.clear();
        return true;
    }
    bool has_state() const override { return !slot_.empty(); }

    const uint8_t* system_ram(size_t* size) override {
        return static_cast<const uint8_t*>(core_->getMemoryBlock(core_, 0x2 /* REGION_WORKING_RAM */, size));
    }

private:
    mCore* core_ = nullptr;
    std::vector<uint32_t> raw_ = std::vector<uint32_t>(kWidth * kHeight);
    std::vector<uint32_t> frame_ = std::vector<uint32_t>(kWidth * kHeight);
    std::vector<int16_t> pcm_;
    std::vector<float> audio_;
    fs::path save_path_;
    std::vector<uint8_t> last_save_, slot_;
    uint64_t frames_ = 0;
};

}  // namespace

std::unique_ptr<ClassicCore> make_gba_core(const std::vector<uint8_t>& rom, const std::vector<uint8_t>& bios,
                                           const std::string& key, const fs::path& save_dir, std::string* error) {
    auto core = std::make_unique<GbaCore>();
    if (!core->init(rom, bios, key, save_dir, error)) return nullptr;
    return core;
}

}  // namespace smbg
