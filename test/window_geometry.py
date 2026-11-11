#!/usr/bin/env python3
"""A window is its window geometry, not the buffer behind it.

A client says what its window is with `xdg_surface.set_window_geometry`, and the
box does not have to be the buffer: a client that draws its own title bar in a
subsurface above its buffer (foot's client-side decorations) declares a box
taller than the surface and starting above it, and a toolkit that puts a shadow
in its surface declares a box inset inside it. The compositor's frame — border,
shadow, blur — belongs around the box, and a point inside the box has to reach
the client's surface.

The window here is 200x150 of white with a 26 px title bar above it, declared as
the box `0,-26 200x176`, placed at (100,100):

     96 .. 100   border, above the title bar
    100 .. 126   the title bar (a subsurface, outside the surface)
    126 .. 276   the surface: the white window
    276 .. 280   border, below the window

A compositor that framed the buffer instead would draw the border at 96..100 and
250..254 — cutting through the window — and a click at the window's bottom edge
would land outside the surface and reach nobody.

The frame goes around everything the client paints, not only around the box: the
second window declares `20,20 160x110` inside its 200x150 surface — a window
inset in a surface that carries its own shadow, as GTK draws one — and the
border belongs outside the 200x150, where the client's shadow is not covering it
and its rounded corners have something to sit against. A frame around the box
would cut through the client's own painted edge.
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
AT = (100, 100)

FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
TITLE = (204, 204, 204)
RED = (255, 0, 0)

# The second window: a 160x110 box at (20,20) inside its 200x150 surface, at
# (500,100). Its frame reaches 20 px out on every side, so the border is at
# 476..480 and 680..684 across, and 76..80 and 230..234 down.
INSET_AT = (500, 100)
INSET = 20
INSET_BOX = (160, 110)
INSET_SURFACE = (200, 150)


def point(x, y):
    """A point in the window's own coordinates: (0,0) is the box's top-left."""
    return (AT[0] + x, AT[1] + y)


def pointer(compositor, p):
    """(window, on one of its surfaces) for a point in layout coordinates."""
    reply = compositor.channel.line("pointer %d %d" % p)
    # `OK pointer <id> surface <0|1>`
    parts = reply.split()
    try:
        return int(parts[2]), int(parts[4])
    except (IndexError, ValueError):
        raise fx.ScenarioError("the pointer command answered %r" % reply)


def expect_pointer(compositor, p, window, on_surface):
    got = pointer(compositor, p)
    if got != (window, on_surface):
        raise fx.ScenarioError(
            "the pointer at %d,%d is window %d surface %d, expected %d surface %d"
            % (p + got + (window, on_surface)))


def check_frame(frame):
    """The frame is around the box, title bar and all."""
    # The title bar is part of the window: inside the frame, above the surface
    check_pixel(frame, *point(WIN_W // 2, TITLE_H // 2), "the title bar",
                want=TITLE)
    check_pixel(frame, *point(WIN_W // 2, -2), "the border above the title bar",
                want=FOCUSED)
    # The surface's own bottom edge is not the window's: the box goes on for
    # another 26 px, so the border is below it
    check_pixel(frame, *point(WIN_W // 2, WIN_H - 20), "the window's content",
                want=WHITE)
    check_pixel(frame, *point(WIN_W // 2, WIN_H + TITLE_H + 2),
                "the bottom border", want=FOCUSED)
    check_pixel(frame, *point(WIN_W // 2, WIN_H + TITLE_H + 8),
                "below the window", want=BACKGROUND)


def check_inset_frame(frame):
    """The frame is outside the surface, and the box's edge is the client's."""
    left = INSET_AT[0] - INSET
    top = INSET_AT[1] - INSET
    # 4 px of border, right outside where the client's pixels stop
    check_pixel(frame, left - 2, top + INSET_SURFACE[1] // 2,
                "the frame outside the client's shadow", want=UNFOCUSED)
    check_pixel(frame, left + INSET_SURFACE[0] + 2, top + INSET_SURFACE[1] // 2,
                "the frame on the other side", want=UNFOCUSED)
    # And where a frame around the box would have been drawn, the client's own
    # pixels are still there: 20 px in from the surface, on the box's edge
    check_pixel(frame, left + INSET + INSET_BOX[0] + 2, top + INSET_SURFACE[1] // 2,
                "the box's edge, inside the client's surface", want=RED)
    check_pixel(frame, left + INSET + INSET_BOX[0] // 2, top + INSET_SURFACE[1] - 2,
                "the client's own shadow ring", want=RED)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff "
                      "--subsurface %dx%d@0,%d:%02x%02x%02x --geometry %d,%d,%dx%d"
                      % (CLIENT, WIN_W, WIN_H, WIN_W, TITLE_H, -TITLE_H,
                         TITLE[0], TITLE[1], TITLE[2], BOX[0], BOX[1],
                         BOX[2], BOX[3]))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % AT)

        # The other way round: a window inset inside a surface that carries a
        # shadow, the way a toolkit draws one
        compositor.ok("spawn_client %s --size %dx%d --color ff0000 "
                      "--geometry %d,%d,%dx%d"
                      % (CLIENT, INSET_SURFACE[0], INSET_SURFACE[1],
                         INSET, INSET, INSET_BOX[0], INSET_BOX[1]))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % INSET_AT)
        # The first window keeps the focus, so the two frame colours differ
        compositor.ok("focus 1")
        frame = compositor.dump("-")
        check_frame(frame)
        check_inset_frame(frame)

        # Every point inside the box that is over a surface reaches the client:
        # the title bar (a subsurface) and the bottom rows of the buffer, which
        # are 26 px into the box
        expect_pointer(compositor, point(WIN_W // 2, TITLE_H // 2), 1, 1)
        expect_pointer(compositor, point(WIN_W // 2, WIN_H + TITLE_H - 4), 1, 1)
        # The border is the window and no surface: a click focuses it, and the
        # client hears nothing about it
        expect_pointer(compositor, point(WIN_W // 2, -2), 1, 0)
        expect_pointer(compositor, point(WIN_W // 2, WIN_H + TITLE_H + 2), 1, 0)
        # And outside the window there is nothing at all
        expect_pointer(compositor, point(WIN_W // 2, WIN_H + TITLE_H + 8), 0, 0)

    print("window geometry: the frame follows the box, and the pointer with it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("window_geometry", main))
