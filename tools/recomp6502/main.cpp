// recomp6502: static recompiler for the collection's NES games.
//
//   recomp6502 --game smb1 --config games/smb1/recomp.cfg --out build/generated/smb1.cpp
//              [--coverage file.cov]... [--write-entries games/smb1/entries.cfg] [--roms dir]
//
// Reads the user's verified ROM, traces the code from the CPU vectors and the configured
// entry points, groups it into functions and writes C++ that calls the runtime in
// runtime/nes/rt6502.hpp once per original instruction. Without the ROM it writes a stub
// module, so the build never fails (the game then runs on the interpreter).
//
// Banked games: code is identified by (CPU window, ROM offset). The CPU's $8000-$FFFF is
// four 8 KB windows; on MMC3 some hold fixed banks and others are switched at run time.
// Control flow inside the window an instruction runs from, or into a fixed window, is
// resolved statically. Flow into another switchable window is resolved at run time from
// the mapper's current bank (Rt::call), since the bank isn't known when compiling.
//
// Config file lines ("#" starts a comment):
//   entry  <hex addr> [name]          extra entry point in a fixed window
//   entry  <hex addr> <hex rom offset> extra entry point in a switchable window
//   noreturn <hex addr>               JSR to this (fixed-window) routine has inline data after it
//   name   <hex addr> <name>          label for a generated function (fixed windows)
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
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
    uint32_t prg_size;
    // Bank (8 KB units) permanently mapped in each CPU window $8000/$A000/$C000/$E000,
    // or -1 if the window is switched at run time. NROM: everything fixed.
    int fixed[4];
    bool fds = false;  // Famicom Disk System: code is loaded from disk into RAM
};
const GameDesc kGames[] = {
    {"smb1", smbg::GameId::SMB1, 0x8000, {0, 1, 2, 3}},
    // MMC3 (PRG mode 0): $8000/$A000 switchable, $C000 = second-last, $E000 = last bank.
    {"smb2u", smbg::GameId::SMB2USA, 0x20000, {-1, -1, 14, 15}},
    // SMB3 runs the MMC3 in PRG mode 1: $8000 = second-last bank (fixed), $C000 switchable.
    {"smb3", smbg::GameId::SMB3, 0x40000, {30, -1, -1, 31}},
    // FDS: the BIOS at $E000 plus every program file on the disk, at its load address.
    {"smb2j", smbg::GameId::LostLevels, 0, {-1, -1, -1, -1}, true},
};

// FDS code segments: segment 0 is the BIOS, the rest are disk files. Files can overlap
// (several load into the same RAM area), so which one is there is decided at run time.
struct Segment {
    std::string name;
    uint16_t base;
    std::vector<uint8_t> bytes;
    bool contains(uint32_t a) const { return a >= base && a < base + bytes.size(); }
};
const std::vector<Segment>* g_segments = nullptr;  // set for FDS games

// A code location: CPU window (0-3) and ROM offset.
using Key = uint32_t;
constexpr Key make_key(int window, uint32_t off) { return (Key(window) << 20) | off; }
constexpr int key_window(Key k) { return int(k >> 20); }
constexpr uint32_t key_offset(Key k) { return k & 0xFFFFF; }
uint16_t key_addr(Key k) {
    if (g_segments) return uint16_t((*g_segments)[size_t(key_window(k))].base + key_offset(k));
    return uint16_t(0x8000 + key_window(k) * 0x2000 + (key_offset(k) & 0x1FFF));
}

struct Insn {
    Key key;
    uint16_t addr;
    uint8_t opcode, b1, b2;
    Op op;
    Mode mode;
    int len;
    bool valid;  // all bytes resolvable
};

std::string hex(uint32_t v, int digits) {
    char b[16];
    std::snprintf(b, sizeof(b), "%0*X", digits, v);
    return b;
}

class Recompiler {
public:
    const GameDesc* game = nullptr;
    std::vector<uint8_t> prg;
    std::set<Key> entries;
    std::set<Key> noreturn;
    std::map<Key, std::string> names;

    // ---- address resolution --------------------------------------------------------
    // Location of CPU address `a` as seen from code running at `from` (nullopt: decided at
    // run time, or not program ROM).
    std::vector<Segment> segs;  // FDS only

    std::optional<Key> resolve(Key from, uint32_t a) const {
        if (game->fds) {
            // Same segment as the running code, or the only segment that covers `a`.
            if (a > 0xFFFF) return std::nullopt;
            const Segment& cur = segs[size_t(key_window(from))];
            if (cur.contains(a)) return make_key(key_window(from), a - cur.base);
            int owner = -1;
            for (size_t s = 0; s < segs.size(); ++s)
                if (segs[s].contains(a)) {
                    if (owner >= 0) return std::nullopt;  // overlapping files: run-time decision
                    owner = int(s);
                }
            if (owner < 0) return std::nullopt;
            return make_key(owner, a - segs[size_t(owner)].base);
        }
        if (a < 0x8000 || a > 0xFFFF) return std::nullopt;
        const int w = int((a - 0x8000) >> 13);
        const uint32_t low = a & 0x1FFF;
        if (game->fixed[w] >= 0) return make_key(w, uint32_t(game->fixed[w]) * 0x2000 + low);
        if (key_window(from) == w) return make_key(w, (key_offset(from) & ~0x1FFFu) + low);
        return std::nullopt;
    }
    std::optional<Key> fixed_key(uint32_t a) const { return resolve(make_key(game->fds ? 0 : 3, 0), a); }

    std::optional<uint8_t> byte_at(Key from, uint32_t a) const {
        auto k = resolve(from, a);
        if (game->fds) {
            if (!k) return std::nullopt;
            const Segment& s = segs[size_t(key_window(*k))];
            if (key_offset(*k) >= s.bytes.size()) return std::nullopt;
            return s.bytes[key_offset(*k)];
        }
        if (!k || key_offset(*k) >= prg.size()) return std::nullopt;
        return prg[key_offset(*k)];
    }

    Insn decode(Key k) const {
        Insn i{};
        i.key = k;
        i.addr = key_addr(k);
        const auto o = byte_at(k, i.addr);
        i.opcode = o ? *o : 0x02;
        i.op = kOp[i.opcode];
        i.mode = kMode[i.opcode];
        i.len = length_of(i.mode);
        const auto b1 = byte_at(k, i.addr + 1u), b2 = byte_at(k, i.addr + 2u);
        i.b1 = b1 ? *b1 : 0;
        i.b2 = b2 ? *b2 : 0;
        i.valid = o && (i.len < 2 || b1) && (i.len < 3 || b2);
        return i;
    }
    static bool is_branch(Op o) {
        return o == BPL || o == BMI || o == BVC || o == BVS || o == BCC || o == BCS || o == BNE || o == BEQ;
    }
    static uint16_t branch_target(const Insn& i) { return uint16_t(i.addr + 2 + int8_t(i.b1)); }
    static uint16_t abs_target(const Insn& i) { return uint16_t(i.b1 | (i.b2 << 8)); }

    // Jump-table dispatch routine: "ASL A / TAY / PLA / STA zp ... JMP (ind)".
    bool looks_like_jump_engine(Key k) const {
        static const uint8_t kSig[] = {0x0A, 0xA8, 0x68, 0x85};
        const uint16_t a = key_addr(k);
        for (int i = 0; i < 4; ++i) {
            auto b = byte_at(k, a + uint32_t(i));
            if (!b || *b != kSig[i]) return false;
        }
        for (uint32_t x = a; x < a + 24u; ++x) {
            auto b = byte_at(k, x);
            if (b && *b == 0x6C) return true;
        }
        return false;
    }

    // Instructions reachable from `e` within one function. Any flow into another entry
    // point (fallthrough, branch or JMP) becomes a tail call to that function instead of
    // copying its code, and flow that can't be resolved statically is dispatched at run time.
    std::set<Key> body(Key e, std::set<Key>* jsr_targets, std::set<Key>* table_targets) const {
        std::set<Key> n;
        std::vector<Key> work{e};
        auto push_addr = [&](Key from, uint32_t a) {
            if (auto k = resolve(from, a); k && !(entries.count(*k) && *k != e)) work.push_back(*k);
        };
        while (!work.empty()) {
            const Key k = work.back();
            work.pop_back();
            if (n.count(k) || (!game->fds && key_offset(k) >= prg.size())) continue;
            const Insn i = decode(k);
            if (!i.valid) continue;
            n.insert(k);
            const uint32_t next = uint32_t(i.addr) + uint32_t(i.len);
            if (is_branch(i.op)) {
                push_addr(k, next);
                push_addr(k, branch_target(i));
            } else if (i.op == JMP && i.mode == ABS) {
                auto t = resolve(k, abs_target(i));
                if (t && !(entries.count(*t) && *t != e)) work.push_back(*t);
            } else if (i.op == JMP || i.op == RTS || i.op == RTI || i.op == KIL) {
                // no successor
            } else if (i.op == JSR) {
                auto t = resolve(k, abs_target(i));
                if (t && jsr_targets) jsr_targets->insert(*t);
                if (t && noreturn.count(*t)) {
                    if (table_targets)
                        for (uint32_t p = next, count = 0; p < 0xFFFF && count < 128; p += 2, ++count) {
                            auto lo = byte_at(k, p), hi = byte_at(k, p + 1);
                            if (!lo || !hi) break;
                            const uint16_t ptr = uint16_t(*lo | (*hi << 8));
                            auto pk = resolve(k, ptr);
                            if (!pk) break;  // points outside what we can resolve: end of table
                            if (auto pkk = resolve(k, p); pkk && n.count(*pkk)) break;
                            table_targets->insert(*pk);
                        }
                } else {
                    push_addr(k, next);
                }
            } else if (i.op == BRK) {
                push_addr(k, i.addr + 2u);
            } else {
                push_addr(k, next);
            }
        }
        return n;
    }

    void discover() {
        for (bool changed = true; changed;) {
            changed = false;
            std::set<Key> all_jsr, tables;
            for (Key e : std::vector<Key>(entries.begin(), entries.end())) {
                std::set<Key> jsr;
                body(e, &jsr, &tables);
                all_jsr.insert(jsr.begin(), jsr.end());
            }
            for (Key t : all_jsr) {
                if (!noreturn.count(t) && looks_like_jump_engine(t)) {
                    noreturn.insert(t);
                    if (!names.count(t)) names[t] = "JumpEngine";
                    changed = true;
                }
                if (entries.insert(t).second) changed = true;
            }
            for (Key t : tables)
                if (entries.insert(t).second) changed = true;
        }
    }

    // Coverage (from smbg-tool run --coverage): executed (window, ROM offset) pairs. Adds an
    // entry at the start of every executed stretch that tracing didn't reach.
    std::vector<Key> add_coverage(const std::set<Key>& executed) {
        std::set<Key> reached;
        for (Key e : entries) {
            auto b = body(e, nullptr, nullptr);
            reached.insert(b.begin(), b.end());
        }
        std::vector<Key> added;
        for (Key k : executed) {
            if (reached.count(k)) continue;
            entries.insert(k);
            added.push_back(k);
            auto b = body(k, nullptr, nullptr);
            reached.insert(b.begin(), b.end());
        }
        if (!added.empty()) discover();
        return added;
    }

    std::string fn_name(Key k) const { return "f_" + hex(uint32_t(key_window(k)), 1) + "_" + hex(key_offset(k), 5); }
    std::string label(Key k) const { return "L_" + hex(uint32_t(key_window(k)), 1) + "_" + hex(key_offset(k), 5); }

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

    size_t emit_function(std::ostream& o, Key e) const {
        const std::set<Key> n = body(e, nullptr, nullptr);
        o << "\n// ---- " << fn_name(e) << "  $" << hex(key_addr(e), 4) << " (ROM offset $" << hex(key_offset(e), 5) << ")";
        if (auto it = names.find(e); it != names.end()) o << "  " << it->second;
        o << "\nvoid " << fn_name(e) << "(Rt& r) {\n";
        if (!n.empty() && *n.begin() != e) o << "    goto " << label(e) << ";\n";

        const std::vector<Key> order(n.begin(), n.end());
        for (size_t idx = 0; idx < order.size(); ++idx) {
            const Insn i = decode(order[idx]);
            const Key k = i.key;
            const uint32_t next_addr = uint32_t(i.addr) + uint32_t(i.len);
            const auto next_key = resolve(k, next_addr);
            const std::string A = "0x" + hex(i.addr, 4);
            const std::string B1 = "0x" + hex(i.b1, 2), B2 = "0x" + hex(i.b2, 2);
            const std::string OPC = "0x" + hex(i.opcode, 2);
            o << label(k) << ":  // " << hex(i.addr, 4) << ": " << disasm(i) << "\n";
            bool falls = true;
            if (game->fds && key_window(k) != 0) {
                // Disk code in RAM: if the game patched this instruction, interpret it.
                o << "    if (rt::patched(r, " << A << ", " << OPC << ", " << i.len << ", " << B1 << ", " << B2
                  << ")) { r.run_patched(" << A << "); return; }\n";
            }

            // Transfer control to CPU address `t` (after the poll).
            auto go = [&](uint32_t t) {
                auto tk = resolve(k, t);
                if (tk && n.count(*tk)) {
                    o << "    goto " << label(*tk) << ";\n";
                } else if (tk && entries.count(*tk)) {
                    o << "    [[clang::musttail]] return " << fn_name(*tk) << "(r);\n";
                } else {
                    o << "    r.call(0x" << hex(t & 0xFFFF, 4) << ");\n    return;\n";
                }
            };

            if (is_branch(i.op)) {
                const uint16_t t = branch_target(i);
                o << "    if (rt::branch<" << OPC << ">(r, " << A << ", " << B1 << ")) {\n";
                o << "        if (rt::poll(r, 0x" << hex(t, 4) << ")) return;\n    ";
                go(t);
                o << "    }\n";
                o << "    if (rt::poll(r, 0x" << hex(next_addr & 0xFFFF, 4) << ")) return;\n";
            } else if (i.op == JMP && i.mode == ABS) {
                const uint16_t t = abs_target(i);
                o << "    rt::jmp_abs(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex(t, 4) << ")) return;\n";
                go(t);
                falls = false;
            } else if (i.op == JMP) {
                o << "    { const uint16_t t = rt::jmp_ind(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "      if (rt::poll(r, t)) return;\n      r.call(t);\n      return; }\n";
                falls = false;
            } else if (i.op == JSR) {
                const uint16_t t = abs_target(i);
                const auto tk = resolve(k, t);
                o << "    rt::jsr(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex(t, 4) << ")) return;\n";
                if (tk && entries.count(*tk)) o << "    " << fn_name(*tk) << "(r);\n";
                else o << "    r.call(0x" << hex(t, 4) << ");\n";
                o << "    if (rt::after_call(r, 0x" << hex((i.addr + 3u) & 0xFFFF, 4) << ")) return;\n";
                if (tk && noreturn.count(*tk)) {
                    o << "    r.call(0x" << hex(next_addr & 0xFFFF, 4) << ");  // (not expected: inline data follows)\n    return;\n";
                    falls = false;
                }
            } else if (i.op == RTS) {
                o << "    rt::rts(r, " << A << ", " << B1 << ");\n    return;\n";
                falls = false;
            } else if (i.op == RTI) {
                o << "    rt::rti(r, " << A << ", " << B1 << ");\n    return;\n";
                falls = false;
            } else if (i.op == BRK) {
                const uint32_t ret = uint32_t(i.addr) + 2u;
                o << "    { const uint16_t h = rt::brk(r, " << A << ", " << B1 << ");\n";
                o << "      r.check_frame();\n      r.call(h);\n";
                o << "      if (rt::after_call(r, 0x" << hex(ret & 0xFFFF, 4) << ")) return; }\n";
                go(ret);
                continue;
            } else if (i.op == KIL) {
                o << "    rt::jam(r);\n";
                falls = false;
            } else {
                // Disk code lives in RAM, where games can patch their own operands.
                const bool in_ram = game->fds && key_window(k) != 0;
                o << "    rt::exec<" << OPC << (in_ram ? ", true" : "") << ">(r, " << A << ", " << B1 << ", " << B2 << ");\n";
                o << "    if (rt::poll(r, 0x" << hex(next_addr & 0xFFFF, 4) << ")) return;\n";
            }

            if (falls) {
                const bool adjacent = next_key && idx + 1 < order.size() && order[idx + 1] == *next_key;
                if (!adjacent) go(next_addr);
            }
        }
        o << "}\n";
        return n.size();
    }

    // FDS: an address can hold code from several disk files. Each candidate entry carries
    // the bytes it was compiled from; the one matching what's in RAM right now is used.
    void write_fds_lookup(std::ostream& o) const {
        o << "struct RamEntry { uint16_t addr; uint8_t sig[8]; uint8_t len; rt::EntryFn fn; };\n";
        o << "const RamEntry kRam[] = {\n";
        std::vector<std::pair<uint16_t, Key>> ram;
        for (Key e : entries)
            if (key_window(e) != 0) ram.push_back({key_addr(e), e});
        std::sort(ram.begin(), ram.end());
        for (auto& [a, e] : ram) {
            const Segment& s = segs[size_t(key_window(e))];
            const uint32_t off = key_offset(e);
            const uint32_t len = uint32_t(std::min<size_t>(8, s.bytes.size() - off));
            o << "    {0x" << hex(a, 4) << ", {";
            for (uint32_t i = 0; i < 8; ++i) o << (i ? "," : "") << "0x" << hex(i < len ? s.bytes[off + i] : 0, 2);
            o << "}, " << len << ", &" << fn_name(e) << "},\n";
        }
        o << "    {0xFFFF, {}, 0, nullptr},\n};\n\n";
        o << "// BIOS code (ROM) by address; disk code (RAM) by address and current RAM contents.\n";
        o << "rt::EntryFn lookup(uint16_t addr, int32_t, const uint8_t* wram) {\n";
        o << "    if (addr >= 0xE000) {\n";
        o << "        const uint32_t key = addr - 0xE000u;\n";
        o << "        size_t lo = 0, hi = sizeof(kEntries) / sizeof(kEntries[0]);\n";
        o << "        while (lo < hi) { const size_t mid = (lo + hi) / 2; if (kEntries[mid].key < key) lo = mid + 1; else hi = mid; }\n";
        o << "        return (lo < sizeof(kEntries) / sizeof(kEntries[0]) && kEntries[lo].key == key) ? kEntries[lo].fn : nullptr;\n    }\n";
        o << "    if (addr < 0x6000 || !wram) return nullptr;\n";
        o << "    for (const RamEntry* e = kRam; e->fn; ++e) {\n";
        o << "        if (e->addr < addr) continue;\n        if (e->addr > addr) break;\n";
        o << "        bool ok = true;\n";
        o << "        for (int i = 0; i < e->len && ok; ++i) ok = (addr + i < 0xE000) && wram[addr - 0x6000 + i] == e->sig[i];\n";
        o << "        if (ok) return e->fn;\n    }\n    return nullptr;\n}\n\n";
    }

    void write(std::ostream& o) const {
        const std::string key = game->key;
        o << "// Generated by recomp6502 from your " << key << " ROM. Do not edit; not for distribution.\n";
        o << "#include \"runtime/nes/rt6502.hpp\"\n#include \"runtime/nes/runner.hpp\"\n\n";
        o << "#pragma clang diagnostic ignored \"-Wunused-label\"\n\n";
        o << "namespace smbg::gen_" << key << " {\nusing smbg::rt::Rt;\nnamespace rt = smbg::rt;\n\n";
        for (Key e : entries) o << "void " << fn_name(e) << "(Rt& r);\n";
        size_t insns = 0;
        for (Key e : entries) insns += emit_function(o, e);
        o << "\nstruct Entry { uint32_t key; rt::EntryFn fn; };\nconst Entry kEntries[] = {\n";
        for (Key e : entries) o << "    {0x" << hex(e, 6) << ", &" << fn_name(e) << "},\n";
        o << "};\n\n";
        if (game->fds) {
            write_fds_lookup(o);
        } else {
        o << "// Entry point for CPU address `addr`, which the mapper currently maps to ROM `offset`.\n";
        o << "rt::EntryFn lookup(uint16_t addr, int32_t offset, const uint8_t*) {\n";
        o << "    if (addr < 0x8000 || offset < 0) return nullptr;\n";
        o << "    const uint32_t key = (uint32_t((addr - 0x8000) >> 13) << 20) | uint32_t(offset);\n";
        o << "    size_t lo = 0, hi = sizeof(kEntries) / sizeof(kEntries[0]);\n";
        o << "    while (lo < hi) {\n        const size_t mid = (lo + hi) / 2;\n";
        o << "        if (kEntries[mid].key < key) lo = mid + 1; else hi = mid;\n    }\n";
        o << "    return (lo < sizeof(kEntries) / sizeof(kEntries[0]) && kEntries[lo].key == key) ? kEntries[lo].fn : nullptr;\n}\n\n";
        }
        o << "}  // namespace smbg::gen_" << key << "\n\n";
        o << "namespace smbg::rt {\nextern const Module kModule_" << key << ";\nconst Module kModule_" << key << " = {\""
          << key << "\", &smbg::gen_" << key << "::lookup, " << entries.size() << "};\n}\n";
        std::fprintf(stderr, "recomp6502 %s: %zu functions, %zu instructions (with shared tails)\n", key.c_str(),
                     entries.size(), insns);
    }
};

void write_stub(std::ostream& o, const std::string& key, const std::string& why) {
    o << "// recomp6502 stub: " << why << "\n// The game runs on the interpreter until the ROM is available and the build is re-run.\n";
    o << "#include \"runtime/nes/runner.hpp\"\n";
    o << "namespace smbg::rt {\nextern const Module kModule_" << key << ";\nconst Module kModule_" << key << " = {\"" << key
      << "\", [](uint16_t, int32_t, const uint8_t*) -> EntryFn { return nullptr; }, 0};\n}\n";
}

bool parse_hex(const std::string& s, uint32_t& out) {
    char* end = nullptr;
    const unsigned long v = std::strtoul(s.c_str(), &end, 16);
    if (s.empty() || !end || *end) return false;
    out = uint32_t(v);
    return true;
}

// "entry <addr> [<rom offset> | name]"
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
        while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\r')) rest.pop_back();
        uint32_t addr = 0;
        if (!parse_hex(a, addr) || addr < (rc.game->fds ? 0x6000u : 0x8000u) || addr > 0xFFFF) {
            std::fprintf(stderr, "%s:%d: bad address '%s'\n", p.string().c_str(), lineno, a.c_str());
            return false;
        }
        std::optional<Key> k = rc.fixed_key(addr);
        if (rc.game->fds && !rest.empty() && rest[0] == '@') {
            std::vector<uint8_t> sig;
            for (size_t i = 1; i + 1 < rest.size() && rest[i] != ' '; i += 2)
                sig.push_back(uint8_t(std::strtoul(rest.substr(i, 2).c_str(), nullptr, 16)));
            k.reset();
            for (size_t s = 0; s < rc.segs.size() && !k; ++s) {
                const Segment& seg = rc.segs[s];
                if (!seg.contains(addr)) continue;
                bool match = true;
                for (size_t i = 0; i < sig.size() && match; ++i)
                    match = seg.contains(addr + uint32_t(i)) && seg.bytes[addr - seg.base + i] == sig[i];
                if (match) k = make_key(int(s), addr - seg.base);
            }
            const auto sp = rest.find(' ');
            rest = sp == std::string::npos ? "" : rest.substr(sp + 1);
            if (!k) continue;  // that code isn't on this disk (stale entry): ignore it
        }
        uint32_t off = 0;
        if (!rest.empty() && rest[0] == '$' && parse_hex(rest.substr(1), off)) {
            k = make_key(int((addr - 0x8000) >> 13), off);
            rest.clear();
        }
        if (!k) {
            std::fprintf(stderr, "%s:%d: $%04X is in a switchable window: give its ROM offset ($xxxxx)\n",
                         p.string().c_str(), lineno, addr);
            return false;
        }
        if (cmd == "entry") {
            rc.entries.insert(*k);
            if (!rest.empty()) rc.names[*k] = rest;
        } else if (cmd == "noreturn") {
            rc.noreturn.insert(*k);
        } else if (cmd == "name") {
            rc.names[*k] = rest;
        } else {
            std::fprintf(stderr, "%s:%d: unknown command '%s'\n", p.string().c_str(), lineno, cmd.c_str());
            return false;
        }
    }
    return true;
}

// Reads a coverage file: "SMBGCOV2" + u32 prg size + 4 per-window bitmaps of prg-size bits
// (written by smbg-tool run --coverage). Older SMBGCOV-less files: one bitmap, window = by address.
std::set<Key> read_coverage(const fs::path& p, const Recompiler& rc) {
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    std::set<Key> out;
    const size_t n = rc.prg.size();
    if (rc.game->fds) {
        if (d.size() >= 12 && std::memcmp(d.data(), "SMBGCOV2", 8) == 0) {
            uint32_t size;
            std::memcpy(&size, d.data() + 8, 4);
            const size_t per = (size + 7) / 8;
            for (uint32_t off = 0; off < size && off < 0x2000; ++off) {
                const size_t bit = 12 + 3 * per + off / 8;
                if (bit < d.size() && ((d[bit] >> (off & 7)) & 1)) out.insert(make_key(0, off));
            }
        }
        return out;
    }
    if (d.size() >= 12 && std::memcmp(d.data(), "SMBGCOV2", 8) == 0) {
        uint32_t size;
        std::memcpy(&size, d.data() + 8, 4);
        if (size != n) return out;
        const size_t per = (n + 7) / 8;
        for (int w = 0; w < 4; ++w)
            for (uint32_t off = 0; off < n; ++off) {
                const size_t bit = 12 + size_t(w) * per + off / 8;
                if (bit < d.size() && ((d[bit] >> (off & 7)) & 1)) out.insert(make_key(w, off));
            }
    } else {
        for (uint32_t off = 0; off < n && off / 8 < d.size(); ++off)
            if ((d[off / 8] >> (off & 7)) & 1) out.insert(make_key(int(off >> 13) & 3, off));
    }
    return out;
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
            std::fprintf(stderr, "usage: recomp6502 --game <smb1|smb2u|smb3|smb2j> --config f [--config f2] --out file.cpp\n"
                                 "       [--coverage f]... [--write-entries f] [--roms dir]\n");
            return 2;
        }
    }
    const GameDesc* gd = nullptr;
    for (const auto& g : kGames)
        if (game == g.key) gd = &g;
    if (!gd || out.empty()) {
        std::fprintf(stderr, "recomp6502: need --game and --out\n");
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
    const smbg::LoadedRom* bios = gd->fds ? set.get(smbg::GameId::FdsBios) : nullptr;
    if (gd->fds && !bios) {
        write_stub(o, gd->key, "FDS BIOS not found");
        std::fprintf(stderr, "recomp6502: FDS BIOS not found - wrote a stub (interpreter fallback)\n");
        return 0;
    }
    if (!rom || rom->data.size() < gd->prg_size) {
        write_stub(o, gd->key, "ROM not found");
        std::fprintf(stderr, "recomp6502: %s ROM not found - wrote a stub (interpreter fallback)\n", gd->key);
        return 0;
    }

    Recompiler rc;
    rc.game = gd;
    if (gd->fds) {
        rc.segs.push_back(Segment{"BIOS", 0xE000, bios->data});
        // Disk side: block 1 (56 bytes), block 2 (2), then per file a header (16) + data.
        const auto& d = rom->data;
        size_t p = 58;
        while (p + 16 <= d.size() && d[p] == 3) {
            std::string name(reinterpret_cast<const char*>(&d[p + 3]), 8);
            const uint16_t load = uint16_t(d[p + 11] | (d[p + 12] << 8));
            const uint16_t size = uint16_t(d[p + 13] | (d[p + 14] << 8));
            const uint8_t type = d[p + 15];
            p += 16;
            if (p >= d.size() || d[p] != 4) break;
            ++p;
            if (p + size > d.size()) break;
            // Program files that land in the RAM adapter's $6000-$DFFF (code may live there).
            if (type == 0 && load >= 0x6000 && load + size <= 0xE000 && size > 1)
                rc.segs.push_back(Segment{name, load, std::vector<uint8_t>(d.begin() + long(p), d.begin() + long(p + size))});
            p += size;
        }
        g_segments = &rc.segs;
        for (const auto& s : rc.segs)
            std::fprintf(stderr, "recomp6502 %s: segment %-8s $%04X-$%04X\n", gd->key, s.name.c_str(), s.base,
                         unsigned(s.base + s.bytes.size() - 1));
        // The game's own NMI/reset/IRQ vectors live in RAM at $DFF6-$DFFF (the BIOS jumps
        // through them), in whichever file covers that area.
        for (size_t s = 1; s < rc.segs.size(); ++s)
            for (uint32_t va = 0xDFF6; va <= 0xDFFE; va += 2)
                if (rc.segs[s].contains(va) && rc.segs[s].contains(va + 1)) {
                    const uint16_t t = uint16_t(rc.segs[s].bytes[va - rc.segs[s].base] |
                                                (rc.segs[s].bytes[va + 1 - rc.segs[s].base] << 8));
                    if (auto k = rc.resolve(make_key(int(s), 0), t)) rc.entries.insert(*k);
                }
    } else {
        rc.prg.assign(rom->data.begin(), rom->data.begin() + gd->prg_size);
    }
    const Key vec_key = *rc.fixed_key(0xFFFA);
    auto vec = [&](uint32_t a) {
        const uint8_t lo = *rc.byte_at(vec_key, a), hi = *rc.byte_at(vec_key, a + 1);
        return rc.fixed_key(uint16_t(lo | (hi << 8)));
    };
    const char* kVecNames[] = {"NMI", "Reset", "IRQ"};
    for (int v = 0; v < 3; ++v)
        if (auto k = vec(0xFFFAu + uint32_t(v) * 2)) {
            rc.entries.insert(*k);
            rc.names[*k] = kVecNames[v];
        }
    for (const auto& c : configs)
        if (fs::exists(c) && !load_config(c, rc)) return 1;
    rc.discover();

    if (!coverage.empty()) {
        std::set<Key> executed;
        for (const auto& c : coverage) {
            auto s = read_coverage(c, rc);
            executed.insert(s.begin(), s.end());
        }
        auto added = rc.add_coverage(executed);
        std::fprintf(stderr, "recomp6502 %s: coverage (%zu executed instructions) added %zu entry points\n", gd->key,
                     executed.size(), added.size());
        if (!write_entries.empty()) {
            std::set<std::string> lines;
            {
                std::ifstream in(write_entries);
                std::string line;
                while (std::getline(in, line))
                    if (line.rfind("entry ", 0) == 0) lines.insert(line);
            }
            for (Key k : added) {
                std::string l = "entry " + hex(key_addr(k), 4);
                if (!gd->fds && gd->fixed[key_window(k)] < 0) l += " $" + hex(key_offset(k), 5);
                lines.insert(l);
            }
            std::ofstream e(write_entries, std::ios::trunc);
            e << "# Entry points found from emulator coverage (code only indirect jumps reach).\n"
                 "# Generated by recomp6502 --write-entries; addresses (and ROM offsets) only.\n";
            for (const auto& l : lines) e << l << "\n";
        }
    }

    rc.write(o);
    return 0;
}
