#!/usr/bin/env python3
"""ext-background-effect-v1: the blur is only where the client asked for it.

A window asks the compositor to blur the backdrop of one rectangle of its own
surface, and the two things a region can get wrong are both visible in one
capture:

- the region is ignored and the whole window is blurred, or the region is empty
  and nothing is blurred: the area the client marked is then not a blur of the
  wallpaper;
- the node is the whole window (or bigger) although the region is a corner of
  it: that shows as smoothing *outside* the region, where the client asked for
  the wallpaper as it is.

So the same window is captured twice, once with the effect on and once with the
blur turned off (`set_effects blur 0`), and the two pictures are compared in the
two areas: inside the region they differ, because a blur is not the checkerboard,
and outside it they are the same picture to the last byte, because the effect was
never supposed to reach there.

The client is `test-toplevel --blur-region X,Y,W,H`, in surface-local
coordinates as the protocol wants them (the compositor clips the region to the
surface too, but that is tested by `ext_background_effect_clip.py`).
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import (check_region_differs, check_region_stats,
                        check_region_within)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 640, 400
WIN_W, WIN_H = 200, 150
WIN_X, WIN_Y = 120, 80

# The rectangle the window asks for, in its own coordinates, and the part of the
# window it leaves alone
REGION = (20, 20, 100, 60)
# Screen rectangles: the window's origin plus the local ones, taken a few pixels
# inside each so the border and the sampling edge are not in the measurement
IN_REGION = (WIN_X + REGION[0] + 10, WIN_Y + REGION[1] + 10, 80, 40)
OUTSIDE = (WIN_X + REGION[0] + 10, WIN_Y + REGION[1] + REGION[3] + 30, 80, 40)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --blur-region %d,%d,%d,%d"
                      % ((CLIENT, WIN_W, WIN_H) + REGION))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        with_effect = compositor.dump("-")

        # The same window without the effect, as the reference for "what the
        # client would see through itself if nothing blurred the backdrop"
        compositor.ok("set_effects blur 0 0")
        without = compositor.dump("-")

    # Inside the region: a blur of the checkerboard, so a mean between the two
    # colours and almost no variation from pixel to pixel. The bands hold on both
    # renderers (Vulkan composites in linear light and lands higher: mean green
    # 184 there, 142 on GLES2).
    check_region_stats(with_effect, IN_REGION,
                       "the region the client asked for",
                       mean_min=[40, 100, 40], mean_max=[170, 220, 170],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    # ...and it is not the checkerboard: the effect is what is in the capture
    check_region_differs(with_effect, without, IN_REGION,
                         "the region with the effect against no blur",
                         minimum=20.0)

    # Outside the region the effect must not have touched anything: the window was
    # dragged around while the blur was on and off, and this area is the raw
    # checkerboard seen through the window in both captures
    check_region_within(with_effect, without, OUTSIDE,
                        "outside the region, against no blur",
                        mae=0.0, max_delta=0)

    print("ext_background_effect_region: the blur stayed inside the region")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_region", main))
