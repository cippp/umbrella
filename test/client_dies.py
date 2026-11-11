#!/usr/bin/env python3
"""A client that dies takes its frame with it.

A window that goes away without asking — a crash, a `kill`, a client that
segfaults after mapping — is not an unmap: its surface, and the scene tree
wlroots built for it, are destroyed. The border, the shadow and the blur are
this compositor's own nodes, in a group this compositor made, and nothing else
destroys that group. Left behind, they are a frame around nothing: the window is
gone and its blue outline stays drawn over whatever was behind it, which is what
a session showed after a terminal crashed.

Two windows, the second one alive: the checks say the dead one's frame is gone
and the other one's is not.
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
DOOMED = (100, 100)
SURVIVOR = (400, 100)

FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)

# On the border, four pixels outside a window: below its bottom edge
DOOMED_BORDER = (DOOMED[0] + WIN_W // 2, DOOMED[1] + WIN_H + 2)
SURVIVOR_BORDER = (SURVIVOR[0] + WIN_W // 2, SURVIVOR[1] + WIN_H + 2)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        # The pid is what makes a death possible on purpose: `exec` keeps the
        # process `spawn_client` matched the window to, and the scenario kills it
        pid_path = os.path.join(compositor.runtime, "doomed.pid")
        compositor.ok("spawn_client sh -c 'echo $$ > %s; exec %s --size %dx%d "
                      "--color ffffff'" % (pid_path, CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % DOOMED)

        compositor.ok("spawn_client %s --size %dx%d --color ff0000"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % SURVIVOR)

        alive = compositor.dump("-")

        with open(pid_path) as f:
            pid = int(f.read().strip())
        os.kill(pid, signal.SIGKILL)

        # The compositor hears the socket close, not a request: poll for the
        # frame in which the damage of the destroyed nodes was committed
        deadline = time.monotonic() + 10
        dead = alive
        while time.monotonic() < deadline:
            compositor.ok("settle")
            dead = compositor.dump("-")
            if dead["pixels"] != alive["pixels"]:
                break
        else:
            raise fx.ScenarioError("nothing changed after the client was killed")

    # Window 2 mapped last, so it has the focus: the border of the one about
    # to die is the unfocused grey, which is also what says the kill does not
    # take the focus from the window that keeps it
    check_pixel(alive, DOOMED_BORDER[0], DOOMED_BORDER[1],
                "the border of the window about to die", want=UNFOCUSED)
    check_pixel(alive, DOOMED[0] + 10, DOOMED[1] + 10, "the window about to die",
                want=WHITE)

    # The dead window is entirely gone: the frame that was around it included
    check_pixel(dead, DOOMED_BORDER[0], DOOMED_BORDER[1],
                "the border of the dead window", want=BACKGROUND)
    check_pixel(dead, DOOMED[0] + 10, DOOMED[1] + 10, "the dead window",
                want=BACKGROUND)
    check_pixel(dead, DOOMED[0] - 2, DOOMED[1] + 10,
                "the left border of the dead window", want=BACKGROUND)

    # And the window that is still there kept everything
    check_pixel(dead, SURVIVOR_BORDER[0], SURVIVOR_BORDER[1],
                "the surviving window's border", want=FOCUSED)
    check_pixel(dead, SURVIVOR[0] + 10, SURVIVOR[1] + 10,
                "the surviving window", want=(255, 0, 0))

    print("client dies: the frame goes with the window, and only that window's")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("client_dies", main))
