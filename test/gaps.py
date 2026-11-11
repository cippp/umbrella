#!/usr/bin/env python3
"""`gaps`: the space the layout leaves between two tiles.

dwl's tile() keeps `gaps` between the master column and the stack and between
two stacked rows, and takes it out of the tile it is next to, not out of the
output: the master is narrower by one gap and the stack still ends at the
output's edge. `gaps 0` is the layout with no space at all, which is what the
other tiling scenarios assert.

Two windows tiled, 800x600, master 55% of the width:

    gaps 0    master 0..439        | stack 440..799        (their borders meet)
    gaps 8    master 0..431, gap 432..439, stack 440..799

A single window has no gap — there is no second tile to put one against.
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
GAPS = 8
MASTER_W = int(WIDTH * 0.55)

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)

# In the gap the layout leaves, and the borders on either side of it
IN_GAP = (MASTER_W - 1, HEIGHT // 2)
MASTER_RIGHT_BORDER = (MASTER_W - GAPS - 1, HEIGHT // 2)
STACK_LEFT_BORDER = (MASTER_W + 1, HEIGHT // 2)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        for _ in range(2):
            compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                          % (CLIENT, WIN_W, WIN_H))
        for i in (1, 2):
            compositor.ok("wait_mapped %d" % i)
        compositor.ok("layout tile")

        # No gap: the master's right border is where the stack begins
        tiled = compositor.dump("-")
        check_pixel(tiled, MASTER_W - 1, HEIGHT // 2,
                    "the master's right border with no gap", want=FOCUSED)

        compositor.ok("gaps %d" % GAPS)
        spaced = compositor.dump("-")
        check_pixel(spaced, IN_GAP[0], IN_GAP[1],
                    "the gap between the columns", want=BACKGROUND)
        check_pixel(spaced, MASTER_RIGHT_BORDER[0], MASTER_RIGHT_BORDER[1],
                    "the master's right border", want=FOCUSED)
        check_pixel(spaced, STACK_LEFT_BORDER[0], STACK_LEFT_BORDER[1],
                    "the stack's left border", want=UNFOCUSED)
        check_pixel(spaced, MASTER_W // 2, HEIGHT // 2, "the master's content",
                    want=WHITE)
        # The stack still ends at the output's edge: the gap came out of the
        # master column, not out of the output
        check_pixel(spaced, WIDTH - 1, HEIGHT // 2,
                    "the stack's last column", want=UNFOCUSED)

        # And back: the layout with no space is the one the other scenarios see
        compositor.ok("gaps 0")
        back = compositor.dump("-")
        check_pixel(back, MASTER_W - 1, HEIGHT // 2,
                    "the master's right border after the gap was removed",
                    want=FOCUSED)

    print("gaps: the layout's space is a step, and 0 is the layout without one")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("gaps", main))
