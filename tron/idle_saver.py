#!/usr/bin/env python3
"""Starts the Tron screensaver after the desktop has been idle, and stops it on any input.

Run it at login (see tron/README or the autostart entry). Idle time comes from the X
screensaver extension (libXss), so no extra packages are needed.

  idle_saver.py [--idle-seconds N]     (default 300)
"""
import argparse
import ctypes
import os
import signal
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
LAUNCHER = os.path.join(HERE, "screensaver.sh")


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


def stop(child):
    if child and child.poll() is None:
        try:
            os.killpg(child.pid, signal.SIGTERM)   # the launcher restores the desktop on TERM
            child.wait(timeout=10)
        except (ProcessLookupError, subprocess.TimeoutExpired):
            pass


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--idle-seconds", type=float, default=300)
    args = ap.parse_args()
    threshold_ms = args.idle_seconds * 1000

    xss, dpy, root, info = open_display()
    child = None
    try:
        while True:
            idle = idle_ms(xss, dpy, root, info)
            running = child is not None and child.poll() is None
            if running and idle < 1000:          # any input: stop the saver
                stop(child)
                child = None
            elif not running and idle >= threshold_ms:
                child = subprocess.Popen([LAUNCHER], start_new_session=True)
            time.sleep(1.0 if not running else 0.5)
    finally:
        stop(child)


if __name__ == "__main__":
    main()
