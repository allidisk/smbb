#pragma once
// Widescreen patch layer (M7, PLAN §5.1 decision row 11): per-game changes that let the
// enhanced renderer draw past the original 256 px without things popping in or vanishing in
// the extensions. For each game:
//  - sprites: the game positions sprites with 8-bit screen coordinates and hides the ones past
//    the screen's edges. The layer follows the game's sprite buffer and works out each
//    sprite's real position (nes::WideInfo), and shows again the ones hidden only for being
//    past the original edge;
//  - spawning and despawning: moved out past the wide picture's edges;
//  - the background beside a status bar, and beyond the start of an area, is the backdrop.
// The game's own logic otherwise stays as it was: collisions and what counts as offscreen
// still go by the original screen.
//
// Each hook checks the code bytes at its address first (like classic/lives.hpp).
#include <cstdint>
#include <vector>

#include "nes/nes.hpp"
#include "rom/rom_db.hpp"

namespace smbg {
namespace snes { struct FrameCapture; }

// Extra pixels on each side the patches are written for (the widest case: 16:9 with square
// pixels is 398 px, 71 more on each side).
constexpr int kWideMargin = 72;

// In the recorded controller bits (NES): the picture is narrower than 16:9 (down to 16:10). Where
// the player is stopped at its edges depends on it (SMB1, the Lost Levels).
constexpr uint16_t kNarrowView = 0x8000;

// Installs (or removes, `on` false) a recompiled NES game's widescreen patches. False if it
// has none (yet).
bool nes_set_widescreen(GameId game, nes::Nes& nes, bool on);

// After a frame: adds what the capture can't know to it (the level around the screen, for the
// games that keep it in memory).
void nes_wide_fill(GameId game, nes::Nes& nes, nes::FrameCapture& c);
// The circle that replaces SMB3's effect as a level is entered (FrameCapture::iris); with or without widescreen.
void nes_iris_fill(GameId game, nes::Nes& nes, nes::FrameCapture& c);
// The same for Super Mario World (the level's tiles around the screen go into the captured tilemap).
void smw_wide_fill(snes::FrameCapture& c);
void smw_iris_fill(snes::FrameCapture& c);  // the spotlight (with or without widescreen)
void smw_set_widescreen(bool on);  // installs or removes its sprite patches

}  // namespace smbg
