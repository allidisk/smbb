#pragma once
#include <cstddef>
#include <span>
#include <string_view>

namespace smbg {

// Everything the collection needs from the user. Order = Story Mode order.
enum class GameId : int { SMB1, LostLevels, SMB2USA, SMB3, SMW, FdsBios, Count };
constexpr int kGameCount = int(GameId::Count);

enum class RomKind { NES, FDS, SNES, FdsBios };

struct KnownRom {
    GameId id;
    const char* key;         // stable short id: "smb1", "smb2j", ...
    const char* title;       // shown in menus
    const char* dump_name;   // the expected dump (No-Intro style), for error messages
    RomKind kind;
    size_t size;             // size after header stripping
    const char* sha1;        // of the headerless data
    bool required;           // false = optional (Classic falls back without it)
};

// A dump we recognize but deliberately do not use.
struct IgnoredRom {
    const char* sha1;
    const char* reason;
};

std::span<const KnownRom> known_roms();
const KnownRom* find_known_by_sha1(std::string_view sha1_hex);
const KnownRom* find_known_by_id(GameId id);
const IgnoredRom* find_ignored_by_sha1(std::string_view sha1_hex);

}  // namespace smbg
