# BenSaver

A standalone fullscreen screensaver for Linux that visualizes your machine at work:

- **pipeline**: packets fly between nodes; flow rate follows network throughput.
- **cores**: one bar per CPU core, with sparks off busy cores.
- **swarm**: one particle per running process; size follows memory, jitter follows CPU.

Scenes cycle every 45 seconds. Any key, click, or real mouse movement exits.

## Setup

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

The app is a plain program, so hook it into whatever idle mechanism your desktop uses:

- **xscreensaver (X11):** add the command to the `programs:` list in `~/.xscreensaver`
  (e.g. `/home/you/projects/BenSaver/run.sh`), then run `xscreensaver-demo`.
  xscreensaver runs it as an external program; it does not embed the window, so it may
  appear over the lock screen's usual place. Test it before relying on it.
- **Wayland / GNOME / Ubuntu default:** the stock screen blank cannot run custom
  programs. Use `swayidle` (wlroots compositors) or a cron-like idle watcher to launch
  `run.sh` after N minutes.

Standalone is the simplest path and works the same on X11 and Wayland; xscreensaver
integration is optional.

## Tron spider web (C, raylib)

`tron/tron_web.c` is a separate C build: vector-line spiders that weave a hanging web
under a glowing grid, with branching and merging threads and a mass-spring fabric sim.

Requires raylib (5.x or later). If you build raylib from source, install it to a prefix
and point the Makefile at it with `RAYLIB=/path/to/prefix`.

```bash
cd tron
make
./tron_web                       # fullscreen, 3 spiders by default
./tron_web --spiders 12 --seed 7 --hud
```

Fullscreen (borderless, at desktop size) is the default. Flags: `--windowed`, `--size WxH` (with `--windowed`), `--seed N`, `--spiders N`, `--hud`, `--seconds N`, `--shot FILE`.
