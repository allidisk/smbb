#pragma once
#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "rom/rom_db.hpp"

namespace smbg {

// One ROM image pulled out of a file: headers removed, ready to hash.
struct RomImage {
    std::string source;          // "ROMs/foo.zip > foo.nes"
    RomKind kind_guess;          // from header/extension, for messages only
    std::vector<uint8_t> data;   // headerless
    std::string header_note;     // e.g. "iNES header removed"
};

struct LoadedRom {
    const KnownRom* info = nullptr;
    std::string source;
    std::vector<uint8_t> data;   // headerless, verified
};

enum class FileVerdict { Accepted, Duplicate, Ignored, WrongDump, Unrecognized, ReadError };

struct FileReport {
    std::string source;
    FileVerdict verdict;
    std::string detail;
    std::string sha1;
};

struct RomSet {
    std::array<std::optional<LoadedRom>, kGameCount> roms;
    std::vector<FileReport> files;
    std::vector<std::string> searched_dirs;

    const LoadedRom* get(GameId id) const {
        const auto& r = roms[size_t(id)];
        return r ? &*r : nullptr;
    }
    bool has(GameId id) const { return roms[size_t(id)].has_value(); }
    int required_found() const;
    int required_total() const;
    bool all_required() const { return required_found() == required_total(); }
};

// Decodes a file's bytes into zero or more ROM images (zips may hold several).
// `name` is only used for its extension and for labels.
std::vector<RomImage> decode_file(const std::string& name, const std::vector<uint8_t>& bytes,
                                  std::string* error = nullptr);

// Scans the given directories (non-recursive) and verifies everything found.
RomSet import_roms(const std::vector<std::filesystem::path>& dirs);

// ROMs/ and the folder itself, for the exe folder, its parent, and the working directory.
std::vector<std::filesystem::path> default_search_dirs(const std::filesystem::path& exe_dir,
                                                       const std::filesystem::path& cwd);

std::string verdict_name(FileVerdict v);
std::string format_report(const RomSet& set);

}  // namespace smbg
