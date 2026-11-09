#!/usr/bin/env python3
"""A card covers every surface of the window, not only the parent's.

A window is not necessarily one buffer: a subsurface is a surface of the same
window, drawn in the parent's tree at an offset, and a toolkit puts video, a
toolbar or a client-side decoration there. A card built from the parent's buffer
alone would leave a hole exactly where the subsurface draws — at scale 1 the
comparison against the window catches it, and the magenta patch is checked
directly too, so a card that dropped it fails for the reason it should.

The window is `10101080` over a 16 px checker, and the subsurface is opaque
`ff00ff`: opaque colours match exactly on both renderers, so the patch can be
asserted, not merely bounded.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_W, WIN_H = 400, 300
START = (200, 150)

SUB_W, SUB_H = 120, 90
SUB_AT = (260, 180)
SUB_COLOR = (255, 0, 255)

WALLPAPER = "checker 16 00ff00 00a000"


def card_rect(width, height):
    return "%d %d %d %d" % (START[0], START[1], width, height)


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("border 0")
        compositor.ok("set_wallpaper %s" % WALLPAPER)
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --subsurface %dx%d@%d,%d:ff00ff"
                      % (CLIENT, WIN_W, WIN_H, SUB_W, SUB_H,
                         SUB_AT[0], SUB_AT[1]))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % START)

        window = compositor.dump("-")
        compositor.ok("card 1 %s" % card_rect(WIN_W, WIN_H))
        card = compositor.dump("-")
        compositor.ok("card 1 %s" % card_rect(WIN_W // 2, WIN_H // 2))
        half = compositor.dump("-")
        compositor.ok("card_clear")
        back = compositor.dump("-")

    # The subsurface is where it was asked to be, in the window and in its card
    # — this is the pixel a card built from one buffer would be missing
    sub_x = START[0] + SUB_AT[0] + SUB_W // 2
    sub_y = START[1] + SUB_AT[1] + SUB_H // 2
    check_pixel(window, sub_x, sub_y,
                "%s: the subsurface in the window" % renderer,
                want=SUB_COLOR)
    check_pixel(card, sub_x, sub_y,
                "%s: the subsurface in its card" % renderer,
                want=SUB_COLOR)

    # ... and the card as a whole is the window, byte for byte
    fx.check_equal(window, card,
                   "%s: a card of a window with a subsurface" % renderer)
    fx.check_differs(window, half,
                     "%s: half the size is a different picture" % renderer,
                     minimum=2000)
    fx.check_equal(window, back, "%s: the window comes back" % renderer)


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_subsurfaces: a card covers every surface of the window,"
          " on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_subsurfaces", main))
