#pragma once
// No slowdown (M6; on by default in Story, Freeplay and Remix, decision row 26; testable in
// Classic RC with F6). The original games lag when a crowded frame's logic doesn't finish
// before the next vertical blank. With this on, the hardware around the CPU waits for the game
// to reach its wait-for-the-next-frame loop (nes::Nes::set_no_slowdown).
//
// Per-game wait loops: games/<game>/lag.cfg (measured with `smbg-tool run <game> --idle-scan`).
#include <cstdint>
#include <string>
#include <vector>

#include "rom/rom_db.hpp"

namespace smbg {

// "wait-loop <hex addr>..." lines; '#' starts a comment.
bool parse_wait_loop(const std::string& text, std::vector<uint32_t>& out, std::string* error);
// The wait loop's addresses for a game (embedded games/<game>/lag.cfg), or null.
const std::vector<uint32_t>* wait_loop_for(GameId game);

}  // namespace smbg
