#pragma once
// Fixes for the games' own bugs, where they show in normal play (polish). The recompiled games
// only: Classic Mode keeps every original glitch (PLAN §4.3). Each fix is a hook just before one
// instruction of the game's own code (nes::Nes::kHookFixes), which checks the code bytes there
// first, as the other hooks do.
//
// SMB2:
//  - A coin pulled from the grass in Subspace just as Subspace ends came back with the player
//    and could stay on screen (the game carries a held object over into the next area, and a
//    coin is "held" while it's being pulled); one still flying off was lost. Either is now
//    collected then and there, as it would have been a moment later.
#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

namespace smbg {

// Turns on the fixes for a recompiled NES game (nothing for games without any).
void nes_install_fixes(GameId game, nes::Nes& nes);

}  // namespace smbg
