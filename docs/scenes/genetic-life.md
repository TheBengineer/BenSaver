# Scene: genetic life

Status: **built and running** (`tron/scene_life.c`), tuned with 60 s runs. Opus review feedback is
folded in below. See [progress](#progress).

## What it shows

A grid of pixels (192 x 108) is the ground. Each pixel holds red, green and blue material. Small
organisms live on the grid, at most one per pixel. Each organism has a genome: it draws colours from
its pixel into a bag, converts some of them into energy, and releases the rest as waste back into the
ground. Organisms with enough energy divide; the child's genome is a mutated copy. Over generations,
genomes compete and ecosystems form.

Screen:

- **Main area (78% of the width):** the ground, scaled up with point sampling. The ground's colour
  shows where red, green and blue are. Organisms are drawn as a smaller square inside their pixel,
  in a colour that shows what the species eats, brighter when the organism has more energy.
- **Side panel (22%):** two parts.
  - **Treemap** at the top: a square split into rectangles whose areas are proportional to
    population. Like populations form a group box. Two populations are like if they eat the same
    colours and release the same colours (volumes do not matter). Inside each group box, its
    populations are a smaller treemap in shaded colours. The 12 largest groups are drawn; the rest
    of the organisms are one grey tile. The count of all organisms is shown under it.
  - **Species rows** for species with at least 5 members, largest first: a swatch, the count, a
    **conversion icon**, and the energy gained per conversion in brackets, e.g. `(+3.2)`. The icon
    reads like "3 blue and 2 red make 4 green": a box of need strips, an arrow, and a box of waste
    strips. Each box's width is proportional to its units (one fixed width per unit, the same for
    every row), each strip is coloured by element (red, green, blue) and labelled with its count
    when it fits, and `none` marks an empty waste side. If the icon does not fit, the recipe is
    written as text. Rows that do not fit the panel are summarised in a footer,
    `+ N more species (smaller)`. The gain is for the species' representative genome (the first
    member found), so yields that differ between members show as the representative's value.

Sizing: 192 x 108 pixels in the main area is 8 pixels per cell at 1080p; the grid is letterboxed
vertically where the aspect ratio does not match.

## Ground

Each pixel holds R, G, B amounts (0 to 255). Each tick:

- **Events:** 32 events are active at once. Each has a random cell and a random colour (red,
  green or blue). While it lasts it adds 60 units of its colour to its cell per tick. After 40 s it
  vanishes completely and a new event spawns at another random cell. Events start at random ages,
  so they do not all end together. There are no edge sources: the top and bottom rows get nothing.
- **Diffusion:** green and blue move toward the average of their four neighbours at rate 0.15; red
  spreads faster, at 0.24. The grid edge reflects (no neighbour there).
- **Decay:** green and blue lose 0.2% per tick; red loses 0.1% per tick (red fades more slowly).

## Organisms

One per pixel at most. Each has a genome, a bag (its own R, G, B store) and an energy value.

Genome: five channels. Need and waste are derived from them.

| Channel | Range | Meaning |
| --- | --- | --- |
| `sel[R,G,B]` | 0 to 1 each | selectors. The top two are consumed. The second is consumed only if it is at least 0.4 |
| `amt[1]`, `amt[2]` | 0.5 to 5 | amounts. The first sets the highest need, the second the lowest (the lowest goes to the second selector) |
| `eff` | 0.8 to 1.2 | efficiency: the output energy is this fraction of the energy that is not passed through |
| `pass` | -1 to 0.6 | pass-through: the fraction of the primary energy that goes straight to output. Negative passes nothing |
| `divide_at` | 10 to 40 | energy needed to divide |

Derivation (`derive` in the code). Energy is conserved; matter is not.

- Order the selectors. The top colour takes need `max(amt)`. The second colour, if its selector is at
  least 0.4, takes need `min(amt)`. With one colour, it takes `max(amt)`.
- Input energy `E = sum(need * content)`, with content R = 1, G = 2, B = 3 per unit.
- `p = clamp(pass, 0, 0.6)`. Pass-through, `p * E`, goes out as units of the colours eaten
  (`p * need`).
- The rest, `eff * (1 - p) * E`, is released in the colours not eaten. It is split equally by energy
  between them and converted to units (energy divided by the colour's content). So with efficiency 1,
  eating 1 blue (1 point of energy) releases 1 point of energy in the other colours; for a single
  unconsumed blue output that is 1/3 of a blue unit. This gives the food chains: a blue eater releases
  red and green.

Energy gained by one conversion is `E - (output energy) = (1 - p) * (1 - eff) * E`. It is positive
only when `eff < 1`, so energy cannot be made from nothing. Efficiency above 1 gives negative gain and
cannot survive; in practice efficiency lives in 0.8 to 1.0.

Each tick, for each organism (random order; organisms born this tick sit it out):

1. **Intake:** for each colour it eats, move 0.2 of the ground's colour into the bag, up to a cap of `3 * need + 0.5`.
2. **Convert:** if allowed (above), spend `need`, gain energy, and add `waste` to the ground (capped at 255).
3. **Upkeep:** energy drops by 0.2. At 0 or below, the organism dies and releases its bag.
4. **Random death:** each organism dies with probability 0.005 per tick, so space frees up.
5. **Reproduction:** an organism with `divide_at` energy looks within 3 pixels for a ready organism
   whose genome is similar (mean normalised channel difference under 0.3). A random such mate is
   chosen. With a mate, the child is a crossover of the two (each channel from one parent) and each
   parent pays 2 energy. Without one, the organism copies itself and pays 4. The child is mutated and
   lands on an empty pixel within 3 pixels of the parent.

Organisms do not move on their own; they spread by dispersal, so colonies grow outwards.

Mutation at division: each gene changes with probability 0.01 (`MUT_RATE`), by a random step scaled
up by 2 (`MUT_SCALE`): fewer mutations, but bigger ones. Steps are up to ±0.2 for each selector,
±0.5 for each amount, ±0.06 for efficiency, ±0.2 for pass-through and ±2 for `divide_at`. A mutation
that breaks viability is undone, and a change to any gene starts a new population.

Density is limited by energy and by random death, not by neighbours. Without a crowding rule the
population can fill most of the grid within seconds of the start (see the tuning notes).

## Species

A population is a lineage between mutations. Each organism carries a population id. A plain copy
(no channel changed) keeps its parent's id. A mutation that changes any gene starts a new id, so the
mutant begins its own population while the parent's population carries on. Populations are recounted
once a second. The side panel shows populations with 5 or more members, and the treemap shows the
largest 12. Each population is coloured from what it eats (the `need` amounts), so colours show diet,
not lineage; several populations may share a colour.

## Seeding

The scene starts at time zero. The ground is fractal value noise: each of R, G and B is a smooth
hills-and-valleys map (4 octaves, squared and scaled to 0 to 120, so most ground is low), with no warm-up. The starting organisms are
1% of pixels, all copies of one random ancestor with each channel jittered by 1% of its range, so
the start has little variation. Newcomers appear every 20 ticks while fewer than 5% of pixels hold
an organism, as random genomes. If the screen has no organisms at all, three random organisms are
spawned, so the world never stays dead.

## Time

- 20 ticks per second, independent of the frame rate (accumulator, at most 10 ticks per frame).
- A scene lasts 10 minutes, then the screen fades and the next scene starts.

## Implementation notes

- Per-cell arrays for ground (current and scratch), organisms, and a colour buffer. Organisms are
  stored by cell; the cell is their identity.
- Display: the colour buffer is uploaded to one texture per frame and drawn scaled with point
  sampling. Organisms are drawn as rectangles only where alive.
- Species recount: linear search over up to 1024 species, once a second.
- The texture is created once and reused across runs; it is not freed when the scene changes
  (a 192 x 108 texture, so the cost is negligible).

## Review (Opus) and what changed

- Energy: fixed. The first draft let organisms make energy from material (perpetual motion).
  Energy content per colour now makes every conversion lose energy downhill.
- Need zero: a genome needs at least one unit to convert.
- Unbounded bag: capped at `3 * need + 0.5` per colour; intake down to 0 to 0.3.
- Missing numbers: source rates, diffusion, decay, upkeep and division costs are now specified.
- Division: floor of 10 for `divide_at`; child cost 4.
- Newborns sit out their first tick.
- Species: keyed on the integer recipe only; mutation 0.03; hidden below 5 members; coloured by
  what they eat.
- Pace: 20 ticks per second (was 10). Review suggested 20 to 30; 20 is used.
- Checkerboard: not used. Density is limited by the division rule instead. Organisms are drawn at
  60% of the pixel so the ground shows around them.
- Movement: organisms do not move on their own; colonies spread by dispersal from parent to
  nearby empty pixels.
- Seeding: kept, only when the grid is under 5% full.
- Panel: the recipe and the energy gain per conversion, `(+x.x)`, are shown (the review's `(+5)`
  suggestion, with one decimal). Rows that do not fit become a footer line.

## Progress

- [x] Plan written
- [x] Plan reviewed by Opus; changes above
- [x] Scene code (`tron/scene_life.c`)
- [x] Runs locally; screenshot checked (ground gradients, organisms, species panel)
- [x] Wired into the scene list and `--scene life`
- [~] Ecosystem tuning: partly done. Runs no longer settle on a few green eaters, but pure red
  eaters still do not persist. See the tuning runs below.
- [x] Show the energy value per conversion in the panel (`(+x.x)` after each recipe)
- [x] Panel stays readable with many species: rows that do not fit become a footer line
- [x] Movement by reproduction (Conway B3/S23), later replaced by dispersal (see below)
- [x] Starting ground is fractal value noise (terrain), with no warm-up: the scene starts at time zero.
- [x] Bacterial spread: dispersal to empty pixels within 3, random death, no neighbour rules
- [x] Events replace the edge sources and vents: 32 random red, green or blue events, each 60 per tick
  for 40 s, then gone (see Ground).
- [x] Red vents: 12 (was 4), then 24 at 30 per tick, then 40, then 16 with a red rain, then the rain
  was removed and there were 64 pulsing vents. Now 32 vents at a peak of 300 per tick, each on for 30%
  of its 20 s pulse and fully off the rest, so each vent site can collapse. Red diffuses at 0.24. Red decay halved to 0.1% per tick. Organisms do not yet
  colonise them; dispersal reaches only 3 pixels per child.
- [x] Pure red eaters possible: need cap raised from 4 to 6. Red has energy 1 (green 2, blue 3), and the
  matter rule means waste is at least 0.8 times need. So a red-only recipe gains energy only when it
  eats 5 or more units and releases one fewer (`5 red -> 4 red`, gain about 1 x yield). With the cap
  at 4, no red-only recipe could gain energy. The 60 s run after this change showed no red-only species
  yet: the path there needs several mutations in a row, each still viable. Open question 4.
- [x] Floating amounts: need and waste are floats, so a red-only recipe like `2.5 R -> 2 R` is possible
  without a higher cap. A change that breaks viability is undone.
  Species key rounds amounts to whole units, so amounts within half a unit share a species.
  The list shows one decimal place where needed.
- [x] Output: pass-through in the colours eaten; the rest in the colours not eaten (split equally). Food
  chains return: blue eaters release red and green. Red-only eaters are no longer viable (see Derivation).
- [x] Reproduction needs no mate; with a similar mate nearby, the cost halves (crossover child).
- [x] A mutation starts a new population (population id); a plain copy keeps the parent's id.
- [x] Like means the same colours eaten and the same colours released (volumes ignored).
- [x] Five-channel genome (selectors, amounts, efficiency, pass-through). Need and waste are derived,
  and the population list shows the five channels as bars (R, G, B selectors; amount 1 and 2;
  efficiency; pass-through). Intake is now a fixed 0.2 for eaten colours, so it is no longer a gene.
- [x] Energy conserved (replaces the 20% matter rule): output energy is efficiency times the energy
  that is not passed through. Energy values are back to R = 1, G = 2, B = 3. Earlier, matter-based note:
  total waste was 0.8 to 1.2 times total need. Random genomes and mutations
  that break this are refused (a mutation that breaks it is undone).
- [x] Panel: treemap of the largest populations (replaced the two-minute area chart), and conversion icons
  with proportional boxes
- [ ] Population fills the grid within seconds at the start (no crowding limit); terrain is hidden
  after about 5 s. Needs a crowding or resource limit.

### Tuning runs (60 s each, 1280x720, `--scene life`)

Checked by eye from screenshots at 60 s. Counts are the number of species with 5+ members, and the
panel shows the top rows.

| Run | Change | What the 60 s screenshot shows |
| --- | --- | --- |
| 0 (before) | VENT 20, 8 vents, UPKEEP 0.3 | Red glows at the vents. Mostly mixed eaters (`2R 1B -> 1B`, `1R 2G 2B -> 1G`). Few single-colour eaters. |
| 1 | VENT 6 (was 20) | Red is scarcer, so red is mostly waste. More species, all mixed. No single-colour eaters. |
| 2 | VENT 6, 4 vents (was 8) | Red is scarce away from the vents. A few species now waste red (`1R 2G 1B -> 1R 2G`), but no clear chain. |
| 3 (kept) | VENT 6, 4 vents, UPKEEP 0.2 (was 0.3) | Pure blue eaters appear that waste red (`2B -> 2R`, `2B -> 1R 1G`) and a sink (`2B -> none`). Red-and-green eaters (`2R 1G -> none`) too. The panel still lists 14 species with 5+ members at 60 s, so the world does not collapse to one organism. |

Reason for UPKEEP 0.2: a pure red eater gets about 1 energy per unit of red, and at upkeep 0.3
its income in red-poor ground fell below upkeep, so it starved. The lower upkeep lets low-value
diets persist.

## Open questions

1. Food chains: run 3 shows blue eaters that release red, and red-and-green eaters that feed on
   that waste, but no pure red eater persists. Red is worth 1 energy per unit, so a red diet barely
   covers upkeep. Options: raise the red energy content (changes the whole energy ladder and the
   sources), or add a red-only source of food near the vents.
2. Movement: organisms now spread only by dispersal. Should they also get a movement gene later, so they can chase or avoid each other?
3. Seeding: keep it at 5% full, or leave evolution alone entirely?
4. Pure red eaters: resolved by floating amounts. `2.5 red -> 2 red` gains about 1.2 x yield, and
   such species appear in a 60 s run.
