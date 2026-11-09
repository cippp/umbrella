#!/usr/bin/env python3
"""The open animation: the window fades in from black, and the frame after it is
exactly the window it would have been without one.

The clock is pinned, so each capture is a known progress instead of "however
long the command took": 0 (nothing of the window is visible yet), half of the
duration, and the end. That is what makes an animation testable at all — with
the real clock these assertions would be a race, and the numbers below would
have to be bands so wide that a broken animation passes them.

Three things are asserted, and each one can fail on its own:

- at progress 0 the window's own pixels are (almost) black, while the wallpaper
  next to it is the capture taken before the animation: the effect covers the
  window and nothing else;
- at half, every channel of the window is strictly between the two, so the frame
  is neither the start nor the end (a program that ignores the progress fails
  here, in whichever direction it is wrong);
- at the end the whole frame equals the capture taken before the animation,
  byte for byte. That is the property the animation has to keep, and it also
  says the slot was taken off: a program that returned the sampled pixels at
  progress 1 would pass this one, which is why the last step asks the compositor
  what is still animating and expects nothing.

Both renderers draw it: GLES2 through the program this scenario's compositor
compiles, Vulkan through the built-in fade, which is the same arithmetic on a
sampled copy of the window. A renderer with neither (pixman) makes `animate`
refuse, and the scenario skips: there is nothing there to compare against.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import (check_equal, check_pixel, check_region_differs)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 300, 200, 200, 150
DURATION = 200

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
BLACK = (0, 0, 0)

# The window's interior, a few pixels inside every edge so the frame around it
# is not part of the comparison
INSIDE = (WIN_X + 8, WIN_Y + 8, WIN_W - 16, WIN_H - 16)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        # The same window, without an animation: what the last frame has to be
        before = compositor.dump("-")

        compositor.ok("animation_clock 0")
        try:
            compositor.ok("animate 1 open %d" % DURATION)
        except fx.ScenarioError as error:
            if "no animation pass" in str(error):
                print("open_animation: skipped, the renderer has no animation "
                      "pass")
                return 77
            raise
        if not compositor.ok("animate"):
            raise fx.ScenarioError("the animation is not listed as running")
        start = compositor.dump("-")

        compositor.ok("animation_clock %d" % (DURATION // 2))
        middle = compositor.dump("-")

        compositor.ok("animation_clock %d" % DURATION)
        end = compositor.dump("-")
        # The frame at the end is also the one that ends the animation, so this
        # asks after it: nothing should be listed any more.
        still_running = compositor.ok("animate")

    if (before["width"], before["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (before["width"], before["height"],
                                  WIDTH, HEIGHT))

    centre = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)

    # What the captures are compared against: the window is opaque white on the
    # green background, so a fade is visible on every channel.
    check_pixel(before, centre[0], centre[1], "the window without an animation",
                want=WHITE)
    check_pixel(before, 50, 50, "the wallpaper", want=BACKGROUND)

    # The start of the animation. Not exactly black: the frame is multiplied, so
    # the darkest a channel can be is its own value times 0 rounded to the
    # nearest byte, and one byte of rounding is not a finding.
    check_pixel(start, centre[0], centre[1], "the window at the start",
                high=(BLACK[0] + 12, BLACK[1] + 12, BLACK[2] + 12))
    check_pixel(start, 50, 50, "the wallpaper at the start", want=BACKGROUND)

    # Halfway: every channel strictly between the start and the window itself.
    # Both ends are asserted, so an animation stuck at either end fails here and
    # not only the comparison with `before`.
    check_pixel(middle, centre[0], centre[1], "the window halfway",
                low=(100, 100, 100), high=(160, 160, 160))
    check_pixel(middle, 50, 50, "the wallpaper halfway", want=BACKGROUND)
    check_region_differs(middle, start, INSIDE, "halfway against the start",
                         minimum=60.0)
    check_region_differs(middle, before, INSIDE, "halfway against the end",
                         minimum=60.0)

    # ...and the end of it is the window with no animation at all.
    check_equal(end, before, "the frame after the animation")

    if still_running:
        raise fx.ScenarioError("the animation is still listed after its last "
                               "frame: %s" % "; ".join(still_running))

    print("open_animation: the window fades in and ends as it would without one")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("open_animation", main))
