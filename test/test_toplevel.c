/*
 * The smallest client a scenario needs: a wl_surface with an xdg_toplevel, and
 * a loop that stays connected. It draws nothing, because what the effects are
 * tested on is a real client's surface and its geometry, not its content.
 *
 * It exits on its own when the compositor goes away, so a scenario can kill the
 * compositor and be sure nothing is left behind.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "xdg-shell-client-protocol.h"

struct client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct xdg_wm_base *wm_base;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	bool configured;
};

static void handle_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial) {
	xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
	.ping = handle_ping,
};

static void handle_xdg_surface_configure(void *data, struct xdg_surface *surface,
		uint32_t serial) {
	struct client *client = data;
	xdg_surface_ack_configure(surface, serial);
	client->configured = true;
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = handle_xdg_surface_configure,
};

static void handle_toplevel_configure(void *data, struct xdg_toplevel *toplevel,
		int32_t width, int32_t height, struct wl_array *states) {
}

static void handle_toplevel_close(void *data, struct xdg_toplevel *toplevel) {
}

static void handle_toplevel_bounds(void *data, struct xdg_toplevel *toplevel,
		int32_t width, int32_t height) {
}

static void handle_toplevel_wm_capabilities(void *data,
		struct xdg_toplevel *toplevel, struct wl_array *capabilities) {
}

static const struct xdg_toplevel_listener toplevel_listener = {
	.configure = handle_toplevel_configure,
	.close = handle_toplevel_close,
	.configure_bounds = handle_toplevel_bounds,
	.wm_capabilities = handle_toplevel_wm_capabilities,
};

static void handle_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct client *client = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		client->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		client->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, 1);
		xdg_wm_base_add_listener(client->wm_base, &wm_base_listener, client);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

int main(void) {
	struct client client = {0};

	client.display = wl_display_connect(NULL);
	if (client.display == NULL) {
		fprintf(stderr, "test-toplevel: cannot connect\n");
		return 1;
	}

	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &registry_listener, &client);
	wl_display_roundtrip(client.display);

	if (client.compositor == NULL || client.wm_base == NULL) {
		fprintf(stderr, "test-toplevel: no wl_compositor or xdg_wm_base\n");
		return 1;
	}

	client.surface = wl_compositor_create_surface(client.compositor);
	client.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base,
		client.surface);
	xdg_surface_add_listener(client.xdg_surface, &xdg_surface_listener, &client);
	client.toplevel = xdg_surface_get_toplevel(client.xdg_surface);
	xdg_toplevel_add_listener(client.toplevel, &toplevel_listener, &client);
	xdg_toplevel_set_title(client.toplevel, "test window");

	wl_surface_commit(client.surface);

	// The first commit has no buffer yet: it is what gets the configure. The
	// second one maps the window.
	while (!client.configured) {
		if (wl_display_dispatch(client.display) < 0) {
			fprintf(stderr, "test-toplevel: the compositor went away\n");
			return 1;
		}
	}
	wl_surface_commit(client.surface);
	wl_display_flush(client.display);

	printf("test-toplevel: mapped\n");
	fflush(stdout);

	// Stay connected: a scenario needs a mapped window, not a client that quits
	while (wl_display_dispatch(client.display) >= 0) {
	}

	return 0;
}
