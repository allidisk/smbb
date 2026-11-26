# MJ: Jukebox (phase 1: the five games and the world themes), test notes

Extras now has a **JUKEBOX**: pick a game and see every song in it. A song stays locked (**???**) until you've heard it in-game for at least a second.

## What's in it

| List | Tracks | Played by |
|---|---|---|
| Super Mario Bros. | 12 | the game's own sound code |
| Super Mario Bros. 2 | 14 | the game's own sound code |
| Super Mario Bros. 3 | 32 | the game's own sound code |
| New World Themes | 7 | the Super Mario Maker 2 Ogg files in `assets/mus/smb1` |
| Super Mario World | 39 | the game's own SPC700 sound driver |

- **The Lost Levels** shares Super Mario Bros.'s songs, so it has no list of its own. Hearing a song there unlocks it in the Super Mario Bros. list. Its sound code keeps the songs at the same RAM addresses, with the same numbers (checked in-game).
- **One song, two uses:** where a game reuses the same music for two things, it's one track, and either use unlocks it. I confirmed each pair by comparing the audio:
  - SMB1: Starman and Coin Heaven.
  - SMB2: Mushroom Get and Warp.
  - SMB3: Toad House and P-Switch.

## How it works
- **Unlocking:** in Classic Mode (normal and recompiled), the Jukebox reads the game's own "song now playing" bytes every frame. Once a song has played for a second, it's unlocked, with a small "JUKEBOX: <song>" note over the game.
  - Unlocks are saved in `saves\jukebox.cfg`. It's plain text: delete a line to re-lock a game.
  - Story and Remix Mode will do the same once they exist. The world themes can only unlock there.
- **Playback** uses the game's own sound code, the way NSF music rips work. There are no recordings.
  1. The game boots for a moment, and the player takes a snapshot at the instant its NMI calls the sound routine, with the right banks mapped.
  2. For each song, the player restores that snapshot and writes the song number into the game's RAM.
  3. It calls the sound routine once per frame, idling the CPU for the rest of the frame while the APU plays.
- **Song length:** a song plays its intro, then its loop twice (at least 40 seconds in total), then fades out over 8 seconds. Jingles end when they go quiet. M/Y switches to **loop forever**.
  - The loop points were measured once by playing each song 8 minutes ahead and finding the period that repeats right to the end. For example, SMB1 Overworld is a 2.3 s intro and an 86.3 s loop.
- **Per-game data:** each game's track list, RAM addresses, names and loop points are in `games/<game>/tracks.cfg`. These are addresses, names and timings only, with no game data. The song numbers and RAM names come from the community disassemblies (doppelganger's SMB1, Xkeeper0's SMB2, Southbird's SMB3), and every one was checked in the emulator.

## Super Mario World
- **Banks:** SMW's sound chip holds one music bank at a time: the title screen and world maps, the levels, or the credits. Each bank numbers its songs from 1.
- **Player:**
  1. Boots to the title screen and saves that state.
  2. For a song, restores the state, with a tiny music-only program running in place of the game.
  3. That program runs **SMW's own routine** to upload the song's bank (found in the ROM: `$00:810E` overworld, `$8148` level, `$8159` credits) and asks the sound chip for the song.
- **Unlocking:**
  - **Remembered song number:** SMW keeps the number of the song now playing (`$1DFF`) for only a frame or two, so the listener remembers the last one.
  - **Bank from the game mode:** the game mode (`$0100`) says which bank it belongs to.
  - **Checked against runs:** for example, the bot walking into Yoshi's Island 3 unlocks Athletic.
- **Names:** from IsoFrieze's SMWDisX disassembly.
  - **Merged pairs:** two pairs are the same music and are merged: Bowser's opening and his first interlude, and the two Keyhole jingles.
- **Loop points:** timed from the sound engine's phrase pointer. For example, Vanilla Dome is a 5.5 s intro and a 114.5 s loop.
  - **No measurable loop:** some songs either end (the credits) or loop a single phrase (Starman, P-Switch). They play until they go silent, or fade 20 seconds after that point (at least 45 s in).

## Controls
| | Keyboard | Controller |
|---|---|---|
| Play the selected track | Confirm | A / South |
| Previous / next unlocked track | Left / Right | D-pad |
| Loop forever on/off | M | Y / North |
| Stop, then back | Back | B / East |

## Results
- **Every track plays:** 12 + 14 + 32 + 39 + 7, all of them, with sound in the first 10 seconds. That's checked by 5 new CTest tests; 57 in total, all passing.
- **SMB1's labels:** confirmed against your two runs to 8-2. Every song those runs reach unlocks under the right name.

## What to test (when you have time)
1. Play a bit of SMB1 or the Lost Levels in Classic Mode, then open Extras → Jukebox. Exactly the songs you heard should be unlocked.
2. Play some songs: do they sound right, loop at the right spot, and fade nicely? Try loop forever and Left/Right.
3. SMB2, SMB3 and SMW: same check. Their names come from the disassemblies, so tell me if any are labelled wrong (SMW's "Spotlight" and "Cutscene Intro" especially).

## Known limits
- **Vault games** come in phase 2.
- **Unlocking:** for now, only Classic Mode unlocks songs, since Story and Remix don't exist yet.
