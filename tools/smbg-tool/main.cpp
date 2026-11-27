// smbg-tool: console companion to the game.
//
//   smbg-tool check-roms [--roms <dir>]...
//       Verify ROMs. Exit 0 if every required ROM is present.
//
//   smbg-tool test-rom <file.nes> [--seconds N]
//       Run an accuracy test ROM that reports through $6000 (blargg protocol).
//       Prints the ROM's own result text; exit 0 on pass.
//
//   smbg-tool run <smb1|smb2j|smb2u|smb3|smw> [options]
//       Run one of the collection's NES games headless.
//         --frames N               frames to run (default 600)
//         --press <spec>           button presses, e.g. "start@120+5,right@200+300,a@260+20"
//         --png <file>             save the last frame
//         --png-every N <prefix>   save a frame every N frames as <prefix>_<frame>.png
//         --wav <file>             save the audio
//         --ram <file>             dump the 2 KB of CPU RAM after the run
//         --coverage <file>        write an executed-code bitmap (1 bit per PRG byte / RAM byte)
//         --roms <dir>             ROM search folder
//
//   smbg-tool verify-smw [--frames N] [--press spec | --movie file] [--add-entries games/smw/entries.cfg]
//       Run Super Mario World on bsnes, then recompiled, and compare every frame (picture,
//       audio, work RAM, video RAM). Collects the entry points only indirect jumps reach.
//
//   smbg-tool jukebox <game> [--track N] [--wav dir]
//       Play a game's Jukebox songs through its own sound code: length, loops, loudness.
//
//   smbg-tool jukebox-scan <game> <recording.smbgmov>... [--png-dir dir]
//       Replay recordings and list every song the Jukebox probes see, and when.
//
//   smbg-tool ram-watch <game> <addr>[,<addr>...] [--press spec | --movie file] [--frames N] [--png-dir d]
//       Print every change of some RAM bytes (SNES: work RAM offsets), with screenshots.
//
//   smbg-tool compose-test <nes game> [--movie m | --press spec] [--frames N] [--png prefix]
//   smbg-tool compose-test ... --pair-check   (sprite pairing must not swap halves of an object)
//   smbg-tool runahead-test <nes game> --movie m [--recompiled]   (run-ahead frames match the real ones)
//       Re-render every captured frame with the enhanced renderer's reference and compare
//       it with the PPU's own picture.
//
//   smbg-tool bench-vault <index|title words|recording.smbgmov> [--frames N] [--press spec] [--window N] [--png <file>] [--png-every N <prefix>]
//       Time a Vault game headless: per-frame cost, the slowest windows, and how many
//       frames miss the 60 fps budget. --png saves the frame at the slowest window.
//       Saves go to a temp folder, never to saves/.
#include <algorithm>
#include <chrono>
#include <process.h>  // _getpid
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/movie.hpp"
#include "runtime/nes/runner.hpp"
#include "classic/nes_carts.hpp"
#include "classic/vault.hpp"
#include "classic/music_player.hpp"
#include "libretro.h"
#include "runtime/snes/runner.hpp"
#include "miniz.h"
#include "nes/compositor.hpp"
#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;

// A per-process scratch folder, deleted again when it goes out of scope.
struct TempDir {
    fs::path path;
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};


namespace {

int usage() {
    std::puts(
        "usage:\n"
        "  smbg-tool check-roms [--roms <dir>]...\n"
        "  smbg-tool test-rom <file.nes> [--seconds N]\n"
        "  smbg-tool run <smb1|smb2j|smb2u|smb3|smw> [--frames N] [--press spec] [--png f]\n"
        "           [--png-every N prefix] [--wav f] [--ram f] [--coverage f] [--roms dir]\n"
        "  smbg-tool verify <smb1|smb2u|smb3> [--frames N] [--press spec | --movie f.smbgmov] [--quiet]\n"
        "  smbg-tool state-test <smb1|smb2j|smb2u|smb3|smw> [--movie-out f.smbgmov]");
    return 2;
}

bool read_all(const fs::path& p, std::vector<uint8_t>& out) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

bool write_all(const fs::path& p, const void* data, size_t n) {
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    f.write(static_cast<const char*>(data), std::streamsize(n));
    return bool(f);
}

bool write_png(const fs::path& p, smbg::nes::Nes& nes) {
    std::vector<uint32_t> px(256 * 240);
    nes.frame_rgba(px.data());
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(px.data(), 256, 240, 4, &len, 6, MZ_FALSE);
    if (!png) return false;
    const bool ok = write_all(p, png, len);
    mz_free(png);
    return ok;
}

bool write_wav(const fs::path& p, const std::vector<float>& s, int rate) {
    std::vector<int16_t> pcm(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        float v = s[i] * 1.6f;  // NES output sits well below full scale
        v = v < -1 ? -1 : (v > 1 ? 1 : v);
        pcm[i] = int16_t(v * 32767);
    }
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t data = uint32_t(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + data); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(1);
    u32(uint32_t(rate)); u32(uint32_t(rate * 2)); u16(2); u16(16); f.write("data", 4); u32(data);
    f.write(reinterpret_cast<const char*>(pcm.data()), data);
    return bool(f);
}

// --------------------------------------------------------------------------

int cmd_check_roms(int argc, char** argv) {
    std::vector<fs::path> dirs;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--roms") && i + 1 < argc) dirs.emplace_back(argv[++i]);
        else return usage();
    }
    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path());
    smbg::RomSet set = smbg::import_roms(dirs);
    std::fputs(smbg::format_report(set).c_str(), stdout);
    return set.all_required() ? 0 : 1;
}

int cmd_test_rom(int argc, char** argv) {
    if (argc < 3) return usage();
    double seconds = 60;
    int ppu_offset = -1;
    bool legacy = false;  // 2005-era blargg tests: result code in $F8 (1 = pass)
    for (int i = 3; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--legacy")) { legacy = true; continue; }
        if (!std::strcmp(argv[i], "--seconds") && i + 1 < argc) seconds = std::atof(argv[++i]);
        else if (!std::strcmp(argv[i], "--ppu-offset") && i + 1 < argc) ppu_offset = std::atoi(argv[++i]);
        else return usage();
    }
    std::vector<uint8_t> file;
    if (!read_all(argv[2], file)) {
        std::printf("cannot read %s\n", argv[2]);
        return 2;
    }
    smbg::nes::CartInfo cart;
    std::string err;
    if (!smbg::nes::parse_ines(file, cart, &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    smbg::nes::Nes nes;
    if (!nes.load(std::move(cart), &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    if (ppu_offset >= 0) nes.ppu_offset = ppu_offset;
    nes.power();

    auto wram = [&](uint16_t a) -> uint8_t {
        uint8_t* w = nes.mapper()->work_ram();
        return w ? w[a - 0x6000] : 0;
    };
    if (legacy) {
        const int frames = int((seconds > 10 ? 10 : seconds) * 60);
        for (int f = 0; f < frames; ++f) nes.run_frame();
        const uint8_t r = nes.ram()[0xF8];
        std::printf("[%s] result code %d\n", r == 1 ? "PASS" : "FAIL", r);
        return r == 1 ? 0 : 1;
    }
    const int max_frames = int(seconds * 60);
    bool started = false;
    int reset_at = -1;
    for (int f = 0; f < max_frames; ++f) {
        nes.run_frame();
        const bool sig = wram(0x6001) == 0xDE && wram(0x6002) == 0xB0 && wram(0x6003) == 0x61;
        if (!sig) continue;
        const uint8_t status = wram(0x6000);
        if (status == 0x80) {
            started = true;
            continue;
        }
        if (status == 0x81) {  // test asks for a reset after a short delay
            if (reset_at < 0) reset_at = f + 10;
            if (f >= reset_at) {
                nes.reset();
                reset_at = -1;
            }
            continue;
        }
        if (!started && status != 0) continue;
        std::string text;
        for (uint16_t a = 0x6004; a < 0x7000; ++a) {
            const uint8_t c = wram(a);
            if (!c) break;
            text.push_back(char(c));
        }
        std::printf("%s", text.c_str());
        if (!text.empty() && text.back() != '\n') std::printf("\n");
        std::printf("[%s] result code %d\n", status == 0 ? "PASS" : "FAIL", status);
        return status == 0 ? 0 : 1;
    }
    std::printf("[TIMEOUT] test did not finish (started=%d)\n", started);
    return 3;
}

struct Press {
    uint16_t button;
    int start, length;
};

bool parse_presses(const std::string& spec, std::vector<Press>& out, bool snes = false) {
    std::stringstream ss(spec);
    std::string item;
    while (std::getline(ss, item, ',')) {
        const auto at = item.find('@');
        const auto plus = item.find('+');
        if (at == std::string::npos) return false;
        const std::string name = item.substr(0, at);
        const int start = std::atoi(item.substr(at + 1, plus == std::string::npos ? std::string::npos : plus - at - 1).c_str());
        const int len = plus == std::string::npos ? 1 : std::atoi(item.substr(plus + 1).c_str());
        uint16_t b = 0;
        if (snes) {
            // libretro joypad ids
            static const char* kNames[12] = {"b", "y", "select", "start", "up", "down", "left", "right", "a", "x", "l", "r"};
            for (int i = 0; i < 12; ++i)
                if (name == kNames[i]) b = uint16_t(1 << i);
            if (!b) return false;
            out.push_back({b, start, len});
            continue;
        }
        if (name == "a") b = smbg::nes::kA;
        else if (name == "b") b = smbg::nes::kB;
        else if (name == "select") b = smbg::nes::kSelect;
        else if (name == "start") b = smbg::nes::kStart;
        else if (name == "up") b = smbg::nes::kUp;
        else if (name == "down") b = smbg::nes::kDown;
        else if (name == "left") b = smbg::nes::kLeft;
        else if (name == "right") b = smbg::nes::kRight;
        else return false;
        out.push_back({b, start, len});
    }
    return true;
}

// Runs any game through the ClassicCore interface (used for the SNES core).
bool write_png_video(const fs::path& p, const smbg::ClassicCore::Video& v) {
    std::vector<uint32_t> px(size_t(v.width) * v.height);
    for (int y = 0; y < v.height; ++y)
        for (int x = 0; x < v.width; ++x) {
            uint32_t c = v.pixels[size_t(y) * v.pitch + x];
            if (v.format == smbg::ClassicCore::PixelFormat::XRGB8888)  // 0x00RRGGBB -> RGBA bytes
                c = 0xFF000000u | ((c & 0xFF) << 16) | (c & 0xFF00) | ((c >> 16) & 0xFF);
            px[size_t(y) * v.width + x] = c;
        }
    size_t len = 0;
    void* png = tdefl_write_image_to_png_file_in_memory_ex(px.data(), v.width, v.height, 4, &len, 6, MZ_FALSE);
    if (!png) return false;
    const bool ok = write_all(p, png, len);
    mz_free(png);
    return ok;
}

bool write_wav_n(const fs::path& p, const std::vector<float>& s, int rate, int channels) {
    std::vector<int16_t> pcm(s.size());
    for (size_t i = 0; i < s.size(); ++i) pcm[i] = int16_t(std::max(-1.0f, std::min(1.0f, s[i])) * 32767);
    std::ofstream f(p, std::ios::binary);
    if (!f) return false;
    auto u32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto u16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t data = uint32_t(pcm.size() * 2);
    f.write("RIFF", 4); u32(36 + data); f.write("WAVEfmt ", 8); u32(16); u16(1); u16(uint16_t(channels));
    u32(uint32_t(rate)); u32(uint32_t(rate * channels * 2)); u16(uint16_t(channels * 2)); u16(16); f.write("data", 4); u32(data);
    f.write(reinterpret_cast<const char*>(pcm.data()), data);
    return bool(f);
}

int run_generic(const smbg::RomSet& roms, smbg::GameId id, int frames, const std::vector<Press>& presses,
                const std::string& png, int png_every, const std::string& png_prefix, const std::string& wav,
                const std::string& ram) {
    std::string err;
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / ("tool-saves-" + std::to_string(_getpid()));
    const TempDir temp_dir_cleanup{save_dir};  // removed when the command finishes
    auto core = smbg::make_classic_core(roms, id, save_dir, false, &err);
    if (!core) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    core->power();
    std::vector<float> audio;
    for (int f = 0; f < frames; ++f) {
        uint16_t b = 0;
        for (const auto& p : presses)
            if (f >= p.start && f < p.start + p.length) b |= p.button;
        core->set_buttons(b);
        core->run_frame();
        auto& s = core->audio();
        if (!wav.empty()) audio.insert(audio.end(), s.begin(), s.end());
        s.clear();
        if (png_every > 0 && (f + 1) % png_every == 0) {
            char name[64];
            std::snprintf(name, sizeof(name), "_%05d.png", f + 1);
            write_png_video(png_prefix + name, core->video());
        }
    }
    const auto v = core->video();
    std::printf("ran %d frames, video %dx%d, audio %d Hz x%d\n", frames, v.width, v.height, core->audio_rate(), core->audio_channels());
    if (!png.empty()) write_png_video(png, v);
    if (!wav.empty()) write_wav_n(wav, audio, core->audio_rate(), core->audio_channels());
    if (!ram.empty()) {
        size_t n = 0;
        const uint8_t* r = core->system_ram(&n);
        if (r) write_all(ram, r, n);
    }
    return 0;
}

// Executed-instruction coverage, per CPU window ($8000/$A000/$C000/$E000) and ROM offset,
// plus a bitmap of CPU addresses for code run from RAM. Read by recomp6502.
struct Coverage {
    smbg::nes::Nes* nes;
    size_t prg_size;
    std::vector<uint8_t> window_bits[4];
    std::vector<uint8_t> ram_bits;
};

void on_exec(void* ctx, uint16_t pc) {
    auto* c = static_cast<Coverage*>(ctx);
    const int32_t off = c->nes->mapper()->prg_offset(pc);
    if (off >= 0 && pc >= 0x8000) {
        auto& bits = c->window_bits[(pc - 0x8000) >> 13];
        if (size_t(off / 8) < bits.size()) bits[size_t(off / 8)] |= uint8_t(1 << (off & 7));
    } else {
        c->ram_bits[pc / 8] |= uint8_t(1 << (pc & 7));
    }
}

int cmd_run(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string game = argv[2];
    int frames = 600, png_every = 0;
    std::string press_spec, png, png_prefix, wav, ram, coverage, movie_path;
    std::vector<fs::path> dirs;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--png" && next) png = argv[++i];
        else if (a == "--png-every" && i + 2 < argc) { png_every = std::atoi(argv[++i]); png_prefix = argv[++i]; }
        else if (a == "--wav" && next) wav = argv[++i];
        else if (a == "--ram" && next) ram = argv[++i];
        else if (a == "--coverage" && next) coverage = argv[++i];
        else if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
        else return usage();
    }

    smbg::GameId id;
    if (game == "smb1") id = smbg::GameId::SMB1;
    else if (game == "smb2j") id = smbg::GameId::LostLevels;
    else if (game == "smb2u") id = smbg::GameId::SMB2USA;
    else if (game == "smb3") id = smbg::GameId::SMB3;
    else if (game == "smw") id = smbg::GameId::SMW;
    else return usage();

    std::vector<Press> presses;
    if (!press_spec.empty() && !parse_presses(press_spec, presses, id == smbg::GameId::SMW)) {
        std::printf("bad --press spec\n");
        return 2;
    }

    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path());
    smbg::RomSet roms = smbg::import_roms(dirs);
    if (id == smbg::GameId::SMW) return run_generic(roms, id, frames, presses, png, png_every, png_prefix, wav, ram);
    smbg::Movie run_movie;
    if (!movie_path.empty()) {
        std::string merr;
        if (!run_movie.load(movie_path, &merr)) {
            std::printf("%s\n", merr.c_str());
            return 2;
        }
        frames = int(run_movie.frames.size());
    }
    smbg::nes::CartInfo cart;
    std::string err;
    if (!smbg::make_nes_cart(roms, id, cart, &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    const size_t prg_size = cart.prg.size();

    smbg::nes::Nes nes;
    if (!nes.load(std::move(cart), &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    Coverage cov{&nes, prg_size, {}, std::vector<uint8_t>(0x10000 / 8)};
    for (auto& b : cov.window_bits) b.assign((prg_size + 7) / 8, 0);
    if (!coverage.empty()) {
        nes.cpu().on_exec = on_exec;
        nes.cpu().on_exec_ctx = &cov;
    }
    nes.apu().set_output_rate(48000);
    nes.power();

    std::vector<float> audio;
    for (int f = 0; f < frames; ++f) {
        uint8_t b = 0;
        if (!run_movie.frames.empty()) {
            if (size_t(f) >= run_movie.frames.size()) break;
            b = uint8_t(run_movie.frames[size_t(f)].buttons);
            if (run_movie.frames[size_t(f)].flags & smbg::MovieFrame::kReset) nes.reset();
        }
        for (const auto& p : presses)
            if (f >= p.start && f < p.start + p.length) b |= p.button;
        nes.set_buttons(0, b);
        nes.run_frame();
        auto& s = nes.apu().samples();
        if (!wav.empty()) audio.insert(audio.end(), s.begin(), s.end());
        s.clear();
        if (png_every > 0 && (f + 1) % png_every == 0) {
            char name[64];
            std::snprintf(name, sizeof(name), "_%05d.png", f + 1);
            write_png(png_prefix + name, nes);
        }
    }

    std::printf("ran %d frames (%llu CPU cycles)%s\n", frames, (unsigned long long)nes.cycles(),
                nes.cpu().jammed() ? "  [CPU JAMMED]" : "");
    if (!png.empty() && !write_png(png, nes)) std::printf("could not write %s\n", png.c_str());
    if (!wav.empty() && !write_wav(wav, audio, 48000)) std::printf("could not write %s\n", wav.c_str());
    if (!ram.empty()) write_all(ram, nes.ram(), 0x800);
    if (!coverage.empty()) {
        // "SMBGCOV2", u32 prg size, 4 window bitmaps, RAM bitmap
        std::vector<uint8_t> out = {'S', 'M', 'B', 'G', 'C', 'O', 'V', '2'};
        const uint32_t sz = uint32_t(prg_size);
        out.insert(out.end(), reinterpret_cast<const uint8_t*>(&sz), reinterpret_cast<const uint8_t*>(&sz) + 4);
        size_t prg_hit = 0;
        for (const auto& b : cov.window_bits) {
            out.insert(out.end(), b.begin(), b.end());
            for (uint8_t v : b) prg_hit += size_t(__builtin_popcount(v));
        }
        out.insert(out.end(), cov.ram_bits.begin(), cov.ram_bits.end());
        write_all(coverage, out.data(), out.size());
        size_t ram_hit = 0;
        for (uint8_t v : cov.ram_bits) ram_hit += size_t(__builtin_popcount(v));
        std::printf("coverage: %zu instruction starts in program ROM, %zu in RAM\n", prg_hit, ram_hit);
    }
    return nes.cpu().jammed() ? 1 : 0;
}

}  // namespace

// --------------------------------------------------------------------------
// verify: run the recompiled game and the interpreter side by side with identical input
// and compare everything after every frame.

int cmd_verify(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string game = argv[2];
    int frames = 3600;
    std::string press_spec, movie_path, add_entries;
    int watch = -1, watch_from = 0;  // --watch <hex addr>: log every write there (debugging)
    std::vector<fs::path> dirs;
    bool quiet = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
        else if (a == "--quiet") quiet = true;
        else if (a == "--add-entries" && next) add_entries = argv[++i];
        else if (a == "--watch" && next) watch = int(std::strtol(argv[++i], nullptr, 16));
        else if (a == "--watch-from" && next) watch_from = std::atoi(argv[++i]);
        else return usage();
    }
    smbg::GameId id;
    if (game == "smb1") id = smbg::GameId::SMB1;
    else if (game == "smb2u") id = smbg::GameId::SMB2USA;
    else if (game == "smb3") id = smbg::GameId::SMB3;
    else if (game == "smb2j") id = smbg::GameId::LostLevels;
    else {
        std::printf("verify: %s isn't recompiled (yet)\n", game.c_str());
        return 2;
    }
    const smbg::rt::Module* module_ptr = smbg::recompiled_module(id);
    if (!module_ptr) {
        std::printf("verify: the %s recompilation is a stub (ROM wasn't found at build time)\n", game.c_str());
        return 77;  // CTest treats this as "skipped"
    }
    const smbg::rt::Module& module = *module_ptr;

    smbg::Movie movie;
    std::vector<Press> presses;
    if (!movie_path.empty()) {
        std::string err;
        if (!movie.load(movie_path, &err)) {
            std::printf("%s\n", err.c_str());
            return 2;
        }
        frames = int(movie.frames.size());
    } else if (!press_spec.empty() && !parse_presses(press_spec, presses)) {
        std::printf("bad --press spec\n");
        return 2;
    }

    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path());
    smbg::RomSet roms = smbg::import_roms(dirs);
    smbg::nes::CartInfo cart;
    std::string err;
    if (!smbg::make_nes_cart(roms, id, cart, &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    smbg::nes::Nes ref, rec;  // reference interpreter, recompiled
    smbg::nes::CartInfo cart2 = cart;
    if (!ref.load(std::move(cart), &err) || !rec.load(std::move(cart2), &err)) {
        std::printf("%s\n", err.c_str());
        return 2;
    }
    ref.power();
    rec.power();
    smbg::rt::Runner runner;
    runner.attach(&rec, module);

    // Instruction traces for diagnosing a mismatch: the interpreter logs each instruction
    // start (with the ROM offset it ran from); the recompiled code logs instruction boundaries.
    struct RefTrace {
        smbg::nes::Nes* nes;
        uint16_t pc[256];
        int32_t off[256];
        uint8_t pos;
    } ref_trace{&ref, {}, {}, 0};
    ref.cpu().on_exec = [](void* ctx, uint16_t pc) {
        auto* t = static_cast<RefTrace*>(ctx);
        t->pc[t->pos] = pc;
        t->off[t->pos] = t->nes->mapper()->prg_offset(pc);
        ++t->pos;
    };
    ref.cpu().on_exec_ctx = &ref_trace;
    runner.state().tracing = true;

    // --watch: print each write to one address, with the code doing it, on both sides.
    struct Watch {
        const char* side;
        int* frame;
        int from;
        const uint16_t* pcs;
        const uint8_t* pos;
        bool interp;
    };
    int cur_frame = 0;
    Watch wref{"interpreter", &cur_frame, watch_from, ref_trace.pc, &ref_trace.pos, true};
    Watch wrec{"recompiled ", &cur_frame, watch_from, runner.state().trace, &runner.state().trace_pos, false};
    auto on_watch = [](void* ctx, uint16_t addr, uint8_t v) {
        auto* w = static_cast<Watch*>(ctx);
        if (*w->frame < w->from) return;
        // interpreter trace = current instruction; recompiled trace = previous boundary = current instruction
        const uint16_t pc = w->pcs[uint8_t(*w->pos - 1)];
        std::printf("  frame %d %s: write $%04X = %02X  (instruction at $%04X)\n", *w->frame, w->side, addr, v, pc);
    };
    if (watch >= 0) {
        ref.watch_addr = rec.watch_addr = watch;
        ref.on_watch = rec.on_watch = on_watch;
        ref.on_watch_ctx = &wref;
        rec.on_watch_ctx = &wrec;
    }

    auto mismatch = [&](int f, const char* what, long detail) {
        std::printf("MISMATCH at frame %d: %s", f, what);
        if (detail >= 0) std::printf(" (at $%04lX)", detail);
        std::printf("\n  interpreter: A=%02X X=%02X Y=%02X S=%02X P=%02X cycles=%llu\n", ref.cpu().a, ref.cpu().x,
                    ref.cpu().y, ref.cpu().s, ref.cpu().p, (unsigned long long)ref.cycles());
        std::printf("  recompiled:  A=%02X X=%02X Y=%02X S=%02X P=%02X cycles=%llu\n", rec.cpu().a, rec.cpu().x,
                    rec.cpu().y, rec.cpu().s, rec.cpu().p, (unsigned long long)rec.cycles());
        const auto& rt = runner.state();
        std::printf("  last instructions (interpreter: address/ROM offset | recompiled: address):\n");
        for (int k = 32; k >= 1; --k) {
            const uint8_t ri = uint8_t(ref_trace.pos - k), ci = uint8_t(rt.trace_pos - k);
            std::printf("    %04X/%05X   |   %04X\n", ref_trace.pc[ri], unsigned(ref_trace.off[ri] < 0 ? 0 : ref_trace.off[ri]), rt.trace[ci]);
        }
        return 1;
    };

    int furthest = 0;
    for (int f = 0; f < frames; ++f) {
        cur_frame = f;
        uint16_t b = 0;
        if (!movie.frames.empty()) {
            const auto& mf = movie.frames[size_t(f)];
            b = mf.buttons;
            if (mf.flags & smbg::MovieFrame::kReset) {
                ref.reset();
                runner.reset();
            }
        } else {
            for (const auto& p : presses)
                if (f >= p.start && f < p.start + p.length) b |= p.button;
        }
        ref.set_buttons(0, uint8_t(b));
        rec.set_buttons(0, uint8_t(b));
        ref.run_frame();
        runner.run_frame();
        ref.apu().samples().clear();
        rec.apu().samples().clear();

        if (ref.cycles() != rec.cycles()) return mismatch(f, "CPU cycle count", -1);
        const auto& c1 = ref.cpu();
        const auto& c2 = rec.cpu();
        if (c1.a != c2.a || c1.x != c2.x || c1.y != c2.y || c1.s != c2.s || c1.p != c2.p)
            return mismatch(f, "CPU registers", -1);
        for (int a = 0; a < 0x800; ++a)
            if (ref.ram()[a] != rec.ram()[a]) return mismatch(f, "RAM", a);
        if (std::memcmp(ref.frame_indices(), rec.frame_indices(), 256 * 240 * sizeof(uint16_t)) != 0)
            return mismatch(f, "picture", -1);
        if (!quiet && (f + 1) % 600 == 0) std::printf("  frame %d ok\n", f + 1);
        // SMB1 keeps the current world / level (0-based) at $075F / $075C.
        // (Before the game initializes them they hold power-on garbage: ignore that.)
        const uint8_t w = ref.ram()[0x75F], l = ref.ram()[0x75C];
        if (id == smbg::GameId::SMB1 && w < 8 && l < 4) furthest = std::max(furthest, w * 4 + l);
    }
    if (id == smbg::GameId::SMB1) std::printf("furthest level reached: %d-%d\n", furthest / 4 + 1, furthest % 4 + 1);
    std::printf("verify %s: %d frames identical (cycles, registers, RAM, picture). "
                "%llu interpreter fallbacks",
                game.c_str(), frames, (unsigned long long)runner.fallbacks());
    if (runner.fallbacks() && !runner.fallback_addresses().empty()) {
        std::printf(" at:");
        for (uint16_t a : runner.fallback_addresses()) std::printf(" $%04X", a);
    }
    if (runner.patched_runs())
        std::printf(" (+%llu runs of code the game patched in RAM, interpreted by design)",
                    (unsigned long long)runner.patched_runs());
    std::printf("\n");
    // --add-entries: append the fallback sites to the game's entry list (recomp6502 config),
    // so the next build compiles them.
    if (!add_entries.empty() && !runner.fallback_sites().empty()) {
        std::set<std::string> lines;
        {
            std::ifstream in(add_entries);
            std::string line;
            while (std::getline(in, line))
                if (line.rfind("entry ", 0) == 0) lines.insert(line);
        }
        size_t added = 0;
        for (const auto& s : runner.fallback_sites()) {
            char buf[64];
            if (id == smbg::GameId::LostLevels) {
                // FDS: BIOS by address; disk code in RAM by address + its bytes (which file).
                if (s.addr >= 0xE000) {
                    std::snprintf(buf, sizeof(buf), "entry %04X", s.addr);
                } else if (s.addr >= 0x6000) {
                    std::snprintf(buf, sizeof(buf), "entry %04X @%02X%02X%02X%02X%02X%02X%02X%02X", s.addr, s.sig[0],
                                  s.sig[1], s.sig[2], s.sig[3], s.sig[4], s.sig[5], s.sig[6], s.sig[7]);
                } else {
                    continue;  // code in the console's own 2 KB RAM: stays interpreted
                }
            } else {
                if (s.rom_offset < 0 || s.addr < 0x8000) continue;  // code in RAM: not a ROM entry
                std::snprintf(buf, sizeof(buf), "entry %04X $%05X", s.addr, unsigned(s.rom_offset));
            }
            if (lines.insert(buf).second) ++added;
        }
        std::ofstream out(add_entries, std::ios::trunc);
        out << "# Entry points found from emulator coverage and verifier fallbacks\n"
               "# (code only indirect jumps or bank switches reach). Addresses and ROM offsets only.\n";
        for (const auto& l : lines) out << l << "\n";
        std::printf("added %zu entry points to %s\n", added, add_entries.c_str());
    }
    return runner.fallbacks() ? 3 : 0;
}

// --------------------------------------------------------------------------
// state-test: save state -> play -> load -> replay the same input must reproduce the
// same pictures. With --movie-out, also writes the input "as recorded" by Classic Mode
// (rewound on load), which must be a valid continuous movie from power-on.

uint64_t hash_video(const smbg::ClassicCore::Video& v) {
    uint64_t h = 1469598103934665603ull;
    for (int y = 0; y < v.height; ++y)
        for (int x = 0; x < v.width; ++x) {
            h ^= v.pixels[size_t(y) * v.pitch + x];
            h *= 1099511628211ull;
        }
    return h;
}

int cmd_state_test(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string game = argv[2];
    std::string movie_out;
    bool recompiled = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie-out" && i + 1 < argc) movie_out = argv[++i];
        else if (a == "--recompiled") recompiled = true;
        else return usage();
    }
    smbg::GameId id;
    if (game == "smb1") id = smbg::GameId::SMB1;
    else if (game == "smb2j") id = smbg::GameId::LostLevels;
    else if (game == "smb2u") id = smbg::GameId::SMB2USA;
    else if (game == "smb3") id = smbg::GameId::SMB3;
    else if (game == "smw") id = smbg::GameId::SMW;
    else return usage();

    const smbg::RomSet roms =
        smbg::import_roms(smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path()));
    std::string err;
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / ("tool-saves-" + std::to_string(_getpid()));
    const TempDir temp_dir_cleanup{save_dir};  // removed when the command finishes
    auto core = smbg::make_classic_core(roms, id, save_dir, recompiled, &err);
    if (!core) {
        std::printf("%s\n", err.c_str());
        return recompiled ? 77 : 2;
    }
    if (recompiled) std::printf("state-test %s: recompiled\n", game.c_str());
    core->power();

    // Bot input: press Start a few times, then run right and jump rhythmically.
    auto input = [&](int f) -> uint16_t {
        const bool snes = id == smbg::GameId::SMW;
        const uint16_t start = snes ? (1 << 3) : 0x08, right = snes ? (1 << 7) : 0x80;
        const uint16_t run = snes ? (1 << 1) : 0x02, jump = snes ? (1 << 0) : 0x01;
        uint16_t b = 0;
        if (f % 120 < 4 && f < 1500) b |= start;
        if (f > 300) b |= right | run;
        if (f > 300 && f % 45 < 12) b |= jump;
        return b;
    };

    smbg::Movie movie;
    movie.game_key = game;
    int f = 0;
    auto step = [&]() {
        const uint16_t b = input(f);
        core->set_buttons(b);
        core->run_frame();
        core->audio().clear();
        movie.frames.push_back(smbg::MovieFrame{b, 0});
        ++f;
    };

    while (f < 900) step();
    if (!core->save_state()) {
        std::printf("state-test %s: save_state failed\n", game.c_str());
        return 1;
    }
    const int saved_frame = f;
    const size_t saved_movie = movie.frames.size();

    // Play on, remembering the pictures, then load and replay the same frames.
    std::vector<uint64_t> first;
    for (int k = 0; k < 300; ++k) {
        step();
        first.push_back(hash_video(core->video()));
    }
    if (!core->load_state()) {
        std::printf("state-test %s: load_state failed\n", game.c_str());
        return 1;
    }
    f = saved_frame;
    movie.frames.resize(saved_movie);  // what Classic Mode's recording does on load
    for (int k = 0; k < 300; ++k) {
        step();
        if (hash_video(core->video()) != first[size_t(k)]) {
            std::printf("state-test %s: MISMATCH %d frames after loading\n", game.c_str(), k + 1);
            return 1;
        }
    }
    while (f < 1800) step();
    std::printf("state-test %s: save -> load -> replay reproduced 300 frames exactly\n", game.c_str());
    if (!movie_out.empty() && movie.save(movie_out)) std::printf("  wrote %zu-frame movie to %s\n", movie.frames.size(), movie_out.c_str());
    return 0;
}

// ---- verify-smw: the recompiled Super Mario World against bsnes -----------------------
namespace smw_verify {

// SMW's LoROM layout (for reading opcodes while collecting entry points).
int32_t lorom_offset(uint32_t pc, size_t size) {
    const uint32_t bank = (pc >> 16) & 0xFF, a = pc & 0xFFFF;
    if (a < 0x8000 || (bank & 0x7F) >= 0x7E) return -1;
    const uint32_t off = ((bank & 0x7F) << 15) | (a & 0x7FFF);
    return off < size ? int32_t(off) : -1;
}

// Collects, from bsnes's own instruction stream, every place that compiled code can only
// reach through a runtime lookup: targets of indirect jumps/calls, code after PLP/XCE
// (flags known only at run time), and NMI/IRQ handler entries in each M/X state.
struct Collector {
    const std::vector<uint8_t>* rom = nullptr;
    uint32_t nmi = 0, irq = 0;
    uint8_t prev_op = 0xEA;
    std::set<uint32_t> entries;
    uint64_t instructions = 0;
    std::vector<uint32_t>* stream = nullptr;
    uint32_t prev_flags = 0;
    std::vector<uint32_t> calls;  // shadow stack: flags at each JSR/JSL
    static void cb(uint32_t key, void* ctx) {
        auto* s = static_cast<Collector*>(ctx);
        ++s->instructions;
        const uint32_t pc = key & 0xFFFFFF;
        if (s->stream) {
            s->stream->push_back(pc);
            s->stream->push_back(smbg::rt816::beam_position());
        }
        const int32_t off = lorom_offset(pc, s->rom->size());
        const bool dyn = s->prev_op == 0x6C || s->prev_op == 0x7C || s->prev_op == 0xDC || s->prev_op == 0xFC ||
                         s->prev_op == 0x28 || s->prev_op == 0xFB || s->prev_op == 0x00 || s->prev_op == 0x02;
        bool ret_changed = false;
        if (s->prev_op == 0x20 || s->prev_op == 0x22 || s->prev_op == 0xFC) {
            if (s->calls.size() < 4096) s->calls.push_back(s->prev_flags);
        } else if ((s->prev_op == 0x60 || s->prev_op == 0x6B) && !s->calls.empty()) {
            ret_changed = (key & 0x7000000u) != s->calls.back();
            s->calls.pop_back();
        }
        if (off >= 0 && (dyn || ret_changed || pc == s->nmi || pc == s->irq)) s->entries.insert(key);
        s->prev_flags = key & 0x7000000u;
        s->prev_op = off >= 0 ? (*s->rom)[size_t(off)] : 0xEA;
    }
};

struct FrameHash {
    uint64_t video = 0, audio = 0, wram = 0, vram = 0;
    bool operator==(const FrameHash& o) const {
        return video == o.video && audio == o.audio && wram == o.wram && vram == o.vram;
    }
};

uint64_t fnv(const void* p, size_t n, uint64_t h = 1469598103934665603ull) {
    const auto* b = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

FrameHash hash_frame(smbg::ClassicCore& core) {
    FrameHash f;
    f.video = hash_video(core.video());
    f.audio = fnv(core.audio().data(), core.audio().size() * sizeof(float));
    size_t n = 0;
    const uint8_t* w = core.system_ram(&n);
    f.wram = fnv(w, n);
    if (void* v = retro_get_memory_data(RETRO_MEMORY_VIDEO_RAM)) f.vram = fnv(v, retro_get_memory_size(RETRO_MEMORY_VIDEO_RAM));
    return f;
}

std::string flags_name(uint32_t key) {
    if (key >> 26 & 1) return "e";
    return std::string("m") + ((key >> 25 & 1) ? "8" : "16") + "x" + ((key >> 24 & 1) ? "8" : "16");
}

}  // namespace smw_verify

int cmd_verify_smw(int argc, char** argv) {
    using namespace smw_verify;
    int frames = 3600;
    std::string press_spec, movie_path, add_entries;
    std::vector<fs::path> dirs;
    bool reference_only = false, self_check = false, diff = false, strict = false;
    std::string save_movie;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--add-entries" && next) add_entries = argv[++i];
        else if (a == "--reference-only") reference_only = true;
        else if (a == "--self-check") self_check = true;  // compare bsnes against itself
        else if (a == "--diff") diff = true;  // find the first instruction where the runs part ways
        else if (a == "--strict") strict = true;  // also fail on any interpreter fallback
        else if (a == "--save-movie" && next) save_movie = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
        else {
            std::fprintf(stderr, "verify-smw: unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet roms = smbg::import_roms(dirs);
    const smbg::LoadedRom* rom = roms.get(smbg::GameId::SMW);
    if (!rom) {
        std::fprintf(stderr, "verify-smw: Super Mario World ROM not found (skipped)\n");
        return 77;
    }

    // Input: a movie (Classic Mode recordings) or a press spec.
    std::vector<smbg::MovieFrame> input;
    if (!movie_path.empty()) {
        smbg::Movie mv;
        std::string err;
        if (!mv.load(movie_path, &err)) {
            std::fprintf(stderr, "verify-smw: %s\n", err.c_str());
            return 2;
        }
        input = mv.frames;
        if (frames <= 0 || size_t(frames) > input.size()) frames = int(input.size());
    } else {
        std::vector<Press> presses;
        if (!press_spec.empty() && !parse_presses(press_spec, presses, true)) {
            std::fprintf(stderr, "verify-smw: bad --press spec\n");
            return 2;
        }
        input.resize(size_t(frames));
        for (int f = 0; f < frames; ++f)
            for (const auto& p : presses)
                if (f >= p.start && f < p.start + p.length) input[size_t(f)].buttons |= p.button;
    }
    input.resize(size_t(frames));
    if (!save_movie.empty()) {
        smbg::Movie mv;
        mv.game_key = "smw";
        mv.frames = input;
        if (mv.save(save_movie)) std::printf("verify-smw: wrote %zu-frame movie to %s\n", input.size(), save_movie.c_str());
    }
    const fs::path save_dir = fs::temp_directory_path() / ("smbg-verify-saves-" + std::to_string(_getpid()));
    const TempDir temp_dir_cleanup{save_dir};  // removed when the command finishes
    std::error_code ec;
    fs::remove_all(save_dir, ec);  // both runs start without a battery save

    auto run = [&](bool recompiled, std::vector<FrameHash>* out, const std::vector<FrameHash>* expect,
                   int* mismatch_frame) -> bool {
        fs::remove_all(save_dir, ec);
        std::string err;
        auto core = smbg::make_classic_core(roms, smbg::GameId::SMW, save_dir, recompiled, &err);
        if (!core) {
            std::fprintf(stderr, "verify-smw: %s\n", err.c_str());
            return false;
        }
        core->power();
        for (int f = 0; f < frames; ++f) {
            if (input[size_t(f)].flags & smbg::MovieFrame::kReset) core->reset();
            core->set_buttons(input[size_t(f)].buttons);
            core->run_frame();
            const FrameHash h = hash_frame(*core);
            core->audio().clear();
            if (out) out->push_back(h);
            if (expect && !(h == (*expect)[size_t(f)])) {
                const FrameHash& e = (*expect)[size_t(f)];
                std::printf("verify-smw: MISMATCH at frame %d:%s%s%s%s\n", f, h.video != e.video ? " picture" : "",
                            h.audio != e.audio ? " audio" : "", h.wram != e.wram ? " work-RAM" : "",
                            h.vram != e.vram ? " video-RAM" : "");
                *mismatch_frame = f;
                return true;
            }
        }
        return true;
    };

    // Pass 1: bsnes's own CPU, collecting dynamic entry points along the way.
    Collector col;
    col.rom = &rom->data;
    std::vector<uint32_t> ref_stream, rc_stream;
    if (diff) col.stream = &ref_stream;
    auto rd16 = [&](uint32_t a) { return uint32_t(rom->data[a & 0x7FFF] | rom->data[(a + 1) & 0x7FFF] << 8); };
    col.nmi = rd16(0xFFEA);
    col.irq = rd16(0xFFEE);
    smbg::rt816::set_reference_tracer(&Collector::cb, &col);
    std::vector<FrameHash> ref;
    const bool ok_ref = run(false, &ref, nullptr, nullptr);
    smbg::rt816::set_reference_tracer(nullptr, nullptr);
    if (!ok_ref) return 2;
    std::printf("verify-smw: reference: %d frames, %llu instructions, %zu dynamic entry points\n", frames,
                (unsigned long long)col.instructions, col.entries.size());

    std::set<uint32_t> found = col.entries;
    int mismatch = -1;
    bool compared = false;
    if (!reference_only && (self_check || smbg::has_recompilation(smbg::GameId::SMW))) {
        smbg::rt816::clear_stats();
        smbg::rt816::set_tracing(true, diff ? &rc_stream : nullptr);
        if (!run(!self_check, nullptr, &ref, &mismatch)) return 2;
        smbg::rt816::set_tracing(false);
        if (diff) {
            size_t i = 0;
            const size_t n = std::min(ref_stream.size(), rc_stream.size());
            while (i < n && ref_stream[i] == rc_stream[i]) ++i;
            std::printf("verify-smw: instruction streams: %zu reference, %zu recompiled; first difference at #%zu\n",
                        ref_stream.size(), rc_stream.size(), i);
            // Pairs: address, beam position (scanline:dot) when the instruction started.
            i &= ~size_t(1);
            const size_t lo = i > 24 ? i - 24 : 0;
            for (const auto* sv : {&ref_stream, &rc_stream}) {
                std::printf(sv == &ref_stream ? "  reference :" : "  recompiled:");
                for (size_t j = lo; j + 1 < std::min(i + 8, sv->size()); j += 2)
                    std::printf(j == i ? " [%06X@%u:%u]" : " %06X@%u:%u", (*sv)[j], (*sv)[j + 1] >> 16, (*sv)[j + 1] & 0xFFFF);
                std::printf("\n");
            }
        }
        compared = true;
        const auto& miss = smbg::rt816::missing_entries();
        std::printf("verify-smw: recompiled: %s; %llu fallbacks to the interpreter, %llu runs of code in RAM "
                    "(interpreted on purpose), %zu distinct entry points missing\n",
                    mismatch < 0 ? "IDENTICAL every frame (picture, audio, work RAM, video RAM)" : "differs",
                    (unsigned long long)smbg::rt816::fallbacks(), (unsigned long long)smbg::rt816::ram_runs(),
                    miss.size());
        for (size_t i = 0; i < miss.size() && i < 12; ++i)
            std::printf("  missing: %06X %s%s\n", miss[i] & 0xFFFFFF, flags_name(miss[i]).c_str(),
                        lorom_offset(miss[i] & 0xFFFFFF, rom->data.size()) < 0 ? " (not in ROM: code in RAM)" : "");
        for (uint32_t k : miss)
            if (lorom_offset(k & 0xFFFFFF, rom->data.size()) >= 0) found.insert(k);
        if (mismatch >= 0) {
            std::printf("  last recompiled instructions before the end of that frame:\n   ");
            const auto t = smbg::rt816::last_trace();
            for (size_t i = t.size() - 24; i < t.size(); ++i) std::printf(" %06X", t[i] & 0xFFFFFF);
            std::printf("\n");
        }
    } else if (!reference_only) {
        std::printf("verify-smw: no recompilation built yet (only collecting entry points)\n");
    }

    if (!add_entries.empty()) {
        // Merge with what's already there (keep the file sorted and free of duplicates).
        std::set<std::string> lines;
        {
            std::ifstream in(add_entries);
            std::string l;
            while (std::getline(in, l))
                if (l.rfind("entry ", 0) == 0) lines.insert(l);
        }
        const size_t before = lines.size();
        for (uint32_t k : found) {
            char b[64];
            std::snprintf(b, sizeof b, "entry %06X %s", k & 0xFFFFFF, flags_name(k).c_str());
            lines.insert(b);
        }
        std::ofstream o(add_entries, std::ios::trunc);
        o << "# Entry points found by running the game (smbg-tool verify-smw --add-entries).\n"
             "# One per line: entry <addr> <flags>\n";
        for (const auto& l : lines) o << l << "\n";
        std::printf("verify-smw: %s: %zu entry points (%zu new)\n", add_entries.c_str(), lines.size(),
                    lines.size() - before);
    }
    if (!compared) return (reference_only || !add_entries.empty()) ? 0 : 77;
    if (mismatch >= 0) return 1;
    if (strict && smbg::rt816::fallbacks() > 0) {
        std::printf("verify-smw: FAIL (--strict): code ran on the interpreter\n");
        return 1;
    }
    return 0;
}

// ---- jukebox: play a game's songs through its own sound code (headless) -------------
int cmd_jukebox(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string key = argv[2];
    int only = -1;
    bool analyze = false, check = false;
    std::string wav_dir, dump_aram;
    std::vector<fs::path> dirs;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--track" && next) only = std::atoi(argv[++i]);
        else if (a == "--analyze") analyze = true;  // measure loop points for tracks.cfg
        else if (a == "--check") check = true;      // test: the first 10 s of each track must play
        else if (a == "--dump-aram" && next) dump_aram = argv[++i];  // SNES: APU RAM $00-$FF per frame
        else if (a == "--wav" && next) wav_dir = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
    }
    const smbg::jukebox::Catalog* cat = smbg::jukebox::catalog_for(key);
    if (!cat) {
        std::fprintf(stderr, "jukebox: no track list for '%s'\n", key.c_str());
        return 2;
    }
    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet roms = smbg::import_roms(dirs);
    std::string err;
    auto player = smbg::jukebox::make_player(*cat, roms, &err);
    if (!player) {
        std::fprintf(stderr, "jukebox: %s: %s\n", cat->title.c_str(), err.c_str());
        return 77;
    }
    std::printf("%s: %zu tracks\n", cat->title.c_str(), cat->tracks.size());
    if (analyze) {
        // 8 minutes ahead per song: long enough for every loop in these games.
        for (const auto& t : cat->tracks) {
            if (t.jingle || t.once || (only >= 0 && t.index != only)) continue;
            int intro = 0, loop = 0;
            if (smbg::jukebox::find_loop(*player, t, 8 * 3600, &intro, &loop))
                std::printf("loop %d %d %d   # %s: intro %.1f s, loop %.1f s\n", t.index, intro, loop, t.name.c_str(),
                            intro / player->frame_hz(), loop / player->frame_hz());
            else
                std::printf("# %s: no loop found in 8 minutes\n", t.name.c_str());
        }
        return 0;
    }
    int failures = 0;
    for (const auto& t : cat->tracks) {
        if (only >= 0 && t.index != only) continue;
        if (!player->start(t, &err)) {
            std::printf("  %2d %-24s FAILED: %s\n", t.index, t.name.c_str(), err.c_str());
            ++failures;
            continue;
        }
        smbg::jukebox::Playback pb;
        pb.start(player.get(), t, false);
        std::vector<float> all;
        double sq = 0, peak = 0;
        int loud_frames = 0;
        std::ofstream aram_out;
        if (!dump_aram.empty()) aram_out.open(dump_aram, std::ios::binary | std::ios::trunc);
        while (pb.run_frame() && !(check && pb.frames() >= 600)) {
            if (aram_out)
                if (const void* ar = retro_get_memory_data(0x100)) aram_out.write(static_cast<const char*>(ar), 256);
            double fsq = 0;
            for (float v : pb.audio()) {
                sq += double(v) * v;
                fsq += double(v) * v;
                peak = std::max(peak, double(std::fabs(v)));
            }
            if (!pb.audio().empty() && fsq / pb.audio().size() > 1e-6) ++loud_frames;
            if (!wav_dir.empty()) all.insert(all.end(), pb.audio().begin(), pb.audio().end());
            pb.audio().clear();
        }
        const double secs = pb.frames() / player->frame_hz();
        std::printf("  %2d %-24s %-7s %6.1f s  loops %d  sound in %5.1f%% of frames  peak %.2f  rms %.3f\n", t.index,
                    t.name.c_str(), t.jingle ? "jingle" : "song", secs, pb.loops(),
                    100.0 * loud_frames / std::max(1, pb.frames()), peak,
                    std::sqrt(sq / std::max<size_t>(1, size_t(pb.frames()) * 800)));
        if (check && loud_frames < 30) {
            std::printf("     ^ FAILED: almost no sound\n");
            ++failures;
        }
        if (!wav_dir.empty()) {
            fs::create_directories(wav_dir);
            char name[64];
            std::snprintf(name, sizeof name, "%s_%02d.wav", cat->key.c_str(), t.index);
            write_wav_n(fs::path(wav_dir) / name, all, player->audio_rate(), player->audio_channels());
        }
    }
    return failures ? 1 : 0;
}

// ---- jukebox-scan: replay recordings and report every song the probes see ------------
int cmd_jukebox_scan(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string key = argv[2];
    std::vector<std::string> movies;
    std::string png_dir;
    std::vector<fs::path> dirs;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--png-dir" && next) png_dir = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
        else movies.push_back(a);
    }
    const smbg::jukebox::Catalog* cat = smbg::jukebox::catalog_for(key);
    if (!cat) {
        std::fprintf(stderr, "jukebox-scan: no track list for '%s'\n", key.c_str());
        return 2;
    }
    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet roms = smbg::import_roms(dirs);
    smbg::GameId id{};
    bool found = false;
    for (const auto& k : smbg::known_roms())
        if (key == k.key) id = k.id, found = true;
    if (!found) return 2;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // Every (probe, value) seen, with the first recording and frame it appeared at.
    std::map<std::pair<std::string, uint32_t>, std::string> seen;
    std::set<int> heard;
    for (const auto& mpath : movies) {
        smbg::Movie mv;
        std::string err;
        if (!mv.load(mpath, &err)) {
            std::printf("%s: %s\n", mpath.c_str(), err.c_str());
            continue;
        }
        const TempDir td{fs::temp_directory_path() / ("smbg-scan-" + std::to_string(_getpid()))};
        auto core = smbg::make_classic_core(roms, id, td.path, false, &err);
        if (!core) {
            std::printf("%s\n", err.c_str());
            return 1;
        }
        core->power();
        smbg::jukebox::Listener ls;
        ls.attach(cat);
        for (size_t f = 0; f < mv.frames.size(); ++f) {
            if (mv.frames[f].flags & smbg::MovieFrame::kReset) core->reset();
            core->set_buttons(mv.frames[f].buttons);
            core->run_frame();
            core->audio().clear();
            size_t n = 0;
            const uint8_t* ram = core->system_ram(&n);
            for (const auto& p : cat->probes) {
                if (p.addr >= n) continue;
                const uint32_t v = ram[p.addr];
                auto k = std::make_pair(p.group, v);
                if (v == 0 || seen.count(k)) continue;
                const smbg::jukebox::Track* t = cat->find(p.group, v);
                char where[256];
                std::snprintf(where, sizeof where, "%s frame %zu", fs::path(mpath).filename().string().c_str(), f);
                seen[k] = where;
                std::printf("  %-6s %02X  %-24s first at %s\n", p.group.c_str(), v, t ? t->name.c_str() : "(not in the list)",
                            where);
                if (!png_dir.empty()) {
                    fs::create_directories(png_dir);
                    char name[64];
                    std::snprintf(name, sizeof name, "%s_%s_%02X.png", key.c_str(), p.group.c_str(), v);
                    write_png_video(fs::path(png_dir) / name, core->video());
                }
            }
            const int h = ls.frame(ram, n);
            if (h >= 0) {
                if (heard.insert(h).second)
                    std::printf("  heard %-24s at %s frame %zu\n", ls.target()->tracks[size_t(h)].name.c_str(),
                                fs::path(mpath).filename().string().c_str(), f);
                if (!png_dir.empty()) {
                    char name[64];
                    std::snprintf(name, sizeof name, "%s_heard_%02d.png", key.c_str(), h);
                    write_png_video(fs::path(png_dir) / name, core->video());
                }
            }
        }
    }
    std::printf("heard (1 s or more): %zu of %zu tracks:", heard.size(), cat->tracks.size());
    for (int h : heard) std::printf(" %d", h);
    std::printf("\n");
    return 0;
}

// ---- ram-watch: print every change of some RAM bytes over a run (any Classic game) ----
int cmd_ram_watch(int argc, char** argv) {
    if (argc < 4) return usage();
    const std::string key = argv[2];
    std::vector<uint32_t> addrs;
    {
        std::stringstream ss(argv[3]);
        std::string part;
        while (std::getline(ss, part, ',')) addrs.push_back(uint32_t(std::strtoul(part.c_str(), nullptr, 16)));
    }
    int frames = 3600;
    std::string press_spec, movie_path, png_dir;
    std::vector<fs::path> dirs;
    for (int i = 4; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--png-dir" && next) png_dir = argv[++i];
        else if (a == "--roms" && next) dirs.emplace_back(argv[++i]);
    }
    if (dirs.empty()) dirs = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet roms = smbg::import_roms(dirs);
    smbg::GameId id{};
    bool found = false;
    for (const auto& k : smbg::known_roms())
        if (key == k.key) id = k.id, found = true;
    if (!found) return 2;
    std::vector<smbg::MovieFrame> input;
    if (!movie_path.empty()) {
        smbg::Movie mv;
        std::string err;
        if (!mv.load(movie_path, &err)) return 2;
        input = mv.frames;
        frames = int(input.size());
    } else {
        std::vector<Press> presses;
        if (!press_spec.empty() && !parse_presses(press_spec, presses, id == smbg::GameId::SMW)) return 2;
        input.resize(size_t(frames));
        for (int f = 0; f < frames; ++f)
            for (const auto& p : presses)
                if (f >= p.start && f < p.start + p.length) input[size_t(f)].buttons |= p.button;
    }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    const TempDir td{fs::temp_directory_path() / ("smbg-ramwatch-" + std::to_string(_getpid()))};
    std::string err;
    auto core = smbg::make_classic_core(roms, id, td.path, false, &err);
    if (!core) {
        std::fprintf(stderr, "%s\n", err.c_str());
        return 1;
    }
    core->power();
    std::vector<int> last(addrs.size(), -1);
    for (int f = 0; f < frames; ++f) {
        if (input[size_t(f)].flags & smbg::MovieFrame::kReset) core->reset();
        core->set_buttons(input[size_t(f)].buttons);
        core->run_frame();
        core->audio().clear();
        size_t n = 0;
        const uint8_t* ram = core->system_ram(&n);
        for (size_t i = 0; i < addrs.size(); ++i) {
            if (addrs[i] >= n || ram[addrs[i]] == last[i]) continue;
            last[i] = ram[addrs[i]];
            std::printf("frame %6d  $%04X = %02X\n", f, addrs[i], last[i]);
            if (!png_dir.empty()) {
                fs::create_directories(png_dir);
                char name[64];
                std::snprintf(name, sizeof name, "%s_%04X_%02X_f%d.png", key.c_str(), addrs[i], last[i], f);
                write_png_video(fs::path(png_dir) / name, core->video());
            }
        }
    }
    return 0;
}

// ---- compose-test: the enhanced renderer's reference against the PPU ------------------
int cmd_compose_test(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string key = argv[2];
    int frames = 3600, dump_frame = -1, log_frame = -1;
    bool sprite_dips = false, pair_check = false;
    smbg::nes::FrameCapture prev_cap;
    int torn_old = 0, torn_new = 0, torn_worse = 0;  // worse: the new pairing swaps where the old did not
    std::vector<int> vis_count;
    std::string press_spec, movie_path, png_prefix;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--movie" && next) movie_path = argv[++i];
        else if (a == "--png" && next) png_prefix = argv[++i];  // first mismatch: <prefix>_ppu.png / _composed.png
        else if (a == "--dump" && next) dump_frame = std::atoi(argv[++i]);
        else if (a == "--sprite-dips") sprite_dips = true;
        else if (a == "--pair-check") pair_check = true;  // sprites of one object swapped by the pairing (old vs new)  // frames where visible sprites drop for one frame
        else if (a == "--log-writes" && next) log_frame = std::atoi(argv[++i]);  // PPU/mapper writes in that frame  // print that frame's first capture lines
    }
    smbg::GameId id{};
    bool found = false;
    for (const auto& k : smbg::known_roms())
        if (key == k.key && smbg::is_nes_game(k.id)) id = k.id, found = true;
    if (!found) {
        std::fprintf(stderr, "compose-test: not an NES game: %s\n", key.c_str());
        return 2;
    }
    const smbg::RomSet roms = smbg::import_roms(smbg::default_search_dirs(fs::current_path(), fs::current_path()));
    smbg::nes::CartInfo cart;
    std::string err;
    if (!smbg::make_nes_cart(roms, id, cart, &err)) {
        std::fprintf(stderr, "compose-test: %s\n", err.c_str());
        return 77;
    }
    std::vector<smbg::MovieFrame> input;
    if (!movie_path.empty()) {
        smbg::Movie mv;
        if (!mv.load(movie_path, &err)) {
            std::fprintf(stderr, "compose-test: %s\n", err.c_str());
            return 2;
        }
        input = mv.frames;
        frames = int(input.size());
    } else {
        std::vector<Press> presses;
        if (!press_spec.empty() && !parse_presses(press_spec, presses)) return 2;
        input.resize(size_t(frames));
        for (int f = 0; f < frames; ++f)
            for (const auto& p : presses)
                if (f >= p.start && f < p.start + p.length) input[size_t(f)].buttons |= p.button;
    }
    smbg::nes::Nes nes;
    if (!nes.load(std::move(cart), &err)) return 2;
    smbg::nes::FrameCapture cap;
    nes.ppu().capture = &cap;
    nes.power();
    std::vector<uint16_t> composed(256 * 240);
    std::vector<int> raw_hist(240);
    int same = 0, first_bad = -1, worst = 0, bad_frames = 0;
    for (int f = 0; f < frames; ++f) {
        if (input[size_t(f)].flags & smbg::MovieFrame::kReset) nes.reset();
        nes.set_buttons(0, uint8_t(input[size_t(f)].buttons));
        if (f == log_frame) {
            nes.watch_addr = 0x2000;
            nes.watch_end = 0xFFFF;
            nes.on_watch_ctx = &nes;
            nes.on_watch = [](void* ctx, uint16_t a, uint8_t v) {
                auto* n = static_cast<smbg::nes::Nes*>(ctx);
                if ((a >= 0x2000 && a < 0x4000) || a >= 0x8000)
                    std::printf("    write $%04X = %02X at line %d dot %d\n", a, v, n->ppu().scanline(), n->ppu().dot());
            };
        }
        nes.run_frame();
        nes.on_watch = nullptr;
        if (f == dump_frame) {
            for (int y = 0; y < 4; ++y) {
                const auto& L = cap.lines[size_t(y)];
                std::printf("  line %d: v=%04X fine_x=%d ctrl=%02X mask=%02X chr=%d raw=%d\n", y, L.v, L.fine_x, L.ctrl, L.mask, L.chr, int(L.raw));
            }
            std::printf("  chr sets %zu, raw lines %zu; PPU line 0:", cap.chr.size(), cap.raw_pixels.size());
            for (int x = 0; x < 32; ++x) std::printf(" %02X", nes.frame_indices()[x] & 0x3F);
            std::printf("\n");
        }
        if (f < 2) continue;  // the capture starts on the first pre-render line
        for (int y = 0; y < 240; ++y) raw_hist[size_t(y)] += cap.lines[size_t(y)].raw;
        if (pair_check && f >= 3) {
            // The pairing before motion agreement: nearest within 16 px, greedy.
            int old_pair[64], new_pair[64];
            bool used[64] = {};
            for (int i = 0; i < 64; ++i) {
                old_pair[i] = -1;
                if (cap.oam[size_t(i * 4)] >= 239) continue;
                int bestd = 1 << 30;
                for (int j = 0; j < 64; ++j) {
                    if (used[j] || prev_cap.oam[size_t(j * 4)] >= 239) continue;
                    const int dx = cap.oam[size_t(i * 4 + 3)] - prev_cap.oam[size_t(j * 4 + 3)], dy = cap.oam[size_t(i * 4)] - prev_cap.oam[size_t(j * 4)];
                    const int d2 = dx * dx + dy * dy;
                    if (d2 > 256) continue;
                    const int cost = d2 * 4 + (j != i ? 3 : 0) + (prev_cap.oam[size_t(j * 4 + 1)] != cap.oam[size_t(i * 4 + 1)] ? 2 : 0);
                    if (cost < bestd) old_pair[i] = j, bestd = cost;
                }
                if (old_pair[i] >= 0) used[old_pair[i]] = true;
            }
            smbg::nes::pair_sprites(prev_cap, cap, new_pair);
            auto torn = [&](const int* pr) {
                for (int i = 0; i < 64; ++i)
                    for (int k = i + 1; k < 64; ++k) {
                        if (pr[i] < 0 || pr[k] < 0) continue;
                        const int ax = cap.oam[size_t(i * 4 + 3)], ay = cap.oam[size_t(i * 4)];
                        const int bx = cap.oam[size_t(k * 4 + 3)], by = cap.oam[size_t(k * 4)];
                        if (!((std::abs(ax - bx) == 8 && ay == by) || (ax == bx && std::abs(ay - by) == 8))) continue;
                        // Torn: their partners were touching too, but arranged differently (a swap).
                        const int pox = prev_cap.oam[size_t(pr[k] * 4 + 3)] - prev_cap.oam[size_t(pr[i] * 4 + 3)];
                        const int poy = prev_cap.oam[size_t(pr[k] * 4)] - prev_cap.oam[size_t(pr[i] * 4)];
                        const bool prev_touch = (std::abs(pox) == 8 && poy == 0) || (pox == 0 && std::abs(poy) == 8);
                        if (prev_touch && (pox != bx - ax || poy != by - ay)) return true;
                    }
                return false;
            };
            const bool to = torn(old_pair), tn = torn(new_pair);
            torn_old += to;
            torn_new += tn;
            torn_worse += tn && !to;
            if (tn && !to) std::printf("  frame %d: the new pairing swaps sprites of an object\n", f);
            if (std::getenv("SMBG_PAIR_BIG"))  // sprites the new pairing moves more than 6 px
                for (int i = 0; i < 64; ++i)
                    if (new_pair[i] >= 0) {
                        const int dx = cap.oam[size_t(i * 4 + 3)] - prev_cap.oam[size_t(new_pair[i] * 4 + 3)];
                        const int dy = cap.oam[size_t(i * 4)] - prev_cap.oam[size_t(new_pair[i] * 4)];
                        if (std::abs(dx) > 6 || std::abs(dy) > 6)
                            std::printf("  frame %d: sprite %d (%d,%d) t%02X <- %d, move %d,%d\n", f, i, cap.oam[size_t(i * 4 + 3)],
                                        cap.oam[size_t(i * 4)], cap.oam[size_t(i * 4 + 1)], new_pair[i], dx, dy);
                    }
            if (tn && !to && std::getenv("SMBG_PAIR_DEBUG"))
                for (int i = 0; i < 64; ++i)
                    if (new_pair[i] >= 0)
                        std::printf("    %d (%d,%d) <- %d move %d,%d (old: %d)\n", i, cap.oam[size_t(i * 4 + 3)], cap.oam[size_t(i * 4)], new_pair[i],
                                    cap.oam[size_t(i * 4 + 3)] - prev_cap.oam[size_t(new_pair[i] * 4 + 3)],
                                    cap.oam[size_t(i * 4)] - prev_cap.oam[size_t(new_pair[i] * 4)], old_pair[i]);
        }
        if (pair_check) prev_cap = cap;
        if (sprite_dips) {
            int n = 0, raws = 0;
            for (int i = 0; i < 64; ++i) n += cap.oam[size_t(i * 4)] < 239;
            for (int y = 40; y < 240; ++y) raws += cap.lines[size_t(y)].raw;
            vis_count.push_back(n);
            if (const char* e = std::getenv("SMBG_OAM_FRAMES")) {  // "a-b": print visible OAM of those frames
                int a = 0, b = -1;
                std::sscanf(e, "%d-%d", &a, &b);
                if (f >= a && f <= b) {
                    std::printf("  frame %d OAM:", f);
                    for (int i = 0; i < 64; ++i)
                        if (cap.oam[size_t(i * 4)] < 239)
                            std::printf(" [%d %d,%d t%02X a%02X]", i, cap.oam[size_t(i * 4 + 3)], cap.oam[size_t(i * 4)], cap.oam[size_t(i * 4 + 1)], cap.oam[size_t(i * 4 + 2)]);
                    std::printf("\n");
                }
            }
            const size_t k = vis_count.size();
            if (k >= 3 && vis_count[k - 2] < vis_count[k - 3] && vis_count[k - 2] < vis_count[k - 1])
                std::printf("  dip at frame %d: %d -> %d -> %d sprites\n", f - 1, vis_count[k - 3], vis_count[k - 2], vis_count[k - 1]);
            if (raws && raws < 200) std::printf("  frame %d: %d raw playfield lines\n", f, raws);
        }
        smbg::nes::compose(cap, composed.data());
        const uint16_t* ppu = nes.frame_indices();
        int diff = 0;
        for (int i = 0; i < 256 * 240; ++i) diff += composed[size_t(i)] != ppu[i];
        if (!diff) {
            ++same;
            continue;
        }
        ++bad_frames;
        worst = std::max(worst, diff);
        if (first_bad < 0) {
            first_bad = f;
            int lines = 0;
            for (int y = 0; y < 240; ++y)
                for (int x = 0; x < 256; ++x)
                    if (composed[size_t(y * 256 + x)] != ppu[y * 256 + x]) {
                        ++lines;
                        if (lines <= 6) std::printf("  frame %d: line %d differs from x=%d\n", f, y, x);
                        break;
                    }
            std::printf("  frame %d: %d pixels on %d lines differ\n", f, diff, lines);
            if (!png_prefix.empty()) {
                auto to_rgba = [&](const uint16_t* idx, const std::string& path) {
                    std::vector<uint32_t> rgba(256 * 240);
                    const auto& pal = smbg::nes::palette_rgba();
                    for (int i = 0; i < 256 * 240; ++i) rgba[size_t(i)] = pal[idx[i] & 0x1FF];
                    smbg::ClassicCore::Video v{rgba.data(), 256, 240, 256, smbg::ClassicCore::PixelFormat::RGBA32};
                    write_png_video(path, v);
                };
                to_rgba(ppu, png_prefix + "_ppu.png");
                to_rgba(composed.data(), png_prefix + "_composed.png");
            }
        }
    }
    std::printf("  raw lines (line: frames):");
    for (int y = 0; y < 240; ++y)
        if (raw_hist[size_t(y)]) std::printf(" %d:%d", y, raw_hist[size_t(y)]);
    std::printf("\n");
    if (pair_check)
        std::printf("  pair-check: sprites swapped in %d frames (old pairing), %d (new), %d only by the new\n", torn_old, torn_new, torn_worse);
    std::printf("compose-test %s: %d of %d frames identical to the PPU", key.c_str(), same, frames - 2);
    if (bad_frames) std::printf(" (%d differ, worst %d pixels; first at frame %d)", bad_frames, worst, first_bad);
    std::printf("\n");
    return (bad_frames || torn_worse) ? 1 : 0;  // swaps: only counted with --pair-check
}

// smbg-tool runahead-test <game> --movie <file> [--recompiled]: plays a recording the way the
// app's enhanced renderer does (each frame, then one frame ahead and back) and checks that
// every run-ahead frame matches the real frame that follows when the input is unchanged, and
// that the sprite pairing over the shown frames has no big jumps.
int cmd_runahead_test(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string game = argv[2];
    std::string movie_path;
    bool recompiled = false;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--movie" && i + 1 < argc) movie_path = argv[++i];
        else if (a == "--recompiled") recompiled = true;
        else return usage();
    }
    smbg::GameId id;
    if (game == "smb1") id = smbg::GameId::SMB1;
    else if (game == "smb2j") id = smbg::GameId::LostLevels;
    else if (game == "smb2u") id = smbg::GameId::SMB2USA;
    else if (game == "smb3") id = smbg::GameId::SMB3;
    else return usage();
    smbg::Movie mv;
    std::string err;
    if (!mv.load(movie_path, &err)) {
        std::fprintf(stderr, "runahead-test: %s\n", err.c_str());
        return 2;
    }
    const smbg::RomSet roms =
        smbg::import_roms(smbg::default_search_dirs(fs::absolute(argv[0]).parent_path(), fs::current_path()));
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / ("tool-saves-" + std::to_string(_getpid()));
    const TempDir temp_dir_cleanup{save_dir};
    auto core = smbg::make_classic_core(roms, id, save_dir, recompiled, &err);
    if (!core) {
        std::printf("%s\n", err.c_str());
        return 77;
    }
    smbg::nes::FrameCapture cap, ahead, prev_shown;
    if (!core->set_frame_capture(&cap)) {
        std::printf("runahead-test: no frame capture for this core\n");
        return 2;
    }
    core->power();
    const int frames = int(mv.frames.size());
    std::vector<uint16_t> a(256 * 240), b(256 * 240);
    int mismatches = 0, compared = 0, jumps = 0;
    const int big = std::getenv("SMBG_BIG") ? std::atoi(std::getenv("SMBG_BIG")) : 6;
    bool have_ahead = false, have_prev = false;
    for (int f = 0; f < frames; ++f) {
        const auto& in = mv.frames[size_t(f)];
        if (in.flags & smbg::MovieFrame::kReset) core->reset();
        core->set_buttons(in.buttons);
        core->run_frame();
        core->audio().clear();
        // The run-ahead frame shown last tick predicted this one.
        if (have_ahead && f >= 3 && mv.frames[size_t(f - 1)].buttons == in.buttons && !(in.flags & smbg::MovieFrame::kReset)) {
            ++compared;
            smbg::nes::compose(cap, a.data());
            smbg::nes::compose(ahead, b.data());
            if (a != b || std::memcmp(cap.oam.data(), ahead.oam.data(), cap.oam.size()) != 0) {
                if (++mismatches <= 10) std::printf("  frame %d: the run-ahead frame differs from the real one\n", f);
            }
        }
        if (!core->save_temp_state()) {
            std::printf("runahead-test: no temp states\n");
            return 2;
        }
        core->set_buttons(in.buttons);
        core->run_frame();
        core->audio().clear();
        ahead = cap;
        have_ahead = true;
        core->load_temp_state();
        // The pairing the enhanced renderer would use between the last two shown frames.
        if (have_prev && f >= 3) {
            int pr[64];
            smbg::nes::pair_sprites(prev_shown, ahead, pr);
            for (int i = 0; i < 64; ++i) {
                if (pr[i] < 0 && std::getenv("SMBG_UNPAIRED") && ahead.oam[size_t(i * 4)] < 239)
                    std::printf("  frame %d: sprite %d (%d,%d) t%02X a%02X unpaired\n", f, i, ahead.oam[size_t(i * 4 + 3)], ahead.oam[size_t(i * 4)], ahead.oam[size_t(i * 4 + 1)], ahead.oam[size_t(i * 4 + 2)]);
                if (pr[i] < 0) continue;
                const int dx = ahead.oam[size_t(i * 4 + 3)] - prev_shown.oam[size_t(pr[i] * 4 + 3)];
                const int dy = ahead.oam[size_t(i * 4)] - prev_shown.oam[size_t(pr[i] * 4)];
                const int x = ahead.oam[size_t(i * 4 + 3)];
                if ((std::abs(dx) > big || std::abs(dy) > big) && x >= 0) {
                    if (++jumps <= 400)
                        std::printf("  frame %d: sprite %d (%d,%d) t%02X <- %d, move %d,%d\n", f, i, x, ahead.oam[size_t(i * 4)],
                                    ahead.oam[size_t(i * 4 + 1)], pr[i], dx, dy);
                }
            }
        }
        prev_shown = ahead;
        have_prev = true;
    }
    std::printf("runahead-test %s: %d of %d predicted frames match the real one; %d big sprite moves\n", game.c_str(),
                compared - mismatches, compared, jumps);
    return mismatches ? 1 : 0;
}

int cmd_bench_vault(int argc, char** argv) {
    if (argc < 3) return usage();
    // <game> is a Vault index or title words, or a recording (vault-<key>_<date>.smbgmov).
    const std::string which = argv[2];
    int frames = 3600, window = 60, png_every = 0;
    smbg::Movie movie;
    const bool from_movie = which.size() > 8 && which.substr(which.size() - 8) == ".smbgmov";
    if (from_movie) {
        std::string err;
        if (!movie.load(which, &err)) {
            std::fprintf(stderr, "bench-vault: %s\n", err.c_str());
            return 2;
        }
        frames = int(movie.frames.size());
    }
    std::string press_spec, png, png_prefix;
    for (int i = 3; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--frames" && next) frames = std::atoi(argv[++i]);
        else if (a == "--press" && next) press_spec = argv[++i];
        else if (a == "--window" && next) window = std::max(1, std::atoi(argv[++i]));
        else if (a == "--png" && next) png = argv[++i];
        else if (a == "--png-every" && i + 2 < argc) { png_every = std::atoi(argv[++i]); png_prefix = argv[++i]; }
    }
    std::vector<Press> presses;
    if (!press_spec.empty() && !parse_presses(press_spec, presses, true)) {
        std::fprintf(stderr, "bad --press spec\n");
        return 2;
    }
    if (from_movie) frames = std::min<int>(frames, int(movie.frames.size()));
    // This frame's input: from the recording, or from the press spec.
    auto input_at = [&](int f, bool* reset) -> uint16_t {
        *reset = false;
        if (from_movie) {
            *reset = movie.frames[size_t(f)].flags & smbg::MovieFrame::kReset;
            return movie.frames[size_t(f)].buttons;
        }
        uint16_t b = 0;
        for (const auto& p : presses)
            if (f >= p.start && f < p.start + p.length) b |= p.button;
        return b;
    };
    std::error_code ec;
    const fs::path exe_dir = fs::absolute(argv[0], ec).parent_path();
    const smbg::Extras x = smbg::scan_extras({fs::current_path(ec), exe_dir, exe_dir.parent_path()});
    const smbg::VaultGame* g = nullptr;
    char* end = nullptr;
    const long idx = std::strtol(which.c_str(), &end, 10);
    if (end && *end == 0 && idx >= 0 && size_t(idx) < x.vault.size()) g = &x.vault[size_t(idx)];
    auto lower = [](std::string t) { for (char& c : t) c = char(std::tolower(static_cast<unsigned char>(c))); return t; };
    if (from_movie) {
        // The recording's game key; older recordings cut it to 8 characters, so fall back to
        // the file name (vault-<key>_<date>-<time>.smbgmov).
        std::string stem = fs::path(which).stem().string();
        if (const size_t us = stem.rfind('_'); us != std::string::npos) stem.resize(us);
        for (const auto& v : x.vault)
            if (!g && (movie.game_key == "vault-" + v.key || stem == "vault-" + v.key)) g = &v;
    }
    for (const auto& v : x.vault)
        if (!g && !from_movie && lower(v.title).find(lower(which)) != std::string::npos) g = &v;
    if (!g) {
        std::fprintf(stderr, "no Vault game matches '%s'\n", which.c_str());
        return 2;
    }
    std::string err;
    const TempDir temp_dir_cleanup{fs::temp_directory_path(ec) / ("smbg-bench-saves-" + std::to_string(_getpid()))};
    auto core = smbg::make_vault_core(*g, x.bios, temp_dir_cleanup.path, &err);
    if (!core) {
        std::fprintf(stderr, "%s: %s\n", g->title.c_str(), err.c_str());
        return 1;
    }
    core->power();
    const double budget_ms = 1000.0 / core->frame_hz();
    std::vector<double> ms(static_cast<size_t>(frames));
    size_t a_min = SIZE_MAX, a_max = 0, a_sum = 0;
    using clk = std::chrono::steady_clock;
    uint64_t run_hash = 1469598103934665603ull;  // picture + audio of the whole run
    for (int f = 0; f < frames; ++f) {
        bool rst = false;
        const uint16_t b = input_at(f, &rst);
        if (rst) core->reset();
        core->set_buttons(b);
        const auto t0 = clk::now();
        core->run_frame();
        ms[size_t(f)] = std::chrono::duration<double, std::milli>(clk::now() - t0).count();
        const size_t na = core->audio().size() / size_t(std::max(1, core->audio_channels()));
        a_min = std::min(a_min, na);
        a_max = std::max(a_max, na);
        a_sum += na;
        run_hash = (run_hash ^ hash_video(core->video())) * 1099511628211ull;
        for (float v : core->audio()) {
            uint32_t u;
            std::memcpy(&u, &v, 4);
            run_hash = (run_hash ^ u) * 1099511628211ull;
        }
        core->audio().clear();
        if (png_every > 0 && f % png_every == 0)
            write_png_video(png_prefix + "_" + std::to_string(f) + ".png", core->video());
    }
    std::vector<double> sorted = ms;
    std::sort(sorted.begin(), sorted.end());
    double sum = 0;
    for (double v : ms) sum += v;
    const int over = int(std::count_if(ms.begin(), ms.end(), [&](double v) { return v > budget_ms; }));
    std::printf("%s: %d frames, budget %.2f ms\n", g->title.c_str(), frames, budget_ms);
    std::printf("  avg %.2f ms  median %.2f  p99 %.2f  max %.2f   over budget: %d frames (%.1f%%)\n", sum / frames,
                sorted[sorted.size() / 2], sorted[size_t(sorted.size() * 0.99)], sorted.back(), over,
                100.0 * over / frames);
    // Windows, slowest first.
    std::vector<std::pair<double, int>> wins;
    for (int w = 0; w + window <= frames; w += window) {
        double t = 0;
        for (int f = w; f < w + window; ++f) t += ms[size_t(f)];
        wins.push_back({t / window, w});
    }
    std::sort(wins.rbegin(), wins.rend());
    std::printf("  run hash (picture + audio): %016llx\n", (unsigned long long)run_hash);
    std::printf("  audio per frame: min %zu  avg %.1f  max %zu samples (expected %.1f)\n", a_min,
                double(a_sum) / frames, a_max, core->audio_rate() / core->frame_hz());
    std::printf("  slowest %d-frame windows:\n", window);
    for (size_t i = 0; i < std::min<size_t>(8, wins.size()); ++i)
        std::printf("    frames %5d-%5d  avg %.2f ms (%.0f%% of budget)\n", wins[i].second, wins[i].second + window - 1,
                    wins[i].first, 100.0 * wins[i].first / budget_ms);
    if (!png.empty() && !wins.empty()) {
        // Replay to the slowest window and save that picture.
        core->power();
        const int target = wins[0].second + window / 2;
        for (int f = 0; f <= target; ++f) {
            bool rst = false;
            const uint16_t b = input_at(f, &rst);
            if (rst) core->reset();
            core->set_buttons(b);
            core->run_frame();
            core->audio().clear();
        }
        if (write_png_video(png, core->video())) std::printf("  saved frame %d to %s\n", target, png.c_str());
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "state-test") return cmd_state_test(argc, argv);
    if (cmd == "verify") return cmd_verify(argc, argv);
    if (cmd == "check-roms") return cmd_check_roms(argc, argv);
    if (cmd == "test-rom") return cmd_test_rom(argc, argv);
    if (cmd == "run") return cmd_run(argc, argv);
    if (cmd == "bench-vault") return cmd_bench_vault(argc, argv);
    if (cmd == "jukebox") return cmd_jukebox(argc, argv);
    if (cmd == "jukebox-scan") return cmd_jukebox_scan(argc, argv);
    if (cmd == "ram-watch") return cmd_ram_watch(argc, argv);
    if (cmd == "compose-test") return cmd_compose_test(argc, argv);
    if (cmd == "runahead-test") return cmd_runahead_test(argc, argv);
    if (cmd == "verify-smw") return cmd_verify_smw(argc, argv);
    return usage();
}
