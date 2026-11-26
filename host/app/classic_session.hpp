#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <string>

#include "classic/core.hpp"
#include "rom/importer.hpp"

namespace smbg {

// One running Classic Mode game: an emulator core (NES or SNES), its video texture,
// its audio stream, frame pacing and saves.
class ClassicSession {
public:
    ~ClassicSession() { stop(); }

    bool start(SDL_Renderer* renderer, const RomSet& roms, GameId game,
               const std::filesystem::path& save_dir, std::string* error);
    void stop();
    bool active() const { return core_ != nullptr; }
    GameId game() const { return game_; }

    // Advance by real time. On displays at a whole multiple of the console's rate
    // (60/120/180/240 Hz) one frame is locked to every k refreshes; otherwise frames
    // are paced by time.
    void update(double dt_seconds, double display_hz, uint16_t buttons);
    void set_paused(bool p);
    void reset();

    // Draws the visible picture at 4:3, centered with black bars.
    void draw(SDL_Renderer* renderer, int window_w, int window_h);

private:
    void run_one_frame(uint16_t buttons);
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
};

}  // namespace smbg
