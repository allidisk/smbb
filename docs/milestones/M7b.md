# M7b: ability backports: test notes (in progress)

One game at a time: **SMB1 and the Lost Levels are built** (one engine), then SMB3, SMW and SMB2 (all built, midway flags included). Like the other enhancements they apply to the **RC entries** in Classic Mode until Story Mode exists. Each can be turned off in **SETTINGS** (scroll down; all on by default).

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
- **Checks:** `smbg-tool moves3` (a floor of its own in 1-1), and a rewind test with the moves in use. Not looked at: each level's routes, slopes, conveyor belts, note and ice blocks, moving platforms, bosses, the airships.

## Super Mario World (built, not played)
`host/classic/abilities_smw.cpp`. SMW already has the spin jump, midway gates and shell carrying, so it gets four: wall jump, ground pound, step-down damage and Yoshi's flutter jump. They work on the RC entry of SMW, and can be turned off in SETTINGS like the others.
- **Wall jump:** in the air and falling, hold toward a wall: a slow slide (Mario uses his skid frame, a hand on the wall). B jumps off it, A spin-jumps off it. Both use SMW's own jump (height, sound), then send him away from the wall, holding that direction for 12 frames. The screen's edges don't count as walls.
- **Ground pound:** Down in the air (with the cape's swish). He hangs for about a quarter of a second, then drops fast, sitting as he does sliding down a slope, and lands with a thud (the sound of Yoshi's ground stomp). The drop counts as a spin jump to the game, so big Mario breaks turn blocks below and goes on, and enemies landed on are spun away (as a spin jump would). Up cancels it.
- **Step-down damage:** a hit as fire or cape Mario leaves him big (the power-down sound, then flashing) instead of small. Hit while soaring with the cape, it's SMW's own (he's knocked out of the flight).
- **Flutter jump (Yoshi):** keep holding jump (B or A) as Yoshi starts to fall (held through the jump, that's at its top) and he flutters, as in the later games: a slow sink (a pixel a frame, 12 frames), then a lift (16 frames) to about a tile above where it started; then the game's gravity again, from the top. Under half a second in all. Once a jump; letting go ends it. His legs kick (his walking frames, two game frames each) and a soft flap plays every 6 frames (the game's swimming sound). Not with a winged Yoshi (he flies). `smbg-tool smw-trace --yoshi --drive --moves` shows it on a real Yoshi.
- **On Yoshi:** the ground pound too (a drop and a thud; he keeps sitting on Yoshi, and it isn't a spin, which would be a jump off him).
- **Blocks:** pounding onto a ? block, a note block, a switch and the like hits it as from below (what's in it comes out on top; the block bounces up).
- None of them in water, on vines or nets, while carrying something, or while flying with the cape; the wall jump not on Yoshi.
- **Not built:** the reserve item doesn't drop when step-down saves the power-up (in SMW a hit drops it).
- **Checks:** `smbg-tool moves-smw` (Yoshi's Island 2, from a recording: walls and blocks written into the level, an enemy, Mario's power-up; each move with the ability on and off), and a rewind test with the moves in use. Not looked at: each level's routes, slopes, moving platforms, ghost houses, castles and bosses; the poses are the game's own frames, not checked on every power-up.

## Super Mario Bros. 2 (built, not played)
`host/classic/abilities_smb2.cpp`: spin jump, wall jump and ground pound, the same controls as SMB1 (the spin on C or L, or the right face button). Every character has them.
- **Spin jump:** a jump as high as a plain one (from SMB2's own jump code: running and holding still count), with SMB3's tail swing sound; he turns round and round. Landing on an enemy knocks it away (as the star does) and he bounces; `spinjump_enemy.ogg` (`assets/sfx/smb2u/`, else `smb1/`) or the game's enemy-hit sound.
- **Ground pound:** Down in the air: he crouches and hangs for a moment, then drops fast. Onto sand it digs (the game's own digging, the tile pulled up becomes a puff) and goes on down, a tile at a time. Landing on an enemy knocks it away, as the spin does. Up cancels it. No landing sound (SMB2 has no fitting one).
- **Wall jump:** falling, hold toward a wall: a slow slide. A jumps off it (the character's own jump speed; Peach can float after it), away from the wall, holding that direction for 12 frames.
- None of them while carrying something, in quicksand, on the carpet or in the rocket, climbing, or in a jar or door.
- **What the spin and pound knock away:** shyguys, Tweeter, snifits, Bob-ombs, ninjis, beezos, Hoopstar, cobrats, Flurry. Not: what you ride (Ostro, Albatoss, Pidgit, Trouter, Autobomb, bullets, Birdo's eggs: they're stood on as ever), bosses (Birdo, Mouser, Tryclyde, Fryguy, Clawgrip, Wart, the Hawkmouth), and spiky ones (Porcupo, Pokey, Panser, sparks still hurt; no bounce off them yet).
- **Midway flags** (`kSpots` in `abilities_smb2.cpp`; places approved from mock-ups, `smbg-tool smb2-area-shots` draws every long area): 2-1, 2-2, 2-3, 3-1, 3-2, 3-3's tower, 4-1 (both halves), 4-2 (the sky bridge and the whales), 4-3 (the ice hill and the tower), 5-1, 5-2, 5-3 (twice), 6-1, 6-2, 6-3 (the cave and the vine climb), 7-1. SMB2 starts a lost life again at the start of the area you're in, so they're only in its longest single areas from World 2 on, not in 7-2's door maze. The same star pennant as SMB3, about halfway along; touched, it goes up (with `checkpointflag.ogg`, else the coin sound). A life lost in that area afterwards starts beside it, on its screen, flashing as after a hit (the game's own two seconds). Forgotten in another level or on the last life. Some places moved a few tiles from the mock-ups, onto what the level really has there (the pictures were off by a little in some areas): 2-1 and 2-2's are off the quicksand.
- **Not built:** a pose of its own for the wall slide.
- **Checks:** `smbg-tool checkpoints-smb2` enters each flag's area, touches it, loses a life, and checks he starts beside it (standing, flashing, the flag drawn up in the right place), and once untouched (the area's start). `smbg-tool moves-smb2` (a floor written into 1-1, and a spot cleared in a vertical area of 1-3: each move with the ability on and off, a shyguy and an Ostro landed on, sand dug, the side walls), and a rewind test with the moves in use. Not looked at: each level's routes.

### The survey and the rules (decided before it was built)
Every area was mapped (`smbg-tool smb2-dump`) and each character's jumps measured (`smbg-tool smb2-jumps`), then checked for what the moves could reach or skip.
- **Wall jump (decided):** no wall jumps off the side walls of vertical areas. Most climbs (1-3, 3-3, 4-3, 5-3, 7-2) have unbroken side walls the whole way up; jumping up them would skip the climb (4-3's tower: about 21 jumps down to 1). Walls inside an area still work. Elsewhere the only real skip is 5-1's waterfall (pillar to pillar instead of riding the logs); climbing over the screen's top past tall walls (Birdo rooms, level ends) reaches nothing new.
- **Ground pound (decided):** digs through sand (2-1, 2-2, 2-3, 6-1, 6-3). Doesn't break bombable walls (bombs are still needed, as in Mouser's rooms).
- **Spin jump (decided):** kills what it lands on, except enemies you must ride to get on (spun on, they're stood on as usual). Candidates to confirm level by level when it's built: Trouter (waterfalls), Ostro, Albatoss, Autobomb.
- **Bosses (decided):** the pound and the spin don't hurt them.
- No step-down (SMB2 has a health meter). Deaths already restart at the start of the area, so midway flags are only for long single areas.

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
