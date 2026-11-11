#!/usr/bin/env python3
"""alt+tab: swap with the window used before this one.

The focus order is a list, so "the window before this one" has an answer: the
second entry, and the head is the window in front. Pressing the key swaps the
two and nothing else moves — the layout is the tiling order's business, which a
focus change does not touch.

Three windows of three colours, tiled, the white one newest and in front:

    3 (white)  |  2 (blue)
    3 (white)  |  1 (red)

* `focus 1` — red is in front, the master column is still the white window;
* `key tab` — white comes back: it is the window used before red. A compositor
  that walked creation order instead would land on the blue one;
* `key tab` again — red again, because the swap moved it to the head of the
  order. The layout is the same white master in both dumps.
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

FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
WHITE = (255, 255, 255)

MASTER_CONTENT = (MASTER_W // 2, HEIGHT // 2)
MASTER_BORDER = (1, 1)
# The border of the window in the bottom half of the stack, and the one above it
BOTTOM_BORDER = (MASTER_W + 1, STACK_H + 10)
TOP_BORDER = (MASTER_W + 1, STACK_H // 2)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        for color in ("ff0000", "0000ff", "ffffff"):
            compositor.ok("spawn_client %s --size %dx%d --color %s"
                          % (CLIENT, WIN_W, WIN_H, color))
        for i in (1, 2, 3):
            compositor.ok("wait_mapped %d" % i)
        compositor.ok("layout tile")

        compositor.ok("focus 1")
        red = compositor.dump("-")
        check_pixel(red, BOTTOM_BORDER[0], BOTTOM_BORDER[1],
                    "the focused window's border", want=FOCUSED)
        check_pixel(red, MASTER_BORDER[0], MASTER_BORDER[1],
                    "the master's border while another window has the focus",
                    want=UNFOCUSED)

        # The window used before red: white, the newest one
        compositor.ok("key tab")
        white = compositor.dump("-")
        check_pixel(white, MASTER_BORDER[0], MASTER_BORDER[1],
                    "the border of the window the swap went to", want=FOCUSED)
        check_pixel(white, BOTTOM_BORDER[0], BOTTOM_BORDER[1],
                    "the border the swap left behind", want=UNFOCUSED)
        check_pixel(white, TOP_BORDER[0], TOP_BORDER[1],
                    "the blue window's border", want=UNFOCUSED)
        check_pixel(white, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content after the swap", want=WHITE)

        # And back: the swap left red at the head of the order
        compositor.ok("key tab")
        back = compositor.dump("-")
        check_pixel(back, BOTTOM_BORDER[0], BOTTOM_BORDER[1],
                    "the border after the second swap", want=FOCUSED)
        check_pixel(back, MASTER_BORDER[0], MASTER_BORDER[1],
                    "the master's border after the second swap", want=UNFOCUSED)
        check_pixel(back, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content after the second swap", want=WHITE)

    print("focus swap: the key goes to the window used before this one")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus_swap", main))
