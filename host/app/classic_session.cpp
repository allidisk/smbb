#include "app/classic_session.hpp"

#include "classic/abilities.hpp"

#include <algorithm>
#include <cmath>

#include "app/view.hpp"

namespace fs = std::filesystem;

namespace smbg {

bool ClassicSession::start(SDL_Renderer* renderer, const RomSet& roms, GameId game,
                           const fs::path& save_dir, const fs::path& movie_dir, bool recompiled,
                           std::string* error) {
    stop();
    auto core = make_classic_core(roms, game, save_dir, recompiled, error);
    if (!core) return false;
    const KnownRom* info = find_known_by_id(game);
    if (!start_core(renderer, std::move(core), info ? info->key : "game", movie_dir)) return false;
    game_ = game;
    recompiled_ = recompiled;
    poses_.clear();
    if (recompiled && (game == GameId::SMB1 || game == GameId::LostLevels)) {
        std::vector<fs::path> dirs;  // (the Lost Levels' own, then SMB1's)
        for (const char* name : {"smb2j", "smb1"})
            for (const auto& d : pose_dirs_)
                if (game == GameId::LostLevels || std::string(name) == "smb1") dirs.push_back(d / name);
        poses_.load(dirs, {0x16, 0x27, 0x18});  // the player's red, skin and brown
    }
    view_.options.poses = &poses_;
    listener_.attach(info ? jukebox::catalog_for(info->key) : nullptr);  // Jukebox unlocks
    return true;
}

bool ClassicSession::start_core(SDL_Renderer* renderer, std::unique_ptr<ClassicCore> core, const std::string& key,
                                const fs::path& movie_dir) {
    stop();
    if (!core) return false;
    SDL_AudioSpec spec{SDL_AUDIO_F32, core->audio_channels(), core->audio_rate()};
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
    if (stream_ && muted_) SDL_SetAudioStreamGain(stream_, 0.0f);
    if (stream_) SDL_ResumeAudioStreamDevice(stream_);
    else SDL_Log("Classic: no audio device (%s)", SDL_GetError());

    core->power();
    core_ = std::move(core);
    renderer_ = renderer;
    game_ = GameId::Count;  // (not one of the collection's five games)
    recompiled_ = false;
    acc_ = 0;
    paused_ = false;
    vsync_count_ = 0;
    movie_ = Movie{};
    movie_.game_key = key;
    movie_.save_ram = core_->save_ram();  // the recording starts from this save
    movie_dir_ = movie_dir;
    // Rewind: a snapshot every 2 frames, up to 384 MiB of them (the oldest go first).
    rewind_.clear();
    rewind_.configure(2, size_t(384) << 20);
    rewind_ok_ = core_->supports_states();
    rewinding_ = false;
    state_movie_.clear();
    reset_pending_ = false;
    return true;
}

void ClassicSession::save_movie() {
    // Keep anything longer than ~10 seconds, named by game and local time.
    if (movie_.frames.size() < 600 || movie_dir_.empty()) return;
    SDL_Time now = 0;
    SDL_GetCurrentTime(&now);
    SDL_DateTime dt{};
    SDL_TimeToDateTime(now, &dt, true);
    char name[96];
    SDL_snprintf(name, sizeof(name), "%s%s_%04d%02d%02d-%02d%02d%02d.smbgmov", movie_.game_key.c_str(),
                 recompiled_ ? "-recomp" : "", dt.year, dt.month, dt.day, dt.hour, dt.minute, dt.second);
    if (movie_.save(movie_dir_ / name)) SDL_Log("Classic: recorded %zu frames to %s", movie_.frames.size(), name);
}

void ClassicSession::stop() {
    if (core_) {
        core_->flush_save();
        save_movie();
    }
    movie_.frames.clear();
    rewind_.clear();
    rewinding_ = false;
    listener_.attach(nullptr);
    heard_.clear();
    if (core_ && enhanced_) {
        core_->set_frame_capture(nullptr);
        core_->set_snes_capture(nullptr, true);
    }
    abilities_ = 0;
    enhanced_ = snes_enhanced_ = widescreen_ = false;
    view_.clear();
    snes_view_.clear();
    snes_view_.release_gpu();  // before the renderer goes
    core_.reset();  // the SNES core also writes its battery save on unload
    if (stream_) SDL_DestroyAudioStream(stream_);
    if (tex_) SDL_DestroyTexture(tex_);
    stream_ = nullptr;
    tex_ = nullptr;
    tex_w_ = tex_h_ = 0;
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
    if (!core_) return;
    core_->reset();
    reset_pending_ = true;  // recorded with the next frame
    if (stream_) SDL_ClearAudioStream(stream_);
}

bool ClassicSession::save_state() {
    if (!core_ || !core_->save_state()) return false;
    state_movie_ = movie_.frames;  // (rewind can cut the recording shorter than this later)
    state_reset_pending_ = reset_pending_;
    return true;
}

bool ClassicSession::load_state() {
    if (!core_ || !core_->load_state()) return false;
    // Rewind the recording too: everything after the save never happened.
    movie_.frames = state_movie_;
    rewind_.clear();  // its snapshots belong to the run that was left
    reset_pending_ = state_reset_pending_;
    if (stream_) SDL_ClearAudioStream(stream_);
    return true;
}

bool ClassicSession::set_rewinding(bool on) {
    if (on && (!rewind_ok_ || playback_pos_ < playback_.size())) return false;
    if (on && !rewinding_ && stream_) SDL_ClearAudioStream(stream_);  // rewinding is silent
    rewinding_ = on;
    return true;
}

// One step of rewind: back to the newest snapshot, then that frame is run again (with its
// recorded input, silently) to show it. The recording keeps that frame and loses the rest.
bool ClassicSession::rewind_frame() {
    size_t at = 0;
    if (!rewind_.step_back(*core_, &at)) return false;
    const uint16_t b = at < movie_.frames.size() ? movie_.frames[at].buttons : 0;
    core_->set_narrow_view(at < movie_.frames.size() && (movie_.frames[at].flags & MovieFrame::kNarrowView));
    if (movie_.frames.size() > at + 1) movie_.frames.resize(at + 1);
    reset_pending_ = false;
    core_->set_buttons(b);
    if (snes_enhanced_) core_->set_snes_capture(&snes_capture_, false);
    core_->run_frame();
    core_->audio().clear();
    if (enhanced_) push_view();
    return true;
}

void ClassicSession::run_one_frame(uint16_t buttons) {
    if (playback_pos_ >= playback_.size() && rewind_ok_) rewind_ok_ = rewind_.before_frame(*core_, movie_.frames.size());
    if (playback_pos_ < playback_.size()) {
        const MovieFrame& m = playback_[playback_pos_++];
        if (m.flags & MovieFrame::kReset) core_->reset();
        buttons = m.buttons;
        narrow_ = (m.flags & MovieFrame::kNarrowView) != 0;
    } else {
        buttons |= uint16_t(abilities_ << kAbilityShift);
        narrow_ = core_->widescreen() && !snes_enhanced_ && view_.options.wide > 0 && view_.options.wide < 71;
    }
    core_->set_narrow_view(narrow_);
    core_->set_buttons(buttons);
    movie_.frames.push_back(MovieFrame{buttons, uint8_t((reset_pending_ ? MovieFrame::kReset : 0) | MovieFrame::kSettings |
                                                        (core_->no_slowdown() ? MovieFrame::kNoSlowdown : 0) |
                                                        (core_->infinite_lives() ? MovieFrame::kInfiniteLives : 0) |
                                                        (core_->widescreen() ? MovieFrame::kWidescreen : 0) | (narrow_ ? MovieFrame::kNarrowView : 0))});
    reset_pending_ = false;

    // Play audio at the game's actual speed (speed_, see update), and keep ~3 frames queued
    // by nudging that by at most 0.5% (inaudible), so the queue neither drains nor grows
    // and no frame is ever skipped.
    if (stream_) {
        const double frame_bytes = core_->audio_rate() * core_->audio_channels() * sizeof(float) / core_->frame_hz();
        double queued = SDL_GetAudioStreamQueued(stream_);
        const double target = 3.0 * frame_bytes;
        // Far ahead of the picture (a core produced a burst): drop it rather than let the
        // sound lag behind for the rest of the session.
        if (queued > 12.0 * frame_bytes) {
            SDL_ClearAudioStream(stream_);
            queued = 0;
            ++stat_drops_;
        }
        stat_queue_max_ = std::max(stat_queue_max_, queued / frame_bytes);
        const double ratio = speed_ * std::clamp(1.0 - 0.005 * (target - queued) / target, 0.995, 1.005);
        SDL_SetAudioStreamFrequencyRatio(stream_, float(ratio));
        stat_ratio_ = ratio;
    }

    // Super Mario World with run-ahead: only the frame run ahead is shown, so only it is captured.
    if (snes_enhanced_) core_->set_snes_capture(run_ahead_ ? nullptr : &snes_capture_, false);
    core_->run_frame();
    ++stat_frames_;
    if (enhanced_ && !run_ahead_) push_view();
    {
        size_t n = 0;
        const uint8_t* ram = core_->system_ram(&n);
        if (const int h = listener_.frame(ram, n); h >= 0) heard_.push_back(h);
    }

    auto& samples = core_->audio();
    if (stream_ && !samples.empty()) {
        for (float& s : samples) s = std::clamp(s, -1.0f, 1.0f);
        SDL_PutAudioStreamData(stream_, samples.data(), int(samples.size() * sizeof(float)));
    }
    samples.clear();

    // Run-ahead: show one frame further, played with the same input, then step back. The
    // picture is then a frame earlier than the game's own, which cancels the frame of
    // latency interpolation adds. (Audio, recordings and unlocks follow the real frame.)
    if (enhanced_ && run_ahead_) {
        if (core_->save_temp_state()) {
            core_->set_buttons(buttons);
            if (snes_enhanced_) core_->set_snes_capture(&snes_capture_, false);
            core_->run_frame();
            push_view();
            core_->audio().clear();
            core_->load_temp_state();
        } else {
            push_view();
        }
    }
}

bool ClassicSession::set_enhanced(bool on) {
    if (!core_) return false;
    view_.clear();
    snes_view_.clear();
    if (!on) {
        core_->set_frame_capture(nullptr);
        core_->set_snes_capture(nullptr, true);
        enhanced_ = snes_enhanced_ = false;
        return true;
    }
    if (core_->set_frame_capture(&capture_)) {
        enhanced_ = true;
        snes_enhanced_ = false;
        return true;
    }
    // Super Mario World: the GPU renderer has to be able to run here first.
    if (snes_view_.available(renderer_) && core_->set_snes_capture(&snes_capture_, false)) {
        enhanced_ = snes_enhanced_ = true;
        return true;
    }
    return false;
}

void ClassicSession::upload_frame() {
    const ClassicCore::Video v = core_->video();
    if (!v.pixels || v.width <= 0 || v.height <= 0) return;
    if (!tex_ || v.width != tex_w_ || v.height != tex_h_ || v.format != tex_fmt_) {
        if (tex_) SDL_DestroyTexture(tex_);
        const SDL_PixelFormat fmt =
            v.format == ClassicCore::PixelFormat::RGBA32 ? SDL_PIXELFORMAT_RGBA32 : SDL_PIXELFORMAT_XRGB8888;
        tex_ = SDL_CreateTexture(renderer_, fmt, SDL_TEXTUREACCESS_STREAMING, v.width, v.height);
        if (!tex_) return;
        SDL_SetTextureScaleMode(tex_, SDL_SCALEMODE_PIXELART);
        tex_w_ = v.width;
        tex_h_ = v.height;
        tex_fmt_ = v.format;
    }
    SDL_UpdateTexture(tex_, nullptr, v.pixels, v.pitch * 4);
}

void ClassicSession::update(double dt, double display_hz, uint16_t buttons) {
    if (!core_ || paused_) return;
    auto step = [this](uint16_t b) {
        if (!rewinding_) run_one_frame(b);
        else rewind_frame();  // (nothing further back: holds still)
    };
    const double hz = core_->frame_hz();
    const int k = int(std::lround(display_hz / hz));
    const bool locked = k >= 1 && std::fabs(display_hz / k - hz) < 0.75;
    stat_locked_ = locked;
    ++stat_updates_;
    report_pacing();
    // Locked to vsync the game runs at display_hz / k, a little off its own rate (a Game
    // Boy game on a 180 Hz display: 59.99 instead of 59.73 fps). Audio is played back at
    // that same speed, so the queue stays put.
    speed_ = locked ? (display_hz / k) / hz : 1.0;
    if (locked) {
        // Count the refreshes that actually passed, keeping the fractions: if one was
        // missed (a slow frame, a window drag), catch up on the game frames instead of
        // losing them; if the loop runs faster than the display, nothing extra happens.
        // At most 3 frames at once, so a real stall doesn't fast-forward.
        vsync_phase_ += dt * display_hz;
        if (vsync_phase_ > 3.0 * k + 1.0) vsync_phase_ = k;  // back from a stall
        const int ticks = int(std::floor(vsync_phase_ + 0.5));
        vsync_phase_ -= ticks;
        vsync_count_ += ticks;
        int ran = 0;
        while (vsync_count_ >= k && ran < 3) {
            vsync_count_ -= k;
            step(buttons);
            ++ran;
        }
        if (vsync_count_ >= k) vsync_count_ = 0;
        // The refresh right after a game frame shows 1/k of the way from the previous one.
        alpha_ = double(vsync_count_ + 1) / k;
    } else {
        acc_ += dt;
        if (acc_ > 0.25) acc_ = 1.0 / hz;  // back from a stall: don't fast-forward
        int ran = 0;
        while (acc_ >= 1.0 / hz && ran < 3) {
            step(buttons);
            acc_ -= 1.0 / hz;
            ++ran;
        }
        alpha_ = std::clamp(acc_ * hz, 0.0, 1.0);
    }
    upload_frame();
}

void ClassicSession::report_pacing() {
    const uint64_t now = SDL_GetTicksNS();
    if (!stat_start_ns_) {
        stat_start_ns_ = now;
        stat_frames_ = 0;
        return;
    }
    const double secs = double(now - stat_start_ns_) / 1e9;
    if (secs < 10.0) return;
    SDL_Log("Classic pacing: %.2f game fps (wants %.3f), %.1f presents/s, %s, audio queue max %.1f frames, ratio %.4f, audio drops %llu",
            double(stat_frames_) / secs, core_->frame_hz(), double(stat_updates_) / secs,
            stat_locked_ ? "locked to vsync" : "free-running", stat_queue_max_, stat_ratio_, (unsigned long long)stat_drops_);
    stat_start_ns_ = now;
    stat_frames_ = 0;
    stat_updates_ = 0;
    stat_drops_ = 0;
    stat_queue_max_ = 0;
}

void ClassicSession::draw(SDL_Renderer* r, int ww, int wh) {
    if (!tex_ || !core_) return;
    const ClassicCore::Crop c = core_->visible();
    SDL_FRect src{float(c.x), float(c.y), float(c.w), float(c.h)};
    // Each system's real screen shape: 4:3 (NES/SNES), 10:9 (Game Boy), 3:2 (GBA).
    SDL_FRect dst = view::fit_rect(ww, wh, int(core_->display_aspect() * 10000), 10000);
    if (enhanced_ && snes_enhanced_ && snes_view_.ready()) {
        const int ext = widescreen_ ? view::game_extension(ww, wh, 224) : 0;
        snes_view_.options.wide = ext;
        if (ext > 0) dst = view::fit_rect(ww, wh, 256 + 2 * ext, 224);
        snes_view_.draw(r, dst, alpha_, 0, 224);
        return;
    }
    if (enhanced_ && !snes_enhanced_ && view_.ready()) {
        // Widescreen: square pixels, as wide as the window's shape allows (view.hpp).
        const int ext = widescreen_ ? view::game_extension(ww, wh, c.h) : 0;
        view_.options.wide = ext;
        if (ext > 0) dst = view::fit_rect(ww, wh, 256 + 2 * ext, c.h);
        view_.draw(r, dst, alpha_, c.y, c.h);
        return;
    }
    SDL_RenderTexture(r, tex_, &src, &dst);
}

}  // namespace smbg
