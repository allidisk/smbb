#pragma once
// Jukebox playback: each song is played by the game's own sound code, the way NSF/SPC
// music rips work, with no recordings involved.
//
// NES games: the game boots for a moment, then a snapshot is taken at the instant its NMI
// calls the sound routine (so every bank is mapped the way the music code expects). For a
// song, the player restores that snapshot, writes the song request into the game's RAM and
// calls the sound routine once per frame, idling the CPU for the rest of the frame while
// the APU plays.
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "classic/jukebox.hpp"
#include "rom/importer.hpp"

namespace smbg::jukebox {

class MusicPlayer {
public:
    virtual ~MusicPlayer() = default;
    virtual bool start(const Track& t, std::string* error) = 0;
    virtual void run_frame() = 0;
    virtual std::vector<float>& audio() = 0;  // interleaved; cleared by the caller
    virtual int audio_channels() const = 0;
    virtual int audio_rate() const = 0;
    virtual double frame_hz() const = 0;
    // This frame's writes to the sound hardware: a fingerprint (loop detection) and
    // whether there were any (a jingle is over when they stop).
    virtual uint64_t frame_signature() const = 0;
    virtual int frame_writes() const = 0;
    // Players with a natural end (an audio file): reached it, and start over.
    virtual bool finished() const { return false; }
    virtual void restart() {}
};

// The player for a catalog's game (null and `error` set if its ROM is missing).
std::unique_ptr<MusicPlayer> make_player(const Catalog& c, const RomSet& roms, std::string* error);

// One of SMB3's sound effects (a request byte and value: $4F2, $B0 is the tail swing), played by its
// own sound code from the user's ROM: 48 kHz mono samples up to where it goes silent. Empty
// without the ROM.
std::vector<float> smb3_sound(const RomSet& roms, uint16_t request, uint8_t value);

// A sound effect from assets/sfx/<one of the games>/<name>.ogg, the first there is: 48 kHz mono, at a
// level that fits the games' own effects. Empty if there's none.
std::vector<float> sound_file(const std::vector<std::string>& games, const std::string& name);

// Song-level playback on top of a player: songs play their intro and loop twice, then fade
// out over 8 seconds (or loop forever); jingles stop once the audio goes silent. The loop
// points come from tracks.cfg (measured ahead of time with find_loop).
class Playback {
public:
    void start(MusicPlayer* p, const Track& t, bool loop_forever);
    void stop() { player_ = nullptr; }
    bool playing() const { return player_ != nullptr; }
    // Runs one frame; returns false when the song has finished.
    bool run_frame();
    std::vector<float>& audio() { return player_->audio(); }
    int loops() const { return loops_; }      // which time through the loop (1, 2, ...)
    int frames() const { return frame_; }
    bool fading() const { return fade_frames_ > 0; }
    void set_forever(bool f) {
        forever_ = f;
        if (f) fade_frames_ = 0;  // cancel a fade in progress
    }

private:
    MusicPlayer* player_ = nullptr;
    bool jingle_ = false, forever_ = false;
    int frame_ = 0, loops_ = 0, quiet_ = 0, heard_writes_ = 0;
    int fade_frames_ = 0, fade_len_ = 0;
    int intro_ = 0, loop_ = 0;
};

// Measures a song: plays it `frames` frames ahead and finds the period that keeps
// repeating to the end, and where that repetition starts. False if it never settles.
bool find_loop(MusicPlayer& p, const Track& t, int frames, int* intro, int* loop);

}  // namespace smbg::jukebox
