// Ability backports for Super Mario Bros. 2 (USA) (M7b; abilities.hpp): spin jump, wall jump and
// ground pound. No step-down damage (SMB2 has a health meter) and no checkpoint flags yet (their
// places need approval). The rules (docs/milestones/M7b.md, decided from the level survey):
//   - wall jumps off walls inside an area, not off the side walls of vertical areas;
//   - the pound digs through sand (the game's own digging, a tile at a time) and doesn't break
//     bombable walls;
//   - the spin and the pound defeat what they land on, except what has to be ridden and bosses.
//
// RAM and code (Xkeeper0's SMB2 disassembly): Player1JoypadPress $F5 and Player1JoypadHeld $F7 (A
// $80, B $40, Up $08, Down $04, Left $02, Right $01), PlayerState $50 (0: normal, 2: lifting),
// PlayerInAir $99, PlayerXHi/Lo $14/$28, PlayerYHi/Lo $1E/$32, PlayerXVelocity $3C, PlayerYVelocity
// $46 (1/16 px a frame), PlayerCollision $5A (1 right, 2 left, 4 down), PlayerDucking $9A,
// HoldingItem $9C, PlayerDirection $9D (1 right), IsHorizontalLevel $EC. Objects: ObjectType $90,X,
// EnemyState $51,X, positions $15/$29 (x) and $1F/$33 (y), X. The level's tiles: cartridge RAM
// $6000, $F0 a page (15 rows of 16).
#include "classic/abilities.hpp"

#include <algorithm>

namespace smbg {
namespace smb2_moves {

using nes::Nes;
using State = nes::Ppu::AbilityState;

// PRG bank 0 (at $8000): HandlePlayerState, LDA PlayerState before its jump table (every state);
// HandlePlayerState_Normal, JSR PlayerTileCollision (after gravity, jumping and ducking).
constexpr uint16_t kState = 0x8A2A, kAfterJump = 0x8A47;
// PRG bank 3 (at $A000): CheckCollisionWithPlayer, BEQ after LDY StarInvincibilityTimer (not
// invincible: the player gets hurt, or stands on it). Taken as invincible, it's knocked away.
constexpr uint16_t kStar = 0xB84F;
extern const std::vector<uint16_t> kPcs;
const std::vector<uint16_t> kPcs{kState, kAfterJump, kStar};

constexpr int kPress = 0xF5, kHeld = 0xF7, kPlayerState = 0x50, kInAir = 0x99, kXVel = 0x3C, kYVel = 0x46;
constexpr int kCollision = 0x5A, kDucking = 0x9A, kHolding = 0x9C, kDirection = 0x9D, kHorizontal = 0xEC;
constexpr int kQuicksand = 0x04DF, kCarpet = 0x04B2, kRocket = 0x04C7, kStar_ = 0x04E0, kFloat = 0x04C9, kFloatLength = 0x0553;
constexpr int kJumpSpeed = 0x054C, kCarried = 0x042D, kObjectType = 0x90, kEnemyState = 0x51;
constexpr int kSfx1 = 0x0602, kSfx2 = 0x0604;
constexpr uint8_t kA = 0x80, kB = 0x40, kUp = 0x08, kDown = 0x04, kLeft = 0x02, kRight = 0x01;
constexpr uint8_t kSand = 0x93, kLifting = 2, kPuff = 5;
constexpr int kHang = 12;                 // frames the pound hangs first
constexpr uint8_t kPoundSpeed = 0x48;     // (the game's own falls stop at $39)
constexpr uint8_t kSlideSpeed = 0x10, kWallJumpX = 0x18;
constexpr uint8_t kSpinBounce = 0xC8;     // off what a spin defeated

// What the spin and the pound defeat: shyguys, Tweeter, snifits, Bob-ombs, ninjis, beezos,
// Hoopstar, cobrats, Flurry. Not: what's ridden (Ostro, Albatoss, Pidgit, Trouter, Autobomb,
// bullets, eggs), bosses, spiky ones (they hurt, as ever), or things.
bool defeatable(uint8_t type) {
    switch (type) {
        case 0x01: case 0x02: case 0x03: case 0x05: case 0x06: case 0x07: case 0x09:
        case 0x0D: case 0x0E: case 0x0F: case 0x10: case 0x14: case 0x18: case 0x19: case 0x29:
            return true;
        default: return false;
    }
}

bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}
int px(const uint8_t* r) { return r[0x14] * 256 + r[0x28]; }
int py(const uint8_t* r) { return r[0x1E] * 256 + r[0x32]; }
bool falling(const uint8_t* r) { return r[kYVel] < 0x80; }

// The level's tile at a point (0: outside it).
uint8_t tile(Nes& n, int x, int y) {
    const uint8_t* r = n.ram();
    if (x < 0 || y < 0) return 0;
    int page, row = (y >> 4), col = (x >> 4) & 15;
    if (r[kHorizontal]) {
        page = x >> 8;
        if (row >= 15) return 0;
    } else {
        page = row / 15, row %= 15;
    }
    if (page > 9) return 0;
    return n.mapper()->cpu_read(uint16_t(0x6000 + page * 0xF0 + row * 16 + col), 0);
}

void reset(State& st) { st.spin = st.pound = st.slide = st.coyote = st.lock = st.spin_new = 0; }

// Before the player's own code (every state): the pad it will see, and the moves.
void control(Nes& n) {
    uint8_t* r = n.ram();
    State& st = n.ppu().ability;
    if (st.gfx) r[kDirection] = st.face;  // (turned round while he spun)
    st.gfx = 0;
    // The pound dug the sand under him last frame (as pulling it up): falling again instead. (If
    // the game didn't dig, he's off the tile's middle: he just lands.)
    if (st.pound == 4) {
        if (r[kPlayerState] == kLifting) {
            const uint8_t i = r[kCarried];
            if (i < 9) r[kEnemyState + i] = kPuff;
            r[kPlayerState] = 0, r[kHolding] = 0, r[kInAir] = 1;
            r[kYVel] = kPoundSpeed;
            st.pound = 2;
        } else {
            st.pound = 3, st.timer = 8;
        }
    }
    const bool spin_pressed = st.spin_held && !st.spin_prev;
    st.spin_prev = st.spin_held;
    uint8_t held = r[kHeld], press = r[kPress];
    // Down pressed, from the pad itself: a charged jump clears the held buttons as it starts
    // (PlayerStartJump), so the game's own press would show Down again the next frame.
    const bool down_pressed = (held & kDown) && !(st.prev & kDown);
    st.prev = held;
    if (r[kPlayerState] != 0 || r[kQuicksand] >= 2 || r[kCarpet] || r[kRocket]) {
        reset(st);
        return;
    }
    const bool air = r[kInAir] != 0;
    if (!air) {
        if (st.pound == 1 || st.pound == 2) {
            // Onto sand: dug as B would pull it up (PlayerTileCollision does it this frame).
            const int x = px(r) + 8, feet = py(r) + 32;
            if (tile(n, x, feet) == kSand && !r[kHolding]) {
                st.pound = 4;
                press = uint8_t((press | kB) & ~kA), held = uint8_t(held & ~kDown);
                r[kDucking] = 0;
                r[kHeld] = held, r[kPress] = press;
                return;
            }
            st.pound = 3, st.timer = 8;
        }
        st.spin = st.lock = st.slide = st.coyote = 0;
    }
    if (st.pound == 3) {  // landed: a moment before he moves
        held = uint8_t(held & ~(kA | kLeft | kRight)), press = uint8_t(press & ~kA);
        if (st.timer && --st.timer == 0) st.pound = 0;
    }

    if ((st.mask & kSpinJump) && st.pound == 0 && !r[kHolding]) {
        if (!air && spin_pressed) {
            st.spin = st.spin_new = 1;
            press |= kA;
        }
        if (st.spin_held) held |= kA;  // as high as it's held
    }
    if ((st.mask & kGroundPound) && air && down_pressed && st.pound == 0 && !r[kHolding]) {
        st.pound = 1, st.timer = kHang;
        st.spin = st.slide = st.coyote = st.lock = 0;
        r[kFloat] = 0;  // (no floating)
    }
    if (st.pound == 1 || st.pound == 2) {
        if ((press & kUp) && st.pound == 2) {
            st.pound = 0;  // Up: never mind
        } else {
            held = uint8_t((held & ~(kA | kLeft | kRight)) | kDown), press = uint8_t(press & ~kA);  // (crouched, as ducking)
            r[kXVel] = 0;
        }
    }

    if ((st.mask & kWallJump) && air && st.pound == 0 && st.lock == 0 && !r[kHolding]) {
        uint8_t touch = 0;
        if ((held & kRight) && (r[kCollision] & 0x01)) touch = 1;
        if ((held & kLeft) && (r[kCollision] & 0x02)) touch = 2;
        // Not the side walls of a vertical area (its outer two columns): they run up most climbs.
        if (touch && !r[kHorizontal]) {
            const int col = touch == 1 ? ((px(r) + 16) >> 4) & 15 : ((px(r) - 1) >> 4) & 15;
            if (col <= 1 || col >= 14) touch = 0;
        }
        st.slide = 0;
        if (touch && falling(r)) {
            st.slide = touch, st.coyote = 6, st.wall = touch;
            st.spin = 0;
        } else if (st.coyote) {
            --st.coyote;
        }
        if (st.coyote && (press & kA)) {
            const bool right = st.wall == 2;  // away from it
            r[kXVel] = right ? kWallJumpX : uint8_t(-kWallJumpX);
            r[kYVel] = r[kJumpSpeed];
            r[kDirection] = right ? 1 : 0;
            r[kFloat] = r[kFloatLength];
            r[kSfx2] |= 0x01;  // the jump sound
            press = uint8_t(press & ~kA);
            st.slide = st.coyote = 0;
            st.lock = 12, st.lock_dir = right ? kRight : kLeft;
        }
    } else {
        st.slide = 0;
    }
    if (st.lock) {  // away from the wall for a moment
        held = uint8_t((held & ~(kLeft | kRight)) | st.lock_dir);
        --st.lock;
    }
    r[kHeld] = held, r[kPress] = press;
}

// After gravity and the jump: the speeds the moves want, and the spin's look.
void after_jump(Nes& n) {
    uint8_t* r = n.ram();
    State& st = n.ppu().ability;
    if (r[kPlayerState] != 0) return;
    if (st.spin_new) {  // SMB3's tail swing instead of the jump sound (when there is one)
        st.spin_new = 0;
        if (st.own_sfx & 1) {
            r[kSfx2] &= uint8_t(~0x01);
            st.sfx |= 1;
        }
    }
    if (st.pound == 1) {
        r[kYVel] = 0, r[kXVel] = 0;
        if (--st.timer == 0) st.pound = 2;
    } else if (st.pound == 2) {
        r[kYVel] = kPoundSpeed, r[kXVel] = 0;
    } else if (st.slide && r[kYVel] < 0x80 && r[kYVel] > kSlideSpeed) {
        r[kYVel] = kSlideSpeed;
    }
    if (st.spin && r[kInAir]) {  // turning round and round
        st.gfx = 1, st.face = r[kDirection];
        r[kDirection] = uint8_t((r[0x10] >> 2) & 1);
    }
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* r = n.ram();
    State& st = n.ppu().ability;
    if (pc == kState && code_is(n, pc, {0xA5, 0x50, 0x20})) {
        control(n);
    } else if (pc == kAfterJump && code_is(n, pc, {0x20}) && code_is(n, uint16_t(pc - 3), {0x20, 0x1A, 0x8C})) {
        after_jump(n);
    } else if (pc == kStar && code_is(n, pc, {0xF0}) && code_is(n, uint16_t(pc - 3), {0xAC, 0xE0, 0x04})) {
        // Landing on it in a spin or a pound: knocked away, as the star does.
        const int i = r[0x12];
        if (i < 0 || i > 8 || !(st.spin || st.pound == 2) || !falling(r) || r[kStar_]) return;
        if (!defeatable(r[kObjectType + i]) || r[kEnemyState + i] != 1) return;
        const int ey = r[0x1F + i] * 256 + r[0x33 + i];
        if (py(r) + 20 > ey) return;  // (from the side)
        cpu.p = uint8_t(cpu.p & ~nes::Cpu::Z);
        if (st.spin) r[kYVel] = kSpinBounce, r[kInAir] = 1;
        if (st.own_sfx & 2) st.sfx |= 2;
        else r[kSfx1] |= 0x20;  // SoundEffect1_EnemyHit
    }
}

}  // namespace smb2_moves
}  // namespace smbg
