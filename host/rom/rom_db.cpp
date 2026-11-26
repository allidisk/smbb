#include "rom/rom_db.hpp"

namespace smbg {
namespace {

// SHA-1 values are of the data *after* removing iNES / fwNES / SNES copier
// headers, so re-headered copies of the same dump are still accepted.
constexpr KnownRom kKnown[] = {
    {GameId::SMB1, "smb1", "Super Mario Bros.", "Super Mario Bros. (World)",
     RomKind::NES, 40960, "facee9c577a5262dbe33ac4930bb0b58c8c037f7", true},
    {GameId::LostLevels, "smb2j", "Super Mario Bros.: The Lost Levels",
     "Super Mario Bros. 2 (Japan) (En).fds", RomKind::FDS, 65500,
     "20e50128742162ee47561db9e82b2836399c880c", true},
    {GameId::SMB2USA, "smb2u", "Super Mario Bros. 2", "Super Mario Bros. 2 (USA) (Rev 1)",
     RomKind::NES, 262144, "ff5bcacf7417b4de1c49f9e54c2905d91391455b", true},
    {GameId::SMB3, "smb3", "Super Mario Bros. 3", "Super Mario Bros. 3 (USA) (Rev 1)",
     RomKind::NES, 393216, "bb894d104c796f69ba16587eb66c0275f5c2fc02", true},
    {GameId::SMW, "smw", "Super Mario World", "Super Mario World (USA)",
     RomKind::SNES, 524288, "6b47bb75d16514b6a476aa0c73a683a2a4c18765", true},
    {GameId::FdsBios, "fdsbios", "Famicom Disk System BIOS", "disksys.rom",
     RomKind::FdsBios, 8192, "57fe1bdee955bb48d357e463ccbf129496930b62", false},
};

constexpr IgnoredRom kIgnored[] = {
    {"832abcfce0e4a6f8e215fd8a71803836a179862d",
     "Mapper 40 bootleg cartridge of The Lost Levels. The FDS disk is used instead."},
};

}  // namespace

std::span<const KnownRom> known_roms() { return kKnown; }

const KnownRom* find_known_by_sha1(std::string_view sha1_hex) {
    for (const auto& k : kKnown)
        if (sha1_hex == k.sha1) return &k;
    return nullptr;
}

const KnownRom* find_known_by_id(GameId id) {
    for (const auto& k : kKnown)
        if (k.id == id) return &k;
    return nullptr;
}

const IgnoredRom* find_ignored_by_sha1(std::string_view sha1_hex) {
    for (const auto& i : kIgnored)
        if (sha1_hex == i.sha1) return &i;
    return nullptr;
}

}  // namespace smbg
