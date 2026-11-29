#include "classic/abilities.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "nes/compositor.hpp"

namespace smbg {
namespace {

using nes::Nes;
using State = nes::Ppu::AbilityState;

bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}

// ---- Super Mario Bros. and the Lost Levels -------------------------------------------
// Same engine, same RAM (doppelganger's names): GameEngineSubroutine $0E (8: the player is in
// control), Player_State $1D (0 ground, 1 jumping, 2 falling, 3 climbing), PlayerFacingDir $33
// (1 right, 2 left), Player_X_Speed $57, Player_Y_Speed $9F, Player_PageLoc/X $6D/$86,
// Player_Y_HighPos/Y $B5/$CE, SavedJoypadBits $06FC (A $80, B $40, Up $08, Down $04, Left $02,
// Right $01), SwimmingFlag $0704, CrouchingFlag $0714, PlayerSize $0754 (0: big), PlayerStatus
// $0756 (0 small, 1 big, 2 fiery), InjuryTimer $079E. Enemies: flag $0F,X, id $16,X, state $1E,X.
namespace smb {
struct Sites {
    uint16_t ctrl;     // PlayerCtrlRoutine: LDA GameEngineSubroutine / CMP #$0B
    uint16_t engine;   // GameEngine: JSR ProcFireball_Bubble (the player has moved and collided)
    uint16_t gfx;      // ... JSR PlayerGfxHandler; the JSR after it is at gfx + 3
    uint16_t land;     // PlayerBGCollision: JSR ChkForLandJumpSpring, about to land on blocks
    uint16_t hit;      // PlayerEnemyCollision: LDY Enemy_ID,X: the player touches enemy X
    uint16_t offs;     // ... LDA EnemyOffscrBitsMasked,X: no collision if it isn't 0
    uint16_t injure;   // InjurePlayer: LDA InjuryTimer
    uint16_t injured;  // ... LDX ObjectOffset, its end
    uint16_t status;   // ... STA PlayerStatus (A: 0; X: the status before)
    uint16_t set_routine;  // SetKRout: STA GameEngineSubroutine; then at +6 and +10:
                           // STY TimerControl, STY ScrollAmount
    uint8_t jsr_gfx[2], jsr_engine[2];
    uint8_t brick1, brick2;     // the plain bricks' metatiles
    uint8_t coin1, hidden_last; // coins are coin1 and coin1 + 1; hidden blocks $5F to hidden_last
    uint8_t climb[4];           // in each 64 metatiles, the first climbable one
    uint16_t halfway;           // HalfwayPageNybbles
    uint16_t world_offsets, area_offsets;  // WorldAddrOffsets, AreaAddrOffsets
    uint16_t load_area;         // GetAreaDataAddrs: LDA AreaPointer (which the level changes later on)
};
constexpr Sites kSmb1{0xB0E9, 0xAEFE, 0xAF16, 0xDD44, 0xD881, 0xD85D, 0xD92C, 0xD955, 0xD936, 0xD948,
                      {0xE9, 0xEE}, {0x24, 0xB6}, 0x51, 0x52, 0xC2, 0x60, {0x24, 0x6D, 0x8A, 0xC6}, 0x91BD, 0x9CB4, 0x9CBC, 0x9C22};
constexpr Sites kSmb2j{0x7C41, 0x7A52, 0x7A6A, 0xA9B2, 0xA4D9, 0xA4B5, 0xA587, 0xA5B3, 0xA594, 0xA5A6,
                       {0xC4, 0xBB}, {0x90, 0x81}, 0x4F, 0x50, 0xC3, 0x61, {0x21, 0x6F, 0x8D, 0xC7}, 0x6FFD, 0xC357, 0xC360, 0xC2C3};

int player_x(const uint8_t* ram) { return ram[0x6D] * 256 + ram[0x86]; }
int enemy_x(const uint8_t* ram, int i) { return ram[0x6E + i] * 256 + ram[0x87 + i]; }
bool in_control(const uint8_t* ram) { return ram[0x0E] == 8 && ram[0x0747] == 0; }
bool in_air(const uint8_t* ram) { return ram[0x1D] == 1 || ram[0x1D] == 2; }
bool falling(const uint8_t* ram) { return ram[0x9F] < 0x80; }

// The block buffer: 2 x 13 rows of 16 metatiles; row 0 is at line 32.
uint8_t* block(uint8_t* ram, int level_x, int row) {
    if (row < 0 || row > 12) return nullptr;
    const int col = (level_x >> 4) & 31;
    return &ram[0x0500 + (col >> 4) * 0xD0 + row * 16 + (col & 15)];
}
template <const Sites& S>
bool wall(uint8_t* ram, int level_x, int line) {  // something the player can't walk through
    if (line < 32) return false;
    const uint8_t* b = block(ram, level_x, (line - 32) >> 4);
    if (!b || *b == 0) return false;
    const uint8_t m = *b;
    return m < S.climb[m >> 6] && m != S.coin1 && m != S.coin1 + 1 && !(m >= 0x5F && m <= S.hidden_last);
}

// Breaks a plain brick as the game does (BrickShatter): the block goes with the next picture
// update (Block_RepFlag), its chunks fly, 50 points.
template <const Sites& S>
bool break_brick(uint8_t* ram, int level_x, int row) {
    const uint8_t* b = block(ram, level_x, row);
    if (!b || (*b != S.brick1 && *b != S.brick2)) return false;
    const int x = ram[0x03EE] & 1;
    if (ram[0x03EC + x]) return false;  // (this slot's block is still being replaced)
    const int col = (level_x >> 4) & 31, left = level_x & ~15;
    ram[0x03EE] ^= 1;
    ram[0x26 + x] = 0x12;                                          // Block_State: shattering
    ram[0x03E6 + x] = uint8_t((col & 15) + (col >> 4) * 0xD0);     // Block_BBuf_Low
    ram[0x03E4 + x] = uint8_t(row * 16);                           // Block_Orig_YPos
    ram[0x03E8 + x] = 0;                                           // Block_Metatile: nothing
    ram[0x03EC + x] = 1;                                           // Block_RepFlag
    ram[0x03EA + x] = ram[0x76 + x] = ram[0x78 + x] = uint8_t(left >> 8);
    ram[0x8F + x] = ram[0x91 + x] = ram[0x03F1 + x] = uint8_t(left);
    ram[0xBE + x] = ram[0xC0 + x] = 1;                             // Block_Y_HighPos
    ram[0xD7 + x] = uint8_t(row * 16 + 32);
    ram[0xD9 + x] = uint8_t(row * 16 + 40);
    ram[0x60 + x] = ram[0x62 + x] = 0xF0;
    ram[0xA8 + x] = 0xFA, ram[0xAA + x] = 0xFC;
    ram[0x043C + x] = ram[0x043E + x] = 0;
    ram[0xFD] = 1;  // the shattering noise
    ram[0x0500 + (col >> 4) * 0xD0 + row * 16 + (col & 15)] = 0;   // (gone for the next step)
    // Score, 50: DisplayDigits of the player in play (6 digits; the last one is the tens).
    int at = 0x07DD + ram[0x0753] * 6 + 5;
    for (int add = 5; add && at >= 0x07DD + ram[0x0753] * 6; --at) {
        const int v = ram[at] + add;
        ram[at] = uint8_t(v % 10);
        add = v / 10;
    }
    return true;
}

// The flat kinds that can be carried: Koopas and Buzzy Beetles, stomped or knocked over.
bool still_shell(const uint8_t* ram, int i) {
    const uint8_t id = ram[0x16 + i], st = ram[0x1E + i];
    return ram[0x0F + i] == 1 && (id == 0x00 || id == 0x02 || id == 0x03) && !(st & 0xE0) && (st & 7) >= 2 && (st & 7) <= 4 && ram[0xB6 + i] == 1;
}

void drop(uint8_t* ram, State& st) {
    if (!st.carry) return;
    st.grace[st.carry - 1] = 12;
    st.carry = 0;
    (void)ram;
}

void reset_moves(State& st) { st.spin = st.pound = st.slide = st.coyote = st.lock = 0; }

// Before the player's own code: the buttons it will see, and the moves.
template <const Sites& S>
void control(Nes& n) {
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    st.bounced = 0;
    uint8_t saved = ram[0x06FC];
    const uint8_t pressed = uint8_t(saved & ~st.prev);
    st.prev = saved;
    const bool spin_pressed = st.spin_held && !st.spin_prev;
    st.spin_prev = st.spin_held;
    if (!in_control(ram) || ram[0x0704] || ram[0x1D] == 3) {  // (no moves in water or on vines)
        reset_moves(st);
        return;
    }
    const bool air = in_air(ram);
    if (!air) st.lock = st.slide = st.coyote = 0;

    if ((st.mask & kSpinJump) && st.pound == 0) {
        if (!air && spin_pressed) st.spin = 1;
        if (st.spin_held) saved |= 0x80;  // a jump like the A button's, as high as it is held
    }
    if ((st.mask & kGroundPound) && air && (pressed & 0x04) && st.pound == 0 && ram[0x070E] == 0) {
        st.pound = 1, st.timer = 12;
        st.spin = st.slide = st.coyote = st.lock = 0;
    }
    if (st.pound == 1 || st.pound == 2) {
        if ((saved & 0x08) && st.pound == 2) st.pound = 0;  // Up: never mind
        else {
            saved &= uint8_t(~0x83);
            ram[0x57] = ram[0x0705] = ram[0x0700] = 0;
            if (st.pound == 1) {  // hangs for a moment
                ram[0x9F] = ram[0x0433] = 0;
                if (--st.timer == 0) st.pound = 2;
            } else if (falling(ram)) {
                ram[0x9F] = 4;
            } else {
                st.pound = 0;  // (bounced off an enemy)
            }
        }
    } else if (st.pound == 3) {  // landed
        saved &= uint8_t(~0x83);
        if (--st.timer == 0) st.pound = 0;
    }

    if ((st.mask & kWallJump) && air && st.pound == 0 && st.lock == 0 && ram[0xB5] == 1 && ram[0xCE] >= 0x20 && ram[0xCE] < 0xC0) {
        const int x = player_x(ram), low = ram[0xCE] + 24;
        uint8_t touch = 0;
        if ((saved & 0x01) && wall<S>(ram, x + 14, low)) touch = 1;
        if ((saved & 0x02) && wall<S>(ram, x + 1, low)) touch = 2;
        st.slide = 0;
        if (touch && falling(ram)) {
            st.slide = touch, st.coyote = 6, st.wall = touch;
            st.spin = 0;
            if (ram[0x9F] >= 1) ram[0x9F] = 1, ram[0x0433] = 0x20;  // slides, slowly
        } else if (st.coyote) {
            --st.coyote;
        }
        if (st.coyote && (pressed & 0x80)) {
            const bool right = st.wall == 2;  // away from it
            ram[0x33] = ram[0x45] = right ? 1 : 2;
            ram[0x57] = right ? 0x18 : 0xE8;
            ram[0x0700] = 0x18;
            ram[0x0705] = 0;
            ram[0x9F] = 0xFC;
            ram[0x0433] = ram[0x0416] = 0;
            ram[0x0709] = 0x1E, ram[0x070A] = 0x60;
            ram[0x0706] = 1, ram[0x0707] = ram[0xB5], ram[0x0708] = ram[0xCE];
            ram[0x1D] = 1;
            ram[0xFF] = ram[0x0754] ? 0x80 : 0x01;  // the jump sound
            st.slide = st.coyote = 0;
            st.lock = 12, st.lock_dir = right ? 0x01 : 0x02;
        }
    } else {
        st.slide = 0;
    }
    if (st.lock) {  // away from the wall for a moment
        saved = uint8_t((saved & ~0x03) | st.lock_dir);
        --st.lock;
    }
    ram[0x06FC] = saved;
}

void carry_shells(Nes& n) {
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    for (auto& g : st.grace)
        if (g) --g;
    const bool run = (ram[0x06FC] & 0x40) != 0;
    const int px = player_x(ram);
    if (!(st.mask & kCarryShells) || !in_control(ram)) {
        drop(ram, st);
        return;
    }
    if (st.carry) {
        const int i = st.carry - 1;
        if (!still_shell(ram, i)) {
            st.carry = 0;
            return;
        }
        const bool right = ram[0x33] == 1;
        int x = px + (right ? 13 : -13);
        ram[0x1E + i] = 4;
        ram[0x0796 + i] = 0x10;  // it doesn't wake up
        ram[0x58 + i] = 0, ram[0xA0 + i] = 0, ram[0x0417 + i] = 0, ram[0x0434 + i] = 0, ram[0x0401 + i] = 0;
        if (!run) {  // kicked
            const uint8_t* b = block(ram, x + 8, (ram[0xCE] + 22 - 32) >> 4);
            if (b && *b) x = px;  // (not inside a wall)
            ram[0x1E + i] = 0x84;
            ram[0x58 + i] = right ? 0x30 : 0xD0;
            ram[0x46 + i] = right ? 1 : 2;
            ram[0xFF] = 0x08;
            st.grace[i] = 16;
            st.carry = 0;
        }
        ram[0x6E + i] = uint8_t(x >> 8), ram[0x87 + i] = uint8_t(x);
        ram[0xB6 + i] = ram[0xB5];
        ram[0xCF + i] = uint8_t(ram[0xCE] + 6);
        return;
    }
    if (!run) return;
    for (int i = 0; i < 5; ++i) {
        if (st.grace[i] || !still_shell(ram, i)) continue;
        const int dx = enemy_x(ram, i) - px, dy = ram[0xCF + i] - ram[0xCE];
        if (std::abs(dx) > 15 || dy < -8 || dy > 14) continue;
        st.carry = uint8_t(i + 1);
        break;
    }
}

template <const Sites& S>
void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    if (pc == S.ctrl && code_is(n, pc, {0xA5, 0x0E, 0xC9, 0x0B})) {
        control<S>(n);
    } else if (pc == S.engine && code_is(n, pc, {0x20, S.jsr_engine[0], S.jsr_engine[1]})) {
        if (!in_control(ram)) reset_moves(st);
        if (!in_air(ram)) {
            if (st.broke && (st.pound == 2 || st.spin)) {  // through it
                ram[0x1D] = st.spin ? 1 : 2;
                ram[0x9F] = st.spin ? 0xFD : 4;
            } else if (st.pound == 1 || st.pound == 2) {
                st.pound = ram[0x1D] == 0 ? 3 : 0, st.timer = 8;
                ram[0xFF] |= 0x02;  // thud
            }
            if (!in_air(ram)) st.spin = 0;
        }
        st.broke = 0;
        carry_shells(n);
    } else if (pc == S.land && code_is(n, pc, {0x20})) {
        // Landing while big: a ground pound or a spin jump breaks the bricks underfoot.
        if (ram[0x0754] == 0 && (st.pound == 2 || st.spin)) {
            const int x = player_x(ram), row = ram[0xCE] >> 4;
            bool any = break_brick<S>(ram, x + 3, row);
            if ((x + 3) >> 4 != (x + 12) >> 4) any |= break_brick<S>(ram, x + 12, row);
            st.broke = any;
        }
    } else if (pc == S.gfx && code_is(n, pc, {0x20, S.jsr_gfx[0], S.jsr_gfx[1]})) {
        // Poses, from the game's own (placeholders): only while the player is drawn.
        st.gfx = 1, st.face = ram[0x33], st.crouch = ram[0x0714];
        nes::PoseInfo pose;
        pose.big = ram[0x0754] == 0, pose.mirror = ram[0x33] == 2, pose.slot = uint8_t(ram[0x06E4] >> 2);
        if (st.spin) {  // right, front, left, back
            const int turn = (ram[0x09] >> 1) & 3;
            ram[0x33] = turn == 0 || turn == 3 ? 1 : 2;
            pose.mirror = false;
            pose.id = turn == 1 ? 1 : turn == 3 ? 2 : 0;
        } else if (st.slide) {
            ram[0x33] = uint8_t(3 - st.slide);
            pose.id = 3, pose.mirror = st.slide == 1;
        } else if (st.pound) {
            pose.id = 4;
        } else if (st.carry && ram[0x1D] == 0 && ram[0x57] == 0) {
            pose.id = 5;
        }
        n.ppu().pose = pose;
        if (st.pound && ram[0x0754] == 0) ram[0x0714] = 4;
    } else if (pc == uint16_t(S.gfx + 3) && code_is(n, pc, {0x20})) {
        if (st.gfx) ram[0x33] = st.face, ram[0x0714] = st.crouch;
        st.gfx = 0;
    } else if (pc == S.hit && code_is(n, pc, {0xB4, 0x16, 0xC0, 0x2E}) && cpu.x < 5) {
        // Spinning onto something spiky: bounces off it.
        const uint8_t id = ram[0x16 + cpu.x];
        const bool spiky = id == 0x12 || id == 0x0D || (S.halfway != kSmb1.halfway && id == 0x04);
        if (st.spin && spiky && falling(ram) && ram[0x9F] && ram[0xCE] + 12 < ram[0xCF + cpu.x]) {
            ram[0x9F] = 0xFB;
            ram[0x0433] = 0;
            ram[0xFF] |= 0x04;
            st.bounced = 1;
        }
    } else if (pc == S.injure && code_is(n, pc, {0xAD, 0x9E, 0x07})) {
        if (st.bounced == 1) st.bounced = 2, st.injury = ram[0x079E], ram[0x079E] = 1;
    } else if (pc == S.injured && code_is(n, pc, {0xA6, 0x08})) {
        if (st.bounced == 2) st.bounced = 0, ram[0x079E] = st.injury;
    } else if (pc == S.offs && code_is(n, pc, {0xBD, 0xD8, 0x03}) && cpu.x < 5) {
        if (st.carry == cpu.x + 1 || st.grace[cpu.x]) ram[0x03D8 + cpu.x] |= 1;  // the carried (or just kicked) shell
    } else if (pc == S.load_area && code_is(n, pc, {0xAD, 0x50, 0x07})) {
        st.area = uint8_t(ram[0x0750] | 0x80);
    } else if (pc == S.status && code_is(n, pc, {0x8D, 0x56, 0x07})) {
        if ((st.mask & kStepDown) && cpu.x == 2) cpu.a = 1, st.step = 1;  // Fire to Big
    } else if (st.step && pc == S.set_routine && code_is(n, pc, {0x85, 0x0E, 0x84, 0x1D})) {
        cpu.a = 8, cpu.y = ram[0x1D];  // no shrinking: the player stays in control
    } else if (st.step && pc == uint16_t(S.set_routine + 6) && code_is(n, pc, {0x8C, 0x47, 0x07})) {
        cpu.y = 0;
    } else if (st.step && pc == uint16_t(S.set_routine + 10) && code_is(n, pc, {0x8C, 0x75, 0x07})) {
        cpu.y = ram[0x0775];
        st.step = 0;
    }
}
std::vector<uint16_t> pcs(const Sites& s) {
    return {s.load_area, s.ctrl, s.engine, s.gfx, uint16_t(s.gfx + 3), s.land, s.hit, s.offs, s.injure, s.injured, s.status,
            s.set_routine, uint16_t(s.set_routine + 6), uint16_t(s.set_routine + 10)};
}

// The level's checkpoint (where a lost life starts again): HalfwayPageNybbles has a page for each
// level; it counts once the screen's left edge is on it (which puts the player about 112 px in).
template <const Sites& S>
void fill(Nes& n, nes::FrameCapture& c) {
    uint8_t* ram = n.ram();
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    if (ram[0x0770] != 1 || ram[0x075F] > 8) return;
    const int level = ram[0x075C] & 3;
    const uint8_t nyb = rd(S.halfway + ram[0x075F] * 2 + (level >> 1));
    const int page = (level & 1) ? nyb & 15 : nyb >> 4;
    const uint8_t area = rd(S.area_offsets + rd(S.world_offsets + ram[0x075F]) + ram[0x0760]);
    if (page == 0 || uint8_t(area | 0x80) != n.ppu().ability.area) return;  // none, or not in the level's main area
    const nes::LineScroll s = nes::line_scroll(c, 200);
    if (!s.rendering) return;
    const int ram_x = ram[0x071A] * 256 + ram[0x071C], left = ram_x + int8_t(uint8_t(s.x - ram_x));
    int at = page * 256 + 112;
    if (at < left - 110 || at > left + 366) return;
    // On the ground: the highest block of the column's lowest stack (or of one just beside it).
    int row = -1;
    for (int k = 0; k < 4 && row < 0; ++k, at += 16) {
        for (int r = 12; r >= 4; --r) {
            const uint8_t* b = block(ram, at, r);
            if (!b || !*b) break;
            row = r;
        }
        if (row >= 0) break;
    }
    if (row < 4) return;
    const bool lit = ram[0x071A] >= page || ram[0x075B] != 0;
    const int x = at - left, top = row * 16 + 32;
    auto add = [&](int dx, int y, uint8_t tile, uint8_t pal, bool bg) {
        if (c.extra_count >= nes::FrameCapture::kExtras) return;
        auto& e = c.extra[size_t(c.extra_count++)];
        e.x = int16_t(x + dx), e.y = int16_t(y), e.tile = tile, e.palette = pal, e.bg = bg, e.dim = !lit;
    };
    // The goal's own pole and flag (background tiles $2F/$3D ball, $A2 shaft; sprite tiles $7E/$7F).
    for (int k = 1; k <= 5; ++k) add(0, top - k * 8, 0xA2, 0, true), add(8, top - k * 8, 0xA3, 0, true);
    add(-9, top - 40, 0x7E, 1, false);
    add(-1, top - 40, 0x7F, 1, false);
    add(-1, top - 32, 0x7E, 1, false);
}
}  // namespace smb

}  // namespace

uint8_t nes_abilities(GameId game) {
    if (game == GameId::SMB1 || game == GameId::LostLevels) return kSpinJump | kWallJump | kGroundPound | kStepDown | kCheckpoints | kCarryShells;
    return 0;
}

void nes_set_ability_input(GameId game, Nes& nes, uint16_t buttons) {
    State& st = nes.ppu().ability;
    const uint8_t mask = uint8_t(buttons >> kAbilityShift) & nes_abilities(game);
    if (mask != 0 && !nes.has_pc_hooks(Nes::kHookMoves)) {
        if (game == GameId::SMB1) nes.set_pc_hooks(Nes::kHookMoves, smb::pcs(smb::kSmb1), &smb::hook<smb::kSmb1>, nullptr);
        else nes.set_pc_hooks(Nes::kHookMoves, smb::pcs(smb::kSmb2j), &smb::hook<smb::kSmb2j>, nullptr);
    } else if (mask == 0 && nes.has_pc_hooks(Nes::kHookMoves)) {
        nes.set_pc_hooks(Nes::kHookMoves, {}, nullptr, nullptr);
        nes.ppu().pose = {};
        st = {};
    }
    st.mask = mask;
    st.spin_held = (buttons & kSpinButton) && (mask & kSpinJump);
}

void nes_ability_fill(GameId game, Nes& nes, nes::FrameCapture& c) {
    c.extra_count = 0;
    if (!(nes.ppu().ability.mask & kCheckpoints)) return;
    if (game == GameId::SMB1) smb::fill<smb::kSmb1>(nes, c);
    else if (game == GameId::LostLevels) smb::fill<smb::kSmb2j>(nes, c);
}

}  // namespace smbg
