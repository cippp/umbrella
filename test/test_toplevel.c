/*
 * The smallest client a scenario needs: a wl_surface with an xdg_toplevel, and
 * a loop that stays connected. It draws one flat rectangle, because a scenario
 * compares pixels and needs to know what the window looked like: the effects
 * are still tested on a real client's surface, only now the content is
 * something the test chose.
 *
 *   test-toplevel [--size WxH] [--color RRGGBB[AA]] [--toggle RRGGBB[AA]]
 *
 * The colour takes an alpha as a second half (`10101080`, the same value dwl's
 * scenarios use), and then the buffer is ARGB8888 instead of XRGB8888: a
 * translucent window is what makes the compositor blend, and a scenario that
 * moves one compares what it composited.
 *
 * `--toggle` is the colour the window commits on SIGUSR1 (the `signal_client`
 * command): that is how a scenario changes what a window contains without
 * depending on time, and the damage of that commit is what it compares.
 *
 * It exits on its own when the compositor goes away, so a scenario can kill the
 * compositor and be sure nothing is left behind.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include <wayland-client-core.h>
#include <wayland-client-protocol.h>

#include "xdg-shell-client-protocol.h"

#define DEFAULT_WIDTH 200
#define DEFAULT_HEIGHT 150
#define DEFAULT_COLOR 0xffffffff

struct client {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	bool configured;

	int width;
	int height;
	uint32_t color;
	bool has_alpha;
	// What SIGUSR1 switches to; both fields swap with the colour, because the
	// two colours need not agree on whether they have an alpha
	uint32_t toggle_color;
	bool toggle_has_alpha;
	bool has_toggle;
};

/* A signal handler cannot talk to Wayland, so it wakes the loop through a pipe:
 * the SIGUSR1 only writes one byte, and the loop does the drawing. */
static int signal_pipe[2] = { -1, -1 };

static void handle_sigusr1(int signal_number);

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
	struct client *client = data;
	// 0 means "you choose", which this client does
	if (width > 0 && height > 0) {
		client->width = width;
		client->height = height;
	}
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

/* A shared memory file that only this process and the compositor can reach: it
 * is unlinked immediately, so a crash leaves nothing behind. */
static int create_shm_file(size_t size) {
	char name[64];
	int fd;

	snprintf(name, sizeof(name), "/test-toplevel-%d", getpid());
	fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		return -1;
	}
	shm_unlink(name);
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static bool draw(struct client *client) {
	int stride = client->width * 4;
	size_t size = (size_t)stride * (size_t)client->height;

	int fd = create_shm_file(size);
	if (fd < 0) {
		return false;
	}
	uint32_t *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return false;
	}
	for (size_t i = 0; i < size / sizeof(*data); i++) {
		data[i] = client->color;
	}
	munmap(data, size);

	struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, fd, (int32_t)size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, client->width,
		client->height, stride,
		client->has_alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	// The buffer holds the file open; the fd itself is not needed any more
	close(fd);

	wl_surface_attach(client->surface, buffer, 0, 0);
	wl_surface_damage_buffer(client->surface, 0, 0, client->width, client->height);
	wl_surface_commit(client->surface);
	// The buffer lives as long as the process: the compositor may still be
	// holding it, and releasing it early would be a protocol error
	return true;
}

static void handle_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct client *client = data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		client->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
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

static bool parse_size(const char *value, int *width, int *height) {
	char *end = NULL;
	long w = strtol(value, &end, 10);
	if (end == value || (*end != 'x' && *end != 'X')) {
		return false;
	}
	char *start = end + 1;
	long h = strtol(start, &end, 10);
	if (end == start || *end != '\0' || w <= 0 || h <= 0 || w > 16384 || h > 16384) {
		return false;
	}
	*width = (int)w;
	*height = (int)h;
	return true;
}

static bool parse_color(const char *value, uint32_t *color, bool *has_alpha) {
	size_t len = strlen(value);
	if (len != 6 && len != 8) {
		return false;
	}
	char *end = NULL;
	unsigned long parsed = strtoul(value, &end, 16);
	if (end == value || *end != '\0') {
		return false;
	}
	// The buffer word is 0xAARRGGBB in the shm formats, so the digits have to be
	// rearranged: RRGGBBAA on the command line, alpha first in the word
	uint32_t rgb = (uint32_t)parsed;
	uint32_t alpha = 0xff;
	if (len == 8) {
		alpha = rgb & 0xff;
		rgb >>= 8;
	}
	*color = (alpha << 24) | rgb;
	*has_alpha = len == 8;
	return true;
}

static void handle_sigusr1(int signal_number) {
	(void)signal_number;
	const char byte = 1;
	// A short write to a pipe is the one thing a handler may do; if the loop is
	// behind, one byte per pending signal is all it needs
	ssize_t written = write(signal_pipe[1], &byte, 1);
	(void)written;
}

/* The SIGUSR1 arrives on the pipe: switch to the other colour and commit one
 * full buffer of it, which is the new content the compositor has to damage. */
static bool apply_toggle(struct client *client) {
	uint32_t color = client->color;
	bool has_alpha = client->has_alpha;
	client->color = client->toggle_color;
	client->has_alpha = client->toggle_has_alpha;
	client->toggle_color = color;
	client->toggle_has_alpha = has_alpha;

	return draw(client);
}

int main(int argc, char **argv) {
	struct client client = {
		.width = DEFAULT_WIDTH,
		.height = DEFAULT_HEIGHT,
		.color = DEFAULT_COLOR,
	};

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
			if (!parse_size(argv[++i], &client.width, &client.height)) {
				fprintf(stderr, "test-toplevel: --size wants WxH\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--color") == 0 && i + 1 < argc) {
			if (!parse_color(argv[++i], &client.color, &client.has_alpha)) {
				fprintf(stderr, "test-toplevel: --color wants RRGGBB or RRGGBBAA\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--toggle") == 0 && i + 1 < argc) {
			if (!parse_color(argv[++i], &client.toggle_color,
					&client.toggle_has_alpha)) {
				fprintf(stderr, "test-toplevel: --toggle wants RRGGBB or RRGGBBAA\n");
				return 1;
			}
			client.has_toggle = true;
		} else {
			fprintf(stderr, "usage: %s [--size WxH] [--color RRGGBB[AA]]"
				" [--toggle RRGGBB[AA]]\n", argv[0]);
			return 1;
		}
	}

	client.display = wl_display_connect(NULL);
	if (client.display == NULL) {
		fprintf(stderr, "test-toplevel: cannot connect\n");
		return 1;
	}

	client.registry = wl_display_get_registry(client.display);
	wl_registry_add_listener(client.registry, &registry_listener, &client);
	wl_display_roundtrip(client.display);

	if (client.compositor == NULL || client.wm_base == NULL || client.shm == NULL) {
		fprintf(stderr, "test-toplevel: no wl_compositor, wl_shm or xdg_wm_base\n");
		return 1;
	}

	client.surface = wl_compositor_create_surface(client.compositor);
	client.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base,
		client.surface);
	xdg_surface_add_listener(client.xdg_surface, &xdg_surface_listener, &client);
	client.toplevel = xdg_surface_get_toplevel(client.xdg_surface);
	xdg_toplevel_add_listener(client.toplevel, &toplevel_listener, &client);
	xdg_toplevel_set_title(client.toplevel, "test window");
	xdg_toplevel_set_app_id(client.toplevel, "fx-test-toplevel");

	wl_surface_commit(client.surface);

	// The first commit has no buffer yet: it is what gets the configure. The
	// second one maps the window.
	while (!client.configured) {
		if (wl_display_dispatch(client.display) < 0) {
			fprintf(stderr, "test-toplevel: the compositor went away\n");
			return 1;
		}
	}
	if (!draw(&client)) {
		fprintf(stderr, "test-toplevel: cannot create the buffer\n");
		return 1;
	}
	wl_display_flush(client.display);

	printf("test-toplevel: mapped %dx%d\n", client.width, client.height);
	fflush(stdout);

	if (client.has_toggle) {
		if (pipe(signal_pipe) < 0) {
			fprintf(stderr, "test-toplevel: cannot create the signal pipe\n");
			return 1;
		}
		// Both ends non-blocking: the handler may only write and must not wait
		// for room, and the loop drains what is there without waiting for more.
		// Neither fd may survive into the compositor.
		for (int i = 0; i < 2; i++) {
			fcntl(signal_pipe[i], F_SETFD, FD_CLOEXEC);
			fcntl(signal_pipe[i], F_SETFL, O_NONBLOCK);
		}
		struct sigaction sa = { .sa_handler = handle_sigusr1 };
		sigemptyset(&sa.sa_mask);
		sigaction(SIGUSR1, &sa, NULL);
	}

	// Stay connected: a scenario needs a mapped window, not a client that quits
	while (true) {
		struct pollfd fds[2] = {
			{ .fd = wl_display_get_fd(client.display), .events = POLLIN },
			{ .fd = signal_pipe[0], .events = POLLIN },
		};
		if (wl_display_flush(client.display) < 0 && errno != EAGAIN) {
			fprintf(stderr, "test-toplevel: the compositor went away\n");
			return 1;
		}
		if (poll(fds, client.has_toggle ? 2 : 1, -1) < 0) {
			if (errno == EINTR) {
				continue;
			}
			return 1;
		}
		if (client.has_toggle && (fds[1].revents & POLLIN)) {
			char bytes[16];
			while (read(signal_pipe[0], bytes, sizeof(bytes)) > 0) {
			}
			if (!apply_toggle(&client)) {
				fprintf(stderr, "test-toplevel: cannot create the buffer\n");
				return 1;
			}
			wl_display_flush(client.display);
		}
		if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
			if (wl_display_dispatch(client.display) < 0) {
				break;
			}
		}
	}

	return 0;
}
