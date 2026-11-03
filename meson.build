project(
	'fx-test',
	'c',
	version: '0.1.0',
	license: 'MIT',
	meson_version: '>=1.0.0',
	default_options: [
		# c23, like wlroots: its logging macros use __VA_OPT__, and with an
		# older standard a wlr_log() call without arguments is a pedantic error
		'c_std=c23',
		'warning_level=3',
		'werror=true',
	],
)

cc = meson.get_compiler('c')

wlroots_dep = dependency('wlroots-0.21')
wayland_server_dep = dependency('wayland-server')

add_project_arguments(
	'-D_POSIX_C_SOURCE=200809L',
	'-DWLR_USE_UNSTABLE',
	'-Wno-unused-parameter',
	language: 'c',
)

# The control channel is built and tested before there is a compositor to run
# it in: it only needs wayland-server, and the test talks to it over its socket
# (docs/plan-fx-test.md F2).
subdir('lib/control')

fx_test_exe = executable(
	'fx-test',
	'main.c',
	dependencies: control_dep,
)

subdir('test')
