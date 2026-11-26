# MX: Extras (Vault + Manuals), test notes

The main menu has a new **EXTRAS** entry. It holds the **Vault**, where the bonus games are playable, and **Manuals**, an in-app viewer for the original instruction manuals.

## What's new
- **EXTRAS menu:** main menu → EXTRAS → **VAULT** or **MANUALS**.
- **Vault:** every game in `ROMs\Bonus` (zipped or not) shows up automatically, named from its file name and tagged with its system. Add or remove files and the list follows on the next launch.

  | System | Engine | Games found |
  |---|---|---|
  | NES | our own NES core | Dr. Mario, Mario Bros. |
  | Super NES | bsnes | Super Mario Kart (DSP-1 chip, high-level emulation), Yoshi's Island |
  | Game Boy | SameBoy (already bundled with bsnes) | Super Mario Land, Super Mario Land 2, Wario Land, Wario Land II |
  | Game Boy Color | SameBoy | Wario Land 3 |
  | Game Boy Advance | mGBA 0.10.5 (new, MPL-2.0) | Wario Land 4 |

- **Real startup screens:** Game Boy games boot through your `ROMs\BIOS` files, so you get the scrolling Nintendo® logo and its *ding* (GB), the colour GAME BOY splash (GBC) and the GBA logo animation. The BIOS files are recognised by checksum, not by file name. Game Boy games use the original green screen.
- **Manuals:** the 15 PDFs in `EXTRAS\Manuals`, with the main-game manuals listed first.
  - The source is credited on the Manuals screen and in the viewer: **Vimm's Lair (vimm.net)**.
  - Pages are drawn by PDFium at your window's resolution, so the scans stay sharp at any size.
- **Manual shortcut:** in the Classic Mode list and the Vault list, **M** (keyboard) or **Y / North** (controller) opens that game's manual.
- **Same features as Classic Mode:** F5/F8 save states, the pause menu, and battery saves.
  - Vault saves go in `saves\`, one file per game.
  - Save states work on every system.

## Controls
| | Keyboard | Controller |
|---|---|---|
| Open the manual from a game list | M | Y / North |
| Manual: turn pages | Left / Right | D-pad left / right |
| Manual: zoom to page width | Confirm | A / South |
| Manual: scroll while zoomed (turns pages otherwise) | Up / Down | D-pad up / down |
| Manual: open in your PDF reader instead | M | Y / North |
| Manual: close | Back | B / East |
| Game Boy / GBA: A (jump) | X or C | bottom or right face button (A/B), same as jump in the NES games |
| Game Boy / GBA: B (run) | Z or V | left or top face button (X/Y) |
| GBA L / R | your L / R buttons | shoulders |
| Quick save / load | F5 / F8 | (pause menu) |

## Results
- Every Vault game boots to its title screen. I checked each one by screenshot, including the BIOS startup screen for GB, GBC and GBA.
- I paged through the SMB2 manual (17 pages).
- All 49 CTest tests still pass.

## What to test (when you have time)
1. Play each Vault game for a few minutes. Check that sound and speed feel right, especially on Game Boy and GBA, which are new.
2. Save in a battery-save game (Super Mario Land 2, any Wario Land, Super Mario Kart, Yoshi's Island). Quit, relaunch, and check that the save is still there.
3. Try F5/F8 in a Game Boy and a GBA game.
4. Page through a few manuals, including the large ones, and try zoom and scrolling.
5. Press M on a Classic Mode entry and on a Vault game.

## Known limits
- **Palette:** Game Boy palette options (grey, Super Game Boy colours) aren't built yet. It's always the original green for now.
- **Missing BIOS:** a GB, GBC or GBA game whose BIOS file is missing shows a message saying which file it needs, instead of starting.

## Update: Yoshi's Island slowdown fixed
- **What was slow:** bsnes's cycle-exact graphics (PPU), more than the Super FX. The busiest scenes took ~12 ms a frame, with spikes to ~37 ms, so frames got dropped.
- **Vault profile:** Vault SNES games now use bsnes's default fast profile. Yoshi's Island averages 2.8 ms a frame, Super Mario Kart 2.3 ms. Super Mario World stays on full accuracy.
- **Catch-up:** if your display misses a refresh, Classic Mode now catches up on the game frames instead of skipping them. This applies to all systems.
- **Please check:** Yoshi's Island should now feel smooth all the way through, including the file select, the island and busy levels.

## Recordings: your inputs, so a problem can be replayed exactly
- **Automatic:** every Vault session records your inputs, the same way Classic Mode does.
  - When you leave a game, after at least 10 seconds of play, the recording is saved to `build\movies\vault-<game>_<date>-<time>.smbgmov`. For example: `vault-super_mario_land_20261126-141451.smbgmov`.
  - It's only button presses (about 3 bytes a frame), with no game data in it.
- **Save states:** loading one rewinds the recording to that point, so the file always replays from power-on.
- **When something goes wrong:** tell me roughly when, and I'll replay the file with `smbg-tool bench-vault <file>`.
  - The replay is exact: same picture, same sound, frame for frame.
  - It can save screenshots anywhere along the way and report audio and timing.
- **Exact replays:** Game Boy games now start from the same power-on RAM every time. SameBoy used to seed it from the clock.
- **Limits:**
  - Recordings made before today's Game Boy timing fix won't replay identically.
  - Games with a battery save replay from a blank save, so for those, mention if you'd loaded a save file.

## Update: audio pacing on high-refresh displays
- **Cause of the skips:** on a 180 Hz display, the catch-up for missed refreshes rounded each frame's time separately, which added up to extra game frames. Game Boy games ran at up to 63 fps instead of 59.73, the audio queue overflowed, and the overflow guard dropped audio every few seconds.
- **Fix:** missed refreshes are now counted with their fractions kept. Audio also plays at the speed the game actually runs when it's locked to the display (59.99 fps on 180 Hz), so the queue stays steady.
- **Measured on your PC, 10-second windows, every one with 0 audio drops:**

  | Game | Speed | Audio queue |
  |---|---|---|
  | Super Mario Land | 59.99 fps | about 3 frames |
  | Yoshi's Island | about 60 fps | about 3 frames |
  | SMB1 | about 60 fps | about 3 frames |

- **Pacing log:** Classic Mode now logs a pacing line every 10 seconds, with game fps, audio queue and drops, to help with any future audio report.
