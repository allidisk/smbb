#pragma once
// Pairs each sprite of a frame with the sprite of the previous frame it most likely moved
// from, so the enhanced renderers can draw it in between (M6). Shared by the NES and Super NES
// renderers; the sprites come in as plain positions and sizes.
//
// Touching sprites form an object, and an object gets one move (within 16 px): each of its
// sprites the move lines up with a previous sprite scores 512 minus the move's squared length,
// so a long move needs about twice the matches of a short one. Each previous sprite pairs once,
// best-matching objects first; sprites of an object left over try again on their own. Why each
// rule is there: docs/milestones/M6.md.
#include <vector>

namespace smbg {

struct PairSprite {
    int x = 0, y = 0;  // top-left, screen pixels
    int w = 8, h = 8;
    int tile = 0;      // only breaks exact ties
    bool shown = false;
};

// out[i] = index into `prev` that cur[i] moved from, or -1 (drawn where it is).
void pair_sprites(const std::vector<PairSprite>& prev, const std::vector<PairSprite>& cur, std::vector<int>& out);

}  // namespace smbg
