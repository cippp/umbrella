#!/usr/bin/env python3
"""dwl's `tests/scenarios/corner_radius.yaml`, run on umbrella.

A white 400x300 window on the green background at (100,100), one capture, and
three points: the corner of the window's box, a point just inside the arc, and
the middle of the window.

The corner probe is what the scenario is about. With a radius it has to be the
background — the corner is cut and nothing is drawn there. Without one it is
either the square border (focus blue, green 84) or the white content (green 255,
red 255), and both are outside the band. That is also why the band's limits are
two-sided: green ≥ 150 and red ≤ 50 rule out the border and the content at once.

Where the probe sits differs from dwl's file, and the reason is a property of
the decoration, not of the test: umbrella draws the border *outside* the window,
so the box's outer corner is (96,96) rather than (100,100) — dwl's border is
inside the window's geometry. The three probes are otherwise the same points:
the outer corner, 10 px inside the window, and the centre.

`set_wallpaper`, `float` and `resize` are absent for the same reasons as in the
other ported scenarios: the background is green, every window is floating, and
the size is asked for at spawn. The radius is dwl's test configuration's, 12.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 100, 400, 300
BORDER = 4
RADIUS = 12

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED_BORDER = (0, 84, 120)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects radius %d" % RADIUS)
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    # The box's outer corner: the frame's, one border outside the window
    corner = (WIN_X - BORDER, WIN_Y - BORDER)
    check_pixel(image, corner[0], corner[1], "the cut corner",
                low=(0, 150, 0), high=(50, 255, 90))
    # Inside the arc: the window's own content, untouched
    check_pixel(image, WIN_X + 10, WIN_Y + 10, "inside the radius",
                low=(200, 200, 200))
    check_pixel(image, WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2, "the centre",
                low=(200, 200, 200))
    # And the frame is there: the corner being empty is not the frame missing
    check_pixel(image, WIN_X - BORDER // 2, WIN_Y + WIN_H // 2,
                "the mid-left border", want=FOCUSED_BORDER)

    print("corner_radius: the corner is cut and the frame follows the arc")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("corner_radius", main))
