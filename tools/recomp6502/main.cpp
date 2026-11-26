// recomp6502: static recompiler for the collection's NES games.
//
//   recomp6502 --game smb1 --config games/smb1/recomp.cfg --out build/generated/smb1.cpp
//              [--coverage file.cov]... [--write-entries games/smb1/entries.cfg] [--roms dir]
//
// Reads the user's verified ROM, traces the code from the CPU vectors and the configured
// entry points, groups it into functions and writes C++ that calls the runtime in
// runtime/nes/rt6502.hpp once per original instruction. If the ROM isn't available it
// writes a stub module, so the build never fails (the game then runs on the interpreter).
//
// Config file lines ("#" starts a comment):
//   entry  <hex addr> [name]   extra entry point (e.g. a jump-table target)
//   noreturn <hex addr>        a JSR to this routine doesn't come back (inline data follows)
//   name   <hex addr> <name>   label for the generated function (readability only)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "nes/opcodes.hpp"
#include "rom/importer.hpp"

namespace fs = std::filesystem;
using namespace smbg::nes::op6502;

namespace {

const char* kMnemonic[] = {
    "ADC", "AND", "ASL", "BCC", "BCS", "BEQ", "BIT", "BMI", "BNE", "BPL", "BRK", "BVC", "BVS", "CLC",
    "CLD", "CLI", "CLV", "CMP", "CPX", "CPY", "DEC", "DEX", "DEY", "EOR", "INC", "INX", "INY", "JMP",
    "JSR", "LDA", "LDX", "LDY", "LSR", "NOP", "ORA", "PHA", "PHP", "PLA", "PLP", "ROL", "ROR", "RTI",
    "RTS", "SBC", "SEC", "SED", "SEI", "STA", "STX", "STY", "TAX", "TAY", "TSX", "TXA", "TXS", "TYA",
    "ALR", "ANC", "ARR", "AXS", "DCP", "ISC", "KIL", "LAS", "LAX", "RLA", "RRA", "SAX", "SHA", "SHX",
    "SHY", "SLO", "SRE", "TAS", "XAA"};

struct GameDesc {
    const char* key;
    smbg::GameId id;
    uint32_t prg_size;  // mapped at $8000 (no bank switching yet)
};
const GameDesc kGames[] = {{"smb1", smbg::GameId::SMB1, 0x8000}};

struct Insn {
    uint16_t addr;
    uint8_t opcode, b1, b2;
    Op op;
    Mode mode;
    int len;
};

class Recompiler {
public:
    std::vector<uint8_t> prg;
    std::set<uint16_t> entries;     // function starts
    std::set<uint16_t> noreturn;    // JSR targets that never return
    std::map<uint16_t, std::string> names;
    uint16_t vec_nmi = 0, vec_reset = 0, vec_irq = 0;

    bool in_rom(uint32_t a) const { return a >= 0x8000 && a < 0x8000 + prg.size(); }
    uint8_t byte(uint32_t a) const { return in_rom(a) ? prg[a - 0x8000] : 0; }
    uint16_t word(uint32_t a) const { return uint16_t(byte(a) | (byte(a + 1) << 8)); }

    Insn decode(uint16_t a) const {
        Insn i{};
        i.addr = a;
        i.opcode = byte(a);
        i.b1 = byte(a + 1u);
        i.b2 = byte(a + 2u);
        i.op = kOp[i.opcode];
        i.mode = kMode[i.opcode];
        i.len = length_of(i.mode);
        return i;
    }
    static bool is_branch(Op o) {
        return o == BPL || o == BMI || o == BVC || o == BVS || o == BCC || o == BCS || o == BNE || o == BEQ;
    }
    static uint16_t branch_target(const Insn& i) { return uint16_t(i.addr + 2 + int8_t(i.b1)); }
    static uint16_t abs_target(const Insn& i) { return uint16_t(i.b1 | (i.b2 << 8)); }

    // The classic "JumpEngine": JSR to it is followed by a table of code pointers, and it
    // jumps through the table using A as the index. Recognized by its code bytes.
    bool looks_like_jump_engine(uint16_t a) const {
        static const uint8_t kSig[] = {0x0A, 0xA8, 0x68, 0x85};  // ASL A / TAY / PLA / STA zp
        for (int i = 0; i < 4; ++i)
            if (byte(a + uint32_t(i)) != kSig[i]) return false;
        // ...and it ends in JMP (ind) within ~24 bytes
        for (uint32_t k = a; k < a + 24u; ++k)
            if (byte(k) == 0x6C) return true;
        return false;
    }

    // Instructions reachable from `e` within one function (stops at JMPs to other entries).
    std::set<uint16_t> body(uint16_t e, std::set<uint16_t>* jsr_targets, std::set<uint16_t>* table_targets) const {
        std::set<uint16_t> n;
        std::vector<uint16_t> work{e};
        while (!work.empty()) {
            const uint16_t a = work.back();
            work.pop_back();
            if (!in_rom(a) || n.count(a)) continue;
            n.insert(a);
            const Insn i = decode(a);
            const uint16_t next = uint16_t(a + i.len);
            if (is_branch(i.op)) {
                work.push_back(next);
                work.push_back(branch_target(i));
            } else if (i.op == JMP && i.mode == ABS) {
                const uint16_t t = abs_target(i);
                if (!(entries.count(t) && t != e)) work.push_back(t);
            } else if (i.op == JMP || i.op == RTS || i.op == RTI || i.op == KIL) {
                // no successor
            } else if (i.op == JSR) {
                const uint16_t t = abs_target(i);
                if (jsr_targets) jsr_targets->insert(t);
                if (noreturn.count(t)) {
                    // Inline jump table follows: read code pointers until one looks wrong.
                    if (table_targets)
                        for (uint32_t p = next; p + 1 < 0x10000u && in_rom(p); p += 2) {
                            const uint16_t ptr = word(p);
                            if (!in_rom(ptr) || n.count(uint16_t(p))) break;
                            table_targets->insert(ptr);
                            if (p - next >= 2 * 128) break;
                        }
                } else {
                    work.push_back(next);
                }
            } else if (i.op == BRK) {
                work.push_back(uint16_t(a + 2));
            } else {
                work.push_back(next);
            }
        }
        return n;
    }

    // Grow the entry set until stable: JSR targets and jump-table targets become entries.
    void discover() {
        for (bool changed = true; changed;) {
            changed = false;
            // auto-detect jump engines among JSR targets
            std::set<uint16_t> all_jsr, tables;
            for (uint16_t e : std::vector<uint16_t>(entries.begin(), entries.end())) {
                std::set<uint16_t> jsr;
                body(e, &jsr, &tables);
                all_jsr.insert(jsr.begin(), jsr.end());
            }
            for (uint16_t t : all_jsr) {
                if (!in_rom(t)) continue;
                if (!noreturn.count(t) && looks_like_jump_engine(t)) {
                    noreturn.insert(t);
                    if (!names.count(t)) names[t] = "JumpEngine";
                    changed = true;
                }
                if (entries.insert(t).second) changed = true;
            }
            for (uint16_t t : tables)
                if (in_rom(t) && entries.insert(t).second) changed = true;
        }
    }

    // Add entries for code the emulator executed that static tracing didn't reach
    // (indirect jumps the tracer couldn't follow). Returns the entries added.
    std::vector<uint16_t> add_coverage(const std::vector<uint8_t>& bits) {
        std::vector<uint16_t> added;
        for (;;) {
            std::set<uint16_t> reached;
            for (uint16_t e : entries) {
                auto b = body(e, nullptr, nullptr);
                reached.insert(b.begin(), b.end());
            }
            int found = -1;
            for (uint32_t off = 0; off < prg.size() && off / 8 < bits.size(); ++off)
                if ((bits[off / 8] >> (off & 7)) & 1)
                    if (!reached.count(uint16_t(0x8000 + off))) {
                        found = int(0x8000 + off);
                        break;
                    }
            if (found < 0) break;
            entries.insert(uint16_t(found));
            added.push_back(uint16_t(found));
            discover();
        }
        return added;
    }

    std::string fn_name(uint16_t a) const {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "f_%04X", a);
        return buf;
    }

    std::string disasm(const Insn& i) const {
        char buf[64];
        const char* m = kMnemonic[i.op];
        const uint16_t w = abs_target(i);
        switch (i.mode) {
            case IMP: std::snprintf(buf, sizeof(buf), "%s", m); break;
            case ACC: std::snprintf(buf, sizeof(buf), "%s A", m); break;
            case IMM: std::snprintf(buf, sizeof(buf), "%s #$%02X", m, i.b1); break;
            case ZP: std::snprintf(buf, sizeof(buf), "%s $%02X", m, i.b1); break;
            case ZPX: std::snprintf(buf, sizeof(buf), "%s $%02X,X", m, i.b1); break;
            case ZPY: std::snprintf(buf, sizeof(buf), "%s $%02X,Y", m, i.b1); break;
            case ABS: std::snprintf(buf, sizeof(buf), "%s $%04X", m, w); break;
            case ABX: std::snprintf(buf, sizeof(buf), "%s $%04X,X", m, w); break;
            case ABY: std::snprintf(buf, sizeof(buf), "%s $%04X,Y", m, w); break;
            case IZX: std::snprintf(buf, sizeof(buf), "%s ($%02X,X)", m, i.b1); break;
            case IZY: std::snprintf(buf, sizeof(buf), "%s ($%02X),Y", m, i.b1); break;
            case REL: std::snprintf(buf, sizeof(buf), "%s $%04X", m, branch_target(i)); break;
            case IND: std::snprintf(buf, sizeof(buf), "%s ($%04X)", m, w); break;
        }
        return buf;
    }

    // Emits one function. Returns its instruction count.
    size_t emit_function(std::ostream& o, uint16_t e) const {
        const std::set<uint16_t> n = body(e, nullptr, nullptr);
        auto name_it = names.find(e);
        o << "\n// ---- " << fn_name(e);
        if (name_it != names.end()) o << "  (" << name_it->second << ")";
        o << "\nvoid " << fn_name(e) << "(Rt& r) {\n";
        if (n.begin() != n.end() && *n.begin() != e) o << "    goto L_" << hex4(e) << ";\n";

        std::vector<uint16_t> order(n.begin(), n.end());
        for (size_t k = 0; k < order.size(); ++k) {
            const Insn i = decode(order[k]);
            const uint16_t a = i.addr;
            const uint16_t next = uint16_t(a + i.len);
            const std::string A = "0x" + hex4(a);
            const std::string B1 = "0x" + hex2(i.b1), B2 = "0x" + hex2(i.b2);
            const std::string OPC = "0x" + hex2(i.opcode);
            o << "L_" << hex4(a) << ":  // " << hex4(a) << ": " << disasm(i) << "\n";
            bool falls = true;

            auto jump_to = [&](uint16_t t, bool tail_ok) {
                if (n.count(t)) {
                    o << "    goto L_" << hex4(t) << ";\n";
                } else if (in_rom(t) && entries.count(t) && tail_ok) {
                    o << "    [[clang::musttail]] return " << fn_name(t) << "(r);\n";
                } else {
                    o << "    r.call(0x" << hex4(t) << ");\n    return;\n";
                }
            };

            if (is_branch(i.op)) {
                const uint16_t t = branch_target(i);
                o << "    if (rt::branch<" << OPC << ">(r, " << A << ", " << B1 << ")) {\n";
                o << "        if (rt::poll(r, 0x" << hex4(t) << ")) return;\n    ";
                jump_to(t, true);
                o << "    }\n";
                o << "    if (rt::poll(r, 0x" << hex4(next) << ")) return;\n";
            } else if (i.op == JMP && i.mode == ABS) {
                const uint16_t t = abs_target(i);
                o << "    rt::jmp_abs(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex4(t) << ")) return;\n";
                jump_to(t, true);
                falls = false;
            } else if (i.op == JMP) {
                o << "    { const uint16_t t = rt::jmp_ind(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "      if (rt::poll(r, t)) return;\n      r.call(t);\n      return; }\n";
                falls = false;
            } else if (i.op == JSR) {
                const uint16_t t = abs_target(i);
                o << "    rt::jsr(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex4(t) << ")) return;\n";
                if (in_rom(t) && entries.count(t)) o << "    " << fn_name(t) << "(r);\n";
                else o << "    r.call(0x" << hex4(t) << ");\n";
                o << "    if (rt::after_call(r, 0x" << hex4(uint16_t(a + 3)) << ")) return;\n";
                if (noreturn.count(t)) {
                    o << "    r.call(0x" << hex4(next) << ");  // (not expected: inline data follows)\n    return;\n";
                    falls = false;
                }
            } else if (i.op == RTS) {
                o << "    rt::rts(r, " << A << ", " << B1 << ");\n    return;\n";
                falls = false;
            } else if (i.op == RTI) {
                o << "    rt::rti(r, " << A << ", " << B1 << ");\n    return;\n";
                falls = false;
            } else if (i.op == BRK) {
                const uint16_t ret = uint16_t(a + 2);
                o << "    { const uint16_t h = rt::brk(r, " << A << ", " << B1 << ");\n";
                o << "      r.check_frame();\n      r.call(h);\n";
                o << "      if (rt::after_call(r, 0x" << hex4(ret) << ")) return; }\n";
                if (!n.count(ret)) {
                    o << "    r.call(0x" << hex4(ret) << ");\n    return;\n";
                    falls = false;
                } else if (k + 1 >= order.size() || order[k + 1] != ret) {
                    o << "    goto L_" << hex4(ret) << ";\n";
                    falls = false;
                }
                continue;
            } else if (i.op == KIL) {
                o << "    rt::jam(r);\n";
                falls = false;
            } else {
                o << "    rt::exec<" << OPC << ">(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex4(next) << ")) return;\n";
            }

            if (falls) {
                const bool next_is_adjacent = k + 1 < order.size() && order[k + 1] == next;
                if (!next_is_adjacent) {
                    if (n.count(next)) o << "    goto L_" << hex4(next) << ";\n";
                    else o << "    r.call(0x" << hex4(next) << ");\n    return;\n";
                }
            }
        }
        o << "}\n";
        return n.size();
    }

    static std::string hex4(uint16_t v) {
        char b[8];
        std::snprintf(b, sizeof(b), "%04X", v);
        return b;
    }
    static std::string hex2(uint8_t v) {
        char b[4];
        std::snprintf(b, sizeof(b), "%02X", v);
        return b;
    }

    void write(std::ostream& o, const std::string& key) const {
        o << "// Generated by recomp6502 from your " << key << " ROM. Do not edit; not for distribution.\n";
        o << "#include \"runtime/nes/rt6502.hpp\"\n#include \"runtime/nes/runner.hpp\"\n\n";
        o << "#pragma clang diagnostic ignored \"-Wunused-label\"\n\n";
        o << "namespace smbg::gen_" << key << " {\nusing smbg::rt::Rt;\nnamespace rt = smbg::rt;\n\n";
        for (uint16_t e : entries) o << "void " << fn_name(e) << "(Rt& r);\n";
        size_t insns = 0;
        for (uint16_t e : entries) insns += emit_function(o, e);
        o << "\nstruct Entry { uint16_t addr; rt::EntryFn fn; };\nconst Entry kEntries[] = {\n";
        for (uint16_t e : entries) o << "    {0x" << hex4(e) << ", &" << fn_name(e) << "},\n";
        o << "};\n\nrt::EntryFn lookup(uint16_t addr) {\n";
        o << "    size_t lo = 0, hi = sizeof(kEntries) / sizeof(kEntries[0]);\n";
        o << "    while (lo < hi) {\n        const size_t mid = (lo + hi) / 2;\n";
        o << "        if (kEntries[mid].addr < addr) lo = mid + 1; else hi = mid;\n    }\n";
        o << "    return (lo < sizeof(kEntries) / sizeof(kEntries[0]) && kEntries[lo].addr == addr) ? kEntries[lo].fn : nullptr;\n}\n\n";
        o << "}  // namespace smbg::gen_" << key << "\n\n";
        o << "namespace smbg::rt {\nextern const Module kModule_" << key << ";\nconst Module kModule_" << key
          << " = {\"" << key << "\", &smbg::gen_" << key << "::lookup, " << entries.size() << "};\n}\n";
        std::fprintf(stderr, "recomp6502: %zu functions, %zu instructions (with shared tails)\n", entries.size(), insns);
    }
};

void write_stub(std::ostream& o, const std::string& key, const std::string& why) {
    o << "// recomp6502 stub: " << why << "\n// The game runs on the interpreter until the ROM is available and the build is re-run.\n";
    o << "#include \"runtime/nes/runner.hpp\"\n";
    o << "namespace smbg::rt {\nextern const Module kModule_" << key << ";\nconst Module kModule_" << key << " = {\"" << key
      << "\", [](uint16_t) -> EntryFn { return nullptr; }, 0};\n}\n";
}

bool parse_hex(const std::string& s, uint16_t& out) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (!end || *end || v > 0xFFFF) return false;
    out = uint16_t(v);
    return true;
}

bool load_config(const fs::path& p, Recompiler& rc) {
    std::ifstream f(p);
    if (!f) return false;
    std::string line;
    int lineno = 0;
    while (std::getline(f, line)) {
        ++lineno;
        if (auto h = line.find('#'); h != std::string::npos) line.resize(h);
        std::istringstream ss(line);
        std::string cmd, a, rest;
        if (!(ss >> cmd)) continue;
        ss >> a;
        std::getline(ss >> std::ws, rest);
        uint16_t addr;
        if (!parse_hex(a, addr)) {
            std::fprintf(stderr, "%s:%d: bad address '%s'\n", p.string().c_str(), lineno, a.c_str());
            return false;
        }
        if (cmd == "entry") {
            rc.entries.insert(addr);
            if (!rest.empty()) rc.names[addr] = rest;
        } else if (cmd == "noreturn") {
            rc.noreturn.insert(addr);
        } else if (cmd == "name") {
            rc.names[addr] = rest;
        } else {
            std::fprintf(stderr, "%s:%d: unknown command '%s'\n", p.string().c_str(), lineno, cmd.c_str());
            return false;
        }
    }
    return true;
}

}  // namespace

int main(int argc, char** argv) {
    std::string game, out, write_entries;
    std::vector<fs::path> configs, coverage, roms;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        const bool next = i + 1 < argc;
        if (a == "--game" && next) game = argv[++i];
        else if (a == "--config" && next) configs.emplace_back(argv[++i]);
        else if (a == "--out" && next) out = argv[++i];
        else if (a == "--coverage" && next) coverage.emplace_back(argv[++i]);
        else if (a == "--write-entries" && next) write_entries = argv[++i];
        else if (a == "--roms" && next) roms.emplace_back(argv[++i]);
        else {
            std::fprintf(stderr, "usage: recomp6502 --game smb1 --config f [--config f2] --out file.cpp\n"
                                 "       [--coverage f]... [--write-entries f] [--roms dir]\n");
            return 2;
        }
    }
    const GameDesc* gd = nullptr;
    for (const auto& g : kGames)
        if (game == g.key) gd = &g;
    if (!gd || out.empty()) {
        std::fprintf(stderr, "recomp6502: need --game (smb1) and --out\n");
        return 2;
    }
    fs::create_directories(fs::path(out).parent_path());
    std::ofstream o(out, std::ios::trunc);
    if (!o) {
        std::fprintf(stderr, "recomp6502: cannot write %s\n", out.c_str());
        return 1;
    }

    if (roms.empty()) roms = smbg::default_search_dirs(fs::current_path(), fs::current_path());
    const smbg::RomSet set = smbg::import_roms(roms);
    const smbg::LoadedRom* rom = set.get(gd->id);
    if (!rom || rom->data.size() < gd->prg_size) {
        write_stub(o, gd->key, "ROM not found");
        std::fprintf(stderr, "recomp6502: %s ROM not found - wrote a stub (interpreter fallback)\n", gd->key);
        return 0;
    }

    Recompiler rc;
    rc.prg.assign(rom->data.begin(), rom->data.begin() + gd->prg_size);
    rc.vec_nmi = rc.word(0xFFFA);
    rc.vec_reset = rc.word(0xFFFC);
    rc.vec_irq = rc.word(0xFFFE);
    rc.entries = {rc.vec_nmi, rc.vec_reset, rc.vec_irq};
    rc.names[rc.vec_nmi] = "NMI";
    rc.names[rc.vec_reset] = "Reset";
    rc.names[rc.vec_irq] = "IRQ";
    for (const auto& c : configs)
        if (fs::exists(c) && !load_config(c, rc)) return 1;
    rc.discover();

    if (!coverage.empty()) {
        std::vector<uint16_t> added;
        for (const auto& c : coverage) {
            std::ifstream f(c, std::ios::binary);
            std::vector<uint8_t> bits((std::istreambuf_iterator<char>(f)), {});
            auto a = rc.add_coverage(bits);
            added.insert(added.end(), a.begin(), a.end());
        }
        std::sort(added.begin(), added.end());
        std::fprintf(stderr, "recomp6502: coverage added %zu entry points\n", added.size());
        if (!write_entries.empty()) {
            // Merge with what's already there (addresses only - no ROM data).
            std::set<uint16_t> all(added.begin(), added.end());
            std::ifstream in(write_entries);
            std::string line;
            while (std::getline(in, line)) {
                uint16_t v;
                std::istringstream ss(line);
                std::string cmd, a;
                if (ss >> cmd >> a && cmd == "entry" && parse_hex(a, v)) all.insert(v);
            }
            std::ofstream e(write_entries, std::ios::trunc);
            e << "# Entry points found from emulator coverage (indirect-jump targets).\n"
                 "# Generated by recomp6502 --write-entries; addresses only.\n";
            for (uint16_t v : all) e << "entry " << Recompiler::hex4(v) << "\n";
        }
    }

    rc.write(o, gd->key);
    return 0;
}
