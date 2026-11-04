#!/usr/bin/env python3
"""dwl's `tests/scenarios/surface_change.yaml`, run on fx-test — and the one dwl
cannot write: the frame is captured *partially*.

A translucent window is told to commit a buffer of another color (SIGUSR1, the
`signal_client` command) and the next frame has to show the new content without
anything else changing. Two failures are the point: damage too small (the window
does not refresh, or refreshes in part) and damage too large (blur and shadow
recomputed over the whole screen).

dwl compares two complete frames, which can only ever show that both renders of
the same state agree — a full render redraws the window whatever the damage said.
Here the second capture is `dump_partial`: it commits with one pixel of damage,
so every pixel outside the damage keeps what the last complete frame left in
that buffer. Two assertions become possible instead of one:

  * the window's own box in the partial frame has to equal the complete frame of
    the same state, which it only does if the compositor's own damage covered it;
  * the rest of the frame has to be identical to the earlier complete one, which
    it only is if the damage did not leak.

The second is weak on its own: repainting an unchanged area of the scene gives
the same pixels. It is kept because it is dwl's assertion, and because it fails
when the effects recompute from something stale.

Two complete frames are taken before the change, so every buffer of the swapchain
holds the same picture: the untouched pixels of the partial frame come from a
complete render, not from an older one or from a buffer never used.

The window is `10101080` like dwl's, translucent gray over the green background,
so a stale composite cannot pass for a fresh one. `set_wallpaper`, `float` and
`resize` are absent for the same reasons as in the other ported scenarios, and
the effects are dwl's test configuration's: blur 2 passes at radius 8, shadow
sigma 8, radius 12 — the damage of the effects is what could leak.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_differs, check_region_equals, check_region_within

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 100, 400, 300

# The window's own box: what the client's commit has to damage
WINDOW = (WIN_X, WIN_Y, WIN_W, WIN_H)
# Far from the window, its shadow and any blur of them
AWAY = (700, 450, 500, 200)
# Inside the window, a few pixels off the border
INTERIOR = (150, 150, 300, 200)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 2 8 shadow 8 radius 12")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --toggle c0303080" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # Two complete frames, so both buffers of the swapchain hold this state
        compositor.ok("settle")
        compositor.dump("-")
        before = compositor.dump("-")

        # The client commits a buffer of another color; `commit` makes the
        # command answer at that commit, not at a frame, so that the frame the
        # partial capture renders is the one with the change's own damage. The
        # wait is armed before the signal is sent: arming it afterwards races
        # with the commit the signal causes, which can arrive in between
        compositor.ok("signal_client 1 USR1 commit")

        partial = compositor.dump_partial("-")
        # And a complete frame of the same state, to compare the partial one with
        complete = compositor.dump("-")

    for name, image in (("before", before), ("partial", partial),
                        ("complete", complete)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The change arrived at all: the two complete frames differ in the window
    check_region_differs(before, complete, INTERIOR,
                         "the new buffer is on screen", minimum=20.0)

    # Damage small enough: the compositor's own damage covered the whole window,
    # so the partial frame shows the new content everywhere inside it. A damage
    # that stopped at part of the box leaves the old buffer in the rest
    #
    # Not exact, and it cannot be while the blur is on: the blur samples the
    # pixels around it, and in the partial frame the ones outside the damage are
    # the previous composite rather than a fresh backdrop. Measured here: MAE
    # 0.34 / max_delta 6 on Vulkan, MAE 0.59 / max_delta 10 on GLES2 (a pixel on
    # the window's rounded edge), no pixel over 8 on either. A window that did
    # not refresh is 100 apart, which no limit here allows
    check_region_within(partial, complete, WINDOW,
                        "the natural damage covered the window",
                        mae=1.0, max_delta=12, frac_over_8=0.001)

    # Damage large enough: nothing outside the window changed
    check_region_equals(before, partial, AWAY,
                        "the damage stayed inside the window")

    print("surface_change: the window refreshed and the damage stayed inside it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("surface_change", main))
