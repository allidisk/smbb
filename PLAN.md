# Super Mario Beginnings — Project Plan

> A "Sonic Origins"-style collection of the five classic 2D Mario games, built as **static recompilations** of the original ROMs and packaged into one Windows executable with Story, Classic, Remix and Freeplay modes.
>
> Name: **Super Mario Beginnings** (decided).

---

## 0. TL;DR

- **One host app** (C++20, SDL3) holds the menus, save data, settings, cutscenes and mode logic.
- **Five game modules**, each a static recompilation of the 6502 (NES) or 65816 (SNES) machine code into C, linked against a small hardware runtime (PPU/APU/mapper for NES; PPU/DMA/SPC700 for SNES).
- **Classic Mode** runs a real cycle-accurate emulator core, not the recomp. This is the only way to keep *every* glitch: arbitrary code execution, wrong warps, credits warps, and so on (reasons in §4.3).
- **Story Mode** runs the recomps with enhancements layered on top: widescreen, high refresh rate, QoL. The four main games (SMB1 → SMB2 → SMB3 → SMW) are joined by sprite-based, dialogue-free cutscenes. **The Lost Levels** is a bonus adventure, unlocked by finishing SMB1 in Story Mode.
- **No ROM data ships in the executable.** The installer asks for the user's ROMs one at a time and checks their hashes; the app pulls all code and graphics from them at runtime. ROMs can still be added or replaced after installing (M11).
- **11 milestones**, each ending at a **🛑 STOP** for you to test.

---

## 1. What's in `ROMs/`

| # | Game | File (inside zip) | Platform / Mapper | Size | SHA-1 (headerless file as extracted) |
|---|------|------|------|------|------|
| 1 | Super Mario Bros. | `Super Mario Bros. (World).nes` | NES / NROM (0) | 40,976 | `33d23c2f2cfa4c9efec87f7bc1321ce3ce6c89bd` |
| 2 | The Lost Levels **(target)** | `Super Mario Bros. 2 (Japan) (En).fds` | Famicom Disk System, 1 side, no fwNES header | 65,500 | `20e50128742162ee47561db9e82b2836399c880c` |
| — | The Lost Levels (bootleg, not used) | `(1986) Super Mario Bros. 2; The Lost Levels (Japan).nes` | NES / Mapper 40 | 73,744 | `06322468e0986eb3e1a44fb0a6f23f6838a7ab2c` |
| 3 | Super Mario Bros. 2 (USA) Rev 1 | `Super Mario Bros. 2 (USA) (Rev 1).nes` | NES / MMC3 (4) | 262,160 | `0dde824764daba70217e6167d01f202fb1666cb0` |
| 4 | Super Mario Bros. 3 (USA) Rev 1 | `Super Mario Bros. 3 (USA) (Rev 1).nes` | NES / MMC3 (4) | 393,232 | `a25d2dcbf6ec3634a84318bfe2cfe28d5331d815` |
| 5 | Super Mario World (USA) | `Super Mario World (USA).sfc` | SNES / LoROM, no copier header | 524,288 | `6b47bb75d16514b6a476aa0c73a683a2a4c18765` |

(The hashes cover the whole file, iNES header included. The real verifier will hash PRG/CHR without the header so that re-headered dumps also pass.)

### ✅ The Lost Levels: decided, FDS original

The FDS disk is the target for both Classic and the recomp. The Mapper 40 bootleg stays in `ROMs/` but the importer ignores it. If the FDS dump is missing, the importer says so; it does not fall back to the bootleg.

Contents of the disk (read from the file):

| # | File | Load address | Size | What it is |
|---|------|------|------|------|
| 0 | `KYODAKU-` | $2800 (nametable) | 224 | Nintendo license screen |
| 1 | `SM2CHAR1` | CHR $0000 | 8,192 | Graphics |
| 2 | `SM2CHAR2` | CHR $0760 | 64 | Graphics patch |
| 3 | `SM2MAIN` | $6000 | 32,768 | Main program (Worlds 1–4) |
| 4 | `SM2DATA2` | $C470 | 3,631 | Worlds 5–8 data and code overlay |
| 5 | `SM2DATA3` | $C5D0 | 3,279 | Ending / World 9 overlay |
| 6 | `SM2DATA4` | $C2B4 | 3,916 | Worlds A–D overlay |
| 7 | `SM2SAVE` | $D29F | 1 | Save byte (the "games beaten" star counter) |

What this means:
- **The recomp compiles each overlay separately at its load address.** Files 4–6 all load into the same $C2B4–$D1FF window, so the runtime tracks which overlay is loaded and calls the matching compiled code.
- **The FDS BIOS has to exist in some form.** Disk games call routines in the Famicom's BIOS (`disksys.rom`) to load files and handle the disk side.
  - **Recomp: high-level emulation (HLE).** The runtime implements those BIOS calls itself ("load SM2DATA2" copies those bytes into RAM). No disk delays and no BIOS file needed.
  - **Classic Mode: the real BIOS.** Your `disksys.rom` is provided: 8,192 bytes, SHA-1 `57fe1bdee955bb48d357e463ccbf129496930b62`, which matches the known-good dump, with reset vector $EE24 / NMI $E18B / IRQ $E1C7. Classic gets the real boot screen, license screen and disk-load pauses. The HLE BIOS stays as a fallback in case the file goes missing.
  - The importer looks for `disksys.rom` in `ROMs/` and in the project root, where it is now.
- **Saving:** writes to `SM2SAVE` go to a save file next to the app's other saves. The ROM is never written to.

### Title screen: "SUPER MARIO BROS. 2", twice

You raised this. Both the FDS disk and SMB2 USA display "SUPER MARIO BROS. 2" on their title screens. The plan:

- **Menus and Freeplay label it "The Lost Levels" everywhere.**
- **The bonus adventure, Remix and Freeplay patch the title screen.** In SMB1 and the Lost Levels, the title logo is a block of background tiles that the game writes to the nametable from a data table in the program. The patch layer replaces that table with tiles that read **"THE LOST LEVELS"**, built from the game's own font and logo tiles, so it looks native. The logo also appears in the bonus adventure's prologue cutscene (L0).
- **Classic Mode always shows the original "SUPER MARIO BROS. 2" logo.** No option (decided).

---

## 2. Prior art (we stand on a lot of shoulders)

| Game | Disassembly / RE work | Existing C port / recomp |
|---|---|---|
| SMB1 | doppelganger's fully commented disassembly (`smbdis.asm`), 6502disassembly.com | MitchellSternke/SuperMarioBros-C (6502 → C++ translation), nathsou/smb (static recomp to C), nukep/smb-vanilla-port (SMB1 + Lost Levels decompilation), andrewrk/jamulator (LLVM recomp) |
| Lost Levels | doppelganger's SMB2J disassembly (FDS) | nukep/smb-vanilla-port |
| SMB2 USA | Xkeeper0/smb2 "Discombobulated" (byte-perfect rebuild), pepperpow/smb2 | — |
| SMB3 | captainsouthbird/smb3 (byte-perfect, US PRG1 target) | — |
| SMW | SMWCentral's full RAM/ROM maps and disassemblies | **snesrev/smw**: full C reimplementation, checked against an emulator every frame |
| Generic | — | mstan's **nesrecomp** framework (6502 → C at build time plus a PPU/APU/mapper runner) and **snesrecomp** (65816 → C) |

**Important ROM revision mismatches:**
- Southbird's SMB3 disassembly targets **PRG1**, and we have **Rev 1 = PRG1**. ✅
- Xkeeper's SMB2 builds the US release. We need to confirm it's **Rev 1 (PRG1)**, or diff it against our ROM.
- snesrev/smw targets the USA SMW ROM. ✅

**How we use prior art:** the disassemblies are *annotation sources* for our own recompiler. They tell us where the code is, where the data is, where the jump tables are, and what the RAM addresses mean. We do **not** copy the projects. We'll check every license before borrowing code (snesrev and some others are MIT; some disassemblies have no license). Our recompiler produces the C code, so each module comes out of one consistent pipeline.

---

## 3. Architecture

```
SuperMarioBeginnings.exe
├── Host (C++20, SDL3)
│   ├── Boot / ROM import & SHA verification
│   ├── Menus, settings, saves, achievements/medals
│   ├── Renderer: native-res framebuffer → scaler/shaders → window (Vulkan/D3D11/GL via SDL_GPU)
│   ├── Audio mixer (game audio + menu/cutscene audio)
│   ├── Input (keyboard, XInput/SDL gamepads, rebinding)
│   ├── Mode controllers: Story / Classic / Remix / Freeplay
│   └── Cutscene engine (timeline scripts + sprite rips from ROM)
│
├── Game modules (one per game, same interface)
│   ├── smb1_recomp   ─┐
│   ├── smb2j_recomp   │  Generated C from our recompiler
│   ├── smb2u_recomp   │  + hand-written "patch layer" (enhancements, remix hooks)
│   ├── smb3_recomp    │
│   └── smw_recomp    ─┘
│
├── Runtimes
│   ├── nes_rt: 2A03 CPU state, PPU (scanline renderer + widescreen extension),
│   │           APU, mappers 0/4, FDS (RAM adapter + HLE BIOS + FDS audio channel)
│   └── snes_rt: bsnes itself (PPU incl. Mode 7, DMA/HDMA, SPC700 + DSP); the recompiled CPU runs on it (M5)
│
└── Classic cores (true emulation)
    ├── NES core (cycle-accurate)
    └── SNES core (cycle-accurate enough for SMW glitches)
```

### 3.1 Common game-module interface

```c
struct GameModule {
  const char* id;                    // "smb1", "smb3", ...
  bool  (*load)(const RomImage*);    // verify + map ROM
  void  (*reset)(GameState*);
  void  (*run_frame)(GameState*, const InputFrame*);   // one 60 Hz logic tick
  void  (*render)(GameState*, RenderTarget*, RenderOpts*); // native or widescreen
  void  (*audio)(GameState*, int16_t* out, int frames);
  // Hooks used by Story/Remix/Freeplay:
  void  (*enter_level)(GameState*, LevelId, const PlayerLoadout*);
  EventMask (*poll_events)(GameState*);  // level clear, death, game beaten, boss defeated…
  size_t (*save_state)(GameState*, void*); bool (*load_state)(GameState*, const void*, size_t);
};
```

Story, Remix and Freeplay only talk to games through this interface plus a small per-game "RAM schema" (named addresses such as `player_x` and `powerup_state`).

---

## 4. The recompilers

### 4.1 Why static recompilation is hard (and how we handle it)

| Problem | Solution |
|---|---|
| **Code vs. data**: ROMs mix the two freely | Seed from the disassemblies' labels, plus recursive-descent tracing from the reset/NMI/IRQ vectors, plus a **runtime coverage pass**: run the game in our own emulator, log every PC that executes, and feed it back to the tracer. |
| **Indirect jumps**: `JMP (addr)`, RTS-tricks (push address, then `RTS`), SMB1's `JumpEngine` table dispatch | Recognize known patterns (JumpEngine, RTS-dispatch) and pull targets from the tables. Unknown targets drop to a **fallback interpreter** that logs the address so we can add it. Each game ships with **zero fallbacks hit** during the full test suite. |
| **Bank switching** (MMC3) | Recompile per (bank, address) pair. Calls into switchable windows dispatch on the current bank register. Generated function names: `f_b0C_A123`. |
| **Code in RAM** (FDS overlays, rare self-modifying code) | FDS: recompile each disk file at its load address, and dispatch on which overlay is loaded (`f_SM2DATA2_C470`). BIOS calls go to HLE. Any other RAM execution goes to the interpreter and gets flagged. |
| **Timing-dependent tricks**: sprite-0 hit, mid-frame scroll splits, MMC3 IRQ status bars | The runtime PPU tracks a CPU cycle count. The generated code adds instruction cycle costs per basic block, so PPU events (sprite 0, IRQ) fire at the right scanline. |
| **SNES 65816 M/X flags** (8/16-bit registers) | Track flag state per basic block during tracing. Emit specialized code per flag combination, and split blocks wherever the state is ambiguous. |
| **SPC700 audio** (SMW) | Not recompiled. The sound CPU runs as an **emulated SPC700 + DSP** inside `snes_rt` (bsnes's SMP/DSP). It's isolated, cheap, and has to be bit-exact for the music to sound right. |

### 4.2 Recompiler tool

- Written in **C++20**, in this repo (`tools/recomp6502`, `tools/recomp65816`). It shares the CPU decode tables with the runtime.
- Input: ROM, a per-game **TOML config** (entry points, jump tables, data ranges, bank layout, function names imported from the disassemblies), and coverage logs.
- Output: `generated/<game>/*.c`, one file per bank. It builds as part of CMake **on your machine, from your ROM**, so no generated code containing Nintendo code is ever committed or shipped.
- **Verification harness (the snesrev approach):** a `--verify` build runs the recomp and a reference emulator side by side, feeds both the same input each frame, and compares all of RAM, PPU state and VRAM. The first mismatch prints the frame, address and recent call trace. This is how we know each recomp is exact.
- **Input-movie tests:** we replay TAS-style input files (user-recorded or written by us) through the verifier as CI-style regression tests. Each game gets a full-completion movie.

### 4.3 Why Classic Mode uses real emulation

A recomp that passes lockstep verification on normal play is exact *for code we traced*. But some famous glitches execute data as code or jump into the middle of instructions:
- SMB1: Minus World is fine (pure logic). The "glitch worlds" and arbitrary code execution are not.
- SMB3: wrong warp and the Lost Levels-style credits warp through ACE.
- SMW: credits warp, arbitrary code execution through Yoshi / item swap, the "Null Sprite" glitches.

Those can't exist in a recompiled binary. **Classic Mode therefore uses true emulator cores** (NES + SNES), which are guaranteed faithful. Classic Mode also gets the real hardware's sprite flicker, slowdown and lag frames.

Options for the cores:
1. **Write our own** (NES: a few weeks; SNES: much more, though SMW only needs a subset of the hardware).
2. **Embed an existing accurate core.** Mesen2 (GPL-3) and bsnes (GPL-3) are the gold standards. This makes the whole executable GPL, which is fine for a personal or open-source project.
3. Hybrid: our own NES core (which we need anyway for coverage and verification) plus an embedded SNES core.

**✅ Decided: option 3.** Our own NES core, plus an embedded GPL SNES core for SMW. The project is GPL-3 as a result. The SNES core is **bsnes** (accuracy settings), built into the exe through its libretro interface (done in M2).

---

## 5. Modes

### 5.1 Story Mode

**Flow (decided):** Opening cutscene (C0) → SMB1 → C1 → SMB2 → C2 → SMB3 → C3 → SMW (beat Bowser) → finale (C4) → collection credits.

Optional bonus content:
- **The Lost Levels bonus adventure** (§5.1a), unlocked by finishing SMB1.
- **The SMW 96-exit epilogue** (C5).

*Why The Lost Levels isn't in the main story:* it's an expert-level remix of SMB1 with the same premise, so it adds difficulty but little to the story or the series' evolution. It stays fully playable as a bonus.

- Each game starts at its real start. It ends when we detect that game's final event (e.g. SMB1's Peach rescue at 8-4). The game's own ending plays, then our cutscene.
- Autosave at every level or map node. Story progress is saved separately from Classic.

**Lives (decided): toggle, infinite by default.**
- **Infinite (default):** no lives counter and no game overs. A death restarts you the way that game normally does after losing a life.
- **Every 1-Up item becomes coins while infinite lives are on**, since a 1-Up would be useless:
  - A 1-Up Mushroom coming out of a block becomes a **multi-coin block** (in SMB1, SMB3 and the Lost Levels bonus, which already have multi-coin blocks).
  - Other 1-Up sources become coins where there's no block to swap: SMB3's end-of-level cards, SMW's 1-Up mushrooms, 3-Up moons, Yoshi-coin bonus and bonus game (10 coins per life in both). Each is mapped to a payout in that game's own style (decided: game style, not a flat amount; bigger rewards pay more, e.g. a 3-Up moon more than a mushroom).
  - **The table is approved** (`docs/milestones/M6-lives.md`). Also decided:
    - Chains that would give "1UP" (stomps, shells, stars) give the chain's top score (8000) instead; the Lost Levels flagpole 1-Up gives 5000.
    - SMB3's Spade panel roulette gives the power-up you match into your inventory (mushroom, flower, star).
    - **SMB2:** a 1-Up mushroom refills your health and adds one extra heart for the rest of the area; each life a Bonus Chance win would pay becomes an extra slot spin.
  - The 100-coin 1-Up is skipped while infinite lives are on.
- **Original:** each game's own lives and game-over rules, with its normal 1-Ups.

**Power-up carry-over (decided): optional toggle, off by default.** When on, the power-up you finish a game with maps into the next game's closest equivalent (Fire → Fire, Raccoon → Cape, ...). The mapping table is written at M8.

**Story Mode level select (new).** Once you've reached a level in Story, you can revisit it from a level select.
- **SMW:** Story's finale plays after Bowser. Clearing all 96 exits unlocks the **bonus epilogue cutscene (C5)**.

### 5.1a Bonus adventure: The Lost Levels (decided)

**Unlocking**
- Unlocked by **finishing SMB1 in Story Mode**.
- Right after C1, before SMB2 starts, a short "Bonus unlocked" card appears. It's menu UI, not a cutscene, so the no-dialogue rule still holds.
- From then on, the Story Mode menu has a **Bonus: The Lost Levels** entry next to "Continue".

**What it is**
- **Self-contained:** it doesn't continue into or affect the main story. It has its own save file and its own level select.
- **Same treatment as Story Mode:** widescreen, high frame rate, infinite-lives toggle (1-Ups become coins), Story-style SMB1 world themes (§5.5) and the "THE LOST LEVELS" title logo.

**Progression**
- Worlds 1–8 play in order, with Mario or Luigi chosen at the start.
- Beating 8-4 plays ending cutscene L1 and adds **World 9** to the bonus level select.
- Beating World 9 unlocks World A, then A unlocks B, and so on through D. This replaces the original rule of beating the game 8 times without warping.
- Beating D-4 plays the finale, L2.

**Cutscenes:** its own self-contained set, L0–L2 (§6.2).

**Completing it** counts toward the 100% badge and the Museum, and adds the Lost Levels art style to the C5 "look back" sequence.

**Enhancements (Story Mode only):**

| Feature | How |
|---|---|
| **Widescreen: 16:9 and 16:10, ultrawide locked to 16:10** | **Decided:** 16:9 screens get 16:9 and 16:10 screens get 16:10. **Anything wider (21:9, 32:9 ultrawide) is locked to 16:10 with black bars on the sides. Never stretched, never wider.** The same rule covers windowed mode at odd window shapes. Screens narrower than 16:10 (4:3) letterbox. Native height stays: the 224 lines a TV shows, for NES and SNES alike. **Square pixels** (decided in M7: the widened picture drops the TV's 8:7 pixel shape): 16:10 = **358 px** and 16:9 = **398 px** wide. Patches are written and tested against the widest case (16:9). The runtime PPU renders extra columns from the nametable/tilemap data. That alone isn't enough, because each game only decodes level data and spawns enemies just past the 256-px edge. Per-game **patch layer** fixes: (1) decode level columns further ahead and behind, (2) shift the spawn/despawn boundaries outward so enemies don't pop in on screen, (3) lock camera behavior where the level ends (SMB1 flagpole, castle walls, SMB3 auto-scrollers), (4) the HUD stays centered or pinned to the edges. SNES SMW has the most community groundwork (Vitor Vilela's wide-snes found most of the issues). |
| **120 / 144 / 240 Hz+** | Game logic stays at a **fixed 60.0988 Hz (NES) / 60.0988 Hz (SNES)** tick, so physics and timing stay identical. Rendering is **interpolated**: each tick we record every sprite's and scroll layer's position, and at render time we draw the in-between state. The hard part is telling "moved" from "teleported/respawned/changed animation". We pair OAM entries frame to frame by object slot (from each game's object tables, not raw OAM), and snap when the delta exceeds a threshold. Sub-pixel positions come from the games' own sub-pixel RAM where they exist. Unlimited FPS with VRR support. |
| **No sprite flicker / no 8-sprites-per-line limit** | Runtime PPU option. |
| **No slowdown (on by default in Story, Freeplay and Remix)** | **Decided (decision row 26).** The original games slow down when the screen is crowded: the CPU can't finish a frame of game logic in time, so the game skips every other frame (measured in SMB2 with `smbg-tool frame-times`, from a recording with a crowd of Shyguys, a Tweeter and cherries). In the recompiled games the CPU gets extra time each frame wherever a frame would lag, while the picture and the sound keep their normal speed. Same for SMW. It can be turned off in settings to get the original slowdown back. Classic stays original. |
| **No rewind or quick save/load** | **Decided (decision row 27):** Story Mode has neither; progress is kept by Story's own saves. Rewind and save states stay in Classic and Freeplay. (Run-ahead still uses save states internally; the player never sees them.) |
| **Rebinding + modern controller layout** | Run button, plus "hold to run" toggle. |
| **Audio** | Original sound through the emulated APU/SPC, with optional stereo panning for NES (Origins-style) and an optional higher-quality resampler. Separate music and sound-effect volume sliders. |
| **Music and sound effects play independently (on by default)** | On the real hardware, a sound effect *takes over* one of the music's channels: Mario's jump in SMB1 cuts out a music voice, and SMW's sound effects steal music voices. The fix runs music and effects on **separate virtual sound chips** and mixes them, so neither can interrupt the other. **NES (all four):** each game's sound engine runs **twice per frame** with two separate copies of its sound RAM, one fed only music requests and one fed only sound-effect requests. Each copy writes to its own emulated APU (plus the FDS sound channel for the Lost Levels). The music copy gets a small patch so it never sees an "effect is using this channel" flag, which is what normally makes it go silent. Sound RAM ranges, request queues and those flags come from the disassemblies. **SNES (SMW):** two SPC700 + DSP instances. The game talks to the sound chip through four ports, and SMW uses one port for music and the others for effects, so the music instance only gets music-port writes and the effects instance only gets effect-port writes. Where a game uses silence on purpose (SMB1's pause, SMB3's P-switch and star themes taking over the music), the music copy still follows those commands, so only *accidental* channel stealing goes away. Applies in Story, Remix and Freeplay. Classic stays original. |
| **Original vs. "All-Stars-style" display options** | CRT/sharp-pixel shaders, integer scaling, borders for 4:3 mode. |
| **Per-game fixes (optional toggles)** | E.g. SMB2's "hold B to pluck faster". |
| **Ability backports** | Later series-staple moves and rules in the older games (§5.1b). Story and Freeplay. |

### 5.1b Ability backports (Story and Freeplay)

Moves and rules that came later and became **staples across several 2D Mario games** are added to the games that came before them. They're on in Story Mode and Freeplay (each one can be turned off in settings). Classic stays original. Remix's crossover power-ups are a separate thing (§5.3): **no power-ups are backported here**, only Mario's own abilities and general rules.

**Rule for what qualifies:** it's in several 2D Mario games (NSMB DS/Wii/2/U, Super Mario Maker 1/2, Wonder count), it's Mario's own ability or a general rule rather than a power-up, and it fits the older game's controls.

**The list (decided):**

| Backport | Staple since | Added to | Notes |
|---|---|---|---|
| **Spin jump** | SMW (also NSMB Wii/U, Maker) | SMB1, Lost Levels, SMB2, SMB3 | A separate button. It bounces off spiky enemies and breaks blocks from above when big, as in SMW. |
| **Wall jump** | NSMB DS (all NSMB, Maker 2, Wonder) | All five | A wall slide plus a jump off the wall. Each game's level edges and invisible walls need checking so it can't skip intended paths. SMB2: not off the side walls of vertical areas (they run the full height of most climbs). |
| **Ground pound** | NSMB DS (all NSMB, Maker 2, Wonder) | All five | Down in the air. It breaks blocks and hits enemies below. |
| **Step down one power-up when hit** | SMB3 (NSMB, Wonder) | SMB1, Lost Levels, SMW | Fire → Big → Small, instead of Fire → Small. SMB3 already does this; SMB2 uses a health meter, so it's left alone. |
| **Visible checkpoints** | SMW midway gate (NSMB flags, Maker, Wonder) | SMB1, Lost Levels, SMB2, SMB3 | SMB1 and the Lost Levels already have invisible checkpoints: a flag is shown where they are and lights up when you pass. **SMB2 and SMB3 get new midway flags** in their longer levels: that is new level design, so the positions are proposed per level (with screenshots) for your approval before they go in. |
| **Carrying shells** | SMB3 (SMW, NSMB, Maker, Wonder) | SMB1, Lost Levels | Hold B (run) when touching a still shell to pick it up, release to kick, as in SMB3. |
| **Yoshi's flutter jump** | Yoshi's Island (NSMBU, Maker 2) | SMW | Hold jump as Yoshi starts to fall: a slow sink, then a lift a little above where it started, then normal gravity. Legs kicking, a soft flap sound. Once a jump. Added on request. |

Considered and left out: double/triple jumps (NSMB).

**Implementation:** each backport is patch-layer code per game (§3, `games/<id>/patches/`), using the game's own physics variables from the disassemblies.
- New poses (wall slide, ground pound, spin) need sprites in each game's own style. These are placeholders until your art, in `assets/backports/<game>/`, like the Remix sprites.
- Level checks: a wall jump or ground pound must not break a level's intended route or softlock it. Each level gets a bot pass in Freeplay.

### 5.2 Classic Mode

- Choose a game and play it in the emulator core, exactly as the cartridge plays. 4:3, original timing (60.0988 Hz with proper frame pacing), flicker, lag, glitches.
- Allowed extras (all off by default): save states, rewind, shaders, rebinding.
- Lost Levels runs from the FDS disk with the real BIOS and its original title logo. Disk-load pauses are kept by default and can be skipped.
- **The RC entries are temporary.** "RECOMPILED" (RC) entries were added at M3–M5 so the recompiled games could be played before Story Mode and Freeplay exist. They leave Classic Mode once Story (M8) and Freeplay (M9) run the recompiled games. The F9/F10 test keys go too; the settings menu replaces them. Classic then lists only the emulated games. A developer switch keeps the RC entries reachable for testing (decision row 25).

### 5.3 Remix Mode

**✅ All four pillars are in:** crossover power-ups, missions and challenges, remixed levels, and character select (character select is part of Pillar A below).

**No rewind or save states in Remix** (decision row 27): missions, ranks, Boss Rush and Randomizer runs have to be played straight.

**Pillar A — Crossover power-ups.** Give a player in any game any power-up from any game, implemented in the patch layer:

| Power-up | Source | Behaviour to port |
|---|---|---|
| Fire Flower | SMB1/3/SMW | Already in 4 of 5 (SMB2 needs it) |
| Super Leaf / Raccoon | SMB3 | Tail swipe, flight meter, slow fall |
| Tanooki Suit | SMB3 | Raccoon + statue |
| Frog / Hammer Suit | SMB3 | Swim physics / hammer throw |
| Cape | SMW | Spin attack, flight, glide |
| Yoshi | SMW | Mount, tongue, flutter |
| Pluck & throw | SMB2 | Pick up vegetables, enemies and blocks |
| Character select | SMB2 | Play any game as Mario / Luigi / Toad / Peach with their SMB2 physics (Peach float, Toad speed, Luigi jump) |
| Poison Mushroom | Lost Levels | Remix hazard |
| Super Star | all | — |

Each one needs a sprite set in each target game's art style. Some combinations, like Cape physics in SMB1, are real per-game engineering, so we start with the 3–4 most fun ones and grow the list.

**Remix sprites: placeholders now, your art later.**
- While a power-up is being built it uses **placeholder sprites**: plain colored boxes with a 2-letter code ("CP" = cape, "LF" = leaf, ...) and the right frame size and animation count, so the gameplay can be tested before any art exists.
- All Remix art lives in **`assets/remix/<target-game>/<powerup>/`**, e.g. `assets/remix/smb1/cape/`. Each folder holds:
  - `sheet.png`: the sprite sheet (frames in a grid, index or RGBA PNG).
  - `sheet.json`: frame size, frame list per animation (`idle`, `walk`, `run`, `jump`, `fly`, `spin`, ...), hitbox and origin. Generated alongside the placeholder, so you only redraw the PNG.
  - `README.md`: every frame the code expects, with notes on what each one is for.
- **Palette rules per target game** so your art looks native: NES targets are checked against each game's 3-colors-plus-transparent-per-8×8 rule and the NES master palette. The loader warns, but still loads, if a sheet breaks the rule. SNES/SMW targets get 15 colors plus transparent per palette row.
- **Hot reload:** save the PNG and the running game picks it up, no rebuild.
- `tools/remix-sprites` regenerates any missing placeholder sheets, and writes a status list of which sprites are still placeholders and which are your art.
- This is your original art, so unlike ROM data it can be committed and shipped.

**Pillar B — Missions / Challenges** (Sonic Origins' "Missions"). Around 10 per game, e.g.:
- "Clear 1-1 without jumping on anything."
- "Collect 100 coins in 4-1 before the flag."
- "Beat SMB2's Mouser using only Toad."
- "Clear SMB3's World 1 airship with the P-Wing taken away."
- "SMW: reach the goal in Donut Plains 1 riding the same Yoshi."
Each one has a rank (bronze/silver/gold by time or score). Medals are a separate thing (§5.7).

**Pillar C — Remixed levels:**
- **Mirror Mode** (flip levels horizontally, mostly a rendering and level-data transform).
- **Crossover Levels**: SMB1 levels rebuilt in SMB3's engine and vice versa, through level-format converters. Start with SMB1 ↔ Lost Levels, which is easy because both use the same format. SMB1 → SMB3 is a large but very cool stretch goal.
- **Randomizer** (level order, enemies, power-ups, with seeds).
- **Boss Rush** across all five games.

**Pillar D — Meta:**
- **Museum** (sound test fed from the ROMs' music engines, sprite viewer, level map viewer). Like Sonic Origins' Museum, but everything comes from the ROM. No outside art. Its pieces open with medals and progress; the separate coin economy is replaced by the tokens of §5.7, which buy mini-games.
- Speedrun timer with splits, plus ghost racing in Freeplay.

### 5.4 Freeplay Mode

- A grid of every level from all 5 games: SMB1 32 levels, Lost Levels 52 (with A–D), SMB2 20, SMB3's world maps plus each level, and SMW's 96 exits (by level, with secret exits tracked).
- Options per level: starting power-up (only that game's own power-ups unless Remix is unlocked), character (SMB2), Story enhancements on/off, Classic accurate mode on/off.
- Implementation: each module's `enter_level()` writes that game's RAM the way the level-load routine expects (world/level/area IDs, player state) and then jumps into its level-init routine. We find those routines in the disassemblies.
- **Unlocking (decided): unlock by playing.** A level opens in Freeplay once you've reached it in Story, the Lost Levels bonus adventure, or Classic. Lost Levels World 9 and A–D open as you unlock them in the bonus adventure or reach them in Classic.
  - Classic needs some way to tell which level you're on: the host reads each game's world/level RAM while the emulator runs.
  - SMW secret-exit levels unlock when you've found the route there.
  - A debug "unlock all" setting exists for development and testing.
- Best times and ranks per level.

### 5.5 New world themes for SMB1 and The Lost Levels (Super Mario Maker 2 art and music)

SMB1 only has four looks: overworld, underground, underwater and castle. You added Super Mario Maker 2's **SMB1-style** theme tiles and music so worlds can look and sound different. The Lost Levels reuses SMB1's art, so the same pack covers it too.

**Decided:**
- **One theme per world** in Story Mode (SMB1) and the Lost Levels bonus adventure, using the table below. Underground, underwater and castle levels keep their original look.
- **Visual and music only.** Levels play exactly like the originals: no slippery snow or other Mario Maker gameplay effects, in Story or Remix.
- **Used in Story Mode and Remix Mode.** Classic Mode stays 100% original.

**Not in the repo (decision row 28).** The repo is public, so this music and art are user-supplied, like the ROMs: the installer lists each theme track with a **Browse** button (M11), and the files can also be dropped into `assets/` by hand later. Without them everything still runs:
- A themed level whose track is missing plays the game's own **1-1 overworld music** instead.
- Without the tileset, levels keep their original look.

**Assets (in `assets/`, user-supplied):**

| Asset | File | Notes |
|---|---|---|
| Tilesets | `tilesets/smb1/tiles.png` | Day and night versions of Ground, Underground, Underwater, Desert, Snow, Sky, Forest, Ghost House, Airship and Castle |
| Airship music | `mus/smb1/airship.ogg` | 146 s |
| Athletic music | `mus/smb1/athletic.ogg` | Mario Maker uses this for the Sky theme |
| Desert music | `mus/smb1/desert.ogg` | |
| Forest music | `mus/smb1/jungle.ogg` | |
| Snow music | `mus/smb1/snow.ogg` | |
| Bonus music | `mus/smb1/bonus.ogg` | For bonus rooms and Coin Heaven |
| Boss music | `mus/smb1/boss.ogg` | For the Bowser fight at the end of x-4 |

The music was converted from your 134 MB of 24-bit FLAC to Ogg Vorbis quality 6 (~190 kbps, transparent): 16 MB total, the same sample rates and tags. The FLAC originals stay on disk but are excluded from git.

**Missing:** there's no **Ghost House** track, so the Ghost House theme isn't in the table yet. Add `ghosthouse` music if you want it used.

**Draft theme table (Story Mode / Lost Levels bonus adventure). Edit freely.** Worlds that are night in the original keep night.

| World | SMB1 | The Lost Levels |
|---|---|---|
| 1 | Ground (original look and music) | Ground (original) |
| 2 | Forest | Desert |
| 3 | Snow (night) | Snow (night) |
| 4 | Desert | Forest |
| 5 | Sky | Sky |
| 6 | Forest (night) | Desert (night) |
| 7 | Desert (night) | Snow |
| 8 | Airship | Airship |
| 9 | — | Forest (night) |
| A / B / C / D | — | Sky (night) / Airship (night) / Snow / Desert |

In every world:
- Underground, underwater and castle levels keep their originals.
- Bowser's room plays the boss track.
- Bonus rooms and Coin Heaven play the bonus track.

**How it works (built in M8, Story Mode content):**
- **Tiles:** SMB1 builds each screen from its own 16×16 block IDs, which are kept in RAM. A theme is a PNG atlas plus a `theme.json` that maps each SMB1 block ID (ground, brick, ? block, pipe, tree, hill, cloud...) to a cell in the atlas.
  - Story Mode's renderer draws themed blocks over the normal background layer. The art can use full color, because it isn't limited by NES palettes.
  - Enemies and items keep their original sprites. Sky color comes from the theme.
  - The game logic never sees any of this, which is why the gameplay can't change.
- **Lost Levels:** same pack, plus mappings for its extra blocks (poison mushroom block, wind area scenery, the alternate tree style).
- **Music:** in a themed level, the game's own overworld/athletic track is silenced and the theme's Ogg track plays instead, decoded with `stb_vorbis` (already in the build). Everything else stays the game's own sound: sound effects, the star theme, the death, flagpole and castle jingles, and the hurry-up fanfare. That works because music and sound effects already run separately (§5.1).
  - After hurry-up the theme track plays faster, like the original. Whether that's a tempo-only speed-up or tempo and pitch gets decided by ear at M8.
- **Loop points:** the rips play the loop about twice and then fade out. `smbg-tool find-loop` will locate the seamless loop point in each track, by matching the waveform where the music repeats, and store it in `mus/smb1/loops.json`. You can fine-tune the values by hand.
- **Remix Mode (M10):**
  - Pick any theme for any SMB1 or Lost Levels level, or turn on Theme Randomizer.
  - The themes are available to SMB1-style crossover levels.

### 5.6 Extras (Vault, Manuals and Jukebox)

A new **EXTRAS** item in the main menu opens a submenu with three entries: **VAULT**, **MANUALS** and **JUKEBOX**.

#### VAULT: more Mario games, emulated as they are

Every game found in **`ROMs/Bonus/`** is listed and playable through the Classic Mode player: original hardware behavior, 4:3, save states, recording and the pause menu. Nothing is recompiled or enhanced, and nothing ties into Story, Remix or Freeplay.

**What's in `ROMs/Bonus/` now:**

| Game | System | Emulator |
|---|---|---|
| Mario Bros. | NES | our NES core (ready) |
| Dr. Mario | NES | our NES core (ready) |
| Super Mario Kart | SNES (DSP-1 chip) | bsnes (ready; see note) |
| Super Mario World 2: Yoshi's Island | SNES (Super FX 2 chip) | bsnes (ready) |
| Super Mario Land | Game Boy | **new: SameBoy** |
| Super Mario Land 2: 6 Golden Coins | Game Boy | **new: SameBoy** |
| Wario Land: Super Mario Land 3 | Game Boy | **new: SameBoy** |
| Wario Land II | Game Boy (Super Game Boy enhanced) | **new: SameBoy** |
| Wario Land 3 | Game Boy Color | **new: SameBoy** |
| Wario Land 4 | Game Boy Advance | **new: mGBA** |

**How it works**
- **Folder-driven:** the Vault is built from whatever is in `ROMs/Bonus/`. Add or remove files and the list follows. Files can be `.zip`, `.nes`, `.sfc`/`.smc`, `.gb`, `.gbc` or `.gba`.
- **Display names:** taken from the No-Intro file name with the region and revision tags stripped, e.g. "Wario Land II". The system comes from the file's header.
- **Unsupported files** (other systems, or anything that doesn't parse) are listed greyed out with a reason, never hidden.
- **Saves:** battery saves for Vault games go to `saves/vault/<game>.sav`.
- **Mapper support:** Mario Bros. is NROM and Dr. Mario is MMC1, both already supported. A future Vault NES game with an unsupported mapper shows "mapper not supported yet".
- **Super Mario Kart's DSP-1 chip:** bsnes can either emulate the chip's program from a firmware dump, or use its built-in high-level re-implementation (HLE), which plays Mario Kart correctly. The Vault turns HLE on just for that game; Super Mario World's settings don't change. If you drop the firmware dump in later, the accurate path is used instead.
- **Game Boy / Game Boy Color: SameBoy** (MIT license), one of the most accurate GB/GBC emulators. Its source is already in our build, inside bsnes for Super Game Boy support. The Vault uses it directly as a standalone Game Boy, so there's nothing new to download.
  - **Display:** the GB screen is 160×144 (10:9), scaled with black bars, never stretched. The original Game Boy's green-tinted palette and the Game Boy Pocket's grey are both options for black-and-white games; GBC games use their real colors.
  - **Boot ROMs:** the real GB and GBC boot ROMs from `ROMs/BIOS/` (found by checksum) are used, for the authentic startup screens.
- **Game Boy Advance: mGBA** (MPL-2.0), the reference-quality GBA emulator, built as a library like bsnes. It boots through the real GBA BIOS from `ROMs/BIOS/` (found by checksum) for the original startup animation. Screen 240×160 (3:2), scaled with black bars.
- **Controls:**
  - **GB:** laid out like the NES games: GB A (jump) on the bottom/right face buttons, GB B (run) on the left/top ones.
  - **GBA:** adds L/R on the shoulders.
  - **Keyboard:** same layout as SNES minus X/Y.

#### MANUALS: the original instruction booklets

Every PDF in **`EXTRAS/Manuals/`**, shown in an **in-app manual viewer**.

**Source, credited on the Manuals screen and in the collection credits: [Vimm's Lair, vimm.net](https://vimm.net/manual/)** (scanned original game manuals).

**What's there now (15 PDFs, 168 MB):** Super Mario Bros., The Lost Levels, Super Mario Bros. 2, Super Mario Bros. 3, Super Mario World, plus every Vault game. Each manual is matched to its game by title, so:
- the Vault and Classic game lists get a **"Manual"** shortcut where one exists;
- the Manuals menu itself lists them all, main games first, then Vault games.

**Viewer:**
- **Controls:** one page at a time, sized to the screen. Left/right turns pages, up/down scrolls, a button zooms in 2×, and Back closes it. It works with the gamepad and the keyboard, so it's fine on a couch.
- **Rendering:** pages are rendered with **PDFium** (the PDF engine in Chrome, BSD-style license) through its prebuilt Windows library. It's the only option that's both reliable on scanned PDFs and license-compatible, since MuPDF is AGPL. Pages are drawn lazily and cached, so even the 54 MB Wario Land 4 manual opens instantly.
- **Fallback:** an "Open in your PDF reader" option opens the file in Windows' default PDF app.
- **Placement:** an optional "show manual" in the pause menu opens the current game's manual without quitting.

#### JUKEBOX: every song, unlocked by hearing it

Pick a game, and the Jukebox lists every song in it. **A song is locked until you've heard it in-game.** Locked songs show as **???** with their track number, so you can see what's still missing. Each game shows its progress, e.g. "SMB3 · 23 / 41".

**Which games**

| Entry | Songs come from | Phase |
|---|---|---|
| Super Mario Bros. | the game's own sound engine | 1 |
| The Lost Levels | the game's own sound engine (FDS audio included) | 1 |
| Super Mario Bros. 2 | the game's own sound engine | 1 |
| Super Mario Bros. 3 | the game's own sound engine | 1 |
| Super Mario World | the game's own SPC700 sound driver | 1 |
| New world themes (§5.5) | the Super Mario Maker 2 Ogg tracks in `mus/smb1/` | 1 |
| Vault games | each game's own sound engine, added one game at a time | 2 |

**Unlocking: "heard in-game"**
- **What counts:** a song unlocks once it has actually played in-game for **at least 1 second**. A song that's requested and immediately replaced doesn't count, and neither does seeing it in a list.
- **Where it counts:** every place the game runs: Story, Remix, Freeplay, Classic (emulated and recompiled), the Lost Levels adventure and, in phase 2, the Vault. A song heard in Classic SMB3 unlocks it in the Jukebox's SMB3 list.
  - The new world themes only play in Story and Remix, so that's where they unlock.
- **Detection: a per-game "music probe".** After each frame, the host reads the game's own "song now playing" variable through `system_ram()` and maps it to a track.
  - The addresses come from the disassemblies we already use. SMB1 and the Lost Levels have their area/event music variables, SMB2 and SMB3 their music registers, and SMW its music register mirrored to the SPC700 port.
  - The probe only reads RAM, so it works the same in the emulator and in the recompiled code, and it can't change gameplay.
  - The probe tables live in `games/<game>/tracks.cfg`, next to `recomp.cfg`.
- **Muted music still counts:** with music volume at 0, the song still "plays", so it unlocks. This is an easy switch to flip if you'd rather it didn't (decision log row 21).
- **Ignored sources:** save-state loads and rewinds don't unlock anything by themselves; only playing does. Movie playback in the verifier never touches your save.
- **Storage:** the unlocks are saved in `saves/jukebox.cfg`, one line per game listing the heard track numbers. It's human-readable, so it's easy to reset.

**Playback: the real game music, not recordings**
- **How:** each song is played by **the game's own sound code**, run on its own without the rest of the game, the way NSF/SPC music rips work. The host sets up the sound engine's RAM, requests the song, and calls the engine once per frame. The audio comes out of our APU (NES/FDS) or bsnes's SPC700 and DSP (SMW).
  - The result is exact, needs no audio files in the repo, and works from the user's ROMs alone, like everything else.
- **NES games:** the sound engine routines are already recompiled. The Jukebox calls them directly, with the right bank mapped, like an NSF player.
- **Super Mario World:** run bsnes headless until the game has uploaded its sound driver and samples, snapshot the SPC700 side, then start each song from that snapshot through the SPC port.
- **New world themes:** the Ogg files play directly. Their loop points are already used in Story.
- **Track info:** each track has a name and an in-game context, e.g. "Underground · World 1-2", written by us in `tracks.cfg` and shown only once unlocked. Jingles (course clear, game over, 1-Up) are listed too, in their own "Jingles" group at the end.
- **Looping:** songs that loop play twice and then fade out, and jingles play once. An option switches to **loop forever**.

**Screen**
- **Game list:** each game with its progress, then the track list for the chosen game.
- **Track list:** track number, name (or ???), and a short "heard in" hint once unlocked.
- **Now-playing bar:** title, game, loop count, and a simple level meter.
- **Controls:** Confirm plays, Back stops and goes back, and Left/Right skip to the previous/next *unlocked* track. A shuffle option plays unlocked tracks from all games.
- **Volume:** the Jukebox uses the music volume setting. The menu's own music pauses while a track plays.

**Phase 2: Vault games.** Each Vault game needs its own music probe and sound-only harness. GB and GBC games have well-known sound engines (GBS rips exist for all of them), and Wario Land 4 uses Nintendo's standard GBA sound library, whose "start song" call is easy to find. They're added one game at a time, and a game shows up in the Jukebox once its probe is in.

#### Files and git
- **Not committed:** `ROMs/Bonus/` (already covered by the `ROMs/` rule) and `EXTRAS/` are user-supplied Nintendo material, so neither goes into the repo. `.gitignore` gets `/EXTRAS/`.
- **Release folder:** the importer looks for `ROMs/Bonus/` and `EXTRAS/Manuals/` next to the exe as well as in the project root, so your friend can drop their own copies in.

### 5.7 Medals, achievements and tokens (decided, decision rows 29–31)

**The rule:** the main game unlocks through progress (Story, the Lost Levels adventure, Freeplay's levels, the Jukebox, §5.1–5.6). Medals unlock **extra content for after the game**: nothing anyone needs to finish it, but more to play for people who want it.

There are two layers, and both pay **tokens**:
- **Medals:** fewer, harder goals. Each one unlocks something (table below) and pays **3 tokens**.
- **Achievements:** many easy, Steam-style goals. They unlock nothing directly and pay **1 token** each.
- **Tokens** are kept forever and shared by every save file. They buy the **mini-games** (below). Nothing is ever lost or bought twice.

(Remix's missions keep their bronze/silver/gold tiers, §5.3. Those are called *ranks* from now on, so "medal" means only the ones here.)

#### Medals and what they unlock

| Medal | Goal | Unlocks |
|---|---|---|
| Four Games, One Hero | Finish all four main games in Story | **Mirror Mode** in Freeplay and on finished Story saves (Remix already has it, §5.3) |
| Straight Through | Beat SMB1 without warping | The **second quest** (harder enemies), picked from the SMB1 menu |
| Every Hero | Beat SMB2 once with each of the four characters | **Character select in every game** (below) |
| Move medals | Spin-jump 50 enemies; chain 5 wall jumps without landing; dig through sand with the pound; defeat an enemy while fluttering on Yoshi | **Challenge rooms** built around those moves (§5.1b), one room per medal |
| Skill medals | Clear a world without losing a life (one per game); finish a game in Classic accurate mode ("Purist") | **Hard rules** for Freeplay: one-hit mode, half timer |
| Secret medals | The minus world; every SMB3 white mushroom house; SMB1's hidden 1-Up blocks; every SMB3 warp whistle | **Palette swaps** for the characters and **alternate title screens** |
| Jukebox Complete | Hear every song (§5.6) | A **sound-effect test** in the Jukebox |
| Completionist | All 96 SMW exits | The bonus epilogue C5 and its Museum entry (already planned, §6.2) |
| Superstar | Every other medal | A **bonus world** made of the hardest pieces of all five games. Biggest piece of work here, so it may come last |

**Rules:**
- Story and Remix have no rewind or save states anyway (row 27). In Freeplay and Classic, a skill medal doesn't count for a run where rewind or a save state was used; every other medal and achievement still does.
- Medals and achievements count in every mode that runs the five main games, Classic included (the host reads each game's RAM, as Freeplay's unlocks do). Vault games may get their own later.
- Movie playback in the verifier never touches the save.
- A debug "unlock all" covers these too (§5.4).

#### Character select in every game (the Every Hero reward)
- Mario, Luigi, Toad and Peach become playable in SMB1, the Lost Levels, SMB3 and SMW, each with their SMB2 traits: Mario the all-rounder, Luigi the high jump, Toad the fastest, Peach the float.
- Luigi in SMB1 uses the Lost Levels' own Luigi physics, which are already in that game's code.
- Peach's float is a new ability, built like the §5.1b moves (hooks in the patch layer). How it mixes with flying power-ups (Raccoon, Cape) is decided when it's built.
- This also feeds Remix's character select (§5.3): there it's open without the medal.
- **The sprites are user-supplied, never in the repo or the release** (row 28):
  - Luigi and Toad: Super Mario Maker 2's SMB1, SMB3 and SMW styles.
  - Peach: your own art. It's published only on The Spriters' Resource (Customs), linked from your socials, not from the repo.
  - The installer's optional custom-files page gets a "Characters" entry for them (M11).
  - Gaps to check when the sprites are gathered: forms that Super Mario Maker 2 doesn't have (likely SMB3's Tanooki and Hammer suits). Those need custom sprites, or the character falls back to the closest form.
  - Without the files, the unlock still shows, and the character menu says which files are missing.

#### Achievements (examples; the full list is written when built)
- First steps: finish 1-1 in each game; pull your first SMB2 vegetable; ride Yoshi for the first time.
- Counting: 1,000 coins; 100 Goombas stomped; 50 shells kicked; 100 1-Ups.
- Each game: beat each castle/boss for the first time; enter a pipe to a bonus area; fly over a level with the Raccoon tail; find a key exit in SMW.
- Moves: the first spin jump, wall jump, ground pound and Yoshi flutter.
- Odds and ends: play each Vault game once; read a manual; hear 10 Jukebox songs.

#### Mini-games (bought with tokens)
Our own designs, each running on one game's engine with custom level data we make (no ROM data in the repo):
- **SMB1 endless runner:** shuffled pieces of level, run as far as you can. The cheapest to build, so it comes first.
- **SMB2 vegetable toss:** score attack against waves of enemies.
- **SMB3 flight rings:** keep the P-meter full and fly through rings against the clock.
- **SMW berry rush:** a Yoshi berry-eating time attack.
- Later, maybe: a 2-player versus mode.

#### Notices, screens and files
- A new medal or achievement shows a small toast in a corner, in Press Start 2P. It doesn't pause or interrupt play.
- **Extras → Medals:** every medal and achievement, with progress counters, plus the token balance and the mini-game shop.
- Stored in `saves/medals.cfg`: medals, achievements, counters, tokens and purchases, human-readable like `jukebox.cfg`.

---

## 6. Cutscenes

### 6.1 Engine

- **Data-driven timelines** (`cutscenes/*.json`): actors, sprite sets, paths, tweens, camera, palette effects, music cues, transitions.
- **Assets come only from your ROMs at runtime.** An extractor (built per game) decodes CHR tiles, palettes and metasprite definitions using each game's own sprite-assembly tables. Every Mario, Toad, Bowser, Wart and Yoshi on screen is the game's real sprite data, put together at load time. Background scenery is also assembled from ROM tile and metatile data.
- **Music:** each cutscene uses an existing track from the game it belongs to, played by that game's own sound engine (e.g. SMB1's castle theme, SMB3's world map). No new copyrighted music.
- Rendered at native resolution, and widescreen-aware.
- Skippable, and re-watchable from the Museum.

### 6.2 Storyboards

Rule from the brief: **no dialogue, no text**. Story beats are carried by pantomime, emotes (the "!" / heart / Zzz bubbles that exist in the ROMs' tile sets, or simple drawn emotes) and staging.

**Revision:** after M4, the main story became SMB1 → SMB2 → SMB3 → SMW, and The Lost Levels became a bonus adventure.
- The old Lost Levels bridge (the palette-swap pipe gag) moved into the bonus adventure's own prologue, **L0**.
- The SMB2 "dream" cutscene now follows SMB1 directly.
- C0, C2, C3 and the finale are unchanged apart from renumbering.

#### Main story

**C0 — Opening (SMB1 style)**
1. Calm Mushroom Kingdom: castle, hills, Toads walking, Peach waving from the balcony.
2. The sky darkens (palette fade to the castle palette). Koopa Troopas and Goombas march in from the right.
3. Bowser stomps in from the right, breathing fire. (No Koopa Clown Car: that only exists in SMB3/SMW.)
4. Toads flee. Bowser waves, and Toads turn into **brick and ? blocks** (SMB1's actual backstory).
5. Bowser grabs Peach and walks off right. Bowser's castle appears in the distance.
6. Mario runs in from the left, sees the empty balcony, does a determined jump, runs off right. → **Hard cut to 1-1**.

**C1 — SMB1 → SMB2 (the dream)**
1. Plays after SMB1's own 8-4 ending (Peach rescued). Fireworks over the castle, then night falls (night palette). Mario waves goodbye and walks home.
2. Mario goes to bed. "Zzz" bubble.
3. The dream: a long staircase leads to a door. Mario, still the SMB1 sprite, climbs it.
4. **Transition:** he opens the door, which is drawn with SMB2's door tile. He steps through, the screen pans, and he steps out the other side as the **SMB2 sprite**, in Subcon with SMB2's tile set. Luigi, Toad and Peach (SMB2 sprites) appear behind him: the party joins.
5. Subcon's residents are trapped. A shadowy Wart blows bubbles off-screen and the Subcon fairies are caught in jars. Hard cut to SMB2's falling-in intro. (SMB2 already begins with a fall from the door, so it matches.)
- *First time only:* the "Bonus unlocked: The Lost Levels" card appears before SMB2 starts (§5.1a).

**C2 — SMB2 → SMB3 (the curtain)**
1. Plays after SMB2's own "Mario wakes up" ending. Mario (SMB2 sprite) yawns and walks out of the bedroom.
2. **Transition:** the screen is framed by **SMB3's stage curtain** (SMB3's opening is literally a stage play). The curtain drops over SMB2 Mario, and when it rises again he's **SMB3 Mario** on the SMB3 stage floor.
3. Story setup: the 7 kings of the Mushroom World with their wands. The Koopalings swoop in on airships, steal the wands, and the kings turn into animals (dog, spider, etc., as in SMB3). Peach sends Mario and Luigi off. Curtain falls. → SMB3 World 1 map.

**C3 — SMB3 → SMW (the vacation)**
1. After SMB3's ending, Mario, Luigi and Peach wave goodbye from the castle.
2. They board a **SMB3 airship** (friendly this time, Mario at the wheel) and fly off.
3. **Transition:** the airship flies across a big ocean. The camera scrolls, and the art style changes mid-scroll from NES to SNES (SMB3 ocean tiles become SMW's Yoshi's Island overworld water). The ship lands, and they step out as **SMW sprites**.
4. Peach wanders off to look at a flower. Mario and Luigi turn, and she's gone. Footprints and a shadow suggest Kamek or the Koopalings.
5. Mario finds a giant spotted egg in a tree. It hatches: **Yoshi**. Yoshi points toward the castle where the other eggs are trapped. Mario hops on. → SMW's Yoshi's House.

**C4 — Finale**
1. After SMW's ending, the four Marios (one per main game's sprite, from NES SMB1 to SNES SMW) appear side by side on a hill, with Luigi, Peach, Toad and Yoshi.
   - If the Lost Levels bonus adventure is complete, its Luigi (with the higher jump) hops in at the end of the line as a cameo.
2. Fireworks. Pan to the sky → collection credits (your name, the project, and tool and library credits, plus a "made from your ROMs" thank-you).

**C5 — Bonus Epilogue (SMW style; unlocked by clearing all 96 exits)**
1. **Yoshi's Island, morning.** Mario, Luigi and Peach have a picnic outside Yoshi's House. Baby Yoshis in all four colors (red, blue, yellow, green) hop around, and grow into adult Yoshis one by one with a little sparkle.
2. **Cut to the Valley of Bowser, in ruins.** Bowser's Koopa Clown Car sputters out of the rubble, smoking and dented. He's furious, and the seven Koopalings climb out after him one by one, dazed.
3. Bowser points angrily into the distance. The Koopalings argue: one shoves another and they all fall over. Bowser facepalms, which reads fine without dialogue. They limp off right in a line, the Clown Car wobbling behind them. *Teases the cycle continuing.*
4. **Back at the picnic.** Mario spots a green warp pipe that wasn't there before, at the edge of the clearing. He walks up and peers in.
5. **The look back.** The camera pushes into the pipe and the screen cycles through the art styles in reverse, a few frames each: SMW → SMB3 → SMB2 → SMB1, with The Lost Levels slipped in before SMB1 if its bonus adventure is complete. It shows the matching Mario sprite each time, like the pipe is a tunnel back through his history.
6. **Final shot:** the screen settles on the very first frame of SMB1 World 1-1. Little NES Mario stands at the start, with the hill and the first ? block. He turns to face the camera and the image holds. Fade to black, then the "Story Mode: 100%" completion badge.
- Music: SMW's ending and Yoshi's Island tracks for beats 1–4, the SMB1 overworld intro for the final shot.
- Unlocks a "Completionist" medal and the C5 entry in the Museum.

#### Bonus adventure: The Lost Levels (self-contained)

These connect to nothing in the main story. They use The Lost Levels' own sprites, tiles and music.

**L0 — Prologue ("it's not over")**
1. Night over the Mushroom Kingdom castle (SMB1-style night palette). Inside, Mario, Luigi, Peach and the Toads are still celebrating: confetti, hopping Toads.
2. A Toad proudly hands Mario a mushroom as a gift. ⚠️ **It's purple** (the Poison Mushroom). Mario holds it at arm's length; Luigi takes a step back.
3. Lightning outside. Bowser's silhouette rises over a distant castle, bigger than before. He's back, and this time the levels are meaner.
4. The brothers look at each other, nod, and both run off to a pipe.
5. **Transition gag:** they drop into the pipe, the frame hard-cuts, and when they come back out the palette and scenery are the Lost Levels set (darker hills, the mushroom-tree trees). Same sprites, harder world: the joke is that only the palette changed, which is true to these two games. The poison mushroom bounces after them into the pipe as a "warning". → **THE LOST LEVELS** title screen (Mario or Luigi game).
- Music: The Lost Levels' own castle and overworld tracks.

**L1 — Ending (after 8-4)**
1. The game's own 8-4 ending plays (the princess and the Toads).
2. Afterwards, the castle courtyard at sunset. Mario (or Luigi, whichever was played) and Peach wave from the balcony.
3. Behind the castle, a **glowing pipe** rises out of the ground with a sparkle. Bubbles drift up out of it, hinting at World 9's water world.
4. The brother hops over, peers in, gets a bubble in the face and grins. Fade out. **World 9** now appears in the bonus level select.

**L2 — Finale (after D-4)**
1. The brother staggers out of the last castle, exhausted, and flops onto his back in the grass.
2. Peach and the Toads run over cheering. The other brother runs in and offers a hand up.
3. The poison mushroom rolls in one last time. The brother kicks it like a shell. It sails off-screen, and a distant "bonk" puff hits Bowser's silhouette on the horizon.
4. Fireworks. Fade to "The Lost Levels: Complete" badge.
- Completing it adds the Lost Levels cameo to C4 and the Lost Levels frame to C5's look back.

---

## 7. Repo layout

```
Super Mario All-Stars/
├── PLAN.md
├── ROMs/                     (gitignored; user supplies)
├── CMakeLists.txt
├── host/                     menus, modes, renderer, audio, input, saves (host/classic: ROM -> core glue)
├── nes/                      NES + FDS emulator core (Classic Mode; reference for the recompiler)
├── runtime/nes/              recomp runtime (shares the PPU/APU/mappers with nes/)
├── runtime/snes/             65816 runtime: runs recompiled code on bsnes's hardware
├── tools/recomp6502/         NES recompiler
├── tools/recomp65816/        SNES recompiler
├── tools/extract/            sprite/tile/palette/level extractors
├── games/<id>/config.toml    recomp configs (entry points, tables, names)
├── games/<id>/patches/       hand-written enhancement & remix code (no Nintendo code)
├── cutscenes/                timeline JSON
├── assets/remix/             Remix power-up sprite sheets (placeholders → your art; hot-reloaded)
├── assets/ui/                original menu/UI art
├── assets/tilesets/, mus/    SMB1-style world themes from Super Mario Maker 2 (§5.5)
├── ROMs/Bonus/               Vault games (gitignored; user supplies)
├── EXTRAS/Manuals/           manual PDFs from vimm.net (gitignored; user supplies)
├── gb/, gba/ (via cmake)     SameBoy + mGBA cores for the Vault
├── classic/                  emulator cores
├── tests/movies/             input movies for verification
└── generated/                (gitignored) recompiler output, built from your ROM
```

**Target: Windows first (decided).** We use SDL3, so a port isn't a rewrite. A Linux build comes at the very end (milestone ML); until then we don't test or build for other platforms.

**Toolchain found on this machine:** git, CMake, Ninja, LLVM-MinGW clang/gcc, Node.js. **No Python and no MSVC.** Plan: C++20 with clang (LLVM-MinGW) plus SDL3, fetched by CMake. All tools in C++ so there are no extra runtimes. (Python would be nice for quick scripts. Optional.)

**Sharing with a friend:** the release folder contains no ROM data. Your friend needs their own ROM files and BIOS dump. The installer asks for each one in turn and checks it the same way (M11).

---

## 8. Milestones (🛑 = stop for your testing)

Rough sizes assume focused sessions. Recompiler and widescreen work are the riskiest, so they come early.

### M0 — Foundation
- git repo, CMake + Ninja + clang, SDL3, CI-style build script.
- Host shell: window, input, audio out, main menu stub with the 4 mode buttons.
- ROM importer: reads `.zip`/`.nes`/`.sfc`/`.fds`, strips headers, checks SHA-1, reports what's missing or wrong.
- 🛑 **Test:** the app launches, the menu shows, and it finds your 5 ROMs (or tells you what's wrong with each).

### M1 — NES emulator core (needed for Classic *and* for the recomp tooling)
- Cycle-accurate 6502, PPU, APU, mappers 0 and 4, FDS (RAM adapter, disk drive timing, FDS audio, real or HLE BIOS).
- Coverage logger and RAM-diff hooks.
- Test ROM suites (blargg, etc.) pass.
- 🛑 **Test:** Classic Mode plays SMB1, Lost Levels, SMB2 and SMB3 in the emulator. Check feel, input lag, audio.

### M2 — SNES core for Classic
- Embed or adapt an accurate SNES core (pending your answer), with the same front-end hooks.
- 🛑 **Test:** Classic Mode plays SMW. **Classic Mode is now complete for all 5.**

### M3 — 6502 recompiler + SMB1 recomp
- Recompiler, `nes_rt`, SMB1 config, lockstep verifier.
  - **As built:** no disassembly was needed. Tracing from the vectors, plus automatic detection of SMB1's JumpEngine and its tables, reaches all the code the emulator executes. Emulator coverage is the safety net.
- A full 8-4 playthrough movie verifies with zero RAM diffs and zero interpreter fallbacks.
  - **As built:** Classic Mode records every session as a movie, so the 8-4 run is your own playthrough, verified with `smbg-tool verify smb1 --movie`.
- 🛑 **Test:** play recompiled SMB1 at native res. It should feel identical to Classic. Try to break it.

### M4 — Lost Levels, SMB2, SMB3 recomps
- FDS overlay support (per-overlay compile, HLE BIOS, `SM2SAVE` saving) and MMC3 support (bank dispatch, IRQ timing) in the recompiler.
- Configs from the SMB2J, Xkeeper and Southbird disassemblies. All verify.
- 🛑 **Test:** all four NES games playable as recomps.

### M5 — 65816 recompiler + SMW recomp
- M/X flag tracking, `snes_rt` (PPU incl. Mode 7 for the Bowser fight and Iggy/Larry, HDMA, SPC700/DSP).
- **How it was built (decision row 22):** `snes_rt` is bsnes itself, not a second SNES. The recompiled code runs on bsnes's CPU coroutine in place of its interpreter. Each instruction calls bsnes's own routine for that opcode, picked at compile time for the known M/X state, so bus cycles and timing match by construction. The recompiler compiles the control flow and the flag state.
  - **Verifier:** `smbg-tool verify-smw` compares picture, audio, work RAM and video RAM every frame. `--diff` compares every instruction address and the beam position it started at.
  - **Status:** built. 1,094 functions, identical to bsnes on the attract demo and two bot runs, with zero ROM fallbacks (see `docs/milestones/M5.md`).
  - **Coverage:** entry points come from bsnes's own trace: indirect-jump targets, code after PLP/XCE, flag-changing returns, and NMI/IRQ in each M/X state.
- Verify against the SNES core. snesrev/smw is a reference for tricky routines.
- 🛑 **Test:** SMW playable as a recomp. **All 5 recomps done.**

### M6 — Story Mode enhancements, part 1 (high refresh rate + QoL)
- Fixed-tick and interpolated renderer for all 5 games, with **1 frame of run-ahead by default** so interpolation adds no latency (decision row 23). No-flicker, rewind, save states, settings menu.
- **Order:** save states for the recompiled games (the native call stack is part of the state; it's needed for run-ahead, rewind and quick saves), then the frame compositor (rebuilds each frame from PPU state; also the base for M7 widescreen), then interpolation, then run-ahead.
- ✅ Independent music and sound effects for all 5 games (F7 to test; on by default in Story).
- ✅ Infinite-lives toggle with the 1-Up → coin swaps (F4 to test; the approved table: docs/milestones/M6-lives.md).
- ✅ **No slowdown** for all 5 games (§5.1, decision row 26; F6 to test): on by default in Story, Freeplay and Remix, with a settings switch. Classic keeps the original slowdown.
- ✅ **Done: SMB3 sprite layering in the enhanced renderer.** Things coming out of or going into a block or pipe (a mushroom out of a ? block, Mario in a pipe) show on top of it. SMB3 hides them with the PPU's sprite-priority quirk: a lower-numbered sprite that is "behind the background" also hides higher-numbered sprites at the same pixel, even front ones, so the background shows through. The enhanced renderer draws sprites by layer instead, so it must apply that rule (found in testing, M6).
- ✅ **Rewind** (hold R or the left trigger): a snapshot every 2 frames within 384 MiB, so about 30 s (SMW) to 2.5 min (SMB1). NES states now share the ROM between copies, which made them about 10x smaller.
- ✅ **Settings menu** (main menu and pause menu, saved to `saves/settings.cfg`): smooth picture, run-ahead, separate sound, no slowdown, infinite lives, all on by default. Until Story exists they apply to the RC entries; the F4/F6/F7/F9/F10 test keys are gone.
- 🛑 **Test:** 120/144/240 Hz smoothness. Look hardest for interpolation artifacts (teleports, scrolling seams). Listen for music dropouts during heavy sound-effect moments: jumping, stomping, coins, pipes.

### M7 — Story Mode enhancements, part 2 (widescreen)
- Widescreen PPU rendering plus per-game patches (level decode, spawn edges, camera limits, HUD). One game at a time: SMB1 → SMB3 → SMW → SMB2, then the Lost Levels bonus adventure (SMB2's vertical levels and screen-based enemy logic are the weirdest).
- **SMB3's right-edge column glitch** (reported in M6 testing): in horizontal levels the leftmost and rightmost visible tile columns are the same nametable column, so the one being rewritten shows at the right edge with half-old colours (the original does it too). Widescreen draws columns from the level's own decoded data (SMB3 keeps it in cartridge RAM, palettes follow from tile numbers), which also draws that edge correctly. Decided: no interim mask; fixed here, in the smooth view and the new modes only (Classic stays original).
- ✅ **Wide picture** (the enhanced NES renderer, `Widescreen` in Settings, with Smooth picture): square pixels, 358–398 px to the window's shape. Each game's patch layer (`host/classic/widescreen.cpp`) places the sprites past the original edges and moves spawning out. SMB1 and the Lost Levels (second version): the whole wide picture is simulated (Mario's limits, hits, "offscreen", removal).
- ✅ **SMB1:** level drawn from the game's own nametables (it keeps 128 px either side), sprites placed by the objects the game draws, edge-hidden sprites shown again, enemies and lifts spawn 32 px further out (groups 40, Bowser's flames 72; special objects like 1-2's warp zone unchanged), despawn 48 px later, only while an enemy slot stays free: all within the 96–128 px of level SMB1 keeps loaded, the first column's terrain continues left of an area's start, the side Mario can't go back to fades darker, status bar sides plain, fireballs burst at the original edge (their range).
- **SMW (in progress):** ✅ background and camera (`smw_wide_fill`, `snes::WideView`): the level is in work RAM ($7EC800/$7FC800 through the Map16 table at $7E0FBE) and is written around the screen into the captured layer 1 tilemap; the view stops at the level's ends, layer 2 shifts at its own rate ($1413), layer 3's status bar keeps its width, everything but horizontal mode 1 levels gets black sides. Every frame checks the level against the game's tilemap. OAM x has 9 bits, so sprites past the edges need no remapping. ✅ Sprites, spawning, removal, fireballs (they hit out there) and launchers; 510 level numbers surveyed. ✅ Cluster sprites: Boo rings come in and go at the view's edges, castle candle flames go on to the sides (`smbg-tool wide-clustersw`). ✅ Small effects (brick pieces, smoke, block coins, bouncing blocks, score) out to the view's edges, none drawn a screen off (`smbg-tool wide-effectsw`). Not looked at: the goal walk, Yoshi's tongue and wings, water at a level's ends. Next: playtest. **Sides of places that keep their width** (SMW, SMB3): their own scenery, fading (docs/milestones/M7.md); still blurred only: SMB3's title, spade games and (on purpose: they wrap) vertical levels.
- **The Lost Levels (in progress):** ✅ SMB1's patches at its own addresses, leaves of the wind spread over the picture. Checked by `smbg-tool wide-surveyj`; not played.
- **SMB2 (in progress):** ✅ background (`smb2::fill`, level in cartridge RAM $6000, 15 x 16 tiles per screen; Subspace and jars at $0700), sprites by each object's full position, spawning and removal at the view's edges with slots in reserve, life meter fixed, sides of one-screen places, title and player select. Checked by `smbg-tool wide-survey2`; not played. Vertical areas wrap, so they keep their width.
- **SMB3 (from its code and a check against its picture):**
  - ✅ **Background and camera** (`nes::WideBg`, `smb3::fill`): built; every frame checks the level RAM against the game's own picture and falls back to black sides if under 70% agrees. Sprites, spawning, removal and auto-scroll gradients are built too. Projectiles fly past the old edges (a shifted camera, one at a time), Mario's fireballs burst there; airships and vertical levels surveyed. Next: playtest.
  - Background: the whole level is in cartridge RAM ($6000, 27 rows x 16 columns per screen; palette = tile's top 2 bits). So the view stops at the level's real ends (no filler); vertical levels and the map keep their width.
  - Objects: Object_DetermineHorzVis (PRG000 $D79E) hides columns (~30 users, drawing and logic still to be sorted); spawning (PRG005 $B836) checks one 16 px column per frame at scroll +272 / -32, so a moved check must sweep. Check the object slot limit first (SMB1's warp zone lesson).
  - **Auto-scrollers** ($05FC positive: the scroll is set from $7A0C/$7A0A, PRG008 $B12F; PRG009 $BCC0 carries Mario at the edges): Mario is held at screen x 16-232 (PRG008 $B1CE), and 16 / 224 are the moving walls. Those limits and crushing must stay at the original window, so every player sees the same challenge whatever the screen shape. The wide view stays locked to the auto-scroll camera, with the gradient on both sides past the walls. Test each kind: plain, airships, tanks, and ones that move vertically.
- 🛑 **Test:** widescreen in each game. Look for pop-in, broken scroll stops, enemies acting differently.

### M7b — Ability backports (§5.1b)
- **SMB1 and the Lost Levels (built, SMB1 played through):** all six, in `host/classic/abilities.cpp`, with custom poses from `assets/backports/smb1/poses.png` and placeholders made from the ROM (`smbg-tool pose-sheet`). `docs/milestones/M7b.md`.
- **SMB3 (built, World 1 partly played):** spin jump, wall jump, ground pound. Midway flags at 17 places (approved; built, not played).
- **SMB2 (built, not played):** spin jump (knocks away what it lands on, not what's ridden or bosses), wall jump (not off the side walls of vertical areas), ground pound (digs sand) (`host/classic/abilities_smb2.cpp`). Midway flags at 21 places (approved; built, not played).
- **SMW (built, partly played):** wall jump, ground pound (on Yoshi too; hits blocks), step-down damage, Yoshi's flutter jump (`host/classic/abilities_smw.cpp`); its spin jump, midway gates and shell carrying are its own.
- Spin jump, wall jump, ground pound, step-down damage, visible checkpoints and carrying shells, one game at a time (SMB1 → Lost Levels → SMB3 → SMW → SMB2), each with placeholder poses in `assets/backports/`.
- SMB2 and SMB3 midway flags: proposed positions per level, approved by you before they are built.
- 🛑 **Test:** each move in each game. Look for broken routes, softlocks and moves that feel wrong for that game's physics.

### M8 — Cutscene engine + Story Mode flow
- ROM sprite/tile extractors, timeline engine, the main cutscenes C0–C5, game-to-game handoff (SMB1 → SMB2 → SMB3 → SMW), Story saves.
- Rewind and save states are off in Story (and the bonus adventure): no hold-to-rewind, no quick save/load in its pause menu (decision row 27).
- The Lost Levels bonus adventure (§5.1a): unlock after SMB1, its own save and level select, World 9 → A–D progression, and its cutscenes L0–L2.
- SMB1 / Lost Levels world themes (§5.5): theme renderer, block-ID mapping for each theme, Ogg music player with loop points, the per-world theme table.
- 🛑 **Test:** a full Story Mode run (debug "skip to end of game" shortcuts help). Feedback on cutscene staging.

### M9 — Freeplay Mode
- `enter_level` for all 5 games, the level grid UI, records, unlock rules.
- 🛑 **Test:** jump into a sample of levels from every game and check the state is right (power-ups, timer, music).

### M10 — Remix Mode
- Missions (first batch), Mirror Mode, Boss Rush, a first set of crossover power-ups (proposal: Cape, Super Leaf, Pluck, character select), Randomizer.
- Rewind and save states are off in Remix (decision row 27).
- Theme picker and Theme Randomizer for SMB1 / Lost Levels levels (§5.5).
- Every crossover power-up ships with placeholder sheets in `assets/remix/`, plus the frame list for each.
- 🛑 **Test:** Remix content. Pick which crossover power-ups to expand next. You get the list of placeholder sheets to replace with your art.

### MA — Medals, achievements, tokens and mini-games (§5.7)
- **When:** after M10, since several rewards (Mirror Mode, character select) build on Remix and Freeplay pieces.
- Medal and achievement tracking for the five main games in every mode, `saves/medals.cfg`, the corner toast, and the Extras → Medals screen with the token shop.
- The rewards, one at a time: Mirror Mode outside Remix, the SMB1 second quest, hard rules, palette swaps and title screens, the sound-effect test, challenge rooms, character select in every game (with Peach's float).
- Mini-games, starting with the SMB1 endless runner.
- The Superstar bonus world last.
- **Checks:** recorded movie runs earn exactly the medals and achievements they should; a run with rewind earns no skill medal; tokens add up and survive a restart.
- 🛑 **Test:** earn a few of each, buy a mini-game, try character select with the sprites in place and without them.

### MX — Extras: Vault + Manuals (§5.6)
- **When:** whenever you want it. It does not depend on M5–M10, and nothing later depends on it.
- **Phase 1:**
  - The EXTRAS menu, the Vault scanner and list, and the NES/SNES Vault games (Mario Bros., Dr. Mario, Super Mario Kart with DSP-1 HLE, Yoshi's Island).
  - The Manuals menu with the PDFium viewer, the vimm.net credit, and Manual shortcuts.
- **Phase 2:**
  - SameBoy for Game Boy and Game Boy Color: Super Mario Land 1 and 2, Wario Land, Wario Land II, Wario Land 3.
  - mGBA for Game Boy Advance: Wario Land 4.
  - GB palette options and GBA BIOS handling.
- **Built:** both phases, except the GB palette options. Every system boots through the real BIOS from `ROMs\BIOS`. mGBA 0.10.5 is built as a library (`cmake/mgba.cmake`). Notes: `docs/milestones/MX.md`.
- **Vault order (your choice):** Mario Bros., Dr. Mario, Super Mario Kart, Yoshi's Island, Super Mario Land, Super Mario Land 2, Wario Land, Wario Land II, Wario Land 3, Wario Land 4. Games not on the list go last, alphabetically. The manuals for these games follow the same order, after the main-game manuals.
- **✅ Yoshi's Island slowdown: fixed.** I measured first with `smbg-tool bench-vault`, which times every frame headless. The Super FX was only part of the cost:
  - **Cause:** with full accuracy on, the busiest scenes (file select, island) took ~12 ms a frame against a 16.7 ms budget, with spikes to ~37 ms. Most of that was bsnes's cycle-exact PPU; the spikes came from DSP and co-processor syncing. Classic Mode runs one game frame per refresh on the main thread, so any slow frame dropped a refresh.
  - **Fix 1: the Vault profile.** Vault SNES games now use bsnes's own default profile: fast PPU, fast DSP, delayed co-processor sync, plus the HLE chips. Yoshi's Island now averages 2.8 ms a frame (busiest second: 22% of the budget), including 1-1 gameplay. Super Mario Kart averages 2.3 ms. Super Mario World keeps the accuracy profile, since M5 verifies the recompilation against it.
  - **Fix 2: catch-up.** If the display misses a refresh, Classic Mode now runs the missed game frames (up to 3) instead of losing them. This applies to every system.
  - **Debugging:** `SMBG_BSNES_OPTIONS="key=value;..."` overrides any bsnes setting.
- 🛑 **Test:** play each Vault game for a few minutes, and page through a few manuals, including the 54 MB one.

### MJ — Extras: Jukebox (§5.6)
- **Built (phase 1):**
  - SMB1 (12 tracks), SMB2 (14), SMB3 (32) and the 7 new world themes, all playable. Unlocks come from Classic Mode.
  - The Lost Levels shares SMB1's list (your call: same soundtrack), and hearing a song there unlocks it in SMB1's.
  - Songs the games reuse for two things are one track each, either use unlocking it: SMB1 Starman/Coin Heaven, SMB2 Mushroom Get/Warp, SMB3 Toad House/P-Switch.
  - Loop points were measured ahead of time. Songs play the loop twice and at least 40 s, then fade.
  - **Super Mario World:** 39 tracks across its three music banks, played by the SPC700 after SMW's own bank-upload routines.
  - **Phase 1 done.** Still to do: the Vault games (phase 2).
  - Notes: `docs/milestones/MJ.md`.
- **When:** any time after MX. It doesn't block anything.
  - SMW works with the emulated build now; the M5 recompiled build reports the same RAM, so the probe carries over.
  - The new-world-theme entry is there from the start, but those songs can only unlock once Story or Remix plays them.
- **Phase 1:**
  - Music probes, unlock tracking and `saves/jukebox.cfg`, hooked into every mode.
  - `tracks.cfg` for SMB1, the Lost Levels, SMB2, SMB3 and SMW: probe values, names and contexts.
  - The sound-only players: NES engines via the recompiled code, and SMW's SPC700 from a snapshot.
  - The Jukebox screen.
- **Phase 2:** Vault games, one at a time (GB/GBC via SameBoy, Wario Land 4 via mGBA, Mario Kart and Yoshi's Island via bsnes).
- **Checks:**
  - A test confirms each game's probe unlocks the right tracks during the recorded movie runs.
  - Every track in each `tracks.cfg` plays from the sound-only player without crashing.
- 🛑 **Test:** play a bit of each game, then check that exactly the songs you heard are unlocked, and play a few.

### M11 — Polish & packaging
- Museum, final menu art (built from ROM tiles plus our own original UI art), controller glyphs, settings polish, one-folder release build (`.exe` + SDL3 DLL, or fully static).
- **Installer that asks for the ROMs as it installs**, not after:
  - One page per file, in a fixed order: Super Mario Bros., The Lost Levels (FDS disk, then the Disk System BIOS), Super Mario Bros. 2, Super Mario Bros. 3, Super Mario World, then the optional extras (Vault games, manuals).
  - Each page says plainly which file it wants and checks it right away (SHA-1, same importer as the app). A wrong or bad file is explained on the spot, and the user can pick another before moving on.
  - Required ROMs must pass before the install finishes; optional ones can be skipped.
  - The checked files are copied into the install's `ROMs/` folder.
  - The app can still add or replace ROMs after installing (Settings, and automatically if one goes missing or stops matching), with the same checks.
- **Then a page for optional custom files** (decision row 28), saying plainly that custom audio tracks can be added for the custom level themes, and that they can be skipped:
  - A list of every custom level theme track (Airship, Athletic/Sky, Desert, Forest, Snow, Bonus, Boss), each with a **Browse** button. Any can be left empty.
  - On the same page, also optional: the character sprites for character select (§5.7: Luigi and Toad from Super Mario Maker 2, Peach from your own art), the theme tileset, the two extra sound effects (spin jump on an enemy, checkpoint flag) and the logo/splash fonts.
  - Files picked are copied into `assets/` (tracks renamed to the names in §5.5). Levels whose track is missing play the default 1-1 music; a missing sound effect uses the game's own; missing fonts fall back to Press Start 2P.
  - Settings has the same list later, to add or change them after installing.
- Check that Classic lists only the emulated games: the RC entries and F9/F10 test keys are gone, and only reachable through the developer switch (§5.2).
- 🛑 **Final test.**

### ML — Linux build (low priority, after M11)
- A native Linux build of the same release, made last, once everything else is done.
- Build with CMake + clang on Linux (or a cross toolchain), SDL3 from the distro or bundled. Replace the Windows-only bits (paths, file dialogs, any Win32 calls, the GPU backend choice) with SDL or portable code.
- Ship it as a tarball, or as an AppImage so it runs on most distros without installing anything. With no installer, the same ROM pages (one file at a time, in order) run once before the menu.
- **Checks:** the full test suite passes on Linux, and the recorded movie runs match Windows frame for frame.
- 🛑 **Test:** play each game a bit on a Linux machine (or Steam Deck), with a controller.

---

## 9. Risks

| Risk | Impact | Mitigation |
|---|---|---|
| Hidden indirect jumps / data-as-code | Recomp crashes or diverges | Interpreter fallback with logging, coverage runs, lockstep verifier, movie tests |
| Widescreen breaks game logic (enemies spawning early or acting off-screen) | Story Mode plays differently | Patch per game; option to fall back to "pillarboxed 4:3 with enhanced borders" per game |
| Interpolation artifacts | Visual glitches at high FPS | Object-slot tracking, teleport threshold, per-game exception lists |
| SMB2 USA's odd engine (vertical areas, sub-space, PPU tricks) | Delays | Saved for last within each phase |
| FDS overlays share one address window | Wrong code runs after a disk load | Runtime tracks the loaded overlay; the verifier compares it every frame |
| Scope (this is enormous) | Burnout or a never-finished project | Milestones each deliver something playable. Classic Mode is done by M2, so the collection is usable early. |
| Legal | — | Personal use, user-supplied ROMs, nothing of Nintendo's committed or shipped, no Nintendo trademarks in the final branding (see Q1) |

---

## 10. Decisions log

All original questions are answered. New questions get added here as milestones raise them.

| # | Question | Decision |
|---|---|---|
| 1 | Name / branding | **Super Mario Beginnings**. Private project; the Mario name stays. |
| 2 | Lost Levels source | FDS disk (bootleg ignored) |
| 3 | SNES core for Classic | Embed a GPL core (project is GPL-3) |
| 4 | Story Mode lives | Toggle, infinite by default; 1-Ups become coins / multi-coin blocks while infinite (§5.1) |
| 5 | Power-up carry-over | Optional toggle, off by default |
| 6 | Lost Levels World 9 / A–D | In the Lost Levels bonus adventure's level select: World 9 opens after 8-4, then A→B→C→D in order |
| 7 | SMW endpoint | Finale after Bowser; 96 exits unlock the bonus epilogue C6 |
| 8 | Freeplay unlocks | Unlock by playing (Story or Classic) |
| 9 | Cutscenes | Approved as drafted, plus the C6 epilogue storyboard |
| 10 | Platforms | Windows only |
| 11 | Widescreen | 16:9 and 16:10; ultrawide locked to 16:10 with black bars; square pixels at 224 lines (358 / 398 px, decided in M7) |
| 12 | Remix priorities | All four pillars: crossover power-ups, missions, remixed levels, character select |
| 13 | FDS BIOS | Provided and verified; Classic uses the real BIOS |
| 14 | Lost Levels title in Classic | Original logo |
| 15 | Music vs. sound effects | Separate audio: sound effects never cut music channels, in enhanced modes (§5.1) |
| 16 | SMB1 / Lost Levels world themes | Super Mario Maker 2 SMB1-style tiles and music, one theme per world, in Story and Remix (§5.5) |
| 17 | Theme gameplay effects | None: visual and music only |
| 18 | Theme assets in git | Music converted to Ogg Vorbis q6 (16 MB) and committed; FLAC originals kept local |
| 19 | The Lost Levels in Story Mode | Removed from the main story (SMB1 → SMB2 → SMB3 → SMW). It becomes a self-contained **bonus adventure** unlocked by finishing SMB1 in Story, with its own cutscenes L0–L2 (§5.1a, §6.2) |
| 20 | Extras menu | **VAULT**: every game in ROMs/Bonus, emulated as-is (NES, SNES, plus new GB/GBC and GBA cores). **MANUALS**: PDFs in EXTRAS/Manuals, credited to vimm.net (§5.6) |
| 21 | Jukebox | **JUKEBOX** in Extras: pick a game, see every song; a song unlocks only after it has played in-game for 1 s, in any mode. Played by the game's own sound code, not recordings. Muted music still counts (easy to flip). Phase 1: the five main games + new world themes; phase 2: Vault games (§5.6) |
| 22 | SNES runtime for the SMW recomp | bsnes is the hardware: recompiled control flow calling bsnes's own per-opcode routines (exact by construction); no second PPU/SPC implementation. Its save states (M6) are bsnes's unsynchronized states, which store the coroutine stacks (and so the recompiled call stack) as is: in-memory, this session only (§8 M5, M6) |
| 23 | Latency of interpolated high-refresh rendering | **Run-ahead by default.** Interpolation draws between the last two game frames, which adds one frame (16.7 ms) of display latency. One frame of run-ahead cancels it: every frame the game also runs one frame ahead with the current input, and that is what's shown. The net result is at least as responsive as the original hardware. Both can be turned off in settings (§8 M6) |
| 24 | Ability backports | Series-staple 2D abilities and rules (spin jump, wall jump, ground pound, step-down damage, visible checkpoints incl. new midway flags in SMB2/SMB3, carrying shells in SMB1/Lost Levels; no double/triple jumps) are added to the older games in **Story and Freeplay**; no power-ups (those are Remix). Per-game list in §5.1b, milestone M7b |
| 25 | Recompiled ("RC") entries in Classic Mode | Temporary test entries. Removed from Classic once Story (M8) and Freeplay (M9) run the recompiled games; Classic is emulation only (§4.3). A developer switch keeps them for testing (§5.2) |
| 26 | Slowdown (lag frames) | **No slowdown by default in Story, Freeplay and Remix**: the CPU gets extra time per frame so crowded screens no longer drop to half speed. Picture and sound keep their speed. A settings switch brings the original slowdown back. Classic is unchanged. Built in M6 (§5.1) |
| 27 | Rewind and save states per mode | **Not in Story Mode (including the Lost Levels bonus adventure) or Remix Mode.** Story is kept by its own saves; Remix's missions and ranks must be played straight. They stay in Classic, Freeplay and the Vault. Run-ahead keeps using save states internally. Rewind as built in M6 stays for now on the RC entries; it's switched off for Story in M8 and for Remix in M10 |
| 28 | Public repo: third-party files | The repo is public, so nothing of anyone else's is committed: no ROMs, manuals or ROM-made art, and none of the world-theme music and tiles (Super Mario Maker 2), the two extra sound effects, or the Super Mario 256 / Pretendo fonts (removed from the whole history). The user supplies them: the installer asks for the theme tracks one by one with a Browse button, all optional. Without them: themed levels play the 1-1 music, levels keep their look, sounds fall back to the game's own, and titles use Press Start 2P (§5.5, M11) |
| 29 | Medals | Medals unlock **extra content for after the game**, never anything needed to finish it; the main game unlocks through progress. Remix's mission tiers are called ranks so "medal" means one thing (§5.7, milestone MA) |
| 30 | Achievements and tokens | Many easy Steam-style achievements that unlock nothing directly. Every achievement pays 1 token and every medal 3; tokens are kept forever, shared by all saves, and buy custom mini-games built on the games' engines. They replace Remix's Museum coins (§5.7) |
| 31 | Character select in every game | The "Every Hero" medal (beat SMB2 with all four) unlocks Mario, Luigi, Toad and Peach in every game with their SMB2 traits. Sprites are user-supplied: Luigi and Toad from Super Mario Maker 2, Peach your own art, published on The Spriters' Resource (Customs) and linked from your socials, never in the repo; added on the installer's optional page (§5.7) |
