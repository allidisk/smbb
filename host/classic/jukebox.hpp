#pragma once
// The Jukebox (PLAN.md 5.6): every song of every game, unlocked by hearing it in-game.
//
// Per game, games/<game>/tracks.cfg (embedded in the exe) lists the songs and how to find
// and play them: where the game keeps "the song now playing" (probes, for unlocking) and
// how to ask its own sound code for a song (requests, for playback). Addresses and names
// only; no game data.
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace smbg::jukebox {

struct Track {
    int index = 0;      // position in the game's list (stable: unlocks are saved by it)
    std::string group;  // which probe/request it belongs to ("area", "event", ...)
    uint32_t value = 0; // the game's own song number (played when the Jukebox asks for it)
    std::vector<uint32_t> also;  // other numbers that play this same song (they unlock it too)
    bool jingle = false;  // a short jingle: plays once (no loop)
    bool once = false;    // a song that plays through once (ends on silence, like a jingle)
    // Measured once by "smbg-tool jukebox <game> --analyze" (frames): the song plays `intro`
    // frames and then repeats every `loop` frames. 0 = not measured.
    int intro = 0, loop = 0;
    std::string name, where;
};

struct Probe {
    std::string group;
    uint32_t addr = 0;  // in the core's system RAM (NES: $0000-$07FF, SNES: work RAM offset)
    // Optional: only while the byte at `when` is in [lo, hi] (SMW: the game mode decides
    // which music bank the song number belongs to).
    int32_t when = -1;
    uint8_t lo = 0, hi = 0xFF;
};

struct Catalog {
    std::string key;    // "smb1", ... (also the save key); "themes" for the Mario Maker tracks
    std::string title;  // shown in the Jukebox
    std::string driver; // "nes", "snes", "ogg", or "none" (no Jukebox entry: see unlocks)
    std::string unlocks;  // hearing a song here unlocks it in this other game's list
    int boot_frames = 120;   // frames from power-on before the sound driver snapshot
    uint32_t play = 0;       // NES: the game's sound routine, called once per frame
    int32_t play_rom = -1;   // ...and the ROM offset it must be at (banked games), or -1
    std::vector<Probe> probes;  // in priority order (the first one playing a known song wins)
    std::map<std::string, uint32_t> requests;        // group -> request address
    std::vector<std::pair<uint32_t, uint8_t>> setup; // RAM writes before each song (optional)
    std::vector<Track> tracks;
    std::map<std::string, uint32_t> uploads;  // snes: group -> the game's music bank upload routine
    std::vector<uint32_t> latched;    // addresses holding a song number only briefly: remember the last one
    int32_t position = -1;            // snes: APU RAM word holding the music position (loops)
    std::string dir;                  // ogg: folder under assets/
    std::map<int, std::string> files; // ogg: track index -> file name

    const Track* find(const std::string& group, uint32_t value) const;
};

bool parse_catalog(const std::string& text, Catalog& out, std::string* error);

// All catalogs, in Jukebox order (the five games, then the new world themes).
const std::vector<Catalog>& catalogs();
const Catalog* catalog_for(const std::string& key);

// Where assets/ can be (the app sets this from the exe's folder; default: ./assets).
void set_asset_dirs(std::vector<std::filesystem::path> dirs);
const std::vector<std::filesystem::path>& asset_dirs();

// Which songs have been heard: saves/jukebox.cfg, one line per game ("smb1 0 3 5").
class Unlocks {
public:
    void load(const std::filesystem::path& file);
    bool save() const;
    bool has(const std::string& game, int index) const;
    bool add(const std::string& game, int index);  // true if new
    int count(const std::string& game) const;

private:
    std::filesystem::path file_;
    std::map<std::string, std::set<int>> heard_;
};

// Follows a running game: call frame() once per emulated frame with the core's RAM.
// A song counts as heard once it has been playing for `kHeardFrames` frames in a row.
class Listener {
public:
    static constexpr int kHeardFrames = 60;  // ~1 second
    void attach(const Catalog* c) {
        cat_ = c;
        target_ = c && !c->unlocks.empty() ? catalog_for(c->unlocks) : c;
        latch_.clear();
        current_ = -1;
        frames_ = 0;
    }
    const Catalog* catalog() const { return cat_; }
    // Returns the index of a song that just reached "heard", or -1. It belongs to
    // target()'s list (the attached game, or the game it unlocks for).
    int frame(const uint8_t* ram, size_t size);
    const Catalog* target() const { return target_; }

private:
    const Catalog* cat_ = nullptr;
    const Catalog* target_ = nullptr;
    std::map<uint32_t, uint8_t> latch_;  // latched addresses: the last song number seen
    int current_ = -1;
    int frames_ = 0;
};

}  // namespace smbg::jukebox
