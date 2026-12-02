project(
	'umbrella',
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

wlroots_dep = dependency('wlrain-0.21')
wayland_server_dep = dependency('wayland-server')
wayland_client_dep = dependency('wayland-client')
pixman_dep = dependency('pixman-1')
# `--wm` turns a keycode into a keysym; the tests never see a key
xkbcommon_dep = dependency('xkbcommon')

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

# ext-background-effect-v1 is an upstream staging protocol. Only the client
# side is generated here: the compositor gets it from wlroots (the server code is
# inside libwlroots and the API is its `wlr_ext_background_effect_manager_v1`),
# while the test client has to speak the protocol itself.
bg_effect_xml = wl_protocol_dir / 'staging/ext-background-effect/ext-background-effect-v1.xml'
bg_effect_client_header = custom_target(
	'ext-background-effect-client-header',
	input: bg_effect_xml,
	output: 'ext-background-effect-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
bg_effect_private_code = custom_target(
	'ext-background-effect-private-code',
	input: bg_effect_xml,
	output: 'ext-background-effect-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# ext-foreign-toplevel-list-v1: the list a screenshot program reads to name a
# window. Only the client side is generated here — the compositor's is wlroots'
# `wlr_ext_foreign_toplevel_list_v1`.
ftl_xml = wl_protocol_dir / 'staging/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml'
ftl_client_header = custom_target(
	'ext-foreign-toplevel-list-client-header',
	input: ftl_xml,
	output: 'ext-foreign-toplevel-list-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
ftl_private_code = custom_target(
	'ext-foreign-toplevel-list-private-code',
	input: ftl_xml,
	output: 'ext-foreign-toplevel-list-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# ext-idle-notify-v1: the notification a locker's daemon asks for. Only the client
# side is generated here — the compositor's is wlroots' `wlr_idle_notify_v1`
idle_xml = wl_protocol_dir / 'staging/ext-idle-notify/ext-idle-notify-v1.xml'
idle_client_header = custom_target(
	'ext-idle-notify-client-header',
	input: idle_xml,
	output: 'ext-idle-notify-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
idle_private_code = custom_target(
	'ext-idle-notify-private-code',
	input: idle_xml,
	output: 'ext-idle-notify-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# idle-inhibit-unstable-v1: the other end of the same clock — a client that says
# it must not go idle. Only the client side here: the compositor's is wlroots'
# `wlr_idle_inhibit_v1`
idle_inhibit_xml = wl_protocol_dir / 'unstable/idle-inhibit/idle-inhibit-unstable-v1.xml'
idle_inhibit_client_header = custom_target(
	'idle-inhibit-client-header',
	input: idle_inhibit_xml,
	output: 'idle-inhibit-unstable-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
idle_inhibit_private_code = custom_target(
	'idle-inhibit-private-code',
	input: idle_inhibit_xml,
	output: 'idle-inhibit-unstable-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# ext-session-lock-v1 is staging, and the lock client is the only thing here that
# speaks it: test-lock takes a lock, paints its surface one colour and ends it
session_lock_xml = wl_protocol_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml'
session_lock_client_header = custom_target(
	'ext-session-lock-client-header',
	input: session_lock_xml,
	output: 'ext-session-lock-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
session_lock_private_code = custom_target(
	'ext-session-lock-private-code',
	input: session_lock_xml,
	output: 'ext-session-lock-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# wp-fractional-scale-v1 is staging too, and the test client speaks both sides of
# its one event: the compositor sends a preferred scale (wlroots' own
# `wlr_fractional_scale_manager_v1` is on the server side), and the client picks
# a buffer scale from it, like a real toolkit.
fractional_scale_xml = wl_protocol_dir / 'staging/fractional-scale/fractional-scale-v1.xml'
fractional_scale_client_header = custom_target(
	'fractional-scale-client-header',
	input: fractional_scale_xml,
	output: 'fractional-scale-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
fractional_scale_private_code = custom_target(
	'fractional-scale-private-code',
	input: fractional_scale_xml,
	output: 'fractional-scale-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# wp-presentation: the feedback a client gets on a frame. It is stable, and the
# client prints what it was told (the refresh interval and the sequence number)
# so a scenario can assert on it: a compositor that never sends `presented`
# leaves the file empty, and a pixel probe cannot see the difference
presentation_xml = wl_protocol_dir / 'stable/presentation-time/presentation-time.xml'
presentation_client_header = custom_target(
	'presentation-time-client-header',
	input: presentation_xml,
	output: 'presentation-time-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
presentation_private_code = custom_target(
	'presentation-time-private-code',
	input: presentation_xml,
	output: 'presentation-time-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# xdg-activation-v1 is staging, and the test client asks for a window to be
# brought forward with it (the `activate` command): a compositor that implements
# the global has a policy to answer, and this is the only way a scenario can ask
# it to.
activation_xml = wl_protocol_dir / 'staging/xdg-activation/xdg-activation-v1.xml'
activation_client_header = custom_target(
	'xdg-activation-client-header',
	input: activation_xml,
	output: 'xdg-activation-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
activation_private_code = custom_target(
	'xdg-activation-private-code',
	input: activation_xml,
	output: 'xdg-activation-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# wlr-layer-shell is not an upstream wayland-protocols protocol: it lives in
# wlroots, and this checkout has its XML (the copy dwl builds its client from is
# the same file). Both sides are generated here: the client side like xdg-shell's
# above, and the server header because wlroots' own `wlr/types/
# wlr_layer_shell_v1.h` includes it, and the headers of an uninstalled wlroots
# are only reachable through its pkg-config flags, which do not name the
# directory its build puts that header in.
layer_shell_xml = files('protocols/wlr-layer-shell-unstable-v1.xml')
layer_shell_server_header = custom_target(
	'wlr-layer-shell-server-header',
	input: layer_shell_xml,
	output: 'wlr-layer-shell-unstable-v1-protocol.h',
	command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)
layer_shell_client_header = custom_target(
	'wlr-layer-shell-client-header',
	input: layer_shell_xml,
	output: 'wlr-layer-shell-unstable-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
layer_shell_private_code = custom_target(
	'wlr-layer-shell-private-code',
	input: layer_shell_xml,
	output: 'wlr-layer-shell-unstable-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# wlr-foreign-toplevel-management is wlroots' own protocol too (the XML is the
# one its build tree carries, copied here like layer-shell's): a bar reads the
# list of windows through it, and this client is the bar a scenario can run
foreign_toplevel_xml = files('protocols/wlr-foreign-toplevel-management-unstable-v1.xml')
foreign_toplevel_client_header = custom_target(
	'wlr-foreign-toplevel-client-header',
	input: foreign_toplevel_xml,
	output: 'wlr-foreign-toplevel-management-unstable-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
foreign_toplevel_private_code = custom_target(
	'wlr-foreign-toplevel-private-code',
	input: foreign_toplevel_xml,
	output: 'wlr-foreign-toplevel-management-unstable-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# The two decoration protocols, client side only: the compositor's half is in
# wlroots (`wlr_xdg_decoration_v1`, `wlr_server_decoration`), while a client that
# asks for server-side decorations has to speak the protocol itself. xdg-decoration
# is an upstream one; the KDE one is obsolete, kept because GTK never adopted
# xdg-decoration and is the client that still asks through it (docs/wet-wm.md).
decoration_xml = wl_protocol_dir / 'unstable/xdg-decoration/xdg-decoration-unstable-v1.xml'
decoration_client_header = custom_target(
	'xdg-decoration-client-header',
	input: decoration_xml,
	output: 'xdg-decoration-unstable-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
decoration_private_code = custom_target(
	'xdg-decoration-private-code',
	input: decoration_xml,
	output: 'xdg-decoration-unstable-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)
kde_decoration_xml = files('protocols/server-decoration.xml')
kde_decoration_client_header = custom_target(
	'server-decoration-client-header',
	input: kde_decoration_xml,
	output: 'server-decoration-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
kde_decoration_private_code = custom_target(
	'server-decoration-private-code',
	input: kde_decoration_xml,
	output: 'server-decoration-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# text-input-v3 is upstream and unstable, client side only again: wlroots has the
# server half (`wlr_text_input_v3`), and the test client binds it so that a
# compositor's enter/leave for a field can be exercised at all. It needs no input
# method: the protocol's job here is that a client is *told* which of its
# surfaces the keyboard is on.
text_input_xml = wl_protocol_dir / 'unstable/text-input/text-input-unstable-v3.xml'
text_input_client_header = custom_target(
	'text-input-v3-client-header',
	input: text_input_xml,
	output: 'text-input-unstable-v3-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
text_input_private_code = custom_target(
	'text-input-v3-private-code',
	input: text_input_xml,
	output: 'text-input-unstable-v3-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

# The control channel is built and tested before there is a compositor to run
# it in: it only needs wayland-server, and the test talks to it over its socket
# (docs/plan-umbrella.md F2).
subdir('lib/control')

fx_test_exe = executable(
	'umbrella',
	'main.c',
	layer_shell_server_header,
	dependencies: [control_dep, pixman_dep, xkbcommon_dep],
)

test_toplevel = executable(
	'test-toplevel',
	[
		'test/test_toplevel.c',
		xdg_shell_client_header,
		xdg_shell_private_code,
		layer_shell_client_header,
		layer_shell_private_code,
		bg_effect_client_header,
		bg_effect_private_code,
		ftl_client_header,
		ftl_private_code,
		fractional_scale_client_header,
		fractional_scale_private_code,
		presentation_client_header,
		presentation_private_code,
		idle_client_header,
		idle_private_code,
		idle_inhibit_client_header,
		idle_inhibit_private_code,
		activation_client_header,
		activation_private_code,
		decoration_client_header,
		decoration_private_code,
		kde_decoration_client_header,
		kde_decoration_private_code,
		text_input_client_header,
		text_input_private_code,
		foreign_toplevel_client_header,
		foreign_toplevel_private_code,
	],
	dependencies: [wayland_client_dep, control_client_dep],
)

# The locker: a client and not a window, so it is not a mode of the one above —
# it draws nothing but the lock's own surface and has no toplevel to ask for
test_lock = executable(
	'test-lock',
	[
		'test/test_lock.c',
		session_lock_client_header,
		session_lock_private_code,
	],
	dependencies: [wayland_client_dep],
)

subdir('test')
