#!/usr/bin/env python3
"""dwl's `tests/scenarios/damage_on_move.yaml`, run on umbrella.

A translucent window is moved, dumped, moved somewhere else, dumped, and moved
back — and the last capture has to be identical to the first, byte for byte.
Anything the move left behind at the old position, any gap at the new one, or a
buffer that was not re-rendered from scratch shows up as a difference.

Two dwl steps are absent because nothing here needs them:

  * `set_wallpaper`: the background is solid green already;
  * `resize`: the client is asked for its size at spawn, which is the same state
    without a second command (dwl reshapes a floating window after spawning it
    at the size of its surface).

As in dwl, the window is `10101080`: translucent grey, so the compositor has to
blend it with the background and a stale composite cannot pass for a fresh one.

One assertion dwl's file does not have — the description there is "no remnants
at the old position", and `differs` alone cannot see a remnant, since a picture
with a leftover window at the old place differs from the first capture as well.
The old position is therefore read directly in the second capture.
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
START = (100, 100)
AWAY = (700, 380)

BACKGROUND = (0, 255, 0)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % START)
        at_start = compositor.dump("-")

        compositor.ok("move 1 %d %d" % AWAY)
        away = compositor.dump("-")

        compositor.ok("move 1 %d %d" % START)
        back = compositor.dump("-")

    for name, image in (("at %d,%d" % START, at_start),
                        ("at %d,%d" % AWAY, away),
                        ("back", back)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The window is where it was asked to be, and the capture is not a fluke of
    # the same picture twice
    fx.check_differs(at_start, away, "the move changed the picture", minimum=1000)

    # No remnant at the old position: the background and only the background,
    # a few pixels inside where the window and its border used to be
    check_pixel(away, START[0] + WIN_W // 2, START[1] + WIN_H // 2,
                "the old position after the move", want=BACKGROUND)
    # No gap at the new one: the window is there, and it is translucent over the
    # green — a range, not an exact colour, because how the alpha is blended is
    # the renderer's business (this tree's Vulkan side composites in linear
    # light, which moves the same 50% grey to another sRGB value)
    check_pixel(away, AWAY[0] + WIN_W // 2, AWAY[1] + WIN_H // 2,
                "the window at its new position", low=(0, 100, 0),
                high=(60, 230, 60))

    # And the same state reached the other way round is the same picture
    fx.check_equal(at_start, back, "moving back")

    print("damage_on_move: the old position is clean and moving back is exact")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("damage_on_move", main))
