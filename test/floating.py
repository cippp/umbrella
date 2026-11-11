#!/usr/bin/env python3
"""Super+f: a window leaves the layout, and the layout closes up.

A floating window is not a tile: `arrange()` skips it, so the windows that are
still in the layout take the space it had, and the floating one keeps the
geometry it was given — dwl's togglefloating() does the same, and a floating
window that wants another size is a window that gets resized. Pressing the key
again puts it back where the layout has room for it.

Three windows of three colours, tiled: the white one is newest, so it is the
master and has the focus.

    3 (white)  |  2 (blue)          float 3   →   the master column is the blue
    3 (white)  |  1 (red)                       one now, the stack is red, and
                                                the white window floats over
                                                the master column where it was

The check that can fail is the blue one: it is in the stack's top row before the
key and the master column after it, and a compositor that arranges floating
windows like any other leaves it exactly where it was.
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
BORDER = 4
MASTER_W = int(WIDTH * 0.55)
STACK_H = HEIGHT // 2

BACKGROUND = (0, 255, 0)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
WHITE = (255, 255, 255)

MASTER_CONTENT = (MASTER_W // 2, HEIGHT // 2)
STACK_TOP_CONTENT = (MASTER_W + (WIDTH - MASTER_W) // 2, STACK_H // 2)
STACK_TOP_BORDER = (MASTER_W + 1, STACK_H // 2)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        for color in ("ff0000", "0000ff", "ffffff"):
            compositor.ok("spawn_client %s --size %dx%d --color %s"
                          % (CLIENT, WIN_W, WIN_H, color))
        for i in (1, 2, 3):
            compositor.ok("wait_mapped %d" % i)
        compositor.ok("layout tile")

        tiled = compositor.dump("-")
        check_pixel(tiled, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content", want=WHITE)
        check_pixel(tiled, STACK_TOP_CONTENT[0], STACK_TOP_CONTENT[1],
                    "the top of the stack", want=BLUE)

        # The focused window leaves the layout: it stays where it is, over the
        # column it had, and the two tiles below close up
        compositor.ok("key f")
        floated = compositor.dump("-")
        check_pixel(floated, STACK_TOP_CONTENT[0], STACK_TOP_CONTENT[1],
                    "the top of the stack after the float", want=RED)
        check_pixel(floated, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the floating window, over the master column", want=WHITE)
        check_pixel(floated, 1, 1, "the floating window's border", want=FOCUSED)

        # And back: the blue one is the top of the stack again
        compositor.ok("key f")
        again = compositor.dump("-")
        check_pixel(again, STACK_TOP_CONTENT[0], STACK_TOP_CONTENT[1],
                    "the top of the stack after the float was turned off",
                    want=BLUE)
        check_pixel(again, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content again", want=WHITE)
        check_pixel(again, STACK_TOP_BORDER[0], STACK_TOP_BORDER[1],
                    "the blue window's border", want=UNFOCUSED)

    print("floating: the window leaves the layout, and the tiles close up")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("floating", main))
