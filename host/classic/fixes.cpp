#include "classic/fixes.hpp"

#include <initializer_list>
#include <vector>

namespace smbg {
namespace {

using nes::Nes;

bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}

namespace smb2 {

// PRG bank 15 (fixed, $C000): DoAreaReset's loop over the objects (X), at JSR AreaResetEnemyDestroy
// for each one there is, after an object being carried has been noted to carry over.
constexpr uint16_t kDestroy = 0xF6FB;
constexpr int kEnemyState = 0x51, kObjectType = 0x90, kCarriedOver = 0x04AF;
constexpr int kSlotMachineCoins = 0x062B, kSfx2 = 0x0604;
constexpr uint8_t kCoin = 0x36, kAlive = 1, kCoinGet = 0x04;

void hook(void*, Nes& n, uint16_t pc) {
    const int x = n.cpu().x;
    if (pc == kDestroy && x < 9 && code_is(n, pc, {0x20}) && code_is(n, uint16_t(pc - 9), {0xB5, 0x90, 0xC9, 0x39, 0xF0, 0x03, 0x8D, 0xAF, 0x04})) {
        // A coin from the grass (Subspace ending as it's pulled, or as it flies off): collected
        // now, as it would have been a moment later, and not carried over (or lost).
        uint8_t* ram = n.ram();
        if (ram[kObjectType + x] != kCoin || ram[kEnemyState + x] != kAlive) return;
        ++ram[kSlotMachineCoins];
        ram[kSfx2] = kCoinGet;
        if (ram[kCarriedOver] == kCoin) ram[kCarriedOver] = 0;
    }
}
const std::vector<uint16_t> kPcs{kDestroy};

}  // namespace smb2
}  // namespace

void nes_install_fixes(GameId game, Nes& nes) {
    if (game == GameId::SMB2USA) nes.set_pc_hooks(Nes::kHookFixes, smb2::kPcs, &smb2::hook, nullptr);
    else nes.set_pc_hooks(Nes::kHookFixes, {}, nullptr, nullptr);
}

}  // namespace smbg
