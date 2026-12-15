/*
 * The smallest client a scenario needs: a wl_surface with an xdg_toplevel, and
 * a loop that stays connected. It draws one flat rectangle, because a scenario
 * compares pixels and needs to know what the window looked like: the effects
 * are still tested on a real client's surface, only now the content is
 * something the test chose.
 *
 *   test-toplevel [--size WxH] [--color RRGGBB[AA]] [--toggle RRGGBB[AA]]
 *                 [--popup [--popup-toggle] [--popup-outside]
 *                  [--popup-color RRGGBB[AA]] [--popup-size WxH]
 *                  [--submenu RRGGBB[AA]]]
 *                 [--layer-shell [--anchor EDGE] [--margin N] [--layer L]]
 *                 [--blur-region X,Y,W,H [--blur-region-toggle X,Y,W,H]]
 *                 [--subsurface WxH@X,Y:RRGGBB[AA]]
 *                 [--geometry X,Y,WxH]
 *                 [--decoration | --kde-decoration]
 *                 [--idle-notify MS] [--idle-inhibit]
 *                 [--scale N] [--fractional-scale] [--shrink WxH]
 *                 [--log-states] [--log-globals] [--log-toplevels]
 *
 * `--layer-shell` makes it a layer-shell surface instead of a toplevel: a
 * notification or a panel, not a window. `--anchor top-right --margin 24
 * --layer overlay` is a notification like dunst, which is what dwl's
 * layer_shell_blur scenario draws; the surface takes the size it was asked for,
 * with no exclusive zone (it does not move anything else).

 * The colour takes an alpha as a second half (`10101080`, the same value dwl's
 * scenarios use), and then the buffer is ARGB8888 instead of XRGB8888: a
 * translucent window is what makes the compositor blend, and a scenario that
 * moves one compares what it composited.
 *
 * `--toggle` is the colour the window commits on SIGUSR1 (the `signal_client`
 * command): that is how a scenario changes what a window contains without
 * depending on time, and the damage of that commit is what it compares.
 *
 * `--popup` puts a red surface the size of the window over its top-left corner,
 * the way a menu covers what it opens from (dwl's test_window uses the window's
 * size too): what it covers has to come back as the backdrop it was hiding when
 * it goes away, and `--popup-size` makes it smaller when a scenario wants the
 * damage to fall inside the window. `--popup-toggle` makes SIGUSR1 hide it
 * instead of changing the colour, so the scenario can watch that area being
 * redrawn. `--popup-outside` places it below the parent, aligned to its left
 * edge, so what is behind it is the wallpaper and not the window's own content:
 * that is the popup whose blur the compositor draws. `--popup-subsurface` paints
 * the menu in a subsurface of the popup's surface and leaves a transparent
 * placeholder in the popup itself, which is how Firefox draws a menu: a
 * compositor that rounds the popup has to round the buffer that reaches its
 * edges and not the placeholder.
 *
 * `--blur-region` is the client's half of ext-background-effect-v1: the window
 * asks the compositor to blur the backdrop of a rectangle of its own surface
 * (surface-local, as the protocol says) and draws nothing different. The
 * compositor applies it by hand — `umbrella/main.c` sizes the blur node from the
 * region — and a region of width or height 0 is the way to ask for no effect at
 * all, which is what `--blur-region-toggle 0,0,0,0` commits on SIGUSR1. A region
 * larger than the surface is clipped by the compositor, which is what the
 * cut-at-the-surface test watches.
 *
 * `--subsurface` gives the window a second surface, at an offset inside it: a
 * subsurface, the way a toolkit draws a video or a toolbar. One window is then
 * more than one scene buffer, which is what an overview's card has to cover —
 * mirroring only the parent's buffer would leave a hole where the subsurface
 * draws.
 *
 * `--geometry` is the window geometry the client declares, in surface-local
 * coordinates and possibly negative: what the window *is*, as opposed to what
 * its buffer is. A client that draws its own title bar in a subsurface above
 * its buffer declares `--subsurface 200x26@0,-26:cccccc --geometry 0,-26,200x176`
 * — the title bar is part of the window and outside the surface — which is how
 * foot does its client-side decorations. It is also what a toolkit does the
 * other way round, insetting its window inside a surface that carries a shadow.
 * A compositor that frames the buffer instead of the box is a frame around part
 * of the window, and a point inside the box can land outside the surface.
 *
 * `--scale N` draws the buffer at N pixels per surface-local unit, and
 * `--fractional-scale` makes the compositor's preferred scale decide it, as a
 * toolkit does: scale 1.5 becomes a buffer scale of 2. Everything else this
 * client says stays in surface-local coordinates, which is what makes the two
 * different: `--size` and `--blur-region` do not change when the scale does.
 *
 * `--log-globals` prints every global the registry announces, with its version
 * (`umbrella: global xdg_activation_v1 1`). A client that is missing one of them
 * is what a warning in a terminal's first line is about, so a scenario about
 * the globals asks the client instead of trusting a list in the compositor.
 *
 * `--log-toplevels` prints what every window says about itself in
 * ext-foreign-toplevel-list, one field per line (`umbrella: toplevel identifier
 * <id>`, `... title <title>`), the identifier being the name a screenshot
 * program is handed on its command line.
 *
 * `--log-states` prints the tiled state of every configure it is sent
 * (`umbrella: toplevel tiled top bottom left right`, or `... tiled none`), which
 * is how a scenario hears what the compositor decided: a tiling compositor has
 * to say so, and a client that rounds itself to its own grid (foot) only fills
 * the box it is given when it was told. Nothing is printed without the flag, so
 * the other scenarios' logs stay what they were.
 *
 * `XDG_ACTIVATION_TOKEN` in the environment is the launcher's promise that this
 * window was asked for: the client activates itself with that token as soon as
 * it is on screen, which is what a toolkit does with it and what makes a
 * program started from a launcher come up focused. Nothing is printed without
 * the variable, so an ordinary window is an ordinary window.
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

#include "control_client.h"
#include "ext-background-effect-v1-client-protocol.h"
#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-idle-notify-v1-client-protocol.h"
#include "idle-inhibit-unstable-v1-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "presentation-time-client-protocol.h"
#include "server-decoration-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "wlr-foreign-toplevel-management-unstable-v1-client-protocol.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"
#include "xdg-activation-v1-client-protocol.h"
#include "xdg-decoration-unstable-v1-client-protocol.h"
#include "xdg-shell-client-protocol.h"

#define DEFAULT_WIDTH 200
#define DEFAULT_HEIGHT 150
#define DEFAULT_COLOR 0xffffffff
// 0: the popup is the size of the window, like dwl's test_window. A menu that
// covers the window is what dwl's damage_blur asks for: the blur has to be
// re-sampled over the whole node, not just under a corner of it
#define DEFAULT_POPUP_WIDTH 0
#define DEFAULT_POPUP_HEIGHT 0
// Opaque red, like dwl's menu in its scenarios
#define DEFAULT_POPUP_COLOR 0xffff0000

// A rectangle in surface-local coordinates; used for the blur region, where a
// width or a height of 0 means "no effect"
struct rect {
	int x, y, width, height;
};


/* A second window of the same program (`--second-window`, made on demand by the
 * `second` command). Two surfaces, one wl_client: what a compositor has to move
 * the keyboard and the client's text input between, and the one thing a
 * fixture with a single window per process cannot say anything about. */
struct second_window {
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	int width;
	int height;
	uint32_t color;
	bool has_alpha;
	bool configured;
	bool has_window;
	// `--second-size`: its own size, which is what a dialog asks for (otherwise
	// it is as large as the window that opened it)
	bool has_size;
	// `--second-dialog`: it is a dialog of the first window
	// (`set_transient_for`), which is how a toolkit opens a question about a
	// window it already has
	bool dialog;
};

struct client {
	const char *control_path;
	// What the window says about itself: `--app-id`/`--title`, and the two
	// commands that change them, because rules match on both and a title often
	// arrives after the window does
	const char *app_id;
	const char *title;
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct zwlr_layer_shell_v1 *layer_shell;
	// The background-effect object of the window's surface: it is what carries
	// the blur region to the compositor, and only the window has one (the rest
	// of the effect is the compositor's decision, see main.c)
	struct ext_background_effect_manager_v1 *bg_effect_manager;
	struct ext_background_effect_surface_v1 *bg_effect;
	struct rect blur_region;
	struct rect blur_region_toggle;
	bool has_blur_region;
	bool has_blur_region_toggle;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;
	bool configured;
	// The compositor configured another size, and the ack has to be followed by
	// a buffer of it: a window that keeps its old buffer is a window the
	// compositor only moved
	bool resize_pending;
	// How much smaller than the configured size this client draws, per axis:
	// foot rounds a window down to its own cell grid and lands a few pixels
	// short, and a scenario about what a compositor does with that needs a
	// client that does it on purpose (`--shrink WxH`)
	int shrink_width;
	int shrink_height;
	// Prints the tiled state of each configure (`--log-states`): what the
	// compositor says about the window, for the scenarios about that
	bool log_states;
	// Prints every scroll the pointer sends (`--log-axis`): the distance a
	// client is told, which is what a `scroll_speed` is a change of
	bool log_axis;
	// The window box the client declares; the buffer may be bigger (a client
	// side title bar in a subsurface) or the box may be an inset of it
	struct rect geometry;
	bool has_geometry;

	// The pixels per surface-local unit of every buffer this client attaches.
	// It is 1 unless `--scale` says otherwise, and `--fractional-scale` makes the
	// compositor's preferred scale decide it, the way a toolkit does
	int buffer_scale;
	bool wants_fractional_scale;
	struct wp_fractional_scale_manager_v1 *fractional_manager;
	struct wp_fractional_scale_v1 *fractional_scale;
	// wp-presentation: the feedback on a frame. `--presentation <path>` asks for
	// one and writes what came back into that file, because an event with no
	// picture of its own is invisible to a scenario that only reads frames
	bool wants_presentation;
	const char *presentation_path;
	struct wp_presentation *presentation;
	struct wl_callback *frame_callback;
	int presentation_attempts;
	bool presented;
	// `--video`: draw a new buffer on every frame callback, the way a player
	// does while it plays — a window whose content changes every frame
	bool video;
	// The first buffer has been committed: a preferred scale that arrives later
	// has to be drawn with, and one that arrives earlier is drawn from already
	bool mapped;

	// The seat, and what the surface paints when it hears from it: a key press
	// (`--key-color`) and a pointer button (`--click-color`) are input events
	// arriving, and pixels are the only way a scenario can see one. The colours
	// are also the answer to "does the input reach this surface": a surface that
	// paints on a key is a surface the keyboard is on
	struct wl_seat *seat;
	struct wl_keyboard *keyboard;
	struct wl_pointer *pointer;
	uint32_t key_color;
	bool key_has_alpha;
	bool has_key_color;
	uint32_t click_color;
	bool click_has_alpha;
	bool has_click_color;
	// The pointer image the client draws itself, the way a game does it
	// (`--cursor RRGGBB`, and the `cursor` command): a square of that colour
	// with the hotspot in the middle, set on the serial of the last enter — a
	// client may only set it while the pointer is over it. `off` is the other
	// half of the protocol: `set_cursor` with no surface hides the pointer
	bool has_cursor_color;
	bool cursor_hidden;
	uint32_t cursor_color;
	struct wl_surface *cursor_surface;
	uint32_t pointer_serial;
	bool has_pointer_serial;
	// What a layer surface asks the compositor for: a launcher wants the
	// keyboard to itself, a panel on demand only (`--keyboard-interactive`)
	uint32_t keyboard_interactivity;

	// A menu of the panel (`--layer-popup`): an xdg popup whose parent is the
	// *layer* surface, which is what `zwlr_layer_surface_v1.get_popup` is for. A
	// bar's context menu is this, and it is not the same code path as a window's
	struct wl_surface *panel_surface;
	struct xdg_surface *panel_xdg_surface;
	struct xdg_popup *panel_popup;
	uint32_t panel_color;
	bool panel_has_alpha;
	int panel_width;
	int panel_height;
	bool has_layer_popup;
	bool panel_xdg_configured;
	bool panel_configured;

	// The second window of this program (`--second-window`), and whether the
	// client was asked for one at all
	struct second_window second;

	// The client speaks text-input-v3 (`--text-input`): the compositor tells
	// each field which surface the keyboard is on, and a program with two
	// windows has one field that moves from one to the other. Both events are
	// printed, since the order is the protocol's own requirement and only the
	// client can see it
	bool wants_text_input;
	struct zwp_text_input_manager_v3 *text_input_manager;
	struct zwp_text_input_v3 *text_input;

	// The window's size is its own (`--fixed`): `min_size == max_size`, which is
	// how a toolkit says a window has one size
	bool fixed_size;

	// `--maximize-early`: the request goes out before the first commit, which is
	// what GTK does with a window the session saved maximized and what took the
	// compositor down when it answered with a configure
	bool maximize_early;

	// `--maximize-late`: the request goes out after the first configure and
	// before the buffer, and the configure that answers it is then ignored —
	// the window maps at its own size in a state it asked for. That is what a
	// browser with a saved maximized window does (Vivaldi maps 1346x1258 into
	// a maximize), and the compositor has to ask again once it is on screen
	bool maximize_late;
	bool keep_size_once;
	int configures;

	// `--list-toplevels`: this client is a bar, and it prints the windows the
	// compositor has (foreign-toplevel-management) instead of drawing one
	bool list_toplevels;
	struct zwlr_foreign_toplevel_manager_v1 *toplevel_manager;

	// A clipboard source of this client's own (the `copy` command): the way a
	// terminal copies, through wl_data_device and not through a clipboard
	// manager's protocol, and it needs a serial from an input event — the
	// keyboard's last one is kept for it
	struct wl_data_device_manager *data_manager;
	struct wl_data_device *data_device;
	struct wl_data_source *data_source;
	uint32_t last_serial;
	char copy_text[1024];

	// A layer-shell surface instead of a toplevel, with where it goes
	bool use_layer_shell;
	// What a layer surface asks the compositor to reserve for it: -1 means "no
	// exclusive zone", which is what a notification asks for
	int exclusive_zone;
	struct zwlr_layer_surface_v1 *layer_surface;
	uint32_t anchor;
	int margin;
	uint32_t layer;

	int width;
	int height;
	uint32_t color;
	bool has_alpha;
	// What SIGUSR1 switches to; both fields swap with the colour, because the
	// two colours need not agree on whether they have an alpha
	uint32_t toggle_color;
	bool toggle_has_alpha;
	bool has_toggle;

	// A popup over the window, like a menu or a notification, in a surface of
	// its own: it is what makes the compositor damage a region that was covered
	// by another surface
	struct wl_surface *popup_surface;
	struct xdg_surface *popup_xdg_surface;
	struct xdg_popup *popup;
	uint32_t popup_color;
	bool popup_has_alpha;
	int popup_width;
	int popup_height;
	bool has_popup;
	// The first commit is part of the creation: it is what asks the compositor
	// for the configure, and the buffer goes in afterwards
	bool popup_xdg_configured;
	bool popup_configured;
	bool popup_visible;
	// SIGUSR1 shows and hides it instead of changing the colour
	bool popup_toggle;
	// Below the parent instead of over it, so the wallpaper is behind it: the
	// backdrop a menu's own blur has to sample (dwl's --popup-outside)
	bool popup_outside;
	// The menu painted in a subsurface of the popup's surface, which keeps a
	// transparent placeholder: the way Firefox draws a menu, and the case a
	// compositor's own rounding has to follow (`--popup-subsurface`)
	bool popup_subsurface;
	struct wl_surface *popup_sub_surface;
	struct wl_subsurface *popup_sub_surface_handle;

	// A submenu: a popup whose parent is the popup, a level 2 menu. It is created
	// once the popup has a configure, because it hangs off the popup's size
	struct wl_surface *menu_surface;
	struct xdg_surface *menu_xdg_surface;
	struct xdg_popup *menu_popup;
	uint32_t menu_color;
	bool menu_has_alpha;
	int menu_width;
	int menu_height;
	bool has_submenu;
	bool menu_xdg_configured;
	bool menu_configured;

	// Server-side decorations. With `--decoration` the client asks through
	// xdg-decoration and keeps its own frame until the compositor answers with
	// the server side; with `--kde-decoration` it asks through the obsolete KDE
	// protocol, which sends no mode until something changes, and a client that
	// binds it (GTK) takes the server side for granted. Either way, the frame the
	// scenario asked for with `--subsurface`/`--geometry` is dropped when the
	// answer is the server side: that is what the window looks like then.
	bool wants_decoration;
	bool wants_kde_decoration;
	bool decoration_server_side;
	struct zxdg_decoration_manager_v1 *decoration_manager;
	struct zxdg_toplevel_decoration_v1 *decoration;
	struct org_kde_kwin_server_decoration_manager *kde_decoration_manager;
	struct org_kde_kwin_server_decoration *kde_decoration;

	// `--idle-notify MS`: one ext-idle-notify notification on the seat, and the
	// two events printed as they arrive (`umbrella: idle`, `umbrella:
	// idle-resumed`) — a scenario reads them out of the log, since nothing on
	// the screen says idle
	int idle_timeout;
	// ...and `--idle-inhibit`: the other direction of the same clock, a client
	// that says it must not go idle, made with the first buffer
	struct ext_idle_notifier_v1 *idle_notifier;
	struct ext_idle_notification_v1 *idle_notification;
	// `--idle-inhibit`: the other side of the clock, a client that says it must
	// not go idle. Made with the first buffer, like a player that inhibits once
	// it has something to play
	bool wants_idle_inhibit;
	struct zwp_idle_inhibit_manager_v1 *idle_inhibit_manager;
	struct zwp_idle_inhibitor_v1 *idle_inhibitor;

	// A subsurface inside the window: a second surface of the same window, in
	// the parent's tree, which is what makes the window more than one buffer
	struct wl_subcompositor *subcompositor;
	struct wl_surface *sub_surface;
	struct wl_subsurface *subsurface;
	int sub_width;
	int sub_height;
	int sub_x;
	int sub_y;
	uint32_t sub_color;
	bool sub_has_alpha;
	bool has_subsurface;

	// xdg-activation: the `activate` command asks for this window to be brought
	// forward, with a token of its own
	struct xdg_activation_v1 *activation;
	// Prints every global the registry announces (`--log-globals`), which is how
	// a scenario asserts what a real client is offered before it draws
	bool log_globals;
	// Prints the identifier of every window in ext-foreign-toplevel-list
	// (`--log-toplevels`), which is the name a screenshot program is given on
	// the command line: nothing else in the session publishes it
	bool log_toplevels;
	struct ext_foreign_toplevel_list_v1 *toplevel_list;

	// The harness' end of the conversation (`--control`), and the reply that is
	// waiting for the compositor to catch up with what this client just sent
	struct control_client *control;
	char reply_command[32];
	bool reply_pending;
};

/* A signal handler cannot talk to Wayland, so it wakes the loop through a pipe:
 * the SIGUSR1 only writes one byte, and the loop does the drawing. */
static int signal_pipe[2] = { -1, -1 };

static void handle_sigusr1(int signal_number);
static bool draw(struct client *client);
static bool draw_popup(struct client *client);
static void create_popup(struct client *client);
static void create_submenu(struct client *client);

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
	// A compositor that sizes the window — a tiling one — has to see the new
	// size, and the configure is the only place it can ask for it: the buffer is
	// drawn again at the size it gave, as a toolkit does. That commit is also
	// the ack's, which is what a `layout` command waits for
	if (client->mapped && client->resize_pending) {
		client->resize_pending = false;
		draw(client);
		wl_display_flush(client->display);
	}
}

static const struct xdg_surface_listener xdg_surface_listener = {
	.configure = handle_xdg_surface_configure,
};

/* The tiled edges of a configure, as the compositor said them. Printed rather
 * than asserted here: the client does not know what the layout is, and a
 * scenario that spawns it does. */
static void log_toplevel_states(struct wl_array *states) {
	bool top = false, bottom = false, left = false, right = false;

	uint32_t *state;
	wl_array_for_each(state, states) {
		switch (*state) {
		case XDG_TOPLEVEL_STATE_TILED_TOP:
			top = true;
			break;
		case XDG_TOPLEVEL_STATE_TILED_BOTTOM:
			bottom = true;
			break;
		case XDG_TOPLEVEL_STATE_TILED_LEFT:
			left = true;
			break;
		case XDG_TOPLEVEL_STATE_TILED_RIGHT:
			right = true;
			break;
		}
	}

	if (!top && !bottom && !left && !right) {
		printf("umbrella: toplevel tiled none\n");
	} else {
		printf("umbrella: toplevel tiled%s%s%s%s\n",
			top ? " top" : "", bottom ? " bottom" : "",
			left ? " left" : "", right ? " right" : "");
	}
	fflush(stdout);
}

static void handle_toplevel_configure(void *data, struct xdg_toplevel *toplevel,
		int32_t width, int32_t height, struct wl_array *states) {
	struct client *client = data;

	client->configures++;
	if (client->log_states) {
		log_toplevel_states(states);
	}
	// The one configure whose size this window does not take: the answer to its
	// own state request, sent after it had already sized itself (`--maximize-late`)
	if (client->keep_size_once) {
		client->keep_size_once = false;
		return;
	}
	// The window this client draws is its own business: a shortcut of the size
	// it was given, but never nothing
	if (width > client->shrink_width) {
		width -= client->shrink_width;
	}
	if (height > client->shrink_height) {
		height -= client->shrink_height;
	}
	// 0 means "you choose", which this client does
	if (width > 0 && height > 0 &&
			(width != client->width || height != client->height)) {
		client->width = width;
		client->height = height;
		client->resize_pending = true;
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

/* The layer surface is configured like an xdg one, except that the size is the
 * one that was asked for (a layer surface that asks for a size gets it back). */
static void handle_layer_surface_configure(void *data,
		struct zwlr_layer_surface_v1 *layer_surface, uint32_t serial,
		uint32_t width, uint32_t height) {
	struct client *client = data;

	zwlr_layer_surface_v1_ack_configure(layer_surface, serial);
	if (width > 0 && height > 0) {
		client->width = (int)width;
		client->height = (int)height;
	}
	client->configured = true;
}

static void handle_layer_surface_closed(void *data,
		struct zwlr_layer_surface_v1 *layer_surface) {
	(void)data;
	(void)layer_surface;
}

static const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
	.configure = handle_layer_surface_configure,
	.closed = handle_layer_surface_closed,
};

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

/* One flat buffer of one colour, attached to any surface and committed. The
 * buffer lives as long as the process: the compositor may still be holding it,
 * and releasing it early would be a protocol error. */
static bool draw_solid(struct client *client, struct wl_surface *surface,
		int width, int height, uint32_t color, bool has_alpha) {
	// width and height are surface-local: the buffer is in its own pixels, and
	// the scale is what says how many of those there are per local unit
	int scale = client->buffer_scale;
	width *= scale;
	height *= scale;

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

	struct wl_shm_pool *pool = wl_shm_create_pool(client->shm, fd, (int32_t)size);
	struct wl_buffer *buffer = wl_shm_pool_create_buffer(pool, 0, width, height,
		stride, has_alpha ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888);
	wl_shm_pool_destroy(pool);
	// The buffer holds the file open; the fd itself is not needed any more
	close(fd);

	wl_surface_set_buffer_scale(surface, scale);
	wl_surface_attach(surface, buffer, 0, 0);
	wl_surface_damage_buffer(surface, 0, 0, width, height);
	wl_surface_commit(surface);
	return true;
}

static void request_presentation_feedback(struct client *client);
static bool draw(struct client *client);

/* wp-presentation again: the compositor reports a frame on the commit that
 * carries the surface to an output, and a surface is paced by the frame
 * callbacks its client asks for — a client that never asks for one is not
 * animating, and its frame is discarded. This is the loop a browser runs: draw,
 * ask for the next frame, draw again, until one of them is presented. The cap is
 * there so a compositor that answers nothing ends the scenario instead of the
 * scenario ending the machine. */
static void handle_presentation_frame_done(void *data,
		struct wl_callback *callback, uint32_t time) {
	struct client *client = data;
	wl_callback_destroy(callback);
	client->frame_callback = NULL;
	if (client->mapped && !client->presented) {
		draw(client);
	}
}

static const struct wl_callback_listener presentation_frame_listener = {
	.done = handle_presentation_frame_done,
};

static void handle_video_frame_done(void *data, struct wl_callback *callback,
		uint32_t time) {
	struct client *client = data;
	wl_callback_destroy(callback);
	client->frame_callback = NULL;
	if (client->mapped) {
		draw(client);
	}
}

static const struct wl_callback_listener video_frame_listener = {
	.done = handle_video_frame_done,
};

static bool draw(struct client *client) {
	// The inhibitor is made with the first buffer: a player inhibits once it has
	// something to play, and the compositor only counts an inhibitor whose
	// surface is drawn
	if (client->wants_idle_inhibit && client->idle_inhibitor == NULL
			&& client->idle_inhibit_manager != NULL) {
		client->idle_inhibitor = zwp_idle_inhibit_manager_v1_create_inhibitor(
			client->idle_inhibit_manager, client->surface);
	}
	if (client->wants_presentation && client->presentation != NULL) {
		// A feedback reports on the commit that follows it, so it is asked for
		// before this draw's commit and not after it. Every redraw asks again,
		// the way a browser does: a frame the compositor never drew is
		// discarded, and the next one is the answer
		request_presentation_feedback(client);
	}
	if (!draw_solid(client, client->surface, client->width, client->height,
			client->color, client->has_alpha)) {
		return false;
	}
	if (client->wants_presentation && client->presentation != NULL &&
			client->frame_callback == NULL &&
			client->presentation_attempts < 200) {
		client->presentation_attempts++;
		client->frame_callback = wl_surface_frame(client->surface);
		wl_callback_add_listener(client->frame_callback,
			&presentation_frame_listener, client);
	}
	if (client->video && client->frame_callback == NULL) {
		client->frame_callback = wl_surface_frame(client->surface);
		wl_callback_add_listener(client->frame_callback,
			&video_frame_listener, client);
	}
	return true;
}

/* --- a second window of the same program (`--second-window`) ------------- */

/* Its own configure: the box is whatever the compositor says, since this client
 * does not know the layout, and the buffer follows the ack. */
static void handle_second_xdg_configure(void *data, struct xdg_surface *surface,
		uint32_t serial) {
	struct client *client = data;
	struct second_window *second = &client->second;

	xdg_surface_ack_configure(surface, serial);
	second->configured = true;
	if (!draw_solid(client, second->surface, second->width, second->height,
			second->color, second->has_alpha)) {
		fprintf(stderr, "test-toplevel: cannot create the second window's "
			"buffer\n");
	}
}

static const struct xdg_surface_listener second_xdg_surface_listener = {
	.configure = handle_second_xdg_configure,
};

static void handle_second_toplevel_configure(void *data,
		struct xdg_toplevel *toplevel, int32_t width, int32_t height,
		struct wl_array *states) {
	struct client *client = data;

	// 0 means "you choose", and the window's own size is the answer
	if (width > 0 && height > 0) {
		client->second.width = width;
		client->second.height = height;
	}
}

static void handle_second_toplevel_close(void *data,
		struct xdg_toplevel *toplevel) {
}

static void handle_second_toplevel_bounds(void *data,
		struct xdg_toplevel *toplevel, int32_t width, int32_t height) {
}

static void handle_second_toplevel_wm_capabilities(void *data,
		struct xdg_toplevel *toplevel, struct wl_array *capabilities) {
}

static const struct xdg_toplevel_listener second_toplevel_listener = {
	.configure = handle_second_toplevel_configure,
	.close = handle_second_toplevel_close,
	.configure_bounds = handle_second_toplevel_bounds,
	.wm_capabilities = handle_second_toplevel_wm_capabilities,
};

/* The second window is a toplevel of the same connection, made after the first
 * one is mapped: it is the same program opening a second window (a menu item
 * that opens a dialog), not another process. */
static bool create_second_window(struct client *client) {
	struct second_window *second = &client->second;

	if (second->has_window) {
		return true;
	}
	if (!second->has_size) {
		second->width = client->width;
		second->height = client->height;
	}
	second->surface = wl_compositor_create_surface(client->compositor);
	second->xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		second->surface);
	xdg_surface_add_listener(second->xdg_surface,
		&second_xdg_surface_listener, client);
	second->toplevel = xdg_surface_get_toplevel(second->xdg_surface);
	xdg_toplevel_add_listener(second->toplevel, &second_toplevel_listener,
		client);
	// The same program, so the same app_id; the title says which window it is
	xdg_toplevel_set_app_id(second->toplevel, client->app_id);
	xdg_toplevel_set_title(second->toplevel, "second");
	if (second->dialog) {
		// A dialog of the first window: the compositor has to keep it over the
		// window that asked, and out of the layout
		xdg_toplevel_set_parent(second->toplevel, client->toplevel);
	}
	second->has_window = true;
	// The first commit has no buffer: it is what asks for the configure
	wl_surface_commit(second->surface);
	return true;
}

/* --- the list a bar reads (`--list-toplevels`) ---------------------------- */

/* A bar's half of foreign-toplevel-management: the compositor hands over one
 * handle per window, and this client prints what each one says. A taskbar draws
 * a button per handle from these events — the name, whether it is the window in
 * use, fullscreen, maximized, and which screen it is on — so a list that never
 * arrives is a bar with nothing on it, and the log is the only place that shows
 * the difference.
 *
 * Every line is `umbrella: toplevel <n> <what> ...`, numbered in the order the
 * handles arrived: an event names its handle by that number, which is the only
 * identity a scenario can follow from one line to the next. */
struct toplevel_entry {
	struct zwlr_foreign_toplevel_handle_v1 *handle;
	int index;
	struct wl_list link;
};

static int toplevel_count;
static struct wl_list toplevels = { .prev = &toplevels, .next = &toplevels };

static void toplevel_print(struct toplevel_entry *entry, const char *what,
		const char *value) {
	printf("umbrella: toplevel %d %s%s%s\n", entry->index, what,
		value != NULL ? " " : "", value != NULL ? value : "");
	fflush(stdout);
}

static void handle_toplevel_title(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle, const char *title) {
	toplevel_print(data, "title", title);
}

static void handle_toplevel_app_id(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle, const char *app_id) {
	toplevel_print(data, "app_id", app_id);
}

/* The state arrives as the whole set every time, so what is printed is the list
 * of bits: `state activated`, `state fullscreen`, `state none`. `minimized` is
 * not in this compositor's vocabulary and never appears. */
static void handle_toplevel_state(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle, struct wl_array *state) {
	struct toplevel_entry *entry = data;
	uint32_t *bit;
	bool any = false;
	char line[128] = "";

	wl_array_for_each(bit, state) {
		const char *name = NULL;
		switch (*bit) {
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_MAXIMIZED:
			name = "maximized";
			break;
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_ACTIVATED:
			name = "activated";
			break;
		case ZWLR_FOREIGN_TOPLEVEL_HANDLE_V1_STATE_FULLSCREEN:
			name = "fullscreen";
			break;
		default:
			break;
		}
		if (name == NULL) {
			continue;
		}
		if (any) {
			strncat(line, " ", sizeof(line) - strlen(line) - 1);
		}
		strncat(line, name, sizeof(line) - strlen(line) - 1);
		any = true;
	}
	toplevel_print(entry, "state", any ? line : "none");
}

static void handle_toplevel_output_enter(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle,
		struct wl_output *output) {
	toplevel_print(data, "output", "enter");
}

static void handle_toplevel_output_leave(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle,
		struct wl_output *output) {
	toplevel_print(data, "output", "leave");
}

static void handle_toplevel_closed(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct toplevel_entry *entry = data;

	toplevel_print(entry, "closed", NULL);
	zwlr_foreign_toplevel_handle_v1_destroy(handle);
	wl_list_remove(&entry->link);
	free(entry);
}

/* Version 3 ends a batch of events with `done`: a bar that waited for it would
 * draw once per window instead of once per event. The protocol needs an answer
 * for it either way — a listener that is NULL is an error libwayland prints and
 * the connection dies on, which is what happened before this was here. */
static void handle_toplevel_done(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	toplevel_print(data, "done", NULL);
}

/* The parent a dialog was opened from, as another entry of the list: a taskbar
 * groups a window with the one it belongs to by it */
static void handle_toplevel_parent(void *data,
		struct zwlr_foreign_toplevel_handle_v1 *handle,
		struct zwlr_foreign_toplevel_handle_v1 *parent) {
	toplevel_print(data, "parent", parent != NULL ? "set" : "none");
}

static const struct zwlr_foreign_toplevel_handle_v1_listener
		toplevel_handle_listener = {
	.title = handle_toplevel_title,
	.app_id = handle_toplevel_app_id,
	.output_enter = handle_toplevel_output_enter,
	.output_leave = handle_toplevel_output_leave,
	.state = handle_toplevel_state,
	.closed = handle_toplevel_closed,
	.parent = handle_toplevel_parent,
	.done = handle_toplevel_done,
};

static void handle_toplevel_manager_toplevel(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *manager,
		struct zwlr_foreign_toplevel_handle_v1 *handle) {
	struct toplevel_entry *entry = calloc(1, sizeof(*entry));
	if (entry == NULL) {
		return;
	}
	entry->handle = handle;
	entry->index = ++toplevel_count;
	wl_list_insert(&toplevels, &entry->link);
	zwlr_foreign_toplevel_handle_v1_add_listener(handle,
		&toplevel_handle_listener, entry);
}

static void handle_toplevel_manager_finished(void *data,
		struct zwlr_foreign_toplevel_manager_v1 *manager) {
	printf("umbrella: toplevel list finished\n");
	fflush(stdout);
}

static const struct zwlr_foreign_toplevel_manager_v1_listener
		toplevel_manager_listener = {
	.toplevel = handle_toplevel_manager_toplevel,
	.finished = handle_toplevel_manager_finished,
};

/* --- text input: which of this client's surfaces has the keyboard ------- */

/* A field belongs to the client, not to a surface: a program with two windows
 * has one text input, and the compositor moves it as the focus goes. `leave`
 * before `enter` is the protocol's requirement — a client that is told to enter
 * a second surface while it is still on the first has two of them — and only
 * the client can see it, so both are printed. */
static void handle_text_input_enter(void *data,
		struct zwp_text_input_v3 *text_input, struct wl_surface *surface) {
	(void)data;
	(void)text_input;
	(void)surface;
	printf("umbrella: text input enter\n");
	fflush(stdout);
}

static void handle_text_input_leave(void *data,
		struct zwp_text_input_v3 *text_input, struct wl_surface *surface) {
	(void)data;
	(void)text_input;
	(void)surface;
	printf("umbrella: text input leave\n");
	fflush(stdout);
}

static void handle_text_input_preedit_string(void *data,
		struct zwp_text_input_v3 *text_input, const char *text,
		int32_t cursor_begin, int32_t cursor_end) {
}

static void handle_text_input_commit_string(void *data,
		struct zwp_text_input_v3 *text_input, const char *text) {
}

static void handle_text_input_delete_surrounding_text(void *data,
		struct zwp_text_input_v3 *text_input, uint32_t before_length,
		uint32_t after_length) {
}

static void handle_text_input_done(void *data,
		struct zwp_text_input_v3 *text_input, uint32_t serial) {
}

static const struct zwp_text_input_v3_listener text_input_listener = {
	.enter = handle_text_input_enter,
	.leave = handle_text_input_leave,
	.preedit_string = handle_text_input_preedit_string,
	.commit_string = handle_text_input_commit_string,
	.delete_surrounding_text = handle_text_input_delete_surrounding_text,
	.done = handle_text_input_done,
};

/* --- a copy from the client itself (the `copy` command) ------------------ */

/* The receiver asked for the text: the client writes it to the fd it was given.
 * What is sent is the string of the last `copy`, and the mime type is not looked
 * at — a clipboard that offers one type only has one answer. */
static void handle_data_source_send(void *data, struct wl_data_source *source,
		const char *mime_type, int32_t fd) {
	struct client *client = data;

	// A short-lived file for the bytes: the pipe is the receiver's, and it may
	// be read in chunks
	size_t length = strlen(client->copy_text);
	int from = create_shm_file(length > 0 ? length : 1);
	if (from >= 0) {
		if (length > 0) {
			ssize_t written = write(from, client->copy_text, length);
			(void)written;
		}
		lseek(from, 0, SEEK_SET);
		char buffer[4096];
		ssize_t got;
		while ((got = read(from, buffer, sizeof(buffer))) > 0) {
			if (write(fd, buffer, (size_t)got) < 0) {
				break;
			}
		}
		close(from);
	}
	close(fd);
}

static void handle_data_source_cancelled(void *data,
		struct wl_data_source *source) {
	struct client *client = data;

	// Somebody else copied: the compositor is done with this source
	wl_data_source_destroy(source);
	client->data_source = NULL;
}

static const struct wl_data_source_listener data_source_listener = {
	.send = handle_data_source_send,
	.cancelled = handle_data_source_cancelled,
};

/* Needs the manager and the seat, again with no promised order. */
static void maybe_create_data_device(struct client *client) {
	if (client->data_device != NULL || client->data_manager == NULL
			|| client->seat == NULL) {
		return;
	}
	client->data_device = wl_data_device_manager_get_data_device(
		client->data_manager, client->seat);
}

/* Needs the manager and the seat, and neither order is promised by the
 * registry, so both bindings ask for it. */
static void maybe_create_text_input(struct client *client) {
	if (!client->wants_text_input || client->text_input != NULL
			|| client->text_input_manager == NULL || client->seat == NULL) {
		return;
	}
	client->text_input = zwp_text_input_manager_v3_get_text_input(
		client->text_input_manager, client->seat);
	zwp_text_input_v3_add_listener(client->text_input, &text_input_listener,
		client);
}

/* --- idle: what the session's clock says -------------------------------- */

static void handle_idle_idled(void *data, struct ext_idle_notification_v1 *note) {
	struct client *client = data;
	printf("umbrella: idle %d\n", client->idle_timeout);
	fflush(stdout);
}

static void handle_idle_resumed(void *data,
		struct ext_idle_notification_v1 *note) {
	struct client *client = data;
	printf("umbrella: idle-resumed %d\n", client->idle_timeout);
	fflush(stdout);
}

static const struct ext_idle_notification_v1_listener idle_listener = {
	.idled = handle_idle_idled,
	.resumed = handle_idle_resumed,
};

/* The notification needs both the global and the seat, and they are announced in
 * either order: the second of the two to arrive is what makes it. A client that
 * asked for none has nothing here, which is every other scenario's case */
static void maybe_create_idle_notification(struct client *client) {
	if (client->idle_timeout <= 0 || client->idle_notification != NULL
			|| client->idle_notifier == NULL || client->seat == NULL) {
		return;
	}
	client->idle_notification = ext_idle_notifier_v1_get_idle_notification(
		client->idle_notifier, (uint32_t)client->idle_timeout,
		client->seat);
	ext_idle_notification_v1_add_listener(client->idle_notification,
		&idle_listener, client);
}

/* --- the seat: what arrives when someone types or clicks ----------------- */

/* The surface repaints itself in the colour of the input it just got. Both
 * listeners only draw for a client that asked for the colour (`--key-color`,
 * `--click-color`), so a scenario about something else sees no difference. */
static void paint_input(struct client *client, uint32_t color, bool has_alpha) {
	if (!client->mapped) {
		return;
	}
	client->color = color;
	client->has_alpha = has_alpha;
	if (!draw(client)) {
		fprintf(stderr, "test-toplevel: cannot create the buffer\n");
		return;
	}
	wl_display_flush(client->display);
}

static void handle_keyboard_keymap(void *data, struct wl_keyboard *keyboard,
		uint32_t format, int32_t fd, uint32_t size) {
	// The client never maps a keycode itself: it only says that something was
	// pressed, so the keymap the compositor sends is closed and forgotten
	close(fd);
}

static void handle_keyboard_enter(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
}

static void handle_keyboard_leave(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface) {
}

static void handle_keyboard_key(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	struct client *client = data;

	// The serial a copy has to quote: the compositor only accepts one it gave
	// this client in an input event
	client->last_serial = serial;
	if (state != WL_KEYBOARD_KEY_STATE_PRESSED || !client->has_key_color) {
		return;
	}
	paint_input(client, client->key_color, client->key_has_alpha);
}

static void handle_keyboard_modifiers(void *data,
		struct wl_keyboard *keyboard, uint32_t serial, uint32_t mods_depressed,
		uint32_t mods_latched, uint32_t mods_locked, uint32_t group) {
}

static void handle_keyboard_repeat_info(void *data,
		struct wl_keyboard *keyboard, int32_t rate, int32_t delay) {
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = handle_keyboard_keymap,
	.enter = handle_keyboard_enter,
	.leave = handle_keyboard_leave,
	.key = handle_keyboard_key,
	.modifiers = handle_keyboard_modifiers,
	.repeat_info = handle_keyboard_repeat_info,
};

/* The image a game sets for its own pointer. It needs the serial of the enter,
 * so it is kept from the last one and applied when the command asks: that is
 * also what lets a scenario try it from a client the pointer is *not* over,
 * which is the request a compositor has to refuse. */
#define CURSOR_SIZE 24

static void cursor_apply(struct client *client) {
	if (client->pointer == NULL || !client->has_pointer_serial) {
		return;
	}
	if (!client->has_cursor_color) {
		if (client->cursor_hidden) {
			wl_pointer_set_cursor(client->pointer, client->pointer_serial,
				NULL, 0, 0);
			wl_display_flush(client->display);
		}
		return;
	}
	if (client->cursor_surface == NULL) {
		client->cursor_surface = wl_compositor_create_surface(
			client->compositor);
	}
	if (!draw_solid(client, client->cursor_surface, CURSOR_SIZE, CURSOR_SIZE,
			client->cursor_color, false)) {
		fprintf(stderr, "test-toplevel: cannot create the cursor buffer\n");
		return;
	}
	wl_pointer_set_cursor(client->pointer, client->pointer_serial,
		client->cursor_surface, CURSOR_SIZE / 2, CURSOR_SIZE / 2);
	wl_display_flush(client->display);
}

static void handle_pointer_enter(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface, wl_fixed_t sx,
		wl_fixed_t sy) {
	struct client *client = data;

	client->pointer_serial = serial;
	client->has_pointer_serial = true;
	cursor_apply(client);
}

static void handle_pointer_leave(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface) {
}

static void handle_pointer_motion(void *data, struct wl_pointer *pointer,
		uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
}

static void handle_pointer_button(void *data, struct wl_pointer *pointer,
		uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	struct client *client = data;

	if (state != WL_POINTER_BUTTON_STATE_PRESSED || !client->has_click_color) {
		return;
	}
	paint_input(client, client->click_color, client->click_has_alpha);
}

static void handle_pointer_axis(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
	struct client *client = data;

	if (!client->log_axis) {
		return;
	}
	// The distance in the protocol's unit, which is the one a compositor scales:
	// `pointer axis vertical 30.000` is two notches where one is 15
	printf("pointer axis %s %.3f\n",
		axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? "vertical" : "horizontal",
		wl_fixed_to_double(value));
	fflush(stdout);
}

static void handle_pointer_frame(void *data, struct wl_pointer *pointer) {
}

static void handle_pointer_axis_source(void *data, struct wl_pointer *pointer,
		uint32_t axis_source) {
}

static void handle_pointer_axis_stop(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis) {
}

static void handle_pointer_axis_discrete(void *data,
		struct wl_pointer *pointer, uint32_t axis, int32_t discrete) {
	struct client *client = data;

	if (!client->log_axis) {
		return;
	}
	// ...and the notches, which are the same scroll counted the way a client
	// that steps by wheel clicks reads it
	printf("pointer axis-discrete %s %d\n",
		axis == WL_POINTER_AXIS_VERTICAL_SCROLL ? "vertical" : "horizontal",
		discrete);
	fflush(stdout);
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
};

/* The compositor says what the seat can do, and the client asks for what it is
 * told about: a wl_keyboard and a wl_pointer are what the events arrive on. */
static void handle_seat_capabilities(void *data, struct wl_seat *seat,
		uint32_t capabilities) {
	struct client *client = data;

	if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0) {
		if (client->keyboard == NULL) {
			client->keyboard = wl_seat_get_keyboard(seat);
			wl_keyboard_add_listener(client->keyboard, &keyboard_listener,
				client);
		}
	} else if (client->keyboard != NULL) {
		wl_keyboard_release(client->keyboard);
		client->keyboard = NULL;
	}
	if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0) {
		if (client->pointer == NULL) {
			client->pointer = wl_seat_get_pointer(seat);
			wl_pointer_add_listener(client->pointer, &pointer_listener, client);
		}
	} else if (client->pointer != NULL) {
		wl_pointer_release(client->pointer);
		client->pointer = NULL;
	}
}

static void handle_seat_name(void *data, struct wl_seat *seat,
		const char *name) {
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = handle_seat_capabilities,
	.name = handle_seat_name,
};

/* The compositor answered with the server side, so it draws the frame: the
 * window gives up the one the scenario asked for with `--subsurface` and
 * `--geometry`. Both go: a leftover title bar would be a surface of a window that
 * no longer has one, and a geometry that still starts 26 px above the buffer
 * would place the window by a bar nobody draws. */
static void drop_client_side_decorations(struct client *client) {
	if (client->decoration_server_side) {
		return;
	}
	client->decoration_server_side = true;
	if (client->subsurface != NULL) {
		wl_subsurface_destroy(client->subsurface);
		client->subsurface = NULL;
	}
	if (client->sub_surface != NULL) {
		wl_surface_destroy(client->sub_surface);
		client->sub_surface = NULL;
	}
	client->has_subsurface = false;
	if (client->has_geometry && client->xdg_surface != NULL) {
		client->has_geometry = false;
		// The whole surface: a window whose box starts where its buffer does
		xdg_surface_set_window_geometry(client->xdg_surface, 0, 0,
			client->width, client->height);
	}
	if (client->mapped) {
		draw(client);
	}
}

static void handle_decoration_configure(void *data,
		struct zxdg_toplevel_decoration_v1 *decoration, uint32_t mode) {
	struct client *client = data;

	if (mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE) {
		drop_client_side_decorations(client);
	}
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {
	.configure = handle_decoration_configure,
};

static void handle_kde_decoration_mode(void *data,
		struct org_kde_kwin_server_decoration *decoration, uint32_t mode) {
	struct client *client = data;

	if (mode == ORG_KDE_KWIN_SERVER_DECORATION_MANAGER_MODE_SERVER) {
		drop_client_side_decorations(client);
	}
}

static const struct org_kde_kwin_server_decoration_listener
		kde_decoration_listener = {
	.mode = handle_kde_decoration_mode,
};

/* --- the control channel ------------------------------------------------ */

/* The reply to a command that changes what the window shows waits for this: the
 * compositor answers a wl_display_sync() after it has read everything sent
 * before it, the commit included. So "OK" means the change is in the
 * compositor's hands, and a scenario never sleeps to wait for it. */
static void handle_sync_done(void *data, struct wl_callback *callback,
		uint32_t time) {
	struct client *client = data;
	wl_callback_destroy(callback);

	if (!client->reply_pending) {
		return;
	}
	client->reply_pending = false;
	control_client_reply_ok(client->control, client->reply_command);
	wl_display_flush(client->display);
}

static const struct wl_callback_listener sync_listener = {
	.done = handle_sync_done,
};

static void redraw_and_reply(struct client *client, const char *command) {
	if (!draw(client)) {
		control_client_reply_err(client->control, command,
			"cannot create the buffer");
		return;
	}

	snprintf(client->reply_command, sizeof(client->reply_command), "%s", command);
	client->reply_pending = true;
	struct wl_callback *callback = wl_display_sync(client->display);
	if (callback == NULL) {
		client->reply_pending = false;
		control_client_reply_err(client->control, command, "no sync callback");
		return;
	}
	wl_callback_add_listener(callback, &sync_listener, client);
	wl_display_flush(client->display);
}

/* The compositor's idea of how many device pixels a surface-local unit is worth.
 * A real toolkit picks the smallest integer buffer scale that is at least that,
 * which is what makes 1.5 decide on 2, and redraws: the surface-local geometry
 * does not change, only how many pixels there are per unit. */
static void handle_preferred_scale(void *data,
		struct wp_fractional_scale_v1 *fractional_scale, uint32_t scale) {
	struct client *client = data;

	int buffer_scale = (int)((scale + 119) / 120);
	if (buffer_scale < 1) {
		buffer_scale = 1;
	}
	if (buffer_scale == client->buffer_scale) {
		return;
	}
	client->buffer_scale = buffer_scale;
	if (client->mapped) {
		draw(client);
	}
}

static const struct wp_fractional_scale_v1_listener fractional_scale_listener = {
	.preferred_scale = handle_preferred_scale,
};

/* wp-presentation: what the compositor says about the frame it was given. The
 * two events are the whole protocol for a client — `presented` once the buffer
 * has been on an output, `discarded` when it never was — and neither is a pixel,
 * so this writes them to the file `--presentation` names. A scenario reads that
 * file: an empty one is a compositor that created no feedback, which is the
 * failure this exists for. */
static void handle_presented(void *data, struct wp_presentation_feedback *fb,
		uint32_t tv_sec_hi, uint32_t tv_sec_lo, uint32_t tv_nsec,
		uint32_t refresh, uint32_t seq_hi, uint32_t seq_lo, uint32_t flags) {
	struct client *client = data;
	client->presented = true;
	// Appended, not overwritten: a frame that a second commit supersedes before
	// the compositor drew it is discarded, and the frame after it is the one that
	// gets a presented — the file is the history of both
	FILE *report = fopen(client->presentation_path, "a");
	if (report != NULL) {
		uint64_t sec = ((uint64_t)tv_sec_hi << 32) | tv_sec_lo;
		uint64_t seq = ((uint64_t)seq_hi << 32) | seq_lo;
		fprintf(report, "presented sec=%llu nsec=%u refresh=%u seq=%llu "
			"flags=%u\n", (unsigned long long)sec, tv_nsec, refresh,
			(unsigned long long)seq, flags);
		fclose(report);
	}
	wp_presentation_feedback_destroy(fb);
}

static void handle_discarded(void *data, struct wp_presentation_feedback *fb) {
	struct client *client = data;
	FILE *report = fopen(client->presentation_path, "a");
	if (report != NULL) {
		fprintf(report, "discarded\n");
		fclose(report);
	}
	wp_presentation_feedback_destroy(fb);
}

static const struct wp_presentation_feedback_listener presentation_listener = {
	.presented = handle_presented,
	.discarded = handle_discarded,
};

/* A feedback reports on the commit that follows it, so this is called before a
 * draw and not after one. */
static void request_presentation_feedback(struct client *client) {
	struct wp_presentation_feedback *feedback =
		wp_presentation_feedback(client->presentation, client->surface);
	wp_presentation_feedback_add_listener(feedback, &presentation_listener,
		client);
}

/* Hands the region to the compositor: a rectangle of the surface, in its own
 * coordinates, or NULL for "no effect". The region is destroyed right after the
 * call on purpose — the protocol says the request copies it, and a scenario that
 * changes the region twice would otherwise leak one wl_region per change. */
static void apply_blur_region(struct client *client, struct rect region) {
	if (client->bg_effect == NULL) {
		return;
	}
	if (region.width <= 0 || region.height <= 0) {
		ext_background_effect_surface_v1_set_blur_region(client->bg_effect,
			NULL);
		return;
	}
	struct wl_region *wl_region = wl_compositor_create_region(client->compositor);
	if (wl_region == NULL) {
		return;
	}
	wl_region_add(wl_region, region.x, region.y, region.width, region.height);
	ext_background_effect_surface_v1_set_blur_region(client->bg_effect,
		wl_region);
	wl_region_destroy(wl_region);
}

/* What a window says about itself in ext-foreign-toplevel-list, one line per
 * event and the field named in it, because the three arrive in one burst and
 * again whenever one changes (`umbrella: toplevel identifier a1b2…`). The
 * identifier is the name a screenshot program is given on its command line
 * (`grim -T`) and a token of the compositor's, so the only place a scenario can
 * read it is out of a client; the title and the app_id are what a scenario
 * changes to see that the compositor keeps the list in step. */
static void handle_ext_toplevel_identifier(void *data,
		struct ext_foreign_toplevel_handle_v1 *handle, const char *identifier) {
	(void)data;
	(void)handle;
	printf("umbrella: toplevel identifier %s\n", identifier);
	fflush(stdout);
}

static void handle_ext_toplevel_title(void *data,
		struct ext_foreign_toplevel_handle_v1 *handle, const char *title) {
	(void)data;
	(void)handle;
	printf("umbrella: toplevel title %s\n", title);
	fflush(stdout);
}

static void handle_ext_toplevel_app_id(void *data,
		struct ext_foreign_toplevel_handle_v1 *handle, const char *app_id) {
	(void)data;
	(void)handle;
	printf("umbrella: toplevel app_id %s\n", app_id);
	fflush(stdout);
}

static void handle_ext_toplevel_done(void *data,
		struct ext_foreign_toplevel_handle_v1 *handle) {
	(void)data;
	(void)handle;
}

static void handle_ext_toplevel_closed(void *data,
		struct ext_foreign_toplevel_handle_v1 *handle) {
	(void)data;
	printf("umbrella: toplevel closed\n");
	fflush(stdout);
	ext_foreign_toplevel_handle_v1_destroy(handle);
}

static const struct ext_foreign_toplevel_handle_v1_listener ext_toplevel_listener = {
	.identifier = handle_ext_toplevel_identifier,
	.title = handle_ext_toplevel_title,
	.app_id = handle_ext_toplevel_app_id,
	.done = handle_ext_toplevel_done,
	.closed = handle_ext_toplevel_closed,
};

static void handle_ext_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
		struct ext_foreign_toplevel_handle_v1 *handle) {
	(void)list;
	ext_foreign_toplevel_handle_v1_add_listener(handle, &ext_toplevel_listener,
		data);
}

static void handle_ext_toplevel_list_finished(void *data,
		struct ext_foreign_toplevel_list_v1 *list) {
	(void)data;
	ext_foreign_toplevel_list_v1_destroy(list);
}

static const struct ext_foreign_toplevel_list_v1_listener toplevel_list_listener = {
	.toplevel = handle_ext_toplevel,
	.finished = handle_ext_toplevel_list_finished,
};

static void handle_global(void *data, struct wl_registry *registry, uint32_t name,
		const char *interface, uint32_t version) {
	struct client *client = data;

	if (client->log_globals) {
		printf("umbrella: global %s %u\n", interface, version);
		fflush(stdout);
	}

	if (strcmp(interface, wl_compositor_interface.name) == 0) {
		client->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, version < 4 ? version : 4);
	} else if (strcmp(interface, wl_shm_interface.name) == 0) {
		client->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(interface, wl_subcompositor_interface.name) == 0) {
		client->subcompositor = wl_registry_bind(registry, name,
			&wl_subcompositor_interface, 1);
	} else if (strcmp(interface, xdg_activation_v1_interface.name) == 0) {
		// The token a client asks to be activated with: one version of the
		// protocol, and the client needs only the activate request
		client->activation = wl_registry_bind(registry, name,
			&xdg_activation_v1_interface, version < 1 ? version : 1);
	} else if (strcmp(interface, xdg_wm_base_interface.name) == 0) {
		// Version 2 is where configure's `tiled_*` states appear: a client that
		// binds version 1 is sent none of them, and a scenario about what the
		// compositor says about a tiled window would hear nothing at all. No
		// other event of this interface is needed, so the bind stops there
		client->wm_base = wl_registry_bind(registry, name,
			&xdg_wm_base_interface, version < 2 ? version : 2);
		xdg_wm_base_add_listener(client->wm_base, &wm_base_listener, client);
	} else if (client->log_toplevels && strcmp(interface,
			ext_foreign_toplevel_list_v1_interface.name) == 0) {
		client->toplevel_list = wl_registry_bind(registry, name,
			&ext_foreign_toplevel_list_v1_interface, 1);
		ext_foreign_toplevel_list_v1_add_listener(client->toplevel_list,
			&toplevel_list_listener, client);
	} else if (strcmp(interface, ext_background_effect_manager_v1_interface.name)
			== 0) {
		client->bg_effect_manager = wl_registry_bind(registry, name,
			&ext_background_effect_manager_v1_interface, 1);
			} else if (strcmp(interface, wp_presentation_interface.name) == 0) {
		client->presentation = wl_registry_bind(registry, name,
			&wp_presentation_interface, 1);
	} else if (strcmp(interface, wp_fractional_scale_manager_v1_interface.name)
			== 0) {
		client->fractional_manager = wl_registry_bind(registry, name,
			&wp_fractional_scale_manager_v1_interface, 1);
	} else if (strcmp(interface, zxdg_decoration_manager_v1_interface.name)
			== 0) {
		client->decoration_manager = wl_registry_bind(registry, name,
			&zxdg_decoration_manager_v1_interface, 1);
	} else if (strcmp(interface,
			org_kde_kwin_server_decoration_manager_interface.name) == 0) {
		client->kde_decoration_manager = wl_registry_bind(registry, name,
			&org_kde_kwin_server_decoration_manager_interface, 1);
	} else if (strcmp(interface, ext_idle_notifier_v1_interface.name) == 0) {
		// One version of the protocol: a notification object and its two events
		client->idle_notifier = wl_registry_bind(registry, name,
			&ext_idle_notifier_v1_interface, 1);
		maybe_create_idle_notification(client);
	} else if (strcmp(interface,
			zwp_idle_inhibit_manager_v1_interface.name) == 0) {
		client->idle_inhibit_manager = wl_registry_bind(registry, name,
			&zwp_idle_inhibit_manager_v1_interface, 1);
	} else if (strcmp(interface, wl_seat_interface.name) == 0) {
		// 5 is where the pointer's frame and axis_source are, which is the
		// newest event this client's listener has an answer for
		client->seat = wl_registry_bind(registry, name, &wl_seat_interface,
			version < 5 ? version : 5);
		wl_seat_add_listener(client->seat, &seat_listener, client);
		maybe_create_text_input(client);
		maybe_create_data_device(client);
		maybe_create_idle_notification(client);
	} else if (strcmp(interface, wl_data_device_manager_interface.name) == 0) {
		// 3 is where drag-and-drop's actions are; a copy needs only the first
		// version's requests, and the bind stops at 3
		client->data_manager = wl_registry_bind(registry, name,
			&wl_data_device_manager_interface, version < 3 ? version : 3);
		maybe_create_data_device(client);
	} else if (strcmp(interface, zwp_text_input_manager_v3_interface.name) == 0) {
		// One version of the protocol, and this client only listens: it has no
		// input method to send anything with
		client->text_input_manager = wl_registry_bind(registry, name,
			&zwp_text_input_manager_v3_interface, 1);
		maybe_create_text_input(client);
	} else if (strcmp(interface,
			zwlr_foreign_toplevel_manager_v1_interface.name) == 0
			&& client->list_toplevels) {
		// 3 is where `parent` and the per-handle `done` come from, which is the
		// list a bar asks for
		client->toplevel_manager = wl_registry_bind(registry, name,
			&zwlr_foreign_toplevel_manager_v1_interface,
			version < 3 ? version : 3);
		zwlr_foreign_toplevel_manager_v1_add_listener(
			client->toplevel_manager, &toplevel_manager_listener, client);
	} else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
		// 4 is where keyboard_interactivity comes from, which is the last
		// version this client asks a question of
		client->layer_shell = wl_registry_bind(registry, name,
			&zwlr_layer_shell_v1_interface, version < 4 ? version : 4);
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

/* X,Y,WxH, the way wlroots' wlr_box and a client's geometry read it */
static bool parse_box(const char *value, struct rect *rect) {
	char copy[128];
	size_t length = strlen(value);
	if (length == 0 || length >= sizeof(copy)) {
		return false;
	}
	memcpy(copy, value, length + 1);

	char *x_end = strchr(copy, ',');
	if (x_end == NULL) {
		return false;
	}
	*x_end = '\0';
	char *y_end = strchr(x_end + 1, ',');
	if (y_end == NULL) {
		return false;
	}
	*y_end = '\0';
	if (sscanf(copy, "%d", &rect->x) != 1 ||
			sscanf(x_end + 1, "%d", &rect->y) != 1) {
		return false;
	}
	if (!parse_size(y_end + 1, &rect->width, &rect->height)) {
		return false;
	}
	return rect->width > 0 && rect->height > 0;
}

/* X,Y,W,H. Zero is allowed for the width or the height: an empty region is how a
 * client asks for the effect to go away, and a scenario uses it as the "no
 * effect" half of a comparison. */
static bool parse_rect(const char *value, struct rect *rect) {
	char *end = NULL;
	long fields[4];
	for (int i = 0; i < 4; i++) {
		fields[i] = strtol(value, &end, 10);
		if (end == value) {
			return false;
		}
		if (i < 3) {
			if (*end != ',') {
				return false;
			}
			value = end + 1;
		}
	}
	if (*end != '\0' || fields[2] < 0 || fields[3] < 0 ||
			fields[2] > 16384 || fields[3] > 16384) {
		return false;
	}
	rect->x = (int)fields[0];
	rect->y = (int)fields[1];
	rect->width = (int)fields[2];
	rect->height = (int)fields[3];
	return true;
}

/* The same names dwl's test_window takes, so a ported scenario's arguments are
 * the dwl file's arguments */
static bool parse_anchor(const char *value, uint32_t *anchor) {
	if (strcmp(value, "top-left") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
			| ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
	} else if (strcmp(value, "top-right") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
			| ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
	} else if (strcmp(value, "bottom-left") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
			| ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
	} else if (strcmp(value, "bottom-right") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
			| ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
	} else if (strcmp(value, "top") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP;
	} else if (strcmp(value, "bottom") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM;
	} else if (strcmp(value, "left") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT;
	} else if (strcmp(value, "right") == 0) {
		*anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT;
	} else {
		return false;
	}
	return true;
}

/* What a layer surface asks of the keyboard: `exclusive` is a launcher, which
 * takes it as it opens, `on-demand` waits for a click, `none` is a panel */
static bool parse_keyboard_interactivity(const char *value, uint32_t *out) {
	if (strcmp(value, "none") == 0) {
		*out = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE;
	} else if (strcmp(value, "on-demand") == 0) {
		*out = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
	} else if (strcmp(value, "exclusive") == 0) {
		*out = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE;
	} else {
		return false;
	}
	return true;
}

static bool parse_layer(const char *value, uint32_t *layer) {
	if (strcmp(value, "background") == 0) {
		*layer = ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND;
	} else if (strcmp(value, "bottom") == 0) {
		*layer = ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM;
	} else if (strcmp(value, "top") == 0) {
		*layer = ZWLR_LAYER_SHELL_V1_LAYER_TOP;
	} else if (strcmp(value, "overlay") == 0) {
		*layer = ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY;
	} else {
		return false;
	}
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

/* `WxH@X,Y:RRGGBB[AA]`: the subsurface's size, its offset inside the window and
 * its colour — the three numbers a scenario needs to know what it covers. */
static bool parse_subsurface(const char *value, int *width, int *height,
		int *x, int *y, uint32_t *color, bool *has_alpha) {
	char copy[128];
	size_t length = strlen(value);
	if (length == 0 || length >= sizeof(copy)) {
		return false;
	}
	memcpy(copy, value, length + 1);

	char *at = strchr(copy, '@');
	if (at == NULL) {
		return false;
	}
	char *colon = strchr(at, ':');
	if (colon == NULL) {
		return false;
	}
	*at = '\0';
	*colon = '\0';

	if (!parse_size(copy, width, height)) {
		return false;
	}
	if (sscanf(at + 1, "%d,%d", x, y) != 2) {
		return false;
	}
	if (!parse_color(colon + 1, color, has_alpha)) {
		return false;
	}
	return *width > 0 && *height > 0;
}

/* --- the popup ---------------------------------------------------------- */

static void handle_popup_xdg_surface_configure(void *data,
		struct xdg_surface *surface, uint32_t serial) {
	struct client *client = data;

	xdg_surface_ack_configure(surface, serial);
	client->popup_xdg_configured = true;
	if (client->popup_configured) {
		draw_popup(client);
	}
}

static const struct xdg_surface_listener popup_xdg_surface_listener = {
	.configure = handle_popup_xdg_surface_configure,
};

static void handle_popup_configure(void *data, struct xdg_popup *popup,
		int32_t x, int32_t y, int32_t width, int32_t height) {
	struct client *client = data;

	// The compositor may have moved or resized it (unconstrain): its size wins
	if (width > 0 && height > 0) {
		client->popup_width = width;
		client->popup_height = height;
	}
	client->popup_configured = true;
	if (client->popup_xdg_configured) {
		draw_popup(client);
	}
	// A submenu hangs off this popup's configured size
	create_submenu(client);
}

/* The submenu is the same protocol dance one level down: its own surface, its
 * own configure, the buffer after the ack. */
static void draw_submenu(struct client *client);

static void handle_submenu_xdg_surface_configure(void *data,
		struct xdg_surface *surface, uint32_t serial) {
	struct client *client = data;

	xdg_surface_ack_configure(surface, serial);
	client->menu_xdg_configured = true;
	if (client->menu_configured) {
		draw_submenu(client);
	}
}

static const struct xdg_surface_listener submenu_xdg_surface_listener = {
	.configure = handle_submenu_xdg_surface_configure,
};

static void handle_submenu_configure(void *data, struct xdg_popup *popup,
		int32_t x, int32_t y, int32_t width, int32_t height) {
	struct client *client = data;

	if (width > 0 && height > 0) {
		client->menu_width = width;
		client->menu_height = height;
	}
	client->menu_configured = true;
	if (client->menu_xdg_configured) {
		draw_submenu(client);
	}
}

static const struct xdg_popup_listener submenu_listener = {
	.configure = handle_submenu_configure,
};

static void draw_submenu(struct client *client) {
	if (!draw_solid(client, client->menu_surface, client->menu_width,
			client->menu_height, client->menu_color,
			client->menu_has_alpha)) {
		return;
	}
}

/* A level 2 menu: anchored to the popup's top-right corner with bottom-right
 * gravity, so it appears attached to its right edge — dwl's `--submenu`. The
 * parent is the popup's xdg_surface: the protocol allows a popup of a popup. */
static void create_submenu(struct client *client) {
	if (!client->has_submenu || client->menu_popup != NULL
			|| client->popup == NULL) {
		return;
	}
	struct xdg_positioner *positioner =
		xdg_wm_base_create_positioner(client->wm_base);
	client->menu_width = client->popup_width / 2;
	client->menu_height = client->popup_height / 2;
	xdg_positioner_set_anchor(positioner, XDG_POSITIONER_ANCHOR_TOP_RIGHT);
	xdg_positioner_set_gravity(positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_anchor_rect(positioner, 0, 0, client->popup_width,
		client->popup_height);
	xdg_positioner_set_size(positioner, client->menu_width,
		client->menu_height);

	client->menu_surface = wl_compositor_create_surface(client->compositor);
	client->menu_xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		client->menu_surface);
	xdg_surface_add_listener(client->menu_xdg_surface,
		&submenu_xdg_surface_listener, client);
	client->menu_popup = xdg_surface_get_popup(client->menu_xdg_surface,
		client->popup_xdg_surface, positioner);
	xdg_popup_add_listener(client->menu_popup, &submenu_listener, client);
	xdg_positioner_destroy(positioner);
	// The first commit has no buffer, like the popup's: it asks for the
	// configure the buffer waits for
	wl_surface_commit(client->menu_surface);
}

static void destroy_submenu(struct client *client) {
	if (client->menu_popup != NULL) {
		xdg_popup_destroy(client->menu_popup);
		client->menu_popup = NULL;
	}
	if (client->menu_xdg_surface != NULL) {
		xdg_surface_destroy(client->menu_xdg_surface);
		client->menu_xdg_surface = NULL;
	}
	if (client->menu_surface != NULL) {
		wl_surface_destroy(client->menu_surface);
		client->menu_surface = NULL;
	}
	client->menu_xdg_configured = false;
	client->menu_configured = false;
}

static void handle_popup_done(void *data, struct xdg_popup *popup) {
	struct client *client = data;

	// Dismissed (a click outside, typically): the surface is unmapped, and the
	// scenario sees it in the compositor's popup count
	client->popup_visible = false;
}

static const struct xdg_popup_listener popup_listener = {
	.configure = handle_popup_configure,
	.popup_done = handle_popup_done,
};

/* The popup is a surface of the compositor's composition like any other: a
 * separate node in the scene, over the window, which is what makes a scenario
 * look at what a surface hiding part of the backdrop did to the damage. */
static bool draw_popup(struct client *client) {
	if (client->popup_subsurface) {
		// The content in a subsurface and a transparent pixel in the popup
		// itself: a surface has to have a buffer to be mapped, and a menu drawn
		// this way says nothing about its size through the popup's own buffer
		if (client->popup_sub_surface == NULL) {
			client->popup_sub_surface =
				wl_compositor_create_surface(client->compositor);
			client->popup_sub_surface_handle = wl_subcompositor_get_subsurface(
				client->subcompositor, client->popup_sub_surface,
				client->popup_surface);
			wl_subsurface_set_position(client->popup_sub_surface_handle, 0, 0);
			wl_subsurface_set_desync(client->popup_sub_surface_handle);
		}
		if (!draw_solid(client, client->popup_surface, 1, 1, 0x00000000, true)) {
			return false;
		}
		if (!draw_solid(client, client->popup_sub_surface, client->popup_width,
				client->popup_height, client->popup_color,
				client->popup_has_alpha)) {
			return false;
		}
		client->popup_visible = true;
		return true;
	}
	if (!draw_solid(client, client->popup_surface, client->popup_width,
			client->popup_height, client->popup_color,
			client->popup_has_alpha)) {
		return false;
	}
	client->popup_visible = true;
	return true;
}

/* --- the panel's menu: a popup of a layer surface ------------------------- */

/* Both configures have to arrive before the buffer: the xdg surface's ack, and
 * the positioner's answer with the place and the size the compositor gave the
 * popup. */
static bool draw_panel_popup(struct client *client);

static void handle_panel_xdg_surface_configure(void *data,
		struct xdg_surface *surface, uint32_t serial) {
	struct client *client = data;

	xdg_surface_ack_configure(surface, serial);
	client->panel_xdg_configured = true;
	if (client->panel_configured) {
		draw_panel_popup(client);
	}
}

static const struct xdg_surface_listener panel_xdg_surface_listener = {
	.configure = handle_panel_xdg_surface_configure,
};

static void handle_panel_popup_configure(void *data, struct xdg_popup *popup,
		int32_t x, int32_t y, int32_t width, int32_t height) {
	struct client *client = data;

	if (width > 0 && height > 0) {
		client->panel_width = width;
		client->panel_height = height;
	}
	client->panel_configured = true;
	if (client->panel_xdg_configured) {
		draw_panel_popup(client);
	}
}

static void handle_panel_popup_done(void *data, struct xdg_popup *popup) {
}

static const struct xdg_popup_listener panel_popup_listener = {
	.configure = handle_panel_popup_configure,
	.popup_done = handle_panel_popup_done,
};

static bool draw_panel_popup(struct client *client) {
	return draw_solid(client, client->panel_surface, client->panel_width,
		client->panel_height, client->panel_color,
		client->panel_has_alpha);
}

/* The menu of a panel, like a bar's context menu: the parent is the layer
 * surface, and the popup object reaches it through the layer surface's own
 * `get_popup` — `xdg_surface.get_popup` is given no parent for it, since a layer
 * surface is not one. The positioner anchors it to the panel's bottom-left
 * corner, so it hangs below the bar. */
static void create_layer_popup(struct client *client) {
	if (client->panel_popup != NULL) {
		return;
	}
	struct xdg_positioner *positioner =
		xdg_wm_base_create_positioner(client->wm_base);
	int width = client->panel_width > 0 ? client->panel_width : client->width;
	int height = client->panel_height > 0 ? client->panel_height : client->height;

	xdg_positioner_set_anchor(positioner, XDG_POSITIONER_ANCHOR_BOTTOM_LEFT);
	xdg_positioner_set_gravity(positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	xdg_positioner_set_size(positioner, width, height);
	// The panel's own box: the menu starts where the bar ends
	xdg_positioner_set_anchor_rect(positioner, 0, 0, client->width,
		client->height);
	xdg_positioner_set_constraint_adjustment(positioner,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y
			| XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X);

	client->panel_surface = wl_compositor_create_surface(client->compositor);
	client->panel_xdg_surface = xdg_wm_base_get_xdg_surface(
		client->wm_base, client->panel_surface);
	xdg_surface_add_listener(client->panel_xdg_surface,
		&panel_xdg_surface_listener, client);
	client->panel_popup = xdg_surface_get_popup(client->panel_xdg_surface,
		NULL, positioner);
	xdg_popup_add_listener(client->panel_popup, &panel_popup_listener,
		client);
	zwlr_layer_surface_v1_get_popup(client->layer_surface,
		client->panel_popup);
	xdg_positioner_destroy(positioner);

	// The first commit has no buffer: it is what asks for the configure
	wl_surface_commit(client->panel_surface);
}

/* Unmapping would leave the popup object alive, and the compositor counts
 * objects, not mapped surfaces: closing it means destroying it, like a menu
 * that is dismissed. */
static void destroy_popup(struct client *client) {
	// The child goes before its parent: a popup of a destroyed popup has no
	// parent to be placed against
	destroy_submenu(client);
	if (client->popup != NULL) {
		xdg_popup_destroy(client->popup);
		client->popup = NULL;
	}
	if (client->popup_xdg_surface != NULL) {
		xdg_surface_destroy(client->popup_xdg_surface);
		client->popup_xdg_surface = NULL;
	}
	if (client->popup_sub_surface_handle != NULL) {
		wl_subsurface_destroy(client->popup_sub_surface_handle);
		client->popup_sub_surface_handle = NULL;
	}
	if (client->popup_sub_surface != NULL) {
		wl_surface_destroy(client->popup_sub_surface);
		client->popup_sub_surface = NULL;
	}
	if (client->popup_surface != NULL) {
		wl_surface_destroy(client->popup_surface);
		client->popup_surface = NULL;
	}
	client->popup_xdg_configured = false;
	client->popup_configured = false;
	client->popup_visible = false;
}

static void create_popup(struct client *client) {
	if (client->popup != NULL) {
		return;
	}
	struct xdg_positioner *positioner = xdg_wm_base_create_positioner(client->wm_base);
	int width = client->popup_width > 0 ? client->popup_width : client->width;
	int height = client->popup_height > 0 ? client->popup_height : client->height;

	// Over the window's top-left corner, or below it and aligned to its left
	// edge: what the popup covers is then the wallpaper, the backdrop the
	// compositor puts a blur of its own behind (`--popup-outside`, as in dwl)
	xdg_positioner_set_anchor(positioner, client->popup_outside
		? XDG_POSITIONER_ANCHOR_BOTTOM_LEFT
		: XDG_POSITIONER_ANCHOR_TOP_LEFT);
	xdg_positioner_set_gravity(positioner, XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT);
	// The protocol wants both a size and a non-zero anchor rectangle
	xdg_positioner_set_size(positioner, width, height);
	xdg_positioner_set_anchor_rect(positioner, 0, 0, width, height);
	xdg_positioner_set_constraint_adjustment(positioner,
		XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_FLIP_Y);

	client->popup_surface = wl_compositor_create_surface(client->compositor);
	client->popup_xdg_surface = xdg_wm_base_get_xdg_surface(client->wm_base,
		client->popup_surface);
	xdg_surface_add_listener(client->popup_xdg_surface,
		&popup_xdg_surface_listener, client);
	client->popup = xdg_surface_get_popup(client->popup_xdg_surface,
		client->xdg_surface, positioner);
	xdg_popup_add_listener(client->popup, &popup_listener, client);
	xdg_positioner_destroy(positioner);

	// The first commit has no buffer: it is what gets the configure, and both
	// the popup's and its xdg surface's have to arrive before the buffer
	wl_surface_commit(client->popup_surface);
}

/* `color RRGGBB[AA]`: the window's content, committed at once. The one thing a
 * scenario cannot do with a signal, because a signal carries no arguments. */
static void handle_control_color(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	uint32_t color = 0;
	bool has_alpha = false;
	if (argc != 2 || !parse_color(argv[1], &color, &has_alpha)) {
		control_client_reply_err(control, argv[0], "usage: color RRGGBB[AA]");
		return;
	}
	client->color = color;
	client->has_alpha = has_alpha;
	redraw_and_reply(client, argv[0]);
}

/* `cursor RRGGBB|off`: the image this client sets for the pointer, which is what
 * a game does instead of asking for a shape. The serial is the last enter's, so
 * the request is the one the protocol allows and a compositor can judge it by
 * the focus: a client the pointer is not over may still send it, and nothing
 * may change. */
static void handle_control_cursor(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;
	bool has_alpha = false;

	if (argc != 2) {
		control_client_reply_err(control, argv[0], "usage: cursor RRGGBB|off");
		return;
	}
	if (strcmp(argv[1], "off") == 0) {
		client->cursor_hidden = true;
		client->has_cursor_color = false;
	} else if (parse_color(argv[1], &client->cursor_color, &has_alpha)) {
		client->has_cursor_color = true;
		client->cursor_hidden = false;
	} else {
		control_client_reply_err(control, argv[0], "usage: cursor RRGGBB|off");
		return;
	}
	cursor_apply(client);
	control_client_reply_ok(control, argv[0]);
}

/* `region X,Y,W,H`: the blur region of ext-background-effect-v1, in surface-local
 * coordinates, or 0,0,0,0 for "no effect" like --blur-region. */
static void handle_control_region(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	struct rect region = {0};
	if (argc != 2 || !parse_rect(argv[1], &region)) {
		control_client_reply_err(control, argv[0], "usage: region X,Y,W,H");
		return;
	}
	if (client->bg_effect == NULL) {
		control_client_reply_err(control, argv[0],
			"the window has no background effect");
		return;
	}
	apply_blur_region(client, region);
	redraw_and_reply(client, argv[0]);
}

/* `popup show|hide`: the menu that covers the window. Its own configure is a
 * roundtrip, so the reply says the request went out and a scenario waits for the
 * compositor's count (`wait_popups`), not for a picture. */
static void handle_control_popup(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 2 || (strcmp(argv[1], "show") != 0
			&& strcmp(argv[1], "hide") != 0)) {
		control_client_reply_err(control, argv[0], "usage: popup show|hide");
		return;
	}
	if (strcmp(argv[1], "show") == 0) {
		if (client->popup == NULL) {
			create_popup(client);
		}
	} else if (client->popup != NULL) {
		destroy_popup(client);
	}
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* `copy <text>`: this client copies the way a terminal does, through its own
 * wl_data_device, instead of through a clipboard manager's protocol. A copy has
 * to quote a serial the compositor gave this client in an input event —
 * `key_send` is what a scenario can produce — and the client refuses rather than
 * guessing when it has not had one. */
static void handle_control_copy(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc < 2) {
		control_client_reply_err(control, argv[0], "usage: copy <text>");
		return;
	}
	if (client->data_device == NULL || client->data_manager == NULL) {
		control_client_reply_err(control, argv[0],
			"the client has no data device");
		return;
	}
	if (client->last_serial == 0) {
		control_client_reply_err(control, argv[0], "the client has had no input "
			"event to take a serial from");
		return;
	}

	// The words after the command, with the spaces the scenario typed between
	// them: the channel splits on whitespace and the text is the rest of the line
	size_t used = 0;
	client->copy_text[0] = '\0';
	for (int i = 1; i < argc && used < sizeof(client->copy_text) - 1; i++) {
		int written = snprintf(client->copy_text + used,
			sizeof(client->copy_text) - used, "%s%s", i > 1 ? " " : "",
			argv[i]);
		if (written < 0) {
			break;
		}
		used += (size_t)written;
	}

	if (client->data_source != NULL) {
		wl_data_source_destroy(client->data_source);
		client->data_source = NULL;
	}
	struct wl_data_source *source = wl_data_device_manager_create_data_source(
		client->data_manager);
	wl_data_source_add_listener(source, &data_source_listener, client);
	wl_data_source_offer(source, "text/plain;charset=utf-8");
	wl_data_source_offer(source, "text/plain");
	wl_data_device_set_selection(client->data_device, source,
		client->last_serial);
	client->data_source = source;
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* `second`: the same program opens a second window, as a menu item does. The
 * reply says the surface exists; a scenario waits for the compositor to map it
 * (`wait_mapped`), since the configure is a roundtrip of its own. */
static void handle_control_second(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 1) {
		control_client_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}
	if (!client->second.has_window && !create_second_window(client)) {
		control_client_reply_err(control, argv[0],
			"cannot create the second window");
		return;
	}
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* `fullscreen on|off`: the window asks the compositor for the state itself, the
 * way a video player does, instead of a keybinding doing it from outside. The
 * answer is a configure, so the reply says the request went out and a scenario
 * waits for the pixels. */
static void handle_control_fullscreen(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 2 || (strcmp(argv[1], "on") != 0
			&& strcmp(argv[1], "off") != 0)) {
		control_client_reply_err(control, argv[0],
			"usage: fullscreen on|off");
		return;
	}
	if (strcmp(argv[1], "on") == 0) {
		// No output: the compositor decides which one it is
		xdg_toplevel_set_fullscreen(client->toplevel, NULL);
	} else {
		xdg_toplevel_unset_fullscreen(client->toplevel);
	}
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* `maximize on|off`: the client asks for the maximized state itself, the way a
 * toolkit's maximize button does. Same contract as `fullscreen`: the reply says
 * the request went out, and the pixels say what the compositor did with it. */
static void handle_control_maximize(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 2 || (strcmp(argv[1], "on") != 0
			&& strcmp(argv[1], "off") != 0)) {
		control_client_reply_err(control, argv[0], "usage: maximize on|off");
		return;
	}
	if (strcmp(argv[1], "on") == 0) {
		xdg_toplevel_set_maximized(client->toplevel);
	} else {
		xdg_toplevel_unset_maximized(client->toplevel);
	}
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* The token arrives with a string, and the activation is that string together
 * with the surface to bring forward: a client with an input serial would send
 * it with the token (`set_serial`) and a compositor would weigh it, but a test
 * client has no input events to point at. */
static void handle_token_done(void *data,
		struct xdg_activation_token_v1 *token, const char *token_str) {
	struct client *client = data;

	if (client->surface != NULL) {
		xdg_activation_v1_activate(client->activation, token_str,
			client->surface);
	}
	xdg_activation_token_v1_destroy(token);
}

static const struct xdg_activation_token_v1_listener token_listener = {
	.done = handle_token_done,
};

/* The token a launcher put in the environment, used the way a toolkit uses it:
 * an activation with a string this client did not invent, on the surface that
 * has just gone on screen. The compositor is the one that decides — a token it
 * never handed out is refused — so a scenario reads the focus and the log. */
static void activate_from_environment(struct client *client) {
	const char *token = getenv("XDG_ACTIVATION_TOKEN");

	if (token == NULL || *token == '\0' || client->activation == NULL
			|| client->surface == NULL) {
		return;
	}
	xdg_activation_v1_activate(client->activation, token, client->surface);
	wl_display_flush(client->display);
	printf("test-toplevel: activation with XDG_ACTIVATION_TOKEN\n");
	fflush(stdout);
}

/* `activate`: this window asks to be brought forward, the way a toolkit does
 * when a notification is clicked. The reply says the request went out; whether
 * the window got the focus is the compositor's answer, and a scenario reads it
 * from `focused`. */
static void handle_control_activate(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 1) {
		control_client_reply_err(control, argv[0], "usage: activate");
		return;
	}
	if (client->activation == NULL) {
		control_client_reply_err(control, argv[0],
			"the compositor has no xdg-activation");
		return;
	}

	struct xdg_activation_token_v1 *token =
		xdg_activation_v1_get_activation_token(client->activation);
	xdg_activation_token_v1_add_listener(token, &token_listener, client);
	xdg_activation_token_v1_commit(token);
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

/* `title <text>`: the window renames itself, which is what a rules scenario needs
 * — a title often arrives after the window is on screen, and a rule that matches
 * on one gets the second chance that arrival is. The buffer is drawn again because
 * the title is applied by the commit, and the reply waits for that commit to land
 * (a sync callback), not for a timer to say it might have. */
static void control_title(struct control_client *control, int argc,
		char **argv, void *data, bool redraw) {
	struct client *client = data;
	char title[512] = {0};

	if (argc < 2) {
		control_client_reply_err(control, argv[0], "usage: title <text>");
		return;
	}
	size_t len = 0;
	for (int i = 1; i < argc; i++) {
		int written = snprintf(title + len, sizeof(title) - len, "%s%s",
			i > 1 ? " " : "", argv[i]);
		if (written < 0 || (size_t)written >= sizeof(title) - len) {
			control_client_reply_err(control, argv[0], "title too long");
			return;
		}
		len += (size_t)written;
	}
	// Not kept: the array is this call's, and nothing after the first commit reads
	// the field
	xdg_toplevel_set_title(client->toplevel, title);
	if (redraw) {
		redraw_and_reply(client, argv[0]);
		return;
	}
	// The request goes out on its own, ahead of the reply: a window can rename
	// itself without drawing again, and the compositor hears it anyway
	wl_display_flush(client->display);
	control_client_reply_ok(control, argv[0]);
}

static void handle_control_title(struct control_client *control, int argc,
		char **argv, void *data) {
	control_title(control, argc, argv, data, true);
}

/* `title-only <text>`: the same rename, and no commit with it. A window that
 * renames itself and draws nothing is what tells the compositor's own title
 * handling from the redraw the next commit would do anyway */
static void handle_control_title_only(struct control_client *control, int argc,
		char **argv, void *data) {
	control_title(control, argc, argv, data, false);
}

/* `app_id <id>`: the same, for the other half of what a rule matches on. */
static void handle_control_app_id(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 2) {
		control_client_reply_err(control, argv[0], "usage: app_id <id>");
		return;
	}
	client->app_id = argv[1];
	xdg_toplevel_set_app_id(client->toplevel, argv[1]);
	redraw_and_reply(client, argv[0]);
}

/* `commit`: another buffer of the same colour, which is what a scenario needs
 * when it wants the compositor to see a new frame of an unchanged state. */
static void handle_control_commit(struct control_client *control, int argc,
		char **argv, void *data) {
	struct client *client = data;

	if (argc != 1) {
		control_client_reply_err(control, argv[0], "usage: commit");
		return;
	}
	redraw_and_reply(client, argv[0]);
}

static void handle_sigusr1(int signal_number) {
	(void)signal_number;
	const char byte = 1;
	// A short write to a pipe is the one thing a handler may do; if the loop is
	// behind, one byte per pending signal is all it needs
	ssize_t written = write(signal_pipe[1], &byte, 1);
	(void)written;
}

/* The SIGUSR1 arrives on the pipe: hide the popup (`--popup-toggle`) or switch
 * to the other colour and commit a full buffer of it (`--toggle`), which is the
 * new content the compositor has to damage. */
static bool apply_toggle(struct client *client) {
	if (client->has_blur_region_toggle) {
		// The two regions trade places, like the two colours: the same signal
		// gives a scenario a second region and then the first one back
		struct rect current = client->blur_region;
		client->blur_region = client->blur_region_toggle;
		client->blur_region_toggle = current;
		apply_blur_region(client, client->blur_region);
		// The commit is what carries the new region to the compositor
		return draw(client);
	}
	if (client->popup_toggle) {
		// Opening and closing it: what it covered is damaged back to what was
		// underneath, which is what a scenario compares
		if (client->popup != NULL) {
			destroy_popup(client);
		} else {
			create_popup(client);
		}
		return true;
	}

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
		.popup_width = DEFAULT_POPUP_WIDTH,
		.popup_height = DEFAULT_POPUP_HEIGHT,
		.popup_color = DEFAULT_POPUP_COLOR,
		.panel_color = DEFAULT_POPUP_COLOR,
		.app_id = "umbrella-toplevel",
		.title = "test window",
		.buffer_scale = 1,
		.control_path = NULL,
		.anchor = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP
			| ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT,
		.layer = ZWLR_LAYER_SHELL_V1_LAYER_TOP,
		.keyboard_interactivity =
			ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE,
	};

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--size") == 0 && i + 1 < argc) {
			if (!parse_size(argv[++i], &client.width, &client.height)) {
				fprintf(stderr, "test-toplevel: --size wants WxH\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--log-states") == 0) {
			client.log_states = true;
		} else if (strcmp(argv[i], "--log-globals") == 0) {
			client.log_globals = true;
		} else if (strcmp(argv[i], "--log-toplevels") == 0) {
			client.log_toplevels = true;
		} else if (strcmp(argv[i], "--log-axis") == 0) {
			client.log_axis = true;
		} else if (strcmp(argv[i], "--shrink") == 0 && i + 1 < argc) {
			if (!parse_size(argv[++i], &client.shrink_width,
					&client.shrink_height)) {
				fprintf(stderr, "test-toplevel: --shrink wants WxH\n");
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
		} else if (strcmp(argv[i], "--popup") == 0) {
			client.has_popup = true;
		} else if (strcmp(argv[i], "--popup-toggle") == 0) {
			// SIGUSR1 hides the popup instead of changing the colour
			client.has_popup = true;
			client.popup_toggle = true;
			client.has_toggle = true;
		} else if (strcmp(argv[i], "--idle-inhibit") == 0) {
			client.wants_idle_inhibit = true;
		} else if (strcmp(argv[i], "--video") == 0) {
			// A window whose content changes every frame, like a video player
			client.video = true;
		} else if (strcmp(argv[i], "--popup-subsurface") == 0) {
			client.popup_subsurface = true;
		} else if (strcmp(argv[i], "--popup-outside") == 0) {
			// A placement, not a popup of its own: --popup still asks for one
			client.popup_outside = true;
		} else if (strcmp(argv[i], "--popup-color") == 0 && i + 1 < argc) {
			if (!parse_color(argv[++i], &client.popup_color,
					&client.popup_has_alpha)) {
				fprintf(stderr, "test-toplevel: --popup-color wants RRGGBB or"
					" RRGGBBAA\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--layer-shell") == 0) {
			client.use_layer_shell = true;
		} else if (strcmp(argv[i], "--text-input") == 0) {
			// A field of this client, to be told which surface has the keyboard
			client.wants_text_input = true;
		} else if (strcmp(argv[i], "--second-window") == 0
				&& i + 1 < argc) {
			// A second window of the same connection, made by the `second`
			// command; the colour is what tells it from the first one
			if (!parse_color(argv[++i], &client.second.color,
					&client.second.has_alpha)) {
				fprintf(stderr, "test-toplevel: --second-window wants RRGGBB"
					" or RRGGBBAA\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--second-size") == 0 && i + 1 < argc) {
			// The dialog's own size: a prompt is not as large as the window it
			// is about
			if (!parse_size(argv[++i], &client.second.width,
					&client.second.height)) {
				fprintf(stderr, "test-toplevel: --second-size wants WxH\n");
				return 1;
			}
			client.second.has_size = true;
		} else if (strcmp(argv[i], "--second-dialog") == 0) {
			// The second window is a dialog of the first: `set_transient_for`,
			// which is a window a program opened for one it already has
			client.second.dialog = true;
		} else if (strcmp(argv[i], "--list-toplevels") == 0) {
			// A bar: no window of its own, only the list of everybody's
			client.list_toplevels = true;
		} else if (strcmp(argv[i], "--maximize-early") == 0) {
			client.maximize_early = true;
		} else if (strcmp(argv[i], "--maximize-late") == 0) {
			client.maximize_late = true;
		} else if (strcmp(argv[i], "--fixed") == 0) {
			// A window whose size is its own: `min_size == max_size`, which is
			// what a toolkit sets on a window that has one size (gcr's password
			// prompt is one of them)
			client.fixed_size = true;
		} else if (strcmp(argv[i], "--keyboard-interactive") == 0
				&& i + 1 < argc) {
			if (!parse_keyboard_interactivity(argv[++i],
					&client.keyboard_interactivity)) {
				fprintf(stderr, "test-toplevel: --keyboard-interactive wants"
					" none|on-demand|exclusive\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--layer-popup") == 0) {
			// A menu of the panel: it needs the panel (`--layer-shell`)
			client.has_layer_popup = true;
		} else if (strcmp(argv[i], "--layer-popup-color") == 0
				&& i + 1 < argc) {
			if (!parse_color(argv[++i], &client.panel_color,
					&client.panel_has_alpha)) {
				fprintf(stderr, "test-toplevel: --layer-popup-color wants"
					" RRGGBB or RRGGBBAA\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--layer-popup-size") == 0
				&& i + 1 < argc) {
			if (!parse_size(argv[++i], &client.panel_width,
					&client.panel_height)) {
				fprintf(stderr, "test-toplevel: --layer-popup-size wants"
					" WxH\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--key-color") == 0 && i + 1 < argc) {
			// The colour a key press paints: the input arriving, in pixels
			if (!parse_color(argv[++i], &client.key_color,
					&client.key_has_alpha)) {
				fprintf(stderr, "test-toplevel: --key-color wants RRGGBB or"
					" RRGGBBAA\n");
				return 1;
			}
			client.has_key_color = true;
		} else if (strcmp(argv[i], "--cursor") == 0 && i + 1 < argc) {
			// The pointer image the client draws for itself: a game's crosshair
			bool has_alpha = false;
			if (strcmp(argv[++i], "off") == 0) {
				client.cursor_hidden = true;
			} else if (parse_color(argv[i], &client.cursor_color,
					&has_alpha)) {
				client.has_cursor_color = true;
			} else {
				fprintf(stderr, "test-toplevel: --cursor wants RRGGBB or"
					" off\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--click-color") == 0 && i + 1 < argc) {
			if (!parse_color(argv[++i], &client.click_color,
					&client.click_has_alpha)) {
				fprintf(stderr, "test-toplevel: --click-color wants RRGGBB or"
					" RRGGBBAA\n");
				return 1;
			}
			client.has_click_color = true;
		} else if (strcmp(argv[i], "--scale") == 0 && i + 1 < argc) {
			client.buffer_scale = atoi(argv[++i]);
			if (client.buffer_scale < 1) {
				fprintf(stderr, "test-toplevel: --scale wants a positive"
					" number\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--fractional-scale") == 0) {
			// The compositor decides, as it does for a real client
			client.wants_fractional_scale = true;
		} else if (strcmp(argv[i], "--presentation") == 0 && i + 1 < argc) {
			// Where `presented` and `discarded` are written: one line, and
			// the file is the only place a scenario can see them
			client.wants_presentation = true;
			client.presentation_path = argv[++i];
		} else if (strcmp(argv[i], "--app-id") == 0 && i + 1 < argc) {
			client.app_id = argv[++i];
		} else if (strcmp(argv[i], "--title") == 0 && i + 1 < argc) {
			client.title = argv[++i];
		} else if (strcmp(argv[i], "--control") == 0 && i + 1 < argc) {
			client.control_path = argv[++i];
		} else if (strcmp(argv[i], "--anchor") == 0 && i + 1 < argc) {
			if (!parse_anchor(argv[++i], &client.anchor)) {
				fprintf(stderr, "test-toplevel: --anchor wants top-left|top-right|"
					"bottom-left|bottom-right|top|bottom|left|right\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--margin") == 0 && i + 1 < argc) {
			client.margin = atoi(argv[++i]);
			if (client.margin < 0) {
				fprintf(stderr, "test-toplevel: --margin wants a non-negative"
					" number\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--exclusive") == 0 && i + 1 < argc) {
			client.exclusive_zone = atoi(argv[++i]);
			if (client.exclusive_zone < 0) {
				fprintf(stderr, "test-toplevel: --exclusive wants a non-negative"
					" number\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--layer") == 0 && i + 1 < argc) {
			if (!parse_layer(argv[++i], &client.layer)) {
				fprintf(stderr, "test-toplevel: --layer wants background|bottom|"
					"top|overlay\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--blur-region") == 0 && i + 1 < argc) {
			if (!parse_rect(argv[++i], &client.blur_region)) {
				fprintf(stderr, "test-toplevel: --blur-region wants X,Y,W,H\n");
				return 1;
			}
			client.has_blur_region = true;
		} else if (strcmp(argv[i], "--blur-region-toggle") == 0 && i + 1 < argc) {
			if (!parse_rect(argv[++i], &client.blur_region_toggle)) {
				fprintf(stderr,
					"test-toplevel: --blur-region-toggle wants X,Y,W,H\n");
				return 1;
			}
			client.has_blur_region_toggle = true;
			// The pipe and the loop poll are the ones the colour toggle uses
			client.has_toggle = true;
		} else if (strcmp(argv[i], "--submenu") == 0 && i + 1 < argc) {
			// A submenu is a popup of the popup: asking for one asks for both
			client.has_popup = true;
			client.has_submenu = true;
			if (!parse_color(argv[++i], &client.menu_color,
					&client.menu_has_alpha)) {
				fprintf(stderr, "test-toplevel: --submenu wants RRGGBB or"
					" RRGGBBAA\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--popup-size") == 0 && i + 1 < argc) {
			if (!parse_size(argv[++i], &client.popup_width,
					&client.popup_height)) {
				fprintf(stderr, "test-toplevel: --popup-size wants WxH\n");
				return 1;
			}
		} else if (strcmp(argv[i], "--decoration") == 0) {
			client.wants_decoration = true;
		} else if (strcmp(argv[i], "--kde-decoration") == 0) {
			client.wants_kde_decoration = true;
		} else if (strcmp(argv[i], "--idle-notify") == 0 && i + 1 < argc) {
			client.idle_timeout = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--geometry") == 0 && i + 1 < argc) {
			if (!parse_box(argv[++i], &client.geometry)) {
				fprintf(stderr, "test-toplevel: --geometry wants X,Y,WxH\n");
				return 1;
			}
			client.has_geometry = true;
		} else if (strcmp(argv[i], "--subsurface") == 0 && i + 1 < argc) {
			if (!parse_subsurface(argv[++i], &client.sub_width,
					&client.sub_height, &client.sub_x, &client.sub_y,
					&client.sub_color, &client.sub_has_alpha)) {
				fprintf(stderr, "test-toplevel: --subsurface wants "
					"WxH@X,Y:RRGGBB[AA]\n");
				return 1;
			}
			client.has_subsurface = true;
		} else {
			fprintf(stderr, "usage: %s [--size WxH] [--color RRGGBB[AA]]"
				" [--shrink WxH] [--toggle RRGGBB[AA]] [--popup [--popup-toggle]"
				" [--popup-outside] [--popup-subsurface]"
				" [--popup-color RRGGBB[AA]]"
				" [--popup-size WxH] [--submenu RRGGBB[AA]]]"
				" [--layer-shell [--anchor EDGE]"
				" [--margin N] [--layer L]"
				" [--keyboard-interactive none|on-demand|exclusive]"
				" [--layer-popup [--layer-popup-color RRGGBB[AA]]"
				" [--layer-popup-size WxH]]]"
				" [--key-color RRGGBB[AA]] [--click-color RRGGBB[AA]]"
				" [--cursor RRGGBB|off]"
				" [--text-input]"
				" [--second-window RRGGBB[AA] [--second-size WxH]"
				" [--second-dialog]] [--fixed]"
				" [--blur-region X,Y,W,H [--blur-region-toggle X,Y,W,H]]"
				" [--subsurface WxH@X,Y:RRGGBB[AA]] [--geometry X,Y,WxH]"
				" [--decoration | --kde-decoration]"
				" [--idle-notify MS] [--idle-inhibit]"
				" [--scale N] [--fractional-scale] [--presentation FILE]"
				" [--log-states]"
				" [--log-globals]\n", argv[0]);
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
	if (client.use_layer_shell && client.layer_shell == NULL) {
		fprintf(stderr, "test-toplevel: no zwlr_layer_shell_v1\n");
		return 1;
	}
	if (client.has_layer_popup && !client.use_layer_shell) {
		fprintf(stderr, "test-toplevel: --layer-popup needs --layer-shell\n");
		return 1;
	}
	if (client.popup_subsurface && client.subcompositor == NULL) {
		fprintf(stderr, "test-toplevel: no wl_subcompositor\n");
		return 1;
	}

	if (client.list_toplevels) {
		// A bar is the list, not a window: nothing of the surface and the
		// toplevel below is made, and the loop at the end reads the events of
		// the handles, which is what a taskbar does
		goto read_the_list;
	}
	client.surface = wl_compositor_create_surface(client.compositor);
	if (client.has_subsurface) {
		if (client.subcompositor == NULL) {
			fprintf(stderr, "test-toplevel: no wl_subcompositor\n");
			return 1;
		}
		client.sub_surface = wl_compositor_create_surface(client.compositor);
		client.subsurface = wl_subcompositor_get_subsurface(
			client.subcompositor, client.sub_surface, client.surface);
		wl_subsurface_set_position(client.subsurface, client.sub_x,
			client.sub_y);
		// Desynchronized, like a video overlay: its commits are its own and the
		// parent's frames do not wait for them.
		//
		// A subsurface that is part of the window's box is the other way round —
		// a title bar is drawn with its window, and the window geometry has to be
		// inside the surface extents of the commit that maps it, which only the
		// synchronized state gives (`--geometry` is how a scenario says the
		// subsurface is the window's frame)
		if (!client.has_geometry) {
			wl_subsurface_set_desync(client.subsurface);
		}
	}
	if (client.wants_presentation && client.presentation == NULL) {
		fprintf(stderr, "test-toplevel: no wp_presentation\n");
		return 1;
	}
	if (client.wants_fractional_scale) {
		if (client.fractional_manager == NULL) {
			fprintf(stderr,
				"test-toplevel: no wp_fractional_scale_manager_v1\n");
			return 1;
		}
		client.fractional_scale =
			wp_fractional_scale_manager_v1_get_fractional_scale(
				client.fractional_manager, client.surface);
		wp_fractional_scale_v1_add_listener(client.fractional_scale,
			&fractional_scale_listener, &client);
	}
	if (client.has_blur_region) {
		if (client.bg_effect_manager == NULL) {
			fprintf(stderr,
				"test-toplevel: no ext_background_effect_manager_v1\n");
			return 1;
		}
		client.bg_effect = ext_background_effect_manager_v1_get_background_effect(
			client.bg_effect_manager, client.surface);
		// Before the first commit: the region is part of the state that one
		// carries, so the compositor has it from the frame that maps the window
		apply_blur_region(&client, client.blur_region);
	}
	if (client.use_layer_shell) {
		// A notification or a panel: the surface is placed by the compositor
		// from the anchor and the margin, and its size is the one asked for
		client.layer_surface = zwlr_layer_shell_v1_get_layer_surface(
			client.layer_shell, client.surface, NULL, client.layer,
			"test-toplevel");
		zwlr_layer_surface_v1_add_listener(client.layer_surface,
			&layer_surface_listener, &client);
		zwlr_layer_surface_v1_set_size(client.layer_surface, client.width,
			client.height);
		// Anchoring on every side would contradict the size, and the
		// compositor would reconfigure in a loop
		zwlr_layer_surface_v1_set_anchor(client.layer_surface, client.anchor);
		zwlr_layer_surface_v1_set_margin(client.layer_surface, client.margin,
			client.margin, client.margin, client.margin);
		zwlr_layer_surface_v1_set_exclusive_zone(client.layer_surface,
			client.exclusive_zone);
		zwlr_layer_surface_v1_set_keyboard_interactivity(client.layer_surface,
			client.keyboard_interactivity);

		// The first commit has no buffer: it is what gets the configure, and
		// the protocol wants one before the first buffer
		wl_surface_commit(client.surface);
	} else {
		client.xdg_surface = xdg_wm_base_get_xdg_surface(client.wm_base,
			client.surface);
		xdg_surface_add_listener(client.xdg_surface, &xdg_surface_listener,
			&client);
		client.toplevel = xdg_surface_get_toplevel(client.xdg_surface);
		xdg_toplevel_add_listener(client.toplevel, &toplevel_listener, &client);
		xdg_toplevel_set_title(client.toplevel, client.title);
		xdg_toplevel_set_app_id(client.toplevel, client.app_id);
		if (client.fixed_size) {
			// One size, and it is not a layout's to change: the two hints a
			// toolkit sets on a window that has one (gcr's prompt is one)
			xdg_toplevel_set_min_size(client.toplevel, client.width,
				client.height);
			xdg_toplevel_set_max_size(client.toplevel, client.width,
				client.height);
		}

		if (client.maximize_early) {
			// Before the first commit, so the surface is not initialized yet
			xdg_toplevel_set_maximized(client.toplevel);
		}
		if (client.wants_decoration && client.decoration_manager != NULL) {
			client.decoration =
				zxdg_decoration_manager_v1_get_toplevel_decoration(
					client.decoration_manager, client.toplevel);
			zxdg_toplevel_decoration_v1_add_listener(client.decoration,
				&decoration_listener, &client);
			// What this client would like: its own title bar. The compositor may
			// answer with the server side, and then the frame goes away
			zxdg_toplevel_decoration_v1_set_mode(client.decoration,
				ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
		}
		if (client.wants_kde_decoration && client.kde_decoration_manager != NULL) {
			client.kde_decoration =
				org_kde_kwin_server_decoration_manager_create(
					client.kde_decoration_manager, client.surface);
			org_kde_kwin_server_decoration_add_listener(client.kde_decoration,
				&kde_decoration_listener, &client);
			// Nothing is requested on purpose: this protocol sends its mode only
			// when something changes, so a client that asks for nothing is never
			// told anything. GTK is the client that still binds it, and it takes
			// the server side as given — measured: it drops its own frame with
			// no mode event at all (docs/wet-wm.md)
			drop_client_side_decorations(&client);
		}

		wl_surface_commit(client.surface);
	}

	// The first commit has no buffer yet: it is what gets the configure. The
	// second one maps the surface.
	while (!client.configured) {
		if (wl_display_dispatch(client.display) < 0) {
			fprintf(stderr, "test-toplevel: the compositor went away\n");
			return 1;
		}
	}
	if (client.maximize_late && !client.use_layer_shell) {
		// After the first configure and before the buffer: the request is
		// answered with a configure, and this window is one that has already
		// sized itself — it ignores that size and maps in the state
		int before = client.configures;
		xdg_toplevel_set_maximized(client.toplevel);
		client.keep_size_once = true;
		while (client.configures == before) {
			if (wl_display_dispatch(client.display) < 0) {
				fprintf(stderr, "test-toplevel: the compositor went away\n");
				return 1;
			}
		}
	}
	if (client.has_geometry && !client.use_layer_shell) {
		// Before the buffer that maps the window: the geometry travels with the
		// commit that first draws it, as a toolkit sends it
		xdg_surface_set_window_geometry(client.xdg_surface, client.geometry.x,
			client.geometry.y, client.geometry.width, client.geometry.height);
	}
	// The subsurface before the window: a synchronized subsurface's state is
	// applied by the parent's commit, and the window geometry is checked against
	// the surface extents of that same commit — a title bar committed after the
	// window would be left out of the box, and the box clipped to the buffer
	if (client.has_subsurface && !draw_solid(&client, client.sub_surface,
			client.sub_width, client.sub_height, client.sub_color,
			client.sub_has_alpha)) {
		fprintf(stderr, "test-toplevel: cannot create the subsurface's buffer\n");
		return 1;
	}
	if (!draw(&client)) {
		fprintf(stderr, "test-toplevel: cannot create the buffer\n");
		return 1;
	}
	client.mapped = true;
	wl_display_flush(client.display);

	printf("test-toplevel: mapped %dx%d\n", client.width, client.height);
	fflush(stdout);
	activate_from_environment(&client);

	if (client.has_popup && !client.use_layer_shell) {
		// Only after the window has a buffer, and after the compositor has seen
		// it: a popup needs a mapped parent, and the commit that maps it is still
		// in flight at this point
		wl_display_roundtrip(client.display);
		create_popup(&client);
	}
	if (client.has_layer_popup && client.use_layer_shell) {
		// The same for a panel: the menu hangs off a mapped layer surface
		wl_display_roundtrip(client.display);
		create_layer_popup(&client);
	}
	if (client.control_path != NULL) {
		client.control = control_client_connect(client.control_path);
		if (client.control == NULL) {
			fprintf(stderr, "test-toplevel: cannot connect to the control "
				"channel\n");
			return 1;
		}
		control_client_add_command(client.control, "color",
			handle_control_color, &client);
		control_client_add_command(client.control, "cursor",
			handle_control_cursor, &client);
		control_client_add_command(client.control, "region",
			handle_control_region, &client);
		control_client_add_command(client.control, "popup",
			handle_control_popup, &client);
		control_client_add_command(client.control, "second",
			handle_control_second, &client);
		control_client_add_command(client.control, "copy",
			handle_control_copy, &client);
		control_client_add_command(client.control, "fullscreen",
			handle_control_fullscreen, &client);
		control_client_add_command(client.control, "maximize",
			handle_control_maximize, &client);
		control_client_add_command(client.control, "activate",
			handle_control_activate, &client);
		control_client_add_command(client.control, "commit",
			handle_control_commit, &client);
		control_client_add_command(client.control, "title",
			handle_control_title, &client);
		control_client_add_command(client.control, "title-only",
			handle_control_title_only, &client);
		control_client_add_command(client.control, "app_id",
			handle_control_app_id, &client);
	}
	if (client.has_popup || client.has_toggle) {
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

read_the_list:
	// Stay connected: a scenario needs a mapped window, not a client that quits
	while (true) {
		// A negative fd is ignored by poll, so the array can be fixed-size and
		// the two optional ones are simply absent when nothing asked for them
		struct pollfd fds[3] = {
			{ .fd = wl_display_get_fd(client.display), .events = POLLIN },
			{ .fd = signal_pipe[0], .events = POLLIN },
			{ .fd = client.control != NULL
				? control_client_get_fd(client.control) : -1,
			  // A reply the socket did not take whole waits for room, and the
			  // way it finds out is here
			  .events = POLLIN | (client.control != NULL
				&& control_client_has_pending(client.control) ? POLLOUT : 0) },
		};
		if (wl_display_flush(client.display) < 0 && errno != EAGAIN) {
			fprintf(stderr, "test-toplevel: the compositor went away\n");
			return 1;
		}
		if (poll(fds, 3, -1) < 0) {
			if (errno == EINTR) {
				continue;
			}
			return 1;
		}
		if (fds[2].revents & (POLLIN | POLLOUT)) {
			if (fds[2].revents & POLLIN) {
				control_client_read(client.control);
			} else {
				control_client_flush(client.control);
			}
		}
		if (fds[1].revents & POLLIN) {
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
