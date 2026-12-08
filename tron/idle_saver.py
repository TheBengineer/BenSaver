#!/usr/bin/env python3
"""Starts the Tron screensaver after the desktop has been idle, and stops it on any input.

Run it at login (see tron/README or the autostart entry). Idle time comes from the X
screensaver extension (libXss), so no extra packages are needed.

While audio is playing (a video, music), the saver stays off: it checks PulseAudio/PipeWire
for sound streams that are not corked (paused), skipping the apps in --ignore-app.

  idle_saver.py [--idle-seconds N] [--ignore-app NAME ...]     (default 300)
"""
import argparse
import ctypes
import os
import re
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LAUNCHER = os.path.join(HERE, "screensaver.sh")
LOG_FILE = os.path.join(os.path.expanduser("~"), ".cache", "bensaver", "idle_saver.log")

# Apps that play sound without the user watching anything. Override with --ignore-app.
DEFAULT_IGNORE = ["Claude", "ALSA plug-in [onair]"]
MEDIA_CHECK_SECONDS = 5.0


class XScreenSaverInfo(ctypes.Structure):
    _fields_ = [("window", ctypes.c_ulong), ("state", ctypes.c_int), ("kind", ctypes.c_int),
                ("til_or_since", ctypes.c_ulong), ("idle", ctypes.c_ulong),
                ("event_mask", ctypes.c_ulong)]


def open_display():
    x11 = ctypes.CDLL("libX11.so.6")
    xss = ctypes.CDLL("libXss.so.1")
    x11.XOpenDisplay.restype = ctypes.c_void_p
    x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
    x11.XDefaultRootWindow.restype = ctypes.c_ulong
    x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
    xss.XScreenSaverAllocInfo.restype = ctypes.POINTER(XScreenSaverInfo)
    xss.XScreenSaverQueryInfo.argtypes = [ctypes.c_void_p, ctypes.c_ulong,
                                          ctypes.POINTER(XScreenSaverInfo)]
    dpy = x11.XOpenDisplay(None)
    if not dpy:
        sys.exit("idle_saver: cannot open the X display")
    root = x11.XDefaultRootWindow(ctypes.c_void_p(dpy))
    info = xss.XScreenSaverAllocInfo()
    return xss, dpy, root, info


def idle_ms(xss, dpy, root, info):
    if not xss.XScreenSaverQueryInfo(ctypes.c_void_p(dpy), root, info):
        return 0
    return info.contents.idle


def log(msg):
    """Append a timestamped line to LOG_FILE. Logging never stops the saver."""
    try:
        os.makedirs(os.path.dirname(LOG_FILE), exist_ok=True)
        with open(LOG_FILE, "a") as f:
            f.write(time.strftime("%Y-%m-%d %H:%M:%S ") + msg + "\n")
    except OSError:
        pass


def media_playing(ignore):
    """Name of the first app, other than the ignored ones, with an uncorked (playing) audio
    stream; None if there is none."""
    try:
        out = subprocess.run(["pactl", "list", "sink-inputs"], capture_output=True,
                             text=True, timeout=3).stdout
    except (OSError, subprocess.SubprocessError):
        return None                       # no pactl: nothing to check, idle rules apply
    for block in out.split("Sink Input #")[1:]:
        if "Corked: no" not in block:
            continue
        m = re.search(r'application\.name = "(.*)"', block)
        app = m.group(1) if m else ""
        if app not in ignore:
            return app or "unnamed stream"
    return None


def stop(child, reason=""):
    if child and child.poll() is None:
        try:
            os.killpg(child.pid, signal.SIGTERM)   # the launcher restores the desktop on TERM
            child.wait(timeout=10)
        except (ProcessLookupError, subprocess.TimeoutExpired):
            pass
        if reason:
            log(f"saver stopped: {reason}")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idle-seconds", type=float, default=300)
    ap.add_argument("--ignore-app", action="append", default=None, metavar="NAME",
                    help="audio app to ignore when checking for playback (repeatable)")
    args = ap.parse_args()
    threshold_ms = args.idle_seconds * 1000
    ignore = args.ignore_app if args.ignore_app is not None else DEFAULT_IGNORE

    xss, dpy, root, info = open_display()
    child = None
    media = None
    media_checked = 0.0
    log(f"idle_saver started (threshold {args.idle_seconds:.0f}s, ignoring {ignore})")
    try:
        while True:
            idle = idle_ms(xss, dpy, root, info)
            running = child is not None and child.poll() is None
            now = time.monotonic()
            if child is not None and not running:
                log(f"saver exited on its own (exit code {child.returncode}, idle {idle // 1000}s)")
                child = None
            if now - media_checked >= MEDIA_CHECK_SECONDS:
                media = media_playing(ignore)
                media_checked = now
            if running and idle < 1000:          # any input: stop the saver
                stop(child, f"input detected (idle reset to {idle} ms)")
                child = None
            elif running and media:              # a video or song started: stop the saver
                stop(child, f"audio playing from '{media}'")
                child = None
            elif not running and idle >= threshold_ms and not media:
                child = subprocess.Popen([LAUNCHER], start_new_session=True)
                log(f"saver started (idle {idle // 1000}s)")
            time.sleep(1.0 if not running else 0.5)
    finally:
        stop(child, "idle_saver exiting")


if __name__ == "__main__":
    main()
