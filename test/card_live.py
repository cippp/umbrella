#!/usr/bin/env python3
"""A card follows the window: what it draws next, the card shows.

An overview is only useful if its cards are the windows as they are now, not as
they were when the overview opened. The compositor rebuilds a carded window's
card on every commit of that window (the window is hidden, but it keeps
drawing), and this is the check: the card is captured, the window changes its
content through SIGUSR1 — the one way a scenario changes a window without
depending on time — and the card is captured again.

The colour is opaque (`101010` against `20c020`), so the pixel is asserted
exactly rather than bounded: opaque colours match on both renderers. The final
comparison is against the window itself after `card_clear`, which is what makes
the claim "the card is the window" rather than "the card is a colour": if the
rebuild left one part behind or picked up the wrong buffer, the two frames are
not the same picture.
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
START = (200, 150)

FIRST = (0x10, 0x10, 0x10)
SECOND = (0x20, 0xc0, 0x20)

WALLPAPER = "checker 16 00ff00 00a000"


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("border 0")
        compositor.ok("set_wallpaper %s" % WALLPAPER)
        compositor.ok("spawn_client %s --size %dx%d --color 101010"
                      " --toggle 20c020" % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % START)
        compositor.ok("card 1 %d %d %d %d"
                      % (START[0], START[1], WIN_W, WIN_H))

        before = compositor.dump("-")
        # The signal is armed to be answered by the window's next commit, so the
        # capture after it cannot race the new buffer
        compositor.ok("signal_client 1 USR1 commit")
        after = compositor.dump("-")
        compositor.ok("card_clear")
        window = compositor.dump("-")

    center = (START[0] + WIN_W // 2, START[1] + WIN_H // 2)
    check_pixel(before, center[0], center[1],
                "%s: the card before the window drew again" % renderer,
                want=FIRST)
    check_pixel(after, center[0], center[1],
                "%s: the card after the window drew again" % renderer,
                want=SECOND)
    fx.check_differs(before, after,
                     "%s: the card followed the window" % renderer,
                     minimum=2000)
    fx.check_equal(after, window,
                   "%s: the live card is the window it shows" % renderer)


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_live: a card follows its window, on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_live", main))
