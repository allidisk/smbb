#pragma once
#include <SDL3/SDL.h>

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace smo {

// One running Classic Mode game: the emulator, its video texture, its audio stream,
// frame pacing and save files.
class ClassicSession {
public:
    ~ClassicSession() { stop(); }

    bool start(SDL_Renderer* renderer, const RomSet& roms, GameId game,
               const std::filesystem::path& save_dir, std::string* error);
    void stop();
    bool active() const { return nes_ != nullptr; }
    GameId game() const { return game_; }

    // Advance by real time. `display_hz` lets us lock one emulated frame to each
    // refresh on ~60 Hz displays (smoothest), otherwise frames are paced by time.
    void update(double dt_seconds, double display_hz, uint8_t buttons);
    void set_paused(bool p);
    void reset();

    // Draws the picture at 4:3 (8 lines of overscan cropped top and bottom, like a TV),
    // centered with black bars.
    void draw(SDL_Renderer* renderer, int window_w, int window_h);

private:
    void run_one_frame(uint8_t buttons);
    void flush_save(bool force);

    std::unique_ptr<nes::Nes> nes_;
    GameId game_ = GameId::SMB1;
    SDL_Texture* tex_ = nullptr;
    SDL_AudioStream* stream_ = nullptr;
    std::vector<uint32_t> rgba_;
    double acc_ = 0.0;
    bool paused_ = false;
    std::filesystem::path save_path_;
    uint64_t frames_ = 0;
    int vsync_count_ = 0;
};

}  // namespace smo
