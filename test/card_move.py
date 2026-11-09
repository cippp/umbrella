#!/usr/bin/env python3
"""A card that moves leaves nothing behind, and going back is exact.

The overview's zoom moves its cards every frame, so the damage a moved card
leaves is not a detail: a remnant at the old position or a gap at the new one
would be drawn over and over. This is `damage_on_move`'s shape on a card — move
it, capture, move it back, and compare the two ends byte for byte — with the
window hidden the whole time, so what is compared is the card's damage alone.

The window is opaque `101010` over a solid `00ff00` wallpaper, so both the card
and the background are asserted exactly on both renderers, and a remnant cannot
hide inside a range.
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
AWAY = (700, 60)

WINDOW = (0x10, 0x10, 0x10)
BACKGROUND = (0, 255, 0)


def at(point):
    return "%d %d %d %d" % (point[0], point[1], WIN_W, WIN_H)


def center(point):
    return (point[0] + WIN_W // 2, point[1] + WIN_H // 2)


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("border 0")
        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("spawn_client %s --size %dx%d --color 101010"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % START)

        compositor.ok("card 1 %s" % at(START))
        at_start = compositor.dump("-")
        compositor.ok("card 1 %s" % at(AWAY))
        away = compositor.dump("-")
        compositor.ok("card 1 %s" % at(START))
        back = compositor.dump("-")

    # The card is where it was asked to be, and the move changed the picture
    check_pixel(at_start, center(START)[0], center(START)[1],
                "%s: the card at its start" % renderer, want=WINDOW)
    check_pixel(away, center(AWAY)[0], center(AWAY)[1],
                "%s: the card at the new position" % renderer, want=WINDOW)
    check_pixel(away, center(START)[0], center(START)[1],
                "%s: the old position after the move" % renderer,
                want=BACKGROUND)
    check_pixel(at_start, center(AWAY)[0], center(AWAY)[1],
                "%s: the new position before the move" % renderer,
                want=BACKGROUND)
    fx.check_differs(at_start, away, "%s: the move changed the picture" % renderer,
                     minimum=2000)

    # The same rect reached the other way round is the same picture, byte for
    # byte: nothing of the first visit survived in the background
    fx.check_equal(at_start, back, "%s: moving the card back" % renderer)


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_move: a moved card leaves no remnant, on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_move", main))
