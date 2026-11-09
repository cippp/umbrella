#!/usr/bin/env python3
"""A card cut to a part of itself shows only that part, and nothing sticks.

The overview cuts a snapshot to the output and a card to the region that is
still on screen, so the scene's clip has to do three things at once: draw only
inside the region, damage what the clip takes away (a card drawn whole and then
clipped must not keep its old shape), and come back exactly when it is removed.

The window is opaque `101010` over a solid `00ff00` wallpaper, so the card, the
background and the cut are asserted exactly on both renderers: a remnant cannot
hide inside a tolerance.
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
AT = (100, 100)

WINDOW = (0x10, 0x10, 0x10)
BACKGROUND = (0, 255, 0)

# The part of the card that stays, in the card's own coordinates: a quarter of
# its top-left. In scene coordinates it is (200, 100) 100x100.
CLIP = (100, 0, 100, 100)
INSIDE = (AT[0] + 150, AT[1] + 50)
CUT_AWAY = (AT[0] + 300, AT[1] + 250)


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("border 0")
        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("spawn_client %s --size %dx%d --color 101010"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % AT)
        compositor.ok("card 1 %d %d %d %d" % (AT[0], AT[1], WIN_W, WIN_H))

        whole = compositor.dump("-")
        compositor.ok("card_clip %d %d %d %d" % CLIP)
        clipped = compositor.dump("-")
        compositor.ok("card_clip off")
        back = compositor.dump("-")

    check_pixel(whole, INSIDE[0], INSIDE[1],
                "%s: the whole card" % renderer, want=WINDOW)

    # The clip draws what it keeps...
    check_pixel(clipped, INSIDE[0], INSIDE[1],
                "%s: the card inside the clip" % renderer, want=WINDOW)
    # ...and what it cuts away is background again: the card was drawn whole
    # before the clip, so this is the clip's own damage
    check_pixel(clipped, CUT_AWAY[0], CUT_AWAY[1],
                "%s: the cut-away part" % renderer, want=BACKGROUND)

    fx.check_differs(whole, clipped, "%s: the clip changed the picture" % renderer,
                     minimum=2000)

    # Removing the clip is the same picture as never clipping: nothing of the
    # clipped shape survived
    fx.check_equal(whole, back, "%s: the clip removed" % renderer)


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_clip: a clipped card draws and damages only its clip, on both "
          "renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_clip", main))
