#include "rom/importer.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>

#include "miniz.h"
#include "rom/sha1.hpp"

namespace fs = std::filesystem;

namespace smbg {
namespace {

constexpr size_t kMaxFileSize = 16 * 1024 * 1024;

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return s;
}

std::string extension_of(const std::string& name) {
    auto dot = name.find_last_of('.');
    auto slash = name.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) return "";
    return lower(name.substr(dot));
}

bool is_rom_extension(const std::string& ext) {
    return ext == ".nes" || ext == ".fds" || ext == ".sfc" || ext == ".smc" || ext == ".rom" ||
           ext == ".bin";
}

bool is_scannable_extension(const std::string& ext) { return ext == ".zip" || is_rom_extension(ext); }

bool starts_with(const std::vector<uint8_t>& b, const char* magic, size_t n) {
    return b.size() >= n && std::memcmp(b.data(), magic, n) == 0;
}

// Raw FDS side: block 1 begins 0x01 "*NINTENDO-HVC*"
bool is_raw_fds(const std::vector<uint8_t>& b) {
    return b.size() >= 15 && b[0] == 0x01 && std::memcmp(b.data() + 1, "*NINTENDO-HVC*", 14) == 0;
}

RomImage decode_single(const std::string& label, const std::vector<uint8_t>& bytes) {
    RomImage img;
    img.source = label;
    const std::string ext = extension_of(label);

    if (starts_with(bytes, "NES\x1a", 4) && bytes.size() >= 16) {
        size_t skip = 16;
        if (bytes[6] & 0x04) skip += 512;  // trainer
        img.kind_guess = RomKind::NES;
        img.header_note = (skip > 16) ? "iNES header + trainer removed" : "iNES header removed";
        if (bytes.size() > skip) img.data.assign(bytes.begin() + skip, bytes.end());
        return img;
    }
    if (starts_with(bytes, "FDS\x1a", 4) && bytes.size() >= 16) {
        img.kind_guess = RomKind::FDS;
        img.header_note = "fwNES header removed";
        img.data.assign(bytes.begin() + 16, bytes.end());
        return img;
    }
    if (is_raw_fds(bytes)) {
        img.kind_guess = RomKind::FDS;
        img.data = bytes;
        return img;
    }
    if (ext == ".sfc" || ext == ".smc") {
        img.kind_guess = RomKind::SNES;
        if (bytes.size() % 1024 == 512) {
            img.header_note = "512-byte copier header removed";
            img.data.assign(bytes.begin() + 512, bytes.end());
        } else {
            img.data = bytes;
        }
        return img;
    }
    if (bytes.size() == 8192) {
        img.kind_guess = RomKind::FdsBios;
        img.data = bytes;
        return img;
    }
    // Unknown container: hash as-is.
    img.kind_guess = RomKind::NES;
    img.data = bytes;
    return img;
}

bool read_file(const fs::path& p, std::vector<uint8_t>& out, std::string& err) {
    std::error_code ec;
    auto size = fs::file_size(p, ec);
    if (ec) { err = "cannot read file size"; return false; }
    if (size > kMaxFileSize) { err = "file too large to be one of these ROMs"; return false; }
    std::ifstream f(p, std::ios::binary);
    if (!f) { err = "cannot open file"; return false; }
    out.resize(size_t(size));
    if (size && !f.read(reinterpret_cast<char*>(out.data()), std::streamsize(size))) {
        err = "read failed";
        return false;
    }
    return true;
}

// Explains an unrecognized image if it looks like one of our games.
std::string guess_wrong_dump(const RomImage& img) {
    for (const auto& k : known_roms()) {
        if (k.kind != img.kind_guess) continue;
        bool looks_like = false;
        if (k.kind == RomKind::SNES && img.data.size() >= 0x7FC0 + 21) {
            std::string title(reinterpret_cast<const char*>(img.data.data() + 0x7FC0), 21);
            looks_like = title.find("SUPER MARIOWORLD") != std::string::npos;
        } else if (k.kind == RomKind::FDS && img.data.size() >= 19) {
            looks_like = std::memcmp(img.data.data() + 16, "SMB", 3) == 0;
        } else if (img.data.size() == k.size) {
            looks_like = true;
        }
        if (looks_like)
            return std::string("Looks like ") + k.title +
                   ", but it is not the expected dump (" + k.dump_name +
                   "). It may be another revision, a different region, or a modified copy.";
    }
    return "Not one of the files this collection uses.";
}

}  // namespace

int RomSet::required_found() const {
    int n = 0;
    for (const auto& k : known_roms())
        if (k.required && has(k.id)) ++n;
    return n;
}

int RomSet::required_total() const {
    int n = 0;
    for (const auto& k : known_roms())
        if (k.required) ++n;
    return n;
}

std::vector<RomImage> decode_file(const std::string& name, const std::vector<uint8_t>& bytes,
                                  std::string* error) {
    std::vector<RomImage> out;
    if (extension_of(name) != ".zip") {
        out.push_back(decode_single(name, bytes));
        return out;
    }

    mz_zip_archive zip;
    std::memset(&zip, 0, sizeof(zip));
    if (!mz_zip_reader_init_mem(&zip, bytes.data(), bytes.size(), 0)) {
        if (error) *error = "not a readable zip archive";
        return out;
    }
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        std::string member = st.m_filename;
        if (!is_rom_extension(extension_of(member))) continue;
        if (st.m_uncomp_size > kMaxFileSize) continue;
        size_t sz = 0;
        void* p = mz_zip_reader_extract_to_heap(&zip, i, &sz, 0);
        if (!p) {
            if (error) *error = "could not extract " + member;
            continue;
        }
        std::vector<uint8_t> data(static_cast<uint8_t*>(p), static_cast<uint8_t*>(p) + sz);
        mz_free(p);
        out.push_back(decode_single(name + " > " + member, data));
    }
    mz_zip_reader_end(&zip);
    if (out.empty() && error && error->empty()) *error = "zip contains no ROM files";
    return out;
}

RomSet import_roms(const std::vector<fs::path>& dirs) {
    RomSet set;
    std::set<fs::path> seen_files;
    std::set<fs::path> seen_dirs;

    for (const auto& dir : dirs) {
        std::error_code ec;
        if (!fs::is_directory(dir, ec)) continue;
        const fs::path canon_dir = fs::weakly_canonical(dir, ec);
        if (!seen_dirs.insert(canon_dir).second) continue;
        set.searched_dirs.push_back(canon_dir.string());

        std::vector<fs::path> entries;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            if (!e.is_regular_file(ec)) continue;
            if (!is_scannable_extension(extension_of(e.path().filename().string()))) continue;
            entries.push_back(e.path());
        }
        std::sort(entries.begin(), entries.end());

        for (const auto& path : entries) {
            auto canon = fs::weakly_canonical(path, ec);
            if (!seen_files.insert(canon).second) continue;  // same file reached via two dirs

            const std::string label = path.string();
            std::vector<uint8_t> bytes;
            std::string err;
            if (!read_file(path, bytes, err)) {
                set.files.push_back({label, FileVerdict::ReadError, err, ""});
                continue;
            }
            auto images = decode_file(label, bytes, &err);
            if (images.empty()) {
                set.files.push_back({label, FileVerdict::ReadError, err, ""});
                continue;
            }
            for (auto& img : images) {
                const std::string hash = to_hex(sha1(img.data.data(), img.data.size()));
                if (const KnownRom* k = find_known_by_sha1(hash)) {
                    auto& slot = set.roms[size_t(k->id)];
                    if (slot) {
                        set.files.push_back({img.source, FileVerdict::Duplicate,
                                             std::string("Another copy of ") + k->title +
                                                 " (already using " + slot->source + ")",
                                             hash});
                    } else {
                        slot = LoadedRom{k, img.source, std::move(img.data)};
                        std::string detail = k->title;
                        if (!img.header_note.empty()) detail += " (" + img.header_note + ")";
                        set.files.push_back({img.source, FileVerdict::Accepted, detail, hash});
                    }
                } else if (const IgnoredRom* ig = find_ignored_by_sha1(hash)) {
                    set.files.push_back({img.source, FileVerdict::Ignored, ig->reason, hash});
                } else {
                    std::string why = guess_wrong_dump(img);
                    const bool wrong = why.rfind("Looks like", 0) == 0;
                    set.files.push_back({img.source,
                                         wrong ? FileVerdict::WrongDump : FileVerdict::Unrecognized,
                                         std::move(why), hash});
                }
            }
        }
    }
    return set;
}

std::vector<fs::path> default_search_dirs(const fs::path& exe_dir, const fs::path& cwd) {
    std::vector<fs::path> dirs;
    auto add = [&](const fs::path& base) {
        if (base.empty()) return;
        dirs.push_back(base / "ROMs");
        dirs.push_back(base);
    };
    // SDL reports the exe folder with a trailing separator; strip it so parent_path()
    // really is the parent folder.
    fs::path exe = exe_dir;
    if (!exe.has_filename()) exe = exe.parent_path();
    add(exe);
    add(exe.parent_path());  // build/ during development -> project root
    add(cwd);
    return dirs;
}

std::string verdict_name(FileVerdict v) {
    switch (v) {
        case FileVerdict::Accepted: return "OK";
        case FileVerdict::Duplicate: return "DUPLICATE";
        case FileVerdict::Ignored: return "IGNORED";
        case FileVerdict::WrongDump: return "WRONG DUMP";
        case FileVerdict::Unrecognized: return "UNKNOWN";
        case FileVerdict::ReadError: return "ERROR";
    }
    return "?";
}

std::string format_report(const RomSet& set) {
    std::ostringstream o;
    o << "Super Mario Beginnings - ROM check\n\n";
    for (const auto& k : known_roms()) {
        const LoadedRom* r = set.get(k.id);
        o << (r ? "  [OK]      " : (k.required ? "  [MISSING] " : "  [absent]  ")) << k.title;
        if (!k.required) o << " (optional)";
        o << "\n";
        if (r)
            o << "            " << r->source << "\n";
        else
            o << "            expected: " << k.dump_name << "\n";
    }
    o << "\nRequired: " << set.required_found() << "/" << set.required_total() << "\n";

    o << "\nFiles examined:\n";
    if (set.files.empty()) o << "  (none)\n";
    for (const auto& f : set.files)
        o << "  " << verdict_name(f.verdict) << ": " << f.source << "\n      " << f.detail << "\n";

    o << "\nSearched:\n";
    for (const auto& d : set.searched_dirs) o << "  " << d << "\n";
    return o.str();
}

}  // namespace smbg
