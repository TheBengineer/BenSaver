#!/usr/bin/env python3
"""Minimize or restore windows of one application by WM_CLASS, for the Tron screensaver launcher.

  iconify.py hide CLASSNAME  -> minimizes matching windows, prints their ids
  iconify.py show ID...      -> restores the given window ids

Uses the ICCCM WM_CHANGE_STATE request, so the window manager does the work.
"""
import ctypes
import sys

X = ctypes.CDLL("libX11.so.6")
X.XOpenDisplay.restype = ctypes.c_void_p
X.XOpenDisplay.argtypes = [ctypes.c_char_p]
X.XInternAtom.restype = ctypes.c_ulong
X.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
X.XQueryTree.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong),
                         ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.POINTER(ctypes.c_ulong)),
                         ctypes.POINTER(ctypes.c_uint)]
X.XGetClassHint.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_void_p]
X.XFree.argtypes = [ctypes.c_void_p]
X.XDefaultRootWindow.restype = ctypes.c_ulong
X.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
X.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
X.XFlush.argtypes = [ctypes.c_void_p]


class ClientMessage(ctypes.Structure):
    _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("window", ctypes.c_ulong),
                ("message_type", ctypes.c_ulong), ("format", ctypes.c_int),
                ("data", ctypes.c_long * 5), ("pad", ctypes.c_long * 12)]


class XClassHint(ctypes.Structure):
    _fields_ = [("res_name", ctypes.c_void_p), ("res_class", ctypes.c_void_p)]


CLIENT_MESSAGE = 33
SUBSTRUCTURE_REDIRECT = 1 << 20
SUBSTRUCTURE_NOTIFY = 1 << 19
ICONIC_STATE, NORMAL_STATE = 3, 1


def change_state(dpy, win, state):
    ev = ClientMessage()
    ev.type = CLIENT_MESSAGE
    ev.window = win
    ev.message_type = X.XInternAtom(dpy, b"WM_CHANGE_STATE", 0)
    ev.format = 32
    ev.data[0] = state
    root = X.XDefaultRootWindow(ctypes.c_void_p(dpy))
    X.XSendEvent(ctypes.c_void_p(dpy), root, 0, SUBSTRUCTURE_REDIRECT | SUBSTRUCTURE_NOTIFY,
                 ctypes.byref(ev))
    X.XFlush(ctypes.c_void_p(dpy))


def find_by_class(dpy, name):
    """Client windows (direct children of the root or of a frame) whose WM_CLASS matches."""
    found = []
    root = X.XDefaultRootWindow(ctypes.c_void_p(dpy))
    stack = [root]
    while stack:
        w = stack.pop()
        r, p = ctypes.c_ulong(), ctypes.c_ulong()
        kids = ctypes.POINTER(ctypes.c_ulong)()
        n = ctypes.c_uint()
        if not X.XQueryTree(ctypes.c_void_p(dpy), w, ctypes.byref(r), ctypes.byref(p),
                            ctypes.byref(kids), ctypes.byref(n)):
            continue
        children = [kids[i] for i in range(n.value)]
        if kids:
            X.XFree(ctypes.cast(kids, ctypes.c_void_p))
        for c in children:
            hint = XClassHint()
            if X.XGetClassHint(ctypes.c_void_p(dpy), c, ctypes.byref(hint)):
                cls = ctypes.string_at(hint.res_class).decode() if hint.res_class else ""
                if name.lower() in cls.lower() and c not in found:
                    found.append(c)
                if hint.res_name:
                    X.XFree(hint.res_name)
                if hint.res_class:
                    X.XFree(hint.res_class)
            stack.append(c)
    return found


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    dpy = X.XOpenDisplay(None)
    if not dpy:
        sys.exit("iconify: cannot open display")
    if sys.argv[1] == "hide":
        for w in find_by_class(dpy, sys.argv[2]):
            change_state(dpy, w, ICONIC_STATE)
            print(w)
    elif sys.argv[1] == "show":
        for arg in sys.argv[2:]:
            change_state(dpy, int(arg, 0), NORMAL_STATE)
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
