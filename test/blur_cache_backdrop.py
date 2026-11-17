#!/usr/bin/env python3
"""Whether a window's border ends up in the cache that holds its backdrop.

A cache is a picture of what is below it, so its fill reads the backdrop out of
the frame. A window's border is a ring of opaque rects *above* the cache: the
scene culls the background from under an opaque node, so on the frame the cache
is re-filled the wallpaper is not drawn in the ring, and the fill takes what the
buffer held there instead. Everything the ring covers is baked into the cached
backdrop, and the window's blur shows it from then on.

Two things are checked, and each one of them comes out wrong without the repair
in `scene_update_region()` (wlroots, `types/scene/wlr_scene.c`):

1. The fill does not read the ring. The same window, the same border, the same
   fill (`set_wallpaper` marks the cache dirty and damages the whole output, so
   the fill lands in a frame that draws everything); the only difference is the
   ring during that one frame:

       route 1: the border is there while the cache is filled
       route 2: the border is taken away for that frame and put back after it

   The border is the only node covering the backdrop, so the two pictures are
   the same picture if - and only if - the fill never saw the ring. Measured
   without the repair, mean absolute difference over this 400x300 window, on
   Vulkan: 2.78 LSB at 4 px of border (max 17), 8.16 at 16 px (max 65), 10.17
   at 24 px (max 92); on GLES2: 1.76 (max 11), 5.54 (44), 6.98 (64). The error
   is the ring's own width over the window's area, so even 4 px is a finding
   here.

2. What the cache holds is the backdrop, not the backdrop plus the border. The
   cached window is compared against the blur chain of the same window with no
   border at all: the chain then blurs a backdrop the ring never touched, which
   is the picture the cache is supposed to be a copy of. Measured without the
   repair at 16 px of border: 8.16 LSB (max 65) on Vulkan, 5.54 (44) on GLES2.
   With it, one pass of the 1:1 sampling's rounding, `max_delta` 1, the same
   limit `blur_cache_ab` uses.

Note what a cache-against-chain comparison *with* the border would not catch: the
chain blurs the frame buffer, and the border is painted into it after the blur
node, so the chain reads the previous frame's ring there - a legible border
ghost, not a bug this repair is about, and it is why the reference for check 2
has no border.

This scenario has no dwl counterpart, and the two reasons were measured. dwl's
border is `borderpx = 1`: a ring one pixel wide, too thin to assert on. The other
opaque thing dwl can put above the cache is a layer-shell panel, and it does not
reproduce this: a 1280x140 white panel anchored to the top, with or without
`--opaque-region`, a translucent window 20 px under it, and the cache filled
while the panel is mapped, gives the same pixels with and without the repair
(seven rows through the window at x = 600, byte for byte: (34,58,105) 5 px below
its top edge, (46,78,79) at 10, (54,94,64) at 15, (71,128,71) from 80 px down).
So dwl's harness cannot see the ring, and this file is the only test for it; the
border width it varies is umbrella's `border` command.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_stats, check_region_within

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 300, 200, 400, 300
BORDER = 16

# The window's own box: every pixel of it is a sample of the cache
WINDOW = (WIN_X, WIN_Y, WIN_W, WIN_H)
# Inside the window, clear of the border: where only the blur is visible
INTERIOR = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)


def capture(border, cache, restore=None):
    """One compositor, one window, one fill; returns the frame after it.

    `border` is the ring while the cache is filled, `cache` selects the cached
    backdrop (1) or the blur chain (0), and `restore` puts a different ring back
    after the fill - creating the rects does not mark the cache dirty, so the
    cache keeps the backdrop it was just filled with.
    """
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 0 radius 0")
        compositor.ok("border %d" % border)
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("blur_cache %d" % cache)
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")

        # The fill frame: the same wallpaper again, which marks the cache dirty
        # and damages the whole output, so the cache is filled from a frame that
        # draws every node
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("settle")

        if restore is not None and restore != border:
            compositor.ok("border %d" % restore)
            compositor.ok("settle")

        # Two captures, and the second one is kept: a change still shows in the
        # frame after it
        compositor.dump("-")
        return compositor.dump("-")


def main():
    with_ring = capture(BORDER, 1)
    without_ring = capture(0, 1, restore=BORDER)
    chain = capture(0, 0)

    for name, image in (("with the ring", with_ring),
                        ("without the ring", without_ring),
                        ("the chain", chain)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s: the capture is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The ring is above the cache and is painted after the fill, so it can reach
    # the cached backdrop only through the fill's source. Byte for byte: the
    # frames differ by the border and nothing else, and a difference of one byte
    # means a pixel of the border was blurred into the backdrop
    check_region_within(with_ring, without_ring, WINDOW,
                        "the fill did not read the border ring",
                        mae=0.0, max_delta=0, frac_over_8=0.0)

    # And the backdrop it does hold is the backdrop, not the backdrop plus the
    # ring. One byte apart is the limit, for the reason in blur_cache_ab.py
    check_region_within(with_ring, chain, WINDOW,
                        "the cache holds the backdrop and not the border",
                        mae=1.0, max_delta=1, frac_over_8=0.0)

    # What the window shows is the blurred checkerboard, not the backdrop's own
    # cells and not an empty window: measured 79.5/143/79.5 on both renderers
    # (the composition is at parity, docs/design-decisions/
    # renderer-divergences.md), and the raw cells would be 128 apart in red and
    # blue. The band is wide enough for the two Kawase chains' own sampling
    # difference (Vulkan measured 79.1) and far too narrow for the cells
    for name, image in (("with the ring", with_ring),
                        ("the chain", chain)):
        check_region_stats(image, INTERIOR, "%s: the blur of the checker" % name,
                           mean_min=[72, 135, 72], mean_max=[87, 151, 87],
                           std_max=[2.0, 2.0, 2.0], range_max=[8, 8, 8])

    print("blur_cache_backdrop: the cache holds the backdrop, not the border")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("blur_cache_backdrop", main))
