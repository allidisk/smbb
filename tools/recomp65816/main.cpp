// recomp65816: static recompiler for 65816 (Super NES) code -> C++.
//
// Traces the game's code from its vectors and configured entry points, tracking the E/M/X
// flag state (which decides instruction lengths and 8/16-bit behavior) exactly. Every
// function is compiled for one flag state, so its instructions call bsnes's routine for that
// mode directly (see runtime/snes/rt65816.hpp). Control flow becomes C: branches -> goto,
// JSR/JSL -> C calls, jumps to other functions -> tail calls, indirect jumps and code whose
// flags are only known at run time (after PLP / XCE) -> a runtime lookup by (PC, flags).
//
// Entry points that only indirect jumps reach come from running the game (smbg-tool
// verify-smw --add-entries writes them to games/smw/entries.cfg).
//
//   recomp65816 --config f [--config f2] --out-dir dir [--chunks N] [--roms dir]
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "rom/importer.hpp"

namespace fs = std::filesystem;

namespace {

// ---- 65816 instruction lengths ---------------------------------------------------
// 0 = depends on M (immediate accumulator operand), 9 = depends on X (immediate index).
constexpr uint8_t kLen[256] = {
    // 0 1  2  3  4  5  6  7  8  9  A  B  C  D  E  F
    2, 2, 2, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // 0
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // 1
    3, 2, 4, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // 2
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // 3
    1, 2, 2, 2, 3, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // 4
    2, 2, 2, 2, 3, 2, 2, 2, 1, 3, 1, 1, 4, 3, 3, 4,  // 5
    1, 2, 3, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // 6
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // 7
    2, 2, 3, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // 8
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // 9
    9, 2, 9, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // A
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // B
    9, 2, 2, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // C
    2, 2, 2, 2, 2, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // D
    9, 2, 2, 2, 2, 2, 2, 2, 1, 0, 1, 1, 3, 3, 3, 4,  // E
    2, 2, 2, 2, 3, 2, 2, 2, 1, 3, 1, 1, 3, 3, 3, 4,  // F
};

int length(uint8_t op, bool m, bool x) {
    const uint8_t l = kLen[op];
    if (l == 0) return m ? 2 : 3;
    if (l == 9) return x ? 2 : 3;
    return l;
}

enum class Kind {
    Normal, Branch, Bra, Brl, Jmp, Jml, JmpInd, Jsr, Jsl, CallInd, Return, FlagsDyn, Rep, Sep, Move, Stop
};

Kind kind_of(uint8_t op) {
    switch (op) {
        case 0x10: case 0x30: case 0x50: case 0x70: case 0x90: case 0xB0: case 0xD0: case 0xF0: return Kind::Branch;
        case 0x80: return Kind::Bra;
        case 0x82: return Kind::Brl;
        case 0x4C: return Kind::Jmp;
        case 0x5C: return Kind::Jml;
        case 0x6C: case 0x7C: case 0xDC: return Kind::JmpInd;
        case 0x20: return Kind::Jsr;
        case 0x22: return Kind::Jsl;
        case 0xFC: case 0x00: case 0x02: return Kind::CallInd;  // JSR (a,x), BRK, COP
        case 0x60: case 0x6B: case 0x40: return Kind::Return;
        case 0x28: case 0xFB: return Kind::FlagsDyn;           // PLP, XCE
        case 0xC2: return Kind::Rep;
        case 0xE2: return Kind::Sep;
        case 0x44: case 0x54: return Kind::Move;
        case 0xDB: return Kind::Stop;
        default: return Kind::Normal;
    }
}

// ---- keys --------------------------------------------------------------------------
struct Flags {
    bool e = true, m = true, x = true;
};
uint32_t key(uint32_t pc, Flags f) {
    if (f.e) f.m = f.x = true;
    return (pc & 0xFFFFFFu) | (uint32_t(f.e) << 26) | (uint32_t(f.m) << 25) | (uint32_t(f.x) << 24);
}
uint32_t pc_of(uint32_t k) { return k & 0xFFFFFFu; }
Flags flags_of(uint32_t k) { return Flags{bool(k >> 26 & 1), bool(k >> 25 & 1), bool(k >> 24 & 1)}; }
uint32_t in_bank(uint32_t pc, int delta) { return (pc & 0xFF0000u) | ((pc + uint32_t(delta)) & 0xFFFFu); }

std::string hex(uint32_t v, int w) {
    char b[16];
    std::snprintf(b, sizeof b, "%0*X", w, v);
    return b;
}
std::string fname(uint32_t k) {
    const Flags f = flags_of(k);
    return "f" + hex(pc_of(k), 6) + "_" + (f.e ? "e" : "n") + (f.m ? "8" : "16") + (f.x ? "_8" : "_16");
}
std::string label(uint32_t k) { return "L" + fname(k).substr(1); }

// ---- the game ------------------------------------------------------------------------
struct Rom {
    std::vector<uint8_t> data;
    // LoROM: banks $00-$7D / $80-$FF, $8000-$FFFF.
    int32_t offset(uint32_t pc) const {
        const uint32_t bank = (pc >> 16) & 0xFF, a = pc & 0xFFFF;
        if (a < 0x8000 || (bank & 0x7F) >= 0x7E) return -1;
        const uint32_t off = ((bank & 0x7F) << 15) | (a & 0x7FFF);
        return off < data.size() ? int32_t(off) : -1;
    }
    uint8_t at(uint32_t pc) const { return data[size_t(offset(pc))]; }
    // Does the whole instruction at pc lie in ROM (same bank)?
    bool code(uint32_t pc, int len) const {
        for (int i = 0; i < len; ++i)
            if (offset(in_bank(pc, i)) < 0) return false;
        return true;
    }
};

struct Config {
    std::set<uint32_t> entries;  // keys
    std::set<uint32_t> noreturn;  // PCs (JSR/JSL there never come back to the call site)
    std::map<uint32_t, std::string> names;  // PC -> name
};

bool parse_flags(const std::string& s, Flags& f) {
    // "e" (emulation), or "n" + "8"/"16" + "8"/"16" written as e.g. n8_16 or "m8x16"
    if (s == "e") { f = Flags{true, true, true}; return true; }
    bool m = true, x = true;
    if (s == "n88" || s == "m8x8") { m = true; x = true; }
    else if (s == "n816" || s == "m8x16") { m = true; x = false; }
    else if (s == "n168" || s == "m16x8") { m = false; x = true; }
    else if (s == "n1616" || s == "m16x16") { m = false; x = false; }
    else return false;
    f = Flags{false, m, x};
    return true;
}

bool load_config(const fs::path& p, Config& c) {
    std::ifstream in(p);
    if (!in) return false;
    std::string line;
    int n = 0;
    while (std::getline(in, line)) {
        ++n;
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        std::string cmd, a, b;
        if (!(ss >> cmd)) continue;
        ss >> a >> b;
        const uint32_t addr = uint32_t(std::strtoul(a.c_str(), nullptr, 16));
        if (cmd == "entry") {
            Flags f;
            if (!parse_flags(b, f)) {
                std::fprintf(stderr, "%s:%d: bad flags '%s' (use e, m8x8, m8x16, m16x8, m16x16)\n",
                             p.string().c_str(), n, b.c_str());
                return false;
            }
            c.entries.insert(key(addr, f));
        } else if (cmd == "noreturn") {
            c.noreturn.insert(addr);
        } else if (cmd == "name") {
            c.names[addr] = a.empty() ? "" : b;
        } else {
            std::fprintf(stderr, "%s:%d: unknown command '%s'\n", p.string().c_str(), n, cmd.c_str());
            return false;
        }
    }
    return true;
}

// ---- tracing ---------------------------------------------------------------------------
struct Recompiler {
    Rom rom;
    Config cfg;
    std::set<uint32_t> entries;  // function keys

    bool is_rom_code(uint32_t k) const {
        const Flags f = flags_of(k);
        const uint32_t pc = pc_of(k);
        if (rom.offset(pc) < 0) return false;
        return rom.code(pc, length(rom.at(pc), f.m || f.e, f.x || f.e));
    }

    // Walks one instruction: calls `edge(next_key)` for static successors inside the
    // function, `call(target_key)` for static call targets. Returns false at a terminator.
    struct Step {
        uint8_t op;
        int len;
        Kind kind;
        uint32_t pc, next;
        Flags f, nf;  // flags before / after
        uint32_t target = 0;  // static branch/jump/call target (key)
        bool has_target = false;
        bool falls = true;  // control can continue at `next`
    };

    Step decode(uint32_t k) const {
        Step s;
        s.pc = pc_of(k);
        s.f = flags_of(k);
        s.op = rom.at(s.pc);
        s.len = length(s.op, s.f.m, s.f.x);
        s.kind = kind_of(s.op);
        s.next = in_bank(s.pc, s.len);
        s.nf = s.f;
        auto b = [&](int i) { return uint32_t(rom.at(in_bank(s.pc, i))); };
        switch (s.kind) {
            case Kind::Branch:
                s.target = key(in_bank(s.pc, 2 + int8_t(b(1))), s.f);
                s.has_target = true;
                break;
            case Kind::Bra:
                s.target = key(in_bank(s.pc, 2 + int8_t(b(1))), s.f);
                s.has_target = true;
                s.falls = false;
                break;
            case Kind::Brl:
                s.target = key(in_bank(s.pc, 3 + int16_t(b(1) | b(2) << 8)), s.f);
                s.has_target = true;
                s.falls = false;
                break;
            case Kind::Jmp:
                s.target = key((s.pc & 0xFF0000) | b(1) | b(2) << 8, s.f);
                s.has_target = true;
                s.falls = false;
                break;
            case Kind::Jml:
                s.target = key(b(1) | b(2) << 8 | b(3) << 16, s.f);
                s.has_target = true;
                s.falls = false;
                break;
            case Kind::Jsr:
                s.target = key((s.pc & 0xFF0000) | b(1) | b(2) << 8, s.f);
                s.has_target = true;
                s.falls = !cfg.noreturn.count(pc_of(s.target));
                break;
            case Kind::Jsl:
                s.target = key(b(1) | b(2) << 8 | b(3) << 16, s.f);
                s.has_target = true;
                s.falls = !cfg.noreturn.count(pc_of(s.target));
                break;
            case Kind::JmpInd:
            case Kind::Return:
            case Kind::FlagsDyn:
            case Kind::Stop:
                s.falls = false;
                break;
            case Kind::Rep:
                if (!s.f.e) {
                    if (b(1) & 0x20) s.nf.m = false;
                    if (b(1) & 0x10) s.nf.x = false;
                }
                break;
            case Kind::Sep:
                if (b(1) & 0x20) s.nf.m = true;
                if (b(1) & 0x10) s.nf.x = true;
                break;
            default: break;
        }
        return s;
    }

    // Find every function: entries plus all static call targets, to a fixpoint.
    void discover() {
        std::deque<uint32_t> todo(entries.begin(), entries.end());
        std::set<uint32_t> seen_fn;
        while (!todo.empty()) {
            const uint32_t fk = todo.front();
            todo.pop_front();
            if (!seen_fn.insert(fk).second || !is_rom_code(fk)) continue;
            std::set<uint32_t> seen;
            std::deque<uint32_t> work{fk};
            while (!work.empty()) {
                uint32_t k = work.front();
                work.pop_front();
                while (true) {
                    if (!seen.insert(k).second) break;
                    if (k != fk && entries.count(k)) break;
                    if (!is_rom_code(k)) break;
                    const Step s = decode(k);
                    if (s.has_target && (s.kind == Kind::Jsr || s.kind == Kind::Jsl)) {
                        if (is_rom_code(s.target) && entries.insert(s.target).second) todo.push_back(s.target);
                    } else if (s.has_target && is_rom_code(s.target)) {
                        work.push_back(s.target);
                    }
                    if (!s.falls) break;
                    k = key(s.next, s.nf);
                }
            }
        }
    }

    // ---- code generation ---------------------------------------------------------------
    // Where control goes for a static target from inside function `fk`.
    std::string go(uint32_t fk, uint32_t t, std::deque<uint32_t>& work) const {
        if (!is_rom_code(t)) return "[[clang::musttail]] return smbg::rt816::dispatch(rt);";
        if (t != fk && entries.count(t)) return "[[clang::musttail]] return " + fname(t) + "(rt);";
        work.push_back(t);
        return "goto " + label(t) + ";";
    }

    // After a call: continue in this code only if the flags are still the ones it was
    // compiled for.
    static std::string flags_check(const Step& s) {
        const bool m = s.f.e || s.f.m, x = s.f.e || s.f.x;
        return std::string(" if (!SMBG_FLAGS_ARE(") + (s.f.e ? "1" : "0") + ", " + (m ? "1" : "0") + ", " +
               (x ? "1" : "0") + ")) { [[clang::musttail]] return smbg::rt816::dispatch(rt); }";
    }

    static std::string tmpl(const Step& s) {
        const bool m = s.f.e || s.f.m, x = s.f.e || s.f.x;
        return "I<0x" + hex(s.op, 2) + ", " + (m ? "true" : "false") + ", " + (x ? "true" : "false") + ">(c);";
    }

    size_t emit_function(std::ostream& o, uint32_t fk) const {
        size_t count = 0;
        o << "void " << fname(fk) << "(Rt& rt) {";
        if (auto it = cfg.names.find(pc_of(fk)); it != cfg.names.end() && !it->second.empty()) o << "  // " << it->second;
        o << "\n    auto& c = *rt.c;\n";
        std::set<uint32_t> emitted;
        std::deque<uint32_t> work{fk};
        while (!work.empty()) {
            uint32_t k = work.front();
            work.pop_front();
            if (emitted.count(k)) continue;
            for (;;) {
                if (emitted.count(k)) {
                    o << "    goto " << label(k) << ";\n";
                    break;
                }
                if (k != fk && entries.count(k)) {
                    o << "    [[clang::musttail]] return " << fname(k) << "(rt);\n";
                    break;
                }
                if (!is_rom_code(k)) {  // code in RAM, or off the end: let the runtime decide
                    o << "    [[clang::musttail]] return smbg::rt816::dispatch(rt);\n";
                    break;
                }
                emitted.insert(k);
                const Step s = decode(k);
                ++count;
                o << label(k) << ": SMBG_T(0x" << hex(s.pc, 6) << "); " << tmpl(s);
                switch (s.kind) {
                    case Kind::Normal:
                    case Kind::Rep:
                    case Kind::Sep:
                        o << " SMBG_POLL();\n";
                        break;
                    case Kind::Move:
                        o << " SMBG_POLL(); if (c.r.pc.d == 0x" << hex(s.pc, 6) << "u) goto " << label(k) << ";\n";
                        break;
                    case Kind::Branch:
                        if (pc_of(s.target) == s.next) {
                            o << " SMBG_POLL();\n";
                        } else {
                            o << " SMBG_POLL(); if (c.r.pc.d == 0x" << hex(pc_of(s.target), 6) << "u) { "
                              << go(fk, s.target, work) << " }\n";
                        }
                        break;
                    case Kind::Bra:
                    case Kind::Brl:
                    case Kind::Jmp:
                    case Kind::Jml:
                        o << " SMBG_POLL(); " << go(fk, s.target, work) << "\n";
                        break;
                    case Kind::JmpInd:
                        o << " SMBG_POLL(); [[clang::musttail]] return smbg::rt816::dispatch(rt);\n";
                        break;
                    case Kind::Jsr:
                    case Kind::Jsl: {
                        o << " SMBG_POLL(); ";
                        if (is_rom_code(s.target)) o << fname(s.target) << "(rt);";
                        else o << "smbg::rt816::dispatch(rt);";
                        o << " SMBG_AFTER_CALL(0x" << hex(s.next, 6) << "u);";
                        if (!s.falls) o << " [[clang::musttail]] return smbg::rt816::dispatch(rt);";
                        else o << flags_check(s);
                        o << "\n";
                        break;
                    }
                    case Kind::CallInd:
                        o << " SMBG_POLL(); smbg::rt816::dispatch(rt); SMBG_AFTER_CALL(0x" << hex(s.next, 6) << "u);"
                          << flags_check(s) << "\n";
                        break;
                    case Kind::Return:
                        o << " SMBG_RETURN();\n";
                        break;
                    case Kind::FlagsDyn: {
                        // The flags are only known at run time now. A return right after
                        // (PLP : RTS) doesn't depend on them, so compile it here.
                        o << " SMBG_POLL();";
                        const uint8_t nop = rom.offset(s.next) >= 0 ? rom.at(s.next) : 0;
                        if (s.op == 0x28 && (nop == 0x60 || nop == 0x6B || nop == 0x40)) {
                            o << " SMBG_T(0x" << hex(s.next, 6) << "); I<0x" << hex(nop, 2)
                              << ", true, true>(c); SMBG_RETURN();\n";
                            ++count;
                        } else {
                            o << " [[clang::musttail]] return smbg::rt816::dispatch(rt);\n";
                        }
                        break;
                    }
                    case Kind::Stop:
                        o << " [[clang::musttail]] return smbg::rt816::dispatch(rt);\n";
                        break;
                }
                if (!s.falls) break;
                k = key(s.next, s.nf);
            }
        }
        o << "}\n\n";
        return count;
    }
};

void write_stub(const fs::path& dir, int chunks, const char* why) {
    for (int i = 0; i < chunks; ++i) {
        std::ofstream o(dir / ("smw_" + std::to_string(i) + ".cpp"), std::ios::trunc);
        o << "// recomp65816 stub (" << why << ")\n";
    }
    std::ofstream o(dir / "smw_module.cpp", std::ios::trunc);
    o << "// recomp65816 stub (" << why << "): no recompilation; the game runs on bsnes's CPU.\n"
         "#include \"runtime/snes/rt65816.hpp\"\n"
         "namespace smbg::rt816 { extern const Module kModule_smw = {\"smw\", nullptr, 0}; }\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<fs::path> configs, roms;
    fs::path out_dir;
    int chunks = 8;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--config" && next) configs.emplace_back(argv[++i]);
        else if (a == "--out-dir" && next) out_dir = argv[++i];
        else if (a == "--chunks" && next) chunks = std::max(1, std::atoi(argv[++i]));
        else if (a == "--roms" && next) roms.emplace_back(argv[++i]);
        else {
            std::fprintf(stderr, "usage: recomp65816 --config f [--config f2] --out-dir dir [--chunks N] [--roms dir]\n");
            return 2;
        }
    }
    if (out_dir.empty()) {
        std::fprintf(stderr, "recomp65816: need --out-dir\n");
        return 2;
    }
    fs::create_directories(out_dir);

    if (roms.empty()) roms = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet set = smbg::import_roms(roms);
    const smbg::LoadedRom* rom = set.get(smbg::GameId::SMW);
    if (!rom) {
        write_stub(out_dir, chunks, "ROM not found");
        std::fprintf(stderr, "recomp65816: Super Mario World ROM not found - wrote a stub\n");
        return 0;
    }

    Recompiler rc;
    rc.rom.data = rom->data;
    for (const auto& p : configs)
        if (!load_config(p, rc.cfg)) return 1;

    // Vectors: reset in emulation mode; native NMI/IRQ entries come from entries.cfg
    // (their M/X state is whatever the interrupted code had).
    auto vec = [&](uint32_t a) { return uint32_t(rc.rom.at(a) | rc.rom.at(a + 1) << 8); };
    rc.entries.insert(key(vec(0xFFFC), Flags{true, true, true}));
    rc.entries.insert(rc.cfg.entries.begin(), rc.cfg.entries.end());
    rc.discover();

    // Distribute functions over the chunks.
    std::vector<uint32_t> fns;
    for (uint32_t k : rc.entries)
        if (rc.is_rom_code(k)) fns.push_back(k);

    {
        std::ofstream h(out_dir / "smw_fns.hpp", std::ios::trunc);
        h << "// Generated by recomp65816 from your Super Mario World ROM. Do not edit.\n#pragma once\n"
             "#include \"runtime/snes/rt65816.hpp\"\nnamespace smbg::rt816::smw {\n";
        for (uint32_t k : fns) h << "void " << fname(k) << "(Rt& rt);\n";
        h << "}\n";
    }
    size_t total = 0;
    for (int ci = 0; ci < chunks; ++ci) {
        std::ofstream o(out_dir / ("smw_" + std::to_string(ci) + ".cpp"), std::ios::trunc);
        o << "// Generated by recomp65816 from your Super Mario World ROM. Do not edit.\n"
             "#include \"smw_fns.hpp\"\nnamespace smbg::rt816::smw {\n\n";
        for (size_t i = size_t(ci); i < fns.size(); i += size_t(chunks)) total += rc.emit_function(o, fns[i]);
        o << "}  // namespace smbg::rt816::smw\n";
    }
    {
        std::ofstream o(out_dir / "smw_module.cpp", std::ios::trunc);
        o << "// Generated by recomp65816. Do not edit.\n#include <algorithm>\n#include \"smw_fns.hpp\"\n"
             "namespace smbg::rt816 {\nnamespace {\nstruct Entry { uint32_t key; Fn fn; };\n"
             "const Entry kTable[] = {\n";
        for (uint32_t k : fns) o << "    {0x" << hex(k, 8) << "u, &smw::" << fname(k) << "},\n";
        o << "};\nFn lookup(uint32_t k) {\n"
             "    const Entry* e = std::lower_bound(std::begin(kTable), std::end(kTable), k,\n"
             "        [](const Entry& a, uint32_t b) { return a.key < b; });\n"
             "    return (e != std::end(kTable) && e->key == k) ? e->fn : nullptr;\n}\n}  // namespace\n"
             "extern const Module kModule_smw = {\"smw\", &lookup, "
          << fns.size() << "};\n}  // namespace smbg::rt816\n";
    }
    std::printf("recomp65816: %zu functions, %zu instructions compiled\n", fns.size(), total);
    return 0;
}
