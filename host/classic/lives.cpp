#include "classic/lives.hpp"

#include "runtime/snes/runner.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <array>
#include <map>

namespace smbg {
namespace {

using nes::Nes;

// The code bytes at `pc` (program ROM or the disk's code in RAM; reads have no side effects).
bool code_is(Nes& n, uint16_t pc, std::initializer_list<uint8_t> bytes) {
    uint16_t a = pc;
    for (uint8_t b : bytes)
        if (n.mapper()->cpu_read(a++, 0) != b) return false;
    return true;
}
uint8_t& stack_top(Nes& n) { return n.ram()[0x100 | uint8_t(n.cpu().s + 1)]; }

// (Testing) how often each hook changed something: a register or the CPU's RAM.
std::map<uint16_t, uint64_t> g_changes;
template <Nes::PcHook F>
void counted(void* ctx, Nes& n, uint16_t pc) {
    const auto& c = n.cpu();
    const uint8_t a = c.a, x = c.x, y = c.y;
    std::array<uint8_t, 0x800> before;
    std::copy(n.ram(), n.ram() + 0x800, before.begin());
    F(ctx, n, pc);
    if (c.a != a || c.x != x || c.y != y || !std::equal(before.begin(), before.end(), n.ram())) ++g_changes[pc];
}

// ---- Super Mario Bros. and the Lost Levels -------------------------------------------
// Same engine (doppelganger's SMBDIS.ASM names). RAM: NumberofLives $075A, AreaType $074E,
// FloateyNum_Control $0110,x, FlagpoleScore $010F, Square2SoundQueue $FE.
struct SmbSites {
    uint16_t head_collision;  // PlayerHeadCollision, after its PHA (the bumped metatile on the stack)
    uint16_t bumped_chk;      // its JSR BlockBumpedChk (A: the metatile from the block buffer)
    uint16_t floatey_tay;     // FloateyNumbersRoutine's ChkNumTimer TAY (A: the popup; $0B is "1UP")
    uint16_t lose_life;       // PlayerLoseLife's DEC NumberofLives
    uint16_t coin_life;       // GiveOneCoin's INC NumberofLives (100 coins)
    uint16_t coin_life_sfx;   // ... and its STA Square2SoundQueue (the 1-Up sound)
    uint16_t flagpole_1up;    // Lost Levels: STA FlagpoleScore of score #5 (1UP), or 0
    uint16_t lives_text;      // the world screen: PutLives' STA VRAM_Buffer1+8 (the lives digit)
    // Metatiles: the 1-Up bricks (lined, plain) and hidden 1-Up block; the coin bricks.
    uint8_t up_lined, up_plain, up_hidden, coin_lined, coin_plain;
};
// SMB1 (NROM, CPU addresses = ROM).
constexpr SmbSites kSmb1{0xBCEE, 0xBD0F, 0x84D1, 0x91D9, 0xBC1B, 0xBC20, 0, 0x884D, 0x59, 0x5E, 0x60, 0x58, 0x5D};
// The Lost Levels (the disk's SM2MAIN, loaded at $6000).
constexpr SmbSites kSmb2j{0x88AF, 0x88D0, 0x642F, 0x701B, 0x87DC, 0x87E1, 0xAAF3, 0x674D, 0x57, 0x5D, 0x5F, 0x56, 0x5C};

// A 1-Up block's metatile as the multi-coin brick that looks the same (a hidden 1-Up block
// reveals as a coin brick of the area's kind: lined above ground, plain elsewhere).
uint8_t smb_swap(const SmbSites& s, Nes& n, uint8_t m) {
    if (m == s.up_lined) return s.coin_lined;
    if (m == s.up_plain) return s.coin_plain;
    if (m == s.up_hidden) return n.ram()[0x074E] == 1 ? s.coin_lined : s.coin_plain;
    return m;
}

template <const SmbSites& S>
void smb_hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    if (pc == S.head_collision && code_is(n, pc, {0xA9, 0x11})) {
        stack_top(n) = smb_swap(S, n, stack_top(n));
    } else if (pc == S.bumped_chk && code_is(n, pc, {0x20})) {
        cpu.a = smb_swap(S, n, cpu.a);
    } else if (pc == S.floatey_tay && code_is(n, pc, {0xA8, 0xBD, 0x2C, 0x01})) {
        if (cpu.a == 0x0B) {  // "1UP": the chain's top score, 8000, instead
            cpu.a = 0x0A;
            ram[0x110 + cpu.x] = 0x0A;
        }
    } else if (pc == S.lose_life && code_is(n, pc, {0xCE, 0x5A, 0x07})) {
        ++ram[0x075A];  // the DEC that follows leaves the lives as they were: no game over
    } else if (pc == S.coin_life && code_is(n, pc, {0xEE, 0x5A, 0x07})) {
        --ram[0x075A];  // 100 coins: the counter rolls over, no life
    } else if (pc == S.coin_life_sfx && code_is(n, pc, {0x85, 0xFE})) {
        cpu.a = ram[0xFE];  // ... and no 1-Up sound (whatever was queued stays)
    } else if (S.flagpole_1up && pc == S.flagpole_1up && code_is(n, pc, {0x8D, 0x0F, 0x01})) {
        if (cpu.a == 5) cpu.a = 0;  // the flagpole's 1UP: its top score, 5000
    } else if (pc == S.lives_text && code_is(n, pc, {0x8D, 0x09, 0x03})) {
        // No lives counter: blank the "x", the digit and the crown (VRAM_Buffer1 is $0301).
        cpu.a = 0x24;
        ram[0x0301 + 5] = 0x24;
        ram[0x0301 + 7] = 0x24;
    }
}

std::vector<uint16_t> smb_pcs(const SmbSites& s) {
    std::vector<uint16_t> v{s.head_collision, s.bumped_chk, s.floatey_tay, s.lose_life, s.coin_life, s.coin_life_sfx, s.lives_text};
    if (s.flagpole_1up) v.push_back(s.flagpole_1up);
    return v;
}

// ---- Super Mario Bros. 3 (Southbird's disassembly names) -------------------------------
// RAM: Player_Lives $0736,X; Player_Current $0726; Sound_QLevel1 $04F2 (1-up $40, coin $01);
// Sound_QMap $04F6; Coins_Earned $03EC; Card_CoinsToGive $043E; Scores_Value $079E,X;
// Roulette_ShapeLock $0406; Inventory_Items $7D80 (Luigi's +$23; cartridge RAM).
namespace smb3 {
constexpr uint16_t kBlockContents = 0xB716;  // PRG008: LDA LATP_PowerUps,Y (Y: the hit tile's index)
constexpr uint16_t kScoreCap = 0xAA98;       // PRG007: CMP #$0D (A: a score popup's value; $0D is "1UP")
constexpr uint16_t kCardsSound = 0xBD83;     // PRG002 end-level cards: STA Sound_QLevel1 (the 1-up sound)
constexpr uint16_t kCardsXUp = 0xBDA6;       // ... STA Sprite_RAM,Y (the "xUP" sprites' Y)
constexpr uint16_t kCardsLife = 0xBD89;      // ... INC Player_Lives,X (one of the 1/2/3/5 lives)
constexpr uint16_t kRouletteWin = 0xD1E9;    // PRG022 Spade roulette: STA Roulette_Lives (Y: the shape)
constexpr uint16_t kRouletteToGive = 0xD2CA; // ... STA Roulette_LivesToGive
constexpr uint16_t kRouletteXUp = 0xD2D5;    // ... STA Sprite_RAM+$F0 (the rising "xUP" sprites' Y)
constexpr uint16_t kCard1UpLife = 0xDD40;    // PRG022 N-Spade: INC Player_Lives,X (a 1-up pair)
constexpr uint16_t kCard1UpSound = 0xDD45;   // ... STA Sound_QLevel1
constexpr uint16_t kCoinLife = 0xB097;       // PRG026: INC Player_Lives,X (100 coins)
constexpr uint16_t kCoinLifeSound = 0xB09C;  // ... STA Sound_QLevel1
constexpr uint16_t kLoseLife = 0x9123;      // PRG030: DEC Player_Lives,X (death, back on the map)
constexpr uint16_t kLivesTiles = 0xB072;    // PRG026 StatusBar_Fill_Lives: RTS (StatusBar_LivesH/L $7F48/$7F49 filled)

// Tile indexes into LATP_PowerUps: the 10-coin brick, the 1-up brick, the invisible 1-up.
constexpr uint8_t kTile10Coin = 23, kTileBrick1Up = 24, kTileInvis1Up = 28;

uint8_t& lives(Nes& n) { return n.ram()[0x0736 + (n.ram()[0x0726] & 1)]; }

// Player_GetItem: the first empty inventory slot (or the last one, if all are full).
void give_item(Nes& n, uint8_t item) {
    const uint16_t base = uint16_t(0x7D80 + ((n.ram()[0x0726] & 1) ? 0x23 : 0));
    int slot = 27;
    for (int i = 0; i < 27; ++i)
        if (n.mapper()->cpu_read(uint16_t(base + i), 0) == 0) {
            slot = i;
            break;
        }
    n.mapper()->cpu_write(uint16_t(base + slot), item);
}

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    switch (pc) {
        case kBlockContents:
            // A 1-up brick, or an invisible 1-up block, works as a 10-coin brick (and an
            // invisible one turns into one when it's found).
            if (code_is(n, pc, {0xB9, 0x73, 0xB6}) && (cpu.y == kTileBrick1Up || cpu.y == kTileInvis1Up)) {
                cpu.y = kTile10Coin;
                ram[0x05] = kTile10Coin;  // Temp_Var6: the tile it turns into comes from this too
            }
            break;
        case kScoreCap:  // a score that would be "1UP": the chain's top score, 8000, instead
            if (code_is(n, pc, {0xC9, 0x0D}) && cpu.a >= 0x0D) {
                cpu.a = 0x0C;
                ram[0x079E + cpu.x] = uint8_t((ram[0x079E + cpu.x] & 0x80) | 0x0C);
            }
            break;
        case kCardsSound:  // each life of the end-level cards: a coin's sound...
            if (code_is(n, pc, {0x8D, 0xF2, 0x04})) cpu.a = uint8_t((cpu.a & ~0x40) | 0x01);
            break;
        case kCardsLife:  // ... and 10 coins
            if (code_is(n, pc, {0xFE, 0x36, 0x07})) {
                --lives(n);
                ram[0x03EC] = uint8_t(ram[0x03EC] + 10);
            }
            break;
        case kCardsXUp:  // no "xUP" (the coins are its worth)
            if (code_is(n, pc, {0x99, 0x00, 0x02, 0xBD, 0x3F, 0xBD})) cpu.a = 0xF8;
            break;
        case kRouletteWin:  // the matched power-up into the inventory (mushroom, flower, mushroom, star)
            if (code_is(n, pc, {0x8D, 0xF7, 0x7F})) {
                static constexpr uint8_t kItem[4] = {0x01, 0x02, 0x01, 0x09};
                give_item(n, kItem[cpu.y & 3]);
                ram[0x04F6] |= 0x10;  // the card game's "bonus" sound for an item
            }
            break;
        case kRouletteToGive:  // no lives to count out
            if (code_is(n, pc, {0x8D, 0x0D, 0x04})) cpu.a = 0;
            break;
        case kRouletteXUp:  // and no "xUP" rising
            if (code_is(n, pc, {0x8D, 0xF0, 0x02})) cpu.a = 0xF8;
            break;
        case kCard1UpLife:  // N-Spade 1-up pair: 10 coins, like its coin cards
            if (code_is(n, pc, {0xFE, 0x36, 0x07})) {
                --lives(n);
                ram[0x043E] = uint8_t(ram[0x043E] + 10);
            }
            break;
        case kCard1UpSound:
            if (code_is(n, pc, {0x8D, 0xF2, 0x04})) cpu.a = 0x01;
            break;
        case kCoinLife:  // 100 coins: no life...
            if (code_is(n, pc, {0xFE, 0x36, 0x07})) --lives(n);
            break;
        case kCoinLifeSound:  // ... and no 1-up sound
            if (code_is(n, pc, {0x8D, 0xF2, 0x04})) cpu.a = ram[0x04F2];
            break;
        case kLoseLife:  // the DEC that follows leaves the lives as they were: no game over
            if (code_is(n, pc, {0xDE, 0x36, 0x07})) ++lives(n);
            break;
        case kLivesTiles:  // no lives counter: blank tiles for both digits
            if (code_is(n, pc, {0x60}) && code_is(n, uint16_t(pc - 3), {0x8D, 0x48, 0x7F})) {
                n.mapper()->cpu_write(0x7F48, 0xFE);
                n.mapper()->cpu_write(0x7F49, 0xFE);
            }
            break;
        default: break;
    }
}

const std::vector<uint16_t> kPcs{kBlockContents, kScoreCap,     kCardsSound, kCardsXUp, kCardsLife,     kRouletteWin, kRouletteToGive, kRouletteXUp,
                                 kCard1UpLife,   kCard1UpSound, kCoinLife,   kCoinLifeSound, kLoseLife,    kLivesTiles};
}  // namespace smb3

// ---- Super Mario Bros. 2 (Xkeeper's disassembly names) -------------------------------
// RAM: ExtraLives $04ED; PlayerHealth $04C2 ($1F/$2F/$3F for 2/3/4 hearts); PlayerMaxHealth
// $04C3 (0-2: 2-4 hearts); SoundEffectQueue1 $0602; MusicQueue2 $0603; SlotMachineCoins $062B.
// SMB2 has no score, and its coins only buy Bonus Chance spins, which only pay lives (option A
// of the approved table): a 1-up mushroom is a heart (like a Subspace mushroom: one more for
// the rest of the area, health full), and lives a slot win would pay are more spins.
namespace smb2 {
constexpr uint16_t kMushroomLife = 0x904C;   // Award1upMushroom: INC ExtraLives
constexpr uint16_t kMushroomSound = 0x9056;  // ... STA SoundEffectQueue1 (the 1-up sound)
constexpr uint16_t kLoseLife = 0x8A7D;       // LoseALife: DEC ExtraLives
constexpr uint16_t kSlotWin = 0xE8D2;        // AddSlotMachineExtraLives: ADC ExtraLives (A: lives won)
constexpr uint16_t kLivesText = 0xE1B2;      // title card text: LDY #$06 right after the lives digits are stored
constexpr uint16_t kBonusLives = 0xEA76;     // Bonus Chance: STY byte_RAM_599 (its lives digits; STA $059A next)

void hook(void*, Nes& n, uint16_t pc) {
    auto& cpu = n.cpu();
    uint8_t* ram = n.ram();
    switch (pc) {
        case kMushroomLife:
            if (code_is(n, pc, {0xEE, 0xED, 0x04})) {
                --ram[0x04ED];  // (the INC that follows leaves the lives as they were)
                if (ram[0x04C3] < 2) ++ram[0x04C3];
                static constexpr uint8_t kFull[3] = {0x1F, 0x2F, 0x3F};
                ram[0x04C2] = kFull[ram[0x04C3] < 3 ? ram[0x04C3] : 2];
            }
            break;
        case kMushroomSound:  // the Subspace mushroom's jingle instead of the 1-up sound
            if (code_is(n, pc, {0x8D, 0x02, 0x06})) {
                cpu.a = ram[0x0602];
                ram[0x0603] = 0x01;  // Music2_MushroomGetJingle
            }
            break;
        case kLoseLife:  // the DEC that follows leaves the lives as they were: no game over
            if (code_is(n, pc, {0xCE, 0xED, 0x04})) ++ram[0x04ED];
            break;
        case kSlotWin:
            if (code_is(n, pc, {0x6D, 0xED, 0x04})) {
                ram[0x062B] = uint8_t(ram[0x062B] + cpu.a);  // spins, not lives
                cpu.a = 0;
            }
            break;
        case kBonusLives:  // ... and the Bonus Chance screen's digits, blank
            if (code_is(n, pc, {0x8C, 0x99, 0x05, 0x8D, 0x9A, 0x05})) {
                cpu.y = 0xFB;
                cpu.a = 0xFB;
            }
            break;
        case kLivesText:  // no lives counter: blank the whole "EXTRA LIFE... N" line ($7183-$7192)
            if (code_is(n, pc, {0xA0, 0x06, 0xA9, 0xFB}) && code_is(n, uint16_t(pc - 3), {0x8D, 0x92, 0x71}))
                for (uint16_t a = 0x7183; a <= 0x7192; ++a) n.mapper()->cpu_write(a, 0xFB);
            break;
        default: break;
    }
}

const std::vector<uint16_t> kPcs{kMushroomLife, kMushroomSound, kLoseLife, kSlotWin, kLivesText, kBonusLives};
}  // namespace smb2

}  // namespace

std::vector<LivesDataPatch> nes_lives_data_patches(GameId game) {
    switch (game) {
        case GameId::SMB3:
            return {
                // The status bar's "x" after the M/L badge ($FB, a blank is $FE): the bar for every
                // kind of level (PRG030's StatusBar macro, three copies) and the inventory flip's
                // rows (PRG026): "| <M> x [lives]".
                {"fc a6 ?? ?? fb fe f3", 4, {0xFE}},
                // The map's "WORLD n / MARIO x" box (PRG010): the "x" for Mario's and Luigi's.
                {"29 b3 01 fb", 3, {0xFE}},
                {"29 a3 01 fb", 3, {0xFE}},
            };
        case GameId::SMB2USA:
            // The Bonus Chance screen's "EXTRA LIFE... 1" (BonusChanceText_EXTRA_LIFE_1), blank ($FB).
            return {{"22 c9 0f de f1 ed eb da fb e5 e2 df de f9 f9 f9 fb d1", 3, std::vector<uint8_t>(15, 0xFB)}};
        default: return {};
    }
}

bool nes_lives_hooks(GameId game, std::vector<uint16_t>& pcs, nes::Nes::PcHook& fn) {
    switch (game) {
        case GameId::SMB1: pcs = smb_pcs(kSmb1); fn = &counted<&smb_hook<kSmb1>>; return true;
        case GameId::LostLevels: pcs = smb_pcs(kSmb2j); fn = &counted<&smb_hook<kSmb2j>>; return true;
        case GameId::SMB3: pcs = smb3::kPcs; fn = &counted<&smb3::hook>; return true;
        case GameId::SMB2USA: pcs = smb2::kPcs; fn = &counted<&smb2::hook>; return true;
        default: return false;
    }
}

}  // namespace smbg

namespace smbg {
const std::map<uint16_t, uint64_t>& lives_hook_changes() { return g_changes; }
void clear_lives_hook_changes() { g_changes.clear(); }
}  // namespace smbg

// ---- Super Mario World (SMWDisX names) ------------------------------------------------
// Work RAM: PlayerLives $0DBE, GivePlayerLives $18E4 (lives still to hand out, with the 1-up
// sound), CoinAdder $13CC (coins still to add, one a frame), ScoreSpriteNumber $16E1,Y (popup
// numbers: $0C 8000, $0D-$10 1UP/2UP/3UP/5UP); sound port SPCIO3 $1DFC (coin: 1).
// Every 1-Up shows as a score popup. The ones that come from items (GiveMario1Up: the 1-up
// mushroom, the flying 1-up, the 3-up moon; the 5th Yoshi coin; the bonus game's 1-ups; the
// goal tape's bonus) pay 10 coins per life instead, with the coin sound and no popup; a chain
// that would reach "1UP" stops at 8000.

namespace smbg {
namespace {
namespace smw {
constexpr uint32_t kBlock1Up = 0x00F1D0;    // a block's contents (CODE_00F1D0: STA _5; A: 5 = 1-up, 7 = multiple coins)
constexpr uint32_t kItem1Up = 0x01C604;     // GiveMario1Up: JSL GivePoints (A: 8 + 0/1/2/3 for 1/2/3/5 lives)
constexpr uint32_t kScoreSprite = 0x02ACF6; // CODE_02ACEF (GivePoints): STA ScoreSpriteNumber,Y
constexpr uint32_t kScoreDirect = 0x00F390; // CODE_00F38A (Yoshi coins, ...): STA ScoreSpriteNumber,Y
constexpr uint32_t kBonus1Up = 0x02FF72;    // CODE_02FF6C (the bonus game's 1-ups): STA ScoreSpriteNumber,Y
constexpr uint32_t kCoinLife = 0x008F2F;    // HandleCoins: INC GivePlayerLives (100 coins)
constexpr uint32_t kGoalLife = 0x05CC81;    // goal tape (bonus stars match the timer): INC GivePlayerLives
constexpr uint32_t kLoseLife = 0x00D0D8;    // death: DEC PlayerLives
constexpr uint32_t kLivesHud = 0x008F58;    // HandleLives: STA StatusBar+30 (the lives' ones digit)
constexpr uint32_t kLivesMap = 0x05DC36;    // CODE_05DBF2 (the overworld border's "xN"): SEP #$20 after the stripe is built
constexpr uint32_t kBlockEgg = 0x0289FE;    // a Yoshi block's egg: STA $151C,X, its contents (A: $35 Yoshi, or $78 1-up if there's one already)
constexpr uint32_t kEgg1Up = 0x01F78A;      // another egg: STA $151C,X (A: $2D baby Yoshi, or $78 1-up if Mario has a Yoshi)
constexpr uint32_t kSpawn1Up = 0x02EF82;    // CODE_02EF67 (a 1-up that jumps out): STA $009E,Y (A: $78)
constexpr uint32_t kPuzzle1Up = 0x00F21E;   // bonus rooms' ? blocks hit in the right order: STA _5 (A: 5, a 1-up; skips CODE_00F1D0)
constexpr uint32_t kGoalItem = 0x00FB55;    // an item carried through the goal tape: STA $009E,Y (A: $78 if it matches the reserve)
constexpr uint32_t kMario1Up = 0x03C2ED;    // CODE_03C2xx (a 1-up at Mario's position): STA $9E,X (A: $78)

bool g_item_pending = false;  // GiveMario1Up paid in coins: drop the popup it's about to make

bool code_is(uint32_t pc, std::initializer_list<uint8_t> bytes) {
    uint32_t a = pc;
    for (uint8_t b : bytes)
        if (rt816::peek(a++) != b) return false;
    return true;
}
void coins(int n) {
    uint8_t* w = rt816::wram();
    w[0x13CC] = uint8_t(std::min(255, w[0x13CC] + n));
    w[0x1DFC] = 0x01;  // the coin sound
}
uint8_t& a8() { return reinterpret_cast<uint8_t&>(rt816::cpu_a()); }  // (little-endian: the low byte)

void hook_impl(void*, uint32_t pc) {
    uint8_t* w = rt816::wram();
    switch (pc) {
        case kBlock1Up:
            // A 1-up block (hit by Mario or a shell) is a multiple-coin block instead, the game's
            // own: "multiple coins" starts its multi-coin timer, and the block stays a multiple-coin
            // ? block (or turn block, by its bounce sprite _4) until the timer runs out.
            if (code_is(pc, {0x85, 0x05, 0xC9, 0x05}) && a8() == 5) {
                a8() = 7;
                w[0x07] = w[0x04] == 0 ? 0x0A : 0x0B;  // _7: the block it turns into
            }
            break;
        case kBlockEgg:  // the egg hatches a Super Mushroom instead (so does the jumping 1-up): no 1-up shows
        case kEgg1Up:
            if (code_is(pc, {0x9D, 0x1C, 0x15}) && a8() == 0x78) a8() = 0x74;
            break;
        case kSpawn1Up:
        case kGoalItem:
            if (code_is(pc, {0x99, 0x9E, 0x00}) && a8() == 0x78) a8() = 0x74;
            break;
        case kMario1Up:
            if (code_is(pc, {0x95, 0x9E}) && a8() == 0x78) a8() = 0x74;
            break;
        case kPuzzle1Up:  // block contents 1: a Super Mushroom (5 would be the 1-up)
            if (code_is(pc, {0x85, 0x05, 0xA9, 0x17}) && a8() == 5) a8() = 1;
            break;
        case kItem1Up:
            if (code_is(pc, {0x22, 0xE5, 0xAC, 0x02})) {
                static constexpr int kLives[4] = {1, 2, 3, 5};
                coins(10 * kLives[std::clamp(int(a8()) - 8, 0, 3)]);
                g_item_pending = true;
            }
            break;
        case kScoreSprite:
            if (code_is(pc, {0x99, 0xE1, 0x16})) {
                if (g_item_pending) {
                    a8() = 0;  // no popup: the coins are the reward
                    g_item_pending = false;
                } else if (a8() >= 0x0D) {
                    a8() = 0x0C;  // a chain: 8000, not 1UP
                }
            }
            break;
        case kScoreDirect:
        case kBonus1Up:
            if (code_is(pc, {0x99, 0xE1, 0x16}) && a8() >= 0x0D) {
                coins(10);
                a8() = 0;
            }
            break;
        case kCoinLife:  // 100 coins: no life (the INC that follows undoes this)
            if (code_is(pc, {0xEE, 0xE4, 0x18})) --w[0x18E4];
            break;
        case kGoalLife:
            if (code_is(pc, {0xEE, 0xE4, 0x18})) {
                --w[0x18E4];
                coins(10);
            }
            break;
        case kLoseLife:  // the DEC that follows leaves the lives as they were: no game over
            if (code_is(pc, {0xCE, 0xBE, 0x0D})) ++w[0x0DBE];
            break;
        case kLivesMap:
            // No lives counter on the overworld either: the stripe (DynamicStripeImage, $7F837D)
            // starts one tile earlier, at the "x", and writes three blank tiles.
            if (code_is(pc, {0xE2, 0x20, 0xAB, 0x6B})) {
                static constexpr uint8_t kStripe[] = {0x50, 0x87, 0x00, 0x05, 0xFE, 0x38, 0xFE, 0x38, 0xFE, 0x38, 0xFF};
                std::copy(std::begin(kStripe), std::end(kStripe), w + 0x1837D);
                w[0x1837B] = 10;  // DynStripeImgSize
                w[0x1837C] = 0;
            }
            break;
        case kLivesHud:  // no lives counter: blank the "x" and both digits (StatusBar is $0EF9)
            if (code_is(pc, {0x8D, 0x17, 0x0F})) {
                a8() = 0xFC;
                w[0x0F15] = 0xFC;
                w[0x0F16] = 0xFC;
            }
            break;
        default: break;
    }
}

void hook(void* ctx, uint32_t pc) {
    static const bool trace = std::getenv("SMBG_LIVES_TRACE") != nullptr;  // (debugging) every call
    if (trace) std::fprintf(stderr, "lives hook $%06X A=%04X\n", pc, rt816::cpu_a());
    std::array<uint8_t, 0x2000> before;
    std::copy(rt816::wram(), rt816::wram() + 0x2000, before.begin());
    const uint16_t a = rt816::cpu_a();
    hook_impl(ctx, pc);
    if (rt816::cpu_a() != a || !std::equal(before.begin(), before.end(), rt816::wram())) ++g_changes[uint16_t(pc)];
}
}  // namespace smw
}  // namespace

void smw_lives_hooks(std::vector<uint32_t>& pcs, void (*&fn)(void* ctx, uint32_t pc)) {
    pcs = {smw::kBlock1Up, smw::kItem1Up, smw::kScoreSprite, smw::kScoreDirect, smw::kBonus1Up, smw::kCoinLife, smw::kGoalLife, smw::kLoseLife, smw::kLivesHud, smw::kLivesMap, smw::kBlockEgg, smw::kEgg1Up, smw::kSpawn1Up,
           smw::kPuzzle1Up, smw::kGoalItem, smw::kMario1Up};
    fn = &smw::hook;
}
}  // namespace smbg
