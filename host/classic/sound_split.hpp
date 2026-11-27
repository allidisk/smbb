#pragma once
// Independent music and sound effects for the NES games (M6, Story Mode; testable in Classic
// RC with F7).
//
// On the real hardware a sound effect takes over one of the music's channels: Mario's jump in
// SMB1 cuts out a music voice. Here the game's own sound routine also runs in two extra
// "voices" every frame, each a small NES of its own (CPU, RAM, cartridge banks, APU; no PPU):
//  - the music voice only ever gets the game's music requests (and pause),
//  - each effects voice only ever gets its share of the sound-effect requests (sound.cfg's
//    `effects` lines: a queue, or some bits of one). The games give each effect queue a channel,
//    and some queues share one, so in the original one effect cuts another off (SMB3's P-meter
//    ringing and its tail wag; a coin while gliding). With a voice each, they overlap.
// Each keeps its own copy of the sound routine's RAM; the rest of the game's RAM and its bank
// layout are copied in at the moment the game calls the routine, so both see exactly what the
// real one sees. Their sound is mixed. The game itself is untouched: its own sound routine
// still runs as always (the game logic can't tell), its APU output just isn't played.
//
// Per-game layout: games/<game>/sound.cfg (measured with `smbg-tool sound-map`).
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

namespace smbg {

struct SoundSplitSpec {
    uint16_t play = 0;      // the sound routine
    int32_t play_rom = -1;  // ...and the ROM offset it must be at (banked games), or -1
    std::vector<std::pair<uint16_t, uint16_t>> own;  // RAM ranges only the sound routine uses
    std::vector<uint16_t> music;                     // the music voice's request bytes
    struct Request {
        uint16_t addr = 0;
        uint8_t mask = 0xFF;  // the bits of the request byte this voice gets
    };
    std::vector<std::vector<Request>> effects;  // each effects voice's requests
    std::vector<uint16_t> effect_addrs() const;  // every effects request byte (once each)
};

bool parse_sound_split(const std::string& text, SoundSplitSpec& out, std::string* error);
// The layout for a game (embedded games/<game>/sound.cfg), or null.
const SoundSplitSpec* sound_split_for(GameId game);

class NesSoundSplit {
public:
    bool init(const SoundSplitSpec& spec, const nes::CartInfo& cart, std::string* error);
    const SoundSplitSpec& spec() const { return spec_; }

    // The game is calling its sound routine: take its RAM and banks as they are now.
    void game_calls(nes::Nes& game);
    // One frame of sound from both voices (mono, 48 kHz, Classic Mode's level), appended.
    // `banks`: the game's cartridge state now (after its frame): the voices play the rest of
    // the frame with it, since the sample channel (DMC) reads its samples through whatever is
    // mapped while it plays, and the game maps other banks while it calls its sound routine.
    // False (and nothing appended) until the game first calls its sound routine: until then
    // (power-on, the disk BIOS's chime) the game's own sound is what plays.
    bool run_frame(std::vector<float>& out, const nes::Mapper& banks);
    // Starting over (split turned on, or a state loaded): the voices take the game's whole
    // sound state at the next call, so what is playing carries on.
    void resync() { synced_ = false; }

    // Save states (the voices are part of the game's sound).
    struct State {
        std::vector<std::unique_ptr<nes::Nes::Snapshot>> voice;
        std::vector<double> debt;
        std::vector<std::vector<float>> pending;
        bool synced = false;
    };
    std::unique_ptr<State> save() const;
    void load(const State& s);

private:
    struct Voice {
        nes::Nes nes;
        double debt = 0;            // CPU cycles of this frame still to run
        std::vector<float> pending; // samples not mixed yet
    };
    void run_voice(int i, bool call, const nes::Mapper& banks);

    SoundSplitSpec spec_;
    std::vector<std::unique_ptr<Voice>> voice_;  // 0 music, then the effects voices
    std::vector<uint16_t> effect_addrs_;
    std::array<bool, 0x800> owned_{};
    std::array<uint8_t, 0x800> game_ram_{};
    std::unique_ptr<nes::Mapper> game_mapper_;
    std::unique_ptr<nes::Apu> game_apu_;  // for resync
    bool called_ = false;  // the game called its sound routine this frame
    bool synced_ = false;
    int debug_frame_ = 0;
};

}  // namespace smbg
