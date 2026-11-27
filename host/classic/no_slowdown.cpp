#include "classic/no_slowdown.hpp"

#include <cstdlib>
#include <map>
#include <sstream>

extern "C" {
extern const unsigned char smbg_lag_smb1[], smbg_lag_smb2j[], smbg_lag_smb2u[], smbg_lag_smb3[], smbg_lag_smw[];
extern const unsigned long smbg_lag_smb1_size, smbg_lag_smb2j_size, smbg_lag_smb2u_size, smbg_lag_smb3_size, smbg_lag_smw_size;
}

namespace smbg {

bool parse_wait_loop(const std::string& text, std::vector<uint32_t>& out, std::string* error) {
    out.clear();
    std::istringstream in(text);
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (const auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ls(line);
        std::string kw;
        if (!(ls >> kw)) continue;
        if (kw != "wait-loop") {
            if (error) *error = "line " + std::to_string(n) + ": unknown keyword '" + kw + "'";
            return false;
        }
        for (std::string a; ls >> a;) out.push_back(uint32_t(std::strtoul(a.c_str(), nullptr, 16)));
    }
    if (out.empty() && error) *error = "no wait-loop";
    return !out.empty();
}

const std::vector<uint32_t>* wait_loop_for(GameId game) {
    static const std::map<GameId, std::vector<uint32_t>> loops = [] {
        std::map<GameId, std::vector<uint32_t>> m;
        auto add = [&](GameId id, const unsigned char* p, unsigned long n) {
            std::vector<uint32_t> v;
            if (parse_wait_loop(std::string(reinterpret_cast<const char*>(p), n), v, nullptr)) m[id] = v;
        };
        add(GameId::SMB1, smbg_lag_smb1, smbg_lag_smb1_size);
        add(GameId::LostLevels, smbg_lag_smb2j, smbg_lag_smb2j_size);
        add(GameId::SMB2USA, smbg_lag_smb2u, smbg_lag_smb2u_size);
        add(GameId::SMB3, smbg_lag_smb3, smbg_lag_smb3_size);
        add(GameId::SMW, smbg_lag_smw, smbg_lag_smw_size);
        return m;
    }();
    auto it = loops.find(game);
    return it == loops.end() ? nullptr : &it->second;
}

}  // namespace smbg
