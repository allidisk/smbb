#include "classic/widescreen.hpp"


#include <algorithm>
#include <cstdlib>
#include <array>
#include <map>

#include "nes/compositor.hpp"

namespace smbg {
namespace {

using nes::Nes;

bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}
int16_t s8(int v) { return int16_t(int8_t(uint8_t(v))); }
void add16(uint8_t* ram, uint16_t hi, uint16_t lo, int d) {
    const int v = ram[hi] * 256 + ram[lo] + d;
    ram[hi] = uint8_t(v >> 8);
    ram[lo] = uint8_t(v);
}

// ---- The sprite buffer, for any game -----------------------------------------------------
// The game writes sprites into its buffer (a RAM page) with 8-bit screen x. Each x written is
// matched to the object being drawn: the game computes every object's position relative to
// the screen just before drawing it, so the layer records those (in full, 16-bit) and places
// each sprite by the latest one whose 8-bit position is within a sprite or two of it.

void note_relative(Nes& n, int slot, int rel16, uint8_t rel8) {
    auto& s = n.ppu().wide_scratch;
    slot &= 7;
    s.rel16[size_t(slot)] = int16_t(std::clamp(rel16, -30000, 30000));
    s.rel8[size_t(slot)] = rel8;
    s.rel_set |= uint8_t(1 << slot);
    s.rel_last = uint8_t(slot);
}

void buffer_write(Nes& n, uint16_t addr, uint8_t v) {
    auto& s = n.ppu().wide_scratch;
    const int i = (addr >> 2) & 63;
    // A memory clear (a run of one value through the page) draws nothing: plain positions.
    const bool clearing = v == s.last_v && (addr == s.last_addr + 1 || addr + 1 == s.last_addr);
    s.last_addr = addr;
    s.last_v = v;
    if (clearing) {
        if ((addr & 3) == 3) s.x[size_t(i)] = v;
        return;
    }
    switch (addr & 3) {
        case 0:  // y
            if (v < 0xF0) {
                s.drawn_y[size_t(i)] = v;
                s.drawn |= uint64_t(1) << i;
            }
            break;
        case 3: {  // x: the latest object first, then any other this frame
            int best = -1;
            int16_t wide = v;
            auto fits = [&](int slot) {
                if (!(s.rel_set & (1 << slot))) return false;
                const int d = s8(v - s.rel8[size_t(slot)]);
                if (d < -16 || d > 40) return false;
                best = slot;
                wide = int16_t(s.rel16[size_t(slot)] + d);
                return true;
            };
            if (!fits(s.rel_last))
                for (int k = 0; k < 8 && !fits(k); ++k) {
                }
            (void)best;
            s.x[size_t(i)] = wide;
            break;
        }
        default: break;
    }
}

// Just before the game's sprite DMA: the buffer as it will be shown. Sprites the game hid
// (y moved to $F0+) that it had drawn this frame at a wide x outside the original screen
// were hidden for being past its edge: they show in the extension.
void buffer_done(Nes& n, uint16_t page, int area_start, uint16_t start_terrain, int wall_left, uint8_t hud_top,
                 bool unhide = true, int wall_right = nes::WideInfo::kNone) {
    auto& s = n.ppu().wide_scratch;
    nes::WideInfo& w = n.ppu().wide;
    w.valid = true;
    const uint8_t* buf = n.ram() + (page & 0x7FF);
    for (int i = 0; i < 64; ++i) {
        const int x = s.x[size_t(i)];
        uint8_t y = buf[i * 4];
        const bool drawn = (s.drawn >> i) & 1;
        if (unhide && y >= 0xF0 && drawn && (x < 0 || x > 248)) y = s.drawn_y[size_t(i)];
        w.x[size_t(i)] = int16_t(x);
        w.y[size_t(i)] = y;
    }
    w.area_start = int16_t(std::clamp(area_start, -32768, 32767));
    w.start_terrain = start_terrain;
    w.wall_left = int16_t(std::clamp(wall_left, -32768, 32767));
    w.wall_right = int16_t(std::clamp(wall_right, -32768, 32767));
    w.hud_top = hud_top;
    s.drawn = 0;
    s.rel_set = 0;
}

// ---- Super Mario Bros. and the Lost Levels (doppelganger's SMBDIS.ASM names) ---------------------------------
// RAM: ScreenLeft_PageLoc $071A, ScreenRight_PageLoc $071B, ScreenLeft_X_Pos $071C,
// ScreenRight_X_Pos $071D; SprObject_PageLoc $6D,X and SprObject_X_Position $86,X (enemies
// at $6E/$87); the sprite buffer is $0200.
namespace smb1 {
// The Lost Levels is the same engine (its SM2MAIN file, loaded at $6000), with the same RAM.
struct Sites {
    uint16_t rel_pos;         // GetObjRelativePosition: STA SprObject_Rel_XPos,Y (A: 8-bit x on screen)
    uint16_t dma;             // NonMaskableInterrupt: STA SPR_DMA
    // CheckRightBounds' spawn test, with $06/$07 = right edge + 48 and Y on the enemy's data:
    // LDA $07 / CMP Enemy_X_Position,X / LDA $06 / SBC Enemy_PageLoc,X / BCC (not yet).
    uint16_t spawn_test, spawn_test_end;
    uint16_t group_right;     // enemy groups (Goombas/Koopas $37-$3E): after $02/$03 = right edge
    uint16_t flame_right;     // Bowser's flames from off screen: JMP after placing at right edge + 32
    uint16_t flame_jmp;       // ... its target
    uint16_t despawn;         // OffscreenBoundaryCheck, after $00/$01 = left - 72, $02/$03 = right + 72
    // FireballObjCore: LDA FBall_OffscreenBits / AND #$CC / BNE (erase). X: the fireball (0-1);
    // its bounding box is already worked out (at BoundingBox_UL_XPos $04AC + X*4 + $1C).
    uint16_t fireball;
};
constexpr Sites kSmb1{0xF17C, 0x80B3, 0xC1CB, 0xC1D3, 0xC746, 0xC5E9, 0xC61F, 0xD6A8, 0xB6E1};
constexpr Sites kSmb2j{0xBE61, 0x60E7, 0x8DA8, 0x8DB0, 0x9357, 0x91FA, 0x9230, 0xA2E6, 0x824D};

// The Lost Levels' wind (SM2DATA2 and SM2DATA4): STA Sprite_X_Position,Y of a leaf (12 of them,
// screen x 0-255 only, blown round and round).
constexpr uint16_t kLeafX = 0xC575;

int screen_left(const uint8_t* ram) { return ram[0x071A] * 256 + ram[0x071C]; }

// How much further out things appear and go. SMB1 has its level loaded (collision and
// tiles) about 96-128 px past each edge of the screen, so nothing may go past that:
//  - enemies and lifts appear at right edge + 80 (originally + 48);
//  - enemy groups (2-3 Goombas or Koopas in a row, 24 px apart) start at right edge + 40,
//    so the last one is at + 88. On a 16:9 screen the first can show at the far right edge;
//  - enemies go at 120 px past either edge (originally 72): within the loaded level.
int env_margin(const char* name, int def) {  // (testing) try other distances
    const char* v = std::getenv(name);
    return v ? std::atoi(v) : def;
}
const int kSpawnMargin = env_margin("SMBG_WIDE_SPAWN", 32), kGroupMargin = env_margin("SMBG_WIDE_GROUP", 40),
          kDespawnMargin = env_margin("SMBG_WIDE_DESPAWN", 48);
const bool kSpecialToo = env_margin("SMBG_WIDE_SPECIAL", 0) != 0;  // (testing) special objects early as well
bool ram_spawn_moved(Nes& n) { return n.ppu().wide_scratch.spawn_moved != 0; }

// SMB1 has 5 enemy slots, and anything that finds none free while it's near the right edge is
// skipped for good. Enemies that appear early and leave late hold slots longer: in 1-2 that
// kept out the warp zone object ($34), which releases the scroll stop. So the wider distances
// only apply while a slot stays spare; otherwise the game's own apply.
const bool kReserve = env_margin("SMBG_WIDE_RESERVE", 1) != 0;  // (testing)
int free_slots(const uint8_t* ram) {
    int n = 0;
    for (int i = 0; i < 5; ++i) n += ram[0x0F + i] == 0;
    return n;
}

template <const Sites& S>
void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    if (pc == S.rel_pos && code_is(n, pc, {0x99, 0xAD, 0x03})) {
        const int obj = ram[0x6D + cpu.x] * 256 + ram[0x86 + cpu.x];
        note_relative(n, cpu.y, obj - screen_left(ram), cpu.a);
    } else if (pc == kLeafX && code_is(n, uint16_t(pc - 3), {0xBD, 0x38, 0xC5, 0x99, 0x03, 0x02})) {
        n.ppu().wide_scratch.hud_next = 1;  // (this write is a leaf's)
    } else if (pc == S.dma && code_is(n, pc, {0x8D, 0x14, 0x40})) {
        // The area starts at x 0 (left of it: its first column repeats). In play the screen never
        // scrolls back, so Mario can't go left of it (dimmed). The status bar is lines 0-31.
        const int left = screen_left(ram);
        const bool playing = ram[0x0770] == 1;  // OperMode: 0 title, 1 game, 2 ending, 3 game over
        // The area's first column of terrain: Block_Buffer_1 ($0500, 16 columns by 13 rows of
        // 16 px from line 32; scenery isn't in it). Still there while the start is in view.
        uint16_t terrain = 0;
        for (int r = 0; r < 13; ++r)
            if (ram[0x0500 + r * 16]) terrain |= uint16_t(1 << (r + 2));
        buffer_done(n, uint16_t(cpu.a << 8), -left, terrain, playing ? 0 : nes::WideInfo::kNone, 32);
    } else if ((pc == S.spawn_test && code_is(n, pc, {0xA5, 0x07, 0xD5, 0x87})) ||
               (pc == S.spawn_test_end && code_is(n, pc, {0x90}) && ram_spawn_moved(n))) {
        // Enemies and lifts appear 32 px further out (80 past the original edge, past the
        // wide picture's 71): still inside the level the game has loaded (its collision
        // reaches ~96 px past the edge; further out they'd fall into unloaded walls). The
        // special objects (flags, springs, cannons, warp zone, Toad, ...: ids $30-$36, $3F+)
        // appear where they always did (nothing about them needs to be seen early).
        if (pc == S.spawn_test) {
            const uint16_t data = uint16_t(ram[0xE9] | ram[0xEA] << 8);
            const uint8_t id = n.mapper()->cpu_read(uint16_t(data + cpu.y + 1), 0) & 0x3F;
            const bool group = id >= 0x37 && id <= 0x3E;  // 2-3 enemies at once
            const bool room = !kReserve || free_slots(ram) >= (group ? 4 : 2);
            if (kSpecialToo || (room && (id < 0x30 || group))) {
                add16(ram, 0x06, 0x07, kSpawnMargin);
                n.ppu().wide_scratch.spawn_moved = 1;
            }
        } else {
            add16(ram, 0x06, 0x07, -kSpawnMargin);  // as the game left it
            n.ppu().wide_scratch.spawn_moved = 0;
        }
    } else if (pc == S.group_right && code_is(n, pc, {0xA0, 0x02})) {
        add16(ram, 0x02, 0x03, kGroupMargin);
    } else if (pc == S.flame_right && code_is(n, pc, {0x4C, uint8_t(S.flame_jmp), uint8_t(S.flame_jmp >> 8)})) {
        add16(ram, uint16_t(0x6E + cpu.x), uint16_t(0x87 + cpu.x), kWideMargin);
    } else if (pc == S.despawn && code_is(n, pc, {0xB5, 0x87})) {
        if (!kReserve || free_slots(ram) > 0) {
            add16(ram, 0x00, 0x01, -kDespawnMargin);
            add16(ram, 0x02, 0x03, kDespawnMargin);
        }
    } else if (pc == S.fireball && code_is(n, pc, {0xAD, 0xD2, 0x03, 0x29, 0xCC}) && cpu.x < 2) {
        // A fireball reaching the original edge can't hit anything from there on (enemies past
        // it count as offscreen to the game), so it bursts there, as if that were its range:
        // the game's own explosion (Fireball_State bit 7) instead of just disappearing. (A
        // fireball already bursting doesn't come through here.)
        const int x = cpu.x;
        const int rel = ram[0x74 + x] * 256 + ram[0x8D + x] - screen_left(ram);
        const bool on_screen_y = ram[0xBC + x] == 1 && ram[0xD5 + x] < 0xE8;
        if ((ram[0x03D2] & 0xCC) && on_screen_y && rel > -24 && rel < 280) {
            ram[0x03D2] = 0;
            ram[0x24 + x] = 0x80;
        }
    }
}
std::vector<uint16_t> pcs(const Sites& s) {
    return {s.rel_pos, s.dma, s.spawn_test, s.spawn_test_end, s.group_right, s.flame_right, s.despawn, s.fireball, kLeafX};
}

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    auto& s = n.ppu().wide_scratch;
    buffer_write(n, addr, v);
    if ((addr & 3) == 3 && s.hud_next) {  // leaves: spread over the whole picture
        s.hud_next = 0;
        s.x[size_t((addr >> 2) & 63)] = int16_t(v * (256 + 2 * kWideMargin) / 256 - kWideMargin);
    }
}
}  // namespace smb1

// ---- Super Mario Bros. 3 -----------------------------------------------------------------
// The level is in cartridge RAM: $6000, $1B0 bytes per screen (27 rows of 16 tiles of 16x16).
// A tile's palette is its top 2 bits; its four 8x8 tiles come from the 4 pages (upper left,
// lower left, upper right, lower right) at the start of the level kind's bank.
// RAM: Level_Tileset $070A, scroll $12:$FD, the level's last screen $22.
namespace smb3 {
constexpr uint32_t kBankTable = 30 * 0x2000 + 0x1AA7;  // PRG030 $9AA7: the bank for each Level_Tileset
constexpr int kTilesets = 19;

// Objects (Southbird's names): Objects_State $0661,X; Objects_X/XHi $91/$76,X; SpriteX $AC,X;
// SprHVis $0651,X (a bit per 8-px column off the original screen). 5 ordinary slots (0-4).
// Many routines read SprHVis to decide things (hits, shooting, removal) and keep doing so;
// only the shared drawing code is told otherwise.
constexpr uint16_t kRel1 = 0xD561, kRel2 = 0xD5A4;  // PRG000: STA Objects_SpriteX,X (A: X - scroll)
constexpr uint16_t kDrawVis = 0xD5C9;               // PRG000 drawing: STA $07, with SprHVis in A
constexpr uint16_t kSpawnCol = 0xB847;              // PRG005: STA $06 (the column to test is A:$05)
constexpr uint16_t kSpawnFlag = 0xB87D;             // PRG005: CMP #$00 (A: the object's "spawned" flag; Y: its data)
constexpr uint16_t kBoundLo = 0xD417, kBoundHi = 0xD421;  // PRG000 removal: CMP Objects_X,X / PLP (A: the bound)
constexpr uint16_t kDmas[] = {0xF4ED, 0xF5A3, 0xF61A, 0xF68C, 0xF703};
// The game's behaviour must not depend on the window's shape: always the widest view.
constexpr int kExt = 71, kView = 256 + 2 * kExt;

int scroll_x(const uint8_t* ram) { return ram[0x12] * 256 + ram[0xFD]; }
int view_left(const uint8_t* ram) {
    nes::WideBg bg;
    bg.level_x = scroll_x(ram);
    bg.level_w = (ram[0x22] + 1) * 256;
    return bg.view_left(kExt);
}
int free_slots(const uint8_t* ram) {
    int n = 0;
    for (int i = 0; i < 5; ++i) n += ram[0x0661 + i] == 0;
    return n;
}

// The game tests one column of the level's object list per frame, at the edge of the screen
// it's moving toward. Here the view's edges get the same test, every column once as it comes
// near, plus the game's own test as a second chance. Only ordinary objects, and only while a
// slot stays spare.
void spawn_column(Nes& n) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    s.view_pass = 0;
    const int ret = ram[0x100 | uint8_t(cpu.s + 1)] | ram[0x100 | uint8_t(cpu.s + 2)] << 8;
    if (ret == 0xBF57 || ret == 0xBF5A || ram[0x070A] == 0) {  // the first spawn, as the level loads
        s.swept_valid = 0;
        return;
    }
    const int scroll = scroll_x(ram), left = view_left(ram);
    const int to_r = (left + kView + 16) & ~15, to_l = (left - 32) & ~15;
    if (!s.swept_valid || std::abs(to_r - s.swept_right) > 256 || std::abs(to_l - s.swept_left) > 256) {
        s.swept_valid = 1;
        s.swept_right = int16_t((scroll + 272) & ~15);
        s.swept_left = int16_t((scroll - 32) & ~15);
    }
    int col;
    if (s.swept_right < to_r) col = s.swept_right += 16;
    else if (s.swept_left > to_l) col = s.swept_left -= 16;
    else if (ram[0x15] & 1) return;  // (the frame counter) the game's own column
    else col = ram[0x5B] ? to_l : to_r;
    s.swept_right = std::min<int16_t>(s.swept_right, int16_t(to_r));
    s.swept_left = std::max<int16_t>(s.swept_left, int16_t(to_l));
    if (col < 0 || free_slots(ram) < 2) return;
    s.view_pass = 1;
    ram[0x05] = uint8_t(col);
    cpu.a = uint8_t(col >> 8);
}

// Projectiles (SpecialObj_ID $7FC6,X, XLo $05C9,X, 8 slots, PRG007): the game keeps 8 bits of
// their x, relative to one camera, and deletes them at the screen's edges. The layer keeps
// the rest. While one is outside the original screen, the game's own code handles it with
// what that code would see if the camera were there: it isn't deleted until it leaves the
// view, its wall checks look at the right part of the level, it can't touch Mario (who is on
// the original screen; only 8 bits are compared), and it's drawn where it is.
constexpr uint16_t kProj = 0xAF24;       // PRG007: LDA SpecialObj_ID,X, each slot's start
constexpr uint16_t kProjDone = 0xAF23;   // PRG007: RTS, after the last
constexpr uint16_t kProjEdge = 0xAF5D;   // CMP #$F8 (A: x - scroll)
constexpr uint16_t kProjHit = 0xB801;    // CMP #$10 (A: x - Mario's, 8 bits)
constexpr uint16_t kProjWall = 0xAE77;   // ADC #$00 (A: the scroll's high byte; carry from the low)
// Mario's fireballs and hammers aren't among those slots (PlayerProj_ID $7CE1,X, 2 of them).
// They only hit what's on the original screen, so at its edge they burst (id 3, the game's
// own) instead of disappearing: it reads as their range.
constexpr uint16_t kBall = 0xA333;       // PRG007: LDA PlayerProj_ID,X, each one's start
constexpr uint16_t kBurstX = 0xA72D;     // PRG007: STA Sprite_RAM+3,Y, a burst's first x
constexpr uint16_t kBallEdge = 0xA3E6;  // PRG007: CMP #$13 (A: x - scroll + 11; below: at an edge)
// Firing: an object's "any of me off screen?" ($DD54) when asked by the code that fires, one
// that reads SprHVis itself, and the cannons' checks. Only outside auto-scrollers (where
// there's only so much room to dodge).
constexpr uint16_t kAnyOff = 0xDD57;                      // ORA Objects_SprVVis,X (A: SprHVis)
constexpr uint16_t kSpit = 0xA5E6, kSpitGo = 0xA5EB;      // PRG004: LDA SprHVis,X / BNE ...; LDY #$05
constexpr uint16_t kCannonHi[] = {0xBC2B, 0xBE03, 0xBF4A};  // SBC Horz_Scroll_Hi (A: the cannon's)
constexpr uint16_t kCannonLo[] = {0xBC35, 0xBE10, 0xBF61};  // CMP: the cannon near an edge?

bool in_level(const uint8_t* ram) { return ram[0x070A] != 0 && ram[0x03EF] == 0; }
bool may_fire_outside(const uint8_t* ram, int level_x) {  // never when Mario seems near only in 8 bits
    const int left = view_left(ram), mario = ram[0x75] * 256 + ram[0x90];
    return in_level(ram) && int8_t(ram[0x05FC]) <= 0 && level_x > left - 8 && level_x < left + kView - 8 && std::abs(level_x - mario) < 200;
}

// Brings a slot's level x up to date with the game's 8 bits; returns it minus the scroll.
int projectile(Nes& n, int slot) {
    auto& s = n.ppu().wide_scratch;
    const uint8_t* ram = n.ram();
    const uint8_t lo = ram[0x05C9 + slot], id = n.mapper()->cpu_read(uint16_t(0x7FC6 + slot), 0);
    const int scroll = scroll_x(ram);
    if (id != s.proj_id[size_t(slot)] && !(s.proj_id[size_t(slot)] && std::abs(s8(lo - s.proj_x[size_t(slot)])) <= 8)) {
        // New: next to whoever fired it (a cannon outside the screen, Mario or an object), else
        // on the original screen.
        int best_d = 41, best = scroll + uint8_t(lo - scroll);
        auto from = [&](int at) {
            const int d = std::abs(s8(lo - at));
            if (d < best_d) best_d = d, best = at + s8(lo - at);
        };
        from(ram[0x75] * 256 + ram[0x90]);
        if (s.fire_x >= 0) from(s.fire_x);
        for (int i = 0; i < 8; ++i)
            if (ram[0x0661 + i] >= 2) from(ram[0x76 + i] * 256 + ram[0x91 + i]);
        s.proj_x[size_t(slot)] = int16_t(best);
    } else {
        s.proj_x[size_t(slot)] = int16_t(s.proj_x[size_t(slot)] + s8(lo - s.proj_x[size_t(slot)]));
    }
    s.proj_id[size_t(slot)] = id;
    return s.proj_x[size_t(slot)] - scroll;
}

// True if it was one of the projectile hooks.
bool projectile_hook(Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    const int x = cpu.x;
    if (pc == kProj && x < 8 && code_is(n, pc, {0xBD, 0xC6, 0x7F, 0xF0})) {
        s.proj_slot = int8_t(x);
        if (n.mapper()->cpu_read(uint16_t(0x7FC6 + x), 0)) projectile(n, x);
        else s.proj_id[size_t(x)] = 0;
        return true;
    }
    if (pc == kProjDone && code_is(n, 0xAF20, {0xCA, 0x10, 0xF8, 0x60})) {
        s.proj_slot = -1;
        s.fire_x = -1;
        return true;
    }
    if (pc == kProjEdge && x < 8 && code_is(n, pc, {0xC9, 0xF8, 0xB0, 0x3A})) {
        if (!in_level(ram)) return true;
        const int rel = projectile(n, x), at = s.proj_x[size_t(x)], left = view_left(ram);
        if (rel < 0 || rel >= 0xF8) cpu.a = at > left - 16 && at < left + kView + 8 ? 0x80 : 0xFF;
        return true;
    }
    if (pc == kProjHit && x < 8 && code_is(n, pc, {0xC9, 0x10, 0xB0, 0x3E})) {
        const int rel = projectile(n, x);
        if (in_level(ram) && (rel < 0 || rel >= 256)) cpu.a = 0xFF;
        return true;
    }
    if (pc == kProjWall && x < 8 && code_is(n, pc, {0x69, 0x00, 0x0A, 0xA8, 0xB9, 0x00, 0x80})) {
        const int rel = projectile(n, x);
        if (in_level(ram) && (rel < 0 || rel >= 256)) {
            const int carry = (uint8_t(ram[0x05C9 + x] + 4 - ram[0xFD]) + ram[0xFD]) >> 8;
            cpu.a = uint8_t(((s.proj_x[size_t(x)] + 4) >> 8) - carry);
        }
        return true;
    }
    if (pc == kBallEdge && x < 2 && code_is(n, pc, {0xC9, 0x13, 0xB0, 0x06, 0xA9, 0x00})) {
        const uint8_t id = n.mapper()->cpu_read(uint16_t(0x7CE1 + x), 0);
        if (cpu.a < 0x13 && (id == 1 || id == 2) && in_level(ram)) {
            n.mapper()->cpu_write(uint16_t(0x7CE1 + x), 3);
            s.burst_left = uint8_t((s.burst_left & ~(1 << x)) | (cpu.a >= 0x0B ? 1 << x : 0));
            cpu.a = 0x13;
        }
        return true;
    }
    if (pc == kBall && x < 2 && code_is(n, pc, {0xBD, 0xE1, 0x7C, 0xF0})) {
        s.proj_slot = -1;
        if (n.mapper()->cpu_read(uint16_t(0x7CE1 + x), 0) == 1) s.burst_left = uint8_t(s.burst_left & ~(1 << x));
        return true;
    }
    if (pc == kBurstX && x < 2 && code_is(n, pc, {0x99, 0x03, 0x02})) {
        // The screen may scroll while one bursts at the left edge: its 8-bit x would wrap round.
        s.rel_set = 0;
        note_relative(n, x, s.burst_left >> x & 1 ? s8(cpu.a) : cpu.a, cpu.a);
        s.proj_slot = -2;
        return true;
    }
    if (pc == kAnyOff && x < 8 && code_is(n, pc, {0x1D, 0x81, 0x06, 0x60})) {
        const int ret = ram[0x100 | uint8_t(cpu.s + 1)] | ram[0x100 | uint8_t(cpu.s + 2)] << 8;
        const int32_t bank = n.mapper()->prg_offset(0xA000) / 0x2000;
        const bool firing = ret == 0xC456 || (ret == 0xB5F9 && bank == 2) || (ret == 0xB0C3 && bank == 3);
        if (firing && cpu.a && may_fire_outside(ram, ram[0x76 + x] * 256 + ram[0x91 + x])) cpu.a = 0;
        return true;
    }
    if (pc == kSpit && x < 8 && code_is(n, pc, {0xBD, 0x51, 0x06, 0xD0, 0x30, 0xA0, 0x05})) {
        s.vis_slot = 0xFF;
        if (ram[0x0651 + x] && may_fire_outside(ram, ram[0x76 + x] * 256 + ram[0x91 + x])) {
            s.vis_slot = uint8_t(x), s.vis_kept = ram[0x0651 + x];
            ram[0x0651 + x] = 0;
        }
        return true;
    }
    if (pc == kSpitGo && x < 8 && code_is(n, pc, {0xA0, 0x05, 0xB9, 0xC6, 0x7F})) {
        if (s.vis_slot == x) ram[0x0651 + x] = s.vis_kept;
        s.vis_slot = 0xFF;
        return true;
    }
    for (int k = 0; k < 3; ++k) {
        if (pc == kCannonHi[k] && x < 8 && code_is(n, pc, {0xE5, 0x12, 0xD0})) {
            const int at = n.mapper()->cpu_read(uint16_t(0x7A2D + x), 0) * 256 + n.mapper()->cpu_read(uint16_t(0x7A35 + x), 0);
            const int rel = at - scroll_x(ram);
            s.fire_x = -1;
            if ((rel < 0 || rel >= 0xF0) && may_fire_outside(ram, at)) {
                cpu.a = uint8_t(ram[0x12] + (uint8_t(at) >= ram[0xFD] ? 0 : 1));  // "on this screen"
                s.fire_x = int16_t(at);
            }
            return true;
        }
        if (pc == kCannonLo[k] && x < 8 && code_is(n, pc, {0xC9}) && n.mapper()->prg_offset(0xA000) == 7 * 0x2000) {
            if (s.fire_x >= 0) cpu.a = 0x80;
            return true;
        }
    }
    return false;
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    if (projectile_hook(n, pc)) return;
    const int x = cpu.x;
    auto rel = [&]() { return ram[0x76 + x] * 256 + ram[0x91 + x] - scroll_x(ram); };
    if ((pc == kRel1 || pc == kRel2) && x < 8 && code_is(n, pc, {0x95, 0xAC})) {
        s.rel_set = 0;  // only the object being drawn
        note_relative(n, x, int16_t(rel()), cpu.a);
    } else if (pc == kDrawVis && x < 8 && code_is(n, pc, {0x85, 0x07, 0xBD, 0x69, 0x06})) {
        const int r = int16_t(rel());
        if (ram[0x0661 + x] >= 2 && r > -kView && r < 256 + kView) cpu.a = 0;  // draw all of it
    } else if (pc == kSpawnCol && code_is(n, pc, {0x85, 0x06, 0xC5, 0x22})) {
        spawn_column(n);
    } else if (pc == kSpawnFlag && code_is(n, pc, {0xC9, 0x00, 0x30, 0xE2})) {
        // Ids from $B4 are events (auto-scroll starts and the like): the game's own time only.
        if (s.view_pass && n.mapper()->cpu_read(uint16_t(0x7B3F + cpu.y), 0) >= 0xB4) cpu.a = 0x80;
    } else if (pc == kBoundLo && code_is(n, pc, {0xD5, 0x91, 0x08, 0xA5, 0x12})) {
        // Removal bounds move out with the view, while a slot is free.
        s.bound_hi = 0;
        if (x < 5 && free_slots(ram) > 0) {
            const int scroll = scroll_x(ram), left = view_left(ram);
            const int by = ram[0x01] == 0 ? left + kView - (scroll + 256) : left - scroll;
            const int v = (ram[0x00] & 1) * 256 + cpu.a + by;  // the bound's low byte and carry
            cpu.a = uint8_t(v);
            ram[0x00] = uint8_t((ram[0x00] & ~1) | ((v & 0x1FF) >= 256));
            s.bound_hi = int8_t((v - (v & 0x1FF)) / 256);
        }
    } else if (pc == kBoundHi && code_is(n, pc, {0x28, 0xF5, 0x76})) {
        cpu.a = uint8_t(cpu.a + s.bound_hi);
        s.bound_hi = 0;
    } else {
        for (uint16_t d : kDmas)
            if (pc == d && code_is(n, pc, {0x8D, 0x14, 0x40})) {
                // Auto-scroll: Mario is held at screen x 16 to 224 (and is 16 wide), and the
                // edges move; past them the picture fades. Those limits stay the original's.
                static const bool force = std::getenv("SMBG_TEST_AUTOSCROLL") != nullptr;  // (testing) the gradients in any level
                const bool autoscroll = ram[0x070A] != 0 && (int8_t(ram[0x05FC]) > 0 || force);
                buffer_done(n, uint16_t(cpu.a << 8), nes::WideInfo::kNone, 0, autoscroll ? 16 : nes::WideInfo::kNone, 0, false,
                            autoscroll ? 240 : nes::WideInfo::kNone);
            }
    }
}
const std::vector<uint16_t> kPcs{kRel1, kRel2, kDrawVis, kSpawnCol, kSpawnFlag, kBoundLo, kBoundHi, 0xF4ED, 0xF5A3, 0xF61A, 0xF68C, 0xF703,
                                 kProj, kProjDone, kProjEdge, kProjHit, kProjWall, kBallEdge, kBall, kBurstX, kAnyOff, kSpit, kSpitGo,
                                 0xBC2B, 0xBE03, 0xBF4A, 0xBC35, 0xBE10, 0xBF61};

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    // Only sprites written by the objects' own code (PRG000 at $C000, and not PRG007: fireballs,
    // hammers, scores) belong to the object last measured.
    auto& s = n.ppu().wide_scratch;
    const uint8_t* ram = n.ram();
    if (n.mapper()->prg_offset(0xC000) != 0 || n.mapper()->prg_offset(0xA000) == 7 * 0x2000) {
        if (s.proj_slot != -2) s.rel_set = 0;
        if (s.proj_slot >= 0 && n.mapper()->prg_offset(0xA000) == 7 * 0x2000 && s.proj_id[size_t(s.proj_slot)] && in_level(ram))
            note_relative(n, s.proj_slot, s.proj_x[size_t(s.proj_slot)] - scroll_x(ram), uint8_t(ram[0x05C9 + s.proj_slot] - ram[0xFD]));
    } else if ((addr & 3) == 3) {
        // Not near the object last measured (a chain chomp's links are drawn before it, from
        // their own positions): the live object nearest to it.
        const bool fits = s.rel_set && std::abs(s8(v - s.rel8[s.rel_last]) - 4) <= 28;
        if (!fits) {
            int best = -1, best_d = 49;
            for (int i = 0; i < 8; ++i) {
                if (ram[0x0661 + i] < 2) continue;
                const int r = int16_t(ram[0x76 + i] * 256 + ram[0x91 + i] - scroll_x(ram)), d = std::abs(s8(v - r) - 4);
                if (d < best_d) best = i, best_d = d;
            }
            s.rel_set = 0;
            if (best >= 0) {
                const int r = int16_t(ram[0x76 + best] * 256 + ram[0x91 + best] - scroll_x(ram));
                note_relative(n, best, r + s8(v - r), v);  // (exactly this sprite's place)
            }
        }
    }
    buffer_write(n, addr, v);
}

int linear_row(const nes::FrameCapture& c, int line) {  // the line's level y (0-479), or -1
    const nes::LineScroll s = nes::line_scroll(c, line);
    const int cy = (s.y >> 3) & 31;
    return cy >= 30 ? -1 : ((s.y >> 8) & 1) * 240 + cy * 8 + (s.y & 7);
}

// A world map's sides: the scenery its own screen has most of (bushes, water, pipes, ...). Read
// from the picture: the most common 16x16 block with some drawing in it, whole blocks only.
void map_sides(nes::FrameCapture& c) {
    const nes::LineScroll s = nes::line_scroll(c, 100);
    const int at100 = linear_row(c, 100);
    if (!s.rendering || c.chr.empty() || at100 < 0) return;
    const int y0 = at100 - 100;  // plane row of line 0
    std::map<std::array<uint8_t, 5>, int> seen;
    const auto& L = c.lines[100];
    const auto& chr = c.chr[std::min<size_t>(L.chr, c.chr.size() - 1)];
    const int base = (L.ctrl & 0x10) ? 0x1000 : 0;
    auto tile = [&](int tx, int ty, uint8_t* pal) {
        ty = ((ty % 60) + 60) % 60;
        const int nt = (ty >= 30 ? 2 : 0) + ((tx >> 5) & 1), cx = tx & 31, cy = ty % 30;
        const uint8_t at = c.nt[size_t(nt * 0x400 + 0x3C0 + (cy >> 2) * 8 + (cx >> 2))];
        *pal = uint8_t((at >> (((cy & 2) << 1) | (cx & 2))) & 3);
        return c.nt[size_t(nt * 0x400 + cy * 32 + cx)];
    };
    for (int y = 32; y < 176; y += 16)
        for (int x = 16; x < 240; x += 16) {
            const int tx = (s.x >> 3) + (x >> 3), ty = ((y0 + y) >> 3) & ~1;
            std::array<uint8_t, 5> b{};
            for (int q = 0; q < 4; ++q) b[size_t(q)] = tile((tx & ~1) + (q >> 1), ty + (q & 1), &b[4]);
            // Scenery: four different tiles, with at least two colours in three of them.
            int drawn = 0;
            for (int q = 0; q < 4; ++q) {
                uint8_t lo = 0, hi = 0;
                bool mixed = false;
                for (int r = 0; r < 16; ++r) (r < 8 ? lo : hi) |= chr[size_t(base + b[size_t(q)] * 16 + r)];
                for (int r = 1; r < 8 && !mixed; ++r)
                    mixed = chr[size_t(base + b[size_t(q)] * 16 + r)] != chr[size_t(base + b[size_t(q)] * 16)];
                drawn += (lo || hi) && mixed;
            }
            if (drawn >= 3 && b[0] != b[1] && b[0] != b[2] && b[1] != b[3]) ++seen[b];
        }
    int best = 3;  // (at least a few of it on the map)
    for (const auto& [b, k] : seen)
        if (k > best) {
            best = k;
            for (int q = 0; q < 4; ++q) c.bg.side_tile[size_t(q)] = b[size_t(q)];
            c.bg.side_pal = b[4];
            c.bg.side_end = 188, c.bg.side_top = 28;
        }
}

void fill(Nes& n, nes::FrameCapture& c) {
    nes::WideBg& bg = c.bg;
    bg.valid = false;
    bg.pillars = true;
    bg.side_end = bg.side_top = bg.rows_end = 0;
    const uint8_t* ram = n.ram();
    const int tileset = ram[0x070A];
    if (tileset == 0) map_sides(c);
    // (Vertical levels stay blurred: they wrap around, so nothing may look like a floor out there.)
    if (tileset == 7) {
        // Toad houses: their own wall block (at the left edge, half way up) on both sides.
        const nes::LineScroll s = nes::line_scroll(c, 64);
        if (s.rendering && !c.chr.empty()) {
            const int ty = ((linear_row(c, 64) >> 3) & ~1) % 60, nt = ty >= 30 ? 2 : 0, cy = ty % 30;
            for (int q = 0; q < 4; ++q) bg.side_tile[size_t(q)] = c.nt[size_t(nt * 0x400 + (cy + (q & 1)) * 32 + (q >> 1))];
            bg.side_pal = uint8_t((c.nt[size_t(nt * 0x400 + 0x3C0 + (cy >> 2) * 8)] >> ((cy & 2) << 1)) & 3);
            bg.side_line = 64;
            bg.side_end = 192;
        }
    }
    size_t prg_size = 0;
    const uint8_t* prg = n.mapper()->prg_rom(&prg_size);
    if (!prg || tileset == 0 || tileset >= kTilesets || kBankTable + kTilesets > prg_size) return;
    const size_t table = size_t(prg[kBankTable + size_t(tileset)]) * 0x2000;
    if (table + 0x400 > prg_size) return;

    // The playfield: lines that continue line 0's scroll (raw ones in between allowed).
    const nes::LineScroll s0 = nes::line_scroll(c, 0);
    const int y0 = linear_row(c, 0);
    if (!s0.rendering || y0 < 0) return;
    bg.line_end = 0;
    for (int y = 0; y < 240; ++y) {
        const nes::LineScroll s = nes::line_scroll(c, y);
        if (!c.lines[size_t(y)].raw && s.rendering && s.x == s0.x && linear_row(c, y) == (y0 + y) % 480) bg.line_end = y + 1;
    }
    bg.hud_line = std::max(bg.line_end, 192);
    // The PPU's x is the scroll modulo 256 as it was drawn; RAM may already be a frame ahead.
    const int ram_x = ram[0x12] * 256 + ram[0xFD];
    bg.level_x = ram_x + int8_t(uint8_t(s0.x - ram_x));
    bg.level_w = (ram[0x22] + 1) * 256;
    if (bg.level_x < 0 || ram[0x22] > 14) return;

    auto quarter = [&](int col8, int row8, uint8_t* tile, uint8_t* pal) {
        const int col = col8 >> 1, row = row8 >> 1;
        const uint8_t t = n.mapper()->cpu_read(uint16_t(0x6000 + (col >> 4) * 0x1B0 + row * 16 + (col & 15)), 0);
        *tile = prg[table + size_t((col8 & 1) * 0x200 + (row8 & 1) * 0x100) + t];
        *pal = uint8_t(t >> 6);
    };
    bg.col0 = (bg.level_x >> 3) - 20;
    bg.cols = 32 + 40 + 1;
    bg.tile.assign(size_t(bg.cols * nes::WideBg::kRows), 0);
    bg.pal.assign(bg.tile.size(), 0);
    int seen = 0, same = 0;
    for (int k = 0; k < bg.cols; ++k) {
        const int col8 = bg.col0 + k;
        if (col8 < 0 || col8 * 8 >= bg.level_w) continue;
        for (int r = 0; r < nes::WideBg::kRows; ++r) {
            uint8_t tile = 0, pal = 0;
            quarter(col8, r, &tile, &pal);
            bg.tile[size_t(k * nes::WideBg::kRows + r)] = tile;
            bg.pal[size_t(k * nes::WideBg::kRows + r)] = pal;
        }
        // Check it against the game's own nametable, well inside the screen.
        const int sx = col8 * 8 - bg.level_x;
        if (sx < 16 || sx > 232) continue;
        for (int y = 0; y < bg.line_end; y += 8) {
            const int ly = (y0 + y) % 480, r = ly >> 3;
            if (r >= nes::WideBg::kRows) continue;
            const int nt = (r >= 30 ? 2 : 0) + ((col8 >> 5) & 1);
            ++seen;
            same += c.nt[size_t(nt * 0x400 + (r % 30) * 32 + (col8 & 31))] == bg.tile[size_t(k * nes::WideBg::kRows + r)];
        }
    }
    if (seen < 200 || same * 10 < seen * 7) return;  // not a level drawn like this (or not drawn yet)
    if (bg.level_w < 256 + 2 * kExt) {               // a one-screen room: its sides are filled
        if (bg.level_w == 256 && bg.level_x == 0 && tileset != 7 && tileset != 15 && tileset != 18 && !ram[0x03EF]) {
            bg.rows_end = 192;
            auto block = [&](int side, int k, int row) {  // the k-th block from the edge
                const int c8 = (side ? 15 - k : k) * 2 - bg.col0;
                std::array<int, 4> b{};
                for (int q = 0; q < 4; ++q) {
                    const size_t at = size_t((c8 + (q >> 1)) * nes::WideBg::kRows + row * 2 + (q & 1));
                    b[size_t(q)] = bg.tile[at] | bg.pal[at] << 8;
                }
                return b;
            };
            for (int side = 0; side < 2; ++side) {
                auto& rep = bg.row_repeat[size_t(side)];
                for (int row = 0; row < 27; ++row) {
                    const auto a = block(side, 0, row), b = block(side, 1, row);
                    rep[size_t(row)] = a == b ? 16 : a == block(side, 2, row) && b == block(side, 3, row) ? 32 : 0;
                }
                // Throne rooms: the wall or the pillars. Underground: the rock (8 px, which leaves
                // out the edge toward the room inside).
                if (tileset == 2 || tileset == 14)
                    for (auto& n16 : rep)
                        if (!n16) n16 = tileset == 2 ? 16 : 8;
                // A wall's block repeats even where the room's inside is right beside it.
                const auto plain = rep;
                for (int row = 0; row < 27; ++row)
                    for (int other = 0; other < 27 && !rep[size_t(row)]; ++other)
                        if (plain[size_t(other)] == 16 && block(side, 0, other) == block(side, 0, row)) rep[size_t(row)] = 16;
            }
        }
        return;
    }
    bg.valid = true;
    bg.pillars = false;
}
}  // namespace smb3

// ---- Super Mario Bros. 2 -----------------------------------------------------------------
// The level is in cartridge RAM: $6000, $F0 bytes per screen (15 rows of 16 tiles of 16x16), up
// to 10 screens; Subspace and jars are one screen at $0700 ("screen" 10). A tile's palette is its
// top 2 bits, which also pick one of four tables of 8x8 tiles (upper left, upper right, lower
// left, lower right).
// RAM (Xkeeper0's names): the screen's left edge $04BE:$04C0, IsHorizontalLevel $EC, the level's
// last screen $053F, InSubspaceOrJar $0628. Objects: 9 slots (0-4 from the level), EnemyState
// $51,X, ObjectXHi/XLo $15/$29,X: all of them, projectiles too, keep their full position.
// Horizontal levels stop the player at their ends; vertical ones are a screen wide and wrap.
namespace smb2 {
constexpr uint32_t kQuads = 15 * 0x2000 + 0x17E9;  // $F7E9: the four tables' addresses (low bytes, high bytes)
constexpr uint16_t kAreaInit = 0x801E;     // PRG002: INC $04AE, as an area's objects start
constexpr uint16_t kRel = 0x9AD7;          // PRG002: STA SpriteTempScreenX (A: X - the screen's left edge)
constexpr uint16_t kObjectsDone = 0x81F5;  // PRG002: LDA $04B9, after the last object
constexpr uint16_t kPlayerX = 0xF350;      // LDA PlayerScreenX, drawing the player
constexpr uint16_t kOffscreen = 0x88DF;    // PRG002: RTS, $EE is the object's columns past the screen's edges
constexpr uint16_t kSpawnCol = 0x8279;     // PRG002: CMP #$0A (A/$06:$05 is the level column to test)
constexpr uint16_t kSpawnId = 0x82B6;      // PRG002: CMP $05 (A: an object's column; ($CC),Y: its id)
constexpr uint16_t kRemove = 0x8984;       // PRG002: LDA ObjectXLo,X, with the bounds at $00:$01 and $02:$03
constexpr uint16_t kFlyIn = 0x8B78;        // PRG002: STY $01, after a generator placed an Albatoss at an edge
constexpr uint16_t kMeterX = 0xBE74;       // PRG003: STA SpriteDMAArea+3,Y, the life meter's x
constexpr uint16_t kFlyStart = 0x923F;     // PRG002: RTS, after an Albatoss was moved to an edge
constexpr uint16_t kDmas[] = {0xEB4C, 0xEB6E, 0xEBAB};
// The game's behaviour must not depend on the window's shape: always the widest view.
constexpr int kExt = 71, kView = 256 + 2 * kExt;

int screen_left(const uint8_t* ram) { return ram[0x04BE] * 256 + ram[0x04C0]; }
bool wide_level(const uint8_t* ram) {  // a horizontal level wider than the view
    return ram[0xEC] != 0 && ram[0x04BE] < 10 && ram[0x053F] >= 1 && ram[0x053F] < 10 && ram[0x0628] == 0;
}
int view_left(const uint8_t* ram) {
    nes::WideBg bg;
    bg.level_x = screen_left(ram);
    bg.level_w = (ram[0x053F] + 1) * 256;
    return bg.view_left(kExt);
}
int free_slots(const uint8_t* ram) {
    int n = 0;
    for (int i = 0; i < 5; ++i) n += ram[0x51 + i] == 0;
    return n;
}
int object_x(const uint8_t* ram, int x) { return ram[0x15 + x] * 256 + ram[0x29 + x]; }
void move_object(uint8_t* ram, int x, int by) {
    const int v = object_x(ram, x) + by;
    ram[0x15 + x] = uint8_t(v >> 8);
    ram[0x29 + x] = uint8_t(v);
}

// The game tests one 16-px column of the level's object list per frame, just past the edge it's
// moving toward. Here the view's edges get the same test: every column once as it comes near,
// then the game's own and the view's in turn. Only while a slot stays spare.
void spawn_column(Nes& n) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    s.view_pass = 0;
    if (!wide_level(ram)) {
        s.swept_valid = 0;
        return;
    }
    const int scroll = screen_left(ram), left = view_left(ram), level_w = (ram[0x053F] + 1) * 256;
    const int to_r = (left + kView + 16) & ~15, to_l = (left - 32) & ~15;
    if (!s.swept_valid || std::abs(to_r - s.swept_right) > 256 || std::abs(to_l - s.swept_left) > 256) {
        s.swept_valid = 1;
        s.swept_right = int16_t((scroll + 280) & ~15);
        s.swept_left = int16_t((scroll - 32) & ~15);
    }
    int col;
    if (s.swept_right < to_r) col = s.swept_right += 16;
    else if (s.swept_left > to_l) col = s.swept_left -= 16;
    else if (ram[0x10] & 1) return;  // (the frame counter) the game's own column
    else col = ram[0x6E] == 2 ? to_l : to_r;
    s.swept_right = std::min<int16_t>(s.swept_right, int16_t(to_r));
    s.swept_left = std::max<int16_t>(s.swept_left, int16_t(to_l));
    if (col < 0 || col >= level_w || free_slots(ram) < 2) return;
    s.view_pass = 1;
    ram[0x05] = uint8_t(col);
    ram[0x06] = cpu.a = uint8_t(col >> 8);
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    const int x = cpu.x;
    if (pc == kRel && x < 9 && code_is(n, pc, {0x8D, 0x29, 0x04})) {
        s.rel_set = 0;  // only the object being drawn
        const int rel = ram[0xEC] ? int16_t(object_x(ram, x) - screen_left(ram)) : ram[0x29 + x];
        note_relative(n, x, rel, cpu.a);
    } else if (pc == kObjectsDone && code_is(n, pc, {0xAD, 0xB9, 0x04})) {
        s.rel_set = 0;
    } else if (pc == kPlayerX && code_is(n, pc, {0xAD, 0x28, 0x04})) {
        s.rel_set = 0;  // (the player is always on the original screen)
    } else if (pc == kOffscreen && x < 9 && code_is(n, uint16_t(pc - 3), {0x88, 0x10, 0xDC, 0x60})) {
        // "On screen" for an object, to the code that draws it and the few that act on it: in view.
        if (wide_level(ram)) {
            const int at = object_x(ram, x), left = view_left(ram);
            if (at > left - 64 && at < left + kView + 16) ram[0xEE] = 0;
        }
    } else if (pc == kMeterX && code_is(n, pc, {0x99, 0x03, 0x02})) {
        s.hud_next = 1;
    } else if (pc == kAreaInit && code_is(n, pc, {0xEE, 0xAE, 0x04})) {
        s.swept_valid = s.view_pass = 0;
    } else if (pc == kSpawnCol && code_is(n, pc, {0xC9, 0x0A, 0xB0, 0x2E})) {
        spawn_column(n);
    } else if (pc == kSpawnId && code_is(n, pc, {0xC5, 0x05, 0xD0, 0xE7})) {
        // Ids $47-$5B are events (generators and the like): the game's own time only.
        const uint8_t id = n.mapper()->cpu_read(uint16_t((ram[0xCC] | ram[0xCD] << 8) + cpu.y), 0);
        if (s.view_pass && id >= 0x47 && id < 0x5C) cpu.a = uint8_t(~ram[0x05]);
    } else if (pc == kRemove && x < 9 && code_is(n, pc, {0xB5, 0x29, 0xC5, 0x01})) {
        // Removal bounds (48 px past the screen; their high bytes are kept + 1) move out with the
        // view, while a slot is free.
        if (wide_level(ram) && free_slots(ram) > 0) {
            const int left = view_left(ram), scroll = screen_left(ram);
            add16(ram, 0x00, 0x01, left - scroll);
            add16(ram, 0x02, 0x03, left + kView - (scroll + 256));
        }
    } else if ((pc == kFlyIn && x < 9 && code_is(n, pc, {0x84, 0x01, 0xA9, 0x0A})) ||
               (pc == kFlyStart && x < 9 && code_is(n, uint16_t(pc - 2), {0x95, 0x15, 0x60}))) {
        if (wide_level(ram)) {
            const int left = view_left(ram), scroll = screen_left(ram), rel = int16_t(object_x(ram, x) - scroll);
            if (rel < 0) move_object(ram, x, left - scroll);
            else if (rel >= 240) move_object(ram, x, left + kView - (scroll + 256));
        }
    } else {
        for (uint16_t d : kDmas)
            if (pc == d && code_is(n, pc, {0x8D, 0x14, 0x40})) {
                // (A frame that isn't ready shows the buffer as far as it got: go on with the object.)
                const auto rel_set = s.rel_set;
                buffer_done(n, uint16_t(cpu.a << 8), nes::WideInfo::kNone, 0, nes::WideInfo::kNone, 0, false);
                n.ppu().wide.hud = s.hud;
                s.rel_set = ram[0xEB] ? rel_set : 0;
            }
    }
}
const std::vector<uint16_t> kPcs{kAreaInit, kRel, kObjectsDone, kPlayerX, kOffscreen, kSpawnCol, kSpawnId,
                                 kRemove, kFlyIn, kFlyStart, kMeterX, 0xEB4C, 0xEB6E, 0xEBAB};

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    auto& s = n.ppu().wide_scratch;
    // Every sprite written while an object is handled is that object's.
    if ((addr & 3) != 3) return;
    const int i = (addr >> 2) & 63;
    s.hud = (s.hud & ~(uint64_t(1) << i)) | uint64_t(s.hud_next) << i;
    s.hud_next = 0;
    s.x[size_t(i)] = s.rel_set ? int16_t(s.rel16[s.rel_last] + s8(v - s.rel8[s.rel_last])) : int16_t(v);
}

void fill(Nes& n, nes::FrameCapture& c) {
    nes::WideBg& bg = c.bg;
    bg.valid = false;
    bg.pillars = true;
    bg.side_end = bg.side_top = bg.rows_end = 0;
    const uint8_t* ram = n.ram();
    size_t prg_size = 0;
    const uint8_t* prg = n.mapper()->prg_rom(&prg_size);
    const nes::LineScroll s0 = nes::line_scroll(c, 100);
    if (!prg || prg_size < 16 * 0x2000 || !s0.rendering) return;
    if (!(ram[0x0100] & 0x80)) {  // title, player select, title cards: their own border goes on
        if (ram[0x0100] == 0 || (s0.x & 255)) return;
        bg.rows_end = 240;
        for (auto& side : bg.row_repeat) side.fill(16);
        return;
    }
    if (!ram[0xEC]) return;  // (vertical levels wrap around: nothing may look like a floor out there)
    const bool one_screen = ram[0x04BE] == 10;  // Subspace, jars
    const int pages = one_screen ? 1 : ram[0x053F] + 1;
    if (pages > 10) return;
    bg.line_end = 240;
    bg.hud_line = 240;
    bg.level_w = pages * 256;
    // The PPU's x is the scroll modulo 256 as it was drawn; RAM may already be a frame ahead.
    const int ram_x = one_screen ? ram[0x04C0] : screen_left(ram);
    bg.level_x = ram_x + int8_t(uint8_t(s0.x - ram_x));
    if (bg.level_x < 0 || bg.level_x > bg.level_w - 256) return;

    size_t quads[4];
    for (int t = 0; t < 4; ++t) quads[t] = 15 * 0x2000 + (size_t(prg[kQuads + size_t(t)] | prg[kQuads + 4 + size_t(t)] << 8) & 0x1FFF);
    auto level_tile = [&](int col, int row) -> uint8_t {
        const int at = (one_screen ? 0x0700 : 0x6000 + (col >> 4) * 0xF0) + row * 16 + (col & 15);
        return one_screen ? ram[at] : n.mapper()->cpu_read(uint16_t(at), 0);
    };
    bg.col0 = (bg.level_x >> 3) - 20;
    bg.cols = 32 + 40 + 1;
    bg.tile.assign(size_t(bg.cols * nes::WideBg::kRows), 0);
    bg.pal.assign(bg.tile.size(), 0);
    int seen = 0, same = 0;
    for (int k = 0; k < bg.cols; ++k) {
        const int col8 = bg.col0 + k;
        if (col8 < 0 || col8 * 8 >= bg.level_w) continue;
        const int sx = col8 * 8 - bg.level_x, plane = ((s0.x + sx) >> 3) & 63;
        for (int r = 0; r < nes::WideBg::kRows; ++r) {
            const int r30 = r % 30;  // (a shaken screen shows the rows again below)
            const uint8_t t = level_tile(col8 >> 1, r30 >> 1);
            const uint8_t tile = prg[quads[t >> 6] + size_t(t & 63) * 4 + size_t((r30 & 1) * 2 + (col8 & 1))];
            bg.tile[size_t(k * nes::WideBg::kRows + r)] = tile;
            bg.pal[size_t(k * nes::WideBg::kRows + r)] = uint8_t(t >> 6);
            // Check it against the game's own nametable, well inside the screen.
            if (r >= 30 || sx < 16 || sx > 232) continue;
            ++seen;
            same += c.nt[size_t((plane >> 5) * 0x400 + r * 32 + (plane & 31))] == tile;
        }
    }
    if (seen < 200 || same * 10 < seen * 7) return;  // not a level (or not drawn yet)
    if (bg.level_w < 256 + 2 * kExt) {               // a one-screen room: its sides are filled
        if (bg.level_x == 0) {
            // Each row's solid edge block goes on (mirrored, a wall would show a room past it); other
            // things are mirrored, up to the first empty tile. Jars: the edge block, always.
            auto solid = [&](uint8_t t) {
                const size_t at = 15 * 0x2000 + 0x164E + size_t(t >> 6);  // ($F64E: where each kind starts in each 64 tiles)
                return t >= prg[at + 4];
            };
            const bool jar = ram[0x0628] == 1;
            bg.rows_end = 240;
            auto block = [&](int side, int k, int row) { return level_tile(side ? 15 - k : k, row); };
            for (int side = 0; side < 2; ++side)
                for (int row = 0; row < 27; ++row) {
                    const int r = row % 15;
                    const auto a = block(side, 0, r), b = block(side, 1, r);
                    bg.row_repeat[size_t(side)][size_t(row)] =
                        a != b && a == block(side, 2, r) && b == block(side, 3, r) ? 32 : jar || a == b || solid(a) ? 16 : 0;
                }
        }
        return;
    }
    bg.valid = true;
    bg.pillars = false;
}
}  // namespace smb2

}  // namespace

void nes_wide_fill(GameId game, Nes& nes, nes::FrameCapture& c) {
    if (game == GameId::SMB3) smb3::fill(nes, c);
    else if (game == GameId::SMB2USA) smb2::fill(nes, c);
    else {
        // SMB1 and the Lost Levels are drawn from their nametables (the disk system's own start-up
        // screens, before the game runs, aren't).
        c.bg.valid = false;
        c.bg.pillars = game == GameId::LostLevels && !c.wide.valid;
        c.bg.side_end = c.bg.rows_end = 0;
    }
}

bool nes_set_widescreen(GameId game, Nes& nes, bool on) {
    if (game != GameId::SMB1 && game != GameId::LostLevels && game != GameId::SMB3 && game != GameId::SMB2USA) return false;
    if (!on) {
        nes.set_pc_hooks(Nes::kHookWide, {}, nullptr, nullptr);
        nes.set_write_hook(0, 0, nullptr, nullptr);
        nes.ppu().wide = {};
        return true;
    }
    if (game == GameId::SMB3) {
        nes.set_pc_hooks(Nes::kHookWide, smb3::kPcs, &smb3::hook, nullptr);
        nes.set_write_hook(0x0200, 0x02FF, &smb3::write, nullptr);
        return true;
    }
    if (game == GameId::SMB2USA) {
        nes.set_pc_hooks(Nes::kHookWide, smb2::kPcs, &smb2::hook, nullptr);
        nes.set_write_hook(0x0200, 0x02FF, &smb2::write, nullptr);
        return true;
    }
    if (game == GameId::LostLevels) nes.set_pc_hooks(Nes::kHookWide, smb1::pcs(smb1::kSmb2j), &smb1::hook<smb1::kSmb2j>, nullptr);
    else nes.set_pc_hooks(Nes::kHookWide, smb1::pcs(smb1::kSmb1), &smb1::hook<smb1::kSmb1>, nullptr);
    nes.set_write_hook(0x0200, 0x02FF, &smb1::write, nullptr);
    return true;
}

}  // namespace smbg
