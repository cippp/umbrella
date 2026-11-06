#!/usr/bin/env python3
"""The "every effect at 0" scenario: nothing drawn, nothing paid for.

The guarantee has two halves and this scenario asserts both, per renderer:

  * **the picture is the one without effects**, byte for byte — a compositor
    that never called `set_effects` and one that asked for every effect at `0`
    render the same pixels, and an effects-on frame that is turned off comes
    back to exactly that picture. A leftover node, a rounded corner applied to
    the wrong node or a blur that kept drawing would all show up here;
  * **no effect image is retained**. `frame_stats` reports `fx_bytes`, the
    effect images the renderer holds for the output; with the effects off it has
    to go back to 0. The images are only released after a run of frames in which
    no effect asked for them (60, `FX_RELEASE_AFTER_DISABLED_FRAMES`), so the
    scenario renders those frames instead of reading the number once.

The effects-on frame is captured too, and has to differ: without it, "the same
picture" would also hold for a compositor whose effects never did anything.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_differs, check_equal

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 300, 200, 600, 400

EFFECTS_OFF = "set_effects blur 0 0 shadow 0 radius 0"
EFFECTS_ON = "set_effects blur 3 5 shadow 8 radius 12"

# One more than the renderers' release threshold (60 frames without an effect
# draw), so reaching it does not depend on the exact frame in which the count
# starts
RELEASE_FRAMES = 70


def scene(compositor, effects):
    if effects:
        compositor.ok(effects)
    compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
    compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                  % (CLIENT, WIN_W, WIN_H))
    compositor.ok("wait_mapped 1")
    compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
    compositor.ok("settle")


def stats(compositor):
    values = {}
    for line in compositor.ok("frame_stats"):
        key, _, value = line.partition(" ")
        values[key] = int(value)
    for key in ("fx_bytes", "effect_nodes"):
        if key not in values:
            raise fx.ScenarioError("frame_stats did not report %s" % key)
    return values


def capture(renderer, effects):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        scene(compositor, effects)
        image = compositor.dump("-")
        return image, stats(compositor)


def check(renderer):
    plain, plain_stats = capture(renderer, None)
    zero, zero_stats = capture(renderer, EFFECTS_OFF)

    # Nothing was ever asked for, so nothing was allocated and no node exists
    if plain_stats["effect_nodes"] != 0:
        raise fx.ScenarioError("%s: a compositor with no effects holds %d effect "
                               "nodes" % (renderer, plain_stats["effect_nodes"]))
    if plain_stats["fx_bytes"] != 0:
        raise fx.ScenarioError("%s: a compositor with no effects holds %d bytes "
                               "of effect images" % (renderer,
                                                     plain_stats["fx_bytes"]))
    # ...and asking for every effect at 0 is the same thing: nodes gone, not
    # parameters at 0 (a node in the render list is what keeps scanout off)
    if zero_stats["effect_nodes"] != 0:
        raise fx.ScenarioError("%s: every effect at 0 still holds %d effect "
                               "nodes" % (renderer, zero_stats["effect_nodes"]))
    if zero_stats["fx_bytes"] != 0:
        raise fx.ScenarioError("%s: every effect at 0 still holds %d bytes of "
                               "effect images" % (renderer,
                                                  zero_stats["fx_bytes"]))

    # ...and the picture is the one without effects, byte for byte
    check_equal(plain, zero, "%s: every effect at 0 draws what no effects draw"
                % renderer)

    # The same scene with the effects on, in one process: it has to differ, and
    # turning them off has to bring the plain picture back and give the images
    # back
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok(EFFECTS_ON)
        scene(compositor, None)
        on = compositor.dump("-")
        on_stats = stats(compositor)
        if on_stats["effect_nodes"] == 0 or on_stats["fx_bytes"] == 0:
            raise fx.ScenarioError("%s: the effects are on and there are %d "
                                   "effect nodes with %d bytes of images"
                                   % (renderer, on_stats["effect_nodes"],
                                      on_stats["fx_bytes"]))
        check_differs(plain, on, "%s: the effects are drawn" % renderer)

        compositor.ok(EFFECTS_OFF)
        compositor.ok("settle")
        back = compositor.dump("-")
        check_equal(plain, back,
                    "%s: turning every effect off draws the plain picture"
                    % renderer)

        if stats(compositor)["effect_nodes"] != 0:
            raise fx.ScenarioError("%s: %d effect nodes are still in the scene "
                                   "after every effect went off"
                                   % (renderer,
                                      stats(compositor)["effect_nodes"]))

        for _ in range(RELEASE_FRAMES):
            compositor.ok("settle")
        released = stats(compositor)["fx_bytes"]
        if released != 0:
            raise fx.ScenarioError("%s: %d bytes of effect images are still "
                                   "held %d frames after the effects went off"
                                   % (renderer, released, RELEASE_FRAMES))


def main():
    for renderer in ("gles2", "vulkan"):
        check(renderer)


if __name__ == "__main__":
    fx.run("effects_off", main)
