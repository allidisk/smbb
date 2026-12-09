// Widescreen for Super Mario World (M7). See classic/widescreen.hpp.
//
// The whole level is in work RAM: $7EC800 (Map16 numbers, low bytes) and $7FC800 (high), $1B0
// bytes per screen (27 rows of 16 tiles of 16x16). A Map16 number's four 8x8 tiles (upper left,
// lower left, upper right, lower right; tilemap words) are in bank $0D, at the address in the
// table at $7E0FBE. RAM (SMWDisX names): GameMode $0100, LevelModeSetting flags $5B (bit 0:
// vertical), Layer1XPos $1A, Layer1YPos $1C, LastScreenHoriz $5E, HorizLayer2Setting $1413.
#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <vector>

#include "classic/widescreen.hpp"
#include "runtime/snes/runner.hpp"
#include "snes/capture.hpp"

namespace smbg {
namespace {

constexpr int kHudLines = 37;  // the status bar's rows (the game's IRQ ends it at line $24)

// Tilemap word address of a 64x64-tile layer's tile.
int tilemap_at(const snes::BgRegs& b, int tx, int ty) {
    tx &= b.screen_size & 1 ? 63 : 31;
    ty &= b.screen_size & 2 ? 63 : 31;
    int a = b.screen + (ty & 31) * 32 + (tx & 31);
    if (tx & 32) a += 0x400;
    if (ty & 32) a += b.screen_size == 3 ? 0x800 : 0x400;
    return a & 0x7FFF;
}

// ---- Sprites (SMWDisX names) --------------------------------------------------------------
// SpriteStatus $14C8,X (12 slots; which ones a level's sprites may use depends on
// SpriteMemorySetting $1692), SpriteXPosLow/High $E4/$14E0,X, SpriteLoadStatus $1938,X.
// The game keeps 16-bit positions for nearly everything and OAM x has 9 bits, so things need
// only be let through: what's drawn, and where sprites appear and go. Interactions keep
// looking at the original screen (SpriteOffscreenX $15A0,X is left alone).
// Nothing is remembered from one frame to the next outside the game's own RAM (smoke's screen,
// below, is kept in RAM the game doesn't use), so save states, rewind and run-ahead need nothing
// from here.
constexpr int kExt = 71, kView = 256 + 2 * kExt;  // always the widest view, whatever the window
// GetDrawInfo in banks 1, 2, 3 and one of bank 2's own: CMP #$0180 (A, 16 bits: x on screen + 64).
constexpr uint32_t kDraw[] = {0x01A388, 0x02D39B, 0x03B783, 0x02FCA2};
constexpr uint32_t kSpawnDir = 0x02A802;  // LoadSprFromLevel: LDY $55 (which edge: 0 left, else right)
constexpr uint32_t kSpawn = 0x02A828;     // LoadSprFromLevel: STA $01 (the column to test is A:$00)
constexpr uint32_t kSpawnCmp = 0x02A852;  // CMP $00 (A: a listed sprite's column; Y: its data)
constexpr uint32_t kSweepOn = 0x02A757, kSweepOff = 0x02A75A;  // around the level-load pass
// SubOffscreen in banks 1, 2, 3: CMP SpriteXPosLow,X (A: the bound's low byte), SBC SpriteXPosHigh,X.
constexpr uint32_t kGoneLo[] = {0x01AC64, 0x02D05E, 0x03B890}, kGoneHi[] = {0x01AC6F, 0x02D069, 0x03B89B};
// Extended sprites (fireballs, hammers, ...) share one drawing routine, which also deletes the
// ones off screen: SBC Layer1XPos+1, STA OAMTileXPos,Y, STA OAMTileSize,Y (bit 0: x's 9th bit).
constexpr uint32_t kExtOff = 0x02A1BC, kExtSize = 0x02A20A;
// Boo rings (cluster sprites, CODE_02FA98): the ring goes when its centre is 128 px past the
// screen: CMP #$0200 (A, 16 bits: centre x on screen + 128).
constexpr uint32_t kRingGone = 0x02FAD9;
// The two bullet launchers: SBC Layer1XPos+1 (off screen?), CMP (too near an edge?).
constexpr uint32_t kLaunchOff[] = {0x02B3D4, 0x02B484}, kLaunchEdge[] = {0x02B3E1, 0x02B491};

bool g_sweep = false;                             // the level-load pass is running
int g_gone_hi = 0;                                // between a removal bound's low and high byte
bool g_ext_out = false, g_launch_out = false;     // within one sprite's code
bool g_far = false;                               // this frame's column is the rings' own
int g_dir_was = -1;                               // $55 as it was, while the loader looks right instead

uint8_t& a8() { return reinterpret_cast<uint8_t&>(rt816::cpu_a()); }
uint8_t* W() { return rt816::wram(); }
int layer1_x() { return int16_t(W()[0x1A] | W()[0x1B] << 8); }
bool in_any_level() { return W()[0x0100] == 0x14 && W()[0x0D9B] == 0; }
bool in_level() { return in_any_level() && !(W()[0x5B] & 1); }  // a horizontal one
int view_left() {
    snes::WideView v;
    v.level_x = layer1_x();
    v.level_w = W()[0x5B] & 1 ? 512 : W()[0x5E] * 256;
    return v.view_left(kExt);
}
// Slots the level's ordinary sprites may use that are free (CODE_02A8DD's search).
int free_slots() {
    const uint8_t y = W()[0x1692];
    const int first = rt816::peek(0x02A773u + y), last = int8_t(rt816::peek(0x02A7ACu + y));
    int n = 0;
    for (int i = first; i > last && i >= 0; --i) n += W()[0x14C8 + i] == 0;
    return n;
}
bool code(uint32_t pc, std::initializer_list<uint8_t> bytes) {
    for (uint8_t b : bytes)
        if (rt816::peek(pc++) != b) return false;
    return true;
}
// Does the level's sprite list (a header byte, then 3 bytes each) hold a Boo ring?
bool has_rings() {
    const uint8_t* w = W();
    const uint32_t ce = w[0xCE] | w[0xCF] << 8 | w[0xD0] << 16;
    for (uint32_t a = ce + 1, n = 0; n < 128 && rt816::peek(a) != 0xFF; a += 3, ++n)
        if (rt816::peek(a + 2) == 0xE2 || rt816::peek(a + 2) == 0xE3) return true;
    return false;
}
bool in_view(int x, int before, int after) {
    const int left = view_left();
    return x > left - before && x < left + kView + after;
}

// ---- Small effects ----------------------------------------------------------------------------
// Brick pieces, splashes, smoke, block coins, bouncing blocks, score numbers and some of the
// extended sprites draw themselves by an x on screen in 8 bits: some delete themselves when
// their screen isn't the camera's, some only test the 8 bits (so one out in the extra space was
// drawn a screen off, on the original screen). Each is let through out to the view's edges,
// with the 9th x bit set as its size is stored; one outside the view is hidden.
enum class Fx : uint8_t {
    Hi,     // before SBC camera-x-high (deletes unless 0): made to pass
    Edge,   // before CMP #imm on the 8-bit x (hides past it): passes (in view) or fails (not)
    Store,  // the STA of that 8-bit x: put back as it was
    Size,   // STA OAMTileSize,Y: the 9th x bit
    Score,  // score numbers' right-edge test (CODE_02AE6F): ADC #$00 after PLP, made to give 0
    Smoke,  // the smoke loop (LDA $17C0,X): smoke keeps 8 bits of x; its screen goes in free RAM
};
struct FxSite {
    uint32_t pc;
    Fx kind;
    uint16_t lo, hi;        // the effect's x tables (by X); hi 0: smoke's own, kSmokeHi
    uint16_t cam_lo, cam_hi;  // where the routine's camera x is (layer 1's, or copies of it)
    uint32_t then_store, then_size;  // (Hi, Edge) the Store and Size hooks of the same drawing; (Size) a second one
    uint8_t width;          // 16: drawn as two columns 8 px apart (not when they'd straddle an edge)
};
constexpr uint16_t kSmokeHi = 0x0F5E;  // 4 bytes: smoke's screen + 1 (0: not known). Free RAM.
constexpr uint16_t kNone = 0;
constexpr FxSite kFx[] = {
    // Minor extended sprites (x $1808/$18EA): podoboo trail, Boo stream, splashes, brick pieces.
    {0x028C7C, Fx::Hi, 0x1808, 0x18EA, 0x1A, 0x1B, 0, 0x028CB4, 0},
    {0x028D0D, Fx::Hi, 0x1808, 0x18EA, 0x1A, 0x1B, 0, 0x028D3E, 0},
    {0x028D57, Fx::Hi, 0x1808, 0x18EA, 0x1A, 0x1B, 0, 0, 0},
    {0x028D97, Fx::Edge, 0x1808, 0x18EA, 0x1A, 0x1B, 0x028D9B, 0x028DCC, 0},
    {0x028D9B, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    {0x028F37, Fx::Hi, 0x1808, 0x18EA, 0x1A, 0x1B, 0, 0x028F83, 0},
    {0x028FEB, Fx::Hi, 0x1808, 0x18EA, 0x1A, 0x1B, 0, 0x029029, 0},
    // Extended sprites with routines of their own (x $171F/$1733): volcano lotus fire, cloud
    // coins and Wiggler's flower, lava splashes, bones and baseballs; the puff of smoke.
    {0x029B5F, Fx::Hi, 0x171F, 0x1733, 0x1A, 0x1B, 0, 0x029BA2, 0},
    {0x029D0C, Fx::Hi, 0x171F, 0x1733, 0x1A, 0x1B, 0, 0x029D41, 0},
    {0x029EAB, Fx::Hi, 0x171F, 0x1733, 0x1A, 0x1B, 0, 0x029EDF, 0},
    {0x02A27C, Fx::Hi, 0x171F, 0x1733, 0x1A, 0x1B, 0, 0x02A2BB, 0},
    {0x02A372, Fx::Edge, 0x171F, 0x1733, 0x1A, 0x1B, 0x02A376, 0x02A3A7, 0},
    {0x02A376, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    // Bouncing blocks (x $16A5/$16AD; camera copies $03/$05).
    {0x029229, Fx::Hi, 0x16A5, 0x16AD, 0x03, 0x05, 0, 0x02925E, 0},
    // Coins out of blocks (x $17E0/$17EC; camera $03 and, for layer 1, $1B).
    {0x029A2F, Fx::Edge, 0x17E0, 0x17EC, 0x03, 0x1B, 0x029A33, 0x029A60, 0},
    {0x029A33, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    // Score numbers (x $16ED/$16F3; camera copies $04/$05), two tiles side by side.
    {0x02AE7F, Fx::Score, 0x16ED, 0x16F3, 0x04, 0x05, 0, 0, 16},
    {0x02AE8B, Fx::Hi, 0x16ED, 0x16F3, 0x04, 0x05, 0, 0x02AEEE, 16},
    // Smoke (x $17C8 and kSmokeHi): puffs and the contact star (two columns).
    {0x0296C0, Fx::Smoke, 0, 0, 0, 0, 0, 0, 0},
    {0x02970A, Fx::Edge, 0x17C8, kNone, 0x1A, 0x1B, 0x02970E, 0x029746, 0},
    {0x02970E, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    {0x029753, Fx::Edge, 0x17C8, kNone, 0x1A, 0x1B, 0x029757, 0x02978F, 0},
    {0x029757, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    {0x0297BA, Fx::Edge, 0x17C8, kNone, 0x1A, 0x1B, 0x0297BE, 0x02982B, 16},
    {0x0297BE, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    {0x029840, Fx::Edge, 0x17C8, kNone, 0x1A, 0x1B, 0x029844, 0x0298B1, 16},  // (boss rooms)
    {0x029844, Fx::Store, 0, 0, 0, 0, 0, 0, 0},
    // The size stores.
    {0x028CB4, Fx::Size}, {0x028D3E, Fx::Size}, {0x028DCC, Fx::Size}, {0x028F83, Fx::Size}, {0x029029, Fx::Size},
    {0x029BA2, Fx::Size}, {0x029D41, Fx::Size}, {0x029EDF, Fx::Size}, {0x02A2BB, Fx::Size}, {0x02A3A7, Fx::Size},
    {0x02925E, Fx::Size}, {0x029A60, Fx::Size, 0, 0, 0, 0, 0, 0x029AA0}, {0x029AA0, Fx::Size}, {0x02AEEE, Fx::Size}, {0x029746, Fx::Size}, {0x02978F, Fx::Size},
    {0x0298B1, Fx::Size}, {0x02982B, Fx::Size},
};
// The instruction each kind is hooked on, to check the code is the expected one.
bool fx_code(const FxSite& s) {
    const uint8_t op = rt816::peek(s.pc);
    switch (s.kind) {
        case Fx::Hi: return op == 0xE5 && rt816::peek(s.pc + 1) == s.cam_hi;    // SBC dp
        case Fx::Edge: return op == 0xC9;                                       // CMP #imm
        case Fx::Store: return op == 0x99 || op == 0x85;                        // STA a,Y / dp
        case Fx::Size: return op == 0x99 && (rt816::peek(s.pc + 2) == 0x04);    // STA $04xx,Y
        case Fx::Score: return op == 0x69 && rt816::peek(s.pc + 1) == 0x00;     // ADC #$00
        case Fx::Smoke: return op == 0xBD && rt816::peek(s.pc + 1) == 0xC0 && rt816::peek(s.pc + 2) == 0x17;
    }
    return false;
}
uint32_t g_fx_store = 0, g_fx_size = 0;  // within one effect's drawing: hooks still to act
uint8_t g_fx_a = 0;                       // the 8-bit x, while an edge test is made to pass
// A smoke's screen, when it's first seen: of the places its 8 bits allow in or near the view,
// the one nearest to something that makes smoke (Mario, a sprite, an extended sprite); a tie
// goes to the original screen.
int smoke_screen(int lo) {
    const uint8_t* w = W();
    const int left = view_left(), l1 = layer1_x();
    std::vector<int> near{w[0x94] | w[0x95] << 8};
    for (int i = 0; i < 12; ++i)
        if (w[0x14C8 + i]) near.push_back(w[0xE4 + i] | w[0x14E0 + i] << 8);
    for (int i = 0; i < 10; ++i)
        if (w[0x170B + i]) near.push_back(w[0x171F + i] | w[0x1733 + i] << 8);
    int best = (l1 + uint8_t(lo - w[0x1A])) >> 8, best_d = 1 << 30;
    for (int k = 0; k < 0x20; ++k) {
        const int p = k << 8 | lo;
        if (p < left - 32 || p >= left + kView + 32) continue;
        int d = 1 << 30;
        for (int q : near) d = std::min(d, std::abs(q - p));
        const bool own = p >= l1 && p < l1 + 256;
        if (d < best_d || (d == best_d && own)) best = k, best_d = d;
    }
    return best;
}
// Returns true if pc is one of the effects' hooks.
bool fx_hook(uint32_t pc) {
    const FxSite* s = nullptr;
    for (const FxSite& f : kFx)
        if (f.pc == pc) s = &f;
    if (!s) return false;
    uint8_t* w = W();
    const int x = rt816::cpu_x() & 0xFF;
    if (!fx_code(*s) || !in_any_level()) {
        g_fx_store = g_fx_size = 0;
        return true;
    }
    switch (s->kind) {
        case Fx::Store:
            if (g_fx_store == pc) a8() = g_fx_a;
            g_fx_store = 0;
            return true;
        case Fx::Size:
            if (g_fx_size == pc) a8() |= 1, g_fx_size = s->then_size;  // (a coin is drawn twice)
            else g_fx_size = 0;
            return true;
        case Fx::Smoke:
            if (x < 4) {
                if (!w[0x17C0 + x]) w[kSmokeHi + x] = 0;
                else if (!w[kSmokeHi + x]) w[kSmokeHi + x] = uint8_t(smoke_screen(w[0x17C8 + x]) + 1);
            }
            return true;
        default: break;
    }
    g_fx_store = g_fx_size = 0;
    // Where it is, against the camera this code uses (only layer 1's is moved for the view).
    const int cam = w[s->cam_lo] | w[s->cam_hi] << 8;
    if (cam != (w[0x1A] | w[0x1B] << 8)) return true;
    int hi;
    if (s->hi != kNone) hi = w[s->hi + x];
    else if (x < 4 && w[kSmokeHi + x]) hi = w[kSmokeHi + x] - 1;
    else return true;  // (smoke not seen yet: the game's own way)
    const int pos = w[s->lo + x] | hi << 8, rel = pos - cam;
    if (rel >= 0 && rel < 256) return true;  // on the original screen: as it was
    const int left = view_left();
    const bool shown = pos > left - 16 && pos < left + kView && !(rel < 0 && rel > -s->width);
    switch (s->kind) {
        case Fx::Hi:
            if (!shown) return true;  // (deleted, as before)
            a8() = uint8_t(w[s->cam_hi] + (w[s->lo + x] >= w[s->cam_lo] ? 0 : 1));
            g_fx_size = s->then_size;
            return true;
        case Fx::Edge:
            if (!shown) {
                a8() = 0xFF;  // hidden (it was drawn a screen off)
                return true;
            }
            g_fx_a = a8();
            a8() = 0;
            g_fx_store = s->then_store, g_fx_size = s->then_size;
            return true;
        case Fx::Score:
            // A = 0 - (carry of x + 12): the sum is 0, "on this screen".
            if (shown) a8() = w[s->lo + x] + 12 > 255 ? 0xFF : 0;
            return true;
        default: return true;
    }
}

void hook(void*, uint32_t pc) {
    if (fx_hook(pc)) return;
    uint8_t* w = W();
    const int x = rt816::cpu_x() & 0xFF;
    for (uint32_t d : kDraw)
        if (pc == d) {
            if (!code(pc, {0xC9, 0x80, 0x01}) || !in_any_level()) return;
            const int rel = int16_t(rt816::cpu_a()) - 64;
            if (rel >= -64 - 160 && rel < 256 + 160) rt816::cpu_a() = 0x100;  // "near enough to draw"
            return;
        }
    for (int k = 0; k < 3; ++k) {
        if (pc == kGoneLo[k]) {
            g_gone_hi = 0;
            if (!code(pc, {0xD5, 0xE4, 0x08}) || !in_level() || free_slots() == 0) return;
            const int left = view_left(), l1 = layer1_x();
            const int by = (w[0x01] & 1) == 0 ? left + kView - (l1 + 256) : left - l1;  // right or left bound
            const int v = (w[0x00] & 1) * 256 + a8() + by;
            a8() = uint8_t(v);
            w[0x00] = uint8_t((w[0x00] & ~1) | ((v & 0x1FF) >= 256));
            g_gone_hi = (v - (v & 0x1FF)) / 256;
            return;
        }
        if (pc == kGoneHi[k]) {
            if (code(pc, {0xFD, 0xE0, 0x14})) a8() = uint8_t(a8() + g_gone_hi);
            g_gone_hi = 0;
            return;
        }
    }
    for (int k = 0; k < 2; ++k) {
        if (pc == kLaunchOff[k]) {
            g_launch_out = false;
            if (!code(pc, {0xE5, 0x1B, 0xD0}) || !in_level() || w[0x143E]) return;  // (auto-scroll: the original's rule)
            const int at = w[0x179B + x] | w[0x17A3 + x] << 8, rel = at - layer1_x();
            if ((rel < 0 || rel >= 256) && in_view(at, 8, -8) && std::abs(at - (w[0x94] | w[0x95] << 8)) < 200) {
                a8() = uint8_t(w[0x1B] + (w[0x179B + x] >= w[0x1A] ? 0 : 1));  // "on this screen"
                g_launch_out = true;
            }
            return;
        }
        if (pc == kLaunchEdge[k]) {
            if (g_launch_out) a8() = 0x80;
            g_launch_out = false;
            return;
        }
    }
    switch (pc) {
        case kSweepOn: g_sweep = true; break;
        case kSweepOff: g_sweep = false; break;
        case kSpawnDir:
            // Before the camera has moved at a level's start, the game looks left, outside the
            // level, and skips the column: on the frames the view's edge is tested, it looks right.
            g_dir_was = -1;
            if (g_sweep || !code(pc, {0xA4, 0x55}) || !in_level() || w[0x55] != 0) break;
            if ((w[0x13] >> 1) % 3 == 0 || free_slots() < 2 || view_left() - 48 >= 0) break;
            g_dir_was = 0;
            w[0x55] = 2;
            break;
        case kSpawn: {
            // The game tests one column of the level's sprite list at a time, at the edge of the
            // screen the camera moves toward; most of the time the view's edge is tested instead,
            // while a slot stays spare. (The level-load pass already covers the widest view.)
            if (g_dir_was >= 0) w[0x55] = uint8_t(g_dir_was);
            g_dir_was = -1;
            g_far = false;
            if (g_sweep || !code(pc, {0x85, 0x01, 0xA2, 0x00}) || !in_level()) break;
            if ((w[0x13] >> 1) % 3 == 0 || free_slots() < 2) break;
            const int left = view_left();
            // In levels with Boo rings, every third frame a column further out, for the rings
            // only: their Boos go round 80 px from the centre.
            g_far = (w[0x13] >> 1) % 3 == 2 && has_rings();
            // (Before the camera has moved at a level's start, the left is outside the level.)
            const bool to_left = w[0x55] == 0 && left - (g_far ? 112 : 48) >= 0;
            const int col = g_far ? (to_left ? (left - 112) & ~15 : (left + kView + 112) & ~15)
                                  : (to_left ? (left - 48) & ~15 : (left + kView + 32) & ~15);
            if (col < 0) {
                g_far = false;
                break;
            }
            w[0x00] = uint8_t(col);
            a8() = uint8_t(col >> 8);
            break;
        }
        case kSpawnCmp: {
            // Ids from $C9 (launchers, generators, scroll commands) keep the game's own timing,
            // Boo rings ($E2, $E3) aside. The far column is for the rings alone.
            if (g_sweep || !code(pc, {0xC5, 0x00, 0xD0}) || !in_level()) break;
            const uint32_t ce = w[0xCE] | w[0xCF] << 8 | w[0xD0] << 16;
            const uint8_t id = rt816::peek(ce + (rt816::cpu_y() & 0xFF) + 1);
            const bool ring = id == 0xE2 || id == 0xE3;
            if (g_far) {
                if (!ring) a8() = uint8_t(w[0x00] ^ 0x10);  // not here
                break;
            }
            const int dir = w[0x55] <= 2 ? w[0x55] : 2;
            const int own = (layer1_x() + int16_t(rt816::peek(0x02A7F6u + uint32_t(dir)) | rt816::peek(0x02A7F9u + uint32_t(dir)) << 8)) & ~15;
            if ((w[0x00] | w[0x01] << 8) == (own & 0xFFFF)) break;
            if (id >= 0xC9 && !ring) a8() = uint8_t(w[0x00] ^ 0x10);  // not here
            break;
        }
        case kExtOff: {
            g_ext_out = false;
            if (!code(pc, {0xE5, 0x1B, 0xD0}) || !in_any_level()) break;
            const int at = int16_t(w[0x171F + x] | w[0x1733 + x] << 8), rel = at - layer1_x();
            if ((rel < 0 || rel >= 256) && in_view(at, 16, 8)) {
                a8() = uint8_t(w[0x1B] + (w[0x171F + x] >= w[0x1A] ? 0 : 1));
                g_ext_out = true;
            }
            break;
        }
        case kRingGone: {
            // 128 px past the view instead (its Boos are 80 px from the centre).
            // (Also while the level fades in, when the level-load pass brings it.)
            if (!code(pc, {0xC9, 0x00, 0x02}) || w[0x0100] < 0x11 || w[0x0100] > 0x14 || w[0x0D9B] || (w[0x5B] & 1)) break;
            const int centre = int16_t(rt816::cpu_a()) - 128 + layer1_x(), left = view_left();
            rt816::cpu_a() = centre >= left - 128 && centre < left + kView + 128 ? 0 : 0x200;
            break;
        }
        case kExtSize:
            if (g_ext_out && code(pc, {0x99, 0x20, 0x04})) a8() |= 1;
            g_ext_out = false;
            break;
        default: break;
    }
}

}  // namespace

void smw_set_widescreen(bool on) {
    g_sweep = g_ext_out = g_launch_out = g_far = false;
    g_dir_was = -1;
    g_gone_hi = 0;
    g_fx_store = g_fx_size = 0;
    std::vector<uint32_t> pcs{kSpawnDir, kSpawn, kSpawnCmp, kSweepOn, kSweepOff, kExtOff, kExtSize, kRingGone};
    for (uint32_t a : kDraw) pcs.push_back(a);
    for (const FxSite& f : kFx) pcs.push_back(f.pc);
    for (int k = 0; k < 3; ++k) pcs.push_back(kGoneLo[k]), pcs.push_back(kGoneHi[k]);
    for (int k = 0; k < 2; ++k) pcs.push_back(kLaunchOff[k]), pcs.push_back(kLaunchEdge[k]);
    rt816::set_wide_hooks(on ? pcs : std::vector<uint32_t>{}, on ? &hook : nullptr);
}

void smw_wide_fill(snes::FrameCapture& c) {
    snes::WideView& v = c.wide;
    v = {};
    v.pillars = true;
    const uint8_t* w = rt816::wram();
    auto w16 = [&](int a) { return w[a] | w[a + 1] << 8; };
    const auto& L = c.lines[120];
    const auto& b1 = L.bg[0];
    if (c.vram.size() < 0x8000) return;
    // Framed screens: the title and file select; the overworld (and fading in or out of it).
    // (From "Nintendo presents" on: their edges are black, or the title's frame.)
    if (w[0x0100] <= 0x0A) v.sides = 3;
    if (w[0x0100] >= 0x0C && w[0x0100] <= 0x0F) v.sides = 4;
    if (w[0x0100] < 0x10 || w[0x0100] > 0x14) return;
    // Boss rooms (mode 7 in the middle): the ceiling, bridge and lava go on by themselves.
    if (w[0x0100] == 0x14 && w[0x0D9B] != 0 && L.bg_mode == 7) {
        v.sides = w[0x0D9B] == 0xC1 ? 5 : 2;  // (Bowser's: the roof goes on)
        v.hud_lines = kHudLines;
        return;
    }
    // A level in mode 1 with a 512x512 layer 1, on screen.
    if (L.bg_mode != 1 || L.raw || b1.screen_size != 3 || b1.tile_size != 0) return;
    if (w[0x5B] & 1) {
        // Vertical levels are two screens wide, all of it in the tilemap.
        if (w[0x0100] != 0x14) return;
        const int ram_x = int16_t(w16(0x1A));
        v.level_x = ram_x + int16_t(uint16_t(b1.hofs) - uint16_t(ram_x));
        if (v.level_x < 0 || v.level_x > 256) return;
        v.level_w = 512;
        v.rate2 = w[0x1413] == 0 ? 0.0f : w[0x1413] == 1 ? 1.0f : w[0x1413] == 2 ? 0.5f : 1.0f / 32;
        v.hud_lines = kHudLines;
        v.valid = true;
        v.pillars = false;
        return;
    }
    const int screens = w[0x5E];
    if (screens < 1 || screens > 0x20) return;
    // The PPU's scroll as it was drawn (work RAM may already be a frame ahead).
    const int ram_x = int16_t(w16(0x1A));
    v.level_x = ram_x + int16_t(uint16_t(b1.hofs) - uint16_t(ram_x));
    if (std::abs(v.level_x - ram_x) > 32 || v.level_x < 0) return;
    v.level_w = screens * 256;
    // Castle candles (cluster sprites 0-3 of kind 5): their flames are in OAM 124-127, placed by
    // layer 2 in 8 bits (CODE_02FA16), 64 px apart; they go on to the view's edges.
    if (w[0x1892] == 5 && w[0x1893] == 5 && w[0x1894] == 5 && w[0x1895] == 5) v.l2_sprites_first = 124, v.l2_sprites_last = 127;
    const int top = b1.vofs;  // level y of the picture's first row (line 1 shows row vofs + 1)

    auto level_word = [&](int tx, int ty, int* word) {  // 8x8 tile coordinates in the level
        const int col = tx >> 1, row = ty >> 1;
        if (col < 0 || row < 0 || row >= 27 || (col >> 4) >= screens) return false;
        const int at = (col >> 4) * 0x1B0 + row * 16 + (col & 15);
        if (at >= 0x3800) return false;
        const int num = (w[0xC800 + at] | w[0x1C800 + at] << 8) & 0x3FFF;
        if (num >= 0x200) return false;
        uint32_t def = 0x0D0000u | uint32_t(w16(0x0FBE + num * 2));
        // Pipes ($133-$13A) are coloured by screen: as it draws each column, the game points
        // them at one of four sets (MAP16AppTable $058776, by the column's screen; CODE_05877E).
        if (num >= 0x133 && num <= 0x13A) {
            const uint32_t set = 0x058776u + uint32_t((col >> 3) & 6);
            def = 0x0D0000u | uint32_t((rt816::peek(set) | rt816::peek(set + 1) << 8) + (num - 0x133) * 8);
        }
        const uint32_t q = uint32_t((tx & 1) * 4 + (ty & 1) * 2);
        *word = rt816::peek(def + q) | rt816::peek(def + q + 1) << 8;
        return true;
    };
    // Check the level against the game's own tilemap, well inside the screen.
    const int x8 = v.level_x >> 3, y8 = top >> 3;
    int seen = 0, same = 0;
    for (int tx = x8 + 2; tx < x8 + 30; tx += 1)
        for (int ty = y8 + 6; ty < y8 + 27; ++ty) {
            int word = 0;
            if (!level_word(tx, ty, &word)) continue;
            ++seen;
            same += c.vram[size_t(tilemap_at(b1, tx, ty))] == word;
        }
    if (seen < 200 || same * 10 < seen * 7) return;
    // The level around the screen, into the captured tilemap (the view is under 512 px, so
    // nothing in it overlaps). The screen itself keeps the game's own tiles.
    for (int tx = x8 - 22; tx <= x8 + 32 + 22; ++tx) {
        if (tx >= x8 + 1 && tx <= x8 + 31) continue;
        if (tx < 0 || tx * 8 >= v.level_w) continue;
        // (Two columns 64 apart share a place: the one inside the widest view counts.)
        const int left = v.view_left(71);
        if (tx * 8 < left - 16 || tx * 8 > left + 398 + 16) continue;
        for (int ty = 0; ty < 54; ++ty) {
            int word = 0;
            if (level_word(tx, ty, &word)) c.vram[size_t(tilemap_at(b1, tx, ty))] = uint16_t(word);
        }
    }
    if (screens == 1) {
        // A one-screen room: what touches its edges (the ground, a hill) goes on to the sides,
        // mirrored, up to where it ends; anything standing apart doesn't. Layer 2 runs on behind.
        int blank = 0;
        (void)level_word(0, 0, &blank);  // (the sky's tile, in every such room)
        for (int ty = 0; ty < 54; ++ty)
            for (int side = 0; side < 2; ++side) {
                bool on = true;
                for (int k = 0; k < 12; ++k) {
                    int word = 0;
                    on = on && level_word(side ? 31 - k : k, ty, &word) && word != blank;
                    const int tx = side ? 32 + k : -1 - k;
                    c.vram[size_t(tilemap_at(b1, tx, ty))] = uint16_t(on ? word ^ 0x4000 : blank);  // (bit 14: mirrored)
                }
            }
        v.sides = 1;
    }
    // Layer 2's speed against layer 1's: none, the same, half, or nearly still.
    switch (w[0x1413]) {
        case 0: v.rate2 = 0; break;
        case 1: v.rate2 = 1; break;
        case 2: v.rate2 = 0.5f; break;
        default: v.rate2 = 1.0f / 32; break;
    }
    v.hud_lines = kHudLines;
    v.walls = w[0x143E] != 0 && w[0x1411] == 0;  // the camera scrolls by itself, not with Mario
    v.valid = true;
    v.pillars = false;
}

// SMW's spotlight (SpotlightSize $1433, a circle's radius; the game draws it with window 1, a
// line at a time): closing on Mario at the goal (from $F0, 4 px a frame, centred as CODE_00CA6D
// does) and opening on the title (GM06, to 4 * 59). The keyhole's shape stays the game's own.
void smw_iris_fill(snes::FrameCapture& c) {
    c.iris = {};
    const uint8_t* w = rt816::wram();
    const int mode = w[0x0100], size = w[0x1433];
    if (mode == 0x14 && w[0x1434] == 0 && w[0x41] == 0x33 && (size || w[0x1493])) {
        c.iris.phase = size ? 1 : 2;
        c.iris.t = 1.0f - float(size) / 240.0f;
        c.iris.x = int16_t(uint8_t(w[0x7E] + 8));
        c.iris.y = int16_t(uint8_t(w[0x80] + (w[0x19] ? 0x10 : 0x18)));
    } else if (mode == 0x06 || (mode == 0x05 && w[0x41] == 0x33)) {
        // (Mode 5 fades the title in with the window shut, size 0: the iris is closed too.)
        c.iris.phase = 3;
        c.iris.t = 1.0f - float(size) / 236.0f;
        c.iris.x = 128, c.iris.y = 112;
    } else {
        return;
    }
    if (c.iris.t < 0) c.iris.t = 0;
    // The game's window covers the whole screen instead (nothing masked).
    for (auto& L : c.lines) L.w1_left = 0, L.w1_right = 255;
}

}  // namespace smbg
