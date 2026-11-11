#!/usr/bin/env python3
"""The focus order: the window that had the focus takes the master column.

Tiling order and focus order are two lists, as they are in dwl (`m->clients` and
the focus stack): focusing a window does not re-tile the layout, and the master
column is the newest window until the newest window goes away. Then the column
belongs to the window that had the focus before it — the one a user would expect
to find in front, not simply the next one in creation order.

Three 200x150 windows, tiled, each a colour of its own so the test can name the
window in the master column by looking at it:

    3 (white)  |  2 (blue)
    3 (white)  |  1 (red)

* `focus 1` — the layout must not move; the master is still the white window;
* the white window is killed with SIGKILL — the master column is red now, and it
  has the focus, because that is the window that had it last. A compositor that
  picks the next window in tiling order puts the blue one there and fails.
"""

import os
import signal
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
BORDER = 4
# The same numbers as the tiling scenario: 55% of the width for the master
MASTER_W = int(WIDTH * 0.55)
STACK_H = HEIGHT // 2

BACKGROUND = (0, 255, 0)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
RED = (255, 0, 0)
BLUE = (0, 0, 255)
WHITE = (255, 255, 255)

# Where each window is once the layout is applied (and after the kill)
MASTER_CONTENT = (MASTER_W // 2, HEIGHT // 2)
STACK_TOP_CONTENT = (MASTER_W + (WIDTH - MASTER_W) // 2, STACK_H // 2)
STACK_BOTTOM_CONTENT = (MASTER_W + (WIDTH - MASTER_W) // 2, STACK_H + STACK_H // 2)

MASTER_BORDER = (1, 1)
STACK_BOTTOM_BORDER = (MASTER_W + 1, STACK_H + 10)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)

        # The white one is spawned last, so it is the newest and the master, and
        # it is started through a shell that writes its pid: that is the window
        # this scenario kills
        pid_path = os.path.join(compositor.runtime, "master.pid")
        for color in ("ff0000", "0000ff"):
            compositor.ok("spawn_client %s --size %dx%d --color %s"
                          % (CLIENT, WIN_W, WIN_H, color))
        compositor.ok("spawn_client sh -c 'echo $$ > %s; exec %s --size %dx%d "
                      "--color ffffff'" % (pid_path, CLIENT, WIN_W, WIN_H))
        for i in (1, 2, 3):
            compositor.ok("wait_mapped %d" % i)

        compositor.ok("layout tile")
        tiled = compositor.dump("-")
        check_pixel(tiled, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content", want=WHITE)
        check_pixel(tiled, STACK_TOP_CONTENT[0], STACK_TOP_CONTENT[1],
                    "the first stacked window", want=BLUE)
        check_pixel(tiled, STACK_BOTTOM_CONTENT[0], STACK_BOTTOM_CONTENT[1],
                    "the second stacked window", want=RED)

        # The oldest window takes the focus: the borders change, the layout does
        # not. A compositor with one list for both orders re-tiles here and the
        # master's content stops being white
        compositor.ok("focus 1")
        focused = compositor.dump("-")
        check_pixel(focused, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the master's content after the focus moved",
                    want=WHITE)
        check_pixel(focused, STACK_BOTTOM_BORDER[0], STACK_BOTTOM_BORDER[1],
                    "the focused stacked window's border", want=FOCUSED)
        check_pixel(focused, MASTER_BORDER[0], MASTER_BORDER[1],
                    "the master's border without the focus", want=UNFOCUSED)

        with open(pid_path) as f:
            pid = int(f.read().strip())
        os.kill(pid, signal.SIGKILL)

        deadline = time.monotonic() + 10
        after = focused
        while time.monotonic() < deadline:
            compositor.ok("settle")
            after = compositor.dump("-")
            if after["pixels"] != focused["pixels"]:
                break
        else:
            raise fx.ScenarioError("nothing changed after the client was killed")

        # The last focused window is the master now: red, not the blue one that
        # is next in tiling order, and it has the focus back with it
        check_pixel(after, MASTER_CONTENT[0], MASTER_CONTENT[1],
                    "the new master's content", want=RED)
        check_pixel(after, MASTER_BORDER[0], MASTER_BORDER[1],
                    "the new master's border", want=FOCUSED)
        check_pixel(after, STACK_TOP_CONTENT[0], STACK_TOP_CONTENT[1],
                    "the window that was left in the stack", want=BLUE)

    print("focus order: the window used last takes the master column when the "
          "master goes")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("focus_order", main))
