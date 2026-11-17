#!/usr/bin/env python3
"""dwl's `tests/scenarios/damage_blur.yaml`, run on umbrella, without the case
dwl writes for `resize` (umbrella has no command that resizes a window).

A blur node re-reads the pixels around it, so the damage of the frame has to be
extended, otherwise a partial render leaves the blur of an older state on
screen. Every case does the same thing: perform an action, capture the frame
*without* redrawing everything (`dump_partial` commits with one pixel of damage,
so the buffer keeps what the action's own damage rendered) and compare it with a
complete render of the same state. `dump` alone cannot do this: it damages the
whole screen first, so it only ever sees complete frames.

Cases:

  * the popup above the blurred window closes (damage in the node interior,
    where the blur must be re-sampled, not read from itself — it goes first,
    because while it is open it covers the window);
  * an opaque window moves away from beside the blurred one: its damage falls
    entirely outside the node, in the ring the blur samples, so nothing else
    touches the node and the whole case rests on the ring rule;
  * the blurred window moves.

What the three cases do not all prove: the move damages the node's whole box
anyway, and a state with the whole box damaged re-blurs correctly whatever the
ring rule says — so it guards the behaviour against regressions, it does not
demonstrate the ring-only damage. Only the second case fails on the ring rule
alone; the first fails as soon as the blur is not re-rendered under damage that
reaches it. Both were measured against the removal of the extension (a
`continue` at the top of the blur branch of `scene_output_extend_blur_damage()`),
and the numbers are in the comments at the assertions.

The popup is the size of the window, like dwl's `test_window`: the blur then has
to be re-sampled across the whole node, and the part of the assertion region
that only the popup's own damage touched is small.

The effects are dwl's test configuration's: blur 2 passes at radius 8, shadow
sigma 8, radius 12. `set_blur_xray` has no counterpart here because it is not
needed: a blur node of this fork samples the scene below it, never a cached
bottom layer, which is the state dwl's scenario asks for with `set_blur_xray 0`.
`set_wallpaper`, `float` and `resize` are absent for the same reasons as in the
other ported scenarios.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_equals, check_region_within

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720

# The blurred window, and where it moves to
BLUR_X, BLUR_Y, BLUR_W, BLUR_H = 400, 180, 400, 300
BLUR_MOVED_X, BLUR_MOVED_Y = 660, 300
# The opaque window that starts beside the blurred one, entirely outside it but
# inside the ring its blur samples, and moves out of that ring
BEHIND_X, BEHIND_Y, BEHIND_SIZE = 806, 300, 120
BEHIND_MOVED_X = 1000
# The popup covers the window, like dwl's menu: the whole node has to be
# re-blurred under it
POPUP = (BLUR_X, BLUR_Y, BLUR_W, BLUR_H)
# dwl's rectangles: the window and its ring, the band next to the window that
# left, and the old and new position of the blurred window
POPUP_RECT = (320, 100, 560, 460)
RING = (710, 250, 100, 240)
MOVED = (320, 100, 820, 580)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 2 8 shadow 8 radius 12")
        # The opaque window first: it stays below the blurred one
        compositor.ok("spawn_client %s --size %dx%d --color ff00ff"
                      % (CLIENT, BEHIND_SIZE, BEHIND_SIZE))
        compositor.ok("spawn_client %s --size %dx%d --color 10101080 --toggle"
                      " ff0000 --popup --popup-toggle"
                      % (CLIENT, BLUR_W, BLUR_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("wait_popups 1")
        compositor.ok("move 1 %d %d" % (BEHIND_X, BEHIND_Y))
        compositor.ok("move 2 %d %d" % (BLUR_X, BLUR_Y))

        # Complete frames before the first change, so both buffers of the
        # swapchain hold this state and the untouched pixels of a partial frame
        # come from a complete render of it
        compositor.ok("settle")
        before = compositor.dump("-")
        compositor.dump("-")

        # 1. The popup disappears. The wait is on the compositor's count of
        #    popups, not on a frame: the client's change arrives asynchronously
        compositor.ok("signal_client 2 USR1")
        compositor.ok("wait_popups 0")
        popup_partial = compositor.dump_partial("-")
        compositor.ok("settle")
        popup_full = compositor.dump("-")

        # 2. The window beside the blurred one leaves: its damage falls
        #    entirely outside the node, in the ring the blur reads. Nothing else
        #    touches the node, so the blur has to re-render around the damage
        #    and the pixels it samples have to be held aside
        compositor.ok("move 1 %d %d" % (BEHIND_MOVED_X, BEHIND_Y))
        ring_partial = compositor.dump_partial("-")
        compositor.ok("settle")
        ring_full = compositor.dump("-")

        # 3. The blurred window moves: old and new position, plus the ring
        compositor.ok("move 2 %d %d" % (BLUR_MOVED_X, BLUR_MOVED_Y))
        move_partial = compositor.dump_partial("-")
        compositor.ok("settle")
        move_full = compositor.dump("-")

    for name, image in (("before", before), ("popup_partial", popup_partial),
                        ("popup_full", popup_full), ("ring_partial", ring_partial),
                        ("ring_full", ring_full), ("move_partial", move_partial),
                        ("move_full", move_full)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The popup was on screen and it closed: the two states differ where it was
    fx.check_region_differs(before, popup_full, POPUP,
                            "the popup is gone", minimum=20.0)

    # MAE 0.04, max_delta 10, no pixel over 8 with the code in place; with the
    # extension removed the same region goes to max_delta 76 (the blur of the
    # old state left under the closed popup), which the limits below catch. The
    # 10 is a pixel on the window's rounded edge, where the blur meets the cut
    # out corner and rounds differently
    check_region_within(popup_partial, popup_full, POPUP_RECT,
                        "the popup's area was redrawn with the blur behind it")
    # MAE 0.00, max_delta 0 here; MAE 0.39, max_delta 24 and 1.5% of the pixels
    # over 8 with the extension removed: the blur of the edge of the window,
    # still sampling the one that left
    check_region_within(ring_partial, ring_full, RING,
                        "the ring of the blur was redrawn")
    # Equal in both builds, and kept as a regression guard: a move damages the
    # whole box of the node, so it never depended on the ring rule
    check_region_equals(move_partial, move_full, MOVED,
                        "the moved blur was redrawn")

    print("damage_blur: the blur was re-rendered around every damage")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("damage_blur", main))
