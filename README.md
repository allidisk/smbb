<div align="center">

# SUPER MARIO BEGINNINGS

**INSTRUCTION BOOKLET**

*Five classic adventures. One collection.*

</div>

---

Thank you for choosing **SUPER MARIO BEGINNINGS**! Please read this instruction booklet carefully before you begin, so you will be ready for your adventure. Then keep it in a safe place for future reference.

> **⚠ PLEASE NOTE**
> This is a fan-made collection. It is not made, licensed or endorsed by Nintendo.
> **No game data is included.** You must supply your own copies of the games.

---

## CONTENTS

1. [The Story So Far](#1-the-story-so-far)
2. [What's in the Box](#2-whats-in-the-box)
3. [Before You Begin](#3-before-you-begin)
4. [Getting Ready to Play](#4-getting-ready-to-play)
5. [Secret Treasures](#5-secret-treasures)
6. [Special Thanks](#6-special-thanks)

---

## 1. THE STORY SO FAR

Long ago, five great adventures were stored away on cartridges and disks. Their machine code was locked inside, written for consoles from another age.

Now, with a powerful technique called **STATIC RECOMPILATION**, that code has been translated, piece by piece, into a form today's computers can run on their own. Freed from the old hardware, the games can do things they never could before: a **WIDESCREEN** view, **NO SLOWDOWN** when the screen gets crowded, and **NEW MOVES** from Mario's later adventures, like the wall jump, the ground pound and the spin jump!

And for those who want the games exactly as they were, every bump and every glitch, **CLASSIC MODE** runs a faithful emulator of the original consoles.

Your adventure is not finished yet: this collection is still being built, one stage at a time. The full map is in [PLAN.md](PLAN.md), and the record of each stage cleared is in [docs/milestones](docs/milestones).

---

## 2. WHAT'S IN THE BOX

| | Adventure | Console |
|---|---|---|
| 🍄 | **Super Mario Bros.** | NES |
| 💀 | **The Lost Levels** (a bonus adventure) | Famicom Disk System |
| 🥕 | **Super Mario Bros. 2** | NES |
| 🍃 | **Super Mario Bros. 3** | NES |
| 🦖 | **Super Mario World** | Super NES |

**GAME MODES**

- **STORY MODE:** the four main adventures in order, joined by cutscenes.
- **CLASSIC MODE:** the original games, glitches and all.
- **REMIX MODE:** missions with power-ups from across the series.
- **FREEPLAY:** replay any level you've reached.
- **EXTRAS:** the Vault, the Manuals and the Jukebox.

---

## 3. BEFORE YOU BEGIN

**YOU WILL NEED THE FOLLOWING ITEMS.** Gather them before you start, or you won't get far!

**① YOUR GAME FILES ("ROMs")**

- Super Mario Bros. (World): `.nes`
- Super Mario Bros. 2 (Japan): the Famicom Disk System `.fds` (The Lost Levels), **plus** the Disk System BIOS `disksys.rom`
- Super Mario Bros. 2 (USA) (Rev 1): `.nes`
- Super Mario Bros. 3 (USA) (Rev 1): `.nes`
- Super Mario World (USA): `.sfc`

Only these exact versions will work. Each one is checked when you add it, and you'll be told if it's the wrong version. The full list, with checksums, is in [PLAN.md §1](PLAN.md#1-whats-in-roms).

**② A WINDOWS PC**

Windows 10 or 11. A Linux version is planned for the end of the quest.

**③ BUILDING TOOLS**

**git**, **CMake**, **Ninja** and **clang** (LLVM-MinGW works). Everything else is downloaded for you.

---

## 4. GETTING READY TO PLAY

**STEP 1.** Make a folder named `ROMs` at the top of the project and put your game files inside. `.zip` files are fine.

**STEP 2.** Open PowerShell in the project folder and enter one of these:

```powershell
.\build.ps1             # build and run the tests
.\build.ps1 -Release    # a faster, optimized build
.\build.ps1 -Clean      # start over from an empty build folder
```

**STEP 3.** When the build is finished, start `build\SuperMarioBeginnings.exe`. Let's-a go!

> **💡 HINT!** The games are recompiled *from your ROMs* while building, so put them in place **before** Step 2. A game whose ROM is missing still runs, just more slowly.

---

## 5. SECRET TREASURES

These extras are **not included**, and every game runs fine without them. If you have your own, place them as shown below and they'll appear in your adventure!

| Treasure | Where it goes | If you don't have it |
|---|---|---|
| 🎵 World-theme music (`.ogg`) | `assets/mus/<game>/` | Themed levels play the game's own 1-1 music |
| 🧱 World-theme tiles | `assets/tilesets/<game>/tiles.png` | Levels keep their original look |
| 🔊 Extra sound effects (`.ogg`) | `assets/sfx/<game>/` | The game's own sounds are used |
| 🔤 Title fonts | `assets/fonts/SuperMario256.ttf`, `assets/fonts/Pretendo.ttf` | Press Start 2P is used |
| 🖌️ Art for the new moves | `assets/backports/<game>/poses.png` | The game's nearest frames are used |

The file name each world theme expects is listed in [PLAN.md §5.5](PLAN.md#55-new-world-themes-for-smb1-and-the-lost-levels-super-mario-maker-2-art-and-music).

---

## 6. SPECIAL THANKS

First and foremost, **Nintendo**, for creating these five games and the worlds inside them. This collection only exists because of them.

This adventure would not be possible without these fine projects:

- [**SDL3**](https://github.com/libsdl-org/SDL): windows, sound and controllers
- [**bsnes**](https://github.com/bsnes-emu/bsnes): the Super NES side
- [**mGBA**](https://github.com/mgba-emu/mgba): Game Boy Advance games in the Vault
- [**Game_Music_Emu**](https://github.com/libgme/game-music-emu): music playback
- [**miniz**](https://github.com/richgel999/miniz) and [**stb**](https://github.com/nothings/stb): zip files and images
- [**PDFium**](https://pdfium.googlesource.com/pdfium/): the Manuals
- [**Press Start 2P**](https://fonts.google.com/specimen/Press+Start+2P): the font, under the SIL Open Font License ([assets/fonts/OFL.txt](assets/fonts/OFL.txt))

---

<div align="center">

**THANK YOU FOR PLAYING!**

</div>
