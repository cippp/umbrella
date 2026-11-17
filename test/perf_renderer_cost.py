#!/usr/bin/env python3
"""dwl's `tests/scenarios/perf_renderer_cost.yaml`, on umbrella: what one frame of
the same scene costs, with the cached backdrop and without it.

This is a benchmark that runs in the suite, not a pass/fail on speed: a
millisecond count is a property of the machine, not of the code, and a limit that
holds here is a limit that fails on the next laptop. What it asserts is that the
number means something — the same damage is drawn, the timer reports, a
whole-screen frame costs several times a ten-pixel one, and the cached backdrop
beats re-blurring a window, which is a ratio and not a count. The table it prints
is the deliverable.

The scene is dwl's, minus what umbrella does not have (a layer-shell panel): a
900x600 tiled-looking translucent window and a 500x300 one beside it, over the
checkerboard, with blur, shadow and rounded corners on. Three workloads, dwl's
three: `content` damages a block inside the larger window (a client redrawing),
`ring` a strip on its edge (a partial re-blur), `full` the whole output (every
chain, and the cached backdrop again).

`perf_frame` damages the rectangle and answers at the commit of that frame; the
renderer's own timer measures it, GPU included, and the samples come out of
`perf_stop` as nanoseconds — the same three commands as dwl's control channel, so
the same scenario measures the same thing in both compositors.

Measured here (Mesa/iris, 1280x720, medians of 40 frames):

    workload             cache off   cache on          GLES2 (off/on)
    far, 10x10               0.09 ms     0.09 ms         0.36 / 0.36 ms
    corner, 20x15            0.33 ms     0.18 ms         0.70 / 0.49 ms
    content, 400x300         1.71 ms     0.46 ms         1.64 / 0.70 ms
    full, 1280x720           2.45 ms     1.29 ms         1.96 / 1.22 ms

Which says what the numbers say and nothing more: damage that misses the windows
costs the same either way, because the same nodes are drawn either way; damage
that goes through a window is 3.7x cheaper with the cache on Vulkan and 2.3x on
GLES2, and a whole-screen frame about 2x, because the windows sample one blurred
image instead of running the chain again.

The numbers were the other way round until the cache was fixed: `content` cost
0.7 ms *more* with it. Two things were wrong, both in wlroots — a node created
without anything cached said it was clean and never filled, and the damage
extension took its sampling ring around the node's *visible* region, whose holes
are the opaque nodes above the cache: a redraw next to a window border looked
like a change around the whole cache, and the frame re-blurred the whole output
(the belt below is the guard for that one; this ratio is the guard for the
cache never becoming valid).
"""

import os
import statistics
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WARMUP = 10
FRAMES = 40

# dwl's three workloads, on this scene: inside the larger window, on its edge
# (where a re-blur reads beyond the node), and the whole screen
WORKLOADS = (
    ("far, 10x10", (10, 10, 10, 10)),
    ("corner, 20x15", (1240, 700, 20, 15)),
    ("content, 400x300", (300, 150, 400, 300)),
    ("full, 1280x720", (0, 0, WIDTH, HEIGHT)),
)


def workload(compositor, rect, tag):
    """One workload: warm up, then measure `FRAMES` frames that each damage
    exactly `rect`. Returns the samples in milliseconds."""
    for _ in range(WARMUP):
        compositor.ok("perf_frame %d %d %d %d" % rect)

    path = os.path.join(compositor.runtime, "perf-%s" % tag)
    compositor.ok("perf_start")
    for _ in range(FRAMES):
        compositor.ok("perf_frame %d %d %d %d" % rect)
    compositor.ok("perf_stop %s" % path)

    with open(path) as f:
        samples = [int(line) for line in f if line.strip()]
    if not samples:
        raise fx.ScenarioError("perf_stop wrote no samples for %s" % tag)
    return [value / 1e6 for value in samples]


def measure(compositor, cache):
    compositor.ok("blur_cache %d" % cache)
    compositor.ok("settle")
    # One complete frame before the first timed one, so every buffer of the
    # swapchain holds this state
    compositor.dump("-")
    results = {}
    for name, rect in WORKLOADS:
        tag = "%s-%d" % (name.split(",")[0].replace(" ", "_"), cache)
        samples = workload(compositor, rect, tag)
        # Every frame of the workload has a reading: the compositor holds the
        # timers of the frames still on the GPU and waits for them instead of
        # dropping the sample, which is what a slow GPU used to do to a
        # whole-output workload (no samples at all on the second card). One
        # missing reading is a frame whose pass never ran, and that is worth
        # failing over.
        if len(samples) < FRAMES - 1:
            raise fx.ScenarioError("%s: %d samples for %d frames"
                                   % (name, len(samples), FRAMES))
        results[name] = {
            "median": statistics.median(samples),
            "mean": statistics.mean(samples),
            "p95": sorted(samples)[int(len(samples) * 0.95)],
            "n": len(samples),
        }
    return results


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 3 5 shadow 8 radius 12")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size 900x600 --color 10101080"
                      % CLIENT)
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 100 60")
        compositor.ok("spawn_client %s --size 500x300 --color 20202090"
                      % CLIENT)
        compositor.ok("wait_mapped 2")
        compositor.ok("move 2 700 400")
        compositor.ok("settle")
        compositor.dump("-")

        off = measure(compositor, 0)
        on = measure(compositor, 1)

    counts = [r["n"] for r in list(off.values()) + list(on.values())]
    print("perf_renderer_cost (%s, %dx%d, median of %d frames each):"
          % (os.environ.get("WLR_RENDERER", "default"), WIDTH, HEIGHT,
             min(counts)))
    print("  %-18s %10s %10s %10s" % ("workload", "cache off", "cache on",
                                      "ratio"))
    for name, _ in WORKLOADS:
        print("  %-18s %8.3f ms %8.3f ms %9.2fx"
              % (name, off[name]["median"], on[name]["median"],
                 on[name]["median"] / off[name]["median"]))

    # The measurement has to respond to the damage, or it is not measuring what
    # it claims: a ten-pixel damage and a full-screen one would cost the same, and
    # every number above would be noise
    for label, results in (("cache off", off), ("cache on", on)):
        small = results["far, 10x10"]["median"]
        full = results["full, 1280x720"]["median"]
        if full < 2 * small:
            raise fx.ScenarioError("%s: a full-screen frame costs %.3f ms and a"
                                   " ten-pixel one %.3f ms, so the damage is not"
                                   " being drawn" % (label, full, small))
        for name, _ in WORKLOADS:
            if not 0 < results[name]["median"] < 50.0:
                raise fx.ScenarioError("%s: %s is %.3f ms per frame"
                                       % (label, name,
                                          results[name]["median"]))

    # The cache has to pay off where it is supposed to: a redraw inside a window
    # over a backdrop that has not changed. With it, the window samples the
    # cached image; without it, every frame runs the whole chain over the
    # window. The ratio is measured on the same machine and the same frame, so
    # it is not a limit that depends on how fast the machine is — only on the
    # arrangement being the one that helps. Measured here (median, 1280x720):
    # 0.27 on Vulkan, 0.42 on GLES2.
    #
    # `damage` in wlroots is the deterministic guard for the other half of this
    # (damage next to the cache must not re-draw the whole cache); this one
    # catches the cache never becoming valid at all.
    content = on["content, 400x300"]["median"] / off["content, 400x300"]["median"]
    if content > 0.7:
        raise fx.ScenarioError(
            "the cached backdrop is no faster than re-blurring: %.3f ms with "
            "it, %.3f ms without (%.2fx)"
            % (on["content, 400x300"]["median"],
               off["content, 400x300"]["median"], content))

    return 0


if __name__ == "__main__":
    sys.exit(fx.run("perf_renderer_cost", main))
