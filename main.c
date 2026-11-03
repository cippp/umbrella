/*
 * The minimal compositor of the test project: a scene, one headless output and
 * a seat. No tiling, no layer shell, no keybindings — the window manager in this
 * project is the test, and the code a scenario exercises should be the effects,
 * not the tiling.
 *
 * Configuration, all by environment, so a scenario can start it without a
 * config file:
 *
 *   FX_TEST_WIDTH, FX_TEST_HEIGHT   the headless output, 1280x720 by default
 *   FX_TEST_CONTROL                 the control socket, /tmp/fx-test-control.sock
 *   WLR_RENDERER                    passed through to wlroots (gles2 or vulkan)
 *
 * The control channel is one line here: everything else about it belongs to the
 * channel library or to the commands registered on it.
 */
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/render/allocator.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>

#include "control.h"

#define DEFAULT_WIDTH 1280
#define DEFAULT_HEIGHT 720
#define DEFAULT_CONTROL "/tmp/fx-test-control.sock"

struct wm;

struct output {
	struct wm *wm;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;

	struct wl_listener frame;
	struct wl_listener commit;
	struct wl_listener destroy;

	struct wl_list link; // wm.outputs
};

/* A mapped toplevel, with the id the control channel gives it: a scenario moves,
 * focuses and kills windows by that id, never by the order they happened to
 * connect in. */
struct client {
	struct wm *wm;
	int id;
	struct wlr_xdg_toplevel *toplevel;
	struct wlr_scene_tree *scene_tree;

	struct wl_listener destroy;

	struct wl_list link; // wm.clients
};

struct wm {
	struct wl_display *display;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *output_layout;
	struct wlr_seat *seat;
	struct control *control;

	struct wl_listener new_output;
	bool new_output_added;
	struct wl_list outputs;

	struct wl_listener new_toplevel;
	bool new_toplevel_added;
	struct wl_list clients;
	int next_client_id;

	// One spawn in flight at a time: its reply is sent when its window arrives
	bool spawn_pending;
	pid_t spawn_pgid;

	// "settle" is answered at the next committed frame, not when it arrives
	bool settle_pending;
	struct wlr_output *settle_output;
};

/* Destroys whatever exists, in the order wlroots wants: no listener may be left
 * on an object that is being freed. */
static void wm_fini(struct wm *wm) {
	if (wm->new_output_added) {
		wl_list_remove(&wm->new_output.link);
	}
	if (wm->new_toplevel_added) {
		wl_list_remove(&wm->new_toplevel.link);
	}
	control_destroy(wm->control);
	if (wm->backend != NULL) {
		wlr_backend_destroy(wm->backend);
	}
	if (wm->allocator != NULL) {
		wlr_allocator_destroy(wm->allocator);
	}
	if (wm->renderer != NULL) {
		wlr_renderer_destroy(wm->renderer);
	}
	if (wm->display != NULL) {
		wl_display_destroy(wm->display);
	}
}

static int env_int(const char *name, int fallback) {
	const char *value = getenv(name);
	if (value == NULL || *value == '\0') {
		return fallback;
	}
	char *end = NULL;
	long parsed = strtol(value, &end, 10);
	if (end == value || parsed <= 0 || parsed > 16384) {
		wlr_log(WLR_ERROR, "%s=%s is not a size, using %d", name, value,
			fallback);
		return fallback;
	}
	return (int)parsed;
}

static void handle_output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);

	if (!wlr_scene_output_commit(output->scene_output, NULL)) {
		return;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(output->scene_output, &now);
}

/* The answer to "settle": the frame it was waiting for has been committed, so
 * everything the harness did before it is on screen. */
static void handle_output_commit(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, commit);
	struct wm *wm = output->wm;
	struct wlr_output_event_commit *event = data;

	if (!wm->settle_pending || output->wlr_output != wm->settle_output) {
		return;
	}
	if (event->state == NULL ||
			!(event->state->committed & WLR_OUTPUT_STATE_BUFFER)) {
		return;
	}

	wm->settle_pending = false;
	control_reply_ok(wm->control, "settle");
	control_reply_send(wm->control);
}

static void handle_output_destroy(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, destroy);
	if (output->wm->settle_output == output->wlr_output) {
		output->wm->settle_pending = false;
		output->wm->settle_output = NULL;
	}
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->commit.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

static void add_output(struct wm *wm, struct wlr_output *wlr_output) {
	struct output *output = calloc(1, sizeof(*output));
	if (output == NULL) {
		return;
	}
	wlr_output_init_render(wlr_output, wm->allocator, wm->renderer);

	struct wlr_output_layout_output *layout_output =
		wlr_output_layout_add_auto(wm->output_layout, wlr_output);
	if (layout_output == NULL) {
		free(output);
		return;
	}

	output->wm = wm;
	output->wlr_output = wlr_output;
	output->scene_output = wlr_scene_output_create(wm->scene, wlr_output);
	if (output->scene_output == NULL) {
		free(output);
		return;
	}
	wlr_scene_output_layout_add_output(wm->scene_layout, layout_output,
		output->scene_output);

	// A headless output starts disabled, and a disabled output never asks for a
	// frame: enabling it is what makes the scene render at all.
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "fx-test: cannot enable the output");
	}
	wlr_output_state_finish(&state);

	output->frame.notify = handle_output_frame;
	wl_signal_add(&wlr_output->events.frame, &output->frame);
	output->commit.notify = handle_output_commit;
	wl_signal_add(&wlr_output->events.commit, &output->commit);
	output->destroy.notify = handle_output_destroy;
	wl_signal_add(&wlr_output->events.destroy, &output->destroy);

	wl_list_insert(&wm->outputs, &output->link);
}

static void handle_new_output(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_output);
	add_output(wm, data);
}

static void handle_client_destroy(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, destroy);
	wl_list_remove(&client->destroy.link);
	wl_list_remove(&client->link);
	free(client);
}

/* A toplevel is a client from the moment it exists: it gets an id, a scene node
 * and an entry in the list, and a pending spawn_client is answered with that id.
 *
 * The spawn is matched by process group, not by "the next window to arrive": a
 * background client (a notification daemon, a portal) would otherwise take the
 * ACK and every scenario after it would talk about the wrong window. */
static void handle_new_toplevel(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_toplevel);
	struct wlr_xdg_toplevel *toplevel = data;

	struct client *client = calloc(1, sizeof(*client));
	if (client == NULL) {
		return;
	}
	client->wm = wm;
	client->id = ++wm->next_client_id;
	client->toplevel = toplevel;
	client->scene_tree = wlr_scene_xdg_surface_create(&wm->scene->tree,
		toplevel->base);
	if (client->scene_tree == NULL) {
		free(client);
		return;
	}

	client->destroy.notify = handle_client_destroy;
	wl_signal_add(&toplevel->events.destroy, &client->destroy);
	wl_list_insert(&wm->clients, &client->link);

	wlr_log(WLR_DEBUG, "fx-test: client %d", client->id);

	if (!wm->spawn_pending) {
		return;
	}

	pid_t pid = 0;
	if (toplevel->base->surface->resource != NULL) {
		wl_client_get_credentials(
			wl_resource_get_client(toplevel->base->surface->resource), &pid, NULL,
			NULL);
	}
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", client->id);
	control_reply_send(wm->control);
}

/* Starts a program the way a scenario needs it: its own process group, so it can
 * be killed as a tree, and Wayland backends pinned for the toolkits that would
 * otherwise pick X11 underneath a test compositor. */
static void cmd_spawn_client(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 2) {
		control_reply_err(control, argv[0], "usage: spawn_client <command>");
		return;
	}

	char command[4096] = {0};
	size_t len = 0;
	for (int i = 1; i < argc; i++) {
		int n = snprintf(command + len, sizeof(command) - len, "%s%s",
			i > 1 ? " " : "", argv[i]);
		if (n < 0 || (size_t)n >= sizeof(command) - len) {
			control_reply_err(control, argv[0], "command too long");
			return;
		}
		len += (size_t)n;
	}

	pid_t pid = fork();
	if (pid < 0) {
		control_reply_err(control, argv[0], "fork failed");
		return;
	}
	if (pid == 0) {
		setsid();
		setenv("GDK_BACKEND", "wayland", 1);
		setenv("MOZ_ENABLE_WAYLAND", "1", 1);
		execl("/bin/sh", "/bin/sh", "-c", command, NULL);
		_exit(127);
	}

	wm->spawn_pending = true;
	wm->spawn_pgid = pid;
	// No reply here: the ACK is the id, and only the window knows it
}

/* Answers at the next committed frame: when the ACK arrives, everything the
 * harness asked for before it is on screen. */
static void cmd_settle(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (wm->settle_pending) {
		control_reply_err(control, argv[0], "a settle is already pending");
		return;
	}
	if (wl_list_empty(&wm->outputs)) {
		control_reply_err(control, argv[0], "no output");
		return;
	}

	struct output *output = wl_container_of(wm->outputs.next, output, link);

	// Damage the whole output: a frame with nothing damaged is not committed at
	// all, so "wait for the next commit" would never answer. The damage is also
	// what the harness wants — when the ACK arrives, everything before it has
	// been rendered.
	pixman_region32_t whole;
	pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
		output->wlr_output->height);
	wlr_scene_output_damage(output->scene_output, &whole);
	pixman_region32_fini(&whole);

	wm->settle_pending = true;
	wm->settle_output = output->wlr_output;
	wlr_output_schedule_frame(output->wlr_output);
}

/* What the compositor thinks its outputs are. A scenario needs the size, and a
 * smoke test needs to see that the scene has an output at all. */
static void cmd_outputs(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	struct output *output;

	control_reply_ok(control, argv[0]);
	wl_list_for_each(output, &wm->outputs, link) {
		control_reply(control, "output %s %dx%d %s\n", output->wlr_output->name,
			output->wlr_output->width, output->wlr_output->height,
			output->wlr_output->enabled ? "enabled" : "disabled");
	}
}

static void cmd_quit(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	control_reply_ok(control, argv[0]);
	// The reply is flushed before the loop stops, so the harness sees the ACK
	wl_display_terminate(wm->display);
}

int main(int argc, char **argv) {
	bool debug = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-d") == 0) {
			debug = true;
		} else {
			fprintf(stderr, "usage: %s [-d]\n", argv[0]);
			return 1;
		}
	}
	wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);

	struct wm wm = {0};
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.clients);

	wm.display = wl_display_create();
	if (wm.display == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create a display");
		return 1;
	}

	wm.backend = wlr_headless_backend_create(wl_display_get_event_loop(wm.display));
	if (wm.backend == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the headless backend");
		goto error_display;
	}

	wm.renderer = wlr_renderer_autocreate(wm.backend);
	if (wm.renderer == NULL) {
		wlr_log(WLR_ERROR, "fx-test: no renderer (is a DRM node available?)");
		goto error_backend;
	}
	wlr_renderer_init_wl_display(wm.renderer, wm.display);

	wm.allocator = wlr_allocator_autocreate(wm.backend, wm.renderer);
	if (wm.allocator == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the allocator");
		goto error_renderer;
	}

	// Version 6: the surface role and the buffer release events the effects'
	// tests use
	struct wlr_compositor *compositor = wlr_compositor_create(wm.display, 6,
		wm.renderer);
	if (compositor == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create wl_compositor");
		goto error_allocator;
	}

	wm.output_layout = wlr_output_layout_create(wm.display);
	wm.scene = wlr_scene_create();
	if (wm.output_layout == NULL || wm.scene == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the scene");
		goto error_allocator;
	}
	wm.scene_layout = wlr_scene_attach_output_layout(wm.scene, wm.output_layout);

	wm.seat = wlr_seat_create(wm.display, "seat0");
	if (wm.seat == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the seat");
		goto error_allocator;
	}

	struct wlr_xdg_shell *xdg_shell = wlr_xdg_shell_create(wm.display, 6);
	if (xdg_shell == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create xdg-shell");
		goto error_allocator;
	}
	wm.new_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&xdg_shell->events.new_toplevel, &wm.new_toplevel);
	wm.new_toplevel_added = true;

	wm.new_output.notify = handle_new_output;
	wl_signal_add(&wm.backend->events.new_output, &wm.new_output);
	wm.new_output_added = true;

	if (!wlr_backend_start(wm.backend)) {
		wlr_log(WLR_ERROR, "fx-test: the backend did not start");
		goto error_allocator;
	}

	const char *control_path = getenv("FX_TEST_CONTROL");
	wm.control = control_create(wm.display,
		control_path != NULL ? control_path : DEFAULT_CONTROL);
	if (wm.control == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot start the control channel");
		goto error_allocator;
	}
	control_add_command(wm.control, "outputs", cmd_outputs, &wm);
	control_add_command(wm.control, "spawn_client", cmd_spawn_client, &wm);
	control_add_command(wm.control, "settle", cmd_settle, &wm);
	control_add_command(wm.control, "quit", cmd_quit, &wm);

	// The output is created after the listeners, so it goes through add_output()
	struct wlr_output *wlr_output = wlr_headless_add_output(wm.backend,
		env_int("FX_TEST_WIDTH", DEFAULT_WIDTH),
		env_int("FX_TEST_HEIGHT", DEFAULT_HEIGHT));
	if (wlr_output == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the headless output");
		goto error_allocator;
	}

	const char *socket = wl_display_add_socket_auto(wm.display);
	if (socket == NULL) {
		wlr_log(WLR_ERROR, "fx-test: cannot create the wayland socket");
		goto error_allocator;
	}
	// The harness reads this line to know where to connect
	printf("fx-test: wayland %s, control %s\n", socket,
		control_get_socket_path(wm.control));
	fflush(stdout);

	wl_display_run(wm.display);

	wm_fini(&wm);
	return 0;

error_allocator:
	wm_fini(&wm);
	return 1;

error_renderer:
	wm_fini(&wm);
	return 1;

error_backend:
	wm_fini(&wm);
	return 1;

error_display:
	return 1;
}
