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
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "classic/core.hpp"
#include "classic/nes_carts.hpp"
#include "miniz.h"
#include "nes/nes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;

namespace {

int usage() {
    std::puts(
        "usage:\n"
        "  smbg-tool check-roms [--roms <dir>]...\n"
        "  smbg-tool test-rom <file.nes> [--seconds N]\n"
        "  smbg-tool run <smb1|smb2j|smb2u|smb3|smw> [--frames N] [--press spec] [--png f]\n"
        "           [--png-every N prefix] [--wav f] [--ram f] [--coverage f] [--roms dir]");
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
    const fs::path save_dir = fs::temp_directory_path() / "SuperMarioBeginnings" / "tool-saves";
    auto core = smbg::make_classic_core(roms, id, save_dir, &err);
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

struct Coverage {
    smbg::nes::Nes* nes;
    std::vector<uint8_t> prg_bits, ram_bits;
};

void on_exec(void* ctx, uint16_t pc) {
    auto* c = static_cast<Coverage*>(ctx);
    const int32_t off = c->nes->mapper()->prg_offset(pc);
    if (off >= 0) {
        if (size_t(off / 8) < c->prg_bits.size()) c->prg_bits[size_t(off / 8)] |= uint8_t(1 << (off & 7));
    } else {
        c->ram_bits[pc / 8] |= uint8_t(1 << (pc & 7));
    }
}

int cmd_run(int argc, char** argv) {
    if (argc < 3) return usage();
    const std::string game = argv[2];
    int frames = 600, png_every = 0;
    std::string press_spec, png, png_prefix, wav, ram, coverage;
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
    Coverage cov{&nes, std::vector<uint8_t>((prg_size + 7) / 8), std::vector<uint8_t>(0x10000 / 8)};
    if (!coverage.empty()) {
        nes.cpu().on_exec = on_exec;
        nes.cpu().on_exec_ctx = &cov;
    }
    nes.apu().set_output_rate(48000);
    nes.power();

    std::vector<float> audio;
    for (int f = 0; f < frames; ++f) {
        uint8_t b = 0;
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
        std::vector<uint8_t> out = cov.prg_bits;
        out.insert(out.end(), cov.ram_bits.begin(), cov.ram_bits.end());
        write_all(coverage, out.data(), out.size());
        size_t prg_hit = 0;
        for (uint8_t v : cov.prg_bits) prg_hit += size_t(__builtin_popcount(v));
        std::printf("coverage: %zu instruction starts in PRG ROM\n", prg_hit);
    }
    return nes.cpu().jammed() ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) return usage();
    const std::string cmd = argv[1];
    if (cmd == "check-roms") return cmd_check_roms(argc, argv);
    if (cmd == "test-rom") return cmd_test_rom(argc, argv);
    if (cmd == "run") return cmd_run(argc, argv);
    return usage();
}
