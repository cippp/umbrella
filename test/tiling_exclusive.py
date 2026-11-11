#!/usr/bin/env python3
"""A panel's exclusive zone is space the tiling does not use.

A layer surface that asks for an exclusive zone is telling the compositor to keep
other surfaces out of it, and `arrange_layers()` already computes the usable area
that the scene configures layer surfaces inside. The windows are placed from the
same box: without it, a tiled window starts at the output's top edge and the
panel is drawn over its title bar.

Two windows tiled, then a 800x40 panel on the top layer that reserves 40 px:

    +-------------------------------+  the panel, y 0..39
    |  master 440x560  |  stack 360  |  the windows, y 40..599
    +-------------------------------+  x 0..799, split at 440

The numbers are the layout's with the usable height: the master column is 55% of
the width as before, the rows are half of 560. A compositor that tiled into the
whole output puts the master's border at y=0, where the panel is, and fails here.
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
PANEL_H = 40
MASTER_W = int(WIDTH * 0.55)
USABLE_H = HEIGHT - PANEL_H
STACK_H = USABLE_H // 2

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
PANEL = (255, 0, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        for _ in range(2):
            compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                          % (CLIENT, WIN_W, WIN_H))
        for i in (1, 2):
            compositor.ok("wait_mapped %d" % i)
        compositor.ok("layout tile")

        before = compositor.dump("-")
        # Without a panel the windows start at the top of the output
        check_pixel(before, 1, 1, "the master's border with no panel",
                    want=FOCUSED)

        # The panel asks for the top 40 px
        compositor.ok("spawn_client %s --layer-shell --layer top --anchor top "
                      "--size %dx%d --exclusive %d --color ff00ff"
                      % (CLIENT, WIDTH, PANEL_H, PANEL_H))
        compositor.ok("wait_mapped 3")
        # The layer surface's first commit is what reserves the space; the
        # layout is arranged from there, and each window acks its configure
        compositor.ok("settle")

        after = compositor.dump("-")
        # The panel is drawn where it asked to be, and nothing else is: the
        # master's border starts under it
        check_pixel(after, WIDTH // 2, PANEL_H // 2, "the panel", want=PANEL)
        check_pixel(after, 1, PANEL_H - 1, "the panel's last row", want=PANEL)
        check_pixel(after, 1, PANEL_H, "the master's top border under the panel",
                    want=FOCUSED)
        check_pixel(after, MASTER_W // 2, PANEL_H + BORDER + 4,
                    "the master's content under the panel", want=WHITE)
        check_pixel(after, MASTER_W // 2, HEIGHT // 2, "the master's content",
                    want=WHITE)

        # The rows are half of what is left, not half of the output: the first
        # stacked window's bottom border is at 40 + 280, not at 300
        check_pixel(after, MASTER_W + 1, PANEL_H + STACK_H - 1,
                    "the first stacked window's bottom border", want=UNFOCUSED)
        check_pixel(after, MASTER_W + 1, PANEL_H + STACK_H,
                    "the second stacked window's top border", want=UNFOCUSED)
        check_pixel(after, MASTER_W + 1, HEIGHT - 1,
                    "the last row's bottom border", want=UNFOCUSED)
        check_pixel(after, MASTER_W + (WIDTH - MASTER_W) // 2, HEIGHT - 1 - BORDER,
                    "the last row's content", want=WHITE)

    print("tiling exclusive: a panel's reserved space is not tiled under")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tiling_exclusive", main))
