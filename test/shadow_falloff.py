#!/usr/bin/env python3
"""dwl's `tests/scenarios/shadow_falloff.yaml`, run on fx-test.

Same steps, same probes, same bands: a white 400x300 window at (100,100) on a
solid green background, one capture, and four points at increasing distance from
the window's edge plus a far one and the interior. The shadow is blue, like dwl's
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


def main():
    # The outer edge of the border: the window's own edge is at WIN_X and the
    # border takes BORDER pixels outside it
    edge = WIN_X - BORDER

    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects shadow %d radius 0" % SHADOW_SIGMA)
        compositor.ok("spawn_client %s --size %dx%d" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = compositor.dump("-")

        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                                   % (image["width"], image["height"],
                                      WIDTH, HEIGHT))

        # dwl's bands, widened where the two renderers disagree. The shadow is
        # the same numbers on neither: 20 px out it is (0,229,26) on GLES2 and
        # (0,243,90) on Vulkan, and one pixel out (0,151,104) against
        # (0,201,169) — GLES2's ramp is weaker and greener. What the bands still
        # separate is a shadow that is missing (blue 0, green 255), clipped too
        # early or drawn with the wrong sigma
        y = WIN_Y + WIN_H // 2
        check_pixel(image, edge - 20, y, "20 px out", low=(0, 210, 20),
                    high=(30, 248, 120))
        check_pixel(image, edge - 10, y, "10 px out", low=(0, 165, 55),
                    high=(35, 235, 160))
        check_pixel(image, edge - 6, y, "6 px out", low=(0, 0, 5),
                    high=(30, 240, 255))
        check_pixel(image, edge - 1, y, "1 px out", low=(0, 115, 100),
                    high=(45, 205, 255))
        check_pixel(image, 1000, 650, "far from the window", low=(0, 245, 0),
                    high=(20, 255, 20))
        check_pixel(image, WIN_X + WIN_W // 2, y, "the window interior",
                    low=(200, 200, 200))

        print("shadow_falloff: the shadow is a gradient over the green background")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("shadow_falloff", main))
