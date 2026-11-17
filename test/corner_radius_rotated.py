#!/usr/bin/env python3
"""dwl's `tests/scenarios/corner_radius_rotated.yaml`, run on umbrella.

One blue 400x300 window in the corner of the output, rotated six ways, and a
probe in each of its four corners after every rotation. The radii are set per
corner — bottom-right rounded, the other three square — because a shape with
four equal corners survives any corner mapping: a rotation that puts the arc on
the wrong corner would look perfect.

What each probe has to show is what the geometry means here, and it differs from
dwl by one property of the decoration: umbrella draws the frame *outside* the
window, so the window's corner pixel is covered by the frame's arc, and the
background is a few pixels further out. dwl's border sits inside the client's
geometry, so their corner probe lands on the background. The three square
corners are the window's content in both.

The four positions per transform are dwl's own table (its window is at 0,0 with
the output at 1280x720, like this one), which is also what the pixels show here.
A mapping that rounds another corner leaves this one blue and turns one of the
three into the frame's colour, so each row fails from either side.

`--layer-shell` is not needed: dwl's panel exists to get three corners on the
screen edge (`layer_corner_radii()` rounds only the free one), and umbrella says
which corners are rounded directly. `set_wallpaper` and `resize` are absent for
the same reasons as in the other ported scenarios.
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
RADIUS = 12

CONTENT = (0, 0, 255)
FRAME = (0, 84, 120)

# Scene coordinates for a side, buffer coordinates for the capture. The free
# corner is the scene's bottom-right one; a side's four points are its corners,
# the last being the free one.
PROBES = {
    "normal": ("normal", [(2, 2), (397, 2), (2, 297), (397, 297)]),
    "rot90": ("90", [(2, 322), (297, 717), (2, 717), (297, 322)]),
    "rot180": ("180", [(1277, 422), (1277, 717), (882, 717), (882, 422)]),
    "rot270": ("270", [(982, 2), (1277, 2), (1277, 397), (982, 397)]),
    "flipped": ("flipped", [(882, 2), (1277, 2), (1277, 297), (882, 297)]),
    "flipped90": ("flipped-90", [(2, 2), (297, 2), (2, 397), (297, 397)]),
}


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("corner_radii 0 0 %d 0" % RADIUS)
        compositor.ok("spawn_client %s --size %dx%d --color 0000ff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 0 0")

        captures = {}
        for name, (transform, _) in PROBES.items():
            compositor.ok("output_transform %s" % transform)
            captures[name] = compositor.dump("-")

    for name, image in captures.items():
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    for name, (_, corners) in PROBES.items():
        image = captures[name]
        for index, (x, y) in enumerate(corners):
            free = index == len(corners) - 1
            check_pixel(image, x, y,
                        "%s: %s corner" % (name, "the free" if free else "a square"),
                        want=FRAME if free else CONTENT)

    print("corner_radius_rotated: the arc stays on the same scene corner")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("corner_radius_rotated", main))
