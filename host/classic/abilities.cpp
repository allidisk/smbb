#include "classic/abilities.hpp"

#include <algorithm>
#include <cstdlib>
#include <vector>

#include "nes/compositor.hpp"

namespace smbg {
namespace smb3_moves {  // abilities_smb3.cpp
extern const std::vector<uint16_t> kPcs;
void hook(void*, nes::Nes& n, uint16_t pc);
void fill(nes::Nes& n, nes::FrameCapture& c);
}  // namespace smb3_moves
namespace smb2_moves {  // abilities_smb2.cpp
extern const std::vector<uint16_t> kPcs;
void hook(void*, nes::Nes& n, uint16_t pc);
void fill(nes::Nes& n, nes::FrameCapture& c);
}  // namespace smb2_moves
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
    // Pounding a block that holds something goes through the game's own code for hitting it from below:
    uint16_t bump, bump_end;    // PlayerBGCollision: BEQ after JSR BlockBufferColli_Head; DoFootCheck: LDY $EB
    uint16_t blocks;            // BlockBumpedChk: LDY #count - 1 / CMP BrickQBlockMetatiles,Y
    uint16_t block_y;           // PlayerHeadCollision: STA Block_Y_Position,X
    uint16_t coin_y, coin_v;    // SetupJumpCoin: STA Misc_Y_Position,Y; STA Misc_Y_Speed,Y
    uint16_t item_y, item_st;   // PwrUpJmp: STA Enemy_Y_Position+5; STA Enemy_State+5
    uint16_t block_draw;        // DrawBlock: LDA Block_Rel_YPos
    uint16_t warp;              // HandlePipeEntry: LDA WarpZoneControl (0: not the Lost Levels, numbered otherwise)
    uint16_t start;             // Entrance_GameTimerSetup: STY HalfwayPage (0), the player about to start
    uint16_t stomp[2];          // EnemyStomped: STA Player_Y_Speed, both (0: the Lost Levels' stomps bounce high already)
};
constexpr Sites kSmb1{0xB0E9, 0xAEFE, 0xAF16, 0xDD44, 0xD881, 0xD85D, 0xD92C, 0xD955, 0xD936, 0xD948,
                      {0xE9, 0xEE}, {0x24, 0xB6}, 0x51, 0x52, 0xC2, 0x60, {0x24, 0x6D, 0x8A, 0xC6}, 0x91BD, 0x9CB4, 0x9CBC, 0x9C22,
                      0xDCC4, 0xDCF6, 0xBDF6, 0xBD6A, 0xBB4B, 0xBB6E, 0xBC5E, 0xBC62, 0xEBD1, 0xDF0C, 0x914A, {0xD9F3, 0xD9B0}};
constexpr Sites kSmb2j{0x7C41, 0x7A52, 0x7A6A, 0xA9B2, 0xA4D9, 0xA4B5, 0xA587, 0xA5B3, 0xA594, 0xA5A6,
                       {0xC4, 0xBB}, {0x90, 0x81}, 0x4F, 0x50, 0xC3, 0x61, {0x21, 0x6F, 0x8D, 0xC7}, 0x6FFD, 0xC357, 0xC360, 0xC2C3,
                      0xA932, 0xA964, 0x89C7, 0x892B, 0x8716, 0x8739, 0x8817, 0x881B, 0xB8AC, 0, 0x6F8A, {0, 0}};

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
// A warp zone that has opened but whose room isn't loaded yet (WarpZoneControl 1-3, until the text
// and its number come in as the screen scrolls there). Its pipes lead to the minus world until then.
bool warp_zone_waits(const uint8_t* ram) { return ram[0x06D6] >= 1 && ram[0x06D6] <= 3; }

template <const Sites& S>
bool break_brick(uint8_t* ram, int level_x, int row) {
    if (warp_zone_waits(ram)) return false;  // (no digging into it from above)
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

// Holds something (question blocks, bricks with coins or items), and (2) several coins.
template <const Sites& S>
int holds(Nes& n, uint8_t m) {
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    const int count = rd(S.blocks + 1) + 1, table = rd(S.blocks + 3) | rd(S.blocks + 4) << 8;
    if (rd(S.blocks) != 0xA0 || count > 32) return 0;
    if (m == rd(S.block_y - 0x45) || m == rd(S.block_y - 0x41)) return 2;  // (CPY #... / BEQ / CPY #...: the multi-coin bricks)
    for (int i = 0; i < count; ++i)
        if (rd(table + i) == m) return 1;
    return 0;
}

// Jump held as an enemy is landed on: bounces like a jump from there (PlayerPhysicsSub's values, by
// how fast he's going; letting go of it on the way up cuts it short, as ever). The Y speed, or 0.
uint8_t high_bounce(Nes& n) {
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    if (!(st.mask & kHighBounce) || !(ram[0x06FC] & 0x80)) return 0;
    static constexpr uint8_t up[5] = {0x20, 0x20, 0x1E, 0x28, 0x28}, down[5] = {0x70, 0x70, 0x60, 0x90, 0x90}, speed[5] = {0xFC, 0xFC, 0xFC, 0xFB, 0xFB};
    const uint8_t fast = ram[0x0700];
    const int k = fast < 0x09 ? 0 : fast < 0x10 ? 1 : fast < 0x19 ? 2 : fast < 0x1C ? 3 : 4;
    ram[0x0709] = up[k], ram[0x070A] = down[k];
    ram[0x0433] = ram[0x0416] = 0;
    ram[0x0706] = 1, ram[0x0707] = ram[0xB5], ram[0x0708] = ram[0xCE];  // where the jump started
    ram[0x1D] = 1;
    return speed[k];
}

// Spinning onto an enemy that can be stomped, shell or not: gone in a small cloud.
void spin_kill(Nes& n, int i) {
    uint8_t* ram = n.ram();
    const int ex = enemy_x(ram, i), left = ram[0x071A] * 256 + ram[0x071C];
    const uint8_t ey = ram[0xCF + i];
    for (int a : {0x0F, 0x16, 0x1E, 0x0110, 0x0796, 0x0125, 0x03C5, 0x078A}) ram[a + i] = 0;
    State& st = n.ppu().ability;
    State::Cloud* c = &st.clouds[0];  // (a free one, else the oldest)
    for (auto& o : st.clouds)
        if (c->age && (o.age == 0 || o.age > c->age)) c = &o;
    c->x = ex, c->age = 1;
    c->y = uint8_t(ey + 8);  // (feet are 24 px down, for small ones too)
    if (ram[0x0484] < 9) ++ram[0x0484];  // StompChainCounter
    ram[0x0110 + i] = ram[0x0484];       // the score pops up
    ram[0x012C + i] = 0x30;
    ram[0x011E + i] = ey;
    ram[0x0117 + i] = uint8_t(ex - left);
    n.ppu().wide_scratch.float_x[size_t(i)] = int16_t(ex - left);
    ram[0x0433] = 0;
    const uint8_t high = high_bounce(n);
    ram[0x9F] = high ? high : 0xFE;  // (a small bounce)
    if (st.own_sfx & 2) st.sfx |= 2;
    else ram[0xFF] |= 0x04;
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
        if (!air && spin_pressed) st.spin = st.spin_new = 1;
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
        // Held on a block with several coins: again and again, as fast as it can be hit.
        if ((st.bump_row & 0x80) && (saved & 0x04)) {
            const uint8_t* b = &ram[0x0500 + (st.bump_col >> 4) * 0xD0 + (st.bump_row & 15) * 16 + (st.bump_col & 15)];
            if (ram[0x0784] || holds<S>(n, *b) == 2) st.timer = 4;
            if (!ram[0x0784] && holds<S>(n, *b) == 2) st.bump = 1;
        }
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

// The clouds where enemies vanished (16 x 16, four frames).
void fill_clouds(Nes& n, nes::FrameCapture& c) {
    const uint8_t* ram = n.ram();
    if (ram[0x0770] != 1) return;
    const nes::LineScroll s = nes::line_scroll(c, 200);
    if (!s.rendering) return;
    const int ram_x = ram[0x071A] * 256 + ram[0x071C], left = ram_x + int8_t(uint8_t(s.x - ram_x));
    for (const auto& o : n.ppu().ability.clouds) {
        if (!o.age) continue;
        for (int part = 0; part < 4 && c.extra_count < nes::FrameCapture::kExtras; ++part) {
            auto& e = c.extra[size_t(c.extra_count++)];
            e = {};
            e.x = int16_t(o.x - left + (part & 1) * 8), e.y = int16_t(o.y + (part >> 1) * 8);
            e.cloud = uint8_t(1 + std::min((o.age - 1) / 4, 3) * 4 + part);
        }
    }
}

// The level's checkpoint (see fill): its page, or 0.
template <const Sites& S>
int checkpoint_page(Nes& n) {
    const uint8_t* ram = n.ram();
    auto rd = [&](int a) { return n.mapper()->cpu_read(uint16_t(a), 0); };
    if (ram[0x0770] != 1 || ram[0x075F] > 8 || ram[0x0772] < (S.halfway == kSmb1.halfway ? 3 : 4)) return 0;
    const int level = ram[0x075C] & 3;
    const uint8_t nyb = rd(S.halfway + ram[0x075F] * 2 + (level >> 1));
    const int page = (level & 1) ? nyb & 15 : nyb >> 4;
    const uint8_t area = rd(S.area_offsets + rd(S.world_offsets + ram[0x075F]) + ram[0x0760]);
    return uint8_t(area | 0x80) == n.ppu().ability.area ? page : 0;  // none, or not in the level's main area
}

// Passing it: its sound, or the power-up's.
template <const Sites& S>
void checkpoint_sound(Nes& n) {
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    const int page = (st.mask & kCheckpoints) ? checkpoint_page<S>(n) : 0;
    if (page == 0) {
        st.lit = 0;
        return;
    }
    const uint8_t now = ram[0x071A] >= page ? 2 : 1;
    if (st.rise && st.rise < 16) ++st.rise;
    if (now == 1) st.rise = 0;
    if (st.lit == 1 && now == 2) {
        st.rise = 1;
        if (st.own_sfx & 4) st.sfx |= 4;
        else ram[0xFE] = 0x20;
    }
    st.lit = now;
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
        if (st.spin_new && in_air(ram)) {  // its own sound instead of the jump's
            ram[0xFF] &= uint8_t(~0x81);
            st.sfx |= 1;
        }
        st.spin_new = 0;
        for (auto& c : st.clouds)
            if (c.age && ram[0x0747] == 0 && ++c.age > 16) c.age = 0;
        for (int b = 0; b < 2; ++b)
            if (!ram[0x26 + b]) st.mirror &= uint8_t(~(1 << b));
        if (st.below) {  // out of a pounded block: in front of things, and a flower falls too
            if (!ram[0x14] || ram[0x1B] != 0x2E) st.below = 0;
            else {
                ram[0x03CA] = 0;
                if (ram[0x39] != 1) st.below = 0;
                else if (ram[0x0747] == 0) {
                    const int fx = ram[0x73] * 256 + ram[0x8C] + 8;
                    const uint8_t* b = block(ram, fx, (ram[0xD4] + 24 - 32) >> 4);
                    if (ram[0xD4] >= 0xE0) ram[0xD4] = 0xF8, st.below = 0;
                    else if (b && *b && *b != S.coin1 && *b != S.coin1 + 1) ram[0xD4] = uint8_t(((ram[0xD4] + 24) & 0xF0) - 24), st.below = 0;  // (its feet are 24 px down, like an enemy's)
                    else ram[0xD4] = uint8_t(ram[0xD4] + 2);
                }
            }
        }
        checkpoint_sound<S>(n);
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
    } else if (pc == S.start && code_is(n, pc, {0x8C, 0x5B, 0x07})) {
        // Starting at the checkpoint (not out of a pipe or up a vine): can't be hurt, as after a hit.
        if ((st.mask & kCheckpoints) && ram[0x075B] != 0 && ram[0x0752] == 0) ram[0x079E] = 8;
    } else if (pc == S.land && code_is(n, pc, {0x20})) {
        // Pounding a block that holds something: hit, next frame, as if from below.
        if (st.pound == 2) {
            const int col = (player_x(ram) + 8) >> 4, row = ram[0xCE] >> 4;
            const uint8_t* b = block(ram, col * 16, row);
            if (const int h = b ? holds<S>(n, *b) : 0) {
                st.bump = 1, st.bump_col = uint8_t(col & 31);
                st.bump_row = uint8_t(row | (h == 2 ? 0x80 : 0));
            } else {
                st.bump_row = 0;
            }
        }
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
        } else if (st.carry && !ram[0x0714]) {
            pose.id = 5, pose.moving = ram[0x1D] != 0 || ram[0x57] != 0;
        }
        n.ppu().pose = pose;
        if (st.pound && ram[0x0754] == 0) ram[0x0714] = 4;
    } else if (pc == uint16_t(S.gfx + 3) && code_is(n, pc, {0x20})) {
        if (st.gfx) ram[0x33] = st.face, ram[0x0714] = st.crouch;
        st.gfx = 0;
        if (n.ppu().pose.id == 5) {  // which of the game's frames was drawn (PlayerGfxOffset)
            const uint8_t g = ram[0x06D5], walk = n.ppu().pose.big ? 0x00 : 0x60, stand = n.ppu().pose.big ? 0xC8 : 0xB8;
            n.ppu().pose.frame = ram[0x1D] == 0 && g == stand ? 0 : ram[0x1D] == 0 && g >= walk && g <= walk + 16 ? uint8_t(1 + (g - walk) / 8) : 4;
        }
    } else if (pc == S.bump && code_is(n, pc, {0xF0}) && st.bump == 1) {
        uint8_t* b = &ram[0x0500 + (st.bump_col >> 4) * 0xD0 + (st.bump_row & 15) * 16 + (st.bump_col & 15)];
        if (st.pound != 3 || !holds<S>(n, *b)) {
            st.bump = 0;
        } else if (!ram[0x0784]) {
            st.bump = 2;
            // What comes out goes down, if there's room below.
            const bool room = (st.bump_row & 15) < 11 && b[16] == 0;
            st.below = room ? 2 : 0;
            cpu.a = *b;
            cpu.p = uint8_t((cpu.p & ~(nes::Cpu::Z | nes::Cpu::N)) | (*b & 0x80 ? nes::Cpu::N : 0));
            ram[0x06] = uint8_t((st.bump_col >> 4) * 0xD0 + (st.bump_col & 15)), ram[0x07] = 0x05;
            ram[0x02] = uint8_t((st.bump_row & 15) * 16);
            ram[0x04] = 8;
            ram[0x9F] = 0xFF;
        }
    } else if (pc == S.bump_end && code_is(n, pc, {0xA4, 0xEB}) && st.bump == 2) {
        st.bump = 0;
        ram[0x9F] = 0;
        if (st.below == 1) ram[0x23] = 0x80, ram[0x5D] = 0x10, ram[0x4B] = 1, ram[0xA5] = 0;
        if (st.below == 2) st.below = 0;
    } else if (pc == S.block_y && code_is(n, pc, {0x95, 0xD7}) && st.bump == 2) {
        cpu.a = uint8_t((st.bump_row & 15) * 16 + 32);
        if (cpu.x < 2) st.mirror |= uint8_t(1 << cpu.x);
    } else if (pc == S.coin_y && code_is(n, pc, {0x99, 0xDB, 0x00}) && st.bump == 2) {
        if (st.below) cpu.a = uint8_t((st.bump_row & 15) * 16 + 48);
    } else if (pc == S.coin_v && code_is(n, pc, {0x99, 0xAC, 0x00}) && st.bump == 2) {
        if (st.below) cpu.a = 0x01;
    } else if (pc == S.item_y && code_is(n, pc, {0x85, 0xD4}) && st.bump == 2) {
        if (st.below) cpu.a = uint8_t((st.bump_row & 15) * 16 + 40);  // (drawn 8 px down)
    } else if (pc == S.item_st && code_is(n, pc, {0x85, 0x23}) && st.bump == 2) {
        if (st.below) {
            st.below = 1;  // (already out: bump_end)
        }
    } else if (pc == S.block_draw && code_is(n, pc, {0xAD, 0xBC, 0x03})) {
        if (cpu.x < 2 && (st.mirror >> cpu.x & 1)) ram[0x03BC] = uint8_t(2 * (ram[0x03E4 + cpu.x] + 32) - ram[0x03BC]);
    } else if (pc == S.hit && code_is(n, pc, {0xB4, 0x16, 0xC0, 0x2E}) && cpu.x < 5) {
        // Spinning onto something: gone; or, if it's spiky, bounces off it.
        const uint8_t id = ram[0x16 + cpu.x];
        const bool stompable = id <= 0x08 ? id != 0x07 && !(S.halfway != kSmb1.halfway && id == 0x04) : (id >= 0x0E && id <= 0x11) || id == 0x14 || id == 0x33;
        if (st.spin && stompable && ram[0x079F] == 0 && falling(ram) && ram[0x9F] && ram[0xCE] + 12 < ram[0xCF + cpu.x] + 8 && ram[0xB6 + cpu.x] == 1) {
            spin_kill(n, cpu.x);
            ram[0x0491 + cpu.x] |= 1;  // (the game is done with this hit)
        }
        const bool spiky = id == 0x12 || id == 0x0D || (S.halfway != kSmb1.halfway && id == 0x04);
        if (st.spin && spiky && falling(ram) && ram[0x9F] && ram[0xCE] + 12 < ram[0xCF + cpu.x]) {
            ram[0x0433] = 0;
            const uint8_t high = high_bounce(n);
            ram[0x9F] = high ? high : 0xFB;
            ram[0xFF] |= 0x04;
            st.bounced = 1;
        }
    } else if (pc == S.injure && code_is(n, pc, {0xAD, 0x9E, 0x07})) {
        if (st.bounced == 1) st.bounced = 2, st.injury = ram[0x079E], ram[0x079E] = 1;
    } else if (pc == S.injured && code_is(n, pc, {0xA6, 0x08})) {
        if (st.bounced == 2) st.bounced = 0, ram[0x079E] = st.injury;
    } else if (pc == S.offs && code_is(n, pc, {0xBD, 0xD8, 0x03}) && cpu.x < 5) {
        if (st.carry == cpu.x + 1 || st.grace[cpu.x]) ram[0x03D8 + cpu.x] |= 1;  // the carried (or just kicked) shell
    } else if (pc != 0 && pc == S.warp && code_is(n, pc, {0xAD, 0xD6, 0x06})) {
        // Got in all the same: the number its room would have (ScrollLockObject_Warp).
        if ((st.mask & (kSpinJump | kGroundPound | kWallJump)) && warp_zone_waits(ram)) ram[0x06D6] = ram[0x075F] == 0 ? 4 : ram[0x074E] == 1 ? 6 : 5;
    } else if (pc != 0 && (pc == S.stomp[0] || pc == S.stomp[1]) && code_is(n, pc, {0x85, 0x9F, 0x60})) {
        if (const uint8_t high = high_bounce(n)) cpu.a = high;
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
    return {s.warp, s.start, s.stomp[0], s.stomp[1], s.bump, s.bump_end, s.block_y, s.coin_y, s.coin_v, s.item_y, s.item_st, s.block_draw, s.load_area, s.ctrl, s.engine, s.gfx, uint16_t(s.gfx + 3), s.land, s.hit, s.offs, s.injure, s.injured, s.status,
            s.set_routine, uint16_t(s.set_routine + 6), uint16_t(s.set_routine + 10)};
}

// The level's checkpoint (where a lost life starts again): HalfwayPageNybbles has a page for each
// level; it counts once the screen's left edge is on it (which puts the player about 112 px in).
template <const Sites& S>
void fill(Nes& n, nes::FrameCapture& c) {
    uint8_t* ram = n.ram();
    const int page = checkpoint_page<S>(n);
    if (page == 0) return;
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
    // (What's drawn: app/flag_art.hpp.)
    const uint8_t rise = n.ppu().ability.rise;
    add_flag(c, x - 1, top, ram[0x0753] ? 2 : 1, !lit ? 0 : rise < 16 && rise ? 1 + rise / 4 : 5 + ((ram[0x09] >> 3) & 3));
}
}  // namespace smb

}  // namespace

uint8_t nes_abilities(GameId game) {
    if (game == GameId::SMB1 || game == GameId::LostLevels) return kSpinJump | kWallJump | kGroundPound | kStepDown | kCheckpoints | kCarryShells | kHighBounce;
    if (game == GameId::SMB3) return kSpinJump | kWallJump | kGroundPound | kCheckpoints;
    if (game == GameId::SMB2USA) return kSpinJump | kWallJump | kGroundPound | kCheckpoints;
    return 0;
}

void add_flag(nes::FrameCapture& c, int x, int ground, int design, int frame) {
    for (int part = 0; part < 15 && c.extra_count < nes::FrameCapture::kExtras; ++part) {
        auto& e = c.extra[size_t(c.extra_count++)];
        e = {};
        e.x = int16_t(x + part % 3 * 8), e.y = int16_t(ground - 40 + part / 3 * 8);
        e.flag = uint8_t(1 + part), e.tile = uint8_t(frame), e.palette = uint8_t(design), e.dim = frame == 0;
    }
}

void nes_set_ability_input(GameId game, Nes& nes, uint16_t buttons) {
    State& st = nes.ppu().ability;
    const uint8_t mask = uint8_t(buttons >> kAbilityShift) & nes_abilities(game);
    if (mask != 0 && !nes.has_pc_hooks(Nes::kHookMoves)) {
        if (game == GameId::SMB3) nes.set_pc_hooks(Nes::kHookMoves, smb3_moves::kPcs, &smb3_moves::hook, nullptr);
        else if (game == GameId::SMB2USA) nes.set_pc_hooks(Nes::kHookMoves, smb2_moves::kPcs, &smb2_moves::hook, nullptr);
        else if (game == GameId::SMB1) nes.set_pc_hooks(Nes::kHookMoves, smb::pcs(smb::kSmb1), &smb::hook<smb::kSmb1>, nullptr);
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
    if (game == GameId::SMB3 && nes.ppu().ability.mask) smb3_moves::fill(nes, c);
    if (game == GameId::SMB2USA && nes.ppu().ability.mask) smb2_moves::fill(nes, c);
    if (game != GameId::SMB1 && game != GameId::LostLevels) return;
    smb::fill_clouds(nes, c);
    if (!(nes.ppu().ability.mask & kCheckpoints)) return;
    if (game == GameId::SMB1) smb::fill<smb::kSmb1>(nes, c);
    else if (game == GameId::LostLevels) smb::fill<smb::kSmb2j>(nes, c);
}

}  // namespace smbg
