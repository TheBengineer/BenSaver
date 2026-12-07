# BenSaver scenes (tron_web)

One raylib program with several scenes. Each scene is a `scene_*.c` file behind the interface
in `scene.h`:

- **tron**: vector-line spiders weave a hanging web of threads under a glowing grid. Threads
  grow from the top, branch and merge through dragged strands, and sag under a mass-spring
  fabric simulation. Green energy gathers in bigger, linked threads and feeds the spiders.
- **turing**: a Turing machine running a small program. The upper view is the state graph,
  with the camera following the head; the bottom strip is the tape. Plan: `docs/scenes/turing-machine.md`.
- **life**: genetic life on a pixel grid. Red, green and blue material diffuses over the
  ground; organisms take colours in, convert them to energy, release waste, divide and mutate.
  The side panel lists the populations. Design notes: `docs/scenes/genetic-life.md`.
- **grid**: a seeded country grows from the coast into a power grid. Phase 1 (2.5 minutes):
  fishing villages, ports and shipyards on the coast, forest camps inland, population up the
  rivers, river-mouth warehouses, and an industrial revolution on the rapids where coal or ore is
  found. Phase 2 (3 minutes): coal plants, hydro dams at river choke points, and transmission lines;
  cities grow only into spare power. Phase 3 (2.5 minutes): the country keeps growing while storms,
  floods, droughts, heatwaves, coal fires, river floods, wildfires and earthquakes test the grid.
  Throughout: mines on the pockets, farms on flat land, sawmills in the forests, roads that upgrade
  to highways and rail, laid by surveyors who search from both ends (forest, slope and rivers cost more)
  and a crew that builds the path where the two trails meet, freight between producers and consumers, a capital with a bank that lends to
  the utility, batteries and interconnectors, price per good, residents who object to smoke, and a
  planner for every business that orders capacity from a forecast of its own need. Source:
  `scene_grid.c`.

Without `--scene`, a random scene is picked at boot. As a screensaver (`screensaver.sh` passes
`--screensaver`), the scene also changes at random when a run finishes. Each run is fully
fresh: tron about 10 minutes, turing 4 minutes, life 10 minutes, grid 8 minutes, then fade to black.

## Install

From the repo root:

```bash
./install.sh
```

This builds `tron_web`, and sets up the idle trigger to start the screensaver after 5 minutes
without input. Options: `--idle-minutes N`, `--no-autostart`.

Needs raylib 5.x or later. The build looks for it in `~/.local` (headers in `include/`, the
library in `lib/`); set `RAYLIB=/path/to/prefix` to use another location.

## Run

```bash
./tron_web                        # fullscreen, a random scene
./tron_web --scene turing         # one scene
./tron_web --windowed --scene life
./tron_web --scene tron --spiders 12 --seed 7 --hud
./tron_web --list                 # scene names
```

Flags:

| Flag | Meaning |
| --- | --- |
| `--windowed` | open a window instead of fullscreen |
| `--size WxH` | window size, with `--windowed` (default 1280x720) |
| `--scene NAME` | run one scene (`tron`, `turing`, `life`, `grid`); default is random at boot |
| `--list` | print the scene names and exit |
| `--screensaver` | change scene at random when a run finishes (set by the launcher) |
| `--spiders N` | number of spiders in the tron scene (default 3, max 20) |
| `--seed N` | random seed, for a repeatable web |
| `--hud` | show node, thread and spider counts |
| `--seconds N` | exit after N seconds |
| `--shot FILE` | save one frame to FILE and exit (testing) |

Fullscreen is borderless at the desktop size. The frame rate is capped at 30 FPS. Scenes run
at their own fixed simulation rate, so the frame rate does not change how fast they run.

## Idle trigger

`idle_saver.py` runs in the background, reads the X idle time (through `libXss`), starts
`screensaver.sh` after the idle threshold, and stops it on any input.

```bash
python3 tron/idle_saver.py                  # 5 minutes (default)
python3 tron/idle_saver.py --idle-seconds 120
```

The saver stays off while audio is playing, so a film or music with no input does not start
it. The check reads PulseAudio/PipeWire (`pactl`): any app with a sound stream that is not
paused counts as playing. The Claude app and `ALSA plug-in [onair]` are ignored by default,
since they make sounds without you watching anything. To change the list, pass
`--ignore-app NAME` (repeatable), which replaces the default list. If a sound starts while
the saver is running, it stops.

This does not see silent video. A muted or sound-less video will not keep the saver off.

`screensaver.sh` runs `tron_web` fullscreen. While it runs, it pauses the desktop's
`pcmanfm-qt` window and minimizes the Claude and qterminal windows (`iconify.py`), and it
restores all of them when the saver stops. Those two window names are specific to the
LXQt/Openbox setup this was built on; edit the `iconify.py` calls in `screensaver.sh` for
other desktops.

## Files

- `main.c`: options, window, scene choice, fades and rotation
- `scene.h`: the scene interface (name, length, init, update, draw, hud)
- `scene_tron.c`, `scene_turing.c`, `scene_life.c`, `scene_grid.c`: the scenes
- `Makefile`: builds `tron_web` against raylib (`RAYLIB=` sets the prefix)
- `screensaver.sh`: fullscreen launcher used by the idle trigger
- `idle_saver.py`: idle detection and start/stop
- `iconify.py`: minimizes or restores windows by class (Xlib, via ctypes)

## Lock key (LXQt)

LXQt's lock shortcut used to call `xdg-screensaver lock`, which needs xscreensaver. After
xscreensaver is removed, point the shortcut at logind instead. Edit the two `Exec=` lines
that say `xdg-screensaver, lock` in `~/.config/lxqt/globalkeyshortcuts.conf` to:

```
Exec=loginctl, lock-session
```

Then log out and back in so LXQt reloads the shortcuts.
