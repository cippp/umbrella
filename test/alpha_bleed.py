#!/usr/bin/env python3
"""dwl's `tests/scenarios/alpha_bleed.yaml`, run on fx-test.

Same steps, same probes: a translucent 600x400 window — green at alpha
64/255 — at (100,100) over a uniform bright blue wallpaper. The blend is
0.25 * green + 0.75 * wallpaper: one value in the middle of the window and a
few pixels inside its edges, and the wallpaper outside stays the wallpaper. A
halo (the colour premultiplied twice, an alpha dropped when a saved backdrop
comes back, the border reaching inwards) is a local deviation, so the centre and
the bands next to the edges are held to the same range, and a band beside the
edge is compared with a band in the middle.

Three differences from the dwl file, each a property of the harness rather than
of the test:

  * `set_wallpaper: solid_blue.png` is a step here, `set_wallpaper solid 0080ff`:
    fx-test has no image files, and its backgrounds are solid colours;
  * `float`, `resize` and `settle` are not steps either — every window here is
    floating at the size of its buffer, which the client is asked for at spawn,
    and `move` lands in the same frame as the dump (the channel's `settle` is
    implicit in `dump`, which waits for the frame);
  * the colour is `00400040`, not `00ff0040`. dwl's `test_window` premultiplies
    the colour it is given and fx-test's `test-toplevel` does not, so the same
    pixels come from a premultiplied value here. Passing `00ff0040` would draw
    straight alpha — green 255, not 64 — and every probe below would fail.

The bands are per renderer, and the test runs both: Vulkan composites the alpha
in linear light and GLES2 in display space, which turns a 25% green over
(0,128,255) into (0,160,191) on GLES2 and (0,171,224) on Vulkan
(docs/design-decisions/renderer-divergences.md). One range wide enough for both
would accept green 112, which is what premultiplying twice gives, so the
renderers get their own bands. Measured, tolerance 8.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel, check_regions_within

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 100, 100, 600, 400
WALLPAPER = "0080ff"

# The measured blend in the window, per renderer (see the module comment), and
# the wallpaper outside it. One level of slack on the red channel, where the
# expected value is 0 whatever the renderer does.
BLEND = {
    "gles2": (0, 160, 191),
    "vulkan": (0, 171, 224),
}
OUTSIDE = (0, 128, 255)
TOLERANCE = 8

# A band 10 px inside the left edge and one in the middle of the window, both
# 20 px wide and 100 px tall. The two must hold the same pixels: a halo, a
# border drawn over the content or a blend that only applies at the edge is a
# difference of tens, an effect that samples what it draws would be a few LSB.
EDGE_BAND = (110, 150, 20, 100)
MIDDLE_BAND = (400, 150, 20, 100)
# dwl's `regions_equal` limit: the blur's own noise is +-2 levels
BAND_MAE = 3.0


def band(centre, tolerance):
    return (tuple(max(0, c - (1 if i == 0 else tolerance))
                  for i, c in enumerate(centre)),
            tuple(min(255, c + (1 if i == 0 else tolerance))
                  for i, c in enumerate(centre)))


def scenario(renderer):
    blend_low, blend_high = band(BLEND[renderer], TOLERANCE)
    outside_low, outside_high = band(OUTSIDE, TOLERANCE)

    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("set_wallpaper solid %s" % WALLPAPER)
        compositor.ok("spawn_client %s --size %dx%d --color 00400040"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    # The centre of the window: 25% green over the wallpaper
    check_pixel(image, 400, 300, "%s: the centre of the window" % renderer,
                low=blend_low, high=blend_high)
    # 6 px inside the top edge and 6 px inside the left edge: the same blend, so
    # nothing at the edge darkens or lightens what is next to it
    check_pixel(image, 400, 106, "%s: 6 px inside the top edge" % renderer,
                low=blend_low, high=blend_high)
    check_pixel(image, 106, 300, "%s: 6 px inside the left edge" % renderer,
                low=blend_low, high=blend_high)
    # Outside the window: the wallpaper, with no halo around it
    check_pixel(image, 900, 600, "%s: the wallpaper past the window" % renderer,
                low=outside_low, high=outside_high)

    metrics = check_regions_within(
        image, EDGE_BAND, image, MIDDLE_BAND,
        "%s: a band beside the left edge against a band in the middle"
        % renderer, mae=BAND_MAE)
    return metrics


def main():
    for renderer in ("gles2", "vulkan"):
        metrics = scenario(renderer)
        print("%s: the edge band is within %.2f of the middle band (MAE %.2f, "
              "max %d)" % (renderer, BAND_MAE, metrics["mae"],
                           metrics["max_delta"]))
    print("alpha_bleed: a translucent window blends into the wallpaper, and the "
          "edge blends like the middle")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("alpha_bleed", main))
