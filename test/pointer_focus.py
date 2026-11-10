#!/usr/bin/env python3
"""The pointer: what a click lands on, and what the focus does about it.

A compositor with input has three answers a scenario cannot see with a mouse:
which window the scene says is under a point (stacking included), whether a
press moves the focus there, and whether a decoration — the border, which has no
surface of its own — counts as its window. The `pointer` command runs the same
hit-test and the same button handler the devices run, at a point in layout
coordinates, and answers with the window under it; the focus itself is only a
colour in the captures, so it is read from the borders.

Two windows, overlapping, different colours: the overlap also says which one is
on top, so a click that moves the focus without raising, or raises without
moving it, cannot pass.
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

# The compositor's colours: blue border with the focus, grey without it
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
RED = (255, 0, 0)

# Window 1 at (100, 100) and window 2 at (150, 150), both 200x150: window 1
# covers x 100..300, y 100..250, window 2 x 150..350, y 150..300, and they
# overlap on x 150..300, y 150..250. The border is four pixels outside a window.
A = (100, 100)
B = (150, 150)
ONLY_A = (110, 110)
ONLY_B = (320, 200)
OVERLAP = (200, 200)
A_BORDER = (97, 175)
B_BORDER = (351, 200)
EMPTY = (20, 400)


def hit(compositor, point, button=None):
    """The window the compositor says is under `point`."""
    line = "pointer %d %d" % point
    if button is not None:
        line += " %d" % button
    reply = compositor.channel.line(line)
    # `OK pointer <id>`
    try:
        return int(reply.split()[2])
    except (IndexError, ValueError):
        raise fx.ScenarioError("the pointer command answered %r" % reply)


def expect_hit(compositor, point, want, button=None):
    got = hit(compositor, point, button)
    if got != want:
        raise fx.ScenarioError("the pointer at %d,%d%s is window %d, expected %d"
                               % (point[0], point[1],
                                  "" if button is None else " pressed",
                                  got, want))


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % A)

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % B)

        # Window 2 was mapped last, so it has the focus and is on top
        before = compositor.dump("-")

        # A move alone changes nothing: the hit-test answers, the focus stays
        expect_hit(compositor, ONLY_A, 1)
        expect_hit(compositor, ONLY_B, 2)
        expect_hit(compositor, B_BORDER, 2)
        expect_hit(compositor, EMPTY, 0)
        after_moves = compositor.dump("-")

        # Focusing window 1 through the channel raises it over window 2
        compositor.ok("focus 1")
        focused_a = compositor.dump("-")

        # A click on the window below takes the focus and raises it
        expect_hit(compositor, ONLY_B, 2, button=1)
        clicked_b = compositor.dump("-")

        # A click on a decoration is a click on its window, and it keeps the
        # focus there instead of clearing it
        expect_hit(compositor, B_BORDER, 2, button=1)
        clicked_border = compositor.dump("-")

        # A click on a window that already has the focus and is on top changes
        # nothing at all
        expect_hit(compositor, ONLY_B, 2, button=1)
        clicked_again = compositor.dump("-")

        # The background has no window to focus, and a window keeps its focus
        # rather than the focus going nowhere
        expect_hit(compositor, EMPTY, 0, button=1)
        clicked_empty = compositor.dump("-")

        # And back: the window that lost the focus takes it again
        expect_hit(compositor, ONLY_A, 1, button=1)
        clicked_a = compositor.dump("-")

    for name, image in (("before", before), ("after the moves", after_moves),
                        ("focused 1", focused_a), ("clicked 2", clicked_b),
                        ("clicked border", clicked_border),
                        ("clicked again", clicked_again),
                        ("clicked empty", clicked_empty),
                        ("clicked 1", clicked_a)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # --- what the scene says is on top -------------------------------------------
    # Mapped in order, so the second window is over the first
    check_pixel(before, OVERLAP[0], OVERLAP[1], "the overlap after mapping 2",
                want=RED)
    # A hit-test without a press is not a focus change, so nothing moved
    fx.check_equal(before, after_moves, "the hit-tests moved nothing on screen")
    # Focusing window 1 raises it over window 2
    check_pixel(focused_a, OVERLAP[0], OVERLAP[1],
                "the overlap with window 1 focused", want=WHITE)

    # --- the focus, read from the decorations ------------------------------------
    check_pixel(before, A_BORDER[0], A_BORDER[1], "before: window 1's border",
                want=UNFOCUSED)
    check_pixel(before, B_BORDER[0], B_BORDER[1], "before: window 2's border",
                want=FOCUSED)

    check_pixel(focused_a, A_BORDER[0], A_BORDER[1],
                "focused 1: window 1's border", want=FOCUSED)
    # Window 1's border is the one at x 97: window 2 starts at x 146 and does not
    # reach it, so this is a colour of one window at a time
    check_pixel(focused_a, B_BORDER[0], B_BORDER[1],
                "focused 1: window 2's border", want=UNFOCUSED)

    check_pixel(clicked_b, A_BORDER[0], A_BORDER[1],
                "clicked 2: window 1's border", want=UNFOCUSED)
    check_pixel(clicked_b, B_BORDER[0], B_BORDER[1],
                "clicked 2: window 2's border", want=FOCUSED)
    check_pixel(clicked_b, OVERLAP[0], OVERLAP[1],
                "clicked 2: the overlap, now window 2", want=RED)

    # The decoration click kept the focus where it was
    check_pixel(clicked_border, B_BORDER[0], B_BORDER[1],
                "clicked border: window 2's border", want=FOCUSED)
    check_pixel(clicked_border, A_BORDER[0], A_BORDER[1],
                "clicked border: window 1's border", want=UNFOCUSED)
    # A click on the window that already has it is not a redraw of the scene
    fx.check_equal(clicked_border, clicked_again,
                   "a click on the focused window changed nothing")

    # The background click has nothing to focus, and it landed on the background
    check_pixel(clicked_empty, EMPTY[0], EMPTY[1], "the point clicked empty",
                want=BACKGROUND)
    check_pixel(clicked_empty, B_BORDER[0], B_BORDER[1],
                "clicked empty: window 2's border", want=FOCUSED)
    check_pixel(clicked_empty, A_BORDER[0], A_BORDER[1],
                "clicked empty: window 1's border", want=UNFOCUSED)

    # --- and back -----------------------------------------------------------------
    check_pixel(clicked_a, A_BORDER[0], A_BORDER[1],
                "clicked 1: window 1's border", want=FOCUSED)
    check_pixel(clicked_a, OVERLAP[0], OVERLAP[1],
                "clicked 1: the overlap, now window 1", want=WHITE)

    print("pointer: the click lands on the window the scene puts under it, and "
          "the focus follows")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("pointer_focus", main))
