#!/usr/bin/env python3
"""`layout tile`: three windows, one geometry, asserted on pixels.

The point of the command is that the arrangement is a function from (clients,
outputs) to geometry, so the scenario can say what the geometry has to be
instead of watching where windows happen to fall. Three 200x150 windows, then
`layout tile`, and the layout's own answer: the newest takes the master column
— dwl's default mfact, 55% of the width — and the other two split the right
column, the last one taking the remainder so the stack ends at the output's
edge.

    800x600 output
    +---------------------+----------------+
    |                     |  window 2      |  440x300
    |  window 3 (master)  +----------------+
    |  440x600            |  window 1      |  440,300 360x300
    +---------------------+----------------+

The reply to `layout` is the last configure acked, so the dump after it is the
geometry that was asked for and not the one before the resize. The control is
the windows' old size: they were spawned 200x150 and cascaded 40 px apart, so a
compositor that answered OK without arranging leaves nothing at (220,300) and
fails on the first pixel check.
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
# The master column is the layout's, not the scenario's: 55% of 800, rounded down
MASTER_W = int(WIDTH * 0.55)
STACK_W = WIDTH - MASTER_W
STACK_H = HEIGHT // 2

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)


def spawn(compositor):
    for _ in range(3):
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
    for i in (1, 2, 3):
        compositor.ok("wait_mapped %d" % i)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        spawn(compositor)

        # Newest first: this is the master, and the last window to map has the
        # focus, so the two colours differ
        compositor.ok("layout tile")

        frame = compositor.dump("-")

        def at(x, y, name, want):
            check_pixel(frame, x, y, name, want=want)

        master_x = MASTER_W // 2
        stack_x = MASTER_W + STACK_W // 2

        # The master: the whole height on the left, and the focus
        at(1, 1, "the master's top border", FOCUSED)
        at(master_x, HEIGHT // 2, "the master's content", WHITE)
        at(MASTER_W - 1, HEIGHT // 2, "the master's right border", FOCUSED)
        at(1, HEIGHT - 1, "the master's bottom border", FOCUSED)

        # The stack: equal rows on the right, one above the other
        at(MASTER_W + 1, STACK_H // 2, "the first stacked window's left border",
           UNFOCUSED)
        at(stack_x, STACK_H // 2, "the first stacked window's content", WHITE)
        at(stack_x, STACK_H - 1, "the first stacked window's bottom border",
           UNFOCUSED)
        at(stack_x, STACK_H, "the second stacked window's top border",
           UNFOCUSED)
        at(stack_x, STACK_H + STACK_H // 2, "the second stacked window's content",
           WHITE)
        at(stack_x, HEIGHT - 1, "the last row's bottom border", UNFOCUSED)

        # The stacks end at the output's edge: nothing of the old cascade is
        # left over the background
        at(WIDTH - 1, 0, "the stack's top right corner", UNFOCUSED)

        # The window under a point only the master covers is the master: the
        # cascade put all three in the top left corner, 200x150 each
        reply = compositor.channel.line("pointer %d %d" % (master_x, HEIGHT // 2))
        parts = reply.split()
        if parts[2] != "3":
            raise fx.ScenarioError(
                "the point in the master column is %r, expected window 3"
                % reply)

    print("tiling: one master on the left, the rest stacked on the right")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tiling", main))
