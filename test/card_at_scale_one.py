#!/usr/bin/env python3
"""A card at the window's own rect is the window, picture for picture.

An overview is made of cards: a window's content as a scene buffer the
compositor places and sizes itself (docs/design-decisions/
overview-scales-in-the-wm.md). The zoom is that size changing every frame, so
the property the whole thing rests on is that at scale 1 — the card's
destination size equal to the window's — nothing is resampled, shifted or
rounded: the frame is the frame the window would have drawn.

That is what this checks, on both renderers, and the ways it can fail are real
ones rather than hypothetical:

  * a card that is not drawn at all leaves the wallpaper where the window was,
    and the first comparison is against the window — so it fails;
  * a destination size that is off by a pixel, or a buffer placed with the wrong
    anchor, moves the pattern of the wallpaper seen through the window, which is
    why the background is a checker and the window is translucent (`10101080`):
    a flat window over a flat background would hide both;
  * an implementation that ignores the size would answer `card ... 200 150` with
    the full window, so the half-size capture below would not differ, and its
    `differs` assertion would fail.

The half-size card then has two jobs: it proves the size came from the command
(a card that ignored it would still be the window), and it says where the
window's own pixels are — outside the card, the checker is untouched.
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

# The checker the window is over: 16 px cells, so a shift of one pixel moves the
# pattern under the translucent window by a sixteenth of a cell and shows up
# even in the composite, not only at the window's edge
WALLPAPER = "checker 16 00ff00 00a000"


def card_rect(width, height):
    return "%d %d %d %d" % (START[0], START[1], width, height)


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        # No border: a card is a window's content, and the decorations are the
        # compositor's, not the card's (an overview hides them) — with one on,
        # the window and its card differ by the border and nothing else could
        # be checked about them
        compositor.ok("border 0")
        compositor.ok("set_wallpaper %s" % WALLPAPER)
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % START)

        window = compositor.dump("-")
        compositor.ok("card 1 %s" % card_rect(WIN_W, WIN_H))
        card = compositor.dump("-")
        compositor.ok("card 1 %s" % card_rect(WIN_W // 2, WIN_H // 2))
        half = compositor.dump("-")
        compositor.ok("card_clear")
        back = compositor.dump("-")

    fx.check_equal(window, card,
                   "%s: a card at the window's rect" % renderer)
    fx.check_differs(window, half,
                     "%s: half the size is a different picture" % renderer,
                     minimum=2000)

    # The card honours the width and height it was given: the bottom-right of
    # the window's rect is outside the half-size card, and there the wallpaper
    # is the wallpaper
    check_pixel(half, START[0] + WIN_W - 20, START[1] + WIN_H - 20,
                "%s: outside the half-size card" % renderer,
                low=(0, 100, 0), high=(60, 255, 60))

    # Nothing is asserted about the inside of the half-size card beyond the
    # `differs` above: the window is one flat colour, so there the card is a
    # blend of grey and checker whose value is the renderer's (linear light on
    # Vulkan), and the question this test asks — that at scale 1 nothing is
    # resampled — is answered by the exact comparison, not by a range.

    fx.check_equal(window, back, "%s: the window comes back" % renderer)

    return card


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_at_scale_one: a card at scale 1 is the window on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_at_scale_one", main))
