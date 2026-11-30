#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <string>

#include "classic/core.hpp"
#include "classic/jukebox.hpp"
#include "classic/movie.hpp"
#include "classic/rewind.hpp"
#include "app/enhanced_nes.hpp"
#include "app/enhanced_snes.hpp"
#include "nes/ppu.hpp"
#include "rom/importer.hpp"

namespace smbg {

// One running Classic Mode game: an emulator core (NES or SNES), its video texture,
// its audio stream, frame pacing and saves.
class ClassicSession {
public:
    ~ClassicSession() { stop(); }

    // `recompiled`: run the static recompilation instead of the emulator (SMB1, M3+).
    // Every session's input is recorded from power-on and saved to `movie_dir` on stop.
    bool start(SDL_Renderer* renderer, const RomSet& roms, GameId game,
               const std::filesystem::path& save_dir, const std::filesystem::path& movie_dir,
               bool recompiled, std::string* error);
    void stop();
    bool active() const { return core_ != nullptr; }
    GameId game() const { return game_; }
    bool recompiled() const { return recompiled_; }
    bool uses_nes_layout() const { return core_ && core_->input_layout() == ClassicCore::InputLayout::NES; }

    // Vault games: play an already-built core (key names its recorded movies).
    bool start_core(SDL_Renderer* renderer, std::unique_ptr<ClassicCore> core, const std::string& key,
                    const std::filesystem::path& movie_dir);

    // Advance by real time. On displays at a whole multiple of the console's rate
    // (60/120/180/240 Hz) one frame is locked to every k refreshes; otherwise frames
    // are paced by time.
    void update(double dt_seconds, double display_hz, uint16_t buttons);
    void set_paused(bool p);
    void reset();

    // Save states (one quick slot per session). Loading one also rewinds the input
    // recording to the moment of the save, so the saved movie stays one continuous
    // run from power-on (still replayable by the recompilation verifier).
    bool supports_states() const { return core_ && core_->supports_states(); }
    bool has_state() const { return core_ && core_->has_state(); }
    bool save_state();
    bool load_state();

    // Rewind (M6; hold R or the left trigger): while on, each game frame steps back instead
    // (a snapshot is taken every 2 frames, so it goes back at twice the speed), silently. The
    // input recording is cut to match, like loading a state. False if this game can't.
    bool set_rewinding(bool on);
    bool rewinding() const { return rewinding_; }
    bool supports_rewind() const { return rewind_ok_; }

    // Jukebox: songs heard (1 s or more) since the last call, as indexes into
    // jukebox_target()'s list.
    std::vector<int> take_heard() { return std::move(heard_); }
    const jukebox::Catalog* jukebox_target() const { return listener_.target(); }

    // Enhanced renderer (NES and Super Mario World; Story Mode, testable in Classic with
    // F9/F10): interpolated high-refresh drawing, and run-ahead by one frame (which cancels the
    // frame of latency interpolation adds). Returns false if this game can't.
    bool set_enhanced(bool on);
    bool enhanced() const { return enhanced_; }
    void set_run_ahead(bool on) { run_ahead_ = on; }
    // Independent music and sound effects (M6; testable in Classic with F7): an effect never
    // cuts out the music. False if this game can't (yet).
    bool set_independent_sound(bool on) { return core_ && core_->set_independent_sound(on); }
    bool independent_sound() const { return core_ && core_->independent_sound(); }
    bool set_no_slowdown(bool on) { return core_ && core_->set_no_slowdown(on); }
    bool no_slowdown() const { return core_ && core_->no_slowdown(); }
    bool set_infinite_lives(bool on) { return core_ && core_->set_infinite_lives(on); }
    bool infinite_lives() const { return core_ && core_->infinite_lives(); }
    bool run_ahead() const { return run_ahead_; }
    // Ability backports (M7b): the ones that are on (bits of Ability), as far as the game has them.
    void set_abilities(uint8_t a) { abilities_ = core_ ? uint8_t(a & core_->abilities()) : 0; }
    uint8_t abilities() const { return abilities_; }
    // Where custom poses are (folders named after the games inside); before start().
    void set_pose_dirs(std::vector<std::filesystem::path> d) { pose_dirs_ = std::move(d); }
    // Widescreen (M7): the game's patches, and the enhanced NES picture drawn past the original
    // edges to the window's shape (16:10 to 16:9, square pixels). False if this game can't (yet).
    bool set_widescreen(bool on) {
        const bool ok = core_ && core_->set_widescreen(on);
        widescreen_ = ok && on;
        return ok;
    }
    bool widescreen() const { return widescreen_; }
    // Testing: silent (the sound still runs, so pacing is the same).
    void set_muted(bool m) {
        muted_ = m;
        if (stream_) SDL_SetAudioStreamGain(stream_, m ? 0.0f : 1.0f);
    }
    // Testing: take input from a recording instead of the controller.
    void play_movie(std::vector<MovieFrame> frames) {
        playback_ = std::move(frames);
        playback_pos_ = 0;
    }

    // Draws the visible picture at 4:3, centered with black bars.
    void draw(SDL_Renderer* renderer, int window_w, int window_h);

private:
    void run_one_frame(uint16_t buttons);
    bool rewind_frame();
    Rewinder rewind_;
    bool rewinding_ = false, rewind_ok_ = false;
    void upload_frame();

    std::unique_ptr<ClassicCore> core_;
    GameId game_ = GameId::SMB1;
    SDL_Renderer* renderer_ = nullptr;
    SDL_Texture* tex_ = nullptr;
    int tex_w_ = 0, tex_h_ = 0;
    ClassicCore::PixelFormat tex_fmt_ = ClassicCore::PixelFormat::RGBA32;
    SDL_AudioStream* stream_ = nullptr;
    double acc_ = 0.0;
    bool paused_ = false;
    int vsync_count_ = 0;
    double vsync_phase_ = 0.0;  // display refreshes elapsed, not yet counted
    double speed_ = 1.0;        // game speed relative to its own rate (see update)
    // Pacing diagnostics, logged every 10 s: game frames run vs. real time, audio queue.
    uint64_t stat_start_ns_ = 0, stat_frames_ = 0, stat_drops_ = 0, stat_updates_ = 0;
    double stat_queue_max_ = 0, stat_ratio_ = 1.0;
    bool stat_locked_ = false;
    void report_pacing();
    bool recompiled_ = false;
    std::vector<MovieFrame> playback_;
    size_t playback_pos_ = 0;
    jukebox::Listener listener_;
    bool muted_ = false;
    uint8_t abilities_ = 0;
    bool narrow_ = false;  // the wide picture is narrower than 16:9
    std::vector<std::filesystem::path> pose_dirs_;
    bool enhanced_ = false, run_ahead_ = true, widescreen_ = false;
    nes::FrameCapture capture_;
    EnhancedNesView view_;
    PoseSheet poses_;
    bool snes_enhanced_ = false;  // the Super NES renderer is the one in use
    snes::FrameCapture snes_capture_;
    EnhancedSnesView snes_view_;
    void push_view() {
        if (snes_enhanced_) snes_view_.push(snes_capture_);
        else view_.push(capture_);
    }
    double alpha_ = 1.0;  // where between the last two game frames the display is
    std::vector<int> heard_;

    // Input recording
    void save_movie();
    Movie movie_;
    std::filesystem::path movie_dir_;
    bool reset_pending_ = false;
    std::vector<MovieFrame> state_movie_;  // the recording when the state was saved
    bool state_reset_pending_ = false;
};

}  // namespace smbg
