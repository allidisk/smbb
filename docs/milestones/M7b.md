# M7b: ability backports: test notes (in progress)

One game at a time: **SMB1 and the Lost Levels are built** (one engine), then SMB3, SMW and SMB2. Like the other enhancements they apply to the **RC entries** in Classic Mode until Story Mode exists. Each can be turned off in **SETTINGS** (scroll down; all on by default).

## The moves (SMB1 and the Lost Levels)
| Move | How | What it does |
|---|---|---|
| Spin jump | C or L; the right face button (East) or the right shoulder on a pad | A jump, as high as a normal one, with SMB3's tail swing sound. What can be stomped is gone in a small cloud (Koopas shell and all), with `assets/sfx/smb1/spinjump_enemy.ogg`; bounces off Spinies and Piranha Plants. Breaks plain bricks below when big |
| Wall jump | In the air and falling, hold toward a wall: a slow slide. Then jump | Up and away from the wall; the direction is held for 12 frames |
| Ground pound | Down in the air | Hangs for a moment, then falls straight. Breaks plain bricks below when big and goes on. A block that holds something is hit: what's in it comes out below (above, if there's no room), and the block bounces down. Held on a many-coin brick: coin after coin. Up cancels it |
| Step-down damage | | A hit with the fire flower leaves Mario big instead of small |
| Checkpoint flag | | A flag (white with the player's letter, on a green pole; it goes up as it's passed) where the level's checkpoint is (the game always had it, invisibly). Dark until passed, with `assets/sfx/smb1/checkpointflag.ogg` as you pass it (without the file: the power-up's sound). Needs Smooth Picture |
| High bounce | Hold jump (or spin) as you land on an enemy | Bounces as high as a jump (the original SMB1 always bounces 16 px). The Lost Levels' own stomps already go high; there it's for spin jumps |
| Carrying shells | Hold Run next to a still shell | Carried in front; let go of Run to kick it |

No moves in water or on vines. Turning the spin jump on makes East the spin button (South is still jump).

## Super Mario Bros. 3 (built, not played)
`host/classic/abilities_smb3.cpp`. The same controls as SMB1. Shell carrying, step-down damage and higher bounces with jump held are SMB3's own.
- **Spin jump:** ground only (in the air the button does nothing, so raccoon flight is as it was), with the game's own tail swing sound. Stomps become kills with the cloud and `spinjump_enemy.ogg`; what can't be stomped but touches from below (Spinies and the like) is bounced off. Breaks plain bricks below when big.
- **Wall jump:** off anything solid from every side. Not in vertical levels.
- **Midway flags** (`kSpots` in `abilities_smb3.cpp`; places approved from mock-ups): 2-1, World 2's fortress, quicksand and pyramid, 3-4, 4-3, 4-6 (both versions), 5-2, 6-4, 6-6, 6-8, 6-10, World 6's last fortress, 7-8, 8-1, 8-2, Bowser's castle. A star pennant that goes up as it's touched. Losing a life, then entering that level again, starts there (for the first 168 frames, just under three seconds, he flashes and can't be hurt; SMB1's and the Lost Levels' checkpoints do the same). Forgotten when the level is cleared, on the last life, in another world, or when another one is reached. Each player has their own. Not in auto-scrollers, door mazes and the early levels. `smbg-tool checkpoints3` enters each from the map, touches it, dies and comes back, and takes the pipes out of the second areas.
- **Ground pound:** Down in the air. Goes through bricks when big. Blocks are hit as from below, and what's in them comes out downward (SMB3 does that by itself); held on a many-coin brick it gives coin after coin. Tanooki Mario: B during it turns into the statue.
- None of them as a frog, in Kuribo's shoe, in water, on vines or as a statue.
- **Poses** are the game's own frames, for every suit: coming out of a pipe and climbing for the spin, sitting for the pound. No custom art is needed.
- Not built: midway flags (their places need approval).
- **Checks:** `smbg-tool moves3` (a floor of its own in 1-1), and a rewind test with the moves in use. Not looked at: each level's routes, slopes, conveyor belts, note and ice blocks, moving platforms, bosses, the airships.

## Lag
Every instruction of a recompiled game was compared with each hook's address. It's one look-up now: the same 42,389-frame run takes 3.0 ms a frame instead of 3.7 (quiet machine).

## How it works
- `host/classic/abilities.cpp`: hooks in the game's player and block code, the same code in both games at different addresses. The moves use the game's own physics variables.
- **Recordings:** which abilities are on, and the spin button, are part of each frame's recorded controller bits. Old recordings have those bits clear, so they play as before.
- **Rewind and saves:** the moves' state is part of the machine.

## The warp zone in 1-2
Breaking bricks from above let the player dig into the warp zone before its room was loaded, where the pipes lead to the minus world (found in play). While a warp zone has opened but isn't loaded, bricks don't break from above; and with any of the moves on, a pipe entered that early leads where it would have (Worlds 4, 3, 2). With all of them off it's the original, minus world included.

## Sounds
`assets/sfx/<game>/<name>.ogg` (the Lost Levels: `smb2j`, then `smb1`): `spinjump_enemy`, `checkpointflag`. Brought to about the level of the games' own effects. A missing one is replaced by the game's own stomp or power-up sound.

## Custom poses
`assets/backports/smb1/poses.png`: 80 x 64 pixels, five 16 x 32 cells across (spin front, spin back, wall slide, ground pound, carrying while standing), big on top and small below (in the lower half of its cell), facing right, the wall slide with the wall on the left. Three colours and transparency: each colour becomes the nearest of the player's three, so fire, star and Luigi recolour by themselves.
- **Carrying:** a cell that stops above the feet (`poses.png` does) goes on with the game's own legs, so they walk; the game's own hands below it are left out. A cell that goes down to the feet only shows while he stands still.
- **`poses-carrying-walk.png`** (optional, next to it): carrying, with a drawing per frame. 64 x 64 (or 80 x 64): standing, walking 1-3 and, if there's a fifth column, jumping and the like (else walking 1); big on top, small below. Each can be the whole body or stop above the feet. A frame left empty takes `poses.png`'s. `poses-placeholder-walk.png` (from `pose-sheet`) has the game's frames in that order.
- **`clouds.png`** (optional, 64 x 16, its own colours): the cloud an enemy vanishes in, four 16 x 16 frames of 4 game frames each. Without it, one drawn by the app. Like the flag, it needs Smooth Picture.
- A cell left empty takes the placeholder's; without one, the game's own nearest pose.
- `smbg-tool pose-sheet smb1` makes `poses-placeholder.png` (and an enlarged one and a reference of the game's own poses) from the user's ROM. Those files, and `poses.png` (drawn over the game's own), are never committed.
- The Lost Levels take SMB1's sheet unless there's one in `assets/backports/smb2j/`.

## Checks
`smbg-tool moves smb1|smb2j` sets up a spot for each move and plays it with the ability on and off (two tests; spin kills, pounded blocks and the flag's sound included), and one test rewinds with the moves in use.

**Not verified or known:** SMB1's have been played once (spin jump and wall jump felt good; the rest of that feedback is built in above, and not played again). No level has been walked for broken routes or softlocks (the plan's bot pass; it needs Freeplay's level select or a survey). Fire Mario pressing Run next to a shell throws a fireball at it first. A carried shell doesn't hit other enemies. Breaking a brick from above doesn't collect a coin on top of it or knock enemies off it. The flag isn't drawn without Smooth Picture.
