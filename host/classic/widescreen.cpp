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

// `last_only`: every sprite belongs to the object last placed (the patches say so where it isn't).
void buffer_write(Nes& n, uint16_t addr, uint8_t v, bool last_only = false) {
    auto& s = n.ppu().wide_scratch;
    const int i = (addr >> 2) & 63;
    // A memory clear (a run of one value through the page) draws nothing: plain positions.
    // (Only 0s: SMB1 writes a sprite's y just before its neighbour's x, and both can be the same.)
    const bool clearing = v == s.last_v && (addr == s.last_addr + 1 || addr + 1 == s.last_addr) && v == 0;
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
                if (!last_only && (d < -16 || d > 40)) return false;
                best = slot;
                wide = int16_t(s.rel16[size_t(slot)] + d);
                return true;
            };
            if (!fits(s.rel_last) && !last_only)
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
    uint16_t skip_test;       // ... before it: CMP ScreenRight_X_Pos (A: the enemy's x) / LDA Enemy_PageLoc,X / SBC
                              // ScreenRight_PageLoc / BCS: enemies further left were passed by, and are skipped
    uint8_t play;             // OperMode_Task while a level is played
    uint16_t group_right;     // enemy groups (Goombas/Koopas $37-$3E): after $02/$03 = right edge
    uint16_t flame_right;     // Bowser's flames from off screen: JMP after placing at right edge + 32
    uint16_t flame_jmp;       // ... its target
    uint16_t despawn;         // OffscreenBoundaryCheck, after $00/$01 = left - 72, $02/$03 = right + 72
    // The start of an area: InitializeArea's STA ScreenLeft_PageLoc, and (with the display off)
    // the column loader's DEC ColumnSets.
    uint16_t init_page, init_dec;
    uint16_t loop_page;       // a maze's loop back: STA ScreenLeft_PageLoc (4 pages less)
    uint16_t player_rel;      // RenderPlayerSub: after STA Player_Pos_ForScroll
    uint16_t offs_in, offs_out;    // GetXOffscreenBits: LDY #1, and its RTS
    uint16_t clamp_in, clamp_out;  // ChkPOffscr: LDX #0, and InitPlatScrl: LDA #0
    uint16_t box;             // BoundingBoxCore: STX $00 (X: the object, Y: its relative position)
    uint16_t box_off;         // MoveBoundBoxOffscreen: STA EnemyBoundingBoxCoord,Y
    uint16_t box_end1, box_end2;  // the ends of CheckRightScreenBBox / CheckLeftScreenBBox: LDX ObjectOffset
    uint16_t core;            // SprObjectCollisionCore: STY $06; its four exits: LDY $06
    uint16_t core_end[4];
    uint16_t side;            // InjurePlayer's side test: BCC after CMP Enemy_Rel_XPos
    uint16_t bar_far;         // DrawFirebar: CMP #$59, a piece's distance from the middle
    uint16_t bar_hit;         // FirebarCollision: CMP #$F0 (LDA $06 before it)
    uint16_t climb_in, climb_rel, climb_page;  // PutPlayerOnVine: LDA Player_X_Position; CMP #$10; STA Player_PageLoc
    uint16_t float1, float2;  // STA FloateyNum_X_Pos,X (the player's, an enemy's)
    uint16_t float_draw;      // ... STA Sprite_X_Position,Y
    uint16_t block_x, chunk1_x, chunk2_x;  // DrawBlock / DrawBrickChunks: LDA Block_Rel_XPos (+ 1)
    uint16_t enemies;         // EnemiesAndLoopsCore: LDA Enemy_Flag,X
    // Tables, as operands in the code: AreaParserCore after LDY BackgroundScenery / BEQ, and
    // RenderAreaGraphics.
    uint16_t scenery, metatiles;
    uint16_t cannons;         // ProcessCannons: LDA Enemy_Flag,X (slots 2 to 0)
};
constexpr Sites kSmb1{0xF17C, 0x80B3, 0xC1CB, 0xC1D3, 0xC1B6, 3, 0xC746, 0xC5E9, 0xC61F, 0xD6A8, 0x8FFE, 0x86F1, 0xC0A2, 0xEFC6, 0xF1F8, 0xF22A,
                      0xB000, 0xB02E, 0xE29C, 0xE28F, 0xE309, 0xE322, 0xE327, {0xE349, 0xE35C, 0xE37B, 0xE385}, 0xD91E, 0xCDE6, 0xCE42,
                      0xDE93, 0xDE99, 0xDEBA, 0xD5A5, 0xDA21, 0x8542, 0xEBD6, 0xEC82, 0xECA5, 0xC047, 0x9413, 0x88AE, 0xB9C5};
constexpr Sites kSmb2j{0xBE61, 0x60E7, 0x8DA8, 0x8DB0, 0x8D93, 4, 0x9357, 0x91FA, 0x9230, 0xA2E6, 0x6E53, 0x6664, 0x8C8D, 0xBCA1, 0xBEDD, 0xBF0F,
                       0x7B58, 0x7B86, 0xAF3A, 0xAF2D, 0xAFA7, 0xAFC0, 0xAFC5, {0xAFE7, 0xAFFA, 0xB019, 0xB023}, 0xA579, 0x9A1B, 0x9A77,
                       0xAB16, 0xAB1C, 0xAB3D, 0xA1DF, 0xA68A, 0x64A0, 0xB8B1, 0xB95D, 0xB980, 0x8C23, 0x7224, 0x678B, 0x8590};

// The Lost Levels' wind (SM2DATA2 and SM2DATA4): STA Sprite_X_Position,Y of a leaf (12 of them,
// screen x 0-255 only, blown round and round).
constexpr uint16_t kLeafX = 0xC575;

// The whole wide picture is in play (the game's 8-bit screen positions only cover the original
// 256 px, so each place that uses one is told the full position):
//  - an area's first screen starts kShift px further right, so the picture begins where the
//    original's did, and the player can walk to its left edge, like on every later screen;
//  - what counts as off screen (hiding, hits, shooting, removal) goes by the wide picture;
//  - hit boxes are compared by their real distance;
//  - enemies appear kSpawn px past the right edge (originally 48), so beyond the picture. The
//    level is loaded 97-128 px past it; what stands further out than that waits (frozen) until
//    there's ground under it.
constexpr int kShift = 71, kSpawn = 96, kEdge = 72;

int screen_left(const uint8_t* ram) { return ram[0x071A] * 256 + ram[0x071C]; }
void set_edges(uint8_t* ram, int left, int right) {
    ram[0x071A] = uint8_t(left >> 8), ram[0x071C] = uint8_t(left);
    ram[0x071B] = uint8_t(right >> 8), ram[0x071D] = uint8_t(right);
}
// Level x up to which the game has its columns loaded.
int loaded(const uint8_t* ram) { return (ram[0x0725] * 16 + ram[0x0726]) * 16; }
int object_x(const uint8_t* ram, int obj) { return ram[0x6D + obj] * 256 + ram[0x86 + obj]; }
int free_slots(const uint8_t* ram) {
    int n = 0;
    for (int i = 0; i < 5; ++i) n += ram[0x0F + i] == 0;
    return n;
}
// A one-screen room (bonus rooms): the game stops the screen before it ever scrolled.
bool one_screen(const nes::Ppu::WideScratch& s, const uint8_t* ram) {
    return ram[0x0770] == 1 && !s.shifted && ram[0x0723] && s.area_left == screen_left(ram);
}
// The right edge of the original's first screen of this area (or the screen's now, if it isn't known).
int first_right(const nes::Ppu::WideScratch& s, const uint8_t* ram) {
    return s.area_left >= 0 ? int(s.area_left) + 255 : ram[0x071B] * 256 + ram[0x071D];
}
// Not while a level is being loaded (the world and lives screen).
template <class SitesT>
bool showing_level(const SitesT& S, const uint8_t* ram) { return ram[0x0770] != 1 || ram[0x0772] >= S.play; }
// How far left the player can go.
int left_limit(const nes::Ppu::WideScratch& s, const uint8_t* ram) {
    const int left = screen_left(ram);
    if (one_screen(s, ram)) return left;
    return std::max(left - int(s.view_ext), s.area_left < 0 ? left : int(s.area_left));
}
void set_carry(nes::Cpu& c, bool on) { c.p = uint8_t((c.p & ~nes::Cpu::C) | (on ? nes::Cpu::C : 0)); }

void erase_enemy(uint8_t* ram, int i) {  // EraseEnemyObject
    for (int a : {0x0F, 0x16, 0x1E, 0x0110, 0x0796, 0x0125, 0x03C5, 0x078A}) ram[a + i] = 0;
}

// Anything that finds no free slot while it's near the right edge is skipped for good, and the
// wider picture keeps things longer. The special objects (warp zone, frenzy stops, Toad, ...)
// may not be lost (1-2's warp zone releases the screen): the leftmost thing makes room.
void make_room(Nes& n) {
    uint8_t* ram = n.ram();
    if (ram[0x0770] != 1 || free_slots(ram) > 0) return;
    const uint16_t at = uint16_t((ram[0xE9] | ram[0xEA] << 8) + ram[0x0739]);
    const uint8_t b0 = n.mapper()->cpu_read(at, 0), b1 = n.mapper()->cpu_read(uint16_t(at + 1), 0);
    if (b0 == 0xFF || (b0 & 0x0F) >= 0x0E) return;
    const uint8_t id = b1 & 0x3F;
    if (!(id >= 0x30 && id < 0x37) && id < 0x3F && !(id >= 0x14 && id <= 0x18)) return;
    const int page = ram[0x073A] + ((b1 & 0x80) && !ram[0x073B] ? 1 : 0), x = page * 256 + (b0 & 0xF0);
    const int left = screen_left(ram);
    if (x > left + 255 + 48 || x < left + 255) return;
    int victim = -1, vx = left + 64;
    for (int i = 0; i < 5; ++i) {
        const uint8_t vid = ram[0x16 + i];
        if (ram[0x0F + i] & 0x80 || vid == 0x2D || vid == 0x35 || (vid >= 0x2F && vid <= 0x34)) continue;
        if (object_x(ram, i + 1) < vx) vx = object_x(ram, i + 1), victim = i;
    }
    if (victim >= 0) erase_enemy(ram, victim);
}

// Bullet Bills only use slots 0-2, which the wider picture fills more often: a walker there moves
// to slot 3 or 4 if one of those is free.
void make_cannon_room(Nes& n) {
    uint8_t* ram = n.ram();
    const auto& s = n.ppu().wide_scratch;
    if (!ram[0x0F] || !ram[0x10] || !ram[0x11] || (ram[0x12] && ram[0x13])) return;
    bool any = false;
    for (int k = 0; k < 6; ++k) any |= ram[0x046B + k] != 0;  // (Cannon_PageLoc)
    if (!any) return;
    const int to = ram[0x12] ? 4 : 3;
    for (int i = 2; i >= 0; --i) {
        const uint8_t id = ram[0x16 + i];
        if (ram[0x0F + i] != 1 || !(id <= 0x03 || id == 0x06 || (id >= 0x0E && id <= 0x10)) || ram[0x0110 + i]) continue;
        if ((s.frozen >> i & 1) || n.ppu().ability.carry == i + 1) continue;
        for (int a : {0x0F, 0x16, 0x1E, 0x46, 0x58, 0x6E, 0x87, 0xA0, 0xB6, 0xCF, 0x0117, 0x011E, 0x0125, 0x012C, 0x0388, 0x03C5,
                      0x03D8, 0x0401, 0x0417, 0x0434, 0x0491, 0x049A, 0x078A, 0x0796})
            ram[a + to] = ram[a + i];
        for (int k = 0; k < 4; ++k) ram[0x04B0 + to * 4 + k] = ram[0x04B0 + i * 4 + k];
        erase_enemy(ram, i);
        return;
    }
}

template <const Sites& S>
void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    if (pc == S.rel_pos && code_is(n, pc, {0x99, 0xAD, 0x03})) {
        note_relative(n, cpu.y, object_x(ram, cpu.x) - screen_left(ram), cpu.a);
    } else if (pc == S.offs_in && code_is(n, pc, {0xA0, 0x01, 0xB9, 0x1C, 0x07})) {
        // Off screen: past the wide picture.
        if (!s.edges) {
            s.edges = 1;
            s.edge_save = {ram[0x071A], ram[0x071B], ram[0x071C], ram[0x071D]};
            const int left = screen_left(ram), right = ram[0x071B] * 256 + ram[0x071D];
            set_edges(ram, left - kEdge, right + kEdge);
        }
    } else if (pc == S.offs_out && code_is(n, pc, {0x60}) && s.edges == 1) {
        ram[0x071A] = s.edge_save[0], ram[0x071B] = s.edge_save[1], ram[0x071C] = s.edge_save[2], ram[0x071D] = s.edge_save[3];
        s.edges = 0;
    } else if (pc == S.clamp_in && code_is(n, pc, {0xA2, 0x00})) {
        // Where the player is stopped: the picture's edges.
        s.edges = 2;
        s.edge_save = {ram[0x071A], ram[0x071B], ram[0x071C], ram[0x071D]};
        const int right = ram[0x071B] * 256 + ram[0x071D], wide_by = one_screen(s, ram) ? 0 : s.view_ext;
        set_edges(ram, left_limit(s, ram), right + wide_by);
    } else if (pc == S.clamp_out && code_is(n, pc, {0xA9, 0x00, 0x8D, 0xA1, 0x03})) {
        if (s.edges == 2) ram[0x071A] = s.edge_save[0], ram[0x071B] = s.edge_save[1], ram[0x071C] = s.edge_save[2], ram[0x071D] = s.edge_save[3];
        s.edges = 0;
    } else if (pc == S.player_rel && code_is(n, pc, {0x85, 0x05})) {
        // Where he is on the screen, for scrolling: left of it counts as its left edge.
        ram[0x0755] = uint8_t(std::clamp(object_x(ram, 0) - screen_left(ram), 0, 255));
    } else if (pc == S.box && code_is(n, pc, {0x86, 0x00, 0xB9, 0xB8, 0x03}) && cpu.x < 24) {
        const int k = cpu.x, at = object_x(ram, k);
        const int x = at + s8(ram[(0x03AD + cpu.y) & 0x7FF] - uint8_t(at - screen_left(ram)));  // as it was when its place on the screen was worked out
        const int table = rd(pc + 0x1B) | rd(pc + 0x1C) << 8;  // ADC BoundBoxCtrlData,X
        const int ctrl = ram[0x0499 + k] * 4;
        s.box_l[size_t(k)] = x + int8_t(rd(table + ctrl));
        s.box_r[size_t(k)] = x + int8_t(rd(table + ctrl + 2));
        s.box_ok |= 1u << k;
    } else if (pc == S.box_off && code_is(n, pc, {0x99, 0xB0, 0x04})) {
        s.box_ok &= ~(1u << ((cpu.y / 4 + 1) & 31));
    } else if ((pc == S.box_end1 || pc == S.box_end2) && code_is(n, pc, {0xA6, 0x08, 0x60})) {
        // (the game pins boxes to the original screen's edges)
        const unsigned k = cpu.y / 4;
        if (k < 24 && (s.box_ok >> k & 1)) {
            ram[0x04AC + cpu.y] = uint8_t(s.box_l[k] - screen_left(ram));
            ram[0x04AE + cpu.y] = uint8_t(s.box_r[k] - screen_left(ram));
        }
    } else if (pc == S.core && code_is(n, pc, {0x84, 0x06, 0xA9, 0x01})) {
        // Two boxes tested against each other: side by side, by their real distance.
        const unsigned a = cpu.x / 4, b = cpu.y / 4;
        s.core_on = 0;
        if (a < 24 && b < 24 && a != b && (s.box_ok >> a & 1) && (s.box_ok >> b & 1)) {
            s.core_on = 1, s.core_x = cpu.x, s.core_y = cpu.y;
            s.core_save = {ram[0x04AC + cpu.x], ram[0x04AE + cpu.x], ram[0x04AC + cpu.y], ram[0x04AE + cpu.y]};
            const int origin = s.box_l[a] - 100;
            ram[0x04AC + cpu.x] = uint8_t(s.box_l[a] - origin), ram[0x04AE + cpu.x] = uint8_t(std::clamp(s.box_r[a] - origin, 0, 250));
            ram[0x04AC + cpu.y] = uint8_t(std::clamp(s.box_l[b] - origin, 1, 254));
            ram[0x04AE + cpu.y] = uint8_t(std::clamp(s.box_r[b] - origin, 1, 254));
        }
    } else if ((pc == S.core_end[0] || pc == S.core_end[1] || pc == S.core_end[2] || pc == S.core_end[3]) && s.core_on) {
        s.core_on = 0;
        ram[0x04AC + s.core_x] = s.core_save[0], ram[0x04AE + s.core_x] = s.core_save[1];
        ram[0x04AC + s.core_y] = s.core_save[2], ram[0x04AE + s.core_y] = s.core_save[3];
    } else if (pc == S.side && code_is(n, pc, {0x90})) {
        if (cpu.x < 6) set_carry(cpu, object_x(ram, 0) >= object_x(ram, cpu.x + 1));
    } else if (pc == S.bar_far && code_is(n, pc, {0xC9, 0x59})) {
        if (cpu.a > 128) cpu.a = uint8_t(256 - cpu.a);
    } else if (pc == S.bar_hit && code_is(n, pc, {0xC9, 0xF0})) {
        const int i = ram[0x08];
        if (i < 6) {
            const int piece = object_x(ram, i + 1) + s8(ram[0x06] - ram[0x03AE]);
            cpu.a = std::abs(piece - object_x(ram, 0)) > 100 ? 0xFF : 0;
        }
    } else if (pc == S.climb_in && code_is(n, pc, {0xA5, 0x86})) {
        s.climb_x = object_x(ram, 0);
    } else if (pc == S.climb_rel && code_is(n, pc, {0xC9, 0x10})) {
        cpu.a = uint8_t(std::clamp(s.climb_x - left_limit(s, ram), 0, 255));
    } else if (pc == S.climb_page && code_is(n, pc, {0x85, 0x6D})) {
        int page = s.climb_x >> 8;
        for (int p = page - 1; p <= (s.climb_x >> 8) + 1; ++p)
            if (std::abs(p * 256 + ram[0x86] - s.climb_x) < std::abs(page * 256 + ram[0x86] - s.climb_x)) page = p;
        cpu.a = uint8_t(std::max(0, page));
    } else if ((pc == S.float1 || pc == S.float2) && code_is(n, pc, {0x9D, 0x17, 0x01}) && cpu.x < 6) {
        s.float_x[cpu.x] = int16_t(object_x(ram, pc == S.float1 ? 0 : cpu.x + 1) - screen_left(ram));
    } else if (pc == S.float_draw && code_is(n, pc, {0x99, 0x03, 0x02}) && cpu.x < 6) {
        note_relative(n, 7, s.float_x[cpu.x] + s8(cpu.a - uint8_t(s.float_x[cpu.x])), cpu.a);
    } else if ((pc == S.block_x || pc == S.chunk1_x) && code_is(n, pc, {0xAD, 0xB1, 0x03})) {
        // (the game works out a block's place and its second piece's together: say whose sprites these are)
        s.rel_last = 4;
    } else if (pc == S.chunk2_x && code_is(n, pc, {0xAD, 0xB2, 0x03})) {
        s.rel_last = 5;
    } else if (pc == kLeafX && code_is(n, uint16_t(pc - 3), {0xBD, 0x38, 0xC5, 0x99, 0x03, 0x02})) {
        s.hud_next = 1;  // (this write is a leaf's)
    } else if (pc == S.init_page && code_is(n, pc, {0x8D, 0x1A, 0x07})) {
        s.area_left = cpu.a * 256;
        s.shifted = s.edges = s.frozen = s.core_on = 0;
        s.waiting = {};
        s.box_ok = 0;
    } else if (pc == S.loop_page && code_is(n, pc, {0x8D, 0x1A, 0x07})) {
        if (s.area_left > 0) s.area_left = std::max(0, s.area_left - 1024);
        s.waiting = {};
    } else if (pc == S.init_dec && code_is(n, pc, {0xCE, 0x1E, 0x07}) && ram[0x071E] == 0) {
        // The area's first 24 columns are in. 4 more, then the screen starts kShift px along (as
        // if it had scrolled there: the next columns load where they always would). Not on the
        // title, nor in rooms that don't scroll.
        if (!s.shifted && ram[0x0770] == 1 && !ram[0x0723]) {
            s.shifted = 1;
            ram[0x071E] = 2;
        } else if (s.shifted == 1) {
            s.shifted = 2;
            ram[0x071C] = ram[0x073F] = kShift;
            ram[0x073D] = kShift & 31;
            const int right = screen_left(ram) + 255;
            ram[0x071B] = uint8_t(right >> 8), ram[0x071D] = uint8_t(right);
        }
    } else if (pc == S.dma && code_is(n, pc, {0x8D, 0x14, 0x40})) {
        // Left of where the area was entered nothing is loaded: the terrain of its first column
        // repeats (Block_Buffer_1 and 2, $0500 and $05D0, 16 columns by 13 rows of 16 px from
        // line 32; scenery isn't in them), while that column is still there. The status bar is
        // lines 0-31.
        const int left = screen_left(ram);
        if (s.area_left < 0) s.area_left = left;  // (switched on in the middle of an area)
        const int col = (s.area_left >> 4) & 31;
        uint16_t terrain = 0;
        for (int r = 0; r < 13 && showing_level(S, ram); ++r)
            if (ram[0x0500 + (col >> 4) * 0xD0 + r * 16 + (col & 15)]) terrain |= uint16_t(1 << (r + 2));
        buffer_done(n, uint16_t(cpu.a << 8), int(s.area_left) - left, terrain, nes::WideInfo::kNone, 32, false);
    } else if (pc == S.skip_test && code_is(n, pc, {0xCD, 0x1D, 0x07})) {
        // Nothing has been passed by on an area's first screen, which starts further along.
        s.skip_on = screen_left(ram) == s.area_left + kShift && s.shifted;
        if (s.skip_on) {
            s.skip_save = {ram[0x071B], ram[0x071D]};
            const int right = first_right(s, ram);
            ram[0x071B] = uint8_t(right >> 8), ram[0x071D] = uint8_t(right);
        }
    } else if (pc == uint16_t(S.skip_test + 8) && code_is(n, pc, {0xB0}) && s.skip_on) {
        ram[0x071B] = s.skip_save[0], ram[0x071D] = s.skip_save[1];
        s.skip_on = 0;
    } else if ((pc == S.spawn_test && code_is(n, pc, {0xA5, 0x07, 0xD5, 0x87})) ||
               (pc == S.spawn_test_end && code_is(n, pc, {0x90}) && s.spawn_moved)) {
        // Not the special objects that aren't seen (springs, warp zone, frenzy stops: ids $30-$36,
        // $3F+, but Toad, $35): they act where they always did. Groups (2-3 enemies, placed at the
        // right edge): further, so they still stand where they always did.
        if (pc == S.spawn_test) {
            const uint8_t id = rd((ram[0xE9] | ram[0xEA] << 8) + cpu.y + 1) & 0x3F;
            const bool group = id >= 0x37 && id <= 0x3E;
            int by = id < 0x30 || id == 0x35 ? kSpawn - 48 : 0;
            if (group) by = kSpawn, s.group = ((id - 0x37) & 1) ? 3 : 2;
            add16(ram, 0x06, 0x07, by);
            s.spawn_moved = uint8_t(by);
        } else {
            add16(ram, 0x06, 0x07, -int(s.spawn_moved));  // as the game left it
            s.spawn_moved = 0;
        }
    } else if (pc == S.group_right && code_is(n, pc, {0xA0, 0x02})) {
        // (the original places it at the right edge, when that is 48 px left of its place in the data)
        const int x = ram[0x08] & 7, at = std::max(ram[0x6E + x] * 256 + ram[0x87 + x] - 48, first_right(s, ram));
        ram[0x02] = uint8_t(at >> 8), ram[0x03] = uint8_t(at);
        for (int k = free_slots(ram); k < s.group; ++k)  // (as many as there are slots are made here)
            for (auto& w : s.waiting)
                if (!w.x) {
                    w.x = at + k * 24, w.id = ram[0x01], w.y = ram[0x00];
                    break;
                }
    } else if (pc == S.flame_right && code_is(n, pc, {0x4C, uint8_t(S.flame_jmp), uint8_t(S.flame_jmp >> 8)})) {
        add16(ram, uint16_t(0x6E + cpu.x), uint16_t(0x87 + cpu.x), kEdge);
    } else if (pc == S.enemies && code_is(n, pc, {0xB5, 0x0F, 0x48, 0x0A}) && cpu.x < 6) {
        const int i = cpu.x;
        if (i == 0) make_room(n);
        if (i < 5 && ram[0x0F + i] == 0) {
            for (auto& w : s.waiting) {
                if (!w.x) continue;
                const int x = w.x;
                w.x = 0;
                if (x < screen_left(ram) + 256 + kEdge || ram[0x0770] != 1) continue;  // too late: it would be seen appearing
                erase_enemy(ram, i);  // (its other variables); then as InitNormalEnemy / InitGoomba
                ram[0x0F + i] = 1, ram[0x16 + i] = w.id, ram[0xB6 + i] = 1, ram[0xCF + i] = w.y;
                ram[0x6E + i] = uint8_t(x >> 8), ram[0x87 + i] = uint8_t(x);
                ram[0x58 + i] = ram[0x076A] ? 0xF4 : 0xF8;
                ram[0x049A + i] = w.id == 0x06 ? 9 : 3, ram[0x46 + i] = 2;
                ram[0xA0 + i] = ram[0x0434 + i] = 0;
                break;
            }
        }
        const uint8_t bit = uint8_t(1 << i);
        // (a flag with bit 7 belongs to the slot in its low bits and does nothing while that one
        // lives: its own, until it's thawed)
        const bool out = object_x(ram, i + 1) > loaded(ram) - 16;
        if (s.frozen & bit) {
            if (ram[0x0F + i] != (0x80 | i)) s.frozen &= uint8_t(~bit);
            else if (!out) ram[0x0F + i] = 1, s.frozen &= uint8_t(~bit);
        } else if (i < 5 && ram[0x0F + i] == 1 && ram[0x16 + i] <= 0x14 && ram[0x16 + i] != 0x0D && out) {
            ram[0x0F + i] = uint8_t(0x80 | i), s.frozen |= bit;
        }
    } else if (pc == S.cannons && code_is(n, pc, {0xB5, 0x0F})) {
        if (cpu.x == 2) make_cannon_room(n);
    } else if (pc == S.despawn && code_is(n, pc, {0xB5, 0x87})) {
        // Out of the wide picture. (The bound on the left is 72 px out, but 16 px for Hammer Bros.
        // and Piranha Plants.)
        const uint8_t id = ram[0x16 + cpu.x];
        add16(ram, 0x00, 0x01, id == 0x05 || id == 0x0D ? -kEdge : id >= 0x24 ? -56 : -24);
        add16(ram, 0x02, 0x03, 40);
    }
}
// Left of where a place starts (the title, rooms that don't scroll; terrain: see the dma hook): the
// scenery goes on, which repeats every 48 columns of the level. Hills, clouds and the like aren't cut.
template <const Sites& S>
void fill(Nes& n, nes::FrameCapture& c) {
    const uint8_t* ram = n.ram();
    const auto& s = n.ppu().wide_scratch;
    const int type = ram[0x0742], ram_x = screen_left(ram);
    if (!c.wide.valid || s.area_left < 0 || type < 1 || type > 3 || !showing_level(S, ram) || ram[0x0770] > 1) return;
    const nes::LineScroll at = nes::line_scroll(c, 200);
    if (!at.rendering) return;
    const int left = ram_x + int8_t(uint8_t(at.x - ram_x));
    if (left - s.area_left >= kEdge) return;
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    auto word = [&](int a) { return rd(a) | rd(a + 1) << 8; };
    if (rd(S.scenery) != 0xAD || rd(S.scenery + 0x10) != 0x79 || rd(S.metatiles + 0x2F) != 0xB9) return;
    const int data = word(S.scenery + 0x18) + rd(word(S.scenery + 0x11) + type), things = word(S.scenery + 0x33);
    for (int k = 1; k <= 5; ++k) {
        const int col = s.area_left / 16 - k, b = rd(data + (col + 48) % 48);
        if (!b) continue;
        for (int r = 0; r < 3 && (b >> 4) + r < 11; ++r) {
            const int row = (b >> 4) + r, m = rd(things + ((b & 15) - 1) * 3 + r);
            if (!m || (c.wide.start_terrain >> (row + 2) & 1)) continue;
            const int tiles = rd(word(S.metatiles + 0x30) + (m >> 6)) | rd(word(S.metatiles + 0x35) + (m >> 6)) << 8;
            for (int t = 0; t < 4; ++t) {  // upper left, lower left, upper right, lower right
                if (c.extra_count >= nes::FrameCapture::kExtras) return;
                auto& e = c.extra[size_t(c.extra_count++)];
                e = {};
                e.x = int16_t(col * 16 - left + (t >> 1) * 8), e.y = int16_t(32 + row * 16 + (t & 1) * 8);
                e.tile = rd(tiles + (m & 63) * 4 + t), e.palette = uint8_t(m >> 6), e.bg = true;
            }
        }
    }
}

std::vector<uint16_t> pcs(const Sites& s) {
    return {s.skip_test, uint16_t(s.skip_test + 8), s.rel_pos, s.dma, s.spawn_test, s.spawn_test_end, s.group_right, s.flame_right, s.despawn, s.init_page, s.init_dec, s.loop_page,
            s.player_rel, s.offs_in, s.offs_out, s.clamp_in, s.clamp_out, s.box, s.box_off, s.box_end1, s.box_end2, s.core,
            s.core_end[0], s.core_end[1], s.core_end[2], s.core_end[3], s.side, s.bar_far, s.bar_hit, s.climb_in, s.climb_rel, s.climb_page,
            s.float1, s.float2, s.float_draw, s.block_x, s.chunk1_x, s.chunk2_x, s.enemies, s.cannons, kLeafX};
}

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    auto& s = n.ppu().wide_scratch;
    buffer_write(n, addr, v, true);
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
constexpr uint8_t kCardTiles = 0x5E, kPSwitchTiles = 0x3E;  // banks of background tiles
constexpr uint32_t kLevelTiles = 30 * 0x2000 + 0x03FC;      // PRG030 $83FC: a level's (the first of 4 steps of their animation)

// Objects (Southbird's names): Objects_State $0661,X; Objects_X/XHi $91/$76,X; SpriteX $AC,X;
// SprHVis $0651,X (a bit per 8-px column off the original screen). 5 ordinary slots (0-4).
// Many routines read SprHVis to decide things (hits, shooting, removal) and keep doing so;
// only the shared drawing code is told otherwise.
constexpr uint16_t kRel1 = 0xD561, kRel2 = 0xD5A4;  // PRG000: STA Objects_SpriteX,X (A: X - scroll)
constexpr uint16_t kDrawVis = 0xD5C9;               // PRG000 drawing: STA $07, with SprHVis in A
// What counts as on screen, for everything: each column of an object against the screen's edges
// ($0E/$0F: its x; A and the flags: that less the scroll, high byte; BEQ: it's on it).
constexpr uint16_t kVis = 0xD7D3;
// Boxes of two objects tested against each other are 8 bits: the first's and the second's
// (LDA Objects_SpriteX,X), and the test (LDY #0). Player tests say so by where they return to.
constexpr uint16_t kBoxA = 0xD93A, kBoxB = 0xD960, kBoxTest = 0xD97B;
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
// Wider than the view, and not vertical.
bool wide_level(const uint8_t* ram) { return ram[0x070A] != 0 && ram[0x03EF] == 0 && (ram[0x22] + 1) * 256 >= kView; }
int free_slots(const uint8_t* ram) {
    int n = 0;
    for (int i = 0; i < 5; ++i) n += ram[0x0661 + i] == 0;
    return n;
}

// The level's object list, sorted by column: $7B41 + 3k: id (end: $FF), column (screen:column),
// y; $7B10 + k: bit 7: there (or dead). The first of each screen: $7B00 + screen.
// The game tests one column of it per frame, at the edge of the screen it's moving toward. Here
// objects come in past the view's edges instead, and the game's own test only adds what's still
// missing because every slot was in use. (Objects whose place is in view, gone because they
// walked out of it, wait until it has been out of view, as on the original screen.)
constexpr int kListMax = 46;
constexpr int kOutL = 64, kOutR = 48;  // how far out of view they stay

// How far above or below what's shown (192 lines of the level) a level y is.
int out_vertically(const uint8_t* ram, int y) {
    const int top = ram[0x0542] * 256 + ram[0x0543];
    return std::max({0, top - 32 - y, y - (top + 208)});
}
int place_y(Nes& n, int place) {
    const uint8_t v = n.mapper()->cpu_read(uint16_t(0x7B43 + 3 * place), 0);
    return (v >> 4) * 256 + (v & 15) * 16;
}

// Makes room for one coming in, so far out of view, at the right or left: what's least likely to
// be seen goes. Returns its slot, or -1.
int make_room(Nes& n, int newcomer, bool at_right) {
    uint8_t* ram = n.ram();
    const int left = view_left(ram);
    int best = -1, best_d = 0;
    for (int i = 0; i < 5; ++i) {
        const uint8_t id = ram[0x0671 + i], state = ram[0x0661 + i];
        if (state < 2 || state == 4 || id == 0x58 || id == 0x4F || id == 0x6A || id == 0x61 || id == 0x59) continue;  // (held; these hold a second slot)
        const int at = ram[0x76 + i] * 256 + ram[0x91 + i], y = int16_t(ram[0x88 + i] * 256 + ram[0xA3 + i]);
        const int off_l = left - 16 - at, off_r = at - (left + kView), wide = id < 0x40 ? 16 : 0;  // (platforms)
        int d = 0;
        if (std::max(off_l, off_r) > 0) {
            const bool same = (off_r > off_l) == at_right;
            d = std::max(off_l, off_r) - wide - (same ? newcomer + 16 : 16);
        } else if (state < 6 && id >= 0x40 && !(id >= 0x82 && id <= 0x83) && !(id >= 0x8A && id <= 0x8F)) {
            // Well above or below what's shown, and so is the place it would come back to (not
            // platforms, Lakitus and Thwomps).
            const uint8_t place = ram[0x0659 + i];
            if (place < kListMax && out_vertically(ram, place_y(n, place)) >= 32) d = out_vertically(ram, y) - 64;
        }
        if (state >= 6 && (d > 0 || off_l > 0 || off_r > 0 || out_vertically(ram, y) > 0)) d += 1000;  // (dead)
        if (d > best_d) best = i, best_d = d;
    }
    if (best < 0) return -1;
    const uint8_t from = ram[0x0659 + best];
    if (from < kListMax && ram[0x0661 + best] < 6) {
        const uint16_t flag = uint16_t(0x7B10 + from);
        n.mapper()->cpu_write(flag, n.mapper()->cpu_read(flag, 0) & 0x7F);
        if (out_vertically(ram, place_y(n, from)) >= 32) n.ppu().wide_scratch.box_r[size_t(from >> 5)] |= int32_t(1u << (from & 31));  // (comes back unseen)
    }
    ram[0x0661 + best] = 0;
    return best;
}

void spawn_column(Nes& n) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    const int ret = ram[0x100 | uint8_t(cpu.s + 1)] | ram[0x100 | uint8_t(cpu.s + 2)] << 8;
    if (ret == 0xBF57 || ret == 0xBF5A || !wide_level(ram)) {  // the first spawn, as the level loads
        s.swept_valid = s.view_pass = 0;
        return;
    }
    // Bits by place in the list: those that couldn't come in, and those in view as it opens.
    auto bit = [&](int first, int at) { return (s.box_r[size_t(first + (at >> 5))] >> (at & 31)) & 1; };
    auto set = [&](int first, int at, bool on) {
        int32_t& w = s.box_r[size_t(first + (at >> 5))];
        w = int32_t(on ? uint32_t(w) | 1u << (at & 31) : uint32_t(w) & ~(1u << (at & 31)));
    };
    const int left = view_left(ram);
    const bool opens = !s.swept_valid || std::abs(left - s.swept_left) > 64;
    if (opens) s.box_r[0] = s.box_r[1] = s.box_r[2] = s.box_r[3] = 0;
    s.swept_valid = 1;
    s.swept_left = int16_t(left);
    const bool own_turn = s.view_pass != 0;  // at least every other frame is the game's
    s.view_pass = 0;
    int col = -1, col_d = 0;
    bool right = false, card = false;
    for (int i = 0; i < kListMax; ++i) {
        const uint8_t id = n.mapper()->cpu_read(uint16_t(0x7B41 + 3 * i), 0);
        if (id == 0xFF) break;
        if (id >= 0xB4) continue;  // events (auto-scroll starts and the like): the game's own time only
        const int at = n.mapper()->cpu_read(uint16_t(0x7B42 + 3 * i), 0) * 16;
        const bool gone = !(n.mapper()->cpu_read(uint16_t(0x7B10 + i), 0) & 0x80);
        const bool in = at > left - 32 && at < left + kView;
        if (opens && gone && in) set(2, i, true);
        if (!gone || at <= left - kOutL || at >= left + kView + kOutR) set(0, i, false), set(2, i, false);
        if (!gone) continue;
        const bool to_l = !in && at <= left - 32 && at > left - kOutL + 2 && ram[0x5B];
        const bool to_r = !in && at >= left + kView && at < left + kView + kOutR - 2 && !ram[0x5B];
        // Missed for want of a slot: later, where that can't be seen. (An upright Piranha Plant
        // starts out of sight in its pipe.)
        const bool plant = id >= 0xA0 && id < 0xA8 && !(id & 1);
        const bool unseen = in && bit(0, i) && (plant || out_vertically(ram, place_y(n, i)) >= 32);
        if (!to_l && !to_r && !bit(2, i) && !unseen) continue;
        if (id != 0x41 && free_slots(ram) == 0) {
            set(0, i, true);  // (it may come in later, at the game's own edge)
            set(2, i, false);
            if (!to_l && !to_r) continue;
        }
        // Nearest to the view first; those that can wait last.
        const int d = to_l ? left - 32 - at : to_r ? at - (left + kView) : bit(2, i) ? 100 : 200;
        if (col < 0 || d < col_d) col = at, col_d = d, right = to_r, card = id == 0x41;
    }
    if (col < 0 || own_turn) return;
    if (!card && free_slots(ram) == 0 && make_room(n, col_d, right) < 0) return;
    s.view_pass = 1;
    ram[0x05] = uint8_t(col);
    cpu.a = uint8_t(col >> 8);
}
// The list's place Y, about to be added in the game's own test: not if it's in view, unless it
// couldn't come in before.
bool own_spawn(Nes& n, int place) {
    const uint8_t* ram = n.ram();
    const auto& s = n.ppu().wide_scratch;
    if (!s.swept_valid || !wide_level(ram) || place < 0 || place >= kListMax) return true;
    if (n.mapper()->cpu_read(uint16_t(0x7B41 + 3 * place), 0) == 0x41) return true;  // the goal card: never without it
    const int at = n.mapper()->cpu_read(uint16_t(0x7B42 + 3 * place), 0) * 16, left = view_left(ram);
    if (at <= left - 32 || at >= left + kView) return true;
    return (s.box_r[size_t(place >> 5)] >> (place & 31)) & 1;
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
constexpr uint16_t kBallHitsMario = 0xB40B;  // CMP #$14: a cannonball's own test (he can stomp those)
// Objects that test Mario against one of their sprites, in 8 bits (X: the object): PRG003, CMP #$10;
// PRG005 (the turning platforms), CMP #$09.
constexpr uint16_t kSpriteHit3 = 0xBD49, kSpriteHit5 = 0xB2BC;
constexpr uint16_t kProjWall = 0xAE77;   // ADC #$00 (A: the scroll's high byte; carry from the low)
// Mario's fireballs and hammers aren't among those slots (PlayerProj_ID $7CE1,X, XLo $7CE5,X, 2 of
// them): the same for them.
constexpr uint16_t kBall = 0xA333;       // PRG007: LDA PlayerProj_ID,X, each one's start
constexpr uint16_t kBurstX = 0xA72D;     // PRG007: STA Sprite_RAM+3,Y, a burst's first x
constexpr uint16_t kBallX = 0xA418;      // PRG007: STA Sprite_RAM+3,Y, a fireball's or hammer's
constexpr uint16_t kBallAt = 0xA3F2;     // PRG007: STA $0D (A: x - scroll + 4)
constexpr uint16_t kBallWall = 0xA50F;   // PRG007: ADC #$00 (A: the scroll's high byte; carry from the low)
constexpr uint16_t kBallHit = 0xA64E;    // PRG007: BNE (object Y can't be hit)
constexpr uint16_t kBallEdge = 0xA3E6;  // PRG007: CMP #$13 (A: x - scroll + 11; below: at an edge)
// Firing: an object's "any of me off screen?" ($DD54) when asked by the code that fires, one
// that reads SprHVis itself, and the cannons' checks. Only outside auto-scrollers (where
// there's only so much room to dodge).
constexpr uint16_t kAnyOff = 0xDD57;                      // ORA Objects_SprVVis,X (A: SprHVis)
constexpr uint16_t kSpit = 0xA5E6, kSpitNo = 0xA61B;      // PRG004: LDA SprHVis,X / BNE ...; LDY #$05
constexpr uint16_t kCannonHi[] = {0xBC2B, 0xBE03, 0xBF4A};  // SBC Horz_Scroll_Hi (A: the cannon's)
constexpr uint16_t kCannonLo[] = {0xBC35, 0xBE10, 0xBF61};  // CMP: the cannon near an edge?

bool in_level(const uint8_t* ram) { return ram[0x070A] != 0 && ram[0x03EF] == 0; }
bool may_fire_outside(const uint8_t* ram, int level_x) {  // never when Mario seems near only in 8 bits
    const int left = view_left(ram), mario = ram[0x75] * 256 + ram[0x90];
    return in_level(ram) && int8_t(ram[0x05FC]) <= 0 && level_x > left - 8 && level_x < left + kView - 8 && std::abs(level_x - mario) < 200;
}

// STA SpecialObj_XLo,Y as something fires: X: the object, or (PRG007) $CD: the cannon.
constexpr uint8_t kPlacedProj = 0xFE;  // (proj_id) fired just now
constexpr uint16_t kCannonFires[] = {0xBC06, 0xBE77};
constexpr uint16_t kObjectFires[] = {0xB049, 0xB11D, 0xA3F1, 0xADFA, 0xAE5E, 0xB63A, 0xA35B, 0xA537, 0xAEFB, 0xB0F6, 0xB1B9, 0xB883, 0xBC8A, 0xA351, 0xA5F8, 0xA625, 0xA9D3, 0xB097, 0xA891, 0xAB05};

// Brings a slot's level x up to date with the game's 8 bits; returns it minus the scroll.
int projectile(Nes& n, int slot) {
    auto& s = n.ppu().wide_scratch;
    const uint8_t* ram = n.ram();
    const uint8_t lo = ram[0x05C9 + slot], id = n.mapper()->cpu_read(uint16_t(0x7FC6 + slot), 0);
    const int scroll = scroll_x(ram);
    if (s.proj_id[size_t(slot)] == kPlacedProj) {  // (proj_x was set as it was fired)
        s.proj_x[size_t(slot)] = int16_t(s.proj_x[size_t(slot)] + s8(lo - s.proj_x[size_t(slot)]));
    } else if (id != s.proj_id[size_t(slot)] && !(s.proj_id[size_t(slot)] && std::abs(s8(lo - s.proj_x[size_t(slot)])) <= 8)) {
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
    if (cpu.y < 8 && code_is(n, pc, {0x99, 0xC9, 0x05})) {
        const int own = ram[0xCD];
        int at = -1;
        for (uint16_t p : kCannonFires)
            if (pc == p && own < 8 && n.mapper()->prg_offset(0xA000) == 7 * 0x2000)
                at = n.mapper()->cpu_read(uint16_t(0x7A2D + own), 0) * 256 + n.mapper()->cpu_read(uint16_t(0x7A35 + own), 0);
        for (uint16_t p : kObjectFires)
            if (pc == p && own < 8 && n.mapper()->prg_offset(0xA000) != 7 * 0x2000 && ram[0x0661 + own]) at = ram[0x76 + own] * 256 + ram[0x91 + own];
        if (at >= 0) {
            s.proj_x[cpu.y] = int16_t(at + s8(cpu.a - at));
            s.proj_id[cpu.y] = kPlacedProj;
            return true;
        }
    }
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
    if ((pc == kSpriteHit3 && x < 8 && code_is(n, pc, {0xC9, 0x10, 0xB0, 0x13, 0xAD, 0x53})) || (pc == kSpriteHit5 && x < 8 && code_is(n, pc, {0xC9, 0x09, 0x90, 0x06, 0xA4}))) {
        if (in_level(ram) && std::abs(int16_t(ram[0x76 + x] * 256 + ram[0x91 + x] - (ram[0x75] * 256 + ram[0x90]))) > 128) cpu.a = 0xFF;
        return true;
    }
    if (x < 8 && ((pc == kProjHit && code_is(n, pc, {0xC9, 0x10, 0xB0, 0x3E})) || (pc == kBallHitsMario && code_is(n, pc, {0xC9, 0x14, 0xB0, 0x36})))) {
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
    auto ball = [&](int slot) {  // up to date with the game's 8 bits; its level x
        const uint8_t lo = n.mapper()->cpu_read(uint16_t(0x7CE5 + slot), 0);
        int32_t& at = s.ball_x[size_t(slot)];
        if (!(s.ball_on >> slot & 1)) {
            const int mario = ram[0x75] * 256 + ram[0x90];  // (thrown by him)
            at = mario + s8(lo - mario);
            s.ball_on |= uint8_t(1 << slot);
        } else {
            at += s8(lo - at);
        }
        return int(at);
    };
    if (pc == kBall && x < 2 && code_is(n, pc, {0xBD, 0xE1, 0x7C, 0xF0})) {
        s.proj_slot = -1;
        if (n.mapper()->cpu_read(uint16_t(0x7CE1 + x), 0)) ball(x);
        else s.ball_on &= uint8_t(~(1 << x));
        return true;
    }
    if (pc == kBallEdge && x < 2 && code_is(n, pc, {0xC9, 0x13, 0xB0, 0x06, 0xA9, 0x00})) {
        if (in_level(ram)) {
            const int at = ball(x), left = view_left(ram);
            cpu.a = at > left - 12 && at < left + kView + 4 ? 0x80 : 0;
        }
        return true;
    }
    if (pc == kBallAt && x < 2 && code_is(n, pc, {0x85, 0x0D, 0xBD, 0xE1, 0x7C})) {
        if (in_level(ram)) cpu.a = uint8_t(ball(x) - scroll_x(ram) + 4);
        return true;
    }
    if (pc == kBallWall && x < 2 && code_is(n, pc, {0x69, 0x00, 0x85, 0x06, 0x0A})) {
        if (in_level(ram)) cpu.a = uint8_t(((ball(x) + 4) >> 8) - (cpu.p & nes::Cpu::C ? 1 : 0));
        return true;
    }
    if (pc == kBallHit && cpu.y < 5 && code_is(n, pc, {0xD0, 0x17, 0xBE, 0x61, 0x06})) {
        const int slot = ram[0xCD];
        if (slot < 2 && in_level(ram) && std::abs(ball(slot) - (ram[0x76 + cpu.y] * 256 + ram[0x91 + cpu.y])) > 100) cpu.p = uint8_t(cpu.p & ~nes::Cpu::Z);
        return true;
    }
    if ((pc == kBallX || pc == kBurstX) && x < 2 && code_is(n, pc, {0x99, 0x03, 0x02})) {
        s.rel_set = 0;
        const int rel = ball(x) - scroll_x(ram);
        note_relative(n, x, rel + s8(cpu.a - rel), cpu.a);
        s.proj_slot = -2;
        return true;
    }
    if (pc == kAnyOff && x < 8 && code_is(n, pc, {0x1D, 0x81, 0x06, 0x60})) {
        const int ret = ram[0x100 | uint8_t(cpu.s + 1)] | ram[0x100 | uint8_t(cpu.s + 2)] << 8;
        const int32_t bank = n.mapper()->prg_offset(0xA000) / 0x2000;
        const bool firing = ret == 0xC456 || (ret == 0xB5F9 && bank == 2) || (ret == 0xB0C3 && bank == 3);
        const int at = ram[0x76 + x] * 256 + ram[0x91 + x], rel = at - scroll_x(ram);
        if (firing && (rel < 0 || rel > 248) && !may_fire_outside(ram, at)) cpu.a = 0xFF;  // (what's in view counts as on screen)
        return true;
    }
    if (pc == kSpit && x < 8 && code_is(n, pc, {0xBD, 0x51, 0x06, 0xD0, 0x30, 0xA0, 0x05})) {
        const int at = ram[0x76 + x] * 256 + ram[0x91 + x], rel = at - scroll_x(ram);
        s.vis_slot = 0xFF;
        if (!ram[0x0651 + x] && (rel < 0 || rel > 248) && !may_fire_outside(ram, at)) s.vis_slot = uint8_t(x), ram[0x0651 + x] = 0xC0;
        return true;
    }
    if (pc == kSpitNo && x < 8 && s.vis_slot == x && n.mapper()->prg_offset(0xA000) == 4 * 0x2000) {
        ram[0x0651 + x] = 0;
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

// Effects, all drawn by PRG007: they keep 8 bits of a place, on the screen (scores $07AD,X,
// coins $7FBA,X, brick pieces and puffs $7FA0,X) or in the level (hit flash $7A48, splashes
// $7F94,X). The layer keeps the rest from when they start: which is next to Mario or an object.
enum Effect { kScore = 0, kCoin = 5, kPiece = 9, kFlash = 12, kSplash = 13 };
struct EffectPc {
    uint16_t pc;
    uint8_t op, lo, hi;  // the instruction there
    uint8_t kind, index; // index: 0 none, 1 X, 2 Y
};
constexpr EffectPc kEffectStart[] = {
    {0xC483, 0x99, 0xAD, 0x07, kScore, 2}, {0xAE47, 0x99, 0xAD, 0x07, kScore, 2}, {0xB472, 0x99, 0xAD, 0x07, kScore, 2},
    {0xC4C4, 0x99, 0xBA, 0x7F, kCoin, 2},
    {0xBC90, 0x8D, 0xA0, 0x7F, kPiece, 0}, {0xAEBE, 0x8D, 0xA0, 0x7F, kPiece, 0}, {0xA5D1, 0x8D, 0xA0, 0x7F, kPiece, 0},
    {0xB874, 0x8D, 0xA0, 0x7F, kPiece, 0}, {0xBEC7, 0x8D, 0xA0, 0x7F, kPiece, 0}, {0xB02E, 0x99, 0xA0, 0x7F, kPiece, 2}, {0xBF35, 0x99, 0xA0, 0x7F, kPiece, 2},
    {0xCD93, 0x8D, 0x48, 0x7A, kFlash, 0}, {0xDB80, 0x8D, 0x48, 0x7A, kFlash, 0},
    {0xC8E7, 0x99, 0x94, 0x7F, kSplash, 2}, {0xB9B6, 0x99, 0x94, 0x7F, kSplash, 2}};
// Moved with the screen (STA), and tested against its right edge (BCS: off it).
constexpr EffectPc kEffectMove[] = {{0xAB24, 0x9D, 0xAD, 0x07, kScore, 1}, {0xAC61, 0x9D, 0xA0, 0x7F, kPiece, 1}, {0xAD51, 0x9D, 0xA0, 0x7F, kPiece, 1}};
constexpr EffectPc kEffectEdge[] = {{0xAB29, 0xB0, 0x9A, 0xBD, kScore, 1}, {0xADEB, 0xB0, 0x5D, 0x9D, kCoin, 1}, {0xAD56, 0xB0, 0xC9, 0x8A, kPiece, 1},
                                    {0xA9BF, 0xB0, 0xE9, 0x99, kSplash, 1}};
constexpr uint16_t kFlashDraw = 0xA285, kPieceDraw1 = 0xACE0, kPieceDraw2 = 0xACF7, kPieceEdge1 = 0xACE8, kPieceEdge2 = 0xACFF;
constexpr uint16_t kEffectDone[] = {0xA2AE, 0xAAAD, 0xAD20, 0xADA7, 0xAE27, 0xAA4C};

// The level x with these low 8 bits next to Mario or an object; -1: none.
int near_something(Nes& n, uint8_t lo) {
    const uint8_t* ram = n.ram();
    const int mario = ram[0x75] * 256 + ram[0x90];
    if (std::abs(s8(lo - mario)) <= 32) return mario + s8(lo - mario);
    int best = -1, best_d = 41;
    for (int i = 0; i < 8; ++i) {
        const int at = ram[0x76 + i] * 256 + ram[0x91 + i], d = std::abs(s8(lo - at));
        if (ram[0x0661 + i] && d < best_d) best_d = d, best = at + s8(lo - at);
    }
    return best;
}

// True if it was one of the effects' hooks.
bool effect_hook(Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    const int x = cpu.x, scroll = scroll_x(ram);
    auto is = [&](const EffectPc& e) { return pc == e.pc && code_is(n, pc, {e.op, e.lo, e.hi}); };
    auto slot = [&](const EffectPc& e) { return int(e.index == 1 ? cpu.x : e.index == 2 ? cpu.y : 0); };
    auto limit = [](int kind) { return kind == kScore ? 5 : kind == kCoin ? 4 : kind == kFlash ? 1 : 3; };
    auto place = [&](int kind, int i) -> int32_t& { return s.box_r[size_t(4 + kind + i)]; };  // level x
    auto draw = [&](int at, uint8_t v) {
        s.rel_set = 0;
        note_relative(n, 0, at - scroll, v);
        s.proj_slot = -2;
    };
    for (const EffectPc& e : kEffectStart) {
        if (!is(e)) continue;
        const int i = slot(e);
        if (i >= limit(e.kind)) return true;
        const bool in_lev = e.kind == kFlash || e.kind == kSplash;  // else on the screen
        int at = scroll + (in_lev ? uint8_t(cpu.a - scroll) : cpu.a);
        if (wide_level(ram)) {
            const uint8_t lo = in_lev ? cpu.a : uint8_t(cpu.a + scroll);
            int near = -1;
            if (pc == 0xB472 && x < 8) near = s.proj_x[size_t(x)] + s8(lo - s.proj_x[size_t(x)]);
            else if (pc == 0xAE47 && x < 4) near = place(kCoin, x) + s8(lo - place(kCoin, x));
            else if (pc == 0xBEC7 && s.fire_x >= 0) near = s.fire_x + s8(lo - s.fire_x);
            else if (pc == 0xAEBE && x < 8) near = (ram[0x76 + x] + (ram[0x100 | uint8_t(cpu.s + 1)] & 1)) * 256 + ram[0x91 + x];  // (its high byte is about to be carried to)
            else if ((pc == 0xC483 || pc == 0xCD93 || in_lev) && pc != 0xDB80 && x < 8) near = ram[0x76 + x] * 256 + ram[0x91 + x], near += s8(lo - near);
            else near = near_something(n, lo);
            if (near >= 0) at = near;
        }
        place(e.kind, i) = at;
        return true;
    }
    if (pc == 0xCDB9 && code_is(n, pc, {0x8D, 0xA1, 0x7F})) {  // the first pieces become the second
        place(kPiece, 1) = place(kPiece, 0);
        return true;
    }
    auto follow = [&](int32_t& at) {  // to the game's 8 bits; if they're elsewhere, it started some other way
        const int d = s8(cpu.a + scroll - at);
        if (std::abs(d) <= 6) {
            at += d;
        } else {
            const int near = wide_level(ram) ? near_something(n, uint8_t(cpu.a + scroll)) : -1;
            at = near >= 0 ? near : scroll + cpu.a;
        }
    };
    for (const EffectPc& e : kEffectMove)
        if (is(e) && x < limit(e.kind)) {
            follow(place(e.kind, x));
            return true;
        }
    auto edge = [&](int at) {  // carry: out of the view
        const int left = view_left(ram);
        const bool in = at > left - 16 && at < left + kView;
        cpu.p = uint8_t(in ? cpu.p & ~nes::Cpu::C : cpu.p | nes::Cpu::C);
        return in;
    };
    for (const EffectPc& e : kEffectEdge)
        if (is(e) && x < limit(e.kind)) {
            if (!wide_level(ram)) return true;
            int32_t& at = place(e.kind, x);
            follow(at);
            if (edge(at)) draw(at, uint8_t(at - scroll));
            return true;
        }
    if (pc == kFlashDraw && code_is(n, pc, {0x99, 0x03, 0x02, 0x18})) {
        if (wide_level(ram)) follow(place(kFlash, 0)), draw(place(kFlash, 0), cpu.a);
        return true;
    }
    if ((pc == kPieceDraw1 || pc == kPieceDraw2) && x < 3 && code_is(n, pc, {0x99, pc == kPieceDraw1 ? uint8_t(0x03) : uint8_t(0x07), 0x02})) {
        if (wide_level(ram)) {
            const int at = place(kPiece, x), spread = n.mapper()->cpu_read(uint16_t(0x7FA6 + x), 0);
            s.box_r[20] = pc == kPieceDraw1 ? at + spread + 8 : at - spread;
            draw(s.box_r[20], cpu.a);
        }
        return true;
    }
    if ((pc == kPieceEdge1 || pc == kPieceEdge2) && x < 3 && code_is(n, pc, {0x90, 0x08, 0xBD, 0xAC, 0x7F})) {
        if (wide_level(ram)) edge(s.box_r[20]);
        return true;
    }
    for (uint16_t d : kEffectDone)
        if (pc == d) {
            if (s.proj_slot == -2) s.proj_slot = -1, s.rel_set = 0;
            return true;
        }
    return false;
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    auto& s = n.ppu().wide_scratch;
    if (projectile_hook(n, pc) || effect_hook(n, pc)) return;
    const int x = cpu.x;
    auto rel = [&]() { return ram[0x76 + x] * 256 + ram[0x91 + x] - scroll_x(ram); };
    if ((pc == kRel1 || pc == kRel2) && x < 8 && code_is(n, pc, {0x95, 0xAC})) {
        s.rel_set = 0;  // only the object being drawn
        note_relative(n, x, int16_t(rel()), cpu.a);
    } else if (pc == kDrawVis && x < 8 && code_is(n, pc, {0x85, 0x07, 0xBD, 0x69, 0x06})) {
        const int r = int16_t(rel());
        if (ram[0x0661 + x] >= 2 && r > -kView && r < 256 + kView) cpu.a = 0;  // draw all of it
    } else if (pc == kVis && x < 8 && code_is(n, pc, {0xF0, 0x09, 0xBD, 0x51, 0x06})) {
        if (wide_level(ram)) {
            const int at = int16_t(ram[0x0F] * 256 + ram[0x0E]) - view_left(ram);
            if (at >= 0 && at < kView) cpu.p = uint8_t(cpu.p | nes::Cpu::Z);
        }
    } else if ((pc == kBoxA || pc == kBoxB) && x < 8 && code_is(n, pc, {0xB5, 0xAC, 0x18, 0x79})) {
        s.box_l[pc == kBoxB] = ram[0x76 + x] * 256 + ram[0x91 + x];
    } else if (pc == kBoxTest && code_is(n, pc, {0xA0, 0x00, 0x84, 0x0B})) {
        if (wide_level(ram)) {
            const int ret = ram[0x100 | uint8_t(cpu.s + 1)] | ram[0x100 | uint8_t(cpu.s + 2)] << 8;
            const bool player = ret == 0xD881 || ret == 0xDB58;  // (his body; his tail)
            const int other = player ? ram[0x75] * 256 + ram[0x90] : int(s.box_l[1]);
            if (std::abs(s.box_l[0] - other) > 120) ram[0x01] = ram[0x03] = 0, ram[0x02] = uint8_t(ram[0x00] + 0x80);  // far apart
        }
    } else if (pc == kSpawnCol && code_is(n, pc, {0x85, 0x06, 0xC5, 0x22})) {
        spawn_column(n);
    } else if (pc == kSpawnFlag && code_is(n, pc, {0xC9, 0x00, 0x30, 0xE2})) {
        const bool event = n.mapper()->cpu_read(uint16_t(0x7B3F + cpu.y), 0) >= 0xB4;
        if (s.view_pass ? event : !event && !own_spawn(n, x)) cpu.a = 0x80;
    } else if (pc == kBoundLo && code_is(n, pc, {0xD5, 0x91, 0x08, 0xA5, 0x12})) {
        // Removal bounds move out with the view, while a slot is free.
        s.bound_hi = 0;
        if (x < 8 && wide_level(ram)) {  // (6: the goal card)
            // (With every slot in use: a bit past out of sight, where it can come back in from.)
            const int scroll = scroll_x(ram), left = view_left(ram), spare = x >= 5 || free_slots(ram) > 0;
            const int by = ram[0x01] == 0 ? left + kView - (scroll + 256) + (spare ? kOutR - 32 : -8) : left - scroll + (spare ? 48 - kOutL : 8);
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
                                 kProj, kProjDone, kProjEdge, kProjHit, kBallHitsMario, kSpriteHit3, kSpriteHit5, kProjWall, kBallEdge, kBall, kBurstX, kBallX, kBallAt, kBallWall, kBallHit, kAnyOff, kSpit, kSpitNo, kVis, kBoxA, kBoxB, kBoxTest,
                                 0xBC2B, 0xBE03, 0xBF4A, 0xBC35, 0xBE10, 0xBF61, 0xBC06, 0xBE77,
                                 0xB049, 0xB11D, 0xA3F1, 0xADFA, 0xAE5E, 0xB63A, 0xA35B, 0xA537, 0xAEFB, 0xB0F6, 0xB1B9, 0xB883, 0xBC8A, 0xA351, 0xA5F8, 0xA625, 0xA9D3, 0xB097, 0xA891, 0xAB05,
                                 0xC483, 0xAE47, 0xB472, 0xC4C4, 0xBC90, 0xAEBE, 0xA5D1, 0xB874, 0xCDB9, 0xBEC7, 0xB02E, 0xBF35, 0xCD93, 0xDB80, 0xC8E7, 0xB9B6,
                                 0xAB24, 0xAC61, 0xAD51, 0xAB29, 0xADEB, 0xAD56, 0xA9BF, kFlashDraw, kPieceDraw1, kPieceDraw2, kPieceEdge1, kPieceEdge2,
                                 0xA2AE, 0xAAAD, 0xAD20, 0xADA7, 0xAE27, 0xAA4C};

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    // Only sprites written by the objects' own code (PRG000 at $C000, and not PRG007: fireballs,
    // hammers, scores) belong to the object last measured.
    auto& s = n.ppu().wide_scratch;
    const uint8_t* ram = n.ram();
    if (ram[0x0376] || ram[0x070A] == 7) {  // paused: the letters, at plain positions. A Toad house: everything (the item's
        s.rel_set = 0;                       // high bytes aren't set: they're the last object's in that slot)
    } else if (n.mapper()->prg_offset(0xC000) != 0 || n.mapper()->prg_offset(0xA000) == 7 * 0x2000) {
        if (s.proj_slot != -2) s.rel_set = 0;
        if (s.proj_slot >= 0 && n.mapper()->prg_offset(0xA000) == 7 * 0x2000 && s.proj_id[size_t(s.proj_slot)] && in_level(ram))
            note_relative(n, s.proj_slot, s.proj_x[size_t(s.proj_slot)] - scroll_x(ram), uint8_t(ram[0x05C9 + s.proj_slot] - ram[0xFD]));
    } else if ((addr & 3) == 3) {
        // Not near the object last measured (a platform's far end; a chain chomp's links, drawn
        // before it, from their own positions): the object being run (SlotIndexBackup $CD), or
        // else the live object nearest to it.
        const bool fits = s.rel_set && std::abs(s8(v - s.rel8[s.rel_last]) - 4) <= 28;
        if (!fits) {
            int best = -1, best_d = 49;
            if (const int own = ram[0xCD]; own < 8 && ram[0x0661 + own] >= 2) {
                const int d = std::abs(s8(v - (ram[0x91 + own] - ram[0xFD])) - 4);
                if (d <= 64) best = own, best_d = 0;
            }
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

// A one-screen room under the open sky (a Hammer Bros. arena): hills, trees and the like that
// touch its edges go on, mirrored whole, with everything of theirs inside (bg.mirror). Only
// scenery: what Mario can stand on or bump into goes by the rows' own rules.
void room_scenery(Nes& n, nes::FrameCapture& c, int y0) {
    nes::WideBg& bg = c.bg;
    const auto& L = c.lines[100];
    if (c.chr.empty()) return;
    const auto& chr = c.chr[std::min<size_t>(L.chr, c.chr.size() - 1)];
    const int base = (L.ctrl & 0x10) ? 0x1000 : 0;
    constexpr int R = nes::WideBg::kRows;
    std::array<std::array<uint8_t, 32>, R> kind{};  // 0 empty, 1 scenery, 2 something solid
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    int sky = 0, seen = 0;
    for (int r = 0; r < R; ++r)
        for (int x = 0; x < 32; ++x) {
            const uint8_t tile = bg.tile[size_t((x - bg.col0) * R + r)];
            bool empty = true;
            for (int k = 0; k < 16 && empty; ++k) empty = chr[size_t(base + tile * 16 + k)] == 0;
            const uint8_t t = rd(0x6000 + (r >> 1) * 16 + (x >> 1));
            // Tile_AttrTable ($7E94): from where in each 64 a tile can be stood on; $7E98: is solid.
            const bool solid = t >= rd(0x7E94 + (t >> 6)) || t >= rd(0x7E98 + (t >> 6));
            kind[size_t(r)][size_t(x)] = empty ? 0 : solid ? 2 : 1;
            if (r * 8 >= y0 && r * 8 < y0 + 192) ++seen, sky += empty;
        }
    if (sky * 4 < seen) return;  // walls all round
    bg.mirror_on = true;
    for (int side = 0; side < 2; ++side) {
        auto at = [&](int r, int t) { return kind[size_t(r)][size_t(side ? 31 - t : t)]; };
        auto& out = bg.mirror[size_t(side)];
        out.fill(0);
        std::vector<std::pair<int, int>> todo;
        for (int r = 0; r < R; ++r) {
            if (at(r, 0) == 2) {
                for (int t = 0; t < 32 && at(r, t); ++t) out[size_t(r)] |= 1u << t;
                continue;
            }
            bg.row_repeat[size_t(side)][size_t(r >> 1)] = 0;
            if (at(r, 0) == 1) todo.push_back({r, 0});
        }
        while (!todo.empty()) {
            const auto [r, t] = todo.back();
            todo.pop_back();
            if (r < 0 || r >= R || t < 0 || t >= 32 || at(r, t) != 1 || out[size_t(r)] >> t & 1) continue;
            out[size_t(r)] |= 1u << t;
            todo.insert(todo.end(), {{r - 1, t}, {r + 1, t}, {r, t - 1}, {r, t + 1}});
        }
    }
}

void fill(Nes& n, nes::FrameCapture& c) {
    nes::WideBg& bg = c.bg;
    bg.valid = false;
    bg.pillars = true;
    bg.side_end = bg.side_top = bg.rows_end = 0;
    bg.chr = -1;
    bg.mirror_on = false;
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
            if (tileset != 2 && tileset != 14) room_scenery(n, c, y0);
        }
        return;
    }
    bg.valid = true;
    bg.pillars = false;
    // The goal card taken: the second half of the background's tiles ($071A) is the lettering, for
    // "COURSE CLEAR". Around the screen they stay the level's.
    size_t chr_size = 0;
    const uint8_t* chr_rom = n.mapper()->chr_rom(&chr_size);
    if (chr_rom && tileset < 16 && ram[0x071A] == kCardTiles && !c.chr.empty()) {
        const auto& L = c.lines[size_t(bg.line_end / 2)];
        const size_t from = size_t(ram[0x0567] ? kPSwitchTiles : prg[kLevelTiles]) * 0x400, at = (L.ctrl & 0x10) ? 0x1800 : 0x0800;
        if (from + 0x800 <= chr_size) {
            auto chr = c.chr[std::min<size_t>(L.chr, c.chr.size() - 1)];
            std::copy_n(chr_rom + from, 0x800, chr.begin() + long(at));
            bg.chr = int(c.chr.size());
            c.chr.push_back(chr);
        }
    }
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
constexpr uint16_t kSpawned = 0x83AC;      // PRG002: INC EnemyState,X, an object of the level's list made
constexpr int kFade = 16;                  // frames a thing the level brings in where it's seen fades in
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
        s.swept_valid = 1;  // from the screen's own edges
        s.swept_right = int16_t(((scroll + 256) & ~15) - 16);
        s.swept_left = int16_t(scroll & ~15);
    }
    // The game's own column, when the sweep has already tested it, is for events only: anything
    // else there was spawned already. (Spawned again, say after falling into a pit, it would come
    // in at the old 4:3 edge, in plain view.) Columns the sweep had to pass over stay the game's.
    const int own = (cpu.a << 8 | ram[0x05]) & ~15;
    const auto game_column = [&] {
        if (own >= s.swept_left && own <= s.swept_right) s.view_pass = 2;
    };
    int col, dir = 0;
    if (s.swept_right < to_r) col = s.swept_right + 16, dir = 1;
    else if (s.swept_left > to_l) col = s.swept_left - 16, dir = -1;
    else if (ram[0x10] & 1) return game_column();  // (the frame counter)
    else col = ram[0x6E] == 2 ? to_l : to_r;
    // A column of the sweep waits for a slot (the game's own column is tested meanwhile): passed
    // over, what's in it would only come in at the game's own column, at the old 4:3 edge.
    const bool in_level = col >= 0 && col < level_w;
    if (in_level && free_slots(ram) < 2) return game_column();
    if (dir > 0) s.swept_right = int16_t(col);
    if (dir < 0) s.swept_left = int16_t(col);
    s.swept_right = std::min<int16_t>(s.swept_right, int16_t(to_r));
    s.swept_left = std::max<int16_t>(s.swept_left, int16_t(to_l));
    if (!in_level) return;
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
        s.area_frames = 0;
    } else if (pc == kSpawned && x < 9 && code_is(n, pc, {0xF6, 0x51})) {
        // Made from the level's list in plain view (the game's own column, at the old 4:3 edge,
        // when every slot was busy as the view's edge passed): it fades in instead of popping up.
        // (Not as an area begins: that's the game's own first picture.)
        const int at = object_x(ram, x), left = view_left(ram);
        s.fade_in[size_t(x)] = wide_level(ram) && s.area_frames >= 8 && at > left - 12 && at < left + kView - 4 ? kFade : 0;
    } else if (pc == kSpawnCol && code_is(n, pc, {0xC9, 0x0A, 0xB0, 0x2E})) {
        spawn_column(n);
    } else if (pc == kSpawnId && code_is(n, pc, {0xC5, 0x05, 0xD0, 0xE7})) {
        // Ids $47-$5B are events (generators and the like): the game's own time only. A column
        // the sweep has tested is the game's for events only.
        const uint8_t id = n.mapper()->cpu_read(uint16_t((ram[0xCC] | ram[0xCD] << 8) + cpu.y), 0);
        const bool event = id >= 0x47 && id < 0x5C;
        if (s.view_pass == 1 ? event : s.view_pass == 2 && !event) cpu.a = uint8_t(~ram[0x05]);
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
                for (int i = 0; i < 9; ++i)
                    if (!ram[0x51 + i]) s.fade_in[size_t(i)] = 0;
                for (int i = 0; i < 64; ++i) {
                    const uint8_t o = s.owner[size_t(i)];
                    const int fade = o < 9 ? s.fade_in[o] : 0;
                    n.ppu().wide.fade[size_t(i)] = uint8_t(fade * 255 / (kFade + 1));
                    // The game rotates which sprites each object gets: a steady order instead (the
                    // player and anything not an object's in front, then objects by slot).
                    n.ppu().wide.rank[size_t(i)] = o < 9 ? uint8_t(1 + o) : 0;
                }
                n.ppu().wide.ranked = true;
                for (auto& f : s.fade_in) f -= f > 0;
                s.area_frames += s.area_frames < 255;
                s.rel_set = ram[0xEB] ? rel_set : 0;
            }
    }
}
const std::vector<uint16_t> kPcs{kAreaInit, kRel, kObjectsDone, kPlayerX, kOffscreen, kSpawnCol, kSpawnId,
                                 kRemove, kFlyIn, kFlyStart, kMeterX, kSpawned, 0xEB4C, 0xEB6E, 0xEBAB};

void write(void*, Nes& n, uint16_t addr, uint8_t v) {
    auto& s = n.ppu().wide_scratch;
    // Every sprite written while an object is handled is that object's.
    if ((addr & 3) != 3) return;
    const int i = (addr >> 2) & 63;
    s.hud = (s.hud & ~(uint64_t(1) << i)) | uint64_t(s.hud_next) << i;
    s.hud_next = 0;
    s.x[size_t(i)] = s.rel_set ? int16_t(s.rel16[s.rel_last] + s8(v - s.rel8[s.rel_last])) : int16_t(v);
    s.owner[size_t(i)] = s.rel_set ? s.rel_last : 0xFF;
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

// SMB3, a level entered from the map: the game closes a box over the map in steps of 8 px ($0450:
// $30 down to 0, in PRG030), loads, then brings the palette up in 4 steps. Instead: a circle closes
// on Mario, and opens on him once he's there.
void nes_iris_fill(GameId game, Nes& nes, nes::FrameCapture& c) {
    c.iris = {};
    if (game != GameId::SMB3) return;
    const uint8_t* ram = nes.ram();
    auto& s = nes.ppu().iris_state;
    constexpr int kSteps = 0x30, kOpen = 30;
    const bool map = ram[0x070A] == 0;
    const int box = ram[0x0450];
    if (map && box >= 1 && box <= kSteps) {
        if (s.phase != 1) s = {1, 0, 0, int16_t(uint8_t(ram[0x79] - ram[0xFD]) + 8), int16_t(ram[0x75] + 9)};
        s.count = uint8_t(kSteps + 1 - box);
    } else if (s.phase == 1) {
        s.phase = 2, s.count = 0, s.lit = 0;
    } else if (s.phase == 2) {
        bool lit = false;
        for (const auto& L : {c.lines[60], c.lines[100], c.lines[180]})
            if (L.mask & 0x18)
                for (uint8_t p : L.palette) lit |= (p & 0x3F) != 0x0F;
        if (!map && lit && s.lit < 255) ++s.lit;
        if (++s.count > 200) s.phase = 0;  // (never mind)
        else if (s.lit > 12 && (ram[0xAB] || s.lit > 40)) {  // the palette's up, and Mario's placed
            s.phase = 3, s.count = 0;
            s.x = ram[0xAB] ? int16_t(ram[0xAB] + 8) : 128, s.y = ram[0xAB] ? int16_t(std::clamp(ram[0xB4] + 16, 16, 180)) : 112;
        }
    } else if (s.phase == 3 && ++s.count >= kOpen) {
        s = {};
    }
    c.iris.phase = s.phase, c.iris.x = s.x, c.iris.y = s.y;
    c.iris.t = s.phase == 1 ? float(s.count) / kSteps : s.phase == 2 ? 1.0f : s.phase == 3 ? 1.0f - float(s.count + 1) / kOpen : 0.0f;
}

void nes_wide_fill(GameId game, Nes& nes, nes::FrameCapture& c) {
    if (game == GameId::SMB3) smb3::fill(nes, c);
    else if (game == GameId::SMB2USA) smb2::fill(nes, c);
    else {
        // SMB1 and the Lost Levels are drawn from their nametables (the disk system's own start-up
        // screens, before the game runs, aren't).
        c.bg.valid = false;
        c.bg.pillars = game == GameId::LostLevels && !c.wide.valid;
        c.bg.side_end = c.bg.rows_end = 0;
        if (game == GameId::LostLevels) smb1::fill<smb1::kSmb2j>(nes, c);
        else smb1::fill<smb1::kSmb1>(nes, c);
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
