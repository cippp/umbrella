#!/usr/bin/env python3
"""ext-background-effect-v1: a region larger than the surface is cut at the
surface.

A client may ask for a rectangle that runs past its own surface, and the
protocol says the compositor clips it: the effect belongs to the surface, and a
node that spilled outside it would blur the wallpaper next to the window - a
halo of somebody else's backdrop. wlroots clips the region at commit, so what
this scenario watches is the compositor's use of it: with a region much bigger
than the window, everything inside the window is smoothed and nothing outside it
moves.

The wallpaper is captured before the window exists, and the strip next to the
window is compared with that capture byte for byte: a blur that leaked out would
have to change the checkerboard there.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_stats, check_region_within

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 640, 400
WIN_W, WIN_H = 200, 150
WIN_X, WIN_Y = 200, 120
# Deliberately far outside the surface on every side: -40,-40 with a width and a
# height that reach past the window's bottom-right corner
REGION = (-40, -40, 400, 400)

INSIDE = (WIN_X + 30, WIN_Y + 30, 120, 80)
# Left of the window, outside its border: wallpaper and nothing else
OUTSIDE = (WIN_X - 70, WIN_Y + 20, 50, 60)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        wallpaper = compositor.dump("-")

        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --blur-region %d,%d,%d,%d"
                      % ((CLIENT, WIN_W, WIN_H) + REGION))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        window = compositor.dump("-")

    # The region reaches the whole surface, so the whole window is smoothed
    check_region_stats(window, INSIDE, "the window under an oversized region",
                       mean_min=[40, 100, 40], mean_max=[170, 220, 170],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    # ...and the wallpaper next to it is the one that was there before the window,
    # still in full contrast
    check_region_within(window, wallpaper, OUTSIDE,
                        "the wallpaper next to the window",
                        mae=0.0, max_delta=0)

    print("ext_background_effect_clip: an oversized region was cut at the surface")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_clip", main))
