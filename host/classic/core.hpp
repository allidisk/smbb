#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "rom/importer.hpp"

namespace smbg::rt {
struct Module;
}

namespace smbg {
namespace nes { struct FrameCapture; class Nes; }
namespace snes { struct FrameCapture; }

// What the front end needs from an emulator core, NES or SNES. SDL-free so the
// console tool can use it too.
class ClassicCore {
public:
    enum class PixelFormat { RGBA32, XRGB8888 };  // byte order as SDL names them
    struct Video {
        const uint32_t* pixels = nullptr;
        int width = 0, height = 0, pitch = 0;  // pitch in pixels
        PixelFormat format = PixelFormat::RGBA32;
    };
    struct Crop {
        int x, y, w, h;  // visible part of the frame (TV overscan)
    };

    virtual ~ClassicCore() = default;

    virtual void power() = 0;
    virtual void reset() = 0;
    virtual void run_frame() = 0;

    // Controller bits. NES: A,B,Select,Start,Up,Down,Left,Right in bits 0-7 (recompiled games:
    // bit 8 the spin button, bits 9-14 the ability backports that are on; classic/abilities.hpp).
    // SNES: libretro joypad ids as bits (B=0, Y=1, Select=2, Start=3, Up..Right=4-7,
    // A=8, X=9, L=10, R=11).
    virtual void set_buttons(uint16_t buttons) = 0;

    // Which button layout set_buttons() expects (NES bits, or libretro-style SNES bits,
    // which Game Boy / GBA cores also use: B, A, L, R, Start, Select, D-pad).
    enum class InputLayout { NES, SNES };
    virtual InputLayout input_layout() const { return InputLayout::SNES; }
    // Shape of the visible picture on a real screen (4:3 TV, 10:9 Game Boy, 3:2 GBA).
    virtual double display_aspect() const { return 4.0 / 3.0; }

    // Enhanced renderer (NES): have the PPU describe each frame it draws (null: stop).
    virtual bool set_frame_capture(nes::FrameCapture* c) { (void)c; return false; }
    // Independent music and sound effects (M6; classic/sound_split.hpp): an effect never cuts
    // out the music. False if this game can't (only the recompiled NES games, so far).
    virtual bool set_independent_sound(bool on) { (void)on; return false; }
    virtual bool independent_sound() const { return false; }
    // No slowdown (M6; classic/no_slowdown.hpp): crowded frames don't lag. False if this game
    // can't (the recompiled games only).
    virtual bool set_no_slowdown(bool on) { (void)on; return false; }
    virtual bool no_slowdown() const { return false; }
    virtual uint64_t lag_frames() const { return 0; }  // (testing) frames that lagged since set_no_slowdown
    // The cartridge's save (battery RAM) as it is now, and replacing it (replays of recordings
    // start from the save they were made with). Empty / false: no save.
    virtual std::vector<uint8_t> save_ram() { return {}; }
    virtual bool load_save_ram(const std::vector<uint8_t>& d) { (void)d; return false; }
    // Infinite lives (M6; classic/lives.hpp): no game overs, 1-Ups become coins and the like.
    // False if this game can't (the recompiled games only).
    virtual bool set_infinite_lives(bool on) { (void)on; return false; }
    virtual bool infinite_lives() const { return false; }
    // Widescreen (M7; classic/widescreen.hpp): the game's patches for drawing past the
    // original screen edges (the frame capture then carries a WideInfo). False if this game
    // has none (yet).
    virtual bool set_widescreen(bool on) { (void)on; return false; }
    virtual bool widescreen() const { return false; }
    // The wide picture is narrower than 16:9 (down to 16:10): where the player is stopped at its
    // edges depends on it (SMB1, the Lost Levels). Recorded with every frame (MovieFrame).
    virtual void set_narrow_view(bool on) { (void)on; }
    // Ability backports (M7b; classic/abilities.hpp): the ones this game has (bits of Ability).
    // Which are on, and the spin button, come with the controller bits (set_buttons).
    virtual uint8_t abilities() const { return 0; }
    // The controller bits that say which abilities are on (NES: bits 9-15; SNES: bits 12-14).
    virtual uint16_t ability_bits(uint8_t a) const { return uint16_t(a << 9); }
    // (Tools) the NES inside, for the NES games.
    virtual nes::Nes* nes_machine() { return nullptr; }
    // Super NES frame capture (M6, the enhanced SMW renderer): every frame drawn is described
    // into *c (snes/capture.hpp); null turns it off. `ppu_draws` false turns the PPU's own
    // drawing off (the enhanced renderer draws from the capture; the game can't tell). False if
    // this core can't.
    virtual bool set_snes_capture(snes::FrameCapture* c, bool ppu_draws = true) { (void)c; (void)ppu_draws; return false; }

    virtual Video video() = 0;
    virtual Crop visible() const = 0;  // in the current frame's pixels
    virtual double frame_hz() const = 0;

    // Audio produced by the last run_frame(): interleaved float, cleared by the caller.
    virtual std::vector<float>& audio() = 0;
    virtual int audio_channels() const = 0;
    virtual int audio_rate() const = 0;

    // Battery / disk saves (the core decides the file name inside `save_dir`).
    virtual void flush_save() {}

    // Save states: one quick slot, kept in memory while the game runs.
    // (Not available for recompiled games: their state includes a native call stack.)
    virtual bool supports_states() const { return false; }
    virtual bool save_state() { return false; }
    virtual bool load_state() { return false; }
    virtual bool has_state() const { return false; }
    // A second, temporary slot (run-ahead): never touches the quick-save slot.
    virtual bool save_temp_state() { return false; }
    virtual bool load_temp_state() { return false; }
    // Rewind (M6): any number of snapshots of the whole machine, kept by the caller (this
    // session only, like the quick slot). Null: this core can't.
    struct Snapshot {
        virtual ~Snapshot() = default;
        virtual size_t bytes() const = 0;  // memory it holds, roughly
    };
    virtual std::unique_ptr<Snapshot> snapshot() { return nullptr; }
    virtual bool restore(const Snapshot& s) { (void)s; return false; }

    // For tooling (RAM dumps).
    virtual const uint8_t* system_ram(size_t* size) = 0;
};

// Builds the right core for one of the collection's games. `save_dir` is where
// battery / disk saves live.
// `recompiled` runs the game's static recompilation instead of the emulator's CPU
// (only where has_recompilation() says one was built).
std::unique_ptr<ClassicCore> make_classic_core(const RomSet& roms, GameId game,
                                               const std::filesystem::path& save_dir, bool recompiled,
                                               std::string* error);
bool has_recompilation(GameId game);
// The generated module for a recompiled game, or null.
const rt::Module* recompiled_module(GameId game);

}  // namespace smbg
