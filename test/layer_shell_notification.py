#!/usr/bin/env python3
"""dwl's `tests/scenarios/layer_shell_notification.yaml`, run on umbrella.

A notification like dunst's: a blue 300x120 layer surface at overlay level,
anchored to the top right corner with a 24 px margin, so it touches no screen
edge and all four of its corners are rounded (radius 12, dwl's test
configuration). The complement of dwl's `layer_shell_panel`, where the corners on
the screen edges stay square. Six probes, dwl's: the interior is blue, each of
the four corners is the wallpaper because the arc has cut it away, and 14 px
below the top edge the surface is blue again — so a square corner (the
regression, "we only round the panels stuck to the edges") shows as blue in a
corner probe, and a radius larger than 12 eats into the blue probe.

Two differences from the dwl file, both properties of the harness: the wallpaper
is a colour (`set_wallpaper solid 00ff00`, the default one here) and the radius
comes from `set_effects radius 12` instead of a compiled-in config. The corners
are round on both renderers: measured (957,25) and the other three are
`(0,255,0)`, the wallpaper, while the interior is `(0,0,255)`.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
# Anchored to the top right corner, 24 px in: the surface is 956..1256 by 24..144
MARGIN = 24
SURFACE_W, SURFACE_H = 300, 120
SURFACE_X = WIDTH - MARGIN - SURFACE_W
SURFACE_Y = MARGIN
RADIUS = 12

WALLPAPER = (0, 255, 0)
NOTIFICATION = (0, 0, 255)
# dwl's bands: the corner is the wallpaper (with room for the arc's antialiasing
# at the exact edge), the interior is the surface's own blue
CORNER_LOW, CORNER_HIGH = (0, 150, 0), (80, 255, 90)
INTERIOR_LOW = (0, 0, 180)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects radius %d" % RADIUS)
        compositor.ok("set_wallpaper solid %02x%02x%02x" % WALLPAPER)
        compositor.ok("spawn_client %s --color %02x%02x%02x --size %dx%d"
                      " --layer-shell --anchor top-right --margin %d"
                      " --layer overlay"
                      % (CLIENT, NOTIFICATION[0], NOTIFICATION[1],
                         NOTIFICATION[2], SURFACE_W, SURFACE_H, MARGIN))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    # The interior: the notification's own colour, nothing blended over it
    check_pixel(image, SURFACE_X + 144, SURFACE_Y + 56,
                "the notification's interior", low=INTERIOR_LOW)

    # One pixel inside each corner: the arc has cut it away, so the wallpaper is
    # what is there
    for name, x, y in (
            ("top-left", SURFACE_X + 1, SURFACE_Y + 1),
            ("top-right", SURFACE_X + SURFACE_W - 1, SURFACE_Y + 1),
            ("bottom-left", SURFACE_X + 1, SURFACE_Y + SURFACE_H - 1),
            ("bottom-right", SURFACE_X + SURFACE_W - 1,
             SURFACE_Y + SURFACE_H - 1)):
        check_pixel(image, x, y, "the %s corner" % name, low=CORNER_LOW,
                    high=CORNER_HIGH)

    # 14 px below the top edge, away from the corners: past the arc the surface
    # is full again, which is what "the radius is 12" means
    check_pixel(image, SURFACE_X + 144, SURFACE_Y + 14,
                "14 px below the top edge", low=INTERIOR_LOW)

    print("layer_shell_notification: all four corners of the notification are "
          "rounded, and its interior is the surface's own colour")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layer_shell_notification", main))
