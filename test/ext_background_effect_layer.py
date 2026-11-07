#!/usr/bin/env python3
"""ext-background-effect-v1 on a layer surface.

A layer surface is not a client through the WM: it is placed by the compositor
from its anchor, its margin and its layer, and it has no xdg surface at all. The
effect is still per surface, so a notification has to get the same treatment as a
window - the region it asks for, and nothing else.

The surface is the notification of `layer_shell_blur.py` (300x120 at the top
right, margin 24, overlay), with a region that is a corner of it. The three
comparisons are the ones that make a region meaningful:

- inside the region: a blur of the wallpaper, not its cells;
- outside the region but inside the surface: the raw checkerboard, byte for byte
  the same as with the effects off;
- outside the surface: the wallpaper the scenario captured before the surface
  existed, untouched - the node did not spill.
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
SURF_W, SURF_H = 300, 120
MARGIN = 24
# Where the compositor puts it: an overlay anchored to the top right
SURF_X = WIDTH - MARGIN - SURF_W
SURF_Y = MARGIN
REGION = (20, 20, 160, 60)

IN_REGION = (SURF_X + REGION[0] + 10, SURF_Y + REGION[1] + 10, 100, 40)
# Inside the surface, below the region
INSIDE_SURFACE = (SURF_X + REGION[0] + 10,
                  SURF_Y + REGION[1] + REGION[3] + 25, 100, 20)
# Below the surface, on the wallpaper
OUTSIDE = (SURF_X + 20, SURF_Y + SURF_H + 30, 100, 40)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        wallpaper = compositor.dump("-")

        compositor.ok("spawn_client %s --size %dx%d --color 80808080"
                      " --layer-shell --anchor top-right --margin %d"
                      " --layer overlay --blur-region %d,%d,%d,%d"
                      % ((CLIENT, SURF_W, SURF_H, MARGIN) + REGION))
        compositor.ok("wait_mapped 1")
        with_effect = compositor.dump("-")

        compositor.ok("set_effects blur 0 0")
        without = compositor.dump("-")

    # The surface is 50% white, so the melted cells land high (Vulkan composites
    # in linear light: 204,255,204 against GLES2's 192,255,192); what says "blur"
    # is that the area is flat - no cells, no variation
    check_region_stats(with_effect, IN_REGION,
                       "the region of the layer surface",
                       mean_min=[40, 100, 40], mean_max=[230, 255, 235],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])
    check_region_differs(with_effect, without, IN_REGION,
                         "the layer surface's region against no blur",
                         minimum=20.0)

    # Below the region, still on the surface: the wallpaper's cells, as they were
    # without any effect
    check_region_within(with_effect, without, INSIDE_SURFACE,
                        "the layer surface outside its region",
                        mae=0.0, max_delta=0)

    # And below the surface: the wallpaper from before it was there
    check_region_within(with_effect, wallpaper, OUTSIDE,
                        "the wallpaper under the layer surface",
                        mae=0.0, max_delta=0)

    print("ext_background_effect_layer: a layer surface got the region it asked for")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_layer", main))
