// Ability backports for Super Mario Bros. 3 (M7b; abilities.hpp): spin jump, wall jump, ground
// pound. SMB3 already has shell carrying, step-down damage and higher bounces with jump held.
//
// RAM (Southbird's names): Pad_Holding $17 and Pad_Input $18 (A $80, B $40, Up $08, Down $04, Left
// $02, Right $01), Player_X/XHi $90/$75, Player_Y/YHi $A2/$87, Player_XVel $BD, Player_YVel $CF (1/16
// px), Player_InAir $D8, Player_Suit $ED (0 small, 1 big, 2 fire, 3 raccoon, 4 frog, 5 tanooki, 6
// hammer), Player_Frame $EE, Player_FlipBits $EF, Player_InWater $0575, Player_Kuribo $0577,
// Player_Statue $057A, Player_IsDying $F1, Level_VertScroll $0543/$0542. Objects: state $0661,X, id
// $0671,X. The level's tiles are in cartridge RAM: $6000, $1B0 a screen, rows of 16.
#include "classic/abilities.hpp"

#include <algorithm>

#include "nes/compositor.hpp"

namespace smbg {
namespace smb3_moves {

using nes::Nes;
using State = nes::Ppu::AbilityState;

constexpr uint16_t kCtrl = 0xA6BB;      // PRG008, the player's routine: LDA Player_FlipBits / STA $056C
constexpr uint16_t kJumpSound = 0xAC46; // PRG008, a jump starting: STA Sound_QPlayer
constexpr uint16_t kTileUp = 0xB6E2;    // PRG008, a tile touched (X: 0-1 the feet): BPL after LDA Player_YVel
constexpr uint16_t kTileMask = 0xB70D;  // ... BEQ: does this part of the player work this tile?
constexpr uint16_t kTileHit = 0xB722;   // ... BMI: it was hit (Y: minus, it shattered)
constexpr uint16_t kBounce = 0xA4B1;    // PRG001, a hit block bouncing: STA (its direction), then BEQ: 0 launches the player like a note block
constexpr uint16_t kSpiky = 0xD26D;     // PRG000: landing on something that can't be stomped: BNE (does it anyway)
constexpr uint16_t kAfter = 0xD27A;     // ... BNE (leave)
constexpr uint16_t kShell = 0xD29B;     // PRG000: landing on it: LDA Objects_State,X / CMP #3
constexpr uint16_t kStomp = 0xD2B4;     // PRG000: stomped: LDA #8
constexpr uint16_t kStompSound = 0xD2C2;  // ... STA Sound_QPlayer
constexpr uint16_t kDone1 = 0xD322, kDone2 = 0xD330;  // ... its ends: RTS
constexpr uint16_t kDraw = 0xCE9F;      // PRG029, drawing the player: LDX Player_Frame
extern const std::vector<uint16_t> kPcs;
const std::vector<uint16_t> kPcs{kCtrl, kJumpSound, kTileUp, kTileMask, kTileHit, kBounce, kSpiky, kAfter, kShell, kStomp, kStompSound, kDone1, kDone2, kDraw};

constexpr uint8_t kBrick = 0x67;

bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}
int px(const uint8_t* ram) { return ram[0x75] * 256 + ram[0x90]; }
int py(const uint8_t* ram) { return int8_t(ram[0x87]) * 256 + ram[0xA2]; }
bool falling(const uint8_t* ram) { return ram[0xCF] < 0x80; }

// Something solid from every side (Tile_AttrTable's second four, copied to $7E98).
bool wall(Nes& n, int x, int y) {
    const uint8_t* ram = n.ram();
    if (ram[0x03EF] || x < 0 || x >= (ram[0x22] + 1) * 256 || y < 0 || y >= 0x1B0) return false;  // ($03EF: a vertical level)
    const uint8_t t = n.mapper()->cpu_read(uint16_t(0x6000 + (x >> 8) * 0x1B0 + (y >> 4) * 16 + ((x >> 4) & 15)), 0);
    return t >= n.mapper()->cpu_read(uint16_t(0x7E98 + (t >> 6)), 0);
}

void reset(State& st) { st.spin = st.pound = st.slide = st.coyote = st.lock = st.broke = st.spin_new = st.bump = 0; }

// Before the player's own code: the pad it will see, and the moves.
void control(Nes& n) {
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    if (st.gfx) ram[0xEE] = st.crouch, ram[0xEF] = st.face;  // (put aside while he was drawn)
    st.gfx = 0;
    for (auto& c : st.clouds)
        if (c.age && ++c.age > 16) c.age = 0;
    uint8_t saved = ram[0x17], input = ram[0x18];
    const uint8_t pressed = uint8_t(saved & ~st.prev);
    st.prev = saved;
    const bool spin_pressed = st.spin_held && !st.spin_prev;
    st.spin_prev = st.spin_held;
    if (ram[0xF1] || ram[0x0577] || ram[0x0575] || ram[0x056B] || ram[0x057A] || ram[0x0571] || ram[0xED] == 4) {
        reset(st);  // (dying, in Kuribo's shoe, water, on a vine, a statue, in a pipe, a frog)
        return;
    }
    if (st.bump) {  // on a block he pounded, while it bounces (it isn't there meanwhile)
        --st.bump;
        ram[0xA2] = st.bump_row, ram[0x87] = st.bump_col;
        ram[0xD8] = ram[0xCF] = 0;
    }
    bool air = ram[0xD8] != 0;
    if (!air && st.broke && (st.pound == 2 || st.spin)) {  // through the brick
        ram[0xD8] = 1;
        ram[0xCF] = st.spin ? 0xE0 : 0x40;
        air = true;
    }
    st.broke = 0;
    if (!air) {
        if (st.pound == 1 || st.pound == 2) {
            st.pound = 3, st.timer = ram[0x0516] && (saved & 0x04) ? 40 : 8;  // (longer on a many-coin brick: it has to settle)
            ram[0x04F1] |= 0x02;  // thud
        }
        st.spin = st.lock = st.slide = st.coyote = 0;
    }

    if ((st.mask & kSpinJump) && st.pound == 0) {
        if (!air && spin_pressed) {
            st.spin = st.spin_new = 1;
            input |= 0x80;
        }
        if (st.spin_held) saved |= 0x80;  // as high as it's held
    }
    if ((st.mask & kGroundPound) && air && (pressed & 0x04) && st.pound == 0 && ram[0x041F] == 0 && !(ram[0xED] == 5 && (saved & 0x40))) {
        st.pound = 1, st.timer = 12;
        st.spin = st.slide = st.coyote = st.lock = 0;
    }
    if (st.pound == 1 || st.pound == 2) {
        if ((saved & 0x08) && st.pound == 2) st.pound = 0;             // Up: never mind
        else if (ram[0xED] == 5 && (input & 0x40)) st.pound = 0;       // Tanooki Mario turns into a statue
        else {
            saved &= uint8_t(~0x83), input &= uint8_t(~0x80);
            ram[0xBD] = ram[0xF0] = 0;
            if (st.pound == 1) {  // hangs for a moment
                ram[0xCF] = 0;
                if (--st.timer == 0) st.pound = 2;
            } else if (falling(ram)) {
                ram[0xCF] = 0x40;
            } else {
                st.pound = 0;  // (bounced off an enemy)
            }
        }
    } else if (st.pound == 3) {  // landed
        if (!(saved & 0x04)) st.timer = std::min<uint8_t>(st.timer, 8);
        saved &= uint8_t(~0x83), input &= uint8_t(~0x80);
        if (st.timer && --st.timer == 0) st.pound = 0;
    }

    if ((st.mask & kWallJump) && air && st.pound == 0 && st.lock == 0) {
        const int x = px(ram), low = py(ram) + 26, mid = py(ram) + 18;
        uint8_t touch = 0;
        if ((saved & 0x01) && wall(n, x + 15, low) && wall(n, x + 15, mid)) touch = 1;
        if ((saved & 0x02) && wall(n, x, low) && wall(n, x, mid)) touch = 2;
        st.slide = 0;
        if (touch && falling(ram)) {
            st.slide = touch, st.coyote = 6, st.wall = touch;
            st.spin = 0;
            if (ram[0xCF] > 0x10) ram[0xCF] = 0x10;  // slides, slowly
        } else if (st.coyote) {
            --st.coyote;
        }
        if (st.coyote && (pressed & 0x80)) {
            const bool right = st.wall == 2;  // away from it
            ram[0xBD] = right ? 0x20 : 0xE0;
            ram[0xCF] = 0xC8;
            ram[0xEF] = right ? 0x40 : 0x00;
            ram[0xF0] = 0;
            ram[0x04F1] |= 0x01;  // the jump sound
            input &= uint8_t(~0x80);  // (no tail wag)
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
    ram[0x17] = saved, ram[0x18] = input;
}

// Are the feet (a tile at their place) to work the tile as a head from below would?
bool feet_hit(const Nes& cn, uint8_t tile) {
    Nes& n = const_cast<Nes&>(cn);
    const uint8_t* ram = n.ram();
    const State& st = n.ppu().ability;
    if (!falling(ram)) return false;
    if (st.pound == 2) return true;
    if (st.pound == 3) return (st.prev & 0x04) && ram[0x0516];  // held on a many-coin brick
    return st.spin && ram[0xED] && tile == kBrick;
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    State& st = n.ppu().ability;
    auto set = [&](uint8_t flag, bool on) { cpu.p = uint8_t(on ? cpu.p | flag : cpu.p & ~flag); };
    if (pc == kCtrl && code_is(n, pc, {0xA5, 0xEF, 0x8D, 0x6C, 0x05})) {
        control(n);
    } else if (pc == kJumpSound && code_is(n, pc, {0x8D, 0xF1, 0x04})) {
        if (st.spin_new) {  // the tail swing's sound instead
            cpu.a &= uint8_t(~0x01);
            ram[0x04F2] |= 0xB0;
            st.spin_new = 0;
        }
    } else if (pc == kTileUp && code_is(n, pc, {0x10, 0x0B})) {
        if (cpu.x < 2 && feet_hit(n, ram[0x0603 + cpu.x])) set(nes::Cpu::N, true);
    } else if (pc == kTileMask && code_is(n, pc, {0xF0, 0xEC})) {
        if (cpu.x < 2 && cpu.y == 4 && feet_hit(n, ram[0x0603 + cpu.x])) set(nes::Cpu::Z, false);
    } else if (pc == kTileHit && code_is(n, pc, {0x30, 0x26})) {
        if (cpu.x < 2 && feet_hit(n, ram[0x0603 + cpu.x])) {
            if (cpu.y & 0x80) st.broke = 1;
            else if (st.pound) {
                st.bump = 14;
                const int y = (py(ram) + 2) & ~15;  // (he lands on it this frame)
                st.bump_row = uint8_t(y), st.bump_col = uint8_t(y >> 8);
                if (st.pound == 3) st.timer = 40;
            }
        }
    } else if (pc == kBounce && code_is(n, pc, {0x9D, 0x91, 0x06})) {
        if (st.bump) set(nes::Cpu::Z, false), ram[0x057E] = 1;
    } else if (pc == kSpiky && code_is(n, pc, {0xD0, 0x03})) {
        if (st.spin && falling(ram) && !ram[0x0575]) set(nes::Cpu::Z, false), st.bounced = 1;
    } else if (pc == kAfter && code_is(n, pc, {0xD0, 0x37})) {
        if (st.bounced) {  // off it, and it's unharmed
            st.bounced = 0;
            set(nes::Cpu::Z, false);
            ram[0xCF] = 0xC0;
            ram[0x04F1] |= 0x04;
            if (cpu.x < 8) ram[0x0520 + cpu.x] = 8;
        }
    } else if (pc == kShell && code_is(n, pc, {0xBD, 0x61, 0x06, 0xC9, 0x03})) {
        if (st.spin && cpu.x < 5 && ram[0x0661 + cpu.x] == 3) ram[0x0661 + cpu.x] = 2;  // a shell goes too
    } else if (pc == kStomp && code_is(n, pc, {0xA9, 0x08, 0x9D})) {
        st.kill = st.spin && cpu.x < 5 ? uint8_t(cpu.x + 1) : 0;
    } else if (pc == kStompSound && code_is(n, pc, {0x8D, 0xF1, 0x04})) {
        if (st.kill == cpu.x + 1 && (st.own_sfx & 2)) {
            cpu.a &= uint8_t(~0x04);
            st.sfx |= 2;
        }
    } else if ((pc == kDone1 || pc == kDone2) && code_is(n, pc, {0x60}) && st.kill && st.kill == cpu.x + 1) {
        const int i = cpu.x;  // gone, in a small cloud
        st.kill = 0;
        ram[0x0661 + i] = 0;
        State::Cloud* c = &st.clouds[0];
        for (auto& o : st.clouds)
            if (c->age && (o.age == 0 || o.age > c->age)) c = &o;
        c->x = ram[0x76 + i] * 256 + ram[0x91 + i], c->age = 1;
        c->y = int16_t(int8_t(ram[0x88 + i]) * 256 + ram[0xA3 + i]);
    } else if (pc == kDraw && code_is(n, pc, {0xA6, 0xEE, 0xBD})) {
        // Poses, from the game's own frames: coming out of a pipe (front), climbing (back), sliding down a slope, turning.
        if (st.gfx || ram[0x0571] || ram[0xF1]) return;
        static constexpr uint8_t back[7] = {0x4A, 0x2C, 0x2C, 0x2C, 0x28, 0x2C, 0x2C};
        const uint8_t suit = std::min<uint8_t>(ram[0xED], 6);
        int frame = -1;
        uint8_t flip = ram[0xEF];
        if (st.spin && ram[0xD8]) {  // side, front, side, back
            const int turn = (ram[0x15] >> 1) & 3;
            if (turn == 1) frame = suit ? 0x05 : 0x32;
            else if (turn == 3) frame = back[suit];
            else frame = ram[0xEE];
            if (turn == 2) flip ^= 0x40;
        } else if (st.pound) {
            frame = suit ? 0x31 : 0x33;
        } else if (st.slide) {
            frame = suit ? 0x30 : 0x41;  // turning round at a run
            flip = st.slide == 1 ? 0x00 : 0x40;  // away from the wall
        }
        if (frame < 0) return;
        st.gfx = 1, st.crouch = ram[0xEE], st.face = ram[0xEF];
        ram[0xEE] = uint8_t(frame), ram[0xEF] = flip;
    }
}

// The clouds where enemies vanished.
void fill(Nes& n, nes::FrameCapture& c) {
    const uint8_t* ram = n.ram();
    if (ram[0x070A] == 0) return;
    const int left = ram[0x12] * 256 + ram[0xFD], top = int8_t(ram[0x0542]) * 256 + ram[0x0543];
    for (const auto& o : n.ppu().ability.clouds) {
        if (!o.age) continue;
        for (int part = 0; part < 4 && c.extra_count < nes::FrameCapture::kExtras; ++part) {
            auto& e = c.extra[size_t(c.extra_count++)];
            e = {};
            e.x = int16_t(o.x - left + (part & 1) * 8), e.y = int16_t(o.y - top + (part >> 1) * 8);
            e.cloud = uint8_t(1 + std::min((o.age - 1) / 4, 3) * 4 + part);
        }
    }
}

}  // namespace smb3_moves
}  // namespace smbg
