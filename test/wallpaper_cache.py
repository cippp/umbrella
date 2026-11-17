#!/usr/bin/env python3
"""dwl's `tests/scenarios/wallpaper_cache.yaml`, run on umbrella.

The window's blur is the *cached* one (`blur_cache 1`, dwl's `blur_layer`): the
compositor keeps one blurred picture of the backdrop per output and every window
samples that, instead of blurring the scene again every frame. A cache is a
picture of what was below it, so it has to be invalidated when what is below
changes — and the case that broke in dwl is the backdrop *disappearing*: the
wallpaper's death left its colours behind in every window.

The scenario is three captures of the same window: over the green checkerboard,
with no wallpaper at all, and over the same checkerboard restored. The first two
have to differ (a cache nobody invalidates keeps the green, and the region is
inside the window because the wallpaper's own pixels disappear either way), and
the first and the third have to be **identical**, byte for byte — a mixture of
caches, or a cache that grew a second picture, would show here.

The first capture is taken after the wallpaper is set a second time, so all
three states are filled by the same route: a dirty cache, a fully damaged
output, and a blur of a frame that was drawn in full. The first fill after the
window appears is not comparable to anything: it lands in a frame whose history
depends on how many frames ran before, and the same wallpaper and window then
come out 1 LSB apart in places (measured under suite load: green range 1, 3 or
5, MAE 1.3, no pixel moved). Filled the way below, both renderers give the same
picture on every run — GLES2 range 3/5/3, Vulkan 4/8/4, MAE 0.000 between the
first and the third capture over ten runs each. The frame history was the
border ring baked into the first fill (see blur_cache_backdrop.py); since the
scene composes the cells a dirty cache reads, the first fill and the re-filled
one are the same picture again (0.0 over the window, 3/3 runs), and the re-fill
stays because it also makes the capture independent of how many frames ran.

`kill_wallpaper` is dwl's command of the same name: it removes the backdrop
without replacing it, which is what a dying layer surface does there. Without
`mark_blur_caches_dirty()` in it, the second capture still shows the blurred
green wallpaper (mean 94.7/186.2/94.7 against the black screen's 23/23/23) and
the difference is 0.0 — that is the mutation this was checked against.

Not ported: `float` and `resize` (every window here is floating at the size of
its buffer), and the `xray` variant, which is the same assertion with the cache
turned on for a floating window — every window here is one.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import (check_region_differs, check_region_stats,
                        check_region_within)

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 200, 200, 880, 320

# Inside the window, clear of the border and the rounded corners: where only the
# blur is visible
REGION = (WIN_X + 30, WIN_Y + 30, WIN_W - 60, WIN_H - 60)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 8 radius 12")
        compositor.ok("blur_cache 1")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))

        # The reference is a cache filled with everything already on screen: the
        # wallpaper is set a second time, which marks the cache dirty and
        # damages the whole output, so the blur reads a frame that was drawn in
        # full. The first fill is not comparable: it happens in a frame whose
        # history depends on how many frames ran before the window appeared, and
        # the same wallpaper and window then come out 1 LSB apart (measured: a
        # green range of 1, 3 or 5 with no pixel moved, MAE 1.3 between two runs).
        # The two later states are filled by the invalidation under test, and
        # they have to match this one exactly, so they have to be born the same
        # way.
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")

        # Two complete frames per state, and the capture is the second one: the
        # cached backdrop is filled in the frame it is drawn in, so the frame
        # that follows a change still shows the cache of the frame before it.
        # `surface_change` takes its captures the same way, for the same reason
        compositor.ok("settle")
        compositor.dump("-")
        with_wallpaper = compositor.dump("-")

        # The backdrop goes away without being replaced: the cache has to show
        # the screen as it is now, not the wallpaper that was there
        compositor.ok("kill_wallpaper")
        compositor.ok("settle")
        compositor.dump("-")
        without = compositor.dump("-")

        # And back: the same wallpaper has to give back exactly the first frame,
        # not a mixture of the two caches
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("settle")
        compositor.dump("-")
        restored = compositor.dump("-")

    for name, image in (("first", with_wallpaper), ("second", without),
                        ("third", restored)):
        if (image["width"], image["height"]) != (WIDTH, HEIGHT):
            raise fx.ScenarioError("%s is %dx%d, expected %dx%d"
                                   % (name, image["width"], image["height"],
                                      WIDTH, HEIGHT))

    # The cache followed the backdrop. A stale cache is the historical bug: the
    # region keeps the blurred green and this is 0.0
    check_region_differs(with_wallpaper, without, REGION,
                         "the cache followed the wallpaper's disappearance",
                         minimum=10.0)

    # What the window shows with no backdrop at all: the window's own colour over
    # black, which is flat — nothing of the checkerboard is left anywhere
    check_region_stats(without, REGION, "the cache is empty of the wallpaper",
                       mean_max=[40, 40, 40], std_max=[2, 2, 2],
                       range_max=[4, 4, 4])

    # What it shows while the cache is live: the blurred checkerboard, so the
    # mean is between the pattern's colours and the spread is that of a blur —
    # the raw cells would be 128 apart
    check_region_stats(with_wallpaper, REGION, "the cached backdrop is blurred",
                       mean_min=[55, 110, 55], mean_max=[110, 200, 110],
                       std_max=[4, 4, 4], range_max=[12, 8, 12])

    # The same wallpaper, and the same picture again — byte for byte. All three
    # states were filled the same way, so nothing here depends on how many
    # frames ran before the capture: measured MAE 0.000, max_delta 0, ten runs on
    # each renderer. Without the invalidation on `set_wallpaper` the window shows
    # the black screen the wallpaper had replaced, which no limit here allows
    check_region_within(with_wallpaper, restored, REGION,
                        "the restored wallpaper is the first picture again",
                        mae=0.0, max_delta=0, frac_over_8=0.0)
    check_region_stats(restored, REGION, "the restored picture is the wallpaper",
                       mean_min=[55, 110, 55], mean_max=[110, 200, 110],
                       std_max=[4, 4, 4], range_max=[12, 8, 12])

    print("wallpaper_cache: the cache followed the wallpaper both ways")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("wallpaper_cache", main))
