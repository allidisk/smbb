#pragma once
// Input movies: every frame's controller state, recorded from power-on.
// Classic Mode records every session automatically; the recompilation verifier replays
// them (identical input => the recompiled game must match the emulator exactly).
//
// File (.smbgmov): "SMBGMOV2", u16 key length + game key, u32 frame count, then per frame:
// u16 buttons (core-specific bits), u8 flags (bit 0: console reset before this frame; M6: bit 7
// set, bits 1-3 say whether no slowdown, infinite lives and widescreen (M7) were on for this frame, since they
// change how the game plays and can be switched during a session; older files have bit 7 clear).
// Then, optionally (M6): "SRAM", u32 length, the cartridge's save as it was at power-on, so a
// replay starts from the same save (older readers stop before it; older files have none).
// ("SMBGMOV1" files, with an 8-byte NUL-padded key, still load.)
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace smbg {

struct MovieFrame {
    uint16_t buttons = 0;
    uint8_t flags = 0;
    static constexpr uint8_t kReset = 0x01;
    static constexpr uint8_t kNoSlowdown = 0x02;     // (with kSettings)
    static constexpr uint8_t kInfiniteLives = 0x04;  // (with kSettings)
    static constexpr uint8_t kWidescreen = 0x08;     // (with kSettings; M7: its patches move spawning)
    static constexpr uint8_t kNarrowView = 0x10;     // (with kSettings, kWidescreen: a 16:10 picture rather than 16:9)
    static constexpr uint8_t kSettings = 0x80;       // bits 1-2 are recorded
};

struct Movie {
    std::string game_key;
    std::vector<MovieFrame> frames;
    std::vector<uint8_t> save_ram;  // the save the recording started from (empty: unknown / none)

    bool save(const std::filesystem::path& p) const;
    bool load(const std::filesystem::path& p, std::string* error = nullptr);
};

}  // namespace smbg
