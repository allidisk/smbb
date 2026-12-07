#pragma once
// Ability backports (M7b, PLAN §5.1b): later Mario games' staple moves and rules, as patches on
// the recompiled games (Story and Freeplay; for now the RC entries). Each can be off.
//
// Which ones are on, and the spin jump button, come with every frame's controller bits (the
// recordings keep them, so replays, rewind and run-ahead need nothing else): for the NES games
// bit 8 is the spin button and bits 9-15 are the abilities. The moves' own state is part of the
// machine (nes::Ppu::AbilityState).
#include <cstdint>
#include <vector>

#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

namespace smbg {

enum Ability : uint8_t {
    kSpinJump = 0x01,     // the spin button jumps; bounces off spiky enemies, breaks bricks below when big
    kWallJump = 0x02,     // slides down walls; jump off them
    kGroundPound = 0x04,  // Down in the air
    kStepDown = 0x08,     // a hit takes one power-up step (Fire to Big)
    kCheckpoints = 0x10,  // a flag shows the level's checkpoint
    kCarryShells = 0x20,  // hold Run to carry a still shell
    kHighBounce = 0x40,   // holding jump (or spin) as an enemy is stomped bounces as high as a jump
    kFlutter = 0x80,      // Yoshi's flutter jump: hold jump while falling (SMW)
};
constexpr uint16_t kSpinButton = 0x0100;
constexpr int kAbilityShift = 9;

// Super Mario World (abilities_smw.cpp): its controller bits are libretro's (0-11), so the
// abilities on are bits 12-15: wall jump, ground pound, step-down, Yoshi's flutter.
constexpr uint16_t smw_ability_bits(uint8_t a) {
    return uint16_t(((a & kWallJump) ? 0x1000 : 0) | ((a & kGroundPound) ? 0x2000 : 0) | ((a & kStepDown) ? 0x4000 : 0) | ((a & kFlutter) ? 0x8000 : 0));
}
constexpr uint8_t smw_abilities_from_bits(uint16_t b) {
    return uint8_t(((b & 0x1000) ? kWallJump : 0) | ((b & 0x2000) ? kGroundPound : 0) | ((b & 0x4000) ? kStepDown : 0) | ((b & 0x8000) ? kFlutter : 0));
}
// Its instruction hooks (runtime/snes/runner.hpp), and the hook: true if `pc` was one of them.
std::vector<uint32_t> smw_ability_pcs();
bool smw_ability_hook(uint32_t pc, uint8_t on);

// The abilities a game has (bits of Ability); 0: none (yet).
uint8_t nes_abilities(GameId game);
// This frame's controller bits for a recompiled game: hooks it as needed.
void nes_set_ability_input(GameId game, nes::Nes& nes, uint16_t buttons);
// A checkpoint flag (app/flag_art.hpp) among a frame's extra sprites: its left edge on the screen, the ground's line.
void add_flag(nes::FrameCapture& c, int x, int ground, int design, int frame);
// After a frame: the extra sprites to draw (checkpoint flags).
void nes_ability_fill(GameId game, nes::Nes& nes, nes::FrameCapture& c);

}  // namespace smbg
