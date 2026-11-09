#!/usr/bin/env python3
"""A card cut at the seam leaves the output it no longer reaches.

The clip a snapshot cut to an output needs is not just drawing: the region the
scene computes per node is also what the output membership is computed from, and
that membership is what a client sees as `wl_surface` enter/leave (and what a
scale-aware client maps its input with). A clip that only cut the drawing would
keep the buffer on the output it is no longer visible on.

This is `umbriel`'s `tests/unit/scene_clip.cpp` on our side: two outputs, a card
straddling the seam, then clipped to the left output's part of itself.

The window is opaque `101010` over a solid `00ff00` wallpaper, so what is on the
screen and what the compositor reports agree exactly on both renderers.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
SECOND_WIDTH, SECOND_HEIGHT = 640, 480
WIN_X, WIN_Y, WIN_W, WIN_H = 1100, 100, 400, 300
# 180 px of the card are on the first output, the rest past the seam
ON_LEFT = 180

WINDOW = (0x10, 0x10, 0x10)
BACKGROUND = (0, 255, 0)


def membership(compositor):
    """(outputs, updates, names) of the card's tracked buffer"""
    for line in compositor.ok("card_outputs"):
        if not line.startswith("card "):
            continue
        fields = dict(field.split("=", 1) for field in line.split()[1:])
        names = [name for name in fields.get("names", "").split(",") if name]
        return int(fields["outputs"]), int(fields["updates"]), names
    raise fx.ScenarioError("card_outputs reported nothing")


def probe(renderer):
    with fx.Compositor(EXE, WIDTH, HEIGHT, renderer=renderer) as compositor:
        compositor.ok("add_output %d %d" % (SECOND_WIDTH, SECOND_HEIGHT))
        names = sorted(compositor.outputs())
        if len(names) != 2:
            raise fx.ScenarioError("expected two outputs, got %r" % (names,))
        left, right = names

        compositor.ok("border 0")
        compositor.ok("set_wallpaper solid 00ff00")
        compositor.ok("spawn_client %s --size %dx%d --color 101010"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("card 1 %d %d %d %d" % (WIN_X, WIN_Y, WIN_W, WIN_H))
        compositor.ok("settle")

        outputs, updates, on = membership(compositor)
        if outputs != 2 or sorted(on) != [left, right]:
            raise fx.ScenarioError("%s: the card starts on %d output(s) %r, "
                                   "expected both" % (renderer, outputs, on))
        started = updates

        left_before = compositor.dump(left)
        right_before = compositor.dump(right)

        # Only the part on the first output stays: the card's own left 180 px
        compositor.ok("card_clip 0 0 %d %d" % (ON_LEFT, WIN_H))
        compositor.ok("settle")
        outputs, updates, on = membership(compositor)
        if outputs != 1 or on != [left]:
            raise fx.ScenarioError("%s: after the clip the card is on %d "
                                   "output(s) %r, expected only %s"
                                   % (renderer, outputs, on, left))
        if updates <= started:
            raise fx.ScenarioError("%s: the clip did not report a membership "
                                   "change (%d updates)" % (renderer, updates))

        left_clipped = compositor.dump(left)
        right_clipped = compositor.dump(right)

        compositor.ok("card_clip off")
        compositor.ok("settle")
        outputs, updates, on = membership(compositor)
        if outputs != 2 or sorted(on) != [left, right]:
            raise fx.ScenarioError("%s: after removing the clip the card is on "
                                   "%d output(s) %r, expected both"
                                   % (renderer, outputs, on))

    # What the compositor says and what is drawn agree, before the clip...
    for name, image in (("%s before the clip" % left, left_before),
                        ("%s before the clip" % right, right_before)):
        check_pixel(image, WIN_X if name.startswith(left) else 60, 250,
                    "%s: the card on %s" % (renderer, name), want=WINDOW)

    # ...and after it: on the left output only, the right one is wallpaper again
    check_pixel(left_clipped, WIN_X, 250,
                "%s: the clipped card on the left output" % renderer,
                want=WINDOW)
    check_pixel(right_clipped, 60, 250,
                "%s: the clipped card on the right output" % renderer,
                want=BACKGROUND)


def main():
    for renderer in ("gles2", "vulkan"):
        probe(renderer)

    print("card_outputs: a clipped card leaves the output it no longer reaches, "
          "on both renderers")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("card_outputs", main))
