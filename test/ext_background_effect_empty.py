#!/usr/bin/env python3
"""ext-background-effect-v1: an empty region is "no effect", not a stale blur.

The protocol lets a client take the effect away without destroying the object:
it sets an empty region and commits. Two things follow from that on the
compositor's side, and both are checked here:

- the blur has to go: the window is then the picture it would be with no effect
  at all, which is what the blur-off capture is for. A compositor that keeps the
  last non-empty region leaves the blur behind and fails on the comparison;
- the frame has to be damaged, like any other change: the partial capture (the
  compositor's own damage, as opposed to `dump`'s whole-output one) has to be the
  same picture as the complete frame of the same state.

The client's `--blur-region-toggle` is the empty region, committed on SIGUSR1;
the scenario waits for that commit (`signal_client 1 USR1 commit`) rather than
sleeping.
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
REGION = (20, 20, 100, 60)

IN_REGION = (WIN_X + REGION[0] + 10, WIN_Y + REGION[1] + 10, 80, 40)
# The whole window's content, border inset: what has to look exactly like the
# same window with the effects off
CONTENT = (WIN_X + 4, WIN_Y + 4, WIN_W - 8, WIN_H - 8)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --blur-region %d,%d,%d,%d --blur-region-toggle 0,0,0,0"
                      % ((CLIENT, WIN_W, WIN_H) + REGION))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        blurred = compositor.dump("-")

        # The commit that carries the empty region. The answer comes after the
        # client's commit, not after a sleep.
        compositor.ok("signal_client 1 USR1 commit")
        partial = compositor.dump_partial("-")
        empty = compositor.dump("-")

        # The reference: the same window, the same place, no blur at all
        compositor.ok("set_effects blur 0 0")
        without = compositor.dump("-")

    check_region_stats(blurred, IN_REGION, "before the empty region",
                       mean_min=[40, 100, 40], mean_max=[170, 220, 170],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    # The effect went away with the region: the yellow-green smoothing is not
    # there any more
    check_region_differs(blurred, empty, IN_REGION,
                         "after the empty region, against the blurred one",
                         minimum=20.0)

    # ...and what is left is exactly what the effect had nothing to do with:
    # the window over the raw checkerboard
    check_region_within(empty, without, CONTENT,
                        "after the empty region, against no blur at all",
                        mae=0.0, max_delta=0)

    # The change was damaged: the compositor's own partial frame of that state is
    # the complete frame of it
    check_region_within(partial, empty, CONTENT,
                        "the natural damage of the empty region",
                        mae=0.0, max_delta=0)

    print("ext_background_effect_empty: an empty region took the blur away")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_empty", main))
