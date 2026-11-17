#!/usr/bin/env python3
"""dwl's `tests/scenarios/blur_resample.yaml`, run on umbrella.

A translucent window sits over a green checkerboard, and the backdrop is then
replaced with the blue one: the blur behind the window has to re-sample it. The
measurement is taken inside the window, where only the blur is visible, and it
is not a golden image: the mean says which wallpaper the blur samples, the
spread says it is a blur at all (a stale blur keeps the 16 px cells, and one
Kawase pass instead of three leaves a visible wave), and the range says the same
in the worst pixel.

That is why the backdrop is a pattern and not the solid green every other
scenario draws on: the blur of a uniform colour is that colour, and a blur that
drew nothing would look exactly like one that sampled the screen correctly. The
checker is dwl's `checker_green_16.png` — `set_wallpaper` generates it with the
same 16 px cells and the same two colours, so the numbers below are comparable
with dwl's, not just similar.

A stale cache is the failure this looks for: the fork keeps a blurred copy of
the backdrop per window and refreshes it when the scene behind the window
changes. Replacing the wallpaper node is exactly such a change, and nothing in
the compositor invalidates the cache on its own — `set_wallpaper` destroys the
node and lets the scene damage what it covered.

Not ported: `resize` and the `xray` variant (umbrella has no resize command, and
this fork's blur always samples the scene below, so there is nothing to toggle).
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_differs, check_region_stats

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 880, 320

# Inside the window, far enough from the border and the rounded corners that no
# edge pixel of the window itself is measured
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)

GREEN = (0x00, 0xff, 0x00)
BLUE = (0x00, 0x80, 0xff)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 8 radius 12")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        compositor.ok("settle")
        before = compositor.dump("-")

        compositor.ok("set_wallpaper checker 16 0080ff ffffff")
        compositor.ok("settle")
        after = compositor.dump("-")

    for name, image in (("before", before), ("after", after)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The blur behind the window changed with the backdrop. This is the check
    # that fails on a stale cache: the window itself did not change, so anything
    # that moved here came from the backdrop
    check_region_differs(before, after, REGION,
                         "the blur re-sampled the new wallpaper", minimum=10.0)

    # And what it is now: the window's own colour over the blurred backdrop, so
    # the mean is between the pattern's two colours and closer to its bright one.
    # The spread is the part a mean cannot say — a stale blur keeps the cells,
    # which are 128 apart on green and on blue, so a standard deviation of 4
    # cannot be a picture of them.
    #
    # Measured with this code, green (79.3, 142.7, 79.3), std 0.6/0.7/0.6, range
    # 3/5/3; blue (79.3, 111.2, 142.7), std 0.6/0.7/0.7, range 3/4/5; Vulkan reads
    # 0.3 lower on every channel, its chain's own sampling. The limits are dwl's,
    # widened a little: they describe a blur, not this driver's rounding of it
    check_region_stats(before, REGION, "the green wallpaper blurred",
                       mean_min=[55, 110, 55], mean_max=[110, 200, 110],
                       std_max=[4, 4, 4], range_max=[12, 8, 12])
    check_region_stats(after, REGION, "the blue wallpaper blurred",
                       mean_min=[55, 90, 110], mean_max=[110, 170, 200],
                       std_max=[4, 4, 4], range_max=[12, 12, 8])

    print("blur_resample: the blur followed the backdrop, and both are smooth")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("blur_resample", main))
