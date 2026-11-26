#include "classic/vault.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>

#include "miniz.h"
#include "rom/sha1.hpp"

namespace fs = std::filesystem;

namespace smbg {

// Implemented next to each core.
std::unique_ptr<ClassicCore> make_nes_vault_core(const std::vector<uint8_t>& ines, const std::string& key,
                                                 const fs::path& save_dir, std::string* error);
std::unique_ptr<ClassicCore> make_snes_vault_core(const std::vector<uint8_t>& rom, const std::string& key,
                                                  const fs::path& save_dir, std::string* error);
std::unique_ptr<ClassicCore> make_gb_core(const std::vector<uint8_t>& rom, bool color,
                                          const std::vector<uint8_t>& boot_rom, const std::string& key,
                                          const fs::path& save_dir, std::string* error);
std::unique_ptr<ClassicCore> make_gba_core(const std::vector<uint8_t>& rom, const std::vector<uint8_t>& bios,
                                           const std::string& key, const fs::path& save_dir, std::string* error);

namespace {

// Known-good system files (SHA-1 of the whole file).
constexpr const char* kDmgBoot = "4ed31ec6b0b175bb109c0eb5fd3d193da823339f";
constexpr const char* kCgbBoot = "1293d68bf9643bc4f36954c1e80e38f39864528d";
constexpr const char* kGbaBios = "300c20df6731a33952ded8c436f7f186d25d3492";

std::string lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string ext_of(const std::string& name) {
    const auto dot = name.find_last_of('.');
    return dot == std::string::npos ? "" : lower(name.substr(dot));
}

// "super mario bros. 3" -> "supermariobros3" (for matching manuals to games)
std::string squash(const std::string& s) {
    std::string out;
    for (char c : s)
        if (std::isalnum(static_cast<unsigned char>(c))) out.push_back(char(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

// "Super Mario Land 2 - 6 Golden Coins (USA, Europe) (Rev 2).zip" -> "Super Mario Land 2 - 6 Golden Coins"
std::string title_from_file(const std::string& file) {
    std::string t = fs::path(file).stem().string();
    if (const auto p = t.find(" ("); p != std::string::npos) t.resize(p);
    while (!t.empty() && t.back() == ' ') t.pop_back();
    return t;
}

std::string key_from_title(const std::string& t) {
    std::string k;
    for (char c : t) {
        if (std::isalnum(static_cast<unsigned char>(c))) k.push_back(char(std::tolower(static_cast<unsigned char>(c))));
        else if (!k.empty() && k.back() != '_') k.push_back('_');
    }
    while (!k.empty() && k.back() == '_') k.pop_back();
    return k;
}

bool read_file(const fs::path& p, std::vector<uint8_t>& out) {
    std::error_code ec;
    const auto size = fs::file_size(p, ec);
    if (ec || size > 64u * 1024 * 1024) return false;
    std::ifstream f(p, std::ios::binary);
    out.resize(size_t(size));
    return bool(f.read(reinterpret_cast<char*>(out.data()), std::streamsize(size)));
}

// The first ROM inside a zip (by extension), or the file itself.
bool load_rom_file(const fs::path& p, std::string& inner_name, std::vector<uint8_t>& data) {
    std::vector<uint8_t> bytes;
    if (!read_file(p, bytes)) return false;
    if (ext_of(p.string()) != ".zip") {
        inner_name = p.filename().string();
        data = std::move(bytes);
        return true;
    }
    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) return false;
    bool ok = false;
    for (mz_uint i = 0; i < mz_zip_reader_get_num_files(&zip) && !ok; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        const std::string e = ext_of(st.m_filename);
        if (e != ".nes" && e != ".sfc" && e != ".smc" && e != ".gb" && e != ".gbc" && e != ".gba") continue;
        size_t n = 0;
        if (void* buf = mz_zip_reader_extract_to_heap(&zip, i, &n, 0)) {
            data.assign(static_cast<uint8_t*>(buf), static_cast<uint8_t*>(buf) + n);
            mz_free(buf);
            inner_name = st.m_filename;
            ok = true;
        }
    }
    mz_zip_reader_end(&zip);
    return ok;
}

VaultSystem detect_system(const std::string& name, std::vector<uint8_t>& data, std::string& problem) {
    const std::string e = ext_of(name);
    if (e == ".nes") {
        if (data.size() < 16 || std::memcmp(data.data(), "NES\x1a", 4) != 0) {
            problem = "not an iNES file";
            return VaultSystem::Unknown;
        }
        return VaultSystem::NES;
    }
    if (e == ".sfc" || e == ".smc") {
        if (data.size() % 1024 == 512) data.erase(data.begin(), data.begin() + 512);  // copier header
        return VaultSystem::SNES;
    }
    if (e == ".gb" || e == ".gbc") {
        if (data.size() < 0x150) {
            problem = "file too small";
            return VaultSystem::Unknown;
        }
        // Header byte $143: $80 = Color-enhanced, $C0 = Color only. Color-capable games
        // run as Game Boy Color games (that's how they appear on the hardware they targeted).
        return (data[0x143] & 0x80) ? VaultSystem::GBC : VaultSystem::GB;
    }
    if (e == ".gba") return VaultSystem::GBA;
    problem = "unsupported file type";
    return VaultSystem::Unknown;
}

}  // namespace

const char* system_name(VaultSystem s) {
    switch (s) {
        case VaultSystem::NES: return "NES";
        case VaultSystem::SNES: return "SNES";
        case VaultSystem::GB: return "GAME BOY";
        case VaultSystem::GBC: return "GB COLOR";
        case VaultSystem::GBA: return "GB ADVANCE";
        default: return "?";
    }
}

Extras scan_extras(const std::vector<fs::path>& roots) {
    Extras x;
    std::set<fs::path> seen_dirs;
    auto each_dir = [&](const fs::path& rel, auto&& fn) {
        for (const auto& root : roots) {
            std::error_code ec;
            const fs::path d = fs::weakly_canonical(root / rel, ec);
            if (!fs::is_directory(d, ec) || !seen_dirs.insert(d).second) continue;
            x.searched.push_back(d.string());
            std::vector<fs::path> files;
            for (const auto& e : fs::directory_iterator(d, ec))
                if (e.is_regular_file(ec)) files.push_back(e.path());
            std::sort(files.begin(), files.end());
            for (const auto& f : files) fn(f);
        }
    };

    // ---- BIOS / boot ROMs: identified by checksum, whatever the file is called.
    auto try_bios = [&](const fs::path& f) {
        std::error_code ec;
        const auto size = fs::file_size(f, ec);
        if (ec || (size != 256 && size != 2304 && size != 16384)) return;
        std::vector<uint8_t> d;
        if (!read_file(f, d)) return;
        const std::string h = to_hex(sha1(d.data(), d.size()));
        if (h == kDmgBoot && x.bios.gb.empty()) { x.bios.gb = d; x.bios.gb_source = f.string(); }
        if (h == kCgbBoot && x.bios.gbc.empty()) { x.bios.gbc = d; x.bios.gbc_source = f.string(); }
        if (h == kGbaBios && x.bios.gba.empty()) { x.bios.gba = d; x.bios.gba_source = f.string(); }
    };
    each_dir("ROMs/BIOS", try_bios);
    each_dir("ROMs", try_bios);

    // ---- Manuals
    each_dir("EXTRAS/Manuals", [&](const fs::path& f) {
        if (ext_of(f.string()) != ".pdf") return;
        std::error_code ec;
        x.manuals.push_back(Manual{f.stem().string(), f, uint64_t(fs::file_size(f, ec))});
    });
    // Main games first (collection order), then the Vault games in Vault order, then anything else
    // alphabetically. Titles are compared squashed (lowercase letters and digits only).
    const std::vector<std::string> kMainOrder = {"supermariobros", "lostlevels", "supermariobros2", "supermariobros3",
                                                 "supermarioworld"};
    const std::vector<std::string> kVaultOrder = {
        "mariobros",      "drmario",       "supermariokart",           "supermarioworld2yoshisisland",
        "supermarioland", "supermarioland26goldencoins", "wariolandsupermarioland3", "wariolandii",
        "warioland3",     "warioland4"};
    auto index_in = [](const std::vector<std::string>& order, const std::string& title) {
        const auto it = std::find(order.begin(), order.end(), squash(title));
        return it == order.end() ? -1 : int(it - order.begin());
    };
    auto rank = [&](const Manual& m) {
        if (const int i = index_in(kMainOrder, m.title); i >= 0) return i;
        if (const int i = index_in(kVaultOrder, m.title); i >= 0) return 50 + i;
        return 100;
    };
    std::stable_sort(x.manuals.begin(), x.manuals.end(), [&](const Manual& a, const Manual& b) {
        const int ra = rank(a), rb = rank(b);
        return ra != rb ? ra < rb : lower(a.title) < lower(b.title);
    });

    // ---- Vault games
    each_dir("ROMs/Bonus", [&](const fs::path& f) {
        const std::string e = ext_of(f.string());
        if (e != ".zip" && e != ".nes" && e != ".sfc" && e != ".smc" && e != ".gb" && e != ".gbc" && e != ".gba") return;
        VaultGame g;
        g.file_name = f.filename().string();
        g.title = title_from_file(g.file_name);
        g.key = key_from_title(g.title);
        std::string inner;
        if (!load_rom_file(f, inner, g.data)) {
            g.problem = "couldn't read the file";
        } else {
            g.system = detect_system(inner, g.data, g.problem);
        }
        for (size_t m = 0; m < x.manuals.size(); ++m)
            if (squash(x.manuals[m].title) == squash(g.title)) g.manual = int(m);
        x.vault.push_back(std::move(g));
    });
    // Your chosen order; games not in the list go last, alphabetically.
    auto vault_rank = [&](const VaultGame& g) {
        const int i = index_in(kVaultOrder, g.title);
        return i >= 0 ? i : 100;
    };
    std::stable_sort(x.vault.begin(), x.vault.end(), [&](const VaultGame& a, const VaultGame& b) {
        const int ra = vault_rank(a), rb = vault_rank(b);
        return ra != rb ? ra < rb : lower(a.title) < lower(b.title);
    });
    return x;
}

int manual_for_game(const Extras& x, GameId id) {
    const char* want = nullptr;
    switch (id) {
        case GameId::SMB1: want = "supermariobros"; break;
        case GameId::LostLevels: want = "lostlevels"; break;
        case GameId::SMB2USA: want = "supermariobros2"; break;
        case GameId::SMB3: want = "supermariobros3"; break;
        case GameId::SMW: want = "supermarioworld"; break;
        default: return -1;
    }
    for (size_t m = 0; m < x.manuals.size(); ++m)
        if (squash(x.manuals[m].title) == want) return int(m);
    return -1;
}

std::unique_ptr<ClassicCore> make_vault_core(const VaultGame& g, const BiosSet& bios, const fs::path& save_dir,
                                             std::string* error) {
    if (!g.problem.empty()) {
        if (error) *error = g.problem;
        return nullptr;
    }
    const fs::path dir = save_dir / "vault";
    switch (g.system) {
        case VaultSystem::NES: return make_nes_vault_core(g.data, g.key, dir, error);
        case VaultSystem::SNES: return make_snes_vault_core(g.data, g.key, dir, error);
        case VaultSystem::GB: return make_gb_core(g.data, false, bios.gb, g.key, dir, error);
        case VaultSystem::GBC: return make_gb_core(g.data, true, bios.gbc, g.key, dir, error);
        case VaultSystem::GBA: return make_gba_core(g.data, bios.gba, g.key, dir, error);
        default:
            if (error) *error = "unsupported system";
            return nullptr;
    }
}

}  // namespace smbg
