// Ability backports for Super Mario World (M7b, PLAN §5.1b): wall jump, ground pound, step-down
// damage and Yoshi's flutter jump. SMW has its own spin jump, midway gates and shell carrying.
//
// Hooks in the player's own routine (bank 0, labels from the SMWDisX disassembly). Each frame in a
// level, outside water, vines and the P-balloon, it runs:
//   $00CD82 JSR CODE_00D5F2   input: jumping, walking
//   $00CD85 JSR CODE_00D062
//   $00CD88 JSR CODE_00D7E4   cape flight and gravity
//   $00CD8B JSL CODE_00CEB1   the pose ($13E0)
//   $00CD8F LDY PlayerRidingYoshi
// so the moves look at this frame's collision ($77, set before), start a jump with the game's own
// code, and set speeds after gravity and the pose after the game's.
//
// Their state is in work RAM the game never uses ($7EC100-$7EC67F is free), so save states,
// rewind and run-ahead carry it.
#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <vector>

#include "classic/abilities.hpp"
#include "runtime/snes/runner.hpp"

namespace smbg {
namespace {

constexpr uint32_t kInput = 0x00CD82, kAfterInput = 0x00CD85, kAfterGravity = 0x00CD8B, kAfterPose = 0x00CD8F;
constexpr uint32_t kHurtMario = 0x00F5B7;  // HurtMario (JSL'd)
// HandleFunctionalBlockByID: a ? block, note block, switch... touched (A: the block, Y: the side
// it's touched from, 0 below ... 3 above). The tile under Mario's feet comes here with Y = 3,
// which most blocks ignore.
constexpr uint32_t kBlock = 0x00F17F;
// Yoshi's graphics (X: his slot): LDA $1602,X, his body frame (0-2 walking, 5 rising, 2 falling).
constexpr uint32_t kYoshiGfx = 0x01EE61;

// RAM (SMWDisX rammap.asm)
constexpr int kHold = 0x15, kPress = 0x16, kHoldAX = 0x17, kPressAX = 0x18;  // byetudlr, axlr----
constexpr int kPowerup = 0x19, kAnimation = 0x71, kInAir = 0x72, kDucking = 0x73, kClimbing = 0x74, kInWater = 0x75;
constexpr int kDirection = 0x76, kBlocked = 0x77, kXSpeed = 0x7B, kXSub = 0x7A, kYSpeed = 0x7D, kSpriteLock = 0x9D;
constexpr int kPose = 0x13E0, kFlight = 0x1407, kSpin = 0x140D, kCarrying = 0x148F, kStar = 0x1490, kEndLevel = 0x1493;
constexpr int kIFrames = 0x1497, kBalloon = 0x13F3, kYoshi = 0x187A, kCloudCoins = 0x18E3, kSfx0 = 0x1DF9, kSfx3 = 0x1DFC;
constexpr int kWallrun = 0x13E3;  // WallrunningType
constexpr int kCamera = 0x1462;   // NextLayer1XPos
constexpr int kYoshiWings = 0x1410;  // YoshiHasWingsGfx: a winged Yoshi flies instead
constexpr int kYoshiSlot = 0x18DF, kSpriteFrame = 0x1602;  // (his slot + 1)

// The moves' own state.
constexpr int kState = 0xC100;
enum : int { kMagic, kSlide, kLock, kLockDir, kPound, kWallJumped, kAirWas, kSlideGrace, kFlutterTime, kFlutterUsed, kFlutterSpeed, kCount };
constexpr uint8_t kMagicValue = 0x5A;
constexpr uint8_t kFalling = 0x80;  // (kPound) the drop, after hanging
constexpr int kHang = 14;           // frames he hangs in the air first
constexpr int kLockFrames = 12;     // after a wall jump, the direction away is held this long
constexpr uint8_t kSlideSpeed = 0x10, kPoundSpeed = 0x50, kWallJumpX = 0x20;
// Poses (PlayerPose): sliding down a slope for the pound, and for the wall slide the one he skids with.
constexpr uint8_t kPoundPose = 0x1C, kSlidePose = 0x0D;
// Yoshi's flutter: a slow sink (towards +$10, a pixel a frame) for 12 frames, then a lift (4 a
// frame less, to -$20) to frame 28; then the game's gravity again (the top, then the fall).
constexpr int kFlutterSink = 12, kFlutterFrames = 28;
constexpr int kFlutterDown = 0x10, kFlutterUp = -0x20, kFlutterPush = 4;
constexpr int kFlutterSound = 0x0E, kFlutterSoundEvery = 6;  // SFX_SWIM ($1DF9), a soft flap

uint8_t* w() { return rt816::wram(); }
uint8_t& st(int i) { return w()[kState + i]; }
bool code_is(uint32_t pc, std::initializer_list<uint8_t> bytes) {
    uint32_t a = pc;
    for (uint8_t b : bytes)
        if (rt816::peek(a++) != b) return false;
    return true;
}

void clear_state() {
    for (int i = 0; i < kCount; ++i) st(i) = 0;
    st(kMagic) = kMagicValue;
}

// Mario as himself: no animation, Yoshi (unless `yoshi`), vine, water, cape flight, balloon or
// frozen sprites.
bool free_to_move(bool yoshi = false) {
    const uint8_t* r = w();
    return r[kAnimation] == 0 && (yoshi || r[kYoshi] == 0) && r[kClimbing] == 0 && r[kInWater] == 0 && r[kFlight] == 0 && r[kBalloon] == 0 &&
           r[kSpriteLock] == 0 && r[kEndLevel] == 0;
}

void before_input(uint8_t on) {
    uint8_t* r = w();
    if (st(kMagic) != kMagicValue) clear_state();
    st(kWallJumped) = 0;
    if (!free_to_move(true)) {
        st(kSlide) = st(kLock) = st(kPound) = 0;
        return;
    }
    if (r[kYoshi]) st(kSlide) = st(kLock) = 0;  // on Yoshi: the pound only
    if (!(on & kGroundPound)) st(kPound) = 0;
    if (!(on & kWallJump)) st(kSlide) = st(kLock) = 0;
    // Just after a wall jump: away from the wall, whatever's held.
    if (st(kLock)) {
        --st(kLock);
        r[kHold] = uint8_t((r[kHold] & ~0x03) | (st(kLockDir) ? 0x01 : 0x02));
        r[kPress] = uint8_t(r[kPress] & ~0x03);
    }
    const bool jump = (r[kPress] | r[kPressAX]) & 0x80;
    // Off the wall: the game's own jump (it only jumps from the ground), then away from it.
    if ((on & kWallJump) && !r[kYoshi] && st(kSlide) && r[kInAir] && jump && !r[kCarrying] && !st(kPound)) {
        st(kWallJumped) = st(kSlide);
        st(kAirWas) = r[kInAir];
        r[kInAir] = 0;
        if (!(r[kPressAX] & 0x80)) r[kSpin] = 0;  // B: a plain jump (A spins, the game's own)
        r[kDucking] = 0;
        r[kHold] = uint8_t(r[kHold] & ~0x04);
        st(kSlide) = 0;
        return;
    }
    // Down in the air: the pound. Up stops it.
    if ((on & kGroundPound) && r[kInAir] && !st(kPound) && (r[kPress] & 0x04) && !r[kCarrying]) {
        st(kPound) = 1;
        st(kSlide) = 0;
        r[kSfx0] = 0x09;  // the cape's swish
    } else if (st(kPound) && (r[kPress] & 0x08)) {
        st(kPound) = 0;
    }
}

void after_input() {
    uint8_t* r = w();
    if (st(kMagic) != kMagicValue) return;
    if (const int side = st(kWallJumped)) {  // 1: the wall was on the right, 2: on the left
        if (r[kInAir]) {
            const bool right = side == 2;  // away from it
            r[kXSpeed] = right ? kWallJumpX : uint8_t(-kWallJumpX);
            r[kXSub] = 0;
            r[kDirection] = right ? 1 : 0;
            st(kLock) = kLockFrames;
            st(kLockDir) = right ? 1 : 0;
        } else {
            r[kInAir] = st(kAirWas);  // (no jump: something above)
        }
        st(kWallJumped) = 0;
    }
    if (st(kPound)) r[kXSpeed] = r[kXSub] = 0;
}

// On Yoshi, in the air: holding jump (B or A) as he starts to fall, he flutters his legs: a slow
// sink, then a lift a little above where it started. Once a jump; letting go ends it. After the
// game's gravity: the speed is its own each frame (kFlutterSpeed), not the game's.
void flutter(uint8_t on) {
    uint8_t* r = w();
    if (!r[kYoshi] || !r[kInAir] || !(on & kFlutter) || st(kPound) || r[kYoshiWings]) {
        if (!r[kInAir] || !r[kYoshi]) st(kFlutterUsed) = 0;
        st(kFlutterTime) = 0;
        return;
    }
    const bool held = ((r[kHold] | r[kHoldAX]) & 0x80) != 0;
    int k = st(kFlutterTime);
    if (!k) {
        if (st(kFlutterUsed) || !held || int8_t(r[kYSpeed]) < 0) return;
        st(kFlutterUsed) = 1;
        st(kFlutterSpeed) = r[kYSpeed];
    } else if (!held || k >= kFlutterFrames) {
        st(kFlutterTime) = 0;
        return;
    }
    st(kFlutterTime) = uint8_t(++k);
    int v = int8_t(st(kFlutterSpeed));
    if (k <= kFlutterSink) v = v > kFlutterDown ? std::max(kFlutterDown, v - 3) : std::min(kFlutterDown, v + 3);
    else v = std::max(kFlutterUp, v - kFlutterPush);
    st(kFlutterSpeed) = uint8_t(int8_t(v));
    r[kYSpeed] = uint8_t(int8_t(v));
    if ((k - 1) % kFlutterSoundEvery == 0 && !r[kSfx0]) r[kSfx0] = kFlutterSound;
}

// While he flutters, Yoshi's legs kick: his walking frames, two game frames each.
void yoshi_legs() {
    uint8_t* r = w();
    const int k = st(kFlutterTime);
    if (st(kMagic) != kMagicValue || !k || !r[kYoshi] || !code_is(kYoshiGfx, {0xBD, 0x02, 0x16, 0x48})) return;
    const int x = rt816::cpu_x() & 0xFF;
    if (r[kYoshiSlot] != x + 1) return;
    static constexpr uint8_t kKick[] = {0, 1, 2, 1};
    r[kSpriteFrame + x] = kKick[(k >> 1) & 3];
}

void after_gravity(uint8_t on) {
    uint8_t* r = w();
    if (st(kMagic) != kMagicValue || !free_to_move(true)) return;
    flutter(on);
    if (const uint8_t p = st(kPound)) {
        if (!r[kInAir] || (r[kBlocked] & 0x04)) {  // down: a thud
            st(kPound) = 0;
            if (p == kFalling) r[kSfx3] = 0x25;  // SFX_YOSHISTOMP
        } else if (p == kFalling && int8_t(r[kYSpeed]) < 0) {  // bounced off an enemy or a spring: it's over
            st(kPound) = 0;
        } else if (p < kFalling) {
            r[kYSpeed] = 0, r[kXSpeed] = r[kXSub] = 0;
            st(kPound) = p >= kHang ? kFalling : uint8_t(p + 1);
        } else {
            // Falling fast, as a spin jump: the game's own code then breaks turn blocks below (big)
            // and spins enemies away. (On Yoshi a spin would be a jump off him: he just stomps.)
            r[kYSpeed] = kPoundSpeed, r[kXSpeed] = r[kXSub] = 0;
            if (!r[kYoshi]) r[kSpin] = 1;
        }
        st(kSlide) = 0;
        return;
    }
    // Against a wall in the air, falling, holding toward it: a slow slide. (The game only says
    // he's blocked on the frames he moves into the wall, about one in four: the slide lasts
    // a few frames past each.)
    const int was = st(kSlide);
    st(kSlide) = 0;
    if (!(on & kWallJump) || r[kYoshi] || !r[kInAir] || r[kCarrying] || int8_t(r[kYSpeed]) < 0) return;
    int side = (r[kHold] & 0x01) && (r[kBlocked] & 0x01) ? 1 : (r[kHold] & 0x02) && (r[kBlocked] & 0x02) ? 2 : 0;
    // The screen's edges stop him too (CODE_00E9A1: 8 and 232 px from the camera): not walls.
    const int rel = int16_t((r[0x94] | r[0x95] << 8) - (r[kCamera] | r[kCamera + 1] << 8));
    auto at_edge = [&](int s) { return (s == 2 && rel <= 9) || (s == 1 && rel >= 0xE7); };
    if (at_edge(side)) side = 0;
    if (side) {
        st(kSlideGrace) = 0;
    } else if (was && !at_edge(was) && (r[kHold] & (was == 1 ? 0x01 : 0x02)) && st(kSlideGrace) < 6) {
        side = was;
        ++st(kSlideGrace);
    }
    if (!side) return;
    st(kSlide) = uint8_t(side);
    if (r[kYSpeed] > kSlideSpeed) r[kYSpeed] = kSlideSpeed;
}

void after_pose() {
    uint8_t* r = w();
    if (st(kMagic) != kMagicValue || !free_to_move(true)) return;
    if (st(kPound)) {
        if (!r[kYoshi]) r[kPose] = kPoundPose;  // (on Yoshi he sits as he does)
    } else if (const int side = st(kSlide)) {
        r[kPose] = kSlidePose;
        r[kDirection] = side == 1 ? 1 : 0;  // facing the wall, a hand against it
    }
}

// Pounding down onto a block: it's hit as from below (what's in it comes out on top, and the
// block bounces), as a head hits it. Breaking a turn block (A = $21) is the game's own.
void block(uint8_t on) {
    if (!(on & kGroundPound) || st(kMagic) != kMagicValue || st(kPound) != kFalling) return;
    if (!code_is(kBlock, {0xDA, 0x48, 0xBB}) || (rt816::cpu_y() & 0xFF) != 3 || (rt816::cpu_a() & 0xFF) >= 0x1D) return;
    rt816::cpu_y() = uint16_t(rt816::cpu_y() & 0xFF00);
}

// A hit with the fire flower or the cape leaves Mario big: no shrinking, he flashes.
void hurt(uint8_t on) {
    uint8_t* r = w();
    if (!(on & kStepDown) || !code_is(kHurtMario, {0xA5, 0x71})) return;
    if (r[kAnimation] || r[kIFrames] || r[kStar] || r[kEndLevel] || r[kPowerup] < 2) return;
    if (r[kPowerup] == 2 && r[kFlight]) return;  // soaring: the game's own (out of the flight)
    r[kPowerup] = 1;
    r[kIFrames] = 0x7F;  // (and HurtMario returns: he's flashing)
    r[kSfx0] = 0x04;     // SFX_PIPE, the game's power-down sound
    r[kCloudCoins] = 0;
    (void)kWallrun;
}

}  // namespace

std::vector<uint32_t> smw_ability_pcs() { return {kInput, kAfterInput, kAfterGravity, kAfterPose, kHurtMario, kBlock, kYoshiGfx}; }

bool smw_ability_hook(uint32_t pc, uint8_t on) {
    switch (pc) {
        case kInput:
            if (!code_is(pc, {0x20, 0xF2, 0xD5})) return true;
            before_input(on);
            return true;
        case kAfterInput:
            if (code_is(pc, {0x20, 0x62, 0xD0})) after_input();
            return true;
        case kAfterGravity:
            if (code_is(pc, {0x22, 0xB1, 0xCE, 0x00})) after_gravity(on);
            return true;
        case kAfterPose:
            if (code_is(pc, {0xAC, 0x7A, 0x18})) after_pose();
            return true;
        case kHurtMario:
            hurt(on);
            return true;
        case kBlock:
            block(on);
            return true;
        case kYoshiGfx:
            if (on & kFlutter) yoshi_legs();
            return true;
        default: return false;
    }
}

}  // namespace smbg
