#!/usr/bin/env python3
"""Does a premultiplied write through the effect chain change what is drawn?

The question behind this scenario was "does an intermediate stage keep the
alpha of what was drawn into it", and the answer is that it does and cannot be
seen doing it: the effect buffers are allocated with alpha, every Kawase step
replaces its target (`glDisable(GL_BLEND)`), and all the shaders divide all four
channels (`sum / 8.0`, `sum.a / 8.0` on GLES2, `vec4(sum.rgb / 8.0, sum.a / 8.0)`
on Vulkan). What made the question sound urgent — a translucent effect over a
translucent window losing its transparency — cannot happen here: the canvas is
opaque (GLES2 copies the XRGB output buffer, Vulkan's blend image is composited
onto an opaque floor), so the alpha a stage reads is always 1 and a second
premultiply is a no-op. Measured: multiplying by `value.a` in
`blur2_decode.frag` changes nothing.

What the scenario pins is the part that *is* observable: the premultiplied value
a translucent window contributes through the chain. If a stage multiplies the
colour by the alpha it already carries — the premultiplied write, in the form
that can occur here — the green through the blurred window comes out 207 instead
of 64 (measured with exactly that mutation in `gles2/blur1.frag`).

So the backdrop is transparent (`kill_wallpaper`, no wallpaper at all) and the
window under the blur is translucent: a 25% green `00400040` over black is
premultiplied once, `(0, 64, 0)` in display space — a straight write would be
`(0, 255, 0)`, and a second premultiply `(0, 16, 0)`. The window above it is
translucent too and has the blur, so the stage's result is composited under an
alpha instead of over an opaque floor. Three things are asserted, per renderer:

  * the colour that only the blur's source can explain — `A` itself, which is
    in no stage and says what the scene put below the window;
  * `B_over_A`, the middle of the blurred window: a uniform region blurs to
    itself, so this has to be the same pixel with the blur on and off, and the
    same value says the alpha survived the chain;
  * `B_alone`, past the edge of the green window: the blur sampled transparent
    pixels there, and the same invariance holds.

The values differ between the renderers for the documented reason (Vulkan
composites in linear light, so 25% green is 136 there and 64 on GLES2); what
does not differ is the invariance, which is what a premultiplied write breaks.
The last assertion keeps the scenario honest: the blur has to be reaching past
the green window's edge, or a stage that drew nothing would pass all of the
above.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720

# 25% green, premultiplied by the harness' client (which does not premultiply:
# 00400040 is exactly the premultiplied value it has to arrive with)
UNDER_COLOR, UNDER_POS, UNDER_SIZE = "00400040", (200, 200), (400, 300)
# 25% grey, over the green window and past its right edge
OVER_COLOR, OVER_POS, OVER_SIZE = "10101040", (400, 300), (400, 200)

# Points: inside the green window only, inside both (uniform, so the blur must
# change nothing), inside the grey window past the green one (over transparent),
# and just past the green window's edge inside the grey one, where the blur has
# to be visible
A_ONLY = (250, 250)
B_OVER_A = (500, 400)
B_ALONE = (700, 400)
EDGE = (620, 400)

# Measured with the code in place (blur 3 5). `A` is the scene's own composite,
# `B_*` the same pixels with a blur under them: equal, which is the property.
MEASURED = {
    "gles2": {"A": (0, 64, 0), "B_over_A": (16, 64, 16), "B_alone": (16, 16, 16)},
    "vulkan": {"A": (0, 136, 0), "B_over_A": (34, 123, 34), "B_alone": (34, 34, 34)},
}
# The values a broken stage gives instead of (0, 64, 0) on GLES2: 207 with the
# colour multiplied by the alpha again, 255 with a straight write. The band is
# 8, far from both.
TOLERANCE = 8
# A uniform region blurs to itself: one LSB is driver rounding
BLUR_TOLERANCE = 2


def capture(renderer, blur):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("set_effects blur %s shadow 0 radius 0"
                      % ("3 5" if blur else "0 0"))
        compositor.ok("kill_wallpaper")
        compositor.ok("spawn_client %s --size %dx%d --color %s"
                      % (CLIENT, UNDER_SIZE[0], UNDER_SIZE[1], UNDER_COLOR))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % UNDER_POS)
        compositor.ok("spawn_client %s --size %dx%d --color %s"
                      % (CLIENT, OVER_SIZE[0], OVER_SIZE[1], OVER_COLOR))
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 %d %d" % OVER_POS)
        compositor.ok("settle")
        image = compositor.dump("-")

    if (image["width"], image["height"]) != (WIDTH, HEIGHT):
        raise fx.ScenarioError("the capture is %dx%d, expected %dx%d"
                               % (image["width"], image["height"],
                                  WIDTH, HEIGHT))
    return {"A": pixel(image, *A_ONLY),
            "B_over_A": pixel(image, *B_OVER_A),
            "B_alone": pixel(image, *B_ALONE),
            "edge": pixel(image, *EDGE)}


def band(want):
    return (tuple(max(0, c - TOLERANCE) for c in want),
            tuple(min(255, c + TOLERANCE) for c in want))


def check(renderer):
    blurred = capture(renderer, True)
    plain = capture(renderer, False)

    for key, want in MEASURED[renderer].items():
        low, high = band(want)
        got = blurred[key]
        if not all(l <= c <= h for l, c, h in zip(low, got, high)):
            raise fx.ScenarioError(
                "%s: %s is %s, expected %s ± %d — a stage that multiplies "
                "the colour by the alpha it carries gives (16, 207, 16) there, "
                "one that writes straight alpha (0, 255, 0)"
                % (renderer, key, got, want, TOLERANCE))

    # A uniform region blurs to itself: the same pixels with the blur off. This
    # is the invariance a premultiplied write breaks, and it needs no reference
    # value to hold.
    for key in ("B_over_A", "B_alone"):
        for channel, (on, off) in enumerate(zip(blurred[key], plain[key])):
            if abs(on - off) > BLUR_TOLERANCE:
                raise fx.ScenarioError(
                    "%s: %s channel %d is %d with the blur and %d without it: a "
                    "uniform region has to blur to itself, so an intermediate "
                    "stage did not keep what was drawn into it"
                    % (renderer, key, channel, on, off))

    # The blur has to reach past the green window's edge, or a stage that drew
    # nothing would satisfy everything above
    if blurred["edge"][1] < plain["edge"][1] + 5:
        raise fx.ScenarioError(
            "%s: past the green window's edge the blur gives %d where the "
            "unblurred scene gives %d: nothing is being blurred there"
            % (renderer, blurred["edge"][1], plain["edge"][1]))


def main():
    for renderer in ("gles2", "vulkan"):
        check(renderer)


if __name__ == "__main__":
    fx.run("alpha_stage", main)
