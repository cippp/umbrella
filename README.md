# umbrella

The test compositor for the effects in
[`dwl2-wlroots`](https://github.com/cippp/dwl2-wlroots): a small wlroots
compositor with a control channel, built to make one effect measurable at a
time.

A scenario starts the compositor headless, drives it over a Unix socket
(`set_effects`, `spawn_client`, `move`, `animate`, `dump`, `perf_frame`, …), reads back the
frames it captured and asserts on pixels. The scenarios are dwl's
(`dwl/tests/scenarios`) ported one by one; what dwl cannot express — a partial
capture, a second output, a window that changes its buffer — is a command here.

The compositor and the client are C; the scenarios are Python 3 with no
dependencies beyond the standard library. PPM captures are compared in the
harness, not with golden images.

## Build and run

It needs an installed `wlroots-0.21` with the effects (`dwl2-wlroots`, branch
`cippp`), wayland, wayland-protocols, pixman and Vulkan/EGL headers:

```sh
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

CI runs the same suite on a hosted runner (`.github/workflows/ci.yml`): the
wlroots fork is built from its own repository with the uninstalled pkg-config
files, and the tests run on llvmpipe with `WLR_RENDERER_FORCE_SOFTWARE`, GLES2
only — the Vulkan renderer will not start without a DRM node that matches a
Vulkan device. It needs the `WLROOTS_DEPLOY_KEY` secret, a read-only deploy key
of the fork; the job says so by name when it is missing.

The project documentation — the effects' architecture, the scenarios' intent,
the numbers they measure and the decisions behind them — lives in the umbrella
repository [`cippp/dwl2`](https://github.com/cippp/dwl2), under `docs/`.
