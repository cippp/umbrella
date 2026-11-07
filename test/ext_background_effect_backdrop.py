#!/usr/bin/env python3
"""ext-background-effect-v1: what the client asked for is a *backdrop* effect.

The region says where, not what: the blur is of whatever is behind the surface,
so changing the wallpaper under a window that asked for an effect has to change
what the client shows through itself. That is the difference between an effect
and a decoration: a node that froze the picture, or a plate of a fixed colour,
would pass a "something is drawn there" check and fail this one.

The window keeps the same region across both captures, so the only thing that
changes is the backdrop: green checkerboard, then the blue one. Inside the region
the picture has to stay flat (a blur, not cells) and its colour has to follow.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_differs, check_region_stats

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 640, 400
WIN_W, WIN_H = 200, 150
WIN_X, WIN_Y = 120, 80
REGION = (20, 20, 100, 60)

IN_REGION = (WIN_X + REGION[0] + 10, WIN_Y + REGION[1] + 10, 80, 40)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --blur-region %d,%d,%d,%d"
                      % ((CLIENT, WIN_W, WIN_H) + REGION))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        green = compositor.dump("-")

        compositor.ok("set_wallpaper checker 16 0000ff ffffff")
        blue = compositor.dump("-")

    # The green backdrop, melted: the green channel is the one that stands out,
    # and the area is flat (Vulkan composites in linear light and the mean lands
    # higher: 184 against GLES2's 142)
    check_region_stats(green, IN_REGION, "the region over the green wallpaper",
                       mean_min=[40, 100, 40], mean_max=[170, 220, 170],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    # ...then the blue one, the same shape of numbers with the channels swapped
    check_region_stats(blue, IN_REGION, "the region over the blue wallpaper",
                       mean_min=[40, 40, 100], mean_max=[170, 170, 220],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    check_region_differs(green, blue, IN_REGION,
                         "the region after the wallpaper changed",
                         minimum=20.0)

    print("ext_background_effect_backdrop: the region followed the backdrop")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_backdrop", main))
