# Scene: genetic life

Status: **built and running locally** (`tron/scene_life.c`). Opus review feedback is folded in
below. See [progress](#progress).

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
- **Side panel (22%):** populations. One row per species with at least 5 members, largest first:
  a swatch, the count, and the recipe, e.g. `2G -> 4R`, `3G 2B -> 4R`, or `1R 1G -> none`.

Sizing: 192 x 108 pixels in the main area is 8 pixels per cell at 1080p; the grid is letterboxed
vertically where the aspect ratio does not match.

## Ground

Each pixel holds R, G, B amounts (0 to 255). Each tick:

- **Sources:** green is added along the top row (3 per tick per pixel), blue along the bottom row
  (3 per tick per pixel), and red comes from 8 random vents (20 per tick each). The gradients are the
  ecosystem's environment.
- **Diffusion:** each channel moves toward the average of its four neighbours at rate 0.15. The grid
  edge reflects (no neighbour there).
- **Decay:** every channel loses 0.2% per tick.

## Organisms

One per pixel at most. Each has a genome, a bag (its own R, G, B store) and an energy value.

Genome:

| Gene | Range | Meaning |
| --- | --- | --- |
| `intake[R,G,B]` | 0 to 0.3 each | fraction of the ground's colour drawn into the bag each tick |
| `need[R,G,B]` | integers 0 to 4 | amounts consumed from the bag in one conversion |
| `waste[R,G,B]` | integers 0 to 6 | amounts released into the ground in one conversion |
| `yield` | 0.2 to 1.0 | fraction of the energy difference that is kept |
| `divide_at` | 10 to 40 | energy needed to divide |

Energy content per colour: R = 1, G = 2, B = 3. A conversion gives energy
`yield * (sum(need * content) - sum(waste * content))`. It happens only when the bag holds every
needed colour, at least one unit is needed, and the gain is positive. So energy flows downhill
(blue is worth more than green, which is worth more than red): an organism can take in 3 green and
2 blue and release 4 red, but cannot make energy from nothing.

Each tick, for each organism (random order; organisms born this tick sit it out):

1. **Intake:** for each colour, move `intake * ground` into the bag, up to a cap of `3 * need + 0.5`.
2. **Convert:** if allowed (above), spend `need`, gain energy, and add `waste` to the ground (capped at 255).
3. **Upkeep:** energy drops by 0.3. At 0 or below, the organism dies and releases its bag.
4. **Divide:** if energy >= `divide_at` and at least 2 of the 4 neighbours are empty, the parent pays 4
   energy and a child with 4 energy, an empty bag and a mutated genome appears in a random empty
   neighbour.

Mutation at division: each integer gene changes by one step with probability 0.03; each float gene
changes by a small random amount with probability 0.03, clamped to its range.

Density: division needs room (2 or more empty neighbours), so the grid is not filled solid.

## Species

A species is the integer recipe (`need` and `waste`); floats do not split species. Species are
recounted once a second. The side panel shows species with 5 or more members. Each species is coloured
from what it eats (the `need` amounts), not from a hash, so colour means something.

## Seeding

The world starts with 300 random organisms (after 300 warm-up ticks so the ground has a gradient).
Newcomers appear every 20 ticks, but only while fewer than 5% of pixels hold an organism, so
evolution is not swamped.

## Time

- 20 ticks per second, independent of the frame rate (accumulator, at most 10 ticks per frame).
- A scene lasts 10 minutes, then the screen fades and the next scene starts.

## Implementation notes

- Per-cell arrays for ground (current and scratch), organisms, and a colour buffer. Organisms are
  stored by cell; the cell is their identity.
- Display: the colour buffer is uploaded to one texture per frame and drawn scaled with point
  sampling. Organisms are drawn as rectangles only where alive.
- Species recount: linear search over up to 512 species, once a second.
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
- Movement: not in v1.
- Seeding: kept, only when the grid is under 5% full.
- Panel: the recipe is shown; the energy value per conversion is not yet shown (the review's
  `(+5)` suggestion; to add).

## Progress

- [x] Plan written
- [x] Plan reviewed by Opus; changes above
- [x] Scene code (`tron/scene_life.c`)
- [x] Runs locally; screenshot checked (ground gradients, organisms, species panel)
- [x] Wired into the scene list and `--scene life`
- [ ] Ecosystem tuning: current runs settle into a few green eaters; check longer runs for food chains
- [ ] Show the energy value per conversion in the panel
- [ ] Movement, if wanted

## Open questions

1. Should the rules be tuned for food chains (red and blue eaters feeding on waste)? The first
   runs are dominated by green eaters.
2. Movement: not in v1. Do you want organisms to move, so they can chase or avoid each other?
3. Seeding: keep it at 5% full, or leave evolution alone entirely?
