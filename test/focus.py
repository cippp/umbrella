#!/usr/bin/env python3
"""The focus scenario: two windows, two outputs, and the decoration that says
who has the focus.

The border is the whole feedback a focus change has, and the shadow is the
effect that has to follow the window: the point is that both are on the right
output, that the unfocused window does not get the focused decoration, and that
the content of neither window is touched by the swap.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 400, 300
WIN_W, WIN_H = 120, 80
BORDER = 4
SHADOW_SIGMA = 20
SHADOW_RADIUS = 6

# The colours are the compositor's, not a choice of the scenario: a window's
# border is blue when it has the focus and grey when it does not, the shadow is
# blue, and the background is solid green.
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        # The second output goes to the right of the first one, so a window at
        # x=440 is on the second and its local column is 40
        compositor.ok("add_output %d %d" % (WIDTH, HEIGHT))
        # The list comes newest first, and the output from the environment is
        # the first one the compositor ever created
        names = sorted(compositor.outputs())
        if len(names) != 2:
            raise fx.ScenarioError("expected two outputs, got %r" % names)
        first, second = names

        compositor.ok("set_effects shadow %d radius %d"
                      % (SHADOW_SIGMA, SHADOW_RADIUS))

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 40 40")

        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d 40" % (WIDTH + 40))

        compositor.ok("focus 1")
        a1 = compositor.dump(first)
        a2 = compositor.dump(second)

        compositor.ok("focus 2")
        b1 = compositor.dump(first)
        b2 = compositor.dump(second)

        # The same state with the shadow off: the pixel that was dimmed has to be
        # the background again. A shadow that is there and a background that was
        # never touched are the same picture, and only the difference tells them
        # apart.
        compositor.ok("focus 1")
        compositor.ok("set_effects shadow 0")
        c1 = compositor.dump(first)

    for name, image in (("a1", a1), ("a2", a2), ("b1", b1), ("b2", b2), ("c1", c1)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # Window A on the first output, at (40, 40), 120x80. The border is outside
    # the window, so its outer edge is at 40 - 4 = 36 and (37, 80) is in it.
    border_x, border_y = 40 - BORDER + 1, 80
    content_x, content_y = 100, 80
    # Just outside the border: the shadow, and nothing else
    shadow_x, shadow_y = 40 - BORDER - 2, 80

    # --- A has the focus ---------------------------------------------------------
    check_pixel(a1, border_x, border_y, "A focused: its border", want=FOCUSED)
    check_pixel(a1, content_x, content_y, "A focused: the content", want=WHITE)
    check_pixel(a1, 10, 10, "A focused: the background away from the window",
                want=BACKGROUND)

    # --- B does not have it ------------------------------------------------------
    check_pixel(a2, border_x, border_y, "B unfocused: its border", want=UNFOCUSED)
    check_pixel(a2, content_x, content_y, "B unfocused: the content", want=WHITE)

    # --- and the swap ------------------------------------------------------------
    check_pixel(b1, border_x, border_y, "after the swap A's border", want=UNFOCUSED)
    check_pixel(b1, content_x, content_y, "after the swap A's content", want=WHITE)
    check_pixel(b2, border_x, border_y, "after the swap B's border", want=FOCUSED)
    check_pixel(b2, content_x, content_y, "after the swap B's content", want=WHITE)

    # --- the shadow, on the focused window and only there ------------------------
    for image, who in ((a1, "A"), (b2, "B")):
        pixel = fx.pixel(image, shadow_x, shadow_y)
        # The blue shadow over the green background: some blue, less green
        if pixel[2] < 20 or pixel[1] > 250:
            raise fx.ScenarioError("the shadow is missing next to %s: (%d, %d) is %s"
                                   % (who, shadow_x, shadow_y, pixel))

    # --- neither output sees the other's window ---------------------------------
    check_pixel(b1, 200, 250, "the far end of the first output", want=BACKGROUND)
    check_pixel(b2, 200, 250, "the far end of the second output", want=BACKGROUND)

    # --- the shadow is an effect, and it can be taken away -----------------------
    check_pixel(c1, shadow_x, shadow_y, "with the shadow off that pixel",
                want=BACKGROUND)
    check_pixel(c1, border_x, border_y, "the border survives the shadow going away",
                want=FOCUSED)
    check_pixel(c1, content_x, content_y, "the content survives it", want=WHITE)

    print("focus: two outputs, the border and the shadow follow the focus")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus", main))
