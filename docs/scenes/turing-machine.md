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

Programs, checked by simulation. A step is one transition, including the one into HALT. The
program is picked at random at boot and each halt moves on to the next one in the list.

| Name | States | Result | Checked |
| --- | --- | --- | --- |
| Busy Beaver 2 (Rado 1962) | A, B | 4 ones, halts after 6 steps | simulation |
| Busy Beaver 3 (Lin & Rado 1965) | A, B, C | 6 ones, halts after 13 steps | simulation |
| Busy Beaver 4 (Brady 1983) | A, B, C, D | 13 ones, halts after 107 steps | simulation |
| Five-state halter (found by search) | A, B, C, D, E | 8 ones, halts after 30 steps | simulation |
| Five-state wanderer (found by search) | A, B, C, D, E | never halts in 30000 steps; 15 ones; tape width 26 | simulation |

Tables, as `read 0 / read 1`, each entry `write move next`:

```
Busy Beaver 2:    A: 1R B / 1L B     B: 1L A / 1R HALT
Busy Beaver 3:    A: 1R B / 1L C     B: 1L A / 1R B     C: 1L B / 1R HALT
Busy Beaver 4:    A: 1R B / 1L B     B: 1L A / 0L C     C: 1R HALT / 1L D     D: 1R D / 0R A
Five-state halter:  A: 1R E / 0L A     B: 0R A / 0L C     C: 1L B / 1L A     D: 1L B / 1R HALT     E: 1R D / 1R A
Five-state wanderer: A: 1L C / 0R C     B: 0R A / 1L E     C: 1R A / 0R D     D: 0L E / 1L D     E: 1L B / 0L B
```

Busy beavers are the classic halting machines that write the most 1s for their state count. The two
five-state machines are results of a random search, not classics.

When a program halts it shows HALT for 3 seconds, then the next program starts on a blank tape.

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
