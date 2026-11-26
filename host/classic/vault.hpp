#pragma once
// Extras: the Vault (extra games in ROMs/Bonus, emulated as they are) and the Manuals
// (PDFs in EXTRAS/Manuals, scanned by Vimm's Lair, vimm.net).
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "rom/importer.hpp"

namespace smbg {

enum class VaultSystem { NES, SNES, GB, GBC, GBA, Unknown };
const char* system_name(VaultSystem s);  // "NES", "SNES", "GAME BOY", ...

struct VaultGame {
    std::string title;       // from the No-Intro file name, tags removed
    std::string file_name;   // e.g. "Super Mario Land (World) (Rev 1).zip"
    std::string key;         // short file-safe id for saves/movies, e.g. "super_mario_land"
    VaultSystem system = VaultSystem::Unknown;
    std::vector<uint8_t> data;  // ROM image (iNES header kept for NES)
    std::string problem;     // why it can't be played (empty = playable)
    int manual = -1;         // index into Extras::manuals, or -1
};

struct Manual {
    std::string title;             // "Super Mario Bros. 3"
    std::filesystem::path path;    // the PDF
    uint64_t size = 0;
};

// System files the handheld emulators use for their authentic startup screens.
struct BiosSet {
    std::vector<uint8_t> gb, gbc, gba;  // empty = not found / wrong dump
    std::string gb_source, gbc_source, gba_source;
};

struct Extras {
    std::vector<VaultGame> vault;
    std::vector<Manual> manuals;
    BiosSet bios;
    std::vector<std::string> searched;
};

// Scans ROMs/Bonus, ROMs/BIOS and EXTRAS/Manuals under each root (exe folder, its parent,
// the working directory).
Extras scan_extras(const std::vector<std::filesystem::path>& roots);

// The manual for one of the five collection games, or -1.
int manual_for_game(const Extras& x, GameId id);

// A Classic-player core for a Vault game (NES/SNES/GB/GBC/GBA).
std::unique_ptr<ClassicCore> make_vault_core(const VaultGame& g, const BiosSet& bios,
                                             const std::filesystem::path& save_dir, std::string* error);

}  // namespace smbg
