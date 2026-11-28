# M6: infinite lives, the 1-Up payout table (approved)

With infinite lives on (the default in Story, Freeplay and Remix; PLAN §5.1), a 1-Up would be useless, so every 1-Up turns into something in that game's own style. The table below was approved; the notes marked **(built)** say how it came out where that differs from the proposal's wording. F4 turns it on in the RC entries.

**Where it comes from:** I searched each ROM for every instruction that adds to its lives counter, so the lists below are complete. The counters are SMB1 and Lost Levels `$075A`, SMB2 `$04ED`, SMB3 `$0736` (one per player) and SMW `$0DBE`. SMW adds lives through a queue at `$18E4`, which it pays out one at a time.

| Game | Places in the code that give a life |
|---|---|
| SMB1 | 2: anything that shows a "1UP" score popup; 100 coins |
| Lost Levels | 3: the same two, plus a flagpole bonus |
| SMB2 | 2: the 1-Up mushroom; the Bonus Chance slot machine |
| SMB3 | 7: 1-Up mushroom, chains, 100 coins, end-of-level cards, Spade roulette, N-Spade card game |
| SMW | 3 into its lives queue: score popups ("1UP" and up), 100 coins, and the goal tape's hidden bonus (the bonus stars' digits matching the timer's) |

## The proposal

**General rule:** a 1-Up *item* becomes coins. A 1-Up that's really a *score* event (a stomp or shell chain going past the top score) stays at the top score instead, so the popup never says "1UP". The 100-coin life is skipped: the counter rolls over to 0 as usual, without the 1-Up sound.

### Super Mario Bros. and the Lost Levels
| 1-Up source | Becomes |
|---|---|
| 1-Up mushroom block (visible or hidden) | A **multi-coin block** in the same place, SMB1's own: coins for as long as you keep hitting it before its timer runs out (usually about 10). **(built)** The 1-Up brick and the coin brick look the same, so nothing changes visually; a hidden 1-Up block turns into a coin brick when you find it (SMB1 has no hidden multi-coin block) |
| Stomp chain / shell chain reaching "1UP" | **8000 points** (the chain's top score), again for each further kill |
| 100 coins | No life (counter rolls over) |
| Lost Levels: the flagpole 1-Up bonus | **5000 points** (the flagpole's top score) |

### Super Mario Bros. 3
SMB3's own coin units are 10 and 20: its N-Spade card game has "10 coins" and "20 coins" cards. So here **one life = 10 coins**.

| 1-Up source | Becomes |
|---|---|
| 1-Up mushroom block (visible or hidden) | A **multi-coin block** (SMB3's own 10-coin brick). **(built)** A hidden one turns into a 10-coin brick when you find it |
| End-of-level cards: 3 mushrooms (2UP) / 3 flowers (3UP) / 3 stars (5UP) / a mixed set (1UP) | **20 / 30 / 50 / 10 coins**, counted in like the coin ship's coins, with the coin sound. **(built)** The "xUP" text beside the cards still shows for now |
| Spade panel roulette: mushroom / flower / star rows | **That power-up, into your inventory** (decided): match mushrooms and you get a Super Mushroom item, flowers a Fire Flower, stars a Starman. **(built)** It uses the game's own "get an item" code: the first empty slot, or, if the inventory is full, it replaces the last item. The "xUP" text doesn't rise, and the card game's item sound plays |
| N-Spade card game: a 1-Up pair, if the game deals one | **10 coins**, like its coin cards |
| Stomp chain / shell chain reaching "1UP" | **8000 points** |
| 100 coins | No life |

(PLAN mentions "Toad House 1-Ups", but Toad Houses only give power-up items, so there's nothing to change there.)

### Super Mario World
SMW has no coin units of its own beyond single coins, so it uses the same scale as SMB3: **one life = 10 coins**.

| 1-Up source | Becomes |
|---|---|
| 1-Up mushroom (and the flying 1-Up) | **10 coins**, with the coin sound and no "1UP" popup |
| **(built)** A 1-Up block (hit by Mario or a shell) | SMW's own **multiple-coin block** instead (no mushroom comes out), like SMB1 and SMB3 |
| 3-Up moon | **30 coins** |
| 5th Yoshi (dragon) coin's 1-Up | **10 coins** (the Yoshi coins still count as collected) |
| Bonus game: each line of three (1-Up each, up to 8) | **10 coins per line** |
| Stomp / shell / star chains past 8000 ("1UP", "2UP", ...) | **8000 points** for each further kill |
| 100 coins | No life |
| **(built)** The goal tape's hidden bonus (bonus stars matching the timer) | **10 coins** |
| **(built)** The checkpoint 1-Ups | Through the 1-Up mushroom they spawn: **10 coins** |
| **(built)** A Yoshi egg when you already have Yoshi (it would hatch a 1-Up) | A **Super Mushroom** (to your reserve box if you're big) |
| **(built)** Bonus rooms' ? blocks hit in the right order | A **Super Mushroom** comes out instead of the 1-Up |
| **(built)** An item carried through the goal tape that matches your reserve (it would become a 1-Up) | A **Super Mushroom** |

### Super Mario Bros. 2: option A chosen
SMB2 has no score, and its coins only buy spins of the Bonus Chance slot machine, which only pays lives. So coins don't fit as a reward here: they'd just buy spins that pay nothing. Options:
- **A. Hearts (chosen):** a 1-Up mushroom fully refills your health, plus one extra heart for the rest of the area (up to SMB2's four), like a Subspace mushroom, with its jingle. Bonus Chance stays, but each life it would pay becomes an extra slot spin. **(built)** The slot machine's "x UP" text still shows the number won.
- **B. Spins:** 1-Up mushrooms and slot wins both become extra slot spins, and nothing else changes. Simple, but the slot machine becomes purely for fun.
- **C. Leave it:** with infinite lives on, the 1-Up mushroom and Bonus Chance just don't give anything (the mushroom still plays its sound).
