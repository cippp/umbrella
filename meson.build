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
wayland_client_dep = dependency('wayland-client')
pixman_dep = dependency('pixman-1')

add_project_arguments(
	'-D_POSIX_C_SOURCE=200809L',
	'-DWLR_USE_UNSTABLE',
	'-Wno-unused-parameter',
	language: 'c',
)

# The protocol headers the test client needs, generated here rather than taken
# from wlroots' build tree: this project is a compositor and a client, and the
# client side is its own.
wayland_protos = dependency('wayland-protocols')
wl_protocol_dir = wayland_protos.get_variable('pkgdatadir')
wayland_scanner_dep = dependency('wayland-scanner', native: true)
wayland_scanner = find_program(
	wayland_scanner_dep.get_variable('wayland_scanner'),
	native: true,
)

xdg_shell_xml = wl_protocol_dir / 'stable/xdg-shell/xdg-shell.xml'
xdg_shell_client_header = custom_target(
	'xdg-shell-client-header',
	input: xdg_shell_xml,
	output: 'xdg-shell-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
xdg_shell_private_code = custom_target(
	'xdg-shell-private-code',
	input: xdg_shell_xml,
	output: 'xdg-shell-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# The control channel is built and tested before there is a compositor to run
# it in: it only needs wayland-server, and the test talks to it over its socket
# (docs/plan-fx-test.md F2).
subdir('lib/control')

fx_test_exe = executable(
	'fx-test',
	'main.c',
	dependencies: [control_dep, pixman_dep],
)

test_toplevel = executable(
	'test-toplevel',
	[
		'test/test_toplevel.c',
		xdg_shell_client_header,
		xdg_shell_private_code,
	],
	dependencies: wayland_client_dep,
)

subdir('test')
