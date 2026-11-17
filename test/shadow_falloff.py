#!/usr/bin/env python3
"""dwl's `tests/scenarios/shadow_falloff.yaml`, run on umbrella.

Same steps, same probes: a white 400x300 window at (100,100) on a solid green
background, one capture, and four points at increasing distance from the
window's edge plus a far one and the interior. The shadow is blue, like dwl's
test configuration, so a shadow that is missing, clipped too early or with the
wrong sigma moves these numbers.

Two differences from the dwl file, both properties of the compositor rather than
of the test:

  * `set_wallpaper: solid_green.png` is not a step here — every output of umbrella
    has a solid green background already;
  * `float` and `resize` are not steps either — every window here is floating at
    the size of its buffer, which the client is asked for at spawn.

And one property of the decoration: umbrella draws the border *outside* the
window, so the shadow starts one border width further out. The probes are at the
same distances from the *outer edge*, which is where dwl's probes start too.

The bands are one set for both renderers, which the test runs in turn: the shadow
mask is composited in the display space on both
(docs/design-decisions/renderer-divergences.md), so the same pixels are the
answer on GLES2 and on Vulkan. Measured, sigma 40: 20 px out is (0,229,26) on
both; sigma 20 gives (0,255,0), sigma 60 gives (0,203,52), so these bands fail
two sigmas either side.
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
# dwl's test configuration: the shadow of the focused window is #0000ff with
# sigma 40. umbrella has one shadow for every window.
SHADOW_SIGMA = 40

# The measured value at each distance from the outer edge. The same on both
# renderers: a low-alpha blue over green is the case that used to split them,
# and it does not any more.
MEASURED = {20: (0, 229, 26), 10: (0, 194, 61), 6: (0, 176, 79),
            1: (0, 151, 104)}
# Room for driver rounding, not for a wrong falloff: half the sigma moves the
# blue channel by at least 26 at every probe
TOLERANCE = 6


def probe(renderer):
    edge = WIN_X - BORDER
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("set_effects shadow %d radius 0" % SHADOW_SIGMA)
        compositor.ok("spawn_client %s --size %dx%d" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    y = WIN_Y + WIN_H // 2
    for distance, want in sorted(MEASURED.items(), reverse=True):
        low = tuple(max(0, c - (1 if i == 0 else TOLERANCE))
                    for i, c in enumerate(want))
        high = tuple(min(255, c + (1 if i == 0 else TOLERANCE))
                     for i, c in enumerate(want))
        check_pixel(image, edge - distance, y, "%s: %d px out" % (renderer,
                                                                 distance),
                    low=low, high=high)
    check_pixel(image, 1000, 650, "%s: far from the window" % renderer,
                low=(0, 245, 0), high=(20, 255, 20))
    check_pixel(image, WIN_X + WIN_W // 2, y, "%s: the window interior"
                % renderer, low=(200, 200, 200))


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)
    print("shadow_falloff: the shadow is a gradient over the green background, "
          "at the same bands on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("shadow_falloff", main))
