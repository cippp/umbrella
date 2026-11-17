#!/usr/bin/env python3
"""dwl's `tests/scenarios/layer_shell_blur.yaml`, run on umbrella.

A translucent layer-shell notification — a 300x120 surface anchored to the top
right corner with a 24 px margin, at overlay level, 50% white — over the checkered
wallpaper. Behind it the wallpaper has to be blurred: a white check is exactly
`(255,255,255)` when the blur is missing and about `(192,255,192)` through the
notification when it is there, which is why the scenario counts white pixels
inside the box instead of comparing one pixel. A control rectangle right below
the box counts them on the wallpaper itself, where the checks are still there;
without it, a compositor that drew nothing at all would pass the first count.

Two differences from the dwl file, both properties of the harness rather than of
the test: `set_wallpaper: checker_green_16.png` is a step here as
`set_wallpaper checker 16` (the same pattern, generated rather than decoded), and
`settle` comes before the dump instead of after the client — the channel's `dump`
waits for the frame anyway. The shadow is off: umbrella's layer surfaces have no
shadow, and the counts are about what is under the notification.

The colour is `80808080`, a premultiplied white at half alpha: this client, like
dwl's `test_window`, writes premultiplied ARGB, so `ffffff80` would draw opaque
white. Measured with the blur in place: the box is `(191,255,191)` on GLES2 and
`(204,255,204)` on Vulkan (the alpha is composited in linear light on Vulkan), 0
white pixels inside the box and 11968 in the control rectangle.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import region_pixels

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
# Anchored to the top right corner of a 1280x720 output, 24 px in: the surface
# is 956..1256 by 24..144, the box a scenario looks at is 20 px inside it
BOX_MARGIN, BOX_SIZE = 24, (300, 120)
BOX = (WIDTH - BOX_MARGIN - BOX_SIZE[0] + 20, BOX_MARGIN + 20,
       BOX_SIZE[0] - 40, BOX_SIZE[1] - 40)
# The wallpaper below the box, far enough that no blur reaches it
CONTROL = (WIDTH - BOX_MARGIN - BOX_SIZE[0], BOX_MARGIN + BOX_SIZE[1] + 16,
           BOX_SIZE[0], 80)

# dwl's checker_green_16.png: 16 px cells, green and white
WALLPAPER_GREEN = "00ff00"
WHITE_CHECK = "ffffff"


def count_white(image, rect):
    """Pixels that are a white check: all three channels at least 250."""
    return sum(1 for (_, _, pixel) in region_pixels(image, rect)
               if all(channel >= 250 for channel in pixel))


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 0 radius 0")
        compositor.ok("set_wallpaper checker 16 %s %s"
                      % (WALLPAPER_GREEN, WHITE_CHECK))
        compositor.ok("spawn_client %s --size %dx%d --color 80808080"
                      " --layer-shell --anchor top-right --margin %d"
                      " --layer overlay"
                      % (CLIENT, BOX_SIZE[0], BOX_SIZE[1], BOX_MARGIN))
        compositor.ok("wait_mapped 1")
        compositor.ok("settle")
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))

    # Behind the notification the wallpaper is blurred: the checks are melted
    # into one colour
    inside_white = count_white(image, BOX)
    if inside_white > 40:
        raise fx.ScenarioError(
            "the notification shows the wallpaper's checks: %d white pixels in "
            "%s, expected at most 40 (a white check through the notification is "
            "(191,255,191), not (255,255,255))" % (inside_white, BOX))

    # ...and outside the box it is not: the control proves the pattern is there
    # to be blurred, so a blur that simply drew nothing would fail above
    control_white = count_white(image, CONTROL)
    if control_white < 1000:
        raise fx.ScenarioError(
            "the wallpaper below the notification has %d white checks, expected "
            "at least 1000: the pattern is not there to be blurred"
            % control_white)

    print("layer_shell_blur: the notification blurs the wallpaper behind it, "
          "and the blur stays inside its box (%d white pixels inside, %d in the "
          "control)" % (inside_white, control_white))
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("layer_shell_blur", main))
