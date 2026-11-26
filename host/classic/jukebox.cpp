#include "classic/jukebox.hpp"

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <sstream>

// Embedded games/<game>/tracks.cfg files (cmake: smbg_embed_classic).
extern "C" {
extern const unsigned char smbg_tracks_smb1[], smbg_tracks_smb2j[], smbg_tracks_smb2u[], smbg_tracks_smb3[], smbg_tracks_smw[], smbg_tracks_themes[];
extern const unsigned long smbg_tracks_smb1_size, smbg_tracks_smb2j_size, smbg_tracks_smb2u_size, smbg_tracks_smb3_size,
    smbg_tracks_smw_size, smbg_tracks_themes_size;
}

namespace smbg::jukebox {

const Track* Catalog::find(const std::string& group, uint32_t value) const {
    for (const auto& t : tracks)
        if (t.group == group && (t.value == value || std::find(t.also.begin(), t.also.end(), value) != t.also.end()))
            return &t;
    return nullptr;
}

namespace {

// Splits a line into words; "quoted strings" stay one word.
std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= line.size() || line[i] == '#') break;
        if (line[i] == '"') {
            const size_t end = line.find('"', i + 1);
            out.push_back(line.substr(i + 1, end == std::string::npos ? std::string::npos : end - i - 1));
            i = end == std::string::npos ? line.size() : end + 1;
        } else {
            size_t end = i;
            while (end < line.size() && line[end] != ' ' && line[end] != '\t') ++end;
            out.push_back(line.substr(i, end - i));
            i = end;
        }
    }
    return out;
}

uint32_t hexval(const std::string& s) { return uint32_t(std::strtoul(s.c_str(), nullptr, 16)); }

}  // namespace

bool parse_catalog(const std::string& text, Catalog& c, std::string* error) {
    std::istringstream in(text);
    std::string line;
    int n = 0;
    auto fail = [&](const std::string& m) {
        if (error) *error = "line " + std::to_string(n) + ": " + m;
        return false;
    };
    while (std::getline(in, line)) {
        ++n;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        const auto w = words(line);
        if (w.empty()) continue;
        const std::string& cmd = w[0];
        if (cmd == "game" && w.size() >= 3) {
            c.key = w[1];
            c.title = w[2];
        } else if (cmd == "dir" && w.size() >= 2) {
            c.dir = w[1];
        } else if (cmd == "file" && w.size() >= 3) {
            c.files[std::atoi(w[1].c_str())] = w[2];
        } else if (cmd == "unlocks" && w.size() >= 2) {
            c.unlocks = w[1];
        } else if (cmd == "driver" && w.size() >= 2) {
            c.driver = w[1];
        } else if (cmd == "boot" && w.size() >= 2) {
            c.boot_frames = std::atoi(w[1].c_str());
        } else if (cmd == "play" && w.size() >= 2) {
            c.play = hexval(w[1]);
            if (w.size() >= 3) c.play_rom = int32_t(hexval(w[2]));
        } else if (cmd == "probe" && w.size() >= 3) {
            Probe p{w[1], hexval(w[2])};
            if (w.size() >= 7 && w[3] == "when") {  // probe <group> <addr> when <addr> <lo> <hi>
                p.when = int32_t(hexval(w[4]));
                p.lo = uint8_t(hexval(w[5]));
                p.hi = uint8_t(hexval(w[6]));
            }
            c.probes.push_back(p);
        } else if (cmd == "latch" && w.size() >= 2) {
            c.latched.push_back(hexval(w[1]));
        } else if (cmd == "upload" && w.size() >= 3) {
            c.uploads[w[1]] = hexval(w[2]);
        } else if (cmd == "position" && w.size() >= 2) {
            c.position = int32_t(hexval(w[1]));
        } else if (cmd == "request" && w.size() >= 3) {
            c.requests[w[1]] = hexval(w[2]);
        } else if (cmd == "setup" && w.size() >= 3) {
            c.setup.push_back({hexval(w[1]), uint8_t(hexval(w[2]))});
        } else if (cmd == "loop" && w.size() >= 4) {
            // loop <track index> <intro frames> <loop frames>
            const int i = std::atoi(w[1].c_str());
            if (i < 0 || i >= int(c.tracks.size())) return fail("loop for an unknown track");
            c.tracks[size_t(i)].intro = std::atoi(w[2].c_str());
            c.tracks[size_t(i)].loop = std::atoi(w[3].c_str());
        } else if (cmd == "track" && w.size() >= 6) {
            Track t;
            t.index = int(c.tracks.size());
            t.group = w[1];
            // "40" or "40,10": the first number is the one requested, the rest just unlock it.
            std::stringstream vs(w[2]);
            std::string part;
            bool first = true;
            while (std::getline(vs, part, ',')) {
                if (first) t.value = hexval(part);
                else t.also.push_back(hexval(part));
                first = false;
            }
            t.jingle = w[3] == "jingle";
            t.once = w[3] == "once";
            t.name = w[4];
            t.where = w[5];
            c.tracks.push_back(t);
        } else {
            return fail("can't read '" + line + "'");
        }
    }
    if (c.key.empty()) return fail("no 'game' line");
    return true;
}

const std::vector<Catalog>& catalogs() {
    static const std::vector<Catalog> all = [] {
        std::vector<Catalog> v;
        auto add = [&](const unsigned char* data, unsigned long size) {
            Catalog c;
            std::string err;
            if (parse_catalog(std::string(reinterpret_cast<const char*>(data), size), c, &err)) v.push_back(std::move(c));
        };
        add(smbg_tracks_smb1, smbg_tracks_smb1_size);
        add(smbg_tracks_smb2j, smbg_tracks_smb2j_size);
        add(smbg_tracks_smb2u, smbg_tracks_smb2u_size);
        add(smbg_tracks_smb3, smbg_tracks_smb3_size);
        add(smbg_tracks_smw, smbg_tracks_smw_size);
        add(smbg_tracks_themes, smbg_tracks_themes_size);
        return v;
    }();
    return all;
}

namespace {
std::vector<std::filesystem::path>& asset_dir_list() {
    static std::vector<std::filesystem::path> v = {std::filesystem::current_path() / "assets"};
    return v;
}
}  // namespace
void set_asset_dirs(std::vector<std::filesystem::path> dirs) { asset_dir_list() = std::move(dirs); }
const std::vector<std::filesystem::path>& asset_dirs() { return asset_dir_list(); }

const Catalog* catalog_for(const std::string& key) {
    for (const auto& c : catalogs())
        if (c.key == key) return &c;
    return nullptr;
}

// ---- unlocks ------------------------------------------------------------------------

void Unlocks::load(const std::filesystem::path& file) {
    file_ = file;
    heard_.clear();
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        const auto w = words(line);
        if (w.size() < 2) continue;
        auto& s = heard_[w[0]];
        for (size_t i = 1; i < w.size(); ++i) s.insert(std::atoi(w[i].c_str()));
    }
}

bool Unlocks::save() const {
    if (file_.empty()) return false;
    std::error_code ec;
    std::filesystem::create_directories(file_.parent_path(), ec);
    std::ofstream o(file_, std::ios::trunc);
    o << "# Jukebox: songs you've heard in-game (game, then track numbers). Delete a line to re-lock.\n";
    for (const auto& [game, set] : heard_) {
        if (set.empty()) continue;
        o << game;
        for (int i : set) o << ' ' << i;
        o << '\n';
    }
    return bool(o);
}

bool Unlocks::has(const std::string& game, int index) const {
    auto it = heard_.find(game);
    return it != heard_.end() && it->second.count(index);
}

bool Unlocks::add(const std::string& game, int index) {
    if (!heard_[game].insert(index).second) return false;
    save();
    return true;
}

int Unlocks::count(const std::string& game) const {
    auto it = heard_.find(game);
    return it == heard_.end() ? 0 : int(it->second.size());
}

// ---- listener ----------------------------------------------------------------------

int Listener::frame(const uint8_t* ram, size_t size) {
    if (!cat_ || !ram) return -1;
    // Latched addresses (SMW clears its song number after a frame): keep the last one;
    // $80 and up are commands (fade out), meaning nothing plays.
    for (uint32_t a : cat_->latched)
        if (a < size && ram[a] != 0) latch_[a] = ram[a];
    int playing = -1;
    for (const auto& p : cat_->probes) {
        if (p.addr >= size) continue;
        auto l = latch_.find(p.addr);
        const bool latched = std::find(cat_->latched.begin(), cat_->latched.end(), p.addr) != cat_->latched.end();
        const uint32_t value = latched ? (l == latch_.end() ? 0u : l->second) : ram[p.addr];
        if (p.when >= 0 && (size_t(p.when) >= size || ram[p.when] < p.lo || ram[p.when] > p.hi)) continue;
        if (const Track* t = target_ ? target_->find(p.group, value) : nullptr) {
            playing = t->index;
            break;
        }
    }
    if (playing != current_) {
        current_ = playing;
        frames_ = 0;
    }
    if (current_ < 0) return -1;
    if (++frames_ == kHeardFrames) return current_;
    return -1;
}

}  // namespace smbg::jukebox
