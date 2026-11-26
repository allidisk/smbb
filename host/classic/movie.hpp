#pragma once
// Input movies: every frame's controller state, recorded from power-on.
// Classic Mode records every session automatically; the recompilation verifier replays
// them (identical input => the recompiled game must match the emulator exactly).
//
// File (.smbgmov): "SMBGMOV1", game key (8 bytes, NUL-padded), u32 frame count, then per
// frame: u16 buttons (core-specific bits), u8 flags (bit 0: console reset before this frame).
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace smbg {

struct MovieFrame {
    uint16_t buttons = 0;
    uint8_t flags = 0;
    static constexpr uint8_t kReset = 0x01;
};

struct Movie {
    std::string game_key;
    std::vector<MovieFrame> frames;

    bool save(const std::filesystem::path& p) const;
    bool load(const std::filesystem::path& p, std::string* error = nullptr);
};

}  // namespace smbg
