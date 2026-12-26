# umbrella

The test compositor and harness for the effects in
[`wlrain`](https://github.com/cippp/wlrain): a small wlroots compositor with a
control channel, built to make one effect measurable at a time.

A scenario starts the compositor headless, drives it over a Unix socket
(`set_effects`, `spawn_client`, `move`, `animate`, `dump`, `perf_frame`, …),
reads back the frames it captured and asserts on pixels. The scenarios live in
`test/`; the Python harness is `test/fxscenario.py` and needs only the standard
library. PPM captures are compared in the harness, not with golden images.

`lib/control` is the canonical copy of the control channel: `wet-wm` compiles it
and `dwl-wlrain` keeps a synced copy.

## Build and run

It needs `wlrain-0.21` with the effects (the `cippp` branch of wlrain, installed
or reached through the uninstalled pkg-config files of its build directory),
plus wayland, wayland-protocols, pixman, xkbcommon and the Vulkan/EGL headers:

```sh
# If wlrain is not installed, build it first and point pkg-config at it:
#   meson setup wlrain/build && ninja -C wlrain/build
#   export PKG_CONFIG_PATH="$PWD/../wlrain/build/meson-uninstalled"
meson setup build
ninja -C build
meson test -C build            # every scenario, on the ambient renderer
WLR_RENDERER=gles2 meson test -C build
```

`WLR_RENDERER` chooses the renderer the compositor creates (`vulkan` or
`gles2`); the benchmarks run alone so another test does not decide their
numbers. A single scenario runs the same way:

```sh
meson test -C build shadow_falloff --verbose
```

CI runs the same suite on a hosted runner (`.github/workflows/ci.yml`): wlrain
is built from its own repository with the uninstalled pkg-config files, and the
tests run on llvmpipe with `WLR_RENDERER_FORCE_SOFTWARE`, GLES2 only — the
Vulkan renderer will not start without a DRM node that matches a Vulkan device.
A second job repeats the suite under two Mesa tracks (PPA versions) to see a
Mesa update move the pixels.

## Vibe coding

This is a **vibe coding** project: most of the code and documentation were
written with [DeepSeek](https://www.deepseek.com) in
[Freebuff](https://freebuff.com), after many discussions with
[Lumo](https://lumo.proton.me), and with ideas from
[scenefx](https://github.com/wlrfx/scenefx). The human maintainer set the
direction and tested the result; correctness rests on the test suites, pixel
checks and benchmarks, not on the authorship.

## Licence

MIT; see [`LICENSE`](LICENSE).
