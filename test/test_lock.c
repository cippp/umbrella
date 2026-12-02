/*
 * test-lock: a locker, small enough to be read in one sitting.
 *
 *   test-lock [--color RRGGBB[AA]] [--unlock-after MS] [--die-after MS]
 *
 * It takes `ext-session-lock-v1`, waits for `locked`, puts one surface on the
 * first output and paints it one colour. That is everything the protocol asks a
 * locker for, and everything a scenario needs to look at: the screen is the
 * colour the file said instead of the session, the keys do not reach the windows
 * under it, and the session is back when the lock is over.
 *
 * `--unlock-after` sends `unlock_and_destroy` after that many milliseconds —
 * the polite end, where the compositor brings the session back — and
 * `--die-after` leaves the process without unlocking, which is the locker that
 * crashed: the protocol says the session stays locked, and the compositor has
 * nothing left to draw but black. SIGUSR1 is the same polite end, for a scenario
 * that wants to choose the moment.
 *
 * What it prints, one line each and flushed: `test-lock: locked` when the
 * compositor answered, `test-lock: surface WxH` when the first frame is up,
 * `test-lock: pointer in` and `test-lock: pointer button` when the pointer is on
 * the lock's own surface — the half of the lock that is the locker's, and not
 * the session's — `test-lock: unlocked` when it asked to end, and
 * `test-lock: finished` when the compositor refused the lock it asked for
 * (another locker was already up).
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-session-lock-v1-client-protocol.h"

static struct wl_compositor *compositor = NULL;
static struct wl_shm *shm = NULL;
static struct wl_output *output = NULL;
static struct ext_session_lock_manager_v1 *lock_manager = NULL;
static struct ext_session_lock_v1 *lock = NULL;
static struct ext_session_lock_surface_v1 *lock_surface = NULL;
static struct wl_surface *surface = NULL;
static struct wl_buffer *buffer = NULL;
static struct wl_seat *seat = NULL;
static struct wl_pointer *pointer = NULL;
static struct wl_display *display = NULL;

static uint32_t color = 0xff0000;
static bool has_alpha = false;
static bool locked = false;
static bool finished = false;
static bool done = false;
// The request that ends the lock has been sent: the loop still has to flush it
// and let the compositor answer, or the process exits and the compositor reads
// that as the locker that died — which is the other half of this client
static bool unlocking = false;
static long unlocked_at = 0;

static uint32_t parse_color(const char *text) {
	uint32_t value = (uint32_t)strtoul(text, NULL, 16);

	if (strlen(text) == 8) {
		// RRGGBBAA as the scenarios write it, premultiplied like every buffer
		// here: libwayland does not do it for us
		uint32_t alpha = value & 0xff;
		uint32_t rgb = value >> 8;
		uint32_t r = ((rgb >> 16) & 0xff) * alpha / 255;
		uint32_t g = ((rgb >> 8) & 0xff) * alpha / 255;
		uint32_t b = (rgb & 0xff) * alpha / 255;
		return (alpha << 24) | (r << 16) | (g << 8) | b;
	}
	return 0xff000000u | (value & 0xffffff);
}

static int create_shm_file(size_t size) {
	char name[64];
	snprintf(name, sizeof(name), "/test-lock-%d", getpid());
	int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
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

/* One flat buffer of one colour, the same the other fixture client draws: it
 * lives as long as the process, because the compositor may still be holding it */
static bool paint(int width, int height) {
	if (width <= 0 || height <= 0) {
		return false;
	}
	int stride = width * 4;
	size_t size = (size_t)stride * (size_t)height;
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
		data[i] = color;
	}
	munmap(data, size);

	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int32_t)size);
	buffer = wl_shm_pool_create_buffer(pool, 0, width, height, stride,
		has_alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (buffer == NULL) {
		return false;
	}
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, width, height);
	wl_surface_commit(surface);
	printf("test-lock: surface %dx%d\n", width, height);
	fflush(stdout);
	return true;
}

static void handle_lock_surface_configure(void *data,
		struct ext_session_lock_surface_v1 *lock_surface, uint32_t serial,
		uint32_t width, uint32_t height) {
	ext_session_lock_surface_v1_ack_configure(lock_surface, serial);
	paint((int)width, (int)height);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {
	.configure = handle_lock_surface_configure,
};

static void handle_locked(void *data, struct ext_session_lock_v1 *lock) {
	locked = true;
	printf("test-lock: locked\n");
	fflush(stdout);
	if (output == NULL || surface == NULL) {
		// No output to cover: the lock is still the lock, and the compositor
		// draws its black until a surface arrives
		fprintf(stderr, "test-lock: no output to lock\n");
		return;
	}
	lock_surface = ext_session_lock_v1_get_lock_surface(lock, surface, output);
	if (lock_surface == NULL) {
		fprintf(stderr, "test-lock: cannot make the lock surface\n");
		return;
	}
	ext_session_lock_surface_v1_add_listener(lock_surface,
		&lock_surface_listener, NULL);
}

static void handle_finished(void *data, struct ext_session_lock_v1 *lock) {
	finished = true;
	printf("test-lock: finished\n");
	fflush(stdout);
	done = true;
}

static const struct ext_session_lock_v1_listener lock_listener = {
	.locked = handle_locked,
	.finished = handle_finished,
};

/* The pointer, because the lock surface is what it is for: a locker draws a
 * field and a button, and a compositor that is locked and gives the pointer to
 * the screen behind is a lock with nothing to type on. One line per event, which
 * is what a scenario reads in the log. */
static void handle_pointer_enter(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
		wl_fixed_t sy) {
	if (surface == NULL) {
		return;
	}
	printf("test-lock: pointer in\n");
	fflush(stdout);
}

static void handle_pointer_leave(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface) {
	printf("test-lock: pointer out\n");
	fflush(stdout);
}

static void handle_pointer_motion(void *data, struct wl_pointer *pointer,
		uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
}

static void handle_pointer_button(void *data, struct wl_pointer *pointer,
		uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	printf("test-lock: pointer button\n");
	fflush(stdout);
}

static void handle_pointer_axis(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
}

static void handle_pointer_frame(void *data, struct wl_pointer *pointer) {
}

static void handle_pointer_axis_source(void *data, struct wl_pointer *pointer,
		uint32_t source) {
}

static void handle_pointer_axis_stop(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis) {
}

static void handle_pointer_axis_discrete(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t discrete) {
}

static void handle_pointer_axis_value120(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t value120) {
}

static void handle_pointer_axis_relative_direction(void *data,
		struct wl_pointer *pointer, uint32_t axis, uint32_t direction) {
}

static const struct wl_pointer_listener pointer_listener = {
	.enter = handle_pointer_enter,
	.leave = handle_pointer_leave,
	.motion = handle_pointer_motion,
	.button = handle_pointer_button,
	.axis = handle_pointer_axis,
	.frame = handle_pointer_frame,
	.axis_source = handle_pointer_axis_source,
	.axis_stop = handle_pointer_axis_stop,
	.axis_discrete = handle_pointer_axis_discrete,
	.axis_value120 = handle_pointer_axis_value120,
	.axis_relative_direction = handle_pointer_axis_relative_direction,
};

static void handle_seat_capabilities(void *data, struct wl_seat *seat,
		uint32_t capabilities) {
	if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0 && pointer == NULL) {
		pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(pointer, &pointer_listener, NULL);
	} else if ((capabilities & WL_SEAT_CAPABILITY_POINTER) == 0
			&& pointer != NULL) {
		wl_pointer_destroy(pointer);
		pointer = NULL;
	}
}

static void handle_seat_name(void *data, struct wl_seat *seat,
		const char *name) {
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = handle_seat_capabilities,
	.name = handle_seat_name,
};

static void handle_signal(int signo) {
	(void)signo;
	done = true;
}

static void unlock(void) {
	if (!locked || lock == NULL || unlocking) {
		return;
	}
	printf("test-lock: unlocked\n");
	fflush(stdout);
	ext_session_lock_v1_unlock_and_destroy(lock);
	lock = NULL;
	unlocking = true;
}

static void handle_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *interface, uint32_t version) {
	(void)data;
	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
			version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_output_interface.name) == 0 && output == NULL) {
		output = wl_registry_bind(registry, name, &wl_output_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0 && seat == NULL) {
		seat = wl_registry_bind(registry, name, &wl_seat_interface,
			version < 7 ? version : 7);
		wl_seat_add_listener(seat, &seat_listener, NULL);
	} else if (strcmp(interface, ext_session_lock_manager_v1_interface.name)
			== 0) {
		lock_manager = wl_registry_bind(registry, name,
			&ext_session_lock_manager_v1_interface, 1);
	}
}

static void handle_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	(void)data;
	(void)registry;
	(void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = handle_global,
	.global_remove = handle_global_remove,
};

int main(int argc, char **argv) {
	int unlock_after = 0;
	int die_after = 0;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--color") == 0 && i + 1 < argc) {
			const char *text = argv[++i];
			color = parse_color(text);
			has_alpha = strlen(text) == 8;
		} else if (strcmp(argv[i], "--unlock-after") == 0 && i + 1 < argc) {
			unlock_after = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--die-after") == 0 && i + 1 < argc) {
			die_after = atoi(argv[++i]);
		} else {
			fprintf(stderr, "test-lock: unknown argument: %s\n", argv[i]);
			return 2;
		}
	}

	display = wl_display_connect(NULL);
	if (display == NULL) {
		fprintf(stderr, "test-lock: cannot connect to the compositor\n");
		return 1;
	}
	struct wl_registry *registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_listener, NULL);
	// Two roundtrips: the globals, and what the binds above them send
	if (wl_display_roundtrip(display) < 0
			|| wl_display_roundtrip(display) < 0) {
		fprintf(stderr, "test-lock: the compositor went away\n");
		return 1;
	}

	if (lock_manager == NULL || compositor == NULL || shm == NULL) {
		fprintf(stderr, "test-lock: no session lock manager%s\n",
			lock_manager == NULL ? "" : " (or no compositor/shm)");
		return 1;
	}
	surface = wl_compositor_create_surface(compositor);
	if (surface == NULL) {
		fprintf(stderr, "test-lock: cannot make the surface\n");
		return 1;
	}
	lock = ext_session_lock_manager_v1_lock(lock_manager);
	ext_session_lock_v1_add_listener(lock, &lock_listener, NULL);
	wl_display_flush(display);

	struct sigaction action = { .sa_handler = handle_signal };
	sigaction(SIGUSR1, &action, NULL);
	sigaction(SIGTERM, &action, NULL);

	struct timespec start;
	clock_gettime(CLOCK_MONOTONIC, &start);

	while (!done) {
		// The canonical libwayland loop, with a poll timeout because this client
		// has two clocks in it as well as a socket
		while (wl_display_prepare_read(display) != 0) {
			if (wl_display_dispatch_pending(display) < 0) {
				goto out;
			}
		}
		wl_display_flush(display);
		struct pollfd pfd = { .fd = wl_display_get_fd(display),
			.events = POLLIN };
		int ready = poll(&pfd, 1, 10);
		if (ready > 0) {
			if (wl_display_read_events(display) < 0
					|| wl_display_dispatch_pending(display) < 0) {
				goto out;
			}
		} else {
			wl_display_cancel_read(display);
			if (ready < 0 && errno != EINTR) {
				break;
			}
		}

		struct timespec now;
		clock_gettime(CLOCK_MONOTONIC, &now);
		long elapsed = (now.tv_sec - start.tv_sec) * 1000
			+ (now.tv_nsec - start.tv_nsec) / 1000000;
		if (die_after > 0 && elapsed >= die_after) {
			// The locker that crashed: no unlock, no destroy, nothing said
			fflush(stdout);
			_exit(0);
		}
		if (unlock_after > 0 && elapsed >= unlock_after) {
			unlock();
		}
		if (unlocking) {
			// Sent, and given its time on the wire: the compositor's `finished`
			// is the answer, and a locker that left before it is a locker that
			// crashed
			if (unlocked_at == 0) {
				unlocked_at = elapsed;
			}
			wl_display_flush(display);
			if (elapsed - unlocked_at >= 200) {
				done = true;
			}
		}
	}

out:
	// A lock still in hand here was not unlocked: the process is ending, and the
	// connection closing is what the compositor sees as the locker that died
	return 0;
}
