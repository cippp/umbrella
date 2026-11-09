#!/usr/bin/env python3
"""The close animation: the window fades out and then leaves the scene.

The counterpart of `open_animation.py`, and the one that proves the animation is
not just a filter over the window: the last frame of this one has no window in it
at all. The clock is pinned for the same reason — 0, half and the end are frames,
not races.

Four captures, and each one can fail on its own:

- the empty desktop, taken before anything was spawned;
- the window with no animation, the reference for both ends of the fade;
- the start of the close, which has to be the window as it stands, byte for
  byte: at progress 0 the fade multiplies by 1, so a program that darkened the
  window from the first frame fails here and not at the end;
- half way, every channel strictly between the window and the wallpaper;
- the end, where the window's box is the desktop again and nothing is left
  listed as animating.

Both renderers draw it — the program on GLES2, the built-in fade on Vulkan — and
a renderer with neither (pixman) makes `animate` refuse, so the scenario skips.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import (check_equal, check_pixel, check_region_differs,
                        check_region_equals)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 300, 200, 200, 150
DURATION = 200

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)

# The window's box, frame included: the area the desktop has to be back in
BOX = (WIN_X - 8, WIN_Y - 8, WIN_W + 16, WIN_H + 16)
INSIDE = (WIN_X + 8, WIN_Y + 8, WIN_W - 16, WIN_H - 16)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        # What the desktop looks like: the last frame of the close is this,
        # inside the window's box
        empty = compositor.dump("-")

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        plain = compositor.dump("-")

        compositor.ok("animation_clock 0")
        try:
            compositor.ok("animate 1 close %d" % DURATION)
        except fx.ScenarioError as error:
            if "no animation pass" in str(error):
                print("close_animation: skipped, the renderer has no animation "
                      "pass")
                return 77
            raise
        if not compositor.ok("animate"):
            raise fx.ScenarioError("the animation is not listed as running")
        start = compositor.dump("-")

        compositor.ok("animation_clock %d" % (DURATION // 2))
        half = compositor.dump("-")

        compositor.ok("animation_clock %d" % DURATION)
        end = compositor.dump("-")
        still_running = compositor.ok("animate")

    if (empty["width"], empty["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (empty["width"], empty["height"],
                                  WIDTH, HEIGHT))

    centre = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)

    check_pixel(empty, 50, 50, "the empty desktop", want=BACKGROUND)
    check_pixel(plain, centre[0], centre[1], "the window", want=WHITE)

    # The start of a fade-out is the window as it is: the program must not
    # darken the first frame (an off-by-one in the factor would).
    check_equal(start, plain, "the start of the close")

    # Half way: every channel between the window and the wallpaper.
    check_pixel(half, centre[0], centre[1], "the window halfway",
                low=(100, 100, 100), high=(160, 160, 160))
    check_pixel(half, 50, 50, "the wallpaper halfway", want=BACKGROUND)
    check_region_differs(half, plain, INSIDE, "halfway against the window",
                         minimum=60.0)
    check_region_differs(half, empty, INSIDE, "halfway against the desktop",
                         minimum=60.0)

    # ...and the end has no window in it: the box is the desktop again.
    check_region_equals(end, empty, BOX, "the box after the close")
    if still_running:
        raise fx.ScenarioError("the animation is still listed after its last "
                               "frame: %s" % "; ".join(still_running))

    print("close_animation: the window fades out and leaves the scene")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("close_animation", main))
