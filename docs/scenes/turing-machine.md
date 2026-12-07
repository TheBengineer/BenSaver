# Scene: Turing machine

Status: **built and running locally** (`tron/scene_turing.c`). Opus review feedback is folded in
below. See [progress](#progress).

## What it shows

A Turing machine runs a small program on a tape. The screen has two views:

- **Upper view (most of the screen): the state graph.** One block per state, laid out with a
  force-directed graph (blocks repel, connected blocks pull together). Each block has two output
  ports: blue for "the cell under the head reads 0", orange for "reads 1". Each port's text says
  what is written, which way the head moves, and the next state. The active block and the edge
  just taken are highlighted.
- **Lower view (bottom strip): the tape.** Cells hold 0 or 1. The head cell is outlined and a
  marker sits above the strip. The tape slides so the head stays in the middle.

The camera follows the head: each machine step, the upper view pans to the state block the machine
is now in. The tape slides with the head, so the two views move together.

## Machine model

- Symbols 0 and 1; the tape starts blank (all 0).
- States A, B, C, ... plus HALT.
- Transition: `(state, read) -> (write, move, next)`, move L or R.
- One step = read, write, move, change state. Steps run at 3 per second (`STEP_SECS`).
- When the machine halts, HALT shows for 3 seconds, then the next program starts on a blank tape.

Programs, checked by simulation. A step is one transition, including the one into HALT.

| Name | States | Behaviour | Checked |
| --- | --- | --- | --- |
| busy beaver 2 | A, B | halts after 6 transitions, 4 ones | simulation |
| busy beaver 3 | A, B, C | halts after 13 transitions, 6 ones (a 14-step counting convention also exists) | simulation |
| wander 3 | A, B, C | no halt in 20000 steps; 40+ ones after 2000 steps; all three states visited | random search |

Tables, as `read 0 / read 1`, each entry `write move next`:

```
busy beaver 2:  A: 1R B / 1L B     B: 1L A / 1R HALT
busy beaver 3:  A: 1R B / 1L C     B: 1L A / 1R B     C: 1L B / 1R HALT
wander 3:       A: 0R B / 1L A     B: 1R C / 1L B     C: 1R B / 1L A
```

Busy beaver 4 is not included. A table I tried did not halt, so I dropped it rather than guess.
Add it only with a verified table.

A first draft used a different "wander" machine that never wrote a 1, so the tape stayed empty.
The review caught it; the random search now requires ones.

## Layout

- Force-directed: every pair of blocks repels (inverse square), connected blocks pull toward a
  rest length, and a weak pull keeps the graph centred.
- Computed once per program, 300 iterations, then scaled so the largest coordinate is 1.
- The graph does not move while the machine runs. The camera is the only motion on the graph.

## Camera

- The camera target is the centre of the current state block. It eases toward each new state
  over about a quarter second (exponential ease), so the pan is visible.
- The tape head eases toward its new cell the same way, so the tape slides under the marker.
- The upper view is clipped so it never draws over the tape strip.

## Screen

- Tape strip: bottom 20% of the screen (80 to 220 pixels), cells sized to the strip height.
- Upper view: everything above the strip; the graph is scaled to 42% of the smaller side.
- Top-left text: program name, step count and current state.
- HUD (with `--hud`): head position and camera position.

## Implementation notes

- Tape: 4096 cells, indices wrap (masked). The head is an unbounded integer, so a long drift
  never runs off the end.
- Ports: blue (read 0) on the left of the block bottom, orange (read 1) on the right. Both stay
  on the bottom edge. A self-loop arcs below the block between them.
- Edges: quadratic bezier from the port to the target block's border, with an arrowhead.
  Two edges between the same pair of blocks bend in the same direction; that is a known rough
  spot to check.
- Raylib only: rectangles, lines, triangles, text.

## Review (Opus) and what changed

- Wander 3 wrote no ones: replaced, with the search filter above.
- Tape wrap: done.
- Self-loops and ports: both ports on the bottom edge; self-loops arc below.
- Speed: review suggested 10 to 20 steps per second after the first 50 steps. Not done yet.
- Camera: kept as you asked, a pan to each new state. Review suggested a fit-once view with
  the active block highlighted instead; that is an option if the pans feel like motion without
  information.
- Layout: kept fixed. Drift adds motion without information (review agrees).

## Progress

- [x] Verify programs by simulation (busy beaver 2 and 3 halt; wander 3 writes ones)
- [x] Plan written
- [x] Plan reviewed by Opus; changes above
- [x] Scene code (`tron/scene_turing.c`)
- [x] Runs locally; screenshot checked (state blocks with two ports, tape strip, head outline)
- [x] Wired into the scene list and `--scene turing`
- [ ] Speed-up after the first steps (review suggestion)
- [ ] Fit-once camera option (review suggestion)

## Open questions

1. Step speed: 3 steps per second for now. Faster after the first 50 steps?
2. Program list: only the hand-picked list above, or also a bounded random search at run time?
