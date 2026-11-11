#!/usr/bin/env python3
"""A tiled window that dies gives its frame and its space back.

A client that goes away without asking — a crash, a `kill -9`, a terminal that
segfaults — is not a tile that left: its surface, the scene tree wlroots built
for it and the group this compositor made for its effects are all destroyed.
Two things have to follow, and neither is a redraw: the frame the window had
(the border, and the shadow if it had one) has to be gone, or it stays drawn
over whatever is behind it, and the layout has to close the gap, or the space
of the dead window stays empty until something else maps.

Two windows, tiled: the newest is the master column on the left, the other one
fills the right column. Then the stacked one is killed with SIGKILL, which the
compositor only hears as its socket closing:

    800x600 output
    +---------------------+----------------+        +---------------------+
    |  master  (blue)     |  doomed (grey) |   →    |  master, full width |
    +---------------------+----------------+        +---------------------+

    before: 4+432+4 | 4+352+4          after: 4+792+4, one window

The points tell them apart, and each fails for a different mistake:

* under where the dead window's left border was the survivor's content is white
  once the layout re-arranged; a layout that did not re-arrange leaves the
  wallpaper green there;
* the survivor's right border sits at the output's edge, where it only reaches
  when the window is the whole output;
* the survivor's own border is still the focus colour, so the kill did not cost
  it the focus.

The tiled state alone cannot tell an orphan frame from none: the survivor ends
up over the whole output, so it covers whatever the dead window left in the
scene. That is why the last phase stops tiling and moves the survivor out of the
way — the place the dead window had is empty screen then, and a border the
compositor forgot to destroy shows up there. `client_dies` makes the same check
in a floating layout, where nothing covers it.

The client is started through `sh` so the scenario knows the pid it has to
kill: `exec` keeps the process the window was matched to.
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
# 55% of the width, the layout's master column, is where the doom stops
MASTER_W = int(WIDTH * 0.55)

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)

# The first window is the oldest, so it is the one in the stack
DOOMED = 1


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("border %d" % BORDER)

        pid_path = os.path.join(compositor.runtime, "doomed.pid")
        compositor.ok("spawn_client sh -c 'echo $$ > %s; exec %s --size %dx%d "
                      "--color ffffff'"
                      % (pid_path, CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped %d" % DOOMED)
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")

        # The reply is the last configure acked, so this dump is the tiled state
        compositor.ok("layout tile")
        before = compositor.dump("-")

        # The stacked window is the oldest one, and its left border is the line
        # between the columns
        check_pixel(before, MASTER_W + 1, 150, "the doomed window's left border",
                    want=UNFOCUSED)
        check_pixel(before, MASTER_W + WIN_W // 2, 150, "the doomed window",
                    want=WHITE)
        check_pixel(before, 1, 1, "the master's border", want=FOCUSED)

        with open(pid_path) as f:
            pid = int(f.read().strip())
        os.kill(pid, signal.SIGKILL)

        # The compositor hears the socket close, not a request: poll for the
        # frame in which the dead nodes' damage was committed
        deadline = time.monotonic() + 10
        after = before
        while time.monotonic() < deadline:
            compositor.ok("settle")
            after = compositor.dump("-")
            if after["pixels"] != before["pixels"]:
                break
        else:
            raise fx.ScenarioError("nothing changed after the client was killed")

        # Where the dead window's border was: the survivor's content, because the
        # layout closed the gap. Grey is a frame left behind, green is a gap
        check_pixel(after, MASTER_W + 1, 150,
                    "the dead window's left border", want=WHITE)
        check_pixel(after, MASTER_W + WIN_W // 2, 150,
                    "where the dead window was", want=WHITE)

        # The survivor is the whole output now, frame included
        check_pixel(after, WIDTH - 2, 300, "the survivor's right border",
                    want=FOCUSED)
        check_pixel(after, WIDTH // 2, HEIGHT - 2,
                    "the survivor's bottom border", want=FOCUSED)
        check_pixel(after, 1, 1, "the survivor's top left corner", want=FOCUSED)
        check_pixel(after, 200, HEIGHT // 2, "the survivor's content", want=WHITE)

        # Nothing of the dead window is left in the scene, not just covered by
        # the survivor: with the survivor out of the way the place it had is
        # empty screen. A frame that was not destroyed is drawn there instead
        compositor.ok("layout float")
        compositor.ok("move 2 100 500")
        empty = compositor.dump("-")
        check_pixel(empty, MASTER_W + 1, 150,
                    "the dead window's left border, uncovered", want=BACKGROUND)
        check_pixel(empty, MASTER_W + WIN_W // 2, 150,
                    "where the dead window was, uncovered", want=BACKGROUND)

    print("tile client dies: the frame goes with the window and the layout closes "
          "the gap")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("tile_client_dies", main))
