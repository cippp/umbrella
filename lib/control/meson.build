control_lib = static_library(
	'control',
	'control.c',
	dependencies: [wayland_server_dep, wlroots_dep],
)

control_dep = declare_dependency(
	link_with: control_lib,
	include_directories: include_directories('.'),
	dependencies: [wayland_server_dep, wlroots_dep],
)
