#include "classic/movie.hpp"

#include <cstring>
#include <fstream>

namespace smbg {

namespace {
constexpr char kMagic[8] = {'S', 'M', 'B', 'G', 'M', 'O', 'V', '1'};
}

bool Movie::save(const std::filesystem::path& p) const {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    char key[8] = {};
    std::memcpy(key, game_key.data(), std::min<size_t>(game_key.size(), 8));
    const uint32_t n = uint32_t(frames.size());
    f.write(kMagic, 8);
    f.write(key, 8);
    f.write(reinterpret_cast<const char*>(&n), 4);
    for (const auto& fr : frames) {
        f.write(reinterpret_cast<const char*>(&fr.buttons), 2);
        f.write(reinterpret_cast<const char*>(&fr.flags), 1);
    }
    return bool(f);
}

bool Movie::load(const std::filesystem::path& p, std::string* error) {
    auto fail = [&](const char* m) {
        if (error) *error = m;
        return false;
    };
    std::ifstream f(p, std::ios::binary);
    if (!f) return fail("cannot open movie");
    char magic[8], key[9] = {};
    uint32_t n = 0;
    if (!f.read(magic, 8) || std::memcmp(magic, kMagic, 8) != 0) return fail("not a .smbgmov file");
    if (!f.read(key, 8) || !f.read(reinterpret_cast<char*>(&n), 4)) return fail("truncated header");
    game_key = key;
    frames.resize(n);
    for (auto& fr : frames) {
        if (!f.read(reinterpret_cast<char*>(&fr.buttons), 2) || !f.read(reinterpret_cast<char*>(&fr.flags), 1))
            return fail("truncated movie");
    }
    return true;
}

}  // namespace smbg
