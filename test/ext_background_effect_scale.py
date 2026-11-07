#!/usr/bin/env python3
"""ext-background-effect-v1: the blur region at a fractional scale.

A blur region is in the surface's own coordinates, and those are logical: at
scale 1.5 one unit of them is 1.5 device pixels, while the capture is made of
device pixels. So the rectangle the client asked for is not the rectangle to
look at in the capture, it is that rectangle times the scale — and a compositor
that confuses the two blurs a rectangle of the wrong size, which one capture
shows twice:

- a band just inside the region's right edge must still be a blur of the
  checkerboard. If the region's coordinates were taken as device pixels, the
  node would be two thirds of the size it should be and that band would be the
  raw pattern;
- a band just outside it must be the checkerboard as if nothing blurred, to the
  last byte. If the region were scaled twice — the mistake of multiplying a
  rectangle that is already logical — the blur would reach past the edge and the
  band would not be raw.

The same window carries the other half of the conversion, a corner radius: 12
logical pixels is 12 device pixels at scale 1 and 18 at scale 1.5. Counting the
window's pixels in a 36x36 square at the window's corner is how the two are
told apart — a radius that is not scaled puts the same number in both captures,
and the round corner takes about 40 pixels more out of the square at the larger
scale.

The client asks for the scale with `--fractional-scale`, so its buffer scale is
the compositor's own preferred one (1.5 becomes 2, which is a toolkit's answer)
and not something the scenario pinned down; `output_scale 1.5` is what sets it.
The corner is measured with the blur off, because the region's samples would
otherwise be one more thing between the window and the wallpaper.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import (check_region_differs, check_region_stats,
                        check_region_within)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 640, 400
WIN_W, WIN_H = 200, 150
WIN_X, WIN_Y = 100, 100

# One logical unit of the output is this many device pixels
SCALE = 1.5
# The window's origin in the capture at that scale
CAP_X, CAP_Y = int(WIN_X * SCALE), int(WIN_Y * SCALE)

REGION = (20, 20, 100, 60)
RADIUS = 12

# The rectangle to look at the blur in: the region's, a few pixels inside
INSIDE = (int(CAP_X + (REGION[0] + 10) * SCALE),
          int(CAP_Y + (REGION[1] + 10) * SCALE),
          int(80 * SCALE), int(40 * SCALE))
# The band at the region's right edge, inside it (the region is 100 logical wide,
# so its edge is 150 pixels to the right of the window's), and the same band just
# past it
BAND_Y = int(CAP_Y + 40 * SCALE)
BAND_H = int(20 * SCALE)
BAND_INSIDE = (int(CAP_X + (REGION[0] + REGION[2]) * SCALE) - 20, BAND_Y, 16,
               BAND_H)
BAND_OUTSIDE = (int(CAP_X + (REGION[0] + REGION[2]) * SCALE) + 20, BAND_Y, 16,
                BAND_H)

# The corner square to count the window in, in device pixels, and what the two
# radii (12 device and 18 device) leave of it: 1296 - R^2 * (1 - pi / 4)
CORNER = 36
CORNER_ONE = 1269
CORNER_FRACTIONAL = 1234

# The wallpaper's two colours: anything else inside the window's square is the
# window
WALLPAPER = ((0, 255, 0), (255, 255, 255))


def capture(scale):
    """One compositor, one window: the capture with the blur region as the client
    asked for it, and the same frame with the blur off."""
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5")
        compositor.ok("set_effects radius %d" % RADIUS)
        # Neither of these belongs at the window's corner: a shadow would put its
        # own pixels there, and a border is a ring outside the radius
        compositor.ok("set_effects shadow 0")
        compositor.ok("border 0")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("output_scale %s" % scale)
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      " --blur-region %d,%d,%d,%d --fractional-scale"
                      % ((CLIENT, WIN_W, WIN_H) + REGION))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        with_effect = compositor.dump("-")

        compositor.ok("set_effects blur 0 0")
        without = compositor.dump("-")

    return with_effect, without


def corner_pixels(image, scale):
    """How much of the window is left in the square at its top left corner."""
    x0, y0 = int(WIN_X * scale), int(WIN_Y * scale)
    return sum(1 for y in range(y0, y0 + CORNER)
               for x in range(x0, x0 + CORNER)
               if fx.pixel(image, x, y) not in WALLPAPER)


def check_corner(image, scale, want, label):
    got = corner_pixels(image, scale)
    if abs(got - want) > 10:
        raise fx.ScenarioError(
            "the %dx%d square at the window's corner keeps %d of the window at"
            " scale %s, expected about %d: a %d-pixel radius is %d device pixels"
            " there" % (CORNER, CORNER, got, scale, want, RADIUS,
                        RADIUS * scale))


def main():
    with_effect, without = capture(SCALE)

    # The region, in device pixels: a blur of the checkerboard, so a mean
    # between the two colours and almost no variation from pixel to pixel
    check_region_stats(with_effect, INSIDE,
                       "the region the client asked for, at a fractional scale",
                       mean_min=[40, 100, 40], mean_max=[170, 220, 170],
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    check_region_differs(with_effect, without, INSIDE,
                         "the region with the effect against no blur",
                         minimum=20.0)

    # Just inside the edge the region named: still a blur, so the region was not
    # drawn two thirds of its size
    check_region_stats(with_effect, BAND_INSIDE,
                       "the band inside the region's right edge",
                       std_max=[4, 4, 4], range_max=[12, 10, 12])

    # ...and just outside it, nothing at all
    check_region_within(with_effect, without, BAND_OUTSIDE,
                        "the band outside the region's right edge",
                        mae=0.0, max_delta=0)

    # The radius, on the capture without the blur: the window's corner is round
    # in device pixels, and the same radius at scale 1 is a smaller circle
    check_corner(without, SCALE, CORNER_FRACTIONAL, "fractional")
    _, without_one = capture(1)
    check_corner(without_one, 1, CORNER_ONE, "one")

    # The two are a measurement of the scaling, not two separate numbers: an
    # unscaled radius leaves the same corner in both captures
    difference = corner_pixels(without_one, 1) - corner_pixels(without, SCALE)
    if not 20 <= difference <= 50:
        raise fx.ScenarioError(
            "the window keeps %d more pixels in the corner square at scale 1"
            " than at scale %s, expected about %d: the radius has to grow with"
            " the scale" % (difference, SCALE, CORNER_ONE - CORNER_FRACTIONAL))

    print("ext_background_effect_scale: the region and the radius followed the"
          " scale")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("ext_background_effect_scale", main))
