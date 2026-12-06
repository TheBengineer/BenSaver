# Tron spider web

A raylib screensaver: vector-line spiders weave a hanging web of threads under a glowing grid.
Threads grow from the top, branch and merge through dragged strands, and sag under a
mass-spring fabric simulation. Green energy gathers in bigger, linked threads and feeds the
spiders. A 10-minute cycle fades to black and starts a new web.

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
./tron_web                        # fullscreen, 3 spiders
./tron_web --windowed             # a window instead
./tron_web --spiders 12 --seed 7 --hud
```

Flags:

| Flag | Meaning |
| --- | --- |
| `--windowed` | open a window instead of fullscreen |
| `--size WxH` | window size, with `--windowed` (default 1280x720) |
| `--spiders N` | number of spiders (default 3, max 20) |
| `--seed N` | random seed, for a repeatable web |
| `--hud` | show node, thread and spider counts |
| `--seconds N` | exit after N seconds |
| `--shot FILE` | save one frame to FILE and exit (testing) |

Fullscreen is borderless at the desktop size. The frame rate is capped at 30 FPS.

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

- `tron_web.c`: the simulation and drawing (one file, raylib only)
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
