// ClassicCore for Super Mario World: bsnes, statically linked, driven through its
// libretro interface. libretro cores are process-wide singletons, so only one
// SnesCore may exist at a time.
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <process.h>  // _getpid
#include <string>

#include "classic/abilities.hpp"
#include "classic/core.hpp"
#include "classic/lives.hpp"
#include "classic/widescreen.hpp"
#include "classic/no_slowdown.hpp"
#include "classic/snes_sound_split.hpp"
#include "libretro.h"
#include "runtime/snes/runner.hpp"
#include "snes/capture.hpp"

// Patched into bsnes's libretro front-end (cmake/bsnes.cmake).
RETRO_API size_t smbg_serialize_nosync(void* data, size_t capacity);
RETRO_API void smbg_audio_flush(bool keep);

namespace fs = std::filesystem;

namespace smbg {
namespace {

class SnesCore;
SnesCore* g_active = nullptr;
bool g_core_initialized = false;

// Accuracy settings: every speed hack off, no enhancements. Entropy "None" makes runs
// reproducible (needed later to verify the recompilation against this core).
const std::map<std::string, std::string> kOptions = {
    {"bsnes_aspect_ratio", "8:7"},
    {"bsnes_blur_emulation", "OFF"},
    {"bsnes_entropy", "None"},
    {"bsnes_hotfixes", "OFF"},
    {"bsnes_cpu_overclock", "100"},
    {"bsnes_cpu_fastmath", "OFF"},
    {"bsnes_cpu_sa1_overclock", "100"},
    {"bsnes_cpu_sfx_overclock", "100"},
    {"bsnes_ppu_fast", "OFF"},
    {"bsnes_ppu_deinterlace", "ON"},
    {"bsnes_ppu_no_sprite_limit", "OFF"},
    {"bsnes_ppu_no_vram_blocking", "OFF"},
    {"bsnes_ppu_show_overscan", "OFF"},
    {"bsnes_mode7_scale", "1x"},
    {"bsnes_mode7_perspective", "OFF"},
    {"bsnes_mode7_supersample", "OFF"},
    {"bsnes_mode7_mosaic", "ON"},
    {"bsnes_dsp_fast", "OFF"},
    {"bsnes_dsp_cubic", "OFF"},
    {"bsnes_dsp_echo_shadow", "OFF"},
    {"bsnes_coprocessor_delayed_sync", "OFF"},
    {"bsnes_coprocessor_prefer_hle", "OFF"},
    {"bsnes_run_ahead_frames", "OFF"},
    {"bsnes_video_filter", "None"},
};

class SnesCore final : public ClassicCore {
public:
    ~SnesCore() override {
        if (loaded_) {
            flush_save();
            retro_unload_game();
        }
        if (recompiled_) {
            rt816::set_no_slowdown(false, {});  // (process-wide: not for the next game)
            rt816::set_pc_hooks({}, nullptr, nullptr);
            rt816::set_wide_hooks({}, nullptr);
            rt816::install(nullptr);
        }
        if (capturing_) rt816::set_ppu_capture(nullptr);
        if (split_) rt816::set_apu_port_log(nullptr);
        rt816::set_run_ahead_frame(false);
        rt816::set_ppu_drawing(true);
        if (!rom_path_.empty()) {  // the private ROM copy and its per-process folder
            std::error_code ec;
            fs::remove(rom_path_, ec);
            fs::remove(fs::path(rom_path_).parent_path(), ec);  // only if empty
        }
        if (g_active == this) g_active = nullptr;
    }

    // `recompiled`: run the static recompilation (games/smw) on bsnes's hardware instead of
    // bsnes's own CPU interpreter.
    bool init(const RomSet& roms, GameId game, const fs::path& save_dir, bool recompiled, std::string* error) {
        const LoadedRom* rom = roms.get(game);
        if (!rom) {
            if (error) *error = "ROM not found";
            return false;
        }
        if (recompiled) {
            if (rt816::module_functions(rt816::kModule_smw) == 0) {
                if (error) *error = "no recompilation of Super Mario World was built";
                return false;
            }
            rt816::install(&rt816::kModule_smw);  // read by bsnes's CPU when the game powers on
            recompiled_ = true;
        }
        const bool ok = init_rom(rom->data, "smw", save_dir, false, error);
        // Independent music and sound effects: the voices follow the game's sound traffic from
        // power-on (they have to see its uploads), whether or not they're heard.
        if (ok) {
            if (const SnesSoundSplitSpec* spec = snes_sound_split_smw()) {
                auto sp = std::make_unique<SnesSoundSplit>();
                if (sp->init(*spec, rt816::ipl_rom())) {
                    split_ = std::move(sp);
                    rt816::set_apu_port_log(&port_log_);
                }
            }
        }
        if (!ok && recompiled_) {
            rt816::install(nullptr);
            recompiled_ = false;
        }
        return ok;
    }

    // Any Super NES game. `key` names the private ROM copy and the battery save (<key>.srm).
    // `vault`: bsnes' own default profile for games played as-is in the Vault: built-in
    // re-implementations of add-on chips (e.g. Super Mario Kart's DSP-1) instead of firmware
    // dumps, plus the fast PPU, fast DSP and delayed co-processor sync. Those cut Yoshi's
    // Island's busiest scenes from ~12 ms (spikes to ~37 ms) to ~3.5 ms per frame. Super Mario
    // World keeps the accuracy profile: the recompilation is verified against it frame by frame.
    bool init_rom(const std::vector<uint8_t>& data, const std::string& key, const fs::path& save_dir,
                  bool vault, std::string* error) {
        auto fail = [&](const std::string& m) {
            if (error) *error = m;
            return false;
        };
        if (g_active) return fail("another Super NES game is already running");
        vault_ = vault;

        std::error_code ec;
        fs::create_directories(save_dir, ec);
        save_dir_ = save_dir.string();

        // bsnes loads from a path and names its save after it: give it a private copy of
        // the ROM called <key>.sfc, so the battery save becomes <save_dir>/<key>.srm.
        // Per process, so two copies of the app (or parallel tests) never share the file.
        const fs::path tmp = fs::temp_directory_path(ec) / "SuperMarioBeginnings" / ("run-" + std::to_string(_getpid()));
        fs::create_directories(tmp, ec);
        rom_path_ = (tmp / (key + ".sfc")).string();
        {
            std::ofstream f(rom_path_, std::ios::binary | std::ios::trunc);
            if (!f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size())))
                return fail("could not write the temporary ROM copy");
        }
        srm_path_ = save_dir / (key + ".srm");
        system_dir_ = tmp.string();

        g_active = this;
        retro_set_environment(&SnesCore::env);
        if (!g_core_initialized) {
            retro_init();
            g_core_initialized = true;
        }
        retro_set_video_refresh(&SnesCore::video_cb);
        retro_set_audio_sample(&SnesCore::audio_cb);
        retro_set_audio_sample_batch(&SnesCore::audio_batch_cb);
        retro_set_input_poll(&SnesCore::input_poll_cb);
        retro_set_input_state(&SnesCore::input_state_cb);
        retro_set_controller_port_device(0, RETRO_DEVICE_JOYPAD);

        retro_game_info info{};
        info.path = rom_path_.c_str();
        info.data = data.data();
        info.size = data.size();
        if (!retro_load_game(&info)) {
            g_active = nullptr;
            return fail("bsnes could not load the game");
        }
        loaded_ = true;

        retro_system_av_info av{};
        retro_get_system_av_info(&av);
        fps_ = av.timing.fps > 0 ? av.timing.fps : 60.0988;
        rate_ = av.timing.sample_rate > 0 ? int(av.timing.sample_rate) : 48000;

        snapshot_sram();
        frame_.assign(256 * 224, 0);
        width_ = 256;
        height_ = 224;
        pitch_ = 256;
        return true;
    }

    void power() override {
        retro_reset();
        port_log_.clear();
        if (split_) split_->reset();
    }
    void reset() override {
        retro_reset();
        port_log_.clear();
        if (split_) split_->reset();  // the sound chip restarts with the console
    }
    void run_frame() override {
        retro_run();
        smbg_audio_flush(true);  // this frame's samples, all of them, now
        // The voices: not for the frame run ahead (which the sound ports log skips anyway).
        if (split_ && !ahead_) {
            split_audio_.clear();
            const bool upload = split_->uploads(port_log_);
            if (upload) rt816::spc_image(spc_image_);
            split_->run_frame(port_log_, upload ? &spc_image_ : nullptr, split_audio_);
            if (split_on_) audio_.swap(split_audio_);  // the real sound chip still runs; it just isn't heard
        }
        port_log_.clear();
        if (++frames_ % 60 == 0) flush_save();
        hide_castle_intro_line();
        remember_yoshi_message();
        if (capture_) {
            if (wide_) smw_wide_fill(*capture_);
            else capture_->wide = {};
            if (recompiled_) smw_iris_fill(*capture_);
            else capture_->iris = {};
        }
    }
    // Widescreen (classic/widescreen.hpp): recompiled only.
    bool set_widescreen(bool on) override {
        if (!recompiled_) return false;
        wide_ = on;
        smw_set_widescreen(on);
        return true;
    }
    bool widescreen() const override { return wide_; }
    bool wide_ = false;
    // SMW's castle intro (Mario walking up to the gate) draws its background on 223 of the 224
    // lines: the last one shows the layer's top row (sky), which a TV's overscan hid. While it
    // plays (in a level, PlayerAnimation $71 = $0A), the last line repeats the one above, in
    // the picture and in the frame capture the enhanced renderer draws from.
    void hide_castle_intro_line() {
        if (vault_ || music_) return;
        size_t n = 0;
        const uint8_t* ram = system_ram(&n);
        if (!ram || n < 0x200 || ram[0x0100] != 0x14 || ram[0x0071] != 0x0A) return;
        const int per = height_ / 224;  // rows per picture line (2 if interlaced)
        if (per >= 1 && int(frame_.size()) >= width_ * height_)
            for (int k = 0; k < per; ++k)
                std::memcpy(&frame_[size_t(height_ - per + k) * width_], &frame_[size_t(height_ - 2 * per + k) * width_],
                            size_t(width_) * 4);
        if (capture_) {
            auto& last = capture_->lines[snes::kLines - 1];  // (line v is picture row v - 1)
            last = capture_->lines[snes::kLines - 2];
            for (auto& b : last.bg) b.vofs = uint16_t(b.vofs - 1);  // the row the line above shows
            last.m7vofs = int16_t(last.m7vofs - 1);
        }
    }
    // Yoshi's "thank you" message shows the first time he hatches on the main map, then
    // $0EF8 is set; that flag isn't saved, so in the original it came back every time the game
    // was turned on. Here it's kept per file, in save RAM the game doesn't use ($700000 +
    // kYoshiSeen + file). A file with no exits yet ($1F2E = 0: a new one) forgets it.
    // Recompiled only, like the other enhancements.
    static constexpr size_t kYoshiSeen = 0x7F0;
    static constexpr uint8_t kSeen = 0x5A;
    void remember_yoshi_message() {
        if (!recompiled_ || vault_ || music_) return;
        const size_t n = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM), sn = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        auto* ram = static_cast<uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
        auto* sram = static_cast<uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        if (!ram || n < 0x2000 || !sram || sn < kYoshiSeen + 3) return;
        // On the map or in a level (by then the file is in $1EA2-$1F2E; it's copied there while
        // the map loads, $00A195).
        if ((ram[0x0100] != 0x0E && ram[0x0100] != 0x14) || ram[0x010A] > 2) return;
        // (Unused save RAM is $FF, so only kSeen counts.)
        uint8_t& seen = sram[kYoshiSeen + ram[0x010A]];
        if (ram[0x0EF8]) seen = kSeen;
        else if (!ram[0x1F2E]) { if (seen == kSeen) seen = 0; }
        else if (seen == kSeen) ram[0x0EF8] = 1;
    }
    void set_buttons(uint16_t b) override {
        buttons_ = uint16_t(b & 0x0FFF);
        const uint8_t on = recompiled_ ? uint8_t(smw_abilities_from_bits(b) & abilities()) : 0;
        if (on != abilities_on_) {
            abilities_on_ = on;
            update_hooks();
        }
    }

    Video video() override { return Video{frame_.data(), width_, height_, pitch_, PixelFormat::XRGB8888}; }
    Crop visible() const override { return Crop{0, 0, width_, height_}; }  // whole frame (bsnes already crops overscan)
    double frame_hz() const override { return fps_; }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 2; }
    int audio_rate() const override { return rate_; }

    void flush_save() override {
        // Write the battery RAM only when it changed (bsnes also writes it on unload).
        const size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        const auto* p = static_cast<const uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        if (!p || !n) return;
        if (last_sram_.size() == n && std::memcmp(last_sram_.data(), p, n) == 0) return;
        std::ofstream f(srm_path_, std::ios::binary | std::ios::trunc);
        if (f.write(reinterpret_cast<const char*>(p), std::streamsize(n))) last_sram_.assign(p, p + n);
    }

    // The recompiled game's state includes its native call stack (on bsnes's CPU coroutine),
    // so it uses bsnes's unsynchronized states, which store the coroutine stacks as is. Those
    // are only valid for this session (in memory), which is all F5/F8 and run-ahead need.
    bool supports_states() const override { return true; }
    bool save_state() override {
        if (!save_to(slot_)) return false;
        split_slot_ = split_ ? split_->save() : nullptr;
        return true;
    }
    bool load_state() override {
        if (!load_from(slot_)) return false;
        if (split_ && split_slot_) split_->load(*split_slot_);
        port_log_.clear();
        return true;
    }
    bool set_independent_sound(bool on) override {
        if (!split_) return false;
        split_on_ = on;
        return true;
    }
    bool independent_sound() const override { return split_ && split_on_; }
    // No slowdown (classic/no_slowdown.hpp): recompiled only.
    bool set_no_slowdown(bool on) override {
        const std::vector<uint32_t>* loop = recompiled_ ? wait_loop_for(GameId::SMW) : nullptr;
        if (!loop) return false;
        rt816::set_no_slowdown(on, *loop);
        return true;
    }
    bool no_slowdown() const override { return recompiled_ && rt816::no_slowdown(); }
    uint64_t lag_frames() const override { return rt816::lag_frames(); }
    // Infinite lives (classic/lives.hpp): recompiled only.
    bool set_infinite_lives(bool on) override {
        if (!recompiled_) return false;
        lives_ = on;
        update_hooks();
        return true;
    }
    // The instruction hooks: infinite lives' and the abilities' (only while some are on, so with
    // none the game runs untouched).
    void update_hooks() {
        std::vector<uint32_t> pcs;
        lives_fn_ = nullptr;
        if (lives_) smw_lives_hooks(pcs, lives_fn_);
        if (!lives_) pcs.clear();
        if (abilities_on_)
            for (uint32_t pc : smw_ability_pcs()) pcs.push_back(pc);
        if (pcs.empty()) rt816::set_pc_hooks({}, nullptr, nullptr);
        else rt816::set_pc_hooks(std::move(pcs), &SnesCore::hook, this);
    }
    static void hook(void* ctx, uint32_t pc) {
        auto* self = static_cast<SnesCore*>(ctx);
        if (self->abilities_on_ && smw_ability_hook(pc, self->abilities_on_)) return;
        if (self->lives_fn_) self->lives_fn_(nullptr, pc);
    }
    // Ability backports (classic/abilities.hpp; abilities_smw.cpp): recompiled only.
    uint8_t abilities() const override { return recompiled_ && !vault_ && !music_ ? uint8_t(kWallJump | kGroundPound | kStepDown | kFlutter) : 0; }
    uint16_t ability_bits(uint8_t a) const override { return smw_ability_bits(a); }
    bool infinite_lives() const override { return lives_; }
    std::vector<uint8_t> save_ram() override {
        const size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        const auto* p = static_cast<const uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        return p && n ? std::vector<uint8_t>(p, p + n) : std::vector<uint8_t>{};
    }
    bool load_save_ram(const std::vector<uint8_t>& d) override {
        const size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        auto* p = static_cast<uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        if (!p || d.size() != n) return false;
        std::copy(d.begin(), d.end(), p);
        return true;
    }
    // The temporary state is run-ahead's: the frame between saving it and loading it is the one
    // run ahead, which makes no sound (see rt816::set_run_ahead_frame).
    bool save_temp_state() override {
        if (!save_to(temp_)) return false;
        rt816::set_run_ahead_frame(true);
        ahead_ = true;
        return true;
    }
    bool load_temp_state() override {
        rt816::set_run_ahead_frame(false);
        ahead_ = false;
        port_log_.clear();
        return load_from(temp_);
    }
    // Needs the accurate PPU (Super Mario World's profile; the Vault and Jukebox use the fast one).
    bool set_snes_capture(snes::FrameCapture* c, bool ppu_draws) override {
        if (vault_ || music_) return false;
        rt816::set_ppu_capture(c);
        rt816::set_ppu_drawing(ppu_draws);
        capturing_ = c != nullptr;
        capture_ = c;
        return true;
    }

    bool has_state() const override { return slot_.len > 0; }
    // Rewind: the same as a quick save, any number of them, each trimmed to its length.
    struct Snap;  // (defined below, after State)
    std::unique_ptr<Snapshot> snapshot() override {
        if (vault_ || music_) return nullptr;
        if (!save_to(scratch_)) return nullptr;
        auto s = std::make_unique<Snap>();
        s->st.buf.assign(scratch_.buf.begin(), scratch_.buf.begin() + ptrdiff_t(scratch_.len));
        s->st.len = scratch_.len;
        s->st.rt = scratch_.rt;
        if (split_) s->split = split_->save();
        return s;
    }
    bool restore(const Snapshot& base) override {
        const auto* s = dynamic_cast<const Snap*>(&base);
        if (!s || !load_from(s->st)) return false;
        if (split_ && s->split) split_->load(*s->split);
        port_log_.clear();
        return true;
    }

    const uint8_t* system_ram(size_t* size) override {
        *size = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
        return static_cast<const uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM));
    }

private:
    // A state in memory. The recompiled game's states vary in length (only the live part of
    // each coroutine stack is stored), so the buffer keeps its largest size.
    struct State {
        std::vector<uint8_t> buf;
        size_t len = 0;
        rt816::RtState rt;
    };
public:
    struct Snap : Snapshot {
        State st;
        std::unique_ptr<SnesSoundSplit::State> split;
        size_t bytes() const override {
            size_t n = sizeof(*this) + st.buf.capacity();
            if (split) n += split->voice[0].size() + split->voice[1].size() + split->hist.size() * sizeof(float);
            return n;
        }
    };
private:
    bool save_to(State& st) {
        if (recompiled_) {
            size_t n = smbg_serialize_nosync(st.buf.data(), st.buf.size());
            if (!n) return false;
            if (n > st.buf.size()) {  // didn't fit: grow, then save
                st.buf.resize(n + n / 4);
                n = smbg_serialize_nosync(st.buf.data(), st.buf.size());
                if (!n || n > st.buf.size()) return false;
            }
            st.len = n;
            st.rt = rt816::rt_state();
            return true;
        }
        const size_t n = retro_serialize_size();
        if (!n) return false;
        st.buf.resize(n);
        if (!retro_serialize(st.buf.data(), n)) return false;
        st.len = n;
        return true;
    }
    bool load_from(const State& st) {
        if (!st.len || !retro_unserialize(st.buf.data(), st.len)) return false;
        smbg_audio_flush(false);
        if (recompiled_) rt816::set_rt_state(st.rt);
        audio_.clear();
        return true;
    }

    void snapshot_sram() {
        const size_t n = retro_get_memory_size(RETRO_MEMORY_SAVE_RAM);
        const auto* p = static_cast<const uint8_t*>(retro_get_memory_data(RETRO_MEMORY_SAVE_RAM));
        if (p && n) last_sram_.assign(p, p + n);
    }

    // ---- libretro callbacks --------------------------------------------------
    static void log_cb(enum retro_log_level level, const char* fmt, ...) {
        if (level < RETRO_LOG_WARN) return;
        va_list ap;
        va_start(ap, fmt);
        std::vfprintf(stderr, fmt, ap);
        va_end(ap);
    }

    static bool env(unsigned cmd, void* data) {
        SnesCore* self = g_active;
        switch (cmd) {
            case RETRO_ENVIRONMENT_GET_VARIABLE: {
                auto* v = static_cast<retro_variable*>(data);
                // Jukebox: nobody sees the picture, so the fast PPU; the sound stays exact.
                if (self && self->music_ && v->key && std::strcmp(v->key, "bsnes_ppu_fast") == 0) {
                    v->value = "ON";
                    return true;
                }
                if (self && self->vault_ && v->key) {
                    static const char* kVaultOn[] = {"bsnes_coprocessor_prefer_hle", "bsnes_ppu_fast", "bsnes_dsp_fast",
                                                     "bsnes_coprocessor_delayed_sync"};
                    for (const char* k : kVaultOn)
                        if (std::strcmp(v->key, k) == 0) {
                            v->value = "ON";
                            return true;
                        }
                }
                // Debugging/benchmarking: SMBG_BSNES_OPTIONS="bsnes_ppu_fast=ON;bsnes_dsp_fast=ON"
                // overrides individual settings.
                if (v->key) {
                    static const std::map<std::string, std::string> overrides = [] {
                        std::map<std::string, std::string> m;
                        const char* env = std::getenv("SMBG_BSNES_OPTIONS");
                        std::string s = env ? env : "";
                        size_t pos = 0;
                        while (pos < s.size()) {
                            size_t end = s.find(';', pos);
                            if (end == std::string::npos) end = s.size();
                            const std::string kv = s.substr(pos, end - pos);
                            if (const size_t eq = kv.find('='); eq != std::string::npos) m[kv.substr(0, eq)] = kv.substr(eq + 1);
                            pos = end + 1;
                        }
                        return m;
                    }();
                    if (auto o = overrides.find(v->key); o != overrides.end()) {
                        v->value = o->second.c_str();
                        return true;
                    }
                }
                auto it = kOptions.find(v->key ? v->key : "");
                if (it == kOptions.end()) return false;
                v->value = it->second.c_str();
                return true;
            }
            case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
                *static_cast<bool*>(data) = false;
                return true;
            case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
                return *static_cast<const retro_pixel_format*>(data) == RETRO_PIXEL_FORMAT_XRGB8888;
            case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
                if (!self) return false;
                *static_cast<const char**>(data) = self->system_dir_.c_str();
                return true;
            case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
                if (!self) return false;
                *static_cast<const char**>(data) = self->save_dir_.c_str();
                return true;
            case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
                static_cast<retro_log_callback*>(data)->log = &SnesCore::log_cb;
                return true;
            case RETRO_ENVIRONMENT_GET_CAN_DUPE:
                *static_cast<bool*>(data) = true;
                return true;
            default:
                return false;
        }
    }

    static void video_cb(const void* data, unsigned w, unsigned h, size_t pitch_bytes) {
        SnesCore* self = g_active;
        if (!self || !data) return;  // null = repeat the previous frame
        self->width_ = int(w);
        self->height_ = int(h);
        self->pitch_ = int(w);
        self->frame_.resize(size_t(w) * h);
        const auto* src = static_cast<const uint8_t*>(data);
        for (unsigned y = 0; y < h; ++y)
            std::memcpy(&self->frame_[size_t(y) * w], src + y * pitch_bytes, size_t(w) * 4);
    }

    static void audio_cb(int16_t l, int16_t r) {
        if (!g_active) return;
        g_active->audio_.push_back(l / 32768.0f);
        g_active->audio_.push_back(r / 32768.0f);
    }

    static size_t audio_batch_cb(const int16_t* data, size_t frames) {
        if (!g_active) return frames;
        auto& a = g_active->audio_;
        a.reserve(a.size() + frames * 2);
        for (size_t i = 0; i < frames * 2; ++i) a.push_back(data[i] / 32768.0f);
        return frames;
    }

    static void input_poll_cb() {}

    static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id) {
        (void)index;
        if (!g_active || port != 0 || device != RETRO_DEVICE_JOYPAD) return 0;
        if (id == RETRO_DEVICE_ID_JOYPAD_MASK) return int16_t(g_active->buttons_);
        return (g_active->buttons_ >> id) & 1;
    }

    std::string rom_path_, save_dir_, system_dir_;
    fs::path srm_path_;
    bool loaded_ = false;
    bool vault_ = false;  // see init_rom
public:
    bool music_ = false;  // Jukebox profile (make_snes_music_core)
private:
    bool recompiled_ = false;
    bool capturing_ = false;
    snes::FrameCapture* capture_ = nullptr;
    double fps_ = 60.0988;
    int rate_ = 48000;
    uint16_t buttons_ = 0;
    std::vector<uint32_t> frame_;
    int width_ = 256, height_ = 224, pitch_ = 256;
    std::vector<float> audio_;
    std::vector<uint8_t> last_sram_;
    State slot_, temp_;  // save state (F5/F8), run-ahead's temporary state
    State scratch_;      // rewind snapshots are saved here first, then trimmed
    // Independent music and sound effects (classic/snes_sound_split.hpp).
    std::unique_ptr<SnesSoundSplit> split_;
    std::unique_ptr<SnesSoundSplit::State> split_slot_;
    std::vector<rt816::ApuWrite> port_log_;
    std::vector<float> split_audio_;
    std::vector<uint8_t> spc_image_;
    bool split_on_ = false, ahead_ = false, lives_ = false;
    uint8_t abilities_on_ = 0;
    void (*lives_fn_)(void*, uint32_t) = nullptr;
    uint64_t frames_ = 0;
};

}  // namespace

std::unique_ptr<ClassicCore> make_snes_vault_core(const std::vector<uint8_t>& rom, const std::string& key,
                                                  const fs::path& save_dir, std::string* error) {
    auto core = std::make_unique<SnesCore>();
    // Vault games may use add-on chips whose firmware isn't supplied (Super Mario Kart's
    // DSP-1): bsnes' built-in versions of those chips play them correctly.
    if (!core->init_rom(rom, key, save_dir, true, error)) return nullptr;
    return core;
}

// The Jukebox's SMW player: accurate sound (SPC700 + DSP), fast PPU (the picture is never shown).
std::unique_ptr<ClassicCore> make_snes_music_core(const std::vector<uint8_t>& rom, const std::string& key,
                                                  const fs::path& save_dir, std::string* error) {
    auto core = std::make_unique<SnesCore>();
    core->music_ = true;
    if (!core->init_rom(rom, key, save_dir, false, error)) return nullptr;
    return core;
}

std::unique_ptr<ClassicCore> make_snes_core(const RomSet& roms, GameId game, const fs::path& save_dir,
                                            bool recompiled, std::string* error) {
    auto core = std::make_unique<SnesCore>();
    if (!core->init(roms, game, save_dir, recompiled, error)) return nullptr;
    return core;
}

}  // namespace smbg
