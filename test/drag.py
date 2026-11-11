#!/usr/bin/env python3
"""Super and a drag: move the window, Super and the right button: resize it.

dwl's mousebind: MODKEY+left calls moveresize(CurMove), MODKEY+right calls
moveresize(CurResize). Both float the window first — the layout would put a
tiled one back on the next arrange — and both move it by how far the pointer has
travelled since the press, not to where the pointer is, so the grab point stays
under the pointer.

One window, tiled, so it is the whole output:

    tiled                  after a move               after a resize from
                                                     the top-left corner
    4,4  +-----------+     204,154 +----------+      304,254 +---------+
         |   white   |             |  white   |              |  white  |
         +-----------+             +----------+              +---------+

* `pointer_press 100 100 left super`, `pointer_motion 300 250`, release: the
  window travelled by (200, 150) and its frame is at (200, 150);
* `pointer_press 300 200 right super`, `pointer_motion 400 300`, release: the
  grab was in the top left half, so that corner follows the pointer and the
  window is 100 px smaller on both sides — its origin is (304, 254) and the
  place the corner occupied is empty screen.

The controls are the two "empty" points: nothing was there before the move or
the resize, and a compositor that ignored the drag leaves the window covering
them.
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
BORDER = 4

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("layout tile")

        tiled = compositor.dump("-")
        check_pixel(tiled, 1, 1, "the window's border before the drag",
                    want=FOCUSED)

        # A move: the grab is at (100,100) and the pointer goes to (300,250), so
        # the window's box, which was (4,4), is at (204,154)
        compositor.ok("pointer_press 100 100 left super")
        compositor.ok("pointer_motion 300 250")
        compositor.ok("pointer_release left")
        moved = compositor.dump("-")
        check_pixel(moved, 200 + 1, 150 + 1, "the window's border after the move",
                    want=FOCUSED)
        check_pixel(moved, 300, 200, "the window's content after the move",
                    want=WHITE)
        check_pixel(moved, 1, 1, "where the window was before the move",
                    want=BACKGROUND)

        # A resize from the top left corner: the pointer travels (100,100) and
        # that corner follows it, so the window's origin moves and it shrinks
        compositor.ok("pointer_press 300 200 right super")
        compositor.ok("pointer_motion 400 300")
        compositor.ok("pointer_release right")
        resized = compositor.dump("-")
        check_pixel(resized, 300 + 1, 250 + 1,
                    "the window's border after the resize", want=FOCUSED)
        check_pixel(resized, 600, 500, "the window's content after the resize",
                    want=WHITE)
        check_pixel(resized, 204, 154, "where the window's corner was",
                    want=BACKGROUND)

    print("drag: Super moves the window and Super with the right button resizes "
          "it")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("drag", main))
