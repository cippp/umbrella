#!/usr/bin/env python3
"""`animations <ms>`: a window that maps fades in, and 0 means it does not.

The animation API is in wlroots and `open_animation` drives it with the `animate`
command, one window at a time. A compositor that animates its windows does not
have a command to run: the animation is part of mapping, so `animations <ms>`
says how long it runs and the map turns it on. The clock is pinned, so each
capture is a known progress instead of however long the command took — the same
discipline as `open_animation`, which is what makes the assertions below a value
and not a band.

Three checks, each able to fail on its own:

* at progress 0 the window's interior is (almost) black: the fade starts at the
  beginning, on the frame the window maps in;
* at half of the duration the interior is strictly between black and the
  window's colour, so a program that ignores the progress fails either way;
* at the end the interior is exactly the window's colour, and the compositor
  reports no animation still running, so the slot was taken off.

Then `animations 0`: the next window maps as it is, on the frame it maps in, and
the compositor reports nothing animating — no slot, no pass — which is what every
other scenario and the fixture get. The `animate` list is what makes that
assertion more than a picture: a window whose slot was set for 0 ms ends on the
frame it maps in and would look the same.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
DURATION = 200

WHITE = (255, 255, 255)
# A few pixels inside the window, so its frame is not in the way
INSIDE = (100 + WIN_W // 2, 100 + WIN_H // 2)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("animation_clock 0")
        try:
            compositor.ok("animations %d" % DURATION)
        except fx.ScenarioError as error:
            if "no animation pass" in str(error):
                print("wm_animation: skipped, the renderer has no animation "
                      "pass")
                return 77
            raise

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 100 100")

        start = compositor.dump("-")
        check_pixel(start, INSIDE[0], INSIDE[1],
                    "the window's interior at the start of the animation",
                    low=(0, 0, 0), high=(12, 12, 12))

        compositor.ok("animation_clock %d" % (DURATION // 2))
        middle = compositor.dump("-")
        check_pixel(middle, INSIDE[0], INSIDE[1],
                    "the window's interior at half of the animation",
                    low=(40, 40, 40), high=(215, 215, 215))

        compositor.ok("animation_clock %d" % DURATION)
        end = compositor.dump("-")
        check_pixel(end, INSIDE[0], INSIDE[1],
                    "the window's interior at the end of the animation",
                    want=WHITE)
        running = [line for line in compositor.ok("animate")
                   if line.startswith("animation ")]
        if running:
            raise fx.ScenarioError(
                "the animation is still running at its end: %r" % running)

        # Off again: the next window is there on the frame it maps in
        compositor.ok("animations 0")
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        # And no animation was started at all, which is more than the picture
        # saying so: a window whose slot is set for 0 ms ends on the frame it
        # maps in and looks the same
        running = [line for line in compositor.ok("animate")
                   if line.startswith("animation ")]
        if running:
            raise fx.ScenarioError(
                "a window animated with the animations off: %r" % running)
        compositor.ok("move 2 400 100")
        plain = compositor.dump("-")
        check_pixel(plain, 400 + WIN_W // 2, 100 + WIN_H // 2,
                    "the window mapped with the animations off", want=WHITE)

    print("wm animation: a window fades in when the WM was asked to, and 0 is "
          "the window it would have been")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("wm_animation", main))
