#pragma once
#include <string>

#include "nes/mapper.hpp"
#include "rom/importer.hpp"

namespace smbg {

// Builds the cartridge description for one of the collection's NES games from the
// verified ROM data (headers were stripped on import, so the board layout comes from here).
bool make_nes_cart(const RomSet& roms, GameId id, nes::CartInfo& out, std::string* error);

bool is_nes_game(GameId id);

}  // namespace smbg
