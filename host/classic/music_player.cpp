#include "classic/music_player.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include <filesystem>

#include "classic/core.hpp"
#include "classic/nes_carts.hpp"
#include "libretro.h"
#include "runtime/snes/runner.hpp"
#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"  // (the implementation is compiled in stb_vorbis_impl.c)

namespace fs = std::filesystem;

namespace smbg {
// classic/snes_core.cpp
std::unique_ptr<ClassicCore> make_snes_music_core(const std::vector<uint8_t>& rom, const std::string& key,
                                                  const std::filesystem::path& save_dir, std::string* error);
}  // namespace smbg

namespace smbg::jukebox {

namespace {

bool game_for_key(const std::string& key, GameId& id) {
    for (const auto& k : known_roms())
        if (key == k.key && k.id != GameId::FdsBios) {
            id = k.id;
            return true;
        }
    return false;
}

constexpr uint64_t kFnv = 1469598103934665603ull, kPrime = 1099511628211ull;

// ---- NES ---------------------------------------------------------------------------
class NesPlayer final : public MusicPlayer {
public:
    bool init(const Catalog& c, const RomSet& roms, std::string* error) {
        cat_ = &c;
        GameId id;
        nes::CartInfo cart;
        if (!game_for_key(c.key, id) || !make_nes_cart(roms, id, cart, error)) return false;
        if (!nes_.load(std::move(cart), error)) return false;
        nes_.apu().set_output_rate(48000);
        nes_.power();
        // Boot, then run on to the moment the NMI calls the sound routine.
        for (int f = 0; f < c.boot_frames; ++f) nes_.run_frame();
        bool hit = false;
        for (int i = 0; i < 4'000'000 && !hit; ++i) {
            nes_.cpu().step();
            hit = nes_.cpu().pc == uint16_t(c.play) &&
                  (c.play_rom < 0 || nes_.mapper()->prg_offset(uint16_t(c.play)) == c.play_rom);
        }
        if (!hit) {
            if (error) *error = "the sound routine never ran";
            return false;
        }
        base_ = nes_.save_state();
        nes_.watch_addr = 0x4000;  // pulse/triangle/noise/DMC, and the FDS sound unit
        nes_.watch_end = 0x408F;
        nes_.on_watch = &NesPlayer::on_write;
        nes_.on_watch_ctx = this;
        return true;
    }

    bool start(const Track& t, std::string* error) override {
        auto it = cat_->requests.find(t.group);
        if (it == cat_->requests.end()) {
            if (error) *error = "no request address for '" + t.group + "'";
            return false;
        }
        nes_.load_state(*base_);
        nes_.apu().samples().clear();
        audio_.clear();
        cycle_debt_ = 0;
        nes_.cpu_write(0x2000, 0x00);   // no more NMIs: only the sound routine runs
        nes_.cpu().p |= nes::Cpu::I;   // and no IRQs (mapper / frame counter)
        for (const auto& [a, v] : cat_->setup) nes_.cpu_write(uint16_t(a), v);
        nes_.cpu_write(uint16_t(it->second), uint8_t(t.value));
        return true;
    }

    void run_frame() override {
        sig_ = kFnv;
        writes_ = 0;
        cycle_debt_ += 29780.5;  // one NTSC frame of CPU time
        const uint64_t start = nes_.cycles();
        // JSR to the sound routine with a return address of $FFFF: its RTS lands on $0000,
        // which the sound code never executes.
        nes::Cpu& cpu = nes_.cpu();
        nes_.cpu_write(uint16_t(0x100 | cpu.s), 0xFF);
        cpu.s = uint8_t(cpu.s - 1);
        nes_.cpu_write(uint16_t(0x100 | cpu.s), 0xFF);
        cpu.s = uint8_t(cpu.s - 1);
        cpu.pc = uint16_t(cat_->play);
        for (int i = 0; i < 200'000 && cpu.pc != 0x0000; ++i) cpu.step();
        // Idle the rest of the frame (one bus cycle per read) while the APU plays.
        while (double(nes_.cycles() - start) < cycle_debt_) nes_.cpu_read(0x0000);
        cycle_debt_ -= double(nes_.cycles() - start);
        auto& s = nes_.apu().samples();
        for (float v : s) audio_.push_back(v * 1.6f);  // same level as Classic Mode
        s.clear();
    }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 1; }
    int audio_rate() const override { return 48000; }
    double frame_hz() const override { return 60.0988; }
    uint64_t frame_signature() const override { return sig_; }
    int frame_writes() const override { return writes_; }

private:
    static void on_write(void* ctx, uint16_t addr, uint8_t v) {
        auto* self = static_cast<NesPlayer*>(ctx);
        self->sig_ = (self->sig_ ^ (uint64_t(addr) << 8 | v)) * kPrime;
        ++self->writes_;
    }

    const Catalog* cat_ = nullptr;
    nes::Nes nes_;
    std::unique_ptr<nes::Nes::Snapshot> base_;
    std::vector<float> audio_;
    double cycle_debt_ = 0;
    uint64_t sig_ = kFnv;
    int writes_ = 0;
};

// ---- Super NES (SMW): the SPC700 sound driver ------------------------------------
// The game boots to its title screen (sound engine, samples and the overworld music bank
// uploaded) and that state is saved. For a song, the state is restored with a music-only
// CPU program in place of the game: it uploads the song's music bank with the game's own
// routine, asks the SPC700 for the song on APU port 2, and idles while it plays.
class SnesPlayer final : public MusicPlayer {
public:
    ~SnesPlayer() override {
        core_.reset();
        rt816::install(nullptr);
    }

    bool init(const Catalog& c, const RomSet& roms, std::string* error) {
        cat_ = &c;
        GameId id;
        if (!game_for_key(c.key, id)) return false;
        const LoadedRom* rom = roms.get(id);
        if (!rom) {
            if (error) *error = "ROM not found";
            return false;
        }
        std::error_code ec;
        core_ = make_snes_music_core(rom->data, c.key + "-jukebox", fs::temp_directory_path(ec) / "smbg-jukebox", error);
        if (!core_) return false;
        core_->power();
        for (int f = 0; f < c.boot_frames; ++f) {
            core_->run_frame();
            core_->audio().clear();
        }
        if (!core_->save_state()) {
            if (error) *error = "couldn't save the title-screen state";
            return false;
        }
        return true;
    }

    bool start(const Track& t, std::string* error) override {
        auto it = cat_->uploads.find(t.group);
        rt816::install_music_hook(it == cat_->uploads.end() ? 0 : it->second, uint8_t(t.value));
        if (!core_->load_state()) {
            if (error) *error = "couldn't restore the title-screen state";
            return false;
        }
        core_->audio().clear();
        audio_.clear();
        return true;
    }

    void run_frame() override {
        core_->run_frame();
        auto& a = core_->audio();
        audio_.insert(audio_.end(), a.begin(), a.end());
        a.clear();
        // Fingerprint: the music engine's position (or its whole zero page), for loop points.
        sig_ = kFnv;
        writes_ = 0;
        if (auto* aram = static_cast<const uint8_t*>(retro_get_memory_data(0x100))) {
            if (cat_->position >= 0) {
                sig_ = uint64_t(aram[cat_->position] | aram[cat_->position + 1] << 8);
            } else {
                for (int i = 0; i < 0x100; ++i) sig_ = (sig_ ^ aram[i]) * kPrime;
            }
            writes_ = 1;
        }
    }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return 2; }
    int audio_rate() const override { return core_->audio_rate(); }
    double frame_hz() const override { return core_->frame_hz(); }
    uint64_t frame_signature() const override { return sig_; }
    int frame_writes() const override { return writes_; }

private:
    const Catalog* cat_ = nullptr;
    std::unique_ptr<ClassicCore> core_;
    std::vector<float> audio_;
    uint64_t sig_ = kFnv;
    int writes_ = 0;
};

// ---- Ogg Vorbis (the new world themes) -------------------------------------------
// The files are full game rips (the loop twice, then a fade), so they play straight
// through; "loop forever" starts them over.
class OggPlayer final : public MusicPlayer {
public:
    ~OggPlayer() override { close(); }

    bool init(const Catalog& c, std::string* error) {
        cat_ = &c;
        for (const auto& d : asset_dirs()) {
            const auto p = d / c.dir;
            std::error_code ec;
            if (fs::is_directory(p, ec)) {
                dir_ = p;
                return true;
            }
        }
        if (error) *error = "can't find assets/" + c.dir;
        return false;
    }

    bool start(const Track& t, std::string* error) override {
        close();
        auto it = cat_->files.find(t.index);
        if (it == cat_->files.end()) {
            if (error) *error = "no file for this track";
            return false;
        }
        int err = 0;
        const std::string path = (dir_ / it->second).string();
        vorbis_ = stb_vorbis_open_filename(path.c_str(), &err, nullptr);
        if (!vorbis_) {
            if (error) *error = "can't read " + it->second;
            return false;
        }
        const stb_vorbis_info info = stb_vorbis_get_info(vorbis_);
        rate_ = int(info.sample_rate);
        channels_ = std::min(2, int(info.channels));
        ended_ = false;
        audio_.clear();
        return true;
    }

    void run_frame() override {
        // One frame of 60 Hz worth of samples (the Playback layer ends the song at EOF).
        const int want = rate_ / 60;
        float buf[2 * 2048];
        int got = 0;
        while (vorbis_ && got < want) {
            const int n = stb_vorbis_get_samples_float_interleaved(vorbis_, channels_, buf, std::min(want - got, 2048) * channels_);
            if (n <= 0) {
                ended_ = true;
                break;
            }
            audio_.insert(audio_.end(), buf, buf + size_t(n) * size_t(channels_));
            got += n;
        }
        sig_ = ended_ ? 0 : 1;
    }
    void restart() override {
        if (vorbis_) stb_vorbis_seek_start(vorbis_);
        ended_ = false;
    }
    bool finished() const override { return ended_; }

    std::vector<float>& audio() override { return audio_; }
    int audio_channels() const override { return channels_; }
    int audio_rate() const override { return rate_; }
    double frame_hz() const override { return 60.0; }
    uint64_t frame_signature() const override { return sig_; }
    int frame_writes() const override { return ended_ ? 0 : 1; }

private:
    void close() {
        if (vorbis_) stb_vorbis_close(vorbis_);
        vorbis_ = nullptr;
    }
    const Catalog* cat_ = nullptr;
    fs::path dir_;
    stb_vorbis* vorbis_ = nullptr;
    int rate_ = 48000, channels_ = 2;
    bool ended_ = false;
    uint64_t sig_ = 0;
    std::vector<float> audio_;
};

}  // namespace

std::vector<float> sound_file(const std::vector<std::string>& games, const std::string& name) {
    for (const std::string& game : games)
        for (const auto& d : asset_dirs()) {
            const auto p = d / "sfx" / game / (name + ".ogg");
            std::error_code ec;
            if (!fs::exists(p, ec)) continue;
            int channels = 0, rate = 0;
            short* pcm = nullptr;
            const int n = stb_vorbis_decode_filename(p.string().c_str(), &channels, &rate, &pcm);
            if (n <= 0 || channels < 1 || rate < 1) {
                std::free(pcm);
                continue;
            }
            std::vector<float> mono(static_cast<size_t>(n));
            for (int i = 0; i < n; ++i) {
                float v = 0;
                for (int c = 0; c < channels; ++c) v += float(pcm[i * channels + c]) / 32768.0f;
                mono[size_t(i)] = v / float(channels);
            }
            std::free(pcm);
            std::vector<float> out(size_t(double(n) * 48000.0 / rate));
            for (size_t i = 0; i < out.size(); ++i) {
                const double at = double(i) * rate / 48000.0;
                const size_t k = std::min(size_t(at), mono.size() - 1), k1 = std::min(k + 1, mono.size() - 1);
                const float f = float(at - double(k));
                out[i] = mono[k] * (1 - f) + mono[k1] * f;
            }
            // About -20 dB on average, no peak over half.
            double sum = 0;
            float peak = 0;
            for (float v : out) sum += double(v) * v, peak = std::max(peak, std::fabs(v));
            if (peak > 0) {
                const float gain = std::min(0.1f / float(std::sqrt(sum / double(out.size()))), 0.5f / peak);
                for (float& v : out) v *= gain;
            }
            return out;
        }
    return {};
}

std::vector<float> smb3_sound(const RomSet& roms, uint16_t request, uint8_t value) {
    const Catalog* smb3 = catalog_for("smb3");
    if (!smb3) return {};
    Catalog c = *smb3;
    c.requests["sfx"] = request;
    std::string err;
    auto p = make_player(c, roms, &err);
    Track t;
    t.group = "sfx", t.value = value;
    if (!p || !p->start(t, &err)) return {};
    for (int f = 0; f < 90; ++f) p->run_frame();
    std::vector<float> out = std::move(p->audio());
    // Around its own silence (the last of it), and only as long as it sounds.
    if (out.empty()) return out;
    const float rest = out.back();
    size_t end = out.size();
    for (float& v : out) v -= rest;
    while (end > 0 && std::fabs(out[end - 1]) < 0.004f) --end;
    out.resize(end);
    return out;
}

std::unique_ptr<MusicPlayer> make_player(const Catalog& c, const RomSet& roms, std::string* error) {
    if (c.driver == "nes") {
        auto p = std::make_unique<NesPlayer>();
        if (!p->init(c, roms, error)) return nullptr;
        return p;
    }
    if (c.driver == "snes") {
        auto p = std::make_unique<SnesPlayer>();
        if (!p->init(c, roms, error)) return nullptr;
        return p;
    }
    if (c.driver == "ogg") {
        auto p = std::make_unique<OggPlayer>();
        if (!p->init(c, error)) return nullptr;
        return p;
    }
    if (error) *error = "no player for '" + c.driver + "' yet";
    return nullptr;
}

// ---- Playback ----------------------------------------------------------------------
namespace {
constexpr int kMaxFrames = 4 * 60 * 60;  // without measured loop points: fade after 4 minutes
constexpr int kFade = 8 * 60;
}  // namespace

void Playback::start(MusicPlayer* p, const Track& t, bool loop_forever) {
    player_ = p;
    jingle_ = t.jingle || t.once;  // both end on silence
    forever_ = loop_forever;
    frame_ = loops_ = quiet_ = heard_writes_ = 0;
    fade_frames_ = fade_len_ = 0;
    intro_ = t.intro;
    loop_ = t.loop;
}

bool Playback::run_frame() {
    if (!player_) return false;
    player_->run_frame();
    ++frame_;
    if (player_->finished()) {
        if (!forever_) return false;
        player_->restart();
    }
    if (jingle_) {
        // A jingle is over once the audio has been silent for 1.5 seconds (music code keeps
        // writing the sound registers after it ends, so silence is the signal).
        const auto& a = player_->audio();
        double sq = 0;
        for (float v : a) sq += double(v) * v;
        const bool loud = !a.empty() && sq / double(a.size()) > 1e-6;
        heard_writes_ += loud;
        quiet_ = loud ? 0 : quiet_ + 1;
        return !((heard_writes_ > 15 && quiet_ > 90) || frame_ > kMaxFrames);
    }
    if (loop_ == 0 && intro_ > 0) {
        // Measured to stop changing at `intro_` (it ended, or loops one phrase): stop on
        // 2 seconds of silence, else fade 20 seconds past that point (at least 45 s in).
        const auto& a = player_->audio();
        double sq = 0;
        for (float v : a) sq += double(v) * v;
        const bool loud = !a.empty() && sq / double(a.size()) > 1e-6;
        heard_writes_ += loud;
        quiet_ = loud ? 0 : quiet_ + 1;
        if (heard_writes_ > 15 && quiet_ > 120) return false;
    }
    loops_ = loop_ > 0 ? 1 + std::max(0, frame_ - intro_ - 1) / loop_ : 1;
    // The loop twice, and at least 40 seconds (Starman's loop is 3 seconds).
    int end = kMaxFrames;
    if (loop_ == 0 && intro_ > 0) end = std::max(intro_ + 20 * 60, 45 * 60);
    if (loop_ > 0) {
        int times = 2;
        while (intro_ + times * loop_ < 40 * 60) ++times;
        end = intro_ + times * loop_;
    }
    if (!forever_ && !fade_frames_ && frame_ >= end) {
        fade_frames_ = 1;
        fade_len_ = kFade;
    }
    if (fade_frames_) {
        auto& a = player_->audio();
        const int ch = std::max(1, player_->audio_channels());
        const size_t n = a.size() / size_t(ch);
        for (size_t i = 0; i < n; ++i) {
            const double g = 1.0 - (fade_frames_ - 1 + double(i) / double(std::max<size_t>(1, n))) / fade_len_;
            for (int c = 0; c < ch; ++c) a[i * size_t(ch) + size_t(c)] *= float(std::max(0.0, g));
        }
        if (++fade_frames_ > fade_len_) return false;
    }
    return true;
}

bool find_loop(MusicPlayer& p, const Track& t, int frames, int* intro, int* loop) {
    std::string err;
    if (!p.start(t, &err)) return false;
    std::vector<uint64_t> sig(static_cast<size_t>(frames));
    for (int f = 0; f < frames; ++f) {
        p.run_frame();
        p.audio().clear();
        sig[size_t(f)] = p.frame_signature();
    }
    // The smallest period P that the last third of the run follows exactly...
    const int tail = frames - frames / 3;
    for (int P = 30; P < frames / 3; ++P) {
        bool ok = true;
        for (int i = tail; i < frames && ok; ++i) ok = sig[size_t(i)] == sig[size_t(i - P)];
        if (!ok) continue;
        // ...and the first frame from which everything follows it.
        int s = tail - P;
        while (s > 0 && sig[size_t(s - 1)] == sig[size_t(s - 1 + P)]) --s;
        *intro = s;
        *loop = P;
        return true;
    }
    // No exact frame period (the SNES sound chip keeps its own time, so phrase changes drift
    // by a frame against the video): look for the period in the *sequence of changes* of
    // the signature (the music position) instead, and time it from when they happen.
    std::vector<std::pair<int, uint64_t>> ev;  // (frame, new value)
    for (int f = 0; f < frames; ++f)
        if (f == 0 || sig[size_t(f)] != sig[size_t(f - 1)]) ev.push_back({f, sig[size_t(f)]});
    const int n = int(ev.size());
    for (int p = 1; p < n / 3; ++p) {
        bool ok = true;
        for (int i = n - n / 3; i < n && ok; ++i) ok = ev[size_t(i)].second == ev[size_t(i - p)].second;
        if (!ok) continue;
        int k = n - n / 3 - p;
        while (k > 0 && ev[size_t(k - 1)].second == ev[size_t(k - 1 + p)].second) --k;
        // The repeating part starts at event k; one loop is p changes long.
        const int last = n - 1 - p;  // a late, complete loop (least affected by the start)
        *intro = ev[size_t(k)].first;
        *loop = ev[size_t(last + p)].first - ev[size_t(last)].first;
        return *loop > 30;
    }
    return false;
}

}  // namespace smbg::jukebox
