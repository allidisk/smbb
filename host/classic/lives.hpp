#pragma once
// Infinite lives (M6; the default in Story, Freeplay and Remix, PLAN §5.1; testable in Classic
// RC with F4). No game overs, and every 1-Up turns into something in the game's own style
// (the approved table: docs/milestones/M6-lives.md):
//  - a 1-Up block becomes a multi-coin block;
//  - a chain that would reach "1UP" gives its top score (8000) instead;
//  - 100 coins give no life (the counter rolls over);
//  - per game: SMB3's card and roulette bonuses, SMW's mushrooms, moons and bonus game, SMB2's
//    hearts (see lives.cpp).
// Each change is a hook just before one instruction of the game's own code (nes::Nes::set_pc_hooks
// for the NES games), which adjusts a register or memory. Every hook checks the code bytes at its
// address first, so a different bank (or disk file) mapped there is left alone.
#include <cstdint>
#include <map>
#include <vector>

#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

namespace smbg {

// The hooks for a recompiled NES game, or false if it has none (yet).
bool nes_lives_hooks(GameId game, std::vector<uint16_t>& pcs, nes::Nes::PcHook& fn);

// Data patches: where a game's fixed data (screen layouts, text) shows the lives counter, the
// bytes are changed in the cartridge's program ROM while infinite lives are on. `pattern` finds
// every place ("??" any byte); the bytes from `at` on become `bytes`.
struct LivesDataPatch {
    const char* pattern;
    int at;
    std::vector<uint8_t> bytes;
};
std::vector<LivesDataPatch> nes_lives_data_patches(GameId game);

// Super Mario World's hooks (runtime/snes/runner.hpp's set_pc_hooks).
void smw_lives_hooks(std::vector<uint32_t>& pcs, void (*&fn)(void* ctx, uint32_t pc));

// (Testing) how many times each hook (by address) changed a register or RAM.
const std::map<uint16_t, uint64_t>& lives_hook_changes();
void clear_lives_hook_changes();

}  // namespace smbg
