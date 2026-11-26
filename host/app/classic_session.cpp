#include "app/classic_session.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>

#include "app/view.hpp"
#include "classic/nes_carts.hpp"

namespace fs = std::filesystem;

namespace smo {
namespace {

constexpr double kNesFrameHz = 60.0988;  // NTSC: 1789773 / 29780.5
constexpr int kAudioHz = 48000;
constexpr int kOverscan = 8;  // lines hidden top and bottom by a typical TV

bool read_file(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

}  // namespace

bool ClassicSession::start(SDL_Renderer* renderer, const RomSet& roms, GameId game,
                           const fs::path& save_dir, std::string* error) {
    stop();
    nes::CartInfo cart;
    if (!make_nes_cart(roms, game, cart, error)) return false;

    auto nes = std::make_unique<nes::Nes>();
    if (!nes->load(std::move(cart), error)) return false;

    // Saves (the Lost Levels disk keeps its "games beaten" counter on the disk itself).
    const KnownRom* info = find_known_by_id(game);
    std::error_code ec;
    fs::create_directories(save_dir, ec);
    save_path_ = save_dir / (std::string(info ? info->key : "game") + ".sav");
    std::vector<uint8_t> save;
    if (read_file(save_path_, save) && !save.empty()) {
        if (!nes->mapper()->load_save_data(save)) SDL_Log("Classic: ignoring unreadable save %s", save_path_.string().c_str());
    }

    tex_ = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, 256, 240);
    if (!tex_) {
        if (error) *error = SDL_GetError();
        return false;
    }
    SDL_SetTextureScaleMode(tex_, SDL_SCALEMODE_PIXELART);

    SDL_AudioSpec spec{SDL_AUDIO_F32, 1, kAudioHz};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream_) SDL_ResumeAudioStreamDevice(stream_);
    else SDL_Log("Classic: no audio device (%s)", SDL_GetError());

    nes->apu().set_output_rate(kAudioHz);
    nes->power();
    nes_ = std::move(nes);
    game_ = game;
    rgba_.assign(256 * 240, 0xFF000000u);
    acc_ = 0;
    paused_ = false;
    frames_ = 0;
    return true;
}

void ClassicSession::stop() {
    if (nes_) flush_save(true);
    if (stream_) SDL_DestroyAudioStream(stream_);
    if (tex_) SDL_DestroyTexture(tex_);
    stream_ = nullptr;
    tex_ = nullptr;
    nes_.reset();
}

void ClassicSession::flush_save(bool force) {
    nes::Mapper* m = nes_ ? nes_->mapper() : nullptr;
    if (!m) return;
    if (!force && !m->save_dirty()) return;
    const std::vector<uint8_t> data = m->save_data();
    if (data.empty()) return;
    std::ofstream f(save_path_, std::ios::binary);
    if (f.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()))) {
        m->clear_save_dirty();
        SDL_Log("Classic: saved %s", save_path_.string().c_str());
    }
}

void ClassicSession::set_paused(bool p) {
    paused_ = p;
    if (stream_) {
        if (p) SDL_PauseAudioStreamDevice(stream_);
        else SDL_ResumeAudioStreamDevice(stream_);
    }
    acc_ = 0;
}

void ClassicSession::reset() {
    if (!nes_) return;
    nes_->reset();
    if (stream_) SDL_ClearAudioStream(stream_);
}

void ClassicSession::run_one_frame(uint8_t buttons) {
    nes_->set_buttons(0, buttons);

    // Keep ~3 frames of audio queued: nudge the resampling rate (by at most 0.5%,
    // inaudible) so the queue neither drains nor grows, instead of skipping frames.
    if (stream_) {
        const double queued = SDL_GetAudioStreamQueued(stream_) / double(sizeof(float));
        const double target = 3.0 * kAudioHz / kNesFrameHz;
        const double adjust = std::clamp(1.0 + 0.005 * (target - queued) / target, 0.995, 1.005);
        nes_->apu().set_rate_adjust(adjust);
    }

    nes_->run_frame();
    ++frames_;

    auto& samples = nes_->apu().samples();
    if (stream_ && !samples.empty()) {
        // Scale up: the NES mix peaks well below full scale.
        for (float& s : samples) s = std::clamp(s * 1.6f, -1.0f, 1.0f);
        SDL_PutAudioStreamData(stream_, samples.data(), int(samples.size() * sizeof(float)));
    }
    samples.clear();

    if (frames_ % 60 == 0) flush_save(false);
}

void ClassicSession::update(double dt, double display_hz, uint8_t buttons) {
    if (!nes_ || paused_) return;
    // If the display runs at (close to) a whole multiple of the NES rate - 60, 120, 180,
    // 240 Hz - run exactly one frame every k refreshes: perfectly even motion. The tiny
    // speed difference (~0.2%) is absorbed by the audio rate control.
    const int k = int(std::lround(display_hz / kNesFrameHz));
    const bool locked = k >= 1 && std::fabs(display_hz / k - kNesFrameHz) < 0.75;
    if (locked) {
        if (++vsync_count_ >= k) {
            vsync_count_ = 0;
            run_one_frame(buttons);
        }
    } else {
        acc_ += dt;
        if (acc_ > 0.25) acc_ = 1.0 / kNesFrameHz;  // came back from a stall: don't fast-forward
        int ran = 0;
        while (acc_ >= 1.0 / kNesFrameHz && ran < 3) {
            run_one_frame(buttons);
            acc_ -= 1.0 / kNesFrameHz;
            ++ran;
        }
    }
    nes_->frame_rgba(rgba_.data());
    SDL_UpdateTexture(tex_, nullptr, rgba_.data(), 256 * 4);
}

void ClassicSession::draw(SDL_Renderer* r, int ww, int wh) {
    if (!tex_) return;
    SDL_FRect src{0, float(kOverscan), 256, float(240 - 2 * kOverscan)};
    SDL_FRect dst = view::fit_rect(ww, wh, 4, 3);
    SDL_RenderTexture(r, tex_, &src, &dst);
}

}  // namespace smo
