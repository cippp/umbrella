#!/usr/bin/env python3
"""What one animation costs per frame, measured on the same scene twice.

Not part of the suite: a measurement, run by hand while deciding how the
animation pass should look. It is not a test — a millisecond is a property of
the machine — so it lives outside `test/` and asserts nothing.

The scene is a plain window over a checkerboard with every other effect off, so
the only difference between the two halves is the animation slot:

- `plain`: 40 frames, each damaging the window's box, no animation anywhere;
- `fade`:  40 frames, each damaging the window's box, with an `open` animation
  running slowly enough (100 s) that the clock, advanced by hand, keeps it
  alive for all 40 — so every frame pays for the slot.

An `open` animation copies the whole framebuffer per frame today, so the two
medians should differ by roughly a full-output copy plus one draw; the number is
what the fix (copy the box, not the buffer) has to beat.
"""

import os
import statistics
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..",
                                "test"))
import fxscenario as fx

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 1280, 720
WIN_X, WIN_Y, WIN_W, WIN_H = 300, 150, 400, 300
WARMUP = 10
FRAMES = 40
DURATION = 100000


def run(compositor, tag, animation, clock_step=None):
    for _ in range(WARMUP):
        compositor.ok("perf_frame %d %d %d %d"
                      % (WIN_X, WIN_Y, WIN_W, WIN_H))

    path = os.path.join(compositor.runtime, "perf-%s" % tag)
    compositor.ok("perf_start")
    for i in range(FRAMES):
        if animation and clock_step is not None:
            compositor.ok("animation_clock %d" % (i * clock_step))
        compositor.ok("perf_frame %d %d %d %d"
                      % (WIN_X, WIN_Y, WIN_W, WIN_H))
    compositor.ok("perf_stop %s" % path)

    with open(path) as f:
        samples = [int(line) / 1e6 for line in f if line.strip()]
    if len(samples) < FRAMES - 2:
        raise fx.ScenarioError("%s: %d samples for %d frames"
                               % (tag, len(samples), FRAMES))
    return samples


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("set_effects blur 0 0 shadow 0 radius 0")
        compositor.ok("set_wallpaper checker 16 00ff00 ffffff")
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("move 1 %d %d" % (WIN_X, WIN_Y))
        compositor.ok("settle")
        compositor.ok("dump - %s" % os.path.join(compositor.runtime, "frame.ppm"))

        plain = run(compositor, "plain", False)

        compositor.ok("animation_clock 0")
        compositor.ok("animate 1 open %d" % DURATION)
        # 16 ms per frame over 100 s: progress stays under 1 for the whole run
        fade = run(compositor, "fade", True, clock_step=16)

    for name, samples in (("plain", plain), ("fade", fade)):
        print("%-6s median %6.3f ms   mean %6.3f ms   p95 %6.3f ms"
              % (name, statistics.median(samples), statistics.mean(samples),
                 sorted(samples)[int(len(samples) * 0.95)]))
    delta = statistics.median(fade) - statistics.median(plain)
    print("delta  %6.3f ms  (%.1fx)"
          % (delta, statistics.median(fade) / statistics.median(plain)))
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("animation_cost", main))
