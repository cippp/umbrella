#!/usr/bin/env python3
"""A translucent window over a wallpaper: the same bytes on both renderers.

Compositing a translucent colour on top of another one is the case the two
renderers disagreed on, and the fork's answer is to composite in the display
space on both — the space the target is encoded in — instead of linear light on
Vulkan and display space on GLES2 (`docs/design-decisions/
renderer-divergences.md`). This scenario is the measurement of that contract:
the same scene captured once per renderer and compared byte for byte.

The scene is chosen so that each way the contract can break has its own probe,
and not only the frame comparison:

  * a 50% white window (`80808080`, premultiplied, which is how `test-toplevel`
    writes the colour it is given) over a solid green wallpaper. Averaging the
    two halves — display space — gives `(128, 255, 128)`, and the window's own
    probe fails on anything else: linear light, which is what Vulkan drew before
    this, gives `(186, 255, 186)`;
  * the wallpaper beside the window is opaque and has to come out exactly as it
    was asked for, `(0, 255, 0)`. A draw whose values are decoded and not
    encoded again darkens it, which is the other half of the same mistake and
    does not show at the window's probe;
  * a second capture, of a mid-tone wallpaper (`fe1e2e`) with no window on it:
    its dark channel is 30, and an extra gamma round trip takes it to 0 long
    before the bright channels move.

The two renderers are expected to draw the same bytes; the numbers are the ones
the contract names, so a change of colour space on either side fails the
window's probe and the frame comparison together.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel, pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 150, 400, 300
# The probe is well inside the window, a border's width away from its edges
PROBE = (WIN_X + WIN_W // 2, WIN_Y + WIN_H // 2)
# Beside the window, on the wallpaper
OUTSIDE = (WIDTH - 40, HEIGHT - 40)

GREEN = (0, 255, 0)
# 50% white over the green wallpaper, in display space: the two halves averaged
BLEND = (128, 255, 128)
# A mid tone of the second wallpaper, and the same colour as a raw byte trio
MID = "fe1e2e"
MID_BYTES = (0xfe, 0x1e, 0x2e)


def capture(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("border 0")
        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("spawn_client %s --size %dx%d --color 80808080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    check_pixel(image, PROBE[0], PROBE[1],
                "%s: the middle of the translucent window" % renderer,
                want=BLEND)
    check_pixel(image, OUTSIDE[0], OUTSIDE[1],
                "%s: the wallpaper beside the window" % renderer,
                want=GREEN)
    return image


def mid_tone(renderer):
    """The wallpaper on its own, with no window: the colour as it was given."""
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("set_wallpaper solid %s" % MID)
        compositor.ok("settle")
        image = compositor.dump("-")
    got = pixel(image, WIDTH // 2, HEIGHT // 2)
    if got != MID_BYTES:
        raise fx.ScenarioError("%s: the wallpaper %s is %s, expected %s"
                               % (renderer, MID, got, MID_BYTES))


def main():
    gles2 = capture("gles2")
    vulkan = capture("vulkan")
    # The whole frame: the window, its edges and the wallpaper around it. A
    # difference of one byte is the finding, not a tolerance
    fx.check_equal(gles2, vulkan, "the two renderers draw the same window")

    mid_tone("gles2")
    mid_tone("vulkan")

    print("translucent_parity: a translucent window over a wallpaper is the "
          "same bytes on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("translucent_parity", main))
