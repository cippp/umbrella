test(
	'control',
	executable(
		'test-control',
		'test_control.c',
		dependencies: control_dep,
	),
)

# The client's end of the same channel: a harness in this process, the library on
# the other side of a real socket, and no wayland in either.
test(
	'control_client',
	executable(
		'test-control-client',
		'test_control_client.c',
		dependencies: control_client_dep,
	),
)

# The compositor itself: it starts, answers on the channel and leaves when asked.
# It builds a renderer, so it is in the gpu suite like the wlroots tests that do.
sh = find_program('sh', native: true)
test(
	'smoke',
	sh,
	args: [
		files('smoke.sh'),
		fx_test_exe.full_path(),
		test_toplevel.full_path(),
	],
	suite: 'gpu',
)

# The scenarios: they drive the compositor through the channel and assert on the
# captures, so they need a renderer and are in the gpu suite like the wlroots
# tests that do. `shadow_falloff` is dwl's scenario of the same name, with the
# same steps; it starts a compositor per renderer because its bands are measured
# on each.
python3 = find_program('python3', native: true)
foreach scenario : ['focus', 'pointer_focus', 'window_geometry', 'client_dies', 'ssd', 'tiling', 'tile_client_dies', 'focus_order', 'focus_swap', 'tiling_exclusive', 'gaps', 'floating', 'drag', 'wm_animation', 'workspaces', 'shadow_falloff', 'damage_on_move', 'corner_radius', 'corner_radius_rotated', 'surface_change', 'damage_blur', 'popup_blur', 'multi_output', 'blur_resample', 'wallpaper_cache', 'blur_cache_backdrop', 'blur_cache_ab', 'blur_parity', 'alpha_bleed', 'translucent_parity', 'alpha_stage', 'effects_off', 'open_animation', 'close_animation', 'layer_shell_blur', 'layer_shell_notification', 'ext_background_effect_region', 'ext_background_effect_empty', 'ext_background_effect_clip', 'ext_background_effect_layer', 'ext_background_effect_backdrop', 'ext_background_effect_scale', 'perf_renderer_cost', 'card_at_scale_one', 'card_subsurfaces', 'card_live', 'card_move', 'card_clip', 'card_outputs']
	test(
		scenario,
		python3,
		args: [
			files(scenario + '.py'),
			fx_test_exe.full_path(),
			test_toplevel.full_path(),
		],
		suite: 'gpu',
		# The two benchmarks time the device. Meson runs tests in parallel by
		# default, and another compositor drawing its own frames is enough to
		# turn the cache's 0.3x into 1.2x — the run then fails on contention,
		# not on the code. An exclusive test waits for every other one.
		is_parallel: scenario != 'blur_cache_ab' and scenario != 'perf_renderer_cost',
	)
endforeach

