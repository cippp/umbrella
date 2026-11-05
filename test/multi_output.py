#!/usr/bin/env python3
"""dwl's `tests/scenarios/multi_output.yaml`, run on fx-test.

Two outputs side by side, 1280x720 and 640x480, and a floating window wider than
the seam: 400 px at x=1000, so 120 px of it are past the seam at 1280 and each
output draws its own part. The window then moves down, which has to repaint the
vacated area on the left and draw it at the new place on both.

The point is that everything is per output: the shadow below the window is past
the seam, on the second output, and the captures taken without a full redraw
have to match the full renders of the same state, one comparison per output.
Against dwl's file, `float`/`resize` are steps fx-test does not have (every window
here floats at the size of its buffer) and the wallpaper is generated instead of
read from `solid_green.png`.

The ring matters here as in `focus.py`: a partial capture still redraws the
damage the last frames left in it, and the two full dumps above are in it, so one
capture per output is thrown away before the compared ones.

Both renderers run, each with its own band for the shadow: the mask is composited
in linear light on Vulkan and in display space on GLES2 (see
`docs/design-decisions/renderer-divergences.md`), so the same sigma leaves
`(0,184,71)` on GLES2 and `(0,220,143)` on Vulkan one pixel below the border. A
band wide enough for both would accept a shadow of the wrong width; the green
channel of the wallpaper (255) is above both maxima either way, so a shadow that
is not drawn there fails on both.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel, check_region_differs, check_region_equals

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
SECOND_WIDTH, SECOND_HEIGHT = 640, 480
WIN_X, WIN_Y, WIN_W, WIN_H = 1000, 100, 400, 300

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)

# One pixel below the border's outer edge on the second output: the shadow, on
# both renderers, with the wallpaper's (0,255,0) outside the band
SHADOW = {
    "gles2": {"low": (0, 150, 40), "high": (20, 215, 110)},
    "vulkan": {"low": (0, 190, 110), "high": (20, 240, 180)},
}


def scenario(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("add_output %d %d" % (SECOND_WIDTH, SECOND_HEIGHT))
        # The list comes newest first; the output from the environment is the
        # first one the compositor ever created, and the second one goes to its
        # right, so the window's 120 px past x=1280 are the second output's 0..120
        names = sorted(compositor.outputs())
        if len(names) != 2:
            raise fx.ScenarioError("expected two outputs, got %r" % names)
        first, second = names

        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("set_effects shadow 20 radius 6")

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")

        left_window = compositor.dump(first)
        right_window = compositor.dump(second)

        # The natural damage first, then the full render of the same state. The
        # first pair of partial captures is thrown away: it would still redraw
        # the two full dumps above, which are in the ring
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y + 300))
        compositor.dump_partial(first)
        compositor.dump_partial(second)
        left_partial = compositor.dump_partial(first)
        right_partial = compositor.dump_partial(second)
        left_after = compositor.dump(first)
        right_after = compositor.dump(second)

    for name, image in (("left_window", left_window),
                        ("right_window", right_window),
                        ("left_partial", left_partial),
                        ("right_partial", right_partial),
                        ("left_after", left_after),
                        ("right_after", right_after)):
        want = ((WIDTH, HEIGHT) if name.startswith("left")
                else (SECOND_WIDTH, SECOND_HEIGHT))
        if (image["width"], image["height"]) != want:
            raise fx.ScenarioError("%s: %s is %dx%d, expected %dx%d"
                                   % ((renderer, name, image["width"],
                                       image["height"]) + want))

    # --- the window across the seam ----------------------------------------------
    # Its left part on the first output, over the wallpaper
    check_pixel(left_window, 1100, 250, "%s: the window's left part" % renderer,
                want=WHITE)
    # The wallpaper left of it, untouched
    check_pixel(left_window, 900, 250,
                "%s: the wallpaper left of the window" % renderer,
                want=BACKGROUND)
    # The same window on the second output, at local x=60
    check_pixel(right_window, 60, 250,
                "%s: the window's part on the second output" % renderer,
                want=WHITE)
    # Below it, past the seam: the ring has to be drawn here too. A shadow
    # clipped to the window's own output leaves the wallpaper's (0,255,0)
    check_pixel(right_window, 60, 405, "%s: the shadow below the window, on the "
                "second output" % renderer, **SHADOW[renderer])

    # --- after the move -----------------------------------------------------------
    # The vacated area on the left is wallpaper again
    check_pixel(left_after, 1100, 250,
                "%s: the vacated area on the first output" % renderer,
                want=BACKGROUND)
    # The window is at its new place, on both sides of the seam
    check_pixel(left_after, 1100, 450, "%s: the window after the move, on the "
                "first output" % renderer, want=WHITE)
    check_pixel(right_after, 60, 450, "%s: the window after the move, on the "
                "second output" % renderer, want=WHITE)

    # The partial capture really is the frame after the move, not the one before
    check_region_differs(left_window, left_partial, (WIN_X, WIN_Y, 280, 300),
                         "%s: the vacated area in the partial capture" % renderer)

    # ...and each output's natural damage was complete on its own
    check_region_equals(left_after, left_partial, (0, 0, WIDTH, HEIGHT),
                        "%s: the first output's partial render" % renderer,
                        max_delta=0.05)
    check_region_equals(right_after, right_partial,
                        (0, 0, SECOND_WIDTH, SECOND_HEIGHT),
                        "%s: the second output's partial render" % renderer,
                        max_delta=0.05)


def main():
    for renderer in ("gles2", "vulkan"):
        scenario(renderer)
    print("multi_output: the window across the seam moves, and each output "
          "repaints only its own part, on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("multi_output", main))
