#!/usr/bin/env python3
"""dwl's `tests/scenarios/shadow_falloff.yaml`, run on fx-test.

Same steps, same probes: a white 400x300 window at (100,100) on a solid green
background, one capture, and four points at increasing distance from the
window's edge plus a far one and the interior. The shadow is blue, like dwl's
test configuration, so a shadow that is missing, clipped too early or with the
wrong sigma moves these numbers.

Two differences from the dwl file, both properties of the compositor rather than
of the test:

  * `set_wallpaper: solid_green.png` is not a step here — every output of fx-test
    has a solid green background already;
  * `float` and `resize` are not steps either — every window here is floating at
    the size of its buffer, which the client is asked for at spawn.

And one property of the decoration: fx-test draws the border *outside* the
window, so the shadow starts one border width further out. The probes are at the
same distances from the *outer edge*, which is where dwl's probes start too.

The bands are per renderer, and the test runs both. One set of bands wide enough
for GLES2 and Vulkan (26 against 90 in blue, 20 px out) would pass a falloff of
the wrong width: it was the price of running on whichever renderer the
environment named, which is also how the whole suite once ran twice on Vulkan.
Measured, sigma 40: 20 px out is (0,229,26) on GLES2 and (0,243,90) on Vulkan;
sigma 20 gives (0,255,0) and (0,255,0), sigma 60 gives (0,203,52) and
(0,230,124), so these bands fail both.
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
# sigma 40. fx-test has one shadow for every window.
SHADOW_SIGMA = 40

# The measured value at each distance from the outer edge, per renderer. The
# two disagree because the shadow mask is composited in linear light on Vulkan
# and in display space on GLES2 (docs/design-decisions/renderer-divergences.md),
# which a low-alpha blue over green turns into more than twice the blue.
MEASURED = {
    "gles2": {20: (0, 229, 26), 10: (0, 194, 61), 6: (0, 176, 79),
              1: (0, 151, 104)},
    "vulkan": {20: (0, 243, 90), 10: (0, 225, 133), 6: (0, 216, 149),
               1: (0, 201, 169)},
}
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
    for distance, want in sorted(MEASURED[renderer].items(), reverse=True):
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
          "with its own bands on each renderer")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("shadow_falloff", main))
