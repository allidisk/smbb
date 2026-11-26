#include "classic/nes_carts.hpp"

namespace smbg {

bool is_nes_game(GameId id) {
    return id == GameId::SMB1 || id == GameId::LostLevels || id == GameId::SMB2USA || id == GameId::SMB3;
}

bool make_nes_cart(const RomSet& roms, GameId id, nes::CartInfo& out, std::string* error) {
    auto fail = [&](const std::string& m) {
        if (error) *error = m;
        return false;
    };
    const LoadedRom* rom = roms.get(id);
    if (!rom) return fail("ROM not found");
    const auto& d = rom->data;

    out = nes::CartInfo{};
    auto split = [&](size_t prg, size_t chr) {
        out.prg.assign(d.begin(), d.begin() + long(prg));
        out.chr.assign(d.begin() + long(prg), d.begin() + long(prg + chr));
    };

    switch (id) {
        case GameId::SMB1:  // NROM-256, vertical mirroring
            out.mapper = 0;
            out.mirroring = nes::Mirroring::Vertical;
            split(0x8000, 0x2000);
            return true;
        case GameId::SMB2USA:  // TSROM (MMC3), 128 KB PRG / 128 KB CHR
            out.mapper = 4;
            split(0x20000, 0x20000);
            return true;
        case GameId::SMB3:  // TSROM (MMC3), 256 KB PRG / 128 KB CHR, 8 KB work RAM
            out.mapper = 4;
            split(0x40000, 0x20000);
            return true;
        case GameId::LostLevels: {
            const LoadedRom* bios = roms.get(GameId::FdsBios);
            if (!bios) return fail("The Famicom Disk System BIOS (disksys.rom) is missing");
            out.fds = true;
            out.fds_disk = d;
            out.fds_bios = bios->data;
            return true;
        }
        default:
            return fail("not an NES game");
    }
}

}  // namespace smbg
