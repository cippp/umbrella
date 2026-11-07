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

# The client's half of the same channel: no wayland-server and no wlroots, because
# it is linked into a wayland client and a client is not a compositor. The one
# thing both halves have to agree on — how a line becomes argv — is a header
# (framing.h) rather than a shared object.
control_client_lib = static_library(
	'control_client',
	'control_client.c',
)

control_client_dep = declare_dependency(
	link_with: control_client_lib,
	include_directories: include_directories('.'),
)
