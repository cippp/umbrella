#!/usr/bin/env python3
"""The same blur drawn by both renderers, with nothing drawn over it.

The old item was "GLES2/Vulkan parity for the blur", and the reason it could not
be answered is that every blur in this compositor sits under something: a window
whose alpha is composited over it, a popup's parent, a layer surface. That
composition used to be the part the two renderers drew differently — Vulkan in
linear light, GLES2 in display space
(`docs/design-decisions/renderer-divergences.md`) — so a capture of a window
over a blur measured the composition first and the blur second. The renderers
are in one colour space now, but this scenario is still the one that isolates
the blur: `blur_rect` is a blur node of its own, over the checker wallpaper,
with no surface above it. What the output shows inside the rectangle is the
blur, and only the blur.

The parity assertion alone would be worthless, and that is measured, not
asserted: with the blur turned off, both renderers draw the untouched checker and
agree byte for byte (MAE 0.00, `max_delta` 0). Parity therefore has to be read
together with the numbers that say a blur happened at all — the mean is the
average of the two checker colours, the spread is small because the 16 px cells
are gone, and a whole Kawase pass missing leaves a wave that shows up as a much
wider spread:

    3 passes  mean 127.50/255/127.50  std 0.50  range 1   (GLES2)
              mean 127.04/255/127.04  std 0.20  range 1   (Vulkan)
    1 pass    std 46.74              range 167            (GLES2)
    0 passes  std 127.50             range 255            (both)

So the bands below fail a blur that stopped drawing, and the parity check fails a
blur that started compositing differently; neither can pass on its own.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_stats, check_region_within, region_stats

EXE = os.path.abspath(sys.argv[1])
# No client is spawned: the window would be the thing covering the blur
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
RECT = (300, 200, 600, 300)
# A band of the wallpaper beside the blur rect, which the blur must not reach
OUTSIDE = (60, 60, 200, 100)

PASSES, RADIUS = 3, 5
CELL = 16
GREEN, WHITE = (0x00, 0xff, 0x00), (0xff, 0xff, 0xff)

# Per channel: the mean of the two checker colours rounded through the blur, and
# how much a 3-pass Kawase blur of 16 px cells still varies. Measured above; the
# mean bandwidth is a few steps wide so driver rounding is not what fails, and
# 1 pass (std 47) or no blur (std 127, range 255) is far outside it. Green is
# the channel both colours share, so it stays where the blur put it.
MEAN = (0x00 + 0xff) // 2
MEAN_TOLERANCE = 4
MEAN_MIN = (MEAN - MEAN_TOLERANCE, 0xff, MEAN - MEAN_TOLERANCE)
MEAN_MAX = (MEAN + MEAN_TOLERANCE, 0xff, MEAN + MEAN_TOLERANCE)
STD_MAX = (1.0, 0.0, 1.0)
RANGE_MAX = (4, 0, 4)


def capture(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("set_effects blur %d %d shadow 0 radius 0"
                      % (PASSES, RADIUS))
        compositor.ok("set_wallpaper checker %d %02x%02x%02x %02x%02x%02x"
                      % ((CELL,) + GREEN + WHITE))
        compositor.ok("blur_rect %d %d %d %d" % RECT)
        compositor.ok("settle")
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    # The blur is there, and it is a blur of the checker: the cells are gone and
    # the colour between the two of them is what is left
    check_region_stats(image, RECT, "%s: the blur of the checker" % renderer,
                       mean_min=MEAN_MIN, mean_max=MEAN_MAX,
                       std_max=STD_MAX, range_max=RANGE_MAX)
    # ...inside the rectangle only: the wallpaper beside it keeps its cells, so
    # a node that covered the output, or one drawn after the wallpaper was
    # damaged, cannot hide behind the same numbers
    outside = region_stats(image, OUTSIDE)["range"]
    if max(outside) < 200:
        raise fx.ScenarioError("%s: the wallpaper outside the blur rectangle "
                               "is blurred too: range %s, expected the "
                               "checker's own 255" % (renderer, outside))
    return image


def main():
    gles2 = capture("gles2")
    vulkan = capture("vulkan")

    # The whole frame, not just the rectangle: outside it the two renderers draw
    # the same wallpaper bytes, and inside it they draw the same blur. Measured
    # with the code in place: MAE 0.06, max_delta 1, no pixel off by more than 8.
    check_region_within(gles2, vulkan, (0, 0, WIDTH, HEIGHT),
                        "the two renderers draw the same blur",
                        mae=0.5, max_delta=2, frac_over_8=0.0)


if __name__ == "__main__":
    fx.run("blur_parity", main)
