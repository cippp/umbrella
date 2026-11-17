#!/usr/bin/env python3
"""dwl's `tests/scenarios/blur_cache_ab.yaml`, run on umbrella.

A/B of the optimized-blur cache for a floating translucent window (400x300 at
300,200, `10101080` over the green checkerboard). Every frame of the workload
damages a strip inside the window's sampling ring — `[220,300,80,160]`, left of
the window, inside the band its blur reads — which pulls the blur node into the
frame without touching a pixel of it: with the cache off the node re-blurs its
backdrop, with the cache on the cached backdrop is refreshed for the changed
area only. The damage, the frames and the window are identical, so the medians
are comparable, and the two settings alternate (on, off, on, off) so a drift in
the session shows up as a disagreement between the two blocks of the same
setting.

What it asserts is not a millisecond count: that is a property of the machine.
It asserts that the two paths draw the same picture — the cached backdrop is a
copy of what the chain produces, so a cache built with other parameters (the
strength of the blur, the passes, the region it was filled from) is a finding.
The table it prints is the deliverable, as in dwl, where the file has no asserts
at all; the ratios are printed for the same reason.

Against dwl's file: `float`/`resize` are steps umbrella does not have (a window
here is floating at the size of its buffer), the wallpaper is generated instead
of read from `checker_green_16.png`, and the shadow is off — it would draw in the
strip as well and there is nothing in it to measure.
"""

import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_region_equals

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_W, WIN_H = 400, 300
WIN_X, WIN_Y = 300, 200
WARMUP = 20
FRAMES = 120

# dwl's strip: left of the window, inside the 80 px its blur reads
STRIP = (220, 300, 80, 160)




def block(compositor, cache, tag):
    """One block: set the cache, warm up, then measure `FRAMES` frames that
    each damage exactly `STRIP`. Returns the samples in milliseconds."""
    compositor.ok("blur_cache %d" % cache)
    compositor.ok("settle")
    # One complete frame before the timed ones: every buffer of the swapchain
    # has to hold this state, and the cache has to be filled for it
    compositor.dump("-")

    for _ in range(WARMUP):
        compositor.ok("perf_frame %d %d %d %d" % STRIP)

    path = os.path.join(compositor.runtime, "perf-%s" % tag)
    compositor.ok("perf_start")
    for _ in range(FRAMES):
        compositor.ok("perf_frame %d %d %d %d" % STRIP)
    compositor.ok("perf_stop %s" % path)

    with open(path) as f:
        samples = [int(line) for line in f if line.strip()]
    # The timer of a frame is read on the frame after it, so the last frame has
    # no reading: one sample fewer is expected, none at all is a broken timer
    if len(samples) < FRAMES - 2:
        raise fx.ScenarioError("%s: %d samples for %d frames"
                               % (tag, len(samples), FRAMES))
    return [value / 1e6 for value in samples]


def main():
    renderer = os.environ.get("WLR_RENDERER", "default")
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 0 radius 0")
        # No border: a ring of opaque rects above the window is painted into
        # the frame buffer after the blur node, so the chain reads the previous
        # frame's ring where the border is - a border ghost in the chain, which
        # the cache (a picture of the backdrop) does not have, and the two are
        # then legitimately two different pictures. That is measured in
        # blur_cache_backdrop.py; here the border would only hide a real
        # difference between the paths under a known one
        compositor.ok("border 0")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color 10101080"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")

        # The same state rendered through both paths
        compositor.ok("blur_cache 1")
        cached = compositor.dump("-")
        compositor.ok("blur_cache 0")
        uncached = compositor.dump("-")

        on = block(compositor, 1, "cache_on")
        off = block(compositor, 0, "cache_off")
        on_2 = block(compositor, 1, "cache_on_2")
        off_2 = block(compositor, 0, "cache_off_2")

    # The cached backdrop is a copy of what the chain produces: one byte apart
    # is the limit, because the cache is sampled through a 1:1 mapping with
    # rounding (Vulkan differs by one on a few pixels, GLES2 by none), while a
    # cache filled with the wrong region or sampled at the wrong offset is a
    # different picture by many
    check_region_equals(cached, uncached, (0, 0, WIDTH, HEIGHT),
                        "the cached backdrop against the blur chain",
                        max_delta=1)

    print("blur_cache_ab (%s, %dx%d, median of %d frames, strip %s):"
          % (renderer, WIDTH, HEIGHT, FRAMES - 1, STRIP))
    print("  %-12s %10s %10s" % ("block", "median", "mean"))
    medians = {}
    for tag, samples in (("cache on", on), ("cache off", off),
                         ("cache on 2", on_2), ("cache off 2", off_2)):
        medians[tag] = statistics.median(samples)
        print("  %-12s %8.3f ms %8.3f ms"
              % (tag, medians[tag], statistics.mean(samples)))
    print("  on/off %.2fx, on 2/off 2 %.2fx, both %.2fx"
          % (medians["cache on"] / medians["cache off"],
             medians["cache on 2"] / medians["cache off 2"],
             (medians["cache on"] + medians["cache on 2"]) /
             (medians["cache off"] + medians["cache off 2"])))
    # No ratio is asserted: how much a cached backdrop saves is a property of
    # the machine, and this file is dwl's `kind: perf` benchmark. The two orders
    # are printed so a drift in the session shows as a disagreement between the
    # two blocks of one setting.

    for tag, samples in (("cache on", on), ("cache off", off),
                         ("cache on 2", on_2), ("cache off 2", off_2)):
        if not 0 < statistics.median(samples) < 50.0:
            raise fx.ScenarioError("%s: %.3f ms per frame"
                                   % (tag, statistics.median(samples)))



    return 0


if __name__ == "__main__":
    sys.exit(fx.run("blur_cache_ab", main))
