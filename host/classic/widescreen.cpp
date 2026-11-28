#include "classic/widescreen.hpp"

#include <algorithm>
#include <cstdlib>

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
void buffer_done(Nes& n, uint16_t page, int area_start, uint16_t start_terrain, int wall_left, uint8_t hud_top) {
    auto& s = n.ppu().wide_scratch;
    nes::WideInfo& w = n.ppu().wide;
    w.valid = true;
    const uint8_t* buf = n.ram() + (page & 0x7FF);
    for (int i = 0; i < 64; ++i) {
        const int x = s.x[size_t(i)];
        uint8_t y = buf[i * 4];
        const bool drawn = (s.drawn >> i) & 1;
        if (y >= 0xF0 && drawn && (x < 0 || x > 248)) y = s.drawn_y[size_t(i)];
        w.x[size_t(i)] = int16_t(x);
        w.y[size_t(i)] = y;
    }
    w.area_start = int16_t(std::clamp(area_start, -32768, 32767));
    w.start_terrain = start_terrain;
    w.wall_left = int16_t(std::clamp(wall_left, -32768, 32767));
    w.hud_top = hud_top;
    s.drawn = 0;
    s.rel_set = 0;
}

void wide_write(void*, Nes& n, uint16_t addr, uint8_t v) { buffer_write(n, addr, v); }

// ---- Super Mario Bros. (doppelganger's SMBDIS.ASM names) ---------------------------------
// RAM: ScreenLeft_PageLoc $071A, ScreenRight_PageLoc $071B, ScreenLeft_X_Pos $071C,
// ScreenRight_X_Pos $071D; SprObject_PageLoc $6D,X and SprObject_X_Position $86,X (enemies
// at $6E/$87); the sprite buffer is $0200.
namespace smb1 {
constexpr uint16_t kRelPos = 0xF17C;      // GetObjRelativePosition: STA SprObject_Rel_XPos,Y (A: 8-bit x on screen)
constexpr uint16_t kDma = 0x80B3;         // NonMaskableInterrupt: STA SPR_DMA
// CheckRightBounds' spawn test, with $06/$07 = right edge + 48 and Y on the enemy's data:
// LDA $07 / CMP Enemy_X_Position,X / LDA $06 / SBC Enemy_PageLoc,X / BCC (not yet).
constexpr uint16_t kSpawnTest = 0xC1CB, kSpawnTestEnd = 0xC1D3;
constexpr uint16_t kGroupRight = 0xC746;  // enemy groups (Goombas/Koopas $37-$3E): after $02/$03 = right edge
constexpr uint16_t kFlameRight = 0xC5E9;  // Bowser's flames from off screen: JMP after placing at right edge + 32
constexpr uint16_t kDespawn = 0xD6A8;     // OffscreenBoundaryCheck, after $00/$01 = left - 72, $02/$03 = right + 72
// FireballObjCore: LDA FBall_OffscreenBits / AND #$CC / BNE (erase). X: the fireball (0-1);
// its bounding box is already worked out (at BoundingBox_UL_XPos $04AC + X*4 + $1C).
constexpr uint16_t kFireballOffscreen = 0xB6E1;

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

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    if (pc == kRelPos && code_is(n, pc, {0x99, 0xAD, 0x03})) {
        const int obj = ram[0x6D + cpu.x] * 256 + ram[0x86 + cpu.x];
        note_relative(n, cpu.y, obj - screen_left(ram), cpu.a);
    } else if (pc == kDma && code_is(n, pc, {0x8D, 0x14, 0x40})) {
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
    } else if ((pc == kSpawnTest && code_is(n, pc, {0xA5, 0x07, 0xD5, 0x87})) ||
               (pc == kSpawnTestEnd && code_is(n, pc, {0x90}) && ram_spawn_moved(n))) {
        // Enemies and lifts appear 32 px further out (80 past the original edge, past the
        // wide picture's 71): still inside the level the game has loaded (its collision
        // reaches ~96 px past the edge; further out they'd fall into unloaded walls). The
        // special objects (flags, springs, cannons, warp zone, Toad, ...: ids $30-$36, $3F+)
        // appear where they always did (nothing about them needs to be seen early).
        if (pc == kSpawnTest) {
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
    } else if (pc == kGroupRight && code_is(n, pc, {0xA0, 0x02})) {
        add16(ram, 0x02, 0x03, kGroupMargin);
    } else if (pc == kFlameRight && code_is(n, pc, {0x4C, 0x1F, 0xC6})) {
        add16(ram, uint16_t(0x6E + cpu.x), uint16_t(0x87 + cpu.x), kWideMargin);
    } else if (pc == kDespawn && code_is(n, pc, {0xB5, 0x87})) {
        if (!kReserve || free_slots(ram) > 0) {
            add16(ram, 0x00, 0x01, -kDespawnMargin);
            add16(ram, 0x02, 0x03, kDespawnMargin);
        }
    } else if (pc == kFireballOffscreen && code_is(n, pc, {0xAD, 0xD2, 0x03, 0x29, 0xCC}) && cpu.x < 2) {
        // A fireball past the original edge but still in the wide picture lives on (it keeps
        // bouncing off the ground). Its collision box is in screen coordinates, pinned to the
        // edge, so it's moved out of reach: no hits from the extension (enemies there count
        // as offscreen to the game and can't be hit anyway).
        const int x = cpu.x;
        const int rel = ram[0x74 + x] * 256 + ram[0x8D + x] - screen_left(ram);
        const bool on_screen_y = ram[0xBC + x] == 1 && ram[0xD5 + x] < 0xE8;
        const bool in_wide = (rel < 0 && rel > 8 - kWideMargin) || (rel > 255 && rel < 256 + kWideMargin - 8);
        if (on_screen_y && in_wide) {
            ram[0x03D2] = 0;
            uint8_t* box = ram + 0x04AC + x * 4 + 0x1C;
            box[1] = box[3] = 0xFF;  // top and bottom below everything
        }
    }
}
const std::vector<uint16_t> kPcs{kRelPos, kDma, kSpawnTest, kSpawnTestEnd, kGroupRight, kFlameRight, kDespawn, kFireballOffscreen};
}  // namespace smb1

}  // namespace

bool nes_set_widescreen(GameId game, Nes& nes, bool on) {
    if (game != GameId::SMB1) return false;
    if (!on) {
        nes.set_pc_hooks(Nes::kHookWide, {}, nullptr, nullptr);
        nes.set_write_hook(0, 0, nullptr, nullptr);
        nes.ppu().wide = {};
        return true;
    }
    nes.set_pc_hooks(Nes::kHookWide, smb1::kPcs, &smb1::hook, nullptr);
    nes.set_write_hook(0x0200, 0x02FF, &wide_write, nullptr);
    return true;
}

}  // namespace smbg
