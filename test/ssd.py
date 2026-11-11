#!/usr/bin/env python3
"""Server-side decorations: the client gives up its frame, and the border is the
only one left.

A client that draws its own title bar and border keeps them only while the
compositor agrees: with `xdg-decoration` the client asks, and the compositor
answers with the server side; with the obsolete KDE protocol a client that binds
it is never told a mode at all, and one that takes the server side for granted
(GTK) stops drawing its frame. Either way the window becomes exactly what the
client paints, so the border around it sits at the window's edge instead of
over a frame the client drew itself.

Three windows, all asked for with a 26 px title bar above the buffer (the box
`0,-26 200x176`, as foot draws its client-side decorations):

    window 1  200x150 at (100,100), xdg-decoration     → no title bar
    window 2  200x150 at (400,100), KDE protocol       → no title bar
    window 3  200x150 at (100,400), no decoration      → keeps its title bar

Window 3 is the control: it is the same client and the same frame, so a
compositor that answered nobody would leave three title bars and fail here.
Where window 1 has its content, a window that still had a frame would show the
title bar colour instead, and the box would be 26 px taller than the border
below it.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
TITLE_H = 26
BOX = (0, -TITLE_H, WIN_W, WIN_H + TITLE_H)
BORDER = 4

FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
TITLE = (204, 204, 204)

XDG_AT = (100, 100)
KDE_AT = (400, 100)
PLAIN_AT = (100, 400)


def frame(surface, at, decoration_flag):
    return ("spawn_client %s --size %dx%d --color ffffff "
            "--subsurface %dx%d@0,%d:%02x%02x%02x --geometry %d,%d,%dx%d %s"
            % (CLIENT, WIN_W, WIN_H, WIN_W, TITLE_H, -TITLE_H,
               TITLE[0], TITLE[1], TITLE[2], BOX[0], BOX[1], BOX[2], BOX[3],
               decoration_flag))


def check_server_side(frame_image, at, name):
    """The window is the buffer: content where a title bar used to be, and the
    border where the buffer's own edge is."""
    x = at[0] + WIN_W // 2
    check_pixel(frame_image, x, at[1] + 10,
                "the content of %s where its title bar was" % name, want=WHITE)
    # The client's box would start 26 px higher with a title bar of its own
    check_pixel(frame_image, x, at[1] - BORDER // 2,
                "the border above %s" % name, want=UNFOCUSED)
    check_pixel(frame_image, x, at[1] + WIN_H + BORDER // 2,
                "the border below %s" % name, want=UNFOCUSED)
    check_pixel(frame_image, x, at[1] + WIN_H + TITLE_H,
                "below %s" % name, want=BACKGROUND)


def check_client_side(frame_image, at, name):
    """The control: the same client, with nobody answering, keeps its frame."""
    x = at[0] + WIN_W // 2
    check_pixel(frame_image, x, at[1] + 10,
                "the title bar of %s" % name, want=TITLE)
    check_pixel(frame_image, x, at[1] + TITLE_H + 10,
                "the content of %s" % name, want=WHITE)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        # xdg-decoration: the client asks for the client side, the compositor
        # answers with the server side
        compositor.ok(frame(1, XDG_AT, "--decoration"))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % XDG_AT)

        # The KDE protocol: bound, and the client takes the server side as given
        compositor.ok(frame(2, KDE_AT, "--kde-decoration"))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % KDE_AT)

        # The control: the same window with nobody to answer it
        compositor.ok(frame(3, PLAIN_AT, ""))
        compositor.ok("wait_mapped 3")
        compositor.ok("move 3 %d %d" % PLAIN_AT)
        # The control keeps the focus, so the two frames differ in colour
        compositor.ok("focus 3")

        frame_image = compositor.dump("-")
        check_server_side(frame_image, XDG_AT, "the xdg-decoration window")
        check_server_side(frame_image, KDE_AT, "the KDE window")
        check_client_side(frame_image, PLAIN_AT, "the window nobody answered")

        # A window without its own frame ends where its content does: the point
        # just under the content is outside the window, not over a title bar
        reply = compositor.channel.line(
            "pointer %d %d" % (XDG_AT[0] + WIN_W // 2, XDG_AT[1] + WIN_H + 10))
        if reply.split()[2] != "0":
            raise fx.ScenarioError(
                "the point under the server-side window is %r, expected no "
                "window" % reply)

    print("ssd: a window that gives up its frame is the window, and the border "
          "is at its edge")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ssd", main))
