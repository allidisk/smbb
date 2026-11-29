# M7b: ability backports: test notes (in progress)

One game at a time: **SMB1 and the Lost Levels are built** (one engine), then SMB3, SMW and SMB2. Like the other enhancements they apply to the **RC entries** in Classic Mode until Story Mode exists. Each can be turned off in **SETTINGS** (scroll down; all on by default).

## The moves (SMB1 and the Lost Levels)
| Move | How | What it does |
|---|---|---|
| Spin jump | C or L; the right face button (East) or the right shoulder on a pad | A jump, as high as a normal one. Bounces off Spinies and Piranha Plants. Breaks plain bricks below when big |
| Wall jump | In the air and falling, hold toward a wall: a slow slide. Then jump | Up and away from the wall; the direction is held for 12 frames |
| Ground pound | Down in the air | Hangs for a moment, then falls straight. Breaks plain bricks below when big and goes on. Up cancels it |
| Step-down damage | | A hit with the fire flower leaves Mario big instead of small |
| Checkpoint flag | | A small flag where the level's checkpoint is (the game always had it, invisibly). Dark until passed. Needs Smooth Picture |
| Carrying shells | Hold Run next to a still shell | Carried in front; let go of Run to kick it |

No moves in water or on vines. Turning the spin jump on makes East the spin button (South is still jump).

## How it works
- `host/classic/abilities.cpp`: hooks at 13 places in the game's player code (14 with the area loader), the same code in both games at different addresses. The moves use the game's own physics variables.
- **Recordings:** which abilities are on, and the spin button, are part of each frame's recorded controller bits. Old recordings have those bits clear, so they play as before.
- **Rewind and saves:** the moves' state is part of the machine.

## Custom poses
`assets/backports/smb1/poses.png`: 80 x 64 pixels, five 16 x 32 cells across (spin front, spin back, wall slide, ground pound, carrying while standing), big on top and small below (in the lower half of its cell), facing right, the wall slide with the wall on the left. Three colours and transparency: each colour becomes the nearest of the player's three, so fire, star and Luigi recolour by themselves.
- A cell left empty takes the placeholder's; without one, the game's own nearest pose.
- `smbg-tool pose-sheet smb1` makes `poses-placeholder.png` (and an enlarged one and a reference of the game's own poses) from the user's ROM. Those files are never committed.
- The Lost Levels take SMB1's sheet unless there's one in `assets/backports/smb2j/`.

## Checks
`smbg-tool moves smb1|smb2j` sets up a spot for each move and plays it with the ability on and off (two tests), and one test rewinds with the moves in use.

**Not verified or known:** nobody has played them. No level has been walked for broken routes or softlocks (the plan's bot pass; it needs Freeplay's level select or a survey). Fire Mario pressing Run next to a shell throws a fireball at it first. A carried shell doesn't hit other enemies. Breaking a brick from above doesn't collect a coin on top of it or knock enemies off it. The flag isn't drawn without Smooth Picture.
