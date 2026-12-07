# BenSaver

A standalone fullscreen screensaver for Linux that visualizes your machine at work:

- **pipeline**: packets fly between nodes; flow rate follows network throughput.
- **cores**: one bar per CPU core, with sparks off busy cores.
- **swarm**: one particle per running process; size follows memory, jitter follows CPU.

Scenes cycle every 45 seconds. Any key, click, or real mouse movement exits.

## Setup

```bash
./install.sh --python     # builds the Tron screensaver and sets up the Python one
```

Or set up only the Python app by hand:

```bash
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt
```

## Run

```bash
./run.sh                      # fullscreen, cycling scenes
./run.sh --scene swarm        # one scene only
./run.sh --windowed --size 1280x720   # test in a window
```

## Triggering it on idle

The app is a plain program, so hook it into whatever idle mechanism your desktop uses.
Wayland compositors such as wlroots can use `swayidle`. On X11, the Tron screensaver has
its own idle trigger (see [tron/README.md](tron/README.md)); xscreensaver is not used, since
it blacked the screen over the Tron window.

## Tron scenes (C, raylib)

A separate raylib program with several scenes: Tron spiders weaving a glowing web, a Turing
machine with its state graph, and genetic life on a pixel grid. See [tron/README.md](tron/README.md);
the scene plans are in [docs/scenes](docs/scenes).

```bash
./install.sh      # builds tron/tron_web and starts it after 5 minutes idle
```
