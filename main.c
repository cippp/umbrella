/*
 * The minimal compositor of the test project: a scene, one headless output and
 * a seat. No tiling, no keybindings — the window manager in this project is the
 * test, and the code a scenario exercises should be the effects, not the tiling.
 * Layer shell exists for one reason: dwl's scenarios draw a notification or a
 * panel as a layer surface, and the blur behind it is an effect of its own.
 *
 * With `--wm` it is a compositor you can use instead of one a scenario drives:
 * the backend comes from the environment (WLR_BACKENDS=wayland, drm, x11), the
 * outputs and the input devices from that backend, and windows float cascaded
 * until the tiling arrives (docs/wet-wm.md). Everything else — the effects, the
 * scene, the control channel — is the same code, which is the point: the WM the
 * project is building starts from here and not from dwl.
 *
 * Configuration, all by environment, so a scenario can start it without a
 * config file:
 *
 *   UMBRELLA_WIDTH, UMBRELLA_HEIGHT   the headless output, 1280x720 by default
 *   UMBRELLA_CONTROL                 the control socket, /tmp/umbrella-control.sock
 *   WLR_RENDERER                    passed through to wlroots (gles2 or vulkan)
 *
 * The control channel is one line here: everything else about it belongs to the
 * channel library or to the commands registered on it.
 */
#include <errno.h>
#include <inttypes.h>
// BTN_LEFT and BTN_RIGHT, the two buttons the mouse bindings use
#include <linux/input-event-codes.h>
#include <xkbcommon/xkbcommon.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <wayland-server-core.h>
#include <wlr/backend/headless.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/fx_effect.h>
// The animation pass: GLES2 compiles the programs it is given, Vulkan draws the
// built-in fades (wlr_renderer_is_gles2(), wlr_renderer_is_vk())
#include <wlr/render/gles2.h>
#include <wlr/render/vulkan.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/backend.h>
#include <wlr/backend/session.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_ext_background_effect_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_scene.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/fx/clipped_region.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
// The obsolete KDE protocol, kept for the clients that never moved to
// xdg-decoration: GTK4 is one, and it is the only thing ghostty asks for
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/util/log.h>

#include "control.h"

#define DEFAULT_WIDTH 1280
#define DEFAULT_HEIGHT 720
#define DEFAULT_CONTROL "/tmp/umbrella-control.sock"
// The open animation's length, in milliseconds
#define DEFAULT_ANIMATION_MS 200

// Focus is the only decoration this WM has, and it has to be visible in a
// capture: the border of the focused window is blue, every other is grey.
// The shadow is drawn on top of a solid green background, because a shadow on
// black is invisible and "drew nothing" would look like "drew black".
// The border is a ring of opaque rects around a window, and a scenario can
// widen it with `border <px>`. It is one of the two knobs the cache's fill
// depends on: the ring is what an opaque node above the cache culls, so how
// wide it is decides how much of the backdrop the fill cannot find.
#define BORDER_WIDTH 4
static const float BORDER_FOCUSED[4] = {0.0f, 0.33f, 0.47f, 1.0f};   // #005577
static const float BORDER_UNFOCUSED[4] = {0.27f, 0.27f, 0.27f, 1.0f}; // #444444
// The backdrop defaults to #00ff00 (see struct wallpaper for the pattern a
// scenario can ask for instead)
// Blue, like dwl's test configuration, for the same reason it is blue there: a
// black shadow on a green background cannot be told from the green channel, and
// a scenario written for one compositor can then run on the other.
// Blue, like dwl's test configuration, for the reason it is blue there: over a
// green background only the blue channel says where the shadow is, and a
// scenario written for one compositor can then assert its numbers on the other.
static const float SHADOW_COLOR[4] = {0.0f, 0.0f, 1.0f, 1.0f};

/* The backdrop, generated rather than decoded from an image: a scenario needs
 * cells it knows to the pixel, and a test binary has no business pulling an
 * image decoder in for its background. dwl's test wallpapers are generated the
 * same way (tools/gen_assets.py), so `checker 16 00ff00 ffffff` is the same
 * picture as its checker_green_16.png and a ported scenario's numbers stay
 * comparable. `cell` 0 is a solid colour. */
struct wallpaper {
	int cell;
	uint32_t a;
	uint32_t b;
};

struct wm;

/* A frame's timer can only be read once the GPU has finished that frame, and on
 * a slow GPU that is more than one frame later. With one timer the commit of the
 * next frame finished it before anything was read, the reading came back -1 and
 * the sample was dropped: a whole-output workload on the second card reported no
 * samples at all. Hence a ring - each measured frame gets its own timer, and the
 * reading is taken when the slot comes round again. Reusing a slot is also what
 * bounds how far the GPU may fall behind: the benchmark waits for the frame that
 * used it, so the queue cannot grow while the numbers are being taken. */
#define PERF_TIMERS 4

/* How many workspaces there are, 1-based: the digits on the keyboard, as dwl's
 * tags 1..9 are. They all exist from the start — an empty one is an empty
 * screen — so switching never has to create anything */
#define WORKSPACES 9

struct perf_timer {
	struct wlr_scene_timer timer;
	// The frame this timer measured is on the GPU, waiting to be read
	bool measuring;
};

struct output {
	struct wm *wm;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	// The wallpaper's node, replaced when a scenario changes the pattern. It
	// lives in a tree of its own, so that replacing it cannot change the order
	// of the scene nodes — the cached blur below sits directly above this tree
	struct wlr_scene_tree *background_tree;
	struct wlr_scene_buffer *background;
	// The cached blurred backdrop, dwl's `blur_layer`: one node per output, above
	// the wallpaper and below every window
	struct wlr_scene_optimized_blur *blur_cache;

	// The part of the output the windows may use: the box minus what the layer
	// surfaces reserved with an exclusive zone, as arrange_layers() computes it.
	// Empty until the first arrange, and then the whole output
	struct wlr_box usable;

	// `perf`: one timer per frame that is still in flight
	struct perf_timer perf_timers[PERF_TIMERS];
	int perf_next;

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
	// The workspace it is on, 1-based. A window belongs to exactly one: switching
	// is showing another set of windows, not filtering one — which is the whole
	// difference from dwl's tags, where a window can be on several at once
	int workspace;
	// `--wm` placed it once, and a client that unmaps and maps again keeps its
	// place instead of cascading further
	bool placed;
	// Out of the layout: the window keeps the geometry it has and `arrange()`
	// leaves it alone (Super+f, or a dialog that asks to float)
	bool floating;
	// The window box the decorations were built for: a client that resizes (or
	// moves its own frame) has them rebuilt, or the border is left around a box
	// the window has outgrown
	struct wlr_box effect_box;
	// For signal_client: the test client changes its buffer on SIGUSR1, which
	// is how a scenario changes the content without depending on time
	pid_t pid;
	struct wlr_xdg_toplevel *toplevel;
	// Server-side decorations: the client is told to drop its own frame, so the
	// border this compositor draws is the only frame. The reply waits for the
	// surface's first commit (see client_apply_decoration_mode()), and it is NULL
	// for a client that never asked for a decoration
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wl_listener decoration_request_mode;
	struct wl_listener decoration_destroy;
	bool decoration_listeners_added;
	// What this client was told, for the log and for `clients`
	enum wlr_xdg_toplevel_decoration_v1_mode decoration_mode;
	// The window and its effects share this node, so moving the window moves
	// the decorations with it
	struct wlr_scene_tree *group;
	struct wlr_scene_tree *scene_tree;
	struct wlr_scene_blur *blur;
	struct wlr_scene_shadow *shadow;
	// The frame around the window, and the only thing that says who has the
	// focus. One node when the window is rounded (a rect with its interior cut
	// out), four when it is square: a clipped region without radii is not a
	// hole the renderer knows (clipped_fregion_is_valid() wants corners), and a
	// plate behind the window would show through a translucent one.
	struct wlr_scene_rect *border[4];
	int border_count;

	bool mapped;
	unsigned commit_count;
	// `layout` configured this window and is waiting for the commit that acks
	// the configure, so the command can answer when the geometry is in place
	bool arrange_pending;
	// Whether the scene is drawing this surface's backdrop blur (F3): the client
	// set the object, so this compositor keeps no whole-surface blur of its own,
	// and only a commit that changes this answer has to rebuild the decorations
	bool has_effect_object;
	// The open animation: a fade from black that the compositor drives while
	// the slot stays on the window's node. The slot is removed at the end, so
	// the window's last frame is the one it has without an animation
	bool animation_running;
	// A close fades out and then takes the window out of the scene; an open
	// ends with the window as it is
	bool animation_closing;
	int64_t animation_start_ms;
	int animation_duration_ms;
	// A popup is a surface of its own above the window, so the compositor
	// counts them for `wait_popups`: a scenario cannot see the client's state
	struct wl_listener new_popup;
	struct wl_listener map;
	// Every surface commit, for wait_committed: a scenario that changes the
	// client's buffer has to know when the change arrived
	struct wl_listener commit;
	struct wl_listener destroy;
	// Until the first commit the xdg surface is not initialized, and it cannot be
	// configured before that
	struct wl_listener initial_commit;
	bool initial_commit_added;

	struct wl_list link; // wm.clients, the tiling order
	// The order the windows were last used in, newest first: what says who takes
	// the master column when the master goes away. Kept apart from the tiling
	// order on purpose — focusing a window does not re-tile the layout, as in
	// dwl, where `m->clients` and the focus stack are two lists
	struct wl_list focus_link; // wm.focus_order
};

/* The output membership of one card buffer, as the scene reports it. A client
 * sees it as its wl_surface entering and leaving outputs, and a clip that takes
 * the card off an output has to move the buffer off it too -- the membership is
 * computed from the node's visible region, not from its box. */
struct card_track {
	struct wl_listener outputs_update;
	struct wl_listener destroy;
	struct wlr_scene_buffer *buffer;
	// How many times the membership changed, and where it stands now
	int updates;
	int outputs;
	char names[128];
};

/* The drag in progress, Super and a mouse button (dwl's mousebind: MODKEY+left
 * moves, MODKEY+right resizes): the window is where the grab found it, and the
 * pointer moves it by how far it has travelled since, not to where it is. */
enum cursor_mode {
	CURSOR_PASSTHROUGH,
	CURSOR_MOVE,
	CURSOR_RESIZE,
};

/* How the windows are placed. A scenario starts in FLOAT, which is what every
 * other scenario and the fixture rely on: the size the client asked for, one
 * cascade step per window. `layout tile` switches to arrange(). */
enum layout {
	LAYOUT_FLOAT,
	LAYOUT_TILE,
};

struct wm {
	struct wl_display *display;
	struct wlr_backend *backend;
	// The session the DRM backend opened, NULL on the other backends and in the
	// tests
	struct wlr_session *session;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_scene *scene;
	struct wlr_scene_output_layout *scene_layout;
	struct wlr_output_layout *output_layout;
	struct wlr_seat *seat;
	struct control *control;

	// `--wm`: a compositor with input and outputs of its own, not the fixture a
	// scenario drives. The tests leave all of this NULL and off, so nothing here
	// can change what a capture shows
	bool wm_mode;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	// The window the pointer is over, for the focus a click gives, 0 for none,
	// and whether the point was over one of its surfaces rather than over a
	// decoration (a border, a shadow): over a surface the client gets the events
	int pointer_client;
	bool pointer_on_surface;
	struct wl_list keyboards; // struct keyboard.link
	// What a Super-drag is doing, the window it grabbed and the geometry that
	// window had when the grab began
	enum cursor_mode cursor_mode;
	struct client *grabbed;
	int grab_x, grab_y;
	struct wlr_box grab_geo;
	// Which edges a resize moves: the ones the grab was near
	bool grab_left, grab_top;
	// Where the pointer is, in layout coordinates: the fixture has no cursor to
	// ask, so the point the device (or a scenario's command) moved it to is kept
	double pointer_x, pointer_y;
	// The workspace on screen, 1-based; the digit keys switch it
	int workspace;
	// Super held, from the keyboard's modifiers: a drag needs it, and the device
	// path reads it from the same place a keybinding does
	bool super_held;
	// Shift, as the modifier state reports it: it tells switch-workspace from
	// move-window-to-workspace, and a scenario's `key shift+2` sets it for the
	// one call the way `super` does for a press
	bool shift_held;
	struct wl_listener new_input;
	bool new_input_added;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;

	struct wl_listener new_output;
	bool new_output_added;
	struct wl_list outputs;

	struct wl_listener new_toplevel;
	bool new_toplevel_added;
	// A server-side decoration policy needs both protocols: foot and alacritty
	// speak xdg-decoration, GTK speaks only the KDE one
	struct wlr_xdg_decoration_manager_v1 *decoration_manager;
	struct wlr_server_decoration_manager *kde_decoration_manager;
	struct wl_listener new_decoration;
	struct wl_listener new_layer_surface;
	bool new_layer_surface_added;
	// One tree per layer of the protocol, so a surface is drawn where dwl draws
	// it: the background and the bottom below the windows, the top and the
	// overlay above them
	struct wlr_scene_tree *layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY + 1];
	struct wl_list layer_surfaces; // struct layer_surface.link
	struct wl_list clients;
	// The focus order: every window in the order it was last focused, the head
	// being the one that has the focus now
	struct wl_list focus_order;
	int next_client_id;
	// The client id that has the focus, 0 for none
	int focused;
	// Floating (cascaded) until a scenario or a key asks for tiling
	enum layout layout;
	// How many of those configures are still unanswered, and whether a `layout`
	// command is waiting for them
	int arrange_pending;
	bool arrange_reply_pending;
	// The command whose reply waits for those acks (`layout`, `gaps`)
	char arrange_reply[32];
	// Set at the start of wm_fini(): the display destroys the clients, and a
	// client that goes away re-arranges the rest, which must not touch a layout
	// that is being torn down
	bool shutting_down;

	// "card": a window's content in a tree of its own, placed and sized by the
	// compositor — what an overview is made of. The window stays in the scene,
	// effects and all, but is disabled while the card stands for it
	struct wlr_scene_tree *card;
	int card_client;
	// The rect the card was asked for, so a window that draws again can be
	// rebuilt there without the compositor remembering it in its command
	int card_x, card_y, card_width, card_height;
	// The part of the card it shows, in the card's own coordinates: a snapshot
	// cut to an output. Kept here because rebuilding the card (on a window
	// commit) destroys the tree the clip was set on
	struct wlr_box card_clip;
	bool card_clip_set;
	// The first buffer of the card, watched for output enter/leave (`card_outputs`)
	struct card_track card_track;

	// The open animation's program, compiled the first time a scenario asks for
	// an animation. GLES2 compiles these; Vulkan has the built-in fades and no
	// runtime compiler, so there the slots name a built-in instead and the
	// programs stay NULL. A renderer with neither refuses the command.
	struct wlr_fx_effect_shader *animation_shader;
	struct wlr_fx_effect_shader *animation_close_shader;
	bool animation_supported;
	// The clock the animations run on: the monotonic one, unless a scenario
	// pins it with `animation_clock` so its frames land on a known progress
	bool animation_clock_pinned;
	int64_t animation_clock_ms;

	// One spawn in flight at a time: its reply is sent when its window arrives
	bool spawn_pending;
	pid_t spawn_pgid;

	// "wait_mapped": the id a command is waiting for, 0 for none
	int map_wait;
	// "wait_committed": the same, one commit later
	int commit_wait;
	unsigned commit_wait_count;

	// "wait_popups": the popup count a command is waiting for, -1 for none,
	// and the popups alive right now
	int popup_wait;
	int popup_count;
	struct wl_list popup_watches;

	// "perf": the samples of the workload in progress, one per frame, and the
	// frame a `perf_frame` command is waiting for. Only recorded while sampling,
	// so the normal path does not pay for the timer
	bool perf_sampling;
	bool perf_pending;
	struct wlr_output *perf_output;
	int perf_sample_count;
	int64_t perf_samples[4096];

	// "settle" is answered at the next committed frame, not when it arrives
	bool settle_pending;
	struct wlr_output *settle_output;

	// "dump_framebuffer": the same wait, plus the pixels of that frame
	bool dump_pending;
	struct wlr_output *dump_output;
	char dump_path[4096];
	// The name the request came in under, so the reply says "OK dump" to `dump`
	// and "OK dump_framebuffer" to the harness' own name
	char dump_command[32];

	// How long a window's open animation runs when it maps, 0 for none
	int animations_ms;

	// The effects a scenario asked for, applied to every window as it maps and
	// to the ones that are already mapped. 0 everywhere means "no effects":
	// the nodes are destroyed, not just drawn invisible.
	int blur_passes;
	int blur_radius;
	float shadow_sigma;
	// The ring of opaque rects around every window, default BORDER_WIDTH
	int border_width;
	// The space between two tiles, dwl's `gaps`; 0 by default, and `gaps <px>`
	// changes it. dwl's outer gaps (out_gaps) are not ported
	int gaps;
	// Per corner, like the renderer takes them: `set_effects radius N` sets all
	// four, `corner_radii` sets them apart. The scenario that rotates the output
	// needs one corner rounded and three square, because a symmetric shape would
	// not show a corner mapped to the wrong place.
	struct fx_corner_radii corner_radii;

	// The backdrop under everything: solid green unless a scenario asks for the
	// checker, which is what gives a blur something to actually blur. Set to
	// false by `kill_wallpaper`: no backdrop at all, which is the state a blur
	// cache has to notice — the screen is black, and a cache that kept the old
	// wallpaper shows it as if nothing had happened
	struct wallpaper wallpaper;
	bool wallpaper_set;
	// Whether a window's blur samples the cached backdrop instead of re-blurring
	// every frame (`blur_cache <0|1>`), which is dwl's default for a tiled window
	bool blur_cache;

	// A blur node of its own, with nothing drawn over it (`blur_rect`): the blur
	// of the backdrop is then what the output shows, so two renderers can be
	// compared on the blur alone
	struct wlr_scene_blur *blur_rect;
};

/* Destroys whatever exists, in the order wlroots wants: no listener may be left
 * on an object that is being freed. */
static void wm_fini(struct wm *wm) {
	// The display destroys the clients below, and each one re-arranges
	wm->shutting_down = true;
	if (wm->new_output_added) {
		wl_list_remove(&wm->new_output.link);
	}
	if (wm->new_toplevel_added) {
		wl_list_remove(&wm->new_toplevel.link);
	}
	if (wm->decoration_manager != NULL) {
		// The manager asserts on the way out that nobody listens any more
		wl_list_remove(&wm->new_decoration.link);
	}
	if (wm->new_layer_surface_added) {
		wl_list_remove(&wm->new_layer_surface.link);
	}
	if (wm->new_input_added) {
		wl_list_remove(&wm->new_input.link);
	}
	control_destroy(wm->control);
	if (wm->cursor_mgr != NULL) {
		wlr_xcursor_manager_destroy(wm->cursor_mgr);
	}
	if (wm->cursor != NULL) {
		// wlr_cursor_destroy() refuses a cursor that still has listeners
		wl_list_remove(&wm->cursor_motion.link);
		wl_list_remove(&wm->cursor_motion_absolute.link);
		wl_list_remove(&wm->cursor_button.link);
		wl_list_remove(&wm->cursor_axis.link);
		wl_list_remove(&wm->cursor_frame.link);
		wlr_cursor_destroy(wm->cursor);
	}
	if (wm->backend != NULL) {
		wlr_backend_destroy(wm->backend);
	}
	// After the backend: it is what opened the session
	if (wm->session != NULL) {
		wlr_session_destroy(wm->session);
	}
	if (wm->allocator != NULL) {
		wlr_allocator_destroy(wm->allocator);
	}
	// Before the renderer: the last reference deletes the GL program, and that
	// needs the context the renderer owns
	wlr_fx_effect_shader_unref(wm->animation_shader);
	wlr_fx_effect_shader_unref(wm->animation_close_shader);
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

/* The open animation: the window fades in from black. At progress 1 this is the
 * frame the window has with no animation at all, which is why the slot is taken
 * off at that point instead of being drawn with a no-op program. */
static const char *animation_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * umbriel_clamped_progress, src.a);\n"
	"}\n";

/* The close animation is the same fade the other way round: at progress 0 the
 * frame is the window as it stands, and the last frame of it is black. */
static const char *animation_close_source =
	"vec4 window(vec2 uv) {\n"
	"  vec4 src = umbriel_sample(uv);\n"
	"  return vec4(src.rgb * (1.0 - umbriel_clamped_progress), src.a);\n"
	"}\n";

static int64_t animation_now(struct wm *wm) {
	if (wm->animation_clock_pinned) {
		return wm->animation_clock_ms;
	}
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

/* Moves every running animation to the current clock, and returns whether any is
 * still running. The slot is the whole state: the scene draws it, and the
 * compositor only keeps the progress. */
/* The slot for a running animation: the compositor's own program where the
 * renderer compiles one, the built-in fade where the renderer draws the
 * built-ins itself (Vulkan). The parameters are the same either way. */
static void animation_set_slot(struct wm *wm, struct wlr_scene_node *node,
		bool closing, const struct fx_animation_parameters *parameters) {
	if (wm->animation_shader != NULL) {
		wlr_scene_node_set_animation(node,
			closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
			closing ? wm->animation_close_shader : wm->animation_shader,
			parameters);
		return;
	}

	wlr_scene_node_set_animation_builtin(node,
		closing ? FX_SLOT_WINDOWS_OUT : FX_SLOT_WINDOWS_IN,
		closing ? FX_ANIMATION_BUILTIN_FADE_OUT : FX_ANIMATION_BUILTIN_FADE_IN,
		parameters);
}

static bool animation_update(struct wm *wm) {
	if (!wm->animation_supported) {
		return false;
	}

	const int64_t now = animation_now(wm);
	bool running = false;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->animation_running) {
			continue;
		}

		float progress = 1.0f;
		if (client->animation_duration_ms > 0) {
			progress = (float)(now - client->animation_start_ms) /
				(float)client->animation_duration_ms;
		}
		if (progress < 0.0f) {
			progress = 0.0f;
		}
		if (progress >= 1.0f) {
			client->animation_running = false;
			wlr_scene_node_set_animation(&client->group->node,
				client->animation_closing ? FX_SLOT_WINDOWS_OUT :
					FX_SLOT_WINDOWS_IN, NULL, NULL);
			if (client->animation_closing) {
				// The window has faded out: it leaves the scene now, which is
				// the unmap the animation was for (the client itself stays,
				// so a scenario can still name it)
				wlr_scene_node_set_enabled(&client->group->node, false);
				client->mapped = false;
			}
			continue;
		}

		struct fx_animation_parameters parameters = {0};
		parameters.progress = progress;
		parameters.linear_progress = progress;
		animation_set_slot(wm, &client->group->node, client->animation_closing,
			&parameters);
		running = true;
	}
	return running;
}

/* Takes the reading out of a slot and gives the slot back. The duration is only
 * there once the GPU has finished that frame; waiting for it here, inside the
 * benchmark, is what turns "the GPU was still running" into a sample instead of
 * a gap. Bounded, because a frame whose timestamps never arrive (its pass was
 * never submitted) must not hang the compositor - the same bound the renderer
 * uses before it destroys a timer. */
static void perf_timer_release(struct wm *wm, struct perf_timer *slot) {
	if (!slot->measuring) {
		return;
	}
	slot->measuring = false;

	if (slot->timer.render_timer == NULL &&
			slot->timer.pre_render_duration == 0) {
		// Nothing was measured: the commit never got to create the timer
		return;
	}

	wlr_scene_timer_wait(&slot->timer, 200 * 1000 * 1000);
	int64_t duration = wlr_scene_timer_get_duration_ns(&slot->timer);
	wlr_scene_timer_finish(&slot->timer);
	slot->timer = (struct wlr_scene_timer){0};

	if (duration > 0 && wm->perf_sample_count < 4096) {
		wm->perf_samples[wm->perf_sample_count++] = duration;
	}
}

static void handle_output_frame(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, frame);
	struct wm *wm = output->wm;

	// Before the commit: the parameters have to be on the slot before the pass
	// reads them, and setting them is what damages the window for this frame.
	// The answer says whether another frame is needed.
	const bool animating = animation_update(wm);

	// The timer of the frame this one replaces is read here: the reading is taken
	// when the slot comes round again, not on the frame after the commit that
	// filled it, because on a slow GPU the pass is still running by then. dwl
	// samples its render time the same way, so the two compositors' numbers mean
	// the same thing
	struct wlr_scene_output_state_options options = {0};
	if (wm->perf_sampling) {
		struct perf_timer *slot =
			&output->perf_timers[output->perf_next++ % PERF_TIMERS];
		perf_timer_release(wm, slot);
		options.timer = &slot->timer;
		slot->measuring = true;
	}
	if (!wlr_scene_output_commit(output->scene_output, &options)) {
		return;
	}

	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(output->scene_output, &now);

	if (animating && !wm->animation_clock_pinned) {
		// Setting the slot damaged the window, but this commit consumed that
		// damage: without asking for the next frame the animation would stop
		// at the frame it started on. A pinned clock changes nothing between
		// frames, so a scenario drives those frames itself.
		wlr_output_schedule_frame(output->wlr_output);
	}
}

/*
 * The pixels of a rendered frame, as PPM (P6): simple, dependency-free, and
 * convertible with any image tool. The readback format is not the same on both
 * renderers (GLES2 reports what it read, Vulkan the texture's own), so the
 * bytes are taken in the order the format names rather than in the order one
 * renderer happens to produce them.
 */
static bool write_ppm(struct wlr_renderer *renderer, struct wlr_buffer *buffer,
		const char *path) {
	struct wlr_texture *texture = wlr_texture_from_buffer(renderer, buffer);
	if (texture == NULL) {
		return false;
	}

	int width = (int)texture->width;
	int height = (int)texture->height;
	if (width <= 0 || height <= 0) {
		wlr_texture_destroy(texture);
		return false;
	}

	uint32_t format = wlr_texture_preferred_read_format(texture);
	size_t bpp = (format == DRM_FORMAT_BGR888 || format == DRM_FORMAT_RGB888)
		? 3 : 4;
	size_t stride = (size_t)width * bpp;
	unsigned char *data = calloc(1, stride * (size_t)height);
	if (data == NULL) {
		wlr_texture_destroy(texture);
		return false;
	}

	bool read = wlr_texture_read_pixels(texture,
		&(struct wlr_texture_read_pixels_options) {
			.data = data,
			.format = format,
			.stride = stride,
			.src_box = {0, 0, width, height},
		});
	wlr_texture_destroy(texture);

	bool written = false;
	if (read) {
		FILE *f = fopen(path, "wb");
		if (f != NULL) {
			fprintf(f, "P6\n%d %d\n255\n", width, height);
			for (int y = 0; y < height; y++) {
				for (int x = 0; x < width; x++) {
					unsigned char *px = data + stride * (size_t)y + (size_t)x * bpp;
					unsigned char rgb[3];
					switch (format) {
					case DRM_FORMAT_XRGB8888:
					case DRM_FORMAT_ARGB8888:
					case DRM_FORMAT_BGR888:
						rgb[0] = px[2];
						rgb[1] = px[1];
						rgb[2] = px[0];
						break;
					default:
						rgb[0] = px[0];
						rgb[1] = px[1];
						rgb[2] = px[2];
						break;
					}
					fwrite(rgb, 1, sizeof(rgb), f);
				}
			}
			fclose(f);
			written = true;
		}
	}

	free(data);
	return written;
}

/* The answer to "settle" and to "dump_framebuffer": the frame they were waiting
 * for has been committed, so everything the harness did before is on screen. */
static void handle_output_commit(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, commit);
	struct wm *wm = output->wm;
	struct wlr_output_event_commit *event = data;

	bool settling = wm->settle_pending && output->wlr_output == wm->settle_output;
	bool dumping = wm->dump_pending && output->wlr_output == wm->dump_output;
	bool timing = wm->perf_pending && output->wlr_output == wm->perf_output;
	if (!settling && !dumping && !timing) {
		return;
	}
	if (event->state == NULL ||
			!(event->state->committed & WLR_OUTPUT_STATE_BUFFER)) {
		return;
	}

	if (dumping) {
		wm->dump_pending = false;
		wm->dump_output = NULL;
		// The buffer of a commit is still valid here: wlroots unlocks it after
		// the event
		if (write_ppm(output->wlr_output->renderer, event->state->buffer,
				wm->dump_path)) {
			control_reply_ok(wm->control, wm->dump_command);
		} else {
			control_reply_err(wm->control, wm->dump_command, "readback failed");
		}
		control_reply_send(wm->control);
	}

	if (settling) {
		wm->settle_pending = false;
		wm->settle_output = NULL;
		control_reply_ok(wm->control, "settle");
		control_reply_send(wm->control);
	}

	if (timing) {
		wm->perf_pending = false;
		wm->perf_output = NULL;
		control_reply_ok(wm->control, "perf_frame");
		control_reply_send(wm->control);
	}
}

static void handle_output_destroy(struct wl_listener *listener, void *data) {
	struct output *output = wl_container_of(listener, output, destroy);
	if (output->wm->settle_output == output->wlr_output) {
		output->wm->settle_pending = false;
		output->wm->settle_output = NULL;
	}
	if (output->wm->dump_output == output->wlr_output) {
		// The frame that would have answered it is not coming
		output->wm->dump_pending = false;
		output->wm->dump_output = NULL;
	}
	wl_list_remove(&output->frame.link);
	wl_list_remove(&output->commit.link);
	wl_list_remove(&output->destroy.link);
	wl_list_remove(&output->link);
	free(output);
}

/* The wallpaper's pixels, in main memory. The compositor's allocator is the
 * renderer's (a GBM one here), and its buffers cannot be mapped by the CPU: a
 * pattern has to be written before it is uploaded, so this is a buffer of its
 * own that the renderer copies from. */
struct wallpaper_buffer {
	struct wlr_buffer base;
	uint32_t *pixels;
	size_t stride;
};

static void wallpaper_buffer_destroy(struct wlr_buffer *wlr_buffer) {
	struct wallpaper_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	free(buffer->pixels);
	free(buffer);
}

static bool wallpaper_buffer_begin_data_ptr_access(
		struct wlr_buffer *wlr_buffer, uint32_t flags, void **data,
		uint32_t *format, size_t *stride) {
	struct wallpaper_buffer *buffer = wl_container_of(wlr_buffer, buffer, base);
	*data = buffer->pixels;
	*format = DRM_FORMAT_XRGB8888;
	*stride = buffer->stride;
	return true;
}

static void wallpaper_buffer_end_data_ptr_access(struct wlr_buffer *wlr_buffer) {
}

static const struct wlr_buffer_impl wallpaper_buffer_impl = {
	.destroy = wallpaper_buffer_destroy,
	.begin_data_ptr_access = wallpaper_buffer_begin_data_ptr_access,
	.end_data_ptr_access = wallpaper_buffer_end_data_ptr_access,
};

/* Builds one output's wallpaper: a single scene buffer, filled here, rather than
 * a node per cell (1280x720 of 16 px cells would be 3600 rects drawn every
 * frame). XRGB8888 because the backdrop is opaque. */
static struct wlr_scene_buffer *wallpaper_create(struct wm *wm,
		struct wlr_scene_tree *parent, const struct wlr_box *box) {
	struct wallpaper_buffer *buffer = calloc(1, sizeof(*buffer));
	if (buffer == NULL) {
		return NULL;
	}
	buffer->stride = (size_t)box->width * 4;
	buffer->pixels = malloc(buffer->stride * (size_t)box->height);
	if (buffer->pixels == NULL) {
		free(buffer);
		return NULL;
	}
	wlr_buffer_init(&buffer->base, &wallpaper_buffer_impl, box->width,
		box->height);

	int cell = wm->wallpaper.cell;
	for (int y = 0; y < box->height; y++) {
		uint32_t *row = (uint32_t *)((char *)buffer->pixels
			+ (size_t)y * buffer->stride);
		for (int x = 0; x < box->width; x++) {
			bool other = cell > 0 && (((x / cell) + (y / cell)) % 2 == 1);
			row[x] = other ? wm->wallpaper.b : wm->wallpaper.a;
		}
	}

	struct wlr_scene_buffer *scene_buffer = wlr_scene_buffer_create(parent,
		&buffer->base);
	// The scene holds its own reference from here on
	wlr_buffer_drop(&buffer->base);
	if (scene_buffer == NULL) {
		return NULL;
	}

	wlr_scene_node_set_position(&scene_buffer->node, box->x, box->y);
	wlr_scene_node_lower_to_bottom(&scene_buffer->node);
	return scene_buffer;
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

	// A background under everything, at the output's place in the layout: a
	// capture of a bare scene would otherwise be black, and a shadow (black,
	// 50%) on black cannot be measured. Green and solid by default; a scenario
	// that measures a blur asks for the checker.
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, wlr_output, &box);
	output->background_tree = wlr_scene_tree_create(&wm->scene->tree);
	if (output->background_tree != NULL) {
		wlr_scene_node_lower_to_bottom(&output->background_tree->node);
	}
	if (wm->wallpaper_set && output->background_tree != NULL) {
		output->background = wallpaper_create(wm, output->background_tree, &box);
	}
	if (wm->blur_cache) {
		output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
			box.width, box.height);
		if (output->blur_cache != NULL) {
			wlr_scene_node_set_position(&output->blur_cache->node, box.x, box.y);
		}
	}

	// A headless output starts disabled, and a disabled output never asks for a
	// frame: enabling it is what makes the scene render at all.
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	wlr_output_state_set_enabled(&state, true);
	// A mode with no refresh rate is a mode a client cannot turn into a frame
	// interval: GTK4 computes a second in picoseconds over the refresh rate in
	// mHz and, handed a zero, dies on the division (SIGFPE, which is how ghostty
	// went away right after mapping). A nested output takes its mode from the
	// compositor above and that one may well report no refresh at all, so the
	// rate is set here rather than trusted from it — 60 Hz is wlroots' own
	// fallback, and clients see a mode they can use.
	if (wlr_output->refresh == 0 && wlr_output->width > 0 &&
			wlr_output->height > 0) {
		wlr_output_state_set_custom_mode(&state, wlr_output->width,
			wlr_output->height, 60000);
	}
	if (!wlr_output_commit_state(wlr_output, &state)) {
		wlr_log(WLR_ERROR, "umbrella: cannot enable the output");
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

static void set_corner_radii(struct wlr_scene_buffer *buffer, int sx, int sy,
		void *data) {
	wlr_scene_buffer_set_corner_radii(buffer, *(const struct fx_corner_radii *)data);
}

static bool corner_radii_is_empty(struct fx_corner_radii radii) {
	return radii.top_left == 0 && radii.top_right == 0 &&
		radii.bottom_right == 0 && radii.bottom_left == 0;
}

/* The frame's radii are the window's, one border width further out, so the ring
 * has the same width around every arc. */
static struct fx_corner_radii corner_radii_grow(struct fx_corner_radii radii,
		int grow) {
	return corner_radii_new(radii.top_left + grow, radii.top_right + grow,
		radii.bottom_right + grow, radii.bottom_left + grow);
}

/* Destroys the effect nodes of a client. "The effect is off" means the nodes are
 * gone, not that they draw nothing: an invisible blur still sits in the render
 * list and still blocks direct scanout. */
static void client_clear_border(struct client *client) {
	for (int i = 0; i < client->border_count; i++) {
		if (client->border[i] != NULL) {
			wlr_scene_node_destroy(&client->border[i]->node);
			client->border[i] = NULL;
		}
	}
	client->border_count = 0;
}

static void client_clear_effects(struct client *client) {
	client_clear_border(client);
	if (client->blur != NULL) {
		wlr_scene_node_destroy(&client->blur->node);
		client->blur = NULL;
	}
	if (client->shadow != NULL) {
		wlr_scene_node_destroy(&client->shadow->node);
		client->shadow = NULL;
	}
}

/* The border is the only feedback the focus has, so it is redrawn from the
 * focused id every time it might have changed. */
static void client_apply_focus(struct client *client) {
	bool focused = client->id == client->wm->focused;
	for (int i = 0; i < client->border_count; i++) {
		wlr_scene_rect_set_color(client->border[i],
			focused ? BORDER_FOCUSED : BORDER_UNFOCUSED);
	}
	if (focused) {
		// Stacking follows the focus, as in any WM: the window you are working
		// in is not covered by the one you are not
		wlr_scene_node_raise_to_top(&client->group->node);
	}
}

/* Defined with the input code below; a test compositor has no keyboard to tell. */
static void seat_set_focus_keyboard(struct wm *wm, struct client *client);

/* What the scene is drawing, and therefore what can be focused, clicked, laid
 * out or swapped with: the window is mapped and it is on the workspace that is
 * on screen. Every decision about a window goes through this, so a hidden
 * workspace needs no second list of windows — it is the same one, filtered. */
static bool client_visible(struct wm *wm, struct client *client) {
	return client->mapped && client->workspace == wm->workspace;
}

/* The window that takes the focus when a workspace comes on screen: the one in
 * it that was used most recently, as dwl takes the head of the stack. */
static int workspace_top(struct wm *wm) {
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		if (client_visible(wm, client)) {
			return client->id;
		}
	}
	return 0;
}

static void wm_set_focus(struct wm *wm, int id) {
	struct client *client;
	struct client *focused = NULL;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->id == id && client_visible(wm, client)) {
			focused = client;
		}
	}
	// A window on another workspace cannot take the focus: nothing of it is on
	// screen, and the keyboard would be typing into a surface nobody can see
	wm->focused = focused != NULL ? id : 0;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_focus(client);
	}
	if (focused != NULL) {
		// The head of the focus order is the window in use: it is the one that
		// takes the master column if the master is closed
		wl_list_remove(&focused->focus_link);
		wl_list_insert(&wm->focus_order, &focused->focus_link);
	}
	if (wm->wm_mode) {
		seat_set_focus_keyboard(wm, focused);
	}
}

/* Applies the effects the scenario asked for to one window, in rendering order:
 * the blur of the backdrop, then the shadow, then the border, then the window
 * itself. The group's children are re-created in that order every time, because
 * the scene renders them in insertion order — and the order is dwl's, where the
 * blur is lowered below the shadow: the blur then samples the backdrop and not
 * the shadow, which is what makes a capture of a blurred window mean the same
 * thing in both compositors. */
/* wp-fractional-scale-v1: the preferred scale is the output's, and it is said to
 * every surface that exists when the output's scale changes (cmd_output_scale)
 * and to every surface that appears after it. wlroots remembers the scale of a
 * surface it has seen, but a client that binds the object later starts from
 * nothing, so this is called on each commit — notify_scale() does nothing when
 * the value has not moved. */
static void notify_preferred_scale(struct wm *wm, struct wlr_surface *surface) {
	if (wl_list_empty(&wm->outputs)) {
		return;
	}
	struct output *output = wl_container_of(wm->outputs.next, output, link);
	wlr_fractional_scale_v1_notify_scale(surface, output->wlr_output->scale);
}

/* The box a window occupies, in the surface's own coordinates.
 *
 * It is the xdg window geometry, not the surface: a client that draws its own
 * frame (there is no xdg-decoration here, so every client does) puts the title
 * bar and the frame in subsurfaces that hang outside the toplevel's buffer, and
 * says so with a window geometry larger than the surface and starting above it.
 * foot, for one, commits 700x462 and declares (0, -26, 700, 488). The frame
 * around the *surface* is then a frame around three quarters of the window: the
 * title bar sticks out at the top and the client's own bottom bar at the
 * bottom. wlroots keeps this intersection for us (update_geometry() in
 * types/xdg_shell/wlr_xdg_surface.c), and it falls back to the surface extents
 * for a client that never sets a geometry — which is every test client. */
static struct wlr_box client_box(struct client *client) {
	struct wlr_xdg_surface *xdg = client->toplevel->base;
	if (!wlr_box_empty(&xdg->geometry)) {
		return xdg->geometry;
	}
	struct wlr_surface *surface = xdg->surface;
	return (struct wlr_box){ .width = surface->current.width,
		.height = surface->current.height };
}

/* The area the frame goes around: everything the client paints, not only the box
 * it calls its window.
 *
 * A client-side decoration is a title bar in subsurfaces (foot puts them above
 * its surface, outside the window) or a shadow drawn in the surface around the
 * window (GTK does that, and rounds the window's corners as well). The frame
 * around the *box* then lands inside the client's own frame: over the title bar,
 * or inside the shadow where the client's rounded corner leaves a wedge of
 * wallpaper between the arc and our square corner. Around the extents the frame
 * touches none of that — the title bar is outside it, and the wedge is filled by
 * the client's own shadow, so the rounded corner reads as deliberate.
 *
 * The coordinates are the group's, which start at the box: the extents are in
 * surface coordinates, and the surface tree sits at (-geometry.x, -geometry.y)
 * (scene_xdg_surface_update_position()). */
static struct wlr_box client_frame_box(struct client *client) {
	struct wlr_xdg_surface *xdg = client->toplevel->base;
	struct wlr_box frame = client_box(client);
	frame.x = 0;
	frame.y = 0;

	struct wlr_box extents;
	wlr_surface_get_extents(xdg->surface, &extents);
	if (wlr_box_empty(&extents)) {
		return frame;
	}
	extents.x -= xdg->geometry.x;
	extents.y -= xdg->geometry.y;

	int left = frame.x < extents.x ? frame.x : extents.x;
	int top = frame.y < extents.y ? frame.y : extents.y;
	int right = frame.x + frame.width > extents.x + extents.width
		? frame.x + frame.width : extents.x + extents.width;
	int bottom = frame.y + frame.height > extents.y + extents.height
		? frame.y + frame.height : extents.y + extents.height;
	return (struct wlr_box){ .x = left, .y = top, .width = right - left,
		.height = bottom - top };
}

static void client_apply_effects(struct client *client) {
	struct wm *wm = client->wm;
	struct wlr_surface *surface = client->toplevel->base->surface;
	// The group is where the window box starts, not the surface: the scene puts
	// the surface's own tree at (-geometry.x, -geometry.y) (see
	// scene_xdg_surface_update_position() in types/scene/xdg_shell.c), so a node
	// at (0,0) in the group is the window's top-left, title bar included. The
	// frame may reach outside that box, which is why every node below is placed
	// at the frame's own corner.
	struct wlr_box box = client_frame_box(client);
	int width = box.width;
	int height = box.height;

	client_clear_effects(client);
	if (width <= 0 || height <= 0) {
		return;
	}

	if (wm->shadow_sigma > 0.0f) {
		// The node is the window grown by one sigma on each side and moved in by
		// one: the blur ramps down inside that ring, so the shadow is strongest
		// at the window and gone at the node's edge. dwl places its shadow the
		// same way, which is what lets one scenario's numbers mean something on
		// both.
		// The shadow rounds with the window's corners, per corner: a window with
		// one rounded corner has a shadow with one rounded corner
		int sigma = (int)(wm->shadow_sigma + 0.5f);
		client->shadow = wlr_scene_shadow_create(&wm->scene->tree,
			width + 2 * sigma, height + 2 * sigma, 0, wm->shadow_sigma,
			SHADOW_COLOR);
		if (client->shadow != NULL) {
			wlr_scene_shadow_set_corner_radii(client->shadow, wm->corner_radii);
			// The window's own box is carved out of the node, as dwl carves it
			// (patches.c, update_client_decorations()): a shadow is the ring
			// around a window, not a plate under it. Without this the plate is
			// opaque behind a translucent window and hides the blur, which is
			// how a fully transparent window came out solid shadow-blue.
			wlr_scene_shadow_set_clipped_region(client->shadow,
				(struct clipped_region) {
					.area = { sigma, sigma, width, height },
					.corners = wm->corner_radii,
				});
			// It belongs to the window's group, behind everything else in it
			wlr_scene_node_reparent(&client->shadow->node, client->group);
			wlr_scene_node_set_position(&client->shadow->node,
				box.x - sigma, box.y - sigma);
		}
	}

	if (wm->blur_passes > 0 && wm->blur_radius > 0) {
		// ext-background-effect-v1 is wlroots' job now: a surface with an effect
		// object gets its blur node from the scene, the size and place of the
		// region the client committed, and this compositor draws nothing for it
		// (F3, types/scene/surface.c). The whole surface is the blur this WM
		// keeps for the surfaces that did not ask for one — every other scenario
		// draws a window like that.
		bool has_effect = wlr_ext_background_effect_v1_get_surface_state(surface)
			!= NULL;
		if (!has_effect) {
			client->blur = wlr_scene_blur_create(client->group, width, height);
			if (client->blur != NULL) {
				wlr_scene_node_set_position(&client->blur->node, box.x, box.y);
			}
		}
		if (client->blur != NULL) {
			// Below the shadow, as in dwl: a blur that sampled the shadow would
			// blur the window's own shadow into its backdrop
			wlr_scene_node_lower_to_bottom(&client->blur->node);
			// With the cache on, the window samples the cached backdrop; without
			// it, the scene below it, frame by frame
			wlr_scene_blur_set_should_only_blur_bottom_layer(client->blur,
				wm->blur_cache);
		}
	}

	// Above the blur (a frame that is part of the backdrop makes no sense) and
	// below the window, which is raised last.
	const float *border_color = client->id == wm->focused ? BORDER_FOCUSED
		: BORDER_UNFOCUSED;
	int border = wm->border_width;
	if (border > 0 && !corner_radii_is_empty(wm->corner_radii)) {
		// One rect the size of the window and its border, with the window's own
		// rounded rect cut out of it: the interior is a hole, not a plate, so a
		// translucent window does not show the border through itself. The outer
		// radius is the inner one plus the border width, so the ring keeps the
		// same width all the way round, corners included. dwl draws its rounded
		// border the same way (dwl/patches.c, update_client_decorations()).
		struct wlr_scene_rect *ring = wlr_scene_rect_create(client->group,
			width + 2 * border, height + 2 * border, border_color);
		if (ring != NULL) {
			wlr_scene_node_set_position(&ring->node,
				box.x - border, box.y - border);
			wlr_scene_rect_set_corner_radii(ring,
				corner_radii_grow(wm->corner_radii, border));
			wlr_scene_rect_set_clipped_region(ring, (struct clipped_region) {
				.area = { border, border, width, height },
				.corners = wm->corner_radii,
			});
			client->border[client->border_count++] = ring;
		}
	} else if (border > 0) {
		const int strips[4][4] = {
			// x, y, width, height, relative to the window box
			{-border, -border, width + 2 * border, border},
			{-border, height, width + 2 * border, border},
			{-border, 0, border, height},
			{width, 0, border, height},
		};
		for (size_t i = 0; i < sizeof(strips) / sizeof(strips[0]); i++) {
			struct wlr_scene_rect *strip = wlr_scene_rect_create(client->group,
				strips[i][2], strips[i][3], border_color);
			if (strip == NULL) {
				continue;
			}
			wlr_scene_node_set_position(&strip->node, box.x + strips[i][0],
				box.y + strips[i][1]);
			client->border[client->border_count++] = strip;
		}
	}

	wlr_scene_node_for_each_buffer(&client->scene_tree->node, set_corner_radii,
		&wm->corner_radii);

	// The window is created before the effects, so it has to stay on top
	wlr_scene_node_raise_to_top(&client->scene_tree->node);
	client->effect_box = box;
}

/* Defined with the `--wm` code below: only that mode places a window. */
static void place_client(struct wm *wm, struct client *client);
/* One function from (clients, outputs) to geometry, defined next to it. */
static void arrange(struct wm *wm);
/* The open animation, defined with the command that asks for one by hand. */
static void client_start_animation(struct wm *wm, struct client *client,
	bool closing, int duration_ms);

/* Super+f, defined with the layout: it changes what arrange() sees. */
static void toggle_floating(struct wm *wm);

static void handle_client_map(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, map);
	// A window that maps belongs to the workspace on screen: there is no other
	// way to get it where you can see it, and a client that unmaps and maps
	// again comes back to the one you are looking at
	client->workspace = client->wm->workspace;
	// A buffer is what gives the surface a size, and the effects are sized from it
	wlr_log(WLR_DEBUG, "umbrella: client %d mapped (%dx%d)", client->id,
		client->toplevel->base->surface->current.width,
		client->toplevel->base->surface->current.height);
	client->mapped = true;
	if (client->wm->wm_mode && !client->placed) {
		client->placed = true;
		place_client(client->wm, client);
	}
	// A tiled window takes its place in the layout, and the others make room:
	// the cascade is only where an unplaced window would land
	if (client->wm->layout == LAYOUT_TILE) {
		arrange(client->wm);
	}
	client_apply_effects(client);
	// A new window fades in, if the compositor was asked to animate them
	if (client->wm->animations_ms > 0 && client->wm->animation_supported) {
		client_start_animation(client->wm, client, false,
			client->wm->animations_ms);
	}
	// A new window takes the focus, and a scenario says otherwise with `focus`
	wm_set_focus(client->wm, client->id);

	if (client->wm->map_wait == client->id) {
		client->wm->map_wait = 0;
		control_reply_ok(client->wm->control, "wait_mapped");
		control_reply_send(client->wm->control);
	}
}

/* Each popup is watched until it is gone: `wait_popups` reports how many of
 * them are alive, and a scenario that closes a menu waits for that number
 * instead of sleeping. */
struct popup_watch {
	struct wm *wm;
	struct wlr_xdg_popup *popup;
	// The popup is a scene node of its own, above its parent's: the scene does
	// not build it from the protocol, the compositor is the one that does
	struct wlr_scene_tree *tree;
	// The blur behind the popup, a child of its tree and below its content:
	// a translucent menu samples whatever is drawn behind it, which for a
	// popup next to its parent is the wallpaper (dwl creates one when the
	// parent has a blur)
	struct wlr_scene_blur *blur;
	// The initial commit is the first moment the surface is initialized, and a
	// configure cannot be scheduled before it
	bool configured;
	struct wl_listener commit;
	// A submenu is a popup of a popup, and it is wired the same way
	struct wl_listener new_popup;
	struct wl_listener destroy;
	struct wl_list link; // wm.popup_watches
};

static void check_popup_wait(struct wm *wm) {
	if (wm->popup_wait < 0 || wm->popup_count != wm->popup_wait) {
		return;
	}

	wm->popup_wait = -1;
	control_reply_ok(wm->control, "wait_popups");
	control_reply_send(wm->control);
}

static void handle_popup_destroy(struct wl_listener *listener, void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, destroy);
	struct wm *wm = watch->wm;

	wm->popup_count--;
	wl_list_remove(&watch->commit.link);
	wl_list_remove(&watch->new_popup.link);
	wl_list_remove(&watch->destroy.link);
	wl_list_remove(&watch->link);
	free(watch);
	check_popup_wait(wm);
}

/* A popup is configured by the compositor, not by its initial commit: without
 * this the client never gets a size and never draws one. The configure waits for
 * the initial commit, because the xdg surface is not initialized before it (and
 * schedule_configure() asserts on that). */
/* The blur follows the popup's geometry: the surface has none before its first
 * configure, and a scenario resizes a menu the same way it resizes a window. */
static void popup_update_blur(struct popup_watch *watch) {
	if (watch->blur == NULL) {
		return;
	}
	// The popup's own geometry, relative to the parent's: the menu is what it
	// covers. A client that draws its menu in a subsurface leaves the popup's
	// surface with a small or empty buffer, and before the first configure
	// there is no geometry at all — then there is nothing to size it from
	struct wlr_box geometry = watch->popup->current.geometry;
	if (geometry.width <= 0 || geometry.height <= 0) {
		geometry.width = watch->popup->base->surface->current.width;
		geometry.height = watch->popup->base->surface->current.height;
	}
	if (geometry.width <= 0 || geometry.height <= 0) {
		return;
	}
	wlr_scene_blur_set_size(watch->blur, geometry.width, geometry.height);
}

/* Called whenever the effects change: the popup's blur exists only while the
 * blur does, the same rule the windows follow. */
static void popup_apply_effects(struct popup_watch *watch) {
	struct wm *wm = watch->wm;
	bool wanted = wm->blur_passes > 0 && wm->blur_radius > 0;

	if (!wanted) {
		if (watch->blur != NULL) {
			wlr_scene_node_destroy(&watch->blur->node);
			watch->blur = NULL;
		}
		return;
	}

	if (watch->blur == NULL) {
		watch->blur = wlr_scene_blur_create(watch->tree, 0, 0);
		if (watch->blur == NULL) {
			return;
		}
		// Below the popup's content: the menu is what is drawn over the blur
		wlr_scene_node_lower_to_bottom(&watch->blur->node);
	}
	wlr_scene_blur_set_should_only_blur_bottom_layer(watch->blur,
		wm->blur_cache);
	popup_update_blur(watch);
}

static void handle_popup_initial_commit(struct wl_listener *listener,
		void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, commit);
	struct wm *wm = watch->wm;

	popup_update_blur(watch);

	if (watch->configured || !watch->popup->base->initialized) {
		return;
	}
	watch->configured = true;

	// Constrained to the first output: a popup asked for off-screen would stay
	// there otherwise, and a scenario compares pixels inside the frame
	if (!wl_list_empty(&wm->outputs)) {
		struct output *output = wl_container_of(wm->outputs.next, output, link);
		struct wlr_box box = { 0, 0, output->wlr_output->width,
			output->wlr_output->height };
		wlr_xdg_popup_unconstrain_from_box(watch->popup, &box);
	} else {
		wlr_xdg_surface_schedule_configure(watch->popup->base);
	}
}

static void handle_popup_new_child(struct wl_listener *listener, void *data);

static struct popup_watch *watch_popup(struct wm *wm,
		struct wlr_scene_tree *parent, struct wlr_xdg_popup *popup) {
	struct popup_watch *watch = calloc(1, sizeof(*watch));
	if (watch == NULL) {
		return NULL;
	}
	watch->wm = wm;
	watch->popup = popup;
	// Under the parent's tree, so moving a window moves its menus with it; the
	// node destroys itself with the surface
	watch->tree = wlr_scene_xdg_surface_create(parent, popup->base);
	if (watch->tree == NULL) {
		free(watch);
		return NULL;
	}

	popup_apply_effects(watch);

	watch->commit.notify = handle_popup_initial_commit;
	wl_signal_add(&popup->base->surface->events.commit, &watch->commit);
	watch->new_popup.notify = handle_popup_new_child;
	wl_signal_add(&popup->base->events.new_popup, &watch->new_popup);
	watch->destroy.notify = handle_popup_destroy;
	wl_signal_add(&popup->events.destroy, &watch->destroy);
	wl_list_insert(&wm->popup_watches, &watch->link);
	wm->popup_count++;
	check_popup_wait(wm);
	return watch;
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, new_popup);

	watch_popup(client->wm, client->scene_tree, data);
}

static void handle_popup_new_child(struct wl_listener *listener, void *data) {
	struct popup_watch *watch = wl_container_of(listener, watch, new_popup);

	watch_popup(watch->wm, watch->tree, data);
}

// Below, with the commands that put a card up: a window that draws again has its
// card rebuilt, and one that dies takes its card with it
static void card_clear(struct wm *wm);
static bool card_build(struct wm *wm, struct client *client);

/* Every commit of the client's surface, counted, so that `wait_committed` can
 * answer at the next one. The scene's own listener was registered first, so the
 * damage of the commit has already been applied when this runs. */
static void handle_client_commit(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, commit);
	struct wm *wm = client->wm;

	client->commit_count++;

	if (client->arrange_pending) {
		// Its ack of the configure: the window is the size the layout asked for
		client->arrange_pending = false;
		if (--wm->arrange_pending == 0 && wm->arrange_reply_pending) {
			wm->arrange_reply_pending = false;
			control_reply_ok(wm->control, wm->arrange_reply);
			control_reply_send(wm->control);
		}
	}

	// The blur region of a surface with an effect object is the scene's business
	// (F3): it follows the commit by itself, node and size. What is left for this
	// compositor is the object appearing or going away, because that decides
	// whether it keeps a whole-surface blur of its own — and only when it really
	// changed, since the decorations are destroyed and rebuilt on every call and
	// a client commits on every frame it draws
	if (client->mapped) {
		struct wlr_surface *surface = client->toplevel->base->surface;
		bool has_effect = wlr_ext_background_effect_v1_get_surface_state(
			surface) != NULL;
		// A client that resizes (a terminal draws its own title bar, and a
		// tiled one is configured) needs its decorations cut again for the new
		// box: the border sized for the first one is a frame around a window that
		// outgrew it. The box follows the window geometry, so a client that moves
		// its own title bar counts as a change too
		struct wlr_box box = client_frame_box(client);
		bool resized = !wlr_box_equal(&client->effect_box, &box);
		if (has_effect != client->has_effect_object || resized) {
			client->has_effect_object = has_effect;
			client_apply_effects(client);
		}
	}
	// A carded window that draws again has a new picture, so the card follows
	// it: an overview shows what the window draws, not the frame it had when
	// the card was made. Only the window's own commits — a card does not commit
	if (wm->card_client == client->id && client->mapped) {
		card_build(wm, client);
	}

	if (wm->commit_wait == client->id &&
			client->commit_count > wm->commit_wait_count) {
		wm->commit_wait = 0;
		control_reply_ok(wm->control, "wait_committed");
		control_reply_send(wm->control);
	}
}

/* A client does not map until it has been configured. The toplevel exists before
 * the client's initial commit, and wlr_xdg_surface_schedule_configure() asserts
 * on an uninitialized surface — so the configure is sent on that commit, which
 * is the first moment it is legal.
 *
 * Without it every client waits forever, nothing maps, and the effects have
 * nothing to attach to: a capture would only ever see an empty scene. */
/* The client a toplevel or a surface belongs to. Both decoration protocols carry
 * a surface, and the two are the same window. */
static struct client *client_for_toplevel(struct wm *wm,
		struct wlr_xdg_toplevel *toplevel) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->toplevel == toplevel) {
			return client;
		}
	}
	return NULL;
}

/* The client asked for a decoration; this compositor answers with the server
 * side, so the window gives up its title bar and the border around the box is the
 * only frame. What the client paints then is the window itself, which is what
 * makes a border at the box edge visible instead of buried under the client's own
 * frame (docs/wet-wm.md).
 *
 * The answer cannot be given when the decoration is created. foot and alacritty
 * ask before their first commit, the surface is not initialized then, and
 * wlr_xdg_surface_schedule_configure() asserts on that — the compositor dies of
 * it. dwl guards the same call the same way (`c->surface.xdg->initialized`). The
 * reply goes out at the first commit instead, and again whenever the client asks
 * a second time. */
static void client_apply_decoration_mode(struct client *client) {
	if (client->decoration == NULL || !client->toplevel->base->initialized) {
		return;
	}
	client->decoration_mode = wlr_xdg_toplevel_decoration_v1_set_mode(
		client->decoration, WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
	wlr_log(WLR_DEBUG, "umbrella: client %d: decorations server side", client->id);
}

/* data is NULL here: wlroots emits request_mode with no argument, so the
 * decoration and the window come from the listener the client owns */
static void handle_decoration_request_mode(struct wl_listener *listener,
		void *data) {
	struct client *client = wl_container_of(listener, client,
		decoration_request_mode);
	client_apply_decoration_mode(client);
}

static void handle_decoration_destroy(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, decoration_destroy);
	// wlroots asserts both signal lists are empty right after this event, so a
	// listener that stays is a crash, decoration or client destroyed first
	if (client->decoration_listeners_added) {
		wl_list_remove(&client->decoration_request_mode.link);
		wl_list_remove(&client->decoration_destroy.link);
		client->decoration_listeners_added = false;
	}
	client->decoration = NULL;
	client->decoration_mode = WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_NONE;
}

static void handle_new_decoration(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_decoration);
	struct wlr_xdg_toplevel_decoration_v1 *decoration = data;

	struct client *client = client_for_toplevel(wm, decoration->toplevel);
	if (client == NULL) {
		wlr_log(WLR_ERROR, "umbrella: a decoration for an unknown toplevel");
		return;
	}
	client->decoration = decoration;
	client->decoration_request_mode.notify = handle_decoration_request_mode;
	wl_signal_add(&decoration->events.request_mode,
		&client->decoration_request_mode);
	client->decoration_destroy.notify = handle_decoration_destroy;
	wl_signal_add(&decoration->events.destroy, &client->decoration_destroy);
	client->decoration_listeners_added = true;

	client_apply_decoration_mode(client);
}

static void handle_client_initial_commit(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, initial_commit);

	if (!client->toplevel->base->initialized) {
		return;
	}
	wl_list_remove(&client->initial_commit.link);
	client->initial_commit_added = false;

	// The surface exists now, so the decoration can be answered (a configure
	// before this point is not allowed)
	client_apply_decoration_mode(client);

	// 0x0 is "size yourself": this WM does not arrange anything
	wlr_xdg_toplevel_set_size(client->toplevel, 0, 0);
	wlr_xdg_surface_schedule_configure(client->toplevel->base);
}

static void handle_client_destroy(struct wl_listener *listener, void *data) {
	struct client *client = wl_container_of(listener, client, destroy);
	if (client->initial_commit_added) {
		wl_list_remove(&client->initial_commit.link);
	}
	if (client->decoration_listeners_added) {
		wl_list_remove(&client->decoration_request_mode.link);
		wl_list_remove(&client->decoration_destroy.link);
		client->decoration_listeners_added = false;
	}
	wl_list_remove(&client->new_popup.link);
	wl_list_remove(&client->map.link);
	wl_list_remove(&client->commit.link);
	wl_list_remove(&client->destroy.link);

	// Who takes over: the window that had the focus before this one is the head
	// of the focus order once the dead one is out of it, and it is what moves
	// into the master column when the master is the window that went away
	struct wm *wm = client->wm;
	struct client *successor = NULL;
	struct client *other;
	wl_list_for_each(other, &wm->focus_order, focus_link) {
		if (other != client && client_visible(wm, other)) {
			successor = other;
			break;
		}
	}
	bool was_master = wm->clients.next == &client->link;

	wl_list_remove(&client->focus_link);
	wl_list_remove(&client->link);
	if (was_master && successor != NULL) {
		wl_list_remove(&successor->link);
		wl_list_insert(&wm->clients, &successor->link);
	}
	if (client->arrange_pending) {
		// Nothing will ack that configure now; the command cannot wait for it
		client->arrange_pending = false;
		if (--client->wm->arrange_pending == 0 &&
				client->wm->arrange_reply_pending) {
			client->wm->arrange_reply_pending = false;
			control_reply_ok(client->wm->control, client->wm->arrange_reply);
			control_reply_send(client->wm->control);
		}
	}
	if (!client->wm->shutting_down && client->wm->layout == LAYOUT_TILE) {
		// The space it had is the space the others share now
		arrange(client->wm);
	}
	if (client->wm->map_wait == client->id) {
		// The window it was waiting for is gone; the command can only be told
		client->wm->map_wait = 0;
	}
	if (client->wm->commit_wait == client->id) {
		client->wm->commit_wait = 0;
	}
	if (wm->focused == client->id) {
		// The focus goes to the window that had it before this one — the same
		// window that just moved into the master column — and to nobody when
		// there is nothing left
		wm_set_focus(wm, successor != NULL ? successor->id : 0);
	}
	if (client->wm->card_client == client->id) {
		// A card of a window that is gone has nothing left to stand for
		card_clear(client->wm);
	}
	// The group is the window and its effects. Its scene tree goes with the xdg
	// surface, which wlroots destroys on its own, but the border, the shadow and
	// the blur are nodes this compositor made: a client that dies — a crash, not
	// a tidy unmap — left its frame drawn over whatever was behind it
	if (client->group != NULL) {
		wlr_scene_node_destroy(&client->group->node);
		client->group = NULL;
	}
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
	client->pid = 0;
	if (toplevel->base->surface->resource != NULL) {
		wl_client_get_credentials(
			wl_resource_get_client(toplevel->base->surface->resource),
			&client->pid, NULL, NULL);
	}
	client->group = wlr_scene_tree_create(&wm->scene->tree);
	if (client->group == NULL) {
		free(client);
		return;
	}
	client->scene_tree = wlr_scene_xdg_surface_create(client->group,
		toplevel->base);
	if (client->scene_tree == NULL) {
		wlr_scene_node_destroy(&client->group->node);
		free(client);
		return;
	}

	client->new_popup.notify = handle_new_popup;
	wl_signal_add(&toplevel->base->events.new_popup, &client->new_popup);
	client->map.notify = handle_client_map;
	wl_signal_add(&toplevel->base->surface->events.map, &client->map);
	client->commit.notify = handle_client_commit;
	wl_signal_add(&toplevel->base->surface->events.commit, &client->commit);
	client->destroy.notify = handle_client_destroy;
	wl_signal_add(&toplevel->events.destroy, &client->destroy);
	client->initial_commit.notify = handle_client_initial_commit;
	wl_signal_add(&toplevel->base->surface->events.commit,
		&client->initial_commit);
	client->initial_commit_added = true;
	wl_list_insert(&wm->clients, &client->link);
	wl_list_insert(&wm->focus_order, &client->focus_link);

	// Before the client's first commit, so its first buffer is already the size
	// the preferred scale asks for
	notify_preferred_scale(wm, toplevel->base->surface);

	wlr_log(WLR_DEBUG, "umbrella: client %d", client->id);

	if (!wm->spawn_pending) {
		return;
	}

	pid_t pid = client->pid;
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", client->id);
	control_reply_send(wm->control);
}

/*
 * Layer surfaces: a notification or a panel, which dwl's scenarios draw as one
 * (layer_shell_blur, layer_shell_panel). It is not a client: nothing focuses,
 * moves or decorates it, and the only effect it takes is the blur of the
 * backdrop behind it.
 */
struct layer_surface {
	struct wm *wm;
	int id;
	struct wlr_layer_surface_v1 *layer_surface;
	// The tree the compositor positions from the anchor, the margin and the
	// output: the protocol says where the surface goes, this is the node that
	// follows it
	struct wlr_scene_layer_surface_v1 *scene_layer;
	// The blur of the backdrop, a child of the same tree and below the
	// surface's own content, so a translucent notification samples what is
	// behind it
	struct wlr_scene_blur *blur;
	bool mapped;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener destroy;
	struct wl_list link; // wm.layer_surfaces
};

static struct layer_surface *find_layer_surface(struct wm *wm, int id) {
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		if (layer_surface->id == id) {
			return layer_surface;
		}
	}
	return NULL;
}

/* The scene draws in insertion order, and the layer trees are created before
 * the windows: a surface in the top or the overlay layer has to be over them,
 * so its tree is raised when it is used. The overlay is raised last, which is
 * what its name promises. */
static void layer_tree_raise(struct wm *wm, uint32_t layer) {
	if (layer < ZWLR_LAYER_SHELL_V1_LAYER_TOP) {
		return;
	}
	wlr_scene_node_raise_to_top(&wm->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_TOP]->node);
	wlr_scene_node_raise_to_top(
		&wm->layer_trees[ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY]->node);
}

/* The blur is sized from the surface, and the surface has no size before its
 * first configure */
static void layer_surface_update_blur(struct layer_surface *layer_surface) {
	if (layer_surface->blur == NULL) {
		return;
	}
	struct wlr_surface *surface = layer_surface->layer_surface->surface;
	int width = surface->current.width;
	int height = surface->current.height;
	if (width <= 0 || height <= 0) {
		return;
	}
	// A notification can ask for a background effect too, and then the scene owns
	// the node (layer_surface_apply_effects() keeps this one out of the way); the
	// whole surface is what the rest get
	wlr_scene_blur_set_size(layer_surface->blur, width, height);
	wlr_scene_node_set_position(&layer_surface->blur->node, 0, 0);
}

/* Called whenever the effects change: a layer surface takes the same corner
 * radius a window does, applied to its own buffer, and a blur only while the
 * blur is on and only in the layers dwl gives one to (the top and the overlay:
 * a background layer surface sits behind the wallpaper, so there is nothing
 * under it to sample). */
static void layer_surface_apply_effects(struct layer_surface *layer_surface) {
	struct wm *wm = layer_surface->wm;

	// All four corners: a notification floats away from the screen edges. dwl
	// squares the corners a panel has *on* an edge (layer_corner_radii()),
	// which this compositor does not do yet — its layer surfaces are the ones a
	// scenario places with a margin.
	wlr_scene_node_for_each_buffer(&layer_surface->scene_layer->tree->node,
		set_corner_radii, &wm->corner_radii);

	bool wanted = wm->blur_passes > 0 && wm->blur_radius > 0
		&& layer_surface->layer_surface->pending.layer
			>= ZWLR_LAYER_SHELL_V1_LAYER_TOP;

	if (!wanted) {
		if (layer_surface->blur != NULL) {
			wlr_scene_node_destroy(&layer_surface->blur->node);
			layer_surface->blur = NULL;
		}
		return;
	}

	// A surface with an effect object has asked for a blur of its own: the scene
	// creates and sizes that node (F3), and this one would be a second blur of
	// the same backdrop, so it goes
	struct wlr_surface *surface = layer_surface->layer_surface->surface;
	if (wlr_ext_background_effect_v1_get_surface_state(surface) != NULL) {
		if (layer_surface->blur != NULL) {
			wlr_scene_node_destroy(&layer_surface->blur->node);
			layer_surface->blur = NULL;
		}
		return;
	}

	if (layer_surface->blur == NULL) {
		layer_surface->blur = wlr_scene_blur_create(
			layer_surface->scene_layer->tree, 0, 0);
		if (layer_surface->blur == NULL) {
			return;
		}
		// Below the surface's own content, which the scene created first
		wlr_scene_node_lower_to_bottom(&layer_surface->blur->node);
	}
	wlr_scene_blur_set_should_only_blur_bottom_layer(layer_surface->blur,
		wm->blur_cache);
	layer_surface_update_blur(layer_surface);
}

/* Where a layer surface goes: wlroots positions the scene tree from the
 * surface's size, its anchor and its margin inside the output, and takes an
 * exclusive zone out of what the next surfaces may use. The order is dwl's
 * (arrangelayers()): layer by layer from the background up, the surfaces that
 * reserve space first, the others sharing what is left. */
static void arrange_layers(struct wm *wm, struct wlr_output *output) {
	struct wlr_box full_area;
	wlr_output_layout_get_box(wm->output_layout, output, &full_area);
	struct wlr_box usable_area = full_area;

	for (int layer = 0; layer <= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; layer++) {
		for (int exclusive = 1; exclusive >= 0; exclusive--) {
			struct layer_surface *layer_surface;
			wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
				struct wlr_layer_surface_v1 *ls =
					layer_surface->layer_surface;
				if (ls->output != output || !ls->initialized
						|| (int)ls->current.layer != layer
						|| exclusive != (ls->current.exclusive_zone > 0)) {
					continue;
				}
				wlr_scene_layer_surface_v1_configure(
					layer_surface->scene_layer, &full_area, &usable_area);
				layer_surface_update_blur(layer_surface);
			}
		}
	}

	// What the windows get is what the panels left: a bar that takes the top 40
	// px is space the tiling must not put a window under
	struct output *out;
	wl_list_for_each(out, &wm->outputs, link) {
		if (out->wlr_output != output) {
			continue;
		}
		if (!wlr_box_equal(&out->usable, &usable_area)) {
			out->usable = usable_area;
			// A panel asked for space, or gave it back: the windows make room
			arrange(wm);
		}
		break;
	}
}

static void handle_layer_surface_map(struct wl_listener *listener, void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, map);

	layer_surface->mapped = true;
	wlr_log(WLR_DEBUG, "umbrella: layer surface %d mapped (%dx%d)",
		layer_surface->id,
		layer_surface->layer_surface->surface->current.width,
		layer_surface->layer_surface->surface->current.height);

	// The blur is sized from the surface, and the buffer that just arrived is
	// what gave it a size: the commit that carried it changed no state, so the
	// commit handler above did not arrange the surface
	layer_surface_apply_effects(layer_surface);

	if (layer_surface->wm->map_wait == layer_surface->id) {
		layer_surface->wm->map_wait = 0;
		control_reply_ok(layer_surface->wm->control, "wait_mapped");
		control_reply_send(layer_surface->wm->control);
	}
}

static void handle_layer_surface_commit(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, commit);
	struct wm *wm = layer_surface->wm;
	struct wlr_layer_surface_v1 *ls = layer_surface->layer_surface;

	if (ls->initial_commit) {
		// The state the client asked for is the pending one until this commit
		// is applied, so the arrange sees it (tinywl does the same)
		struct wlr_layer_surface_v1_state old_state = ls->current;
		ls->current = ls->pending;
		arrange_layers(wm, ls->output);
		ls->current = old_state;
		return;
	}

	// A configure on every commit would answer itself: the client commits the
	// state it was configured for, and the next arrange would configure it
	// again. dwl skips the commits that change nothing for the same reason.
	if (ls->current.committed == 0
			&& layer_surface->mapped == ls->surface->mapped) {
		return;
	}
	layer_surface->mapped = ls->surface->mapped;

	// The client can ask for another layer, and the tree has to be where that
	// layer is drawn
	struct wlr_scene_tree *tree = wm->layer_trees[ls->current.layer];
	if (layer_surface->scene_layer->tree->node.parent != tree) {
		wlr_scene_node_reparent(&layer_surface->scene_layer->tree->node, tree);
	}

	layer_surface_apply_effects(layer_surface);
	layer_surface_update_blur(layer_surface);
	arrange_layers(wm, ls->output);
	layer_tree_raise(wm, ls->current.layer);
}

static void handle_layer_surface_destroy(struct wl_listener *listener,
		void *data) {
	struct layer_surface *layer_surface =
		wl_container_of(listener, layer_surface, destroy);
	struct wm *wm = layer_surface->wm;

	wl_list_remove(&layer_surface->commit.link);
	wl_list_remove(&layer_surface->map.link);
	wl_list_remove(&layer_surface->destroy.link);
	wl_list_remove(&layer_surface->link);
	if (wm->map_wait == layer_surface->id) {
		wm->map_wait = 0;
	}
	free(layer_surface);
}

static void handle_new_layer_surface(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;

	if (ls->output == NULL) {
		if (wl_list_empty(&wm->outputs)) {
			wlr_layer_surface_v1_destroy(ls);
			return;
		}
		struct output *output = wl_container_of(wm->outputs.next, output, link);
		ls->output = output->wlr_output;
	}

	struct layer_surface *layer_surface = calloc(1, sizeof(*layer_surface));
	if (layer_surface == NULL) {
		return;
	}
	layer_surface->wm = wm;
	layer_surface->id = ++wm->next_client_id;
	layer_surface->layer_surface = ls;
	layer_surface->scene_layer = wlr_scene_layer_surface_v1_create(
		wm->layer_trees[ls->pending.layer], ls);
	if (layer_surface->scene_layer == NULL) {
		free(layer_surface);
		return;
	}

	layer_surface->commit.notify = handle_layer_surface_commit;
	wl_signal_add(&ls->surface->events.commit, &layer_surface->commit);
	layer_surface->map.notify = handle_layer_surface_map;
	wl_signal_add(&ls->surface->events.map, &layer_surface->map);
	layer_surface->destroy.notify = handle_layer_surface_destroy;
	wl_signal_add(&ls->events.destroy, &layer_surface->destroy);
	wl_list_insert(&wm->layer_surfaces, &layer_surface->link);
	notify_preferred_scale(wm, ls->surface);

	// The blur comes first: it ends up below the surface's own content
	layer_surface_apply_effects(layer_surface);
	layer_tree_raise(wm, ls->pending.layer);

	wlr_surface_send_enter(ls->surface, ls->output);

	// A layer surface is not a client: a spawn_client waiting for a window
	// would wait forever (dwl's test_layer_created answers for it)
	if (!wm->spawn_pending) {
		return;
	}
	pid_t pid = 0;
	if (ls->surface->resource != NULL) {
		wl_client_get_credentials(wl_resource_get_client(ls->surface->resource),
			&pid, NULL, NULL);
	}
	if (pid <= 0 || getpgid(pid) != wm->spawn_pgid) {
		return;
	}

	wm->spawn_pending = false;
	control_reply(wm->control, "OK spawn_client %d\n", layer_surface->id);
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

static struct client *find_client(struct wm *wm, int id) {
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (client->id == id) {
			return client;
		}
	}
	return NULL;
}

/*
 * signal_client <id> <USR1|USR2|HUP|TERM|number> [commit]
 *
 * The test client commits a buffer of another color on SIGUSR1: this is how a
 * scenario changes the content of a window without depending on time. The
 * signal goes to the process, not to its group, so a client that forked keeps
 * its own handler.
 *
 * `commit` makes the command answer at the client's next commit instead of
 * immediately. A separate `wait_committed` is a race: the commit that the
 * signal triggers can reach the compositor between the reply and the next
 * command, and the wait would then be for a commit that has already happened.
 */
static void cmd_signal_client(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3 && argc != 4) {
		control_reply_err(control, argv[0],
			"usage: %s <id> <USR1|USR2|HUP|TERM|number> [commit]", argv[0]);
		return;
	}
	bool wait_commit = argc == 4 && strcmp(argv[3], "commit") == 0;
	if (argc == 4 && !wait_commit) {
		control_reply_err(control, argv[0], "unknown argument: %s", argv[3]);
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	int signo;
	if (strcmp(argv[2], "USR1") == 0) {
		signo = SIGUSR1;
	} else if (strcmp(argv[2], "USR2") == 0) {
		signo = SIGUSR2;
	} else if (strcmp(argv[2], "HUP") == 0) {
		signo = SIGHUP;
	} else if (strcmp(argv[2], "TERM") == 0) {
		signo = SIGTERM;
	} else {
		signo = atoi(argv[2]);
	}
	if (signo <= 0) {
		control_reply_err(control, argv[0], "unknown signal: %s", argv[2]);
		return;
	}
	if (client->pid <= 0) {
		control_reply_err(control, argv[0], "client %s has no pid", argv[1]);
		return;
	}
	if (wait_commit) {
		if (wm->commit_wait != 0) {
			control_reply_err(control, argv[0],
				"another commit is already waited for");
			return;
		}
		// Armed before the signal, and answered by handle_client_commit()
		wm->commit_wait = client->id;
		wm->commit_wait_count = client->commit_count;
	}
	if (kill(client->pid, signo) != 0) {
		wm->commit_wait = 0;
		control_reply_err(control, argv[0], "%d: %s", client->pid,
			strerror(errno));
		return;
	}
	if (!wait_commit) {
		control_reply_ok(control, argv[0]);
	}
}

/* Puts a window at a position, decorations included: they are children of the
 * client's group, so they follow without a second command. */
static void cmd_move(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 4) {
		control_reply_err(control, argv[0], "usage: move <id> <x> <y>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	wlr_scene_node_set_position(&client->group->node, atoi(argv[2]),
		atoi(argv[3]));
	control_reply_ok(control, argv[0]);
}

/* Rounding towards the nearest pixel, symmetric for negative offsets: at scale
 * 1 (from == to) it is the identity, which is what makes a card at the window's
 * own rect exact rather than nearly exact. */
static int scale_round(int value, int from, int to) {
	if (from <= 0) {
		return value;
	}
	int64_t scaled = (int64_t)value * to;
	if (scaled >= 0) {
		return (int)((scaled + from / 2) / from);
	}
	return (int)-((-scaled + from / 2) / from);
}

static void card_track_outputs(struct wl_listener *listener, void *data) {
	struct card_track *track = wl_container_of(listener, track, outputs_update);
	struct wlr_scene_outputs_update_event *event = data;

	track->updates += 1;
	track->outputs = (int)event->size;
	track->names[0] = '\0';
	for (size_t i = 0; i < event->size; i++) {
		size_t left = sizeof(track->names) - strlen(track->names) - 1;
		if (i > 0 && left > 0) {
			strncat(track->names, ",", left);
			left -= 1;
		}
		strncat(track->names, event->active[i]->output->name, left);
	}
}

static void card_track_destroy(struct wl_listener *listener, void *data) {
	struct card_track *track = wl_container_of(listener, track, destroy);

	wl_list_remove(&track->outputs_update.link);
	wl_list_remove(&track->destroy.link);
	track->buffer = NULL;
}

static void card_track_buffer(struct card_track *track,
		struct wlr_scene_buffer *buffer) {
	if (track->buffer == buffer) {
		return;
	}
	if (track->buffer != NULL) {
		wl_list_remove(&track->outputs_update.link);
		wl_list_remove(&track->destroy.link);
	}

	*track = (struct card_track){
		.buffer = buffer,
		.outputs_update = { .notify = card_track_outputs },
		.destroy = { .notify = card_track_destroy },
	};
	wl_signal_add(&buffer->events.outputs_update, &track->outputs_update);
	wl_signal_add(&buffer->node.events.destroy, &track->destroy);

	// The scene reports the membership when it changes, and the first report
	// happened when the node was created, before anything could listen. One
	// off/on cycle makes it report where the buffer stands now; the counters
	// start from there, so they count the changes the scenario makes.
	if (buffer->node.enabled) {
		wlr_scene_node_set_enabled(&buffer->node, false);
		wlr_scene_node_set_enabled(&buffer->node, true);
	}
	track->updates = 0;
}

struct card_build {
	struct wm *wm;
	struct wlr_scene_tree *tree;
	// The window's own extent, which the card's rect scales
	int window_width, window_height;
	int width, height;
	bool empty;
};

/* One part per buffer the scene draws: the window's surface, its subsurfaces,
 * and anything else a client put in the window's tree. The buffer is the one
 * already in the scene, locked again by the new node, so the card holds the
 * pixels it was built from even if the client commits a new buffer over them. */
static void add_card_part(struct wlr_scene_buffer *source, int sx, int sy,
		void *data) {
	struct card_build *build = data;
	if (source->buffer == NULL) {
		return;
	}

	int width = source->dst_width > 0 ? source->dst_width : source->buffer->width;
	int height = source->dst_height > 0 ? source->dst_height : source->buffer->height;
	struct wlr_scene_buffer *part = wlr_scene_buffer_create(build->tree,
		source->buffer);
	if (part == NULL) {
		return;
	}

	// Everything that decides what the node's pixels look like, so a card is the
	// window's picture and not an approximation of it: a scaled surface with a
	// viewport needs its source box, and a client can rotate a buffer
	wlr_scene_buffer_set_source_box(part, &source->src_box);
	wlr_scene_buffer_set_transform(part, source->transform);
	wlr_scene_buffer_set_filter_mode(part, source->filter_mode);
	wlr_scene_buffer_set_opacity(part, source->opacity);
	struct fx_corner_radii corners = source->corners;
	if (build->width != build->window_width) {
		corners.top_left = (int)(corners.top_left
			* (double)build->width / build->window_width + 0.5);
		corners.top_right = (int)(corners.top_right
			* (double)build->width / build->window_width + 0.5);
		corners.bottom_left = (int)(corners.bottom_left
			* (double)build->width / build->window_width + 0.5);
		corners.bottom_right = (int)(corners.bottom_right
			* (double)build->width / build->window_width + 0.5);
	}
	wlr_scene_buffer_set_corner_radii(part, corners);

	wlr_scene_buffer_set_dest_size(part,
		scale_round(width, build->window_width, build->width),
		scale_round(height, build->window_height, build->height));
	wlr_scene_node_set_position(&part->node,
		scale_round(sx, build->window_width, build->width),
		scale_round(sy, build->window_height, build->height));

	if (build->wm->card_track.buffer == NULL) {
		// The first part of a card stands for the card in `card_outputs`: every
		// part of a window is drawn over the same box, so they enter and leave
		// an output together
		card_track_buffer(&build->wm->card_track, part);
	}

	build->empty = false;
}

/* A card is up or it is not; both commands go through here, so the window is
 * never left disabled with nothing standing for it. */
static void card_clear(struct wm *wm) {
	if (wm->card != NULL) {
		wlr_scene_node_destroy(&wm->card->node);
		wm->card = NULL;
	}
	struct client *client = find_client(wm, wm->card_client);
	if (client != NULL) {
		wlr_scene_node_set_enabled(&client->group->node, true);
	}
	wm->card_client = 0;
}

/* Builds the card's tree from the buffers the window draws right now, at the
 * rect the compositor last asked for. Called again on every commit of a carded
 * window, which is what keeps a card live. The walk the scene offers skips
 * disabled nodes and a carded window *is* disabled, so it is switched on for the
 * walk and off again before the frame is drawn: the only damage that costs is
 * the window's own box, which the commit that brought us here damages anyway. */
static bool card_build(struct wm *wm, struct client *client) {
	if (wm->card != NULL) {
		wlr_scene_node_destroy(&wm->card->node);
		wm->card = NULL;
	}

	// The window's own extent is what the card's rect scales from: `--size` on
	// the client, not the buffer, which a scaled surface makes larger
	struct wlr_surface *surface = client->toplevel->base->surface;
	int window_width = surface->current.width;
	int window_height = surface->current.height;
	if (window_width <= 0 || window_height <= 0) {
		return false;
	}

	struct card_build build = {
		.wm = wm,
		.window_width = window_width,
		.window_height = window_height,
		.width = wm->card_width,
		.height = wm->card_height,
		.empty = true,
	};
	build.tree = wlr_scene_tree_create(&wm->scene->tree);
	if (build.tree == NULL) {
		return false;
	}
	wlr_scene_node_set_position(&build.tree->node, wm->card_x, wm->card_y);
	if (wm->card_clip_set) {
		pixman_region32_t clip;
		pixman_region32_init_rect(&clip, wm->card_clip.x, wm->card_clip.y,
			wm->card_clip.width, wm->card_clip.height);
		wlr_scene_node_set_clip_region(&build.tree->node, &clip);
		pixman_region32_fini(&clip);
	}

	bool enabled = client->group->node.enabled;
	if (!enabled) {
		wlr_scene_node_set_enabled(&client->group->node, true);
	}
	wlr_scene_node_for_each_buffer(&client->scene_tree->node, add_card_part,
		&build);
	if (!enabled) {
		wlr_scene_node_set_enabled(&client->group->node, false);
	}

	if (build.empty) {
		wlr_scene_node_destroy(&build.tree->node);
		return false;
	}
	wm->card = build.tree;
	return true;
}

/* `card <id> <x> <y> <w> <h>`: the window's content at that rect, with the
 * window itself hidden — the overview's primitive. At `w`x`h` equal to the
 * window's own size the card is the window picture for picture, and it stays
 * live: every commit of the window rebuilds it at the same rect. This is what
 * makes a zoom of cards a zoom of live content. */
static void cmd_card(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 6) {
		control_reply_err(control, argv[0],
			"usage: card <id> <x> <y> <w> <h>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	int width = atoi(argv[4]);
	int height = atoi(argv[5]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0],
			"usage: card <id> <x> <y> <w> <h>");
		return;
	}

	// The window's own extent is what the card's rect scales from: `--size` on
	// the client, not the buffer, which a scaled surface makes larger
	struct wlr_surface *surface = client->toplevel->base->surface;
	int window_width = surface->current.width;
	int window_height = surface->current.height;
	if (window_width <= 0 || window_height <= 0) {
		control_reply_err(control, argv[0],
			"client %s has no size to make a card of", argv[1]);
		return;
	}

	card_clear(wm);
	wm->card_client = client->id;
	wm->card_x = atoi(argv[2]);
	wm->card_y = atoi(argv[3]);
	wm->card_width = width;
	wm->card_height = height;

	// The window is the card now; hiding the group hides its effects with it
	wlr_scene_node_set_enabled(&client->group->node, false);
	if (!card_build(wm, client)) {
		// Nothing was drawn yet, so there is no card to make
		card_clear(wm);
		control_reply_err(control, argv[0],
			"client %s has no buffer to make a card of", argv[1]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* `card_clear`: the card goes and the window comes back as it was */
static void cmd_card_clear(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: card_clear");
		return;
	}
	card_clear(wm);
	control_reply_ok(control, argv[0]);
}

/* `card_outputs`: where the card's first buffer stands, as the scene reports it
 * -- how many outputs it is on, how many times that changed, and the names now.
 * This is what a client sees as enter/leave, so it is how a clip taking the card
 * off an output is checked. */
static void cmd_card_outputs(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	struct card_track *track = &wm->card_track;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: card_outputs");
		return;
	}
	if (track->buffer == NULL) {
		control_reply_err(control, argv[0], "no card buffer to report");
		return;
	}

	control_reply(control, "card outputs=%d updates=%d names=%s\n",
		track->outputs, track->updates, track->names);
	control_reply_ok(control, argv[0]);
}

/* `card_clip <x> <y> <w> <h>` / `card_clip off`: the card, cut to that rect in
 * its own coordinates. The card's root is a tree, so the clip goes on the tree's
 * node and the whole card follows it — the snapshot cut to an output, without a
 * node per part. The compositor keeps it, because a window commit rebuilds the
 * card and the clip has to be back on the new tree. */
static void cmd_card_clip(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (wm->card == NULL) {
		control_reply_err(control, argv[0], "no card");
		return;
	}

	if (argc == 2 && strcmp(argv[1], "off") == 0) {
		wm->card_clip_set = false;
		wlr_scene_node_set_clip_region(&wm->card->node, NULL);
		control_reply_ok(control, argv[0]);
		return;
	}

	if (argc != 5 || atoi(argv[3]) <= 0 || atoi(argv[4]) <= 0) {
		control_reply_err(control, argv[0],
			"usage: card_clip <x> <y> <w> <h>|off");
		return;
	}

	struct wlr_box clip = {
		.x = atoi(argv[1]),
		.y = atoi(argv[2]),
		.width = atoi(argv[3]),
		.height = atoi(argv[4]),
	};
	wm->card_clip = clip;
	wm->card_clip_set = true;

	pixman_region32_t region;
	pixman_region32_init_rect(&region, clip.x, clip.y, clip.width,
		clip.height);
	wlr_scene_node_set_clip_region(&wm->card->node, &region);
	pixman_region32_fini(&region);
	control_reply_ok(control, argv[0]);
}

/* Answers when the client has actually mapped, not when it exists: spawn_client
 * returns on the toplevel, and a window only has pixels after its first buffer.
 * A scenario that captures straight after spawn_client would otherwise capture
 * an empty output and pass for the wrong reason. */
static void cmd_wait_mapped(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: wait_mapped <id>");
		return;
	}
	int id = atoi(argv[1]);
	struct client *client = find_client(wm, id);
	// A layer surface is not a client, but a scenario waits for it the same way
	struct layer_surface *layer_surface = client == NULL
		? find_layer_surface(wm, id) : NULL;
	if (client == NULL && layer_surface == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	if ((client != NULL && client->mapped)
			|| (layer_surface != NULL && layer_surface->mapped)) {
		control_reply_ok(control, argv[0]);
		return;
	}
	if (wm->map_wait != 0) {
		control_reply_err(control, argv[0], "another window is already waited for");
		return;
	}

	wm->map_wait = id;
	// Answered at the map, by handle_client_map()
}

/* Answers at the client's next surface commit. `signal_client` returns when the
 * signal has been sent, not when the client has redrawn itself, so a scenario
 * that wants to look at the damage of the new buffer waits for this first. */
static void cmd_wait_committed(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: wait_committed <id>");
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	if (wm->commit_wait != 0) {
		control_reply_err(control, argv[0], "another commit is already waited for");
		return;
	}

	wm->commit_wait = client->id;
	wm->commit_wait_count = client->commit_count;
	// Answered at the commit, by handle_client_commit()
}

/* The three steps of a drag, one command each, because a drag is a press, some
 * motion and a release and `pointer` is all three at one point. `super` on the
 * press puts the compositor's own drag in charge (dwl's mousebind), which is
 * what the device path reads from the keyboard's modifiers. */
/* Defined with the input below: `pointer` and the drag commands run the same
 * handlers the devices do, at a point a scenario picks. */
static void pointer_button(struct wm *wm, uint32_t time_msec, uint32_t button,
	enum wl_pointer_button_state state);
static void process_cursor_motion_at(struct wm *wm, double lx, double ly,
	uint32_t time_msec);

/* The two buttons that mean something to a scenario, by name: the numbers are
 * the kernel's (272, 273) and nobody remembers those */
static uint32_t parse_button(const char *name) {
	if (strcmp(name, "left") == 0) {
		return BTN_LEFT;
	}
	if (strcmp(name, "right") == 0) {
		return BTN_RIGHT;
	}
	return (uint32_t)atoi(name);
}

static void cmd_pointer_press(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 4 || argc > 5) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <left|right|button> [super]" , argv[0]);
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	uint32_t button = parse_button(argv[3]);
	bool super = argc == 5 && strcmp(argv[4], "super") == 0;

	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);

	bool held = wm->super_held;
	wm->super_held = super;
	pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_PRESSED);
	wm->super_held = held;
	control_reply_ok(control, argv[0]);
}

static void cmd_pointer_motion(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <x> <y>", argv[0]);
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);
	control_reply_ok(control, argv[0]);
}

static void cmd_pointer_release(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0],
			"usage: %s <left|right|button>", argv[0]);
		return;
	}
	pointer_button(wm, 0, parse_button(argv[1]),
		WL_POINTER_BUTTON_STATE_RELEASED);
	control_reply_ok(control, argv[0]);
}

/*
 * wait_popups <count>
 *
 * Answers when exactly that many popups are alive: a scenario that opens or
 * closes a menu waits for the count, not for a sleep, because the client's
 * change reaches the compositor asynchronously.
 */
static void cmd_wait_popups(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <count>", argv[0]);
		return;
	}
	int count = atoi(argv[1]);
	if (count < 0) {
		control_reply_err(control, argv[0], "a popup count cannot be negative");
		return;
	}
	if (wm->popup_wait >= 0) {
		control_reply_err(control, argv[0],
			"another popup count is already waited for");
		return;
	}

	wm->popup_wait = count;
	// Answered now if the count already matches, otherwise when a popup goes or
	// arrives (check_popup_wait())
	check_popup_wait(wm);
}

/* The window's corners separately: `corner_radii <tl> <tr> <br> <bl>`. With all
 * four equal (every real window) `set_effects radius` is enough; a scenario that
 * rotates the output needs them different, since a shape with four equal corners
 * looks the same whichever way a corner is mapped. */
static void cmd_corner_radii(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 5) {
		control_reply_err(control, argv[0], "usage: %s <tl> <tr> <br> <bl>",
			argv[0]);
		return;
	}
	for (int i = 1; i < 5; i++) {
		if (atoi(argv[i]) < 0) {
			control_reply_err(control, argv[0], "a radius cannot be negative");
			return;
		}
	}

	wm->corner_radii = corner_radii_new(atoi(argv[1]), atoi(argv[2]),
		atoi(argv[3]), atoi(argv[4]));
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_effects(client);
	}
	// A notification rounds with the same radii the windows do
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		layer_surface_apply_effects(layer_surface);
		layer_surface_update_blur(layer_surface);
	}

	control_reply_ok(control, argv[0]);
}

/* Rotates every output. The scene is not touched: the renderer maps scene
 * coordinates into the rotated buffer, and with them the corner radii. */
static bool transform_from_name(const char *name, enum wl_output_transform *out) {
	static const struct {
		const char *name;
		enum wl_output_transform transform;
	} names[] = {
		{"normal", WL_OUTPUT_TRANSFORM_NORMAL},
		{"90", WL_OUTPUT_TRANSFORM_90},
		{"180", WL_OUTPUT_TRANSFORM_180},
		{"270", WL_OUTPUT_TRANSFORM_270},
		{"flipped", WL_OUTPUT_TRANSFORM_FLIPPED},
		{"flipped-90", WL_OUTPUT_TRANSFORM_FLIPPED_90},
		{"flipped-180", WL_OUTPUT_TRANSFORM_FLIPPED_180},
		{"flipped-270", WL_OUTPUT_TRANSFORM_FLIPPED_270},
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		if (strcmp(names[i].name, name) == 0) {
			*out = names[i].transform;
			return true;
		}
	}
	return false;
}

static void cmd_output_transform(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	enum wl_output_transform transform;

	if (argc != 2) {
		control_reply_err(control, argv[0],
			"usage: output_transform <normal|90|180|270|flipped[-90|-180|-270]>");
		return;
	}
	if (!transform_from_name(argv[1], &transform)) {
		control_reply_err(control, argv[0], "no transform %s", argv[1]);
		return;
	}

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_transform(&state, transform);
		if (!wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_output_state_finish(&state);
			control_reply_err(control, argv[0], "%s: the transform was rejected",
				output->wlr_output->name);
			return;
		}
		wlr_output_state_finish(&state);

		// The next frame is drawn from scratch: the transform changes every
		// coordinate in the buffer, so nothing of the last one survives
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
			output->wlr_output->height);
		wlr_scene_output_damage(output->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	control_reply_ok(control, argv[0]);
}

static void mark_blur_caches_dirty(struct wm *wm);

/* The device pixels one logical unit of the output is worth. Everything this
 * compositor is configured with — a window's size, a corner radius, a blur
 * region — is in logical coordinates, and the capture is made of device pixels,
 * so this is what a scenario sets to make the two differ. Fractional on purpose:
 * 1.5 is the scale a high-density screen asks for, and it is where a truncation
 * shows as a corner that is a pixel short. */
static void cmd_output_scale(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: output_scale <scale>");
		return;
	}
	char *end = NULL;
	double scale = strtod(argv[1], &end);
	if (end == argv[1] || *end != '\0' || scale < 0.5 || scale > 4.0) {
		control_reply_err(control, argv[0], "%s is not a scale between 0.5 and 4",
			argv[1]);
		return;
	}

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		struct wlr_output_state state;
		wlr_output_state_init(&state);
		wlr_output_state_set_scale(&state, scale);
		if (!wlr_output_commit_state(output->wlr_output, &state)) {
			wlr_output_state_finish(&state);
			control_reply_err(control, argv[0], "%s: the scale was rejected",
				output->wlr_output->name);
			return;
		}
		wlr_output_state_finish(&state);

		// Every logical coordinate lands on a different device pixel now
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, output->wlr_output->width,
			output->wlr_output->height);
		wlr_scene_output_damage(output->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	// The clients that asked get told, the way a real compositor tells them: the
	// preferred scale is the output's, and the client picks its buffer scale
	// from it (test-toplevel's --fractional-scale)
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		wlr_fractional_scale_v1_notify_scale(
			client->toplevel->base->surface, scale);
	}
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		wlr_fractional_scale_v1_notify_scale(
			layer_surface->layer_surface->surface, scale);
	}

	// The cached backdrop is a texture of a size it no longer has
	mark_blur_caches_dirty(wm);

	control_reply_ok(control, argv[0]);
}

/* The cached backdrop is a picture of what is below it, so anything that changes
 * what is below has to say so: dwl marks its `blur_layer` dirty from the same
 * places (`mark_optimized_blur_dirty()`), and a cache nobody invalidates keeps
 * showing a wallpaper that is gone.
 */
static void mark_blur_caches_dirty(struct wm *wm) {
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->blur_cache != NULL) {
			wlr_scene_optimized_blur_mark_dirty(output->blur_cache);
		}
	}
}

/* Parses a #RRGGBB (the # is optional) into XRGB8888. */
static bool parse_rgb(const char *text, uint32_t *out) {
	const char *digits = text[0] == '#' ? text + 1 : text;
	char *end = NULL;
	unsigned long value = strtoul(digits, &end, 16);
	if (*digits == '\0' || (end != NULL && *end != '\0') || value > 0xffffff) {
		return false;
	}
	*out = (uint32_t)value;
	return true;
}

/*
 * set_wallpaper solid <RRGGBB>
 * set_wallpaper checker <cell> <RRGGBB> <RRGGBB>
 *
 * Replaces the backdrop of every output. A blur of a uniform colour is a uniform
 * colour: a scenario that wants to see whether the blur sampled what is behind a
 * window needs a pattern, and the 16 px checker is dwl's test wallpaper.
 *
 * The old node is destroyed instead of being redrawn into: the scene then
 * damages what it covered, and the blur sees the change as it sees any other
 * backdrop change — a cached blur that does not refresh here is the finding, not
 * something to paper over by invalidating the cache from the command.
 */
static void cmd_set_wallpaper(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;
	struct wallpaper wallpaper;

	if (argc == 3 && strcmp(argv[1], "solid") == 0) {
		if (!parse_rgb(argv[2], &wallpaper.a)) {
			control_reply_err(control, argv[0], "%s is not #RRGGBB", argv[2]);
			return;
		}
		wallpaper.cell = 0;
		wallpaper.b = wallpaper.a;
	} else if (argc == 5 && strcmp(argv[1], "checker") == 0) {
		wallpaper.cell = atoi(argv[2]);
		if (wallpaper.cell <= 0) {
			control_reply_err(control, argv[0], "the cell must be positive");
			return;
		}
		if (!parse_rgb(argv[3], &wallpaper.a)
				|| !parse_rgb(argv[4], &wallpaper.b)) {
			control_reply_err(control, argv[0], "the colours must be #RRGGBB");
			return;
		}
	} else {
		control_reply_err(control, argv[0],
			"usage: %s solid <RRGGBB> | %s checker <cell> <RRGGBB> <RRGGBB>",
			argv[0], argv[0]);
		return;
	}

	wm->wallpaper = wallpaper;
	wm->wallpaper_set = true;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background != NULL) {
			wlr_scene_node_destroy(&output->background->node);
			output->background = NULL;
		}
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		if (output->background_tree == NULL) {
			continue;
		}
		output->background = wallpaper_create(wm, output->background_tree, &box);
		if (output->background == NULL) {
			control_reply_err(control, argv[0], "%s: the wallpaper was rejected",
				output->wlr_output->name);
			return;
		}
	}
	mark_blur_caches_dirty(wm);

	control_reply_ok(control, argv[0]);
}

/*
 * kill_wallpaper
 *
 * Removes the backdrop without replacing it, which is what a scenario needs to
 * test a blur cache: the screen goes black, and a cache that kept the old
 * wallpaper is a picture of a screen that no longer exists. dwl has the same
 * command for the same reason — its wallpaper is a layer-shell client that can
 * die, and a cached blur kept its colours.
 */
static void cmd_kill_wallpaper(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}

	wm->wallpaper_set = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->background != NULL) {
			wlr_scene_node_destroy(&output->background->node);
			output->background = NULL;
		}
	}
	mark_blur_caches_dirty(wm);

	control_reply_ok(control, argv[0]);
}

/*
 * perf_start
 * perf_frame <x> <y> <width> <height>
 * perf_stop <path>
 *
 * What one frame costs, measured rather than guessed. `perf_frame` damages the
 * given rectangle, schedules a frame and answers at its commit; the render time
 * of that frame is the one the renderer reports, GPU included, and it is read on
 * the frame after it. `perf_start` begins recording, `perf_stop` writes the
 * samples (nanoseconds, one per line) and answers with how many there are.
 *
 * The same three commands as dwl's control channel, because a number is only
 * comparable with another when the thing being timed is the same: a scenario
 * here and a scenario there measure the renderer, not their own harness.
 */
static void cmd_perf_start(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 1) {
		control_reply_err(control, argv[0], "usage: %s", argv[0]);
		return;
	}

	// The timers of the previous workload may still be in flight: wait for them
	// and throw their readings away, so the first sample is the first frame of
	// this workload
	wm->perf_sampling = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		for (int i = 0; i < PERF_TIMERS; i++) {
			perf_timer_release(wm, &output->perf_timers[i]);
		}
		output->perf_next = 0;
	}

	wm->perf_sample_count = 0;
	wm->perf_sampling = true;

	control_reply_ok(control, argv[0]);
}

static void cmd_perf_frame(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 5) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <width> <height>", argv[0]);
		return;
	}
	if (wm->perf_pending) {
		control_reply_err(control, argv[0], "a frame is already pending");
		return;
	}
	if (wl_list_empty(&wm->outputs)) {
		control_reply_err(control, argv[0], "no output");
		return;
	}

	int x = atoi(argv[1]);
	int y = atoi(argv[2]);
	int width = atoi(argv[3]);
	int height = atoi(argv[4]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "the rectangle has to have an area");
		return;
	}

	struct output *output = wl_container_of(wm->outputs.next, output, link);
	pixman_region32_t damage;
	pixman_region32_init_rect(&damage, x, y, width, height);
	wlr_scene_output_damage(output->scene_output, &damage);
	pixman_region32_fini(&damage);

	wm->perf_output = output->wlr_output;
	wm->perf_pending = true;
	// Answered at the commit of the frame, by handle_output_commit()
	wlr_output_schedule_frame(output->wlr_output);
}

static void cmd_perf_stop(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <path>", argv[0]);
		return;
	}

	// The last few frames are still on the GPU: their readings are the last
	// samples of the workload, so they are waited for here rather than lost
	wm->perf_sampling = false;
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		for (int i = 0; i < PERF_TIMERS; i++) {
			perf_timer_release(wm, &output->perf_timers[i]);
		}
	}

	FILE *file = fopen(argv[1], "w");
	if (file == NULL) {
		control_reply_err(control, argv[0], "%s: %s", argv[1], strerror(errno));
		return;
	}
	for (int i = 0; i < wm->perf_sample_count; i++) {
		fprintf(file, "%" PRId64 "\n", wm->perf_samples[i]);
	}
	fclose(file);

	control_reply(control, "%s: %d samples\n", argv[0], wm->perf_sample_count);
	control_reply_ok(control, argv[0]);
}

/*
 * blur_cache <0|1>
 *
 * Makes every window's blur sample the cached blurred backdrop instead of
 * re-blurring the scene behind it every frame: the compositor keeps one
 * `wlr_scene_optimized_blur` per output, above the wallpaper and below every
 * window, exactly as dwl keeps a `blur_layer` per monitor and gives a tiled
 * window's blur the bottom layer only. With 0 the node is destroyed, so a
 * scenario that turns the cache off gets the path the other scenarios use.
 *
 * `should_only_blur_bottom_layer` is what asks the renderer for the cached
 * image; the cache is a picture of what is below it, so `set_wallpaper` and
 * `kill_wallpaper` mark it dirty.
 */
static void cmd_blur_cache(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2 || (strcmp(argv[1], "0") != 0 && strcmp(argv[1], "1") != 0)) {
		control_reply_err(control, argv[0], "usage: %s <0|1>", argv[0]);
		return;
	}
	bool enable = strcmp(argv[1], "1") == 0;
	if (enable == wm->blur_cache) {
		control_reply_ok(control, argv[0]);
		return;
	}
	wm->blur_cache = enable;

	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (!enable) {
			if (output->blur_cache != NULL) {
				wlr_scene_node_destroy(&output->blur_cache->node);
				output->blur_cache = NULL;
			}
			continue;
		}

		if (output->blur_cache != NULL) {
			continue;
		}
		struct wlr_box box;
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
		output->blur_cache = wlr_scene_optimized_blur_create(&wm->scene->tree,
			box.width, box.height);
		if (output->blur_cache == NULL) {
			control_reply_err(control, argv[0], "%s: no cached backdrop",
				output->wlr_output->name);
			return;
		}
		wlr_scene_node_set_position(&output->blur_cache->node, box.x, box.y);
	}

	// The cache is created last, so it lands above the windows that already
	// exist: raising them in list order puts it back where it belongs (above
	// the wallpaper, below every window) without disturbing their order
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (enable) {
			wlr_scene_node_raise_to_top(&client->group->node);
		}
		if (client->blur != NULL) {
			wlr_scene_blur_set_should_only_blur_bottom_layer(client->blur,
				enable);
		}
	}
	if (wm->blur_rect != NULL) {
		wlr_scene_blur_set_should_only_blur_bottom_layer(wm->blur_rect,
			enable);
	}
	// A popup's blur samples the cache the same way a window's does
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		if (watch->blur != NULL) {
			wlr_scene_blur_set_should_only_blur_bottom_layer(watch->blur,
				enable);
		}
	}

	control_reply_ok(control, argv[0]);
}

/*
 * border <px>
 *
 * How wide the opaque ring around a window is, in pixels; 0 draws none. The
 * ring is redrawn from scratch for every window, so a scenario can change it
 * at any time. It exists because the ring is the simplest node an opaque node
 * above a blur cache can put in the way: the wider it is, the more of the
 * backdrop the cache's fill cannot find in the buffer.
 */
static void cmd_border(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <px>", argv[0]);
		return;
	}
	int width = atoi(argv[1]);
	if (width < 0) {
		control_reply_err(control, argv[0], "a border cannot be negative");
		return;
	}

	wm->border_width = width;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_effects(client);
	}

	control_reply_ok(control, argv[0]);
}

/*
 * blur_rect <x> <y> <w> <h>
 * blur_rect off
 *
 * A blur node with nothing drawn over it. Every other blur here belongs to a
 * window, a popup or a layer surface, and the surface is then composited over
 * it — and that composition is where the two renderers legitimately disagree
 * (docs/design-decisions/renderer-divergences.md, row 4), so a comparison of
 * the blur itself needs a node nothing covers. The blur parameters come from
 * `set_effects`, as they do for every other node.
 */
static void cmd_blur_rect(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (wm->blur_rect != NULL) {
		wlr_scene_node_destroy(&wm->blur_rect->node);
		wm->blur_rect = NULL;
	}
	if (argc == 2 && strcmp(argv[1], "off") == 0) {
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 5) {
		control_reply_err(control, argv[0],
			"usage: %s <x> <y> <w> <h> | off", argv[0]);
		return;
	}

	int width = atoi(argv[3]), height = atoi(argv[4]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "%s: an empty rect", argv[0]);
		return;
	}
	// Created last, so it lands above the wallpaper and above the windows that
	// exist: it is the topmost thing in the scene on purpose
	wm->blur_rect = wlr_scene_blur_create(&wm->scene->tree, width, height);
	if (wm->blur_rect == NULL) {
		control_reply_err(control, argv[0], "%s: no blur node", argv[0]);
		return;
	}
	wlr_scene_node_set_position(&wm->blur_rect->node, atoi(argv[1]),
		atoi(argv[2]));
	wlr_scene_blur_set_should_only_blur_bottom_layer(wm->blur_rect,
		wm->blur_cache);

	control_reply_ok(control, argv[0]);
}

/*
 * frame_stats [output]
 *
 * What the renderer counted for this output: the effect draws it had to skip
 * and, the one a scenario asserts on, `fx_bytes` — the bytes of effect images
 * it still holds. The images go back after a run of frames in which no effect
 * asked for them (FX_RELEASE_AFTER_DISABLED_FRAMES), so a scenario that turns
 * every effect off and then renders that many frames sees this number reach 0:
 * that is the "no cost when the effects are off" half of the guarantee, the
 * pixels being the other half.
 */
static void cmd_frame_stats(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc > 2) {
		control_reply_err(control, argv[0], "usage: %s [output]", argv[0]);
		return;
	}
	struct output *match = NULL;
	wl_list_for_each(match, &wm->outputs, link) {
		if (argc == 1 || strcmp(match->wlr_output->name, argv[1]) == 0) {
			break;
		}
		match = NULL;
	}
	if (match == NULL) {
		control_reply_err(control, argv[0], "no output %s",
			argc == 1 ? "" : argv[1]);
		return;
	}

	struct wlr_frame_stats *stats = wlr_output_frame_stats(match->wlr_output);
	if (stats == NULL) {
		control_reply_err(control, argv[0], "no statistics for %s",
			match->wlr_output->name);
		return;
	}

	// The effect nodes this compositor is holding. `fx_bytes` says whether the
	// renderer still keeps images for them, which is a different question: a
	// node left in the tree draws nothing and holds no image at 0 passes, but
	// it is an entry of the render list all the same, and the render list is
	// what scanout is decided from. `set_effects` has to leave none behind.
	int effect_nodes = 0;
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		effect_nodes += (client->blur != NULL) + (client->shadow != NULL);
	}
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		effect_nodes += watch->blur != NULL;
	}
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		effect_nodes += layer_surface->blur != NULL;
	}
	effect_nodes += wm->blur_rect != NULL;

	control_reply(control, "fx_bytes %zu\neffect_nodes %d\nblur_zero_radius %"
		PRIu64 "\nblur_no_blend %" PRIu64 "\nshadow_no_node %" PRIu64
		"\ncorner_no_round %" PRIu64 "\n",
		stats->fx_bytes, effect_nodes, stats->blur_zero_radius,
		stats->blur_no_blend, stats->shadow_no_node, stats->corner_no_round);
	control_reply_ok(control, argv[0]);
}

/* Gives the focus to a client: its border turns blue, it goes to the top of the
 * stack, and every other border turns grey. 0 drops the focus entirely. */
static void cmd_focus(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: focus <id>");
		return;
	}
	int id = atoi(argv[1]);
	if (id != 0 && find_client(wm, id) == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}

	wm_set_focus(wm, id);
	control_reply_ok(control, argv[0]);
}

/* Another headless output, placed by the layout next to the ones there already.
 * Each one has its own scene output, its own damage and its own commit, so a
 * scenario can capture them apart from each other. */
static void cmd_add_output(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: add_output <width> <height>");
		return;
	}
	int width = atoi(argv[1]);
	int height = atoi(argv[2]);
	if (width <= 0 || height <= 0) {
		control_reply_err(control, argv[0], "the size must be positive");
		return;
	}

	// Only the headless backend can add an output while it is running, and that
	// is the only backend this compositor ever creates
	struct wlr_output *output = wlr_headless_add_output(wm->backend, width,
		height);
	if (output == NULL) {
		control_reply_err(control, argv[0], "the backend refused the output");
		return;
	}

	control_reply(control, "output %s\n", output->name);
	control_reply_ok(control, argv[0]);
}

/*
 * dump_framebuffer <output|-> <path>   (also reachable as `dump`)
 *
 * Renders one complete frame and writes it as PPM. `-` is the first output, so
 * a scenario that does not care about the name does not have to learn it.
 *
 * `dump_partial` is the same capture without the full damage: the frame keeps
 * what the compositor's own damage rendered since the last complete one.
 */
static void cmd_dump_common(struct control *control, int argc, char **argv,
		struct wm *wm, bool natural) {
	if (argc != 3) {
		control_reply_err(control, argv[0], "usage: %s <output|-> <path>",
			argv[0]);
		return;
	}
	if (wm->dump_pending || wm->settle_pending) {
		control_reply_err(control, argv[0], "a frame is already pending");
		return;
	}
	if (wl_list_empty(&wm->outputs)) {
		control_reply_err(control, argv[0], "no output");
		return;
	}

	struct output *match = NULL;
	if (strcmp(argv[1], "-") == 0) {
		struct output *first = wl_container_of(wm->outputs.next, first, link);
		match = first;
	} else {
		struct output *output;
		wl_list_for_each(output, &wm->outputs, link) {
			if (strcmp(output->wlr_output->name, argv[1]) == 0) {
				match = output;
				break;
			}
		}
	}
	if (match == NULL) {
		control_reply_err(control, argv[0], "no output %s", argv[1]);
		return;
	}

	if (natural) {
		// A capture that does not redraw everything: one pixel in the corner
		// makes the commit happen, and the rest of the buffer keeps what the
		// frames since the last complete render produced — the result of the
		// *natural* damage. wlroots asks the backend to repaint the union over
		// the swapchain, so the pixels of the other buffers survive too. This is
		// the only way to look at what a partial render left on screen; `dump`
		// full-damages the output and can only ever show a complete frame.
		pixman_region32_t corner;
		pixman_region32_init_rect(&corner, 0, 0, 1, 1);
		wlr_scene_output_damage(match->scene_output, &corner);
		pixman_region32_fini(&corner);
	} else {
		// The whole output, so the capture is of a complete frame and not of the
		// damage the compositor happened to have
		pixman_region32_t whole;
		pixman_region32_init_rect(&whole, 0, 0, match->wlr_output->width,
			match->wlr_output->height);
		wlr_scene_output_damage(match->scene_output, &whole);
		pixman_region32_fini(&whole);
	}

	snprintf(wm->dump_path, sizeof(wm->dump_path), "%s", argv[2]);
	snprintf(wm->dump_command, sizeof(wm->dump_command), "%s", argv[0]);
	wm->dump_pending = true;
	wm->dump_output = match->wlr_output;
	wlr_output_schedule_frame(match->wlr_output);
	// Answered at the commit, with the pixels
}

static void cmd_dump(struct control *control, int argc, char **argv, void *data) {
	cmd_dump_common(control, argc, argv, data, false);
}

/* Like `dump`, but the frame keeps the damage the compositor produced by
 * itself: a scenario compares it with the full render of the same state. */
static void cmd_dump_partial(struct control *control, int argc, char **argv,
		void *data) {
	cmd_dump_common(control, argc, argv, data, true);
}

/*
 * set_effects [blur <passes> <radius>] [shadow <sigma>] [radius <pixels>]
 *
 * No arguments reports the current values. Every value is applied to the
 * windows that exist and kept for the ones that map later, and 0 removes the
 * node rather than drawing nothing — a scenario that turns an effect off has to
 * see the upstream path, not a cheaper one.
 */
static void cmd_set_effects(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		// The values go before the OK: a reply is read up to its OK or ERR line,
		// so the sentinel has to be last
		control_reply(control, "blur %d %d\nshadow %g\nradius %d\n",
			wm->blur_passes, wm->blur_radius, (double)wm->shadow_sigma,
			wm->corner_radii.top_left);
		control_reply_ok(control, argv[0]);
		return;
	}

	for (int i = 1; i < argc; ) {
		const char *key = argv[i];
		if (strcmp(key, "blur") == 0 && i + 2 < argc) {
			wm->blur_passes = atoi(argv[i + 1]);
			wm->blur_radius = atoi(argv[i + 2]);
			i += 3;
		} else if (strcmp(key, "shadow") == 0 && i + 1 < argc) {
			wm->shadow_sigma = (float)atof(argv[i + 1]);
			i += 2;
		} else if (strcmp(key, "radius") == 0 && i + 1 < argc) {
			wm->corner_radii = corner_radii_all(atoi(argv[i + 1]));
			i += 2;
		} else {
			control_reply_err(control, argv[0],
				"usage: set_effects [blur <passes> <radius>] [shadow <sigma>] "
				"[radius <pixels>]");
			return;
		}
	}

	// The scene's parameters drive every blur node, including the ones created
	// later, so this is set once per change. The post-processing parameters are
	// the neutral ones (no noise, no gain, no contrast or saturation change) and
	// not zeros: a brightness of 0 switches the post-processing pass on and
	// multiplies the whole blur by it, which drew a black blur under every
	// window for as long as this was passed as 0.
	wlr_scene_set_blur_data(wm->scene, wm->blur_passes, wm->blur_radius, 0.0f,
		1.0f, 1.0f, 1.0f);

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		client_apply_effects(client);
	}
	// Menus follow the same rule: a popup whose parent has a blur gets one of
	// its own, and turning the blur off takes it away
	struct popup_watch *watch;
	wl_list_for_each(watch, &wm->popup_watches, link) {
		popup_apply_effects(watch);
	}
	// ...and so do the layer surfaces: a notification blurs the wallpaper
	// behind it while the blur is on, and nothing when it is off
	struct layer_surface *layer_surface;
	wl_list_for_each(layer_surface, &wm->layer_surfaces, link) {
		layer_surface_apply_effects(layer_surface);
		layer_surface_update_blur(layer_surface);
	}

	control_reply_ok(control, argv[0]);
}

/*
 * animate [<id> open|close [duration_ms]]
 *
 * Starts an animation on a mapped window — `open` fades it in from black, `close`
 * fades it out and then takes it out of the scene — over the duration (200 ms by
 * default), driven by the animation clock. Nothing is answered later: the
 * animation ends on its own, and the reply is the ACK that it started. The
 * progress comes from the clock, so a scenario that pins it lands on the frame it
 * asks for.
 *
 * With no arguments it reports what is animating right now. That is the only
 * visible difference between "the animation ended" and "the program returns the
 * frame unchanged at progress 1": a scenario that only compared captures could
 * not tell them apart.
 */
/* The open (or close) animation of one window, the program the renderer runs on
 * its group node. The command asks for it with a clock, and the WM asks for it
 * when `animations` is on and a window maps. */
static void client_start_animation(struct wm *wm, struct client *client,
		bool closing, int duration_ms) {
	client->animation_running = true;
	client->animation_closing = closing;
	client->animation_start_ms = animation_now(wm);
	client->animation_duration_ms = duration_ms;

	// One slot at a time, and the window is in the scene again: an open after a
	// close is a window that faded out and comes back, not two fades at once.
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_IN, NULL,
		NULL);
	wlr_scene_node_set_animation(&client->group->node, FX_SLOT_WINDOWS_OUT, NULL,
		NULL);
	wlr_scene_node_set_enabled(&client->group->node, true);
	client->mapped = true;

	// The slot is set now, at progress 0, so the first frame after this is the
	// start of the animation and not the window it will become.
	struct fx_animation_parameters parameters = {0};
	animation_set_slot(wm, &client->group->node, closing, &parameters);
}

static void cmd_animate(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		struct client *client;
		wl_list_for_each(client, &wm->clients, link) {
			if (client->animation_running) {
				control_reply(control, "animation %d %d %s\n", client->id,
					client->animation_duration_ms,
					client->animation_closing ? "close" : "open");
			}
		}
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 3 && argc != 4) {
		control_reply_err(control, argv[0],
			"usage: %s <id> open [duration_ms]", argv[0]);
		return;
	}
	struct client *client = find_client(wm, atoi(argv[1]));
	if (client == NULL) {
		control_reply_err(control, argv[0], "no client %s", argv[1]);
		return;
	}
	const bool closing = strcmp(argv[2], "close") == 0;
	if (!closing && strcmp(argv[2], "open") != 0) {
		control_reply_err(control, argv[0], "unknown animation: %s", argv[2]);
		return;
	}
	if (!wm->animation_supported) {
		// No pass and no built-ins: a scenario says so rather than comparing
		// frames that were never going to differ
		control_reply_err(control, argv[0],
			"the renderer has no animation pass");
		return;
	}

	int duration_ms = argc == 4 ? atoi(argv[3]) : DEFAULT_ANIMATION_MS;
	if (duration_ms <= 0) {
		control_reply_err(control, argv[0],
			"the duration has to be at least 1 ms");
		return;
	}

	if (client->animation_running) {
		control_reply_err(control, argv[0], "client %d is already animating",
			client->id);
		return;
	}

	client_start_animation(wm, client, closing, duration_ms);
	control_reply_ok(control, argv[0]);
}

/*
 * animation_clock <ms|now>
 *
 * Pins the clock the animations read, or goes back to the monotonic one with
 * `now`. A pinned clock is what makes an animation testable: the same frame twice
 * has the same progress, instead of the capture depending on how long the last
 * command took. Pin it before `animate`, or the animation starts in the future
 * and waits at 0.
 */
static void cmd_animation_clock(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <ms|now>", argv[0]);
		return;
	}
	if (strcmp(argv[1], "now") == 0) {
		wm->animation_clock_pinned = false;
	} else {
		wm->animation_clock_pinned = true;
		wm->animation_clock_ms = atoll(argv[1]);
	}
	control_reply_ok(control, argv[0]);
}

/* What the compositor thinks its outputs are. A scenario needs the size, and a
 * smoke test needs to see that the scene has an output at all. */
static void cmd_outputs(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	struct output *output;

	wl_list_for_each(output, &wm->outputs, link) {
		control_reply(control, "output %s %dx%d %s\n", output->wlr_output->name,
			output->wlr_output->width, output->wlr_output->height,
			output->wlr_output->enabled ? "enabled" : "disabled");
	}
	control_reply_ok(control, argv[0]);
}

static void cmd_quit(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;
	control_reply_ok(control, argv[0]);
	// The reply is flushed before the loop stops, so the harness sees the ACK
	wl_display_terminate(wm->display);
}

/* --- input (`--wm`) ------------------------------------------------------ */

/* One keyboard of the session. A compositor can have more than one, and the seat
 * has to be told which of them is typing, so they are kept in a list rather than
 * assumed to be one. */
struct keyboard {
	struct wm *wm;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
	struct wl_list link; // wm.keyboards
};

/* The keys are delivered by the seat to the surface that has the focus, so the
 * focus moving means telling the seat where it went (and with which keyboard
 * state, or a client receives the keys and not the modifiers). */
static void seat_set_focus_keyboard(struct wm *wm, struct client *client) {
	if (client == NULL) {
		wlr_seat_keyboard_notify_clear_focus(wm->seat);
		return;
	}
	struct wlr_keyboard *keyboard = wlr_seat_get_keyboard(wm->seat);
	if (keyboard == NULL) {
		return;
	}
	wlr_seat_keyboard_notify_enter(wm->seat,
		client->toplevel->base->surface, keyboard->keycodes,
		keyboard->num_keycodes, &keyboard->modifiers);
}

/* The topmost window under a point in layout coordinates, and the surface inside
 * it: a popup or a subsurface belongs to its window and gets the pointer events.
 * The scene decides the order — the focused window was raised — so the node under
 * the cursor names the group the window lives in, and the group names the client.
 * The surface comes back NULL over a decoration (a border or a shadow), which is
 * still a window to click on. */
static struct client *client_at(struct wm *wm, double lx, double ly,
		struct wlr_surface **surface, double *sx, double *sy) {
	struct wlr_scene_node *node = wlr_scene_node_at(&wm->scene->tree.node,
		lx, ly, NULL, NULL);
	if (node == NULL) {
		return NULL;
	}
	while (node->parent != NULL && node->parent != &wm->scene->tree) {
		node = &node->parent->node;
	}

	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		if (&client->group->node != node) {
			continue;
		}
		int gx, gy;
		if (!wlr_scene_node_coords(&client->group->node, &gx, &gy)) {
			return NULL;
		}
		// The group starts at the window's box, and the surface inside it may
		// start somewhere else: the scene puts a client's surface tree at
		// (-geometry.x, -geometry.y) so that the box is the window's frame. The
		// point has to come back to the surface's own coordinates, or a client
		// that draws its title bar above its buffer gets every pointer event a
		// title bar too low — and a click at the bottom lands outside it
		struct wlr_box box = client_box(client);
		*surface = wlr_xdg_surface_surface_at(client->toplevel->base,
			lx - gx + box.x, ly - gy + box.y, sx, sy);
		return client;
	}
	return NULL;
}

/* The pointer at a point in layout coordinates: the window under it, the focus
 * the seat has while it is there, and the surface it is over. The devices call
 * it with the cursor's position, `pointer` with a scenario's. */
/* Defined with the button handler: a drag is the pointer moving, not a window
 * moving by itself. */
static void drag_motion(struct wm *wm, double lx, double ly);

static void process_cursor_motion_at(struct wm *wm, double lx, double ly,
		uint32_t time_msec) {
	wm->pointer_x = lx;
	wm->pointer_y = ly;
	if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
		drag_motion(wm, lx, ly);
		return;
	}
	double sx = 0, sy = 0;
	struct wlr_surface *surface = NULL;
	struct client *client = client_at(wm, lx, ly, &surface, &sx, &sy);
	wm->pointer_client = client != NULL ? client->id : 0;
	wm->pointer_on_surface = surface != NULL;

	if (surface == NULL) {
		wlr_seat_pointer_clear_focus(wm->seat);
		return;
	}
	wlr_seat_pointer_notify_enter(wm->seat, surface, sx, sy);
	// A motion without an enter is a position update for a surface the pointer is
	// already over, which is what keeps hover effects alive
	wlr_seat_pointer_notify_motion(wm->seat, time_msec, sx, sy);
}

static void process_cursor_motion(struct wm *wm, uint32_t time_msec) {
	process_cursor_motion_at(wm, wm->cursor->x, wm->cursor->y, time_msec);
}

/* A button press or release from any source. The one rule here is click to
 * focus: the press goes to the window under the pointer and that window takes
 * the focus, its own decoration included. */
/* The window under the pointer, with the geometry the drag needs: where its
 * group is and how big its buffer is. The border is the WM's, and a window with
 * only that (a server-side decorated one) is grabbed by its frame like any
 * other. */
static struct client *grabbable_at(struct wm *wm, double lx, double ly,
		struct wlr_box *geo) {
	struct wlr_surface *surface = NULL;
	double sx = 0, sy = 0;
	struct client *client = client_at(wm, lx, ly, &surface, &sx, &sy);
	if (client == NULL || !client->mapped) {
		return NULL;
	}
	wlr_scene_node_coords(&client->group->node, &geo->x, &geo->y);
	geo->width = client->toplevel->base->surface->current.width;
	geo->height = client->toplevel->base->surface->current.height;
	return client;
}

/* dwl's moveresize(): Super and the left button drags the window, Super and the
 * right one resizes it. The window leaves the layout on the first press, as
 * dwl's setfloating() does, or the next arrange would put it back. */
static void begin_drag(struct wm *wm, enum cursor_mode mode, uint32_t button) {
	struct wlr_box geo;
	struct client *client = grabbable_at(wm, wm->pointer_x, wm->pointer_y,
		&geo);
	if (client == NULL || geo.width <= 0 || geo.height <= 0) {
		return;
	}
	client->floating = true;
	wm->grabbed = client;
	wm->grab_geo = geo;
	wm->grab_x = (int)wm->pointer_x;
	wm->grab_y = (int)wm->pointer_y;
	wm->cursor_mode = mode;
	if (mode == CURSOR_RESIZE) {
		// The edges the grab is near move, the opposite ones stay where they
		// are: grabbing the left half drags the left edge
		wm->grab_left = wm->grab_x < geo.x + geo.width / 2;
		wm->grab_top = wm->grab_y < geo.y + geo.height / 2;
	}
	wlr_log(WLR_DEBUG, "umbrella: client %d %s from %d,%d (%u)", client->id,
		mode == CURSOR_MOVE ? "moving" : "resizing", wm->grab_x, wm->grab_y,
		button);
}

/* A button press or release from any source. The one rule here is click to
 * focus: the press goes to the window under the pointer and that window takes
 * the focus, its own decoration included — unless Super is held, which is the
 * compositor's own drag and not the client's press. */
static void pointer_button(struct wm *wm, uint32_t time_msec, uint32_t button,
		enum wl_pointer_button_state state) {
	wlr_log(WLR_DEBUG, "umbrella: button %u %s at %.0f,%.0f over client %d",
		button, state == WL_POINTER_BUTTON_STATE_PRESSED ? "down" : "up",
		wm->pointer_x, wm->pointer_y, wm->pointer_client);
	if (state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (wm->cursor_mode != CURSOR_PASSTHROUGH) {
			wm->cursor_mode = CURSOR_PASSTHROUGH;
			wm->grabbed = NULL;
			return;
		}
	} else if (wm->super_held) {
		if (button == BTN_LEFT) {
			begin_drag(wm, CURSOR_MOVE, button);
			return;
		} else if (button == BTN_RIGHT) {
			begin_drag(wm, CURSOR_RESIZE, button);
			return;
		}
	}
	if (state == WL_POINTER_BUTTON_STATE_PRESSED && wm->pointer_client != 0) {
		wm_set_focus(wm, wm->pointer_client);
	}
	wlr_seat_pointer_notify_button(wm->seat, time_msec, button, state);
}

/* The pointer moved, and a drag is on: the window follows it. A move puts the
 * group where the pointer is minus the distance the grab started at; a resize
 * changes the buffer by how far the pointer travelled, and moves the window's
 * origin when the edge that was grabbed is the left or the top one. */
static void drag_motion(struct wm *wm, double lx, double ly) {
	struct client *client = wm->grabbed;
	if (client == NULL || client->group == NULL) {
		wm->cursor_mode = CURSOR_PASSTHROUGH;
		return;
	}
	int dx = (int)lx - wm->grab_x;
	int dy = (int)ly - wm->grab_y;

	if (wm->cursor_mode == CURSOR_MOVE) {
		wlr_scene_node_set_position(&client->group->node,
			wm->grab_geo.x + dx, wm->grab_geo.y + dy);
		return;
	}

	int width = wm->grab_geo.width + (wm->grab_left ? -dx : dx);
	int height = wm->grab_geo.height + (wm->grab_top ? -dy : dy);
	if (width < 1) {
		width = 1;
	}
	if (height < 1) {
		height = 1;
	}
	wlr_xdg_toplevel_set_size(client->toplevel, width, height);
	wlr_scene_node_set_position(&client->group->node,
		wm->grab_geo.x + (wm->grab_left ? dx : 0),
		wm->grab_geo.y + (wm->grab_top ? dy : 0));
}

static void handle_cursor_motion(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion);
	struct wlr_pointer_motion_event *event = data;
	wlr_cursor_move(wm->cursor, &event->pointer->base, event->delta_x,
		event->delta_y);
	process_cursor_motion(wm, event->time_msec);
}

static void handle_cursor_motion_absolute(struct wl_listener *listener,
		void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *event = data;
	wlr_cursor_warp_absolute(wm->cursor, &event->pointer->base, event->x,
		event->y);
	process_cursor_motion(wm, event->time_msec);
}

static void handle_cursor_button(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_button);
	struct wlr_pointer_button_event *event = data;
	pointer_button(wm, event->time_msec, event->button, event->state);
}

static void handle_cursor_axis(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_axis);
	struct wlr_pointer_axis_event *event = data;
	wlr_seat_pointer_notify_axis(wm->seat, event->time_msec,
		event->orientation, event->delta, event->delta_discrete,
		event->source, event->relative_direction);
}

static void handle_cursor_frame(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, cursor_frame);
	wlr_seat_pointer_notify_frame(wm->seat);
}

/* Swap with the window used before this one — alt+tab's one press. The head of
 * the focus order is the window in front, so the second entry is the one the
 * user came from, and pressing the key again goes back: the order is walked, not
 * cycled through, because a walk over every window needs the key's release and
 * this compositor's keybinding layer does not see it yet. */
/* Super+<n>: show that workspace. The windows of the one on screen stop being
 * drawn, the ones of the new one start, and the focus goes to the window there
 * that was used most recently — or to nobody on an empty workspace. */
static void workspace_switch(struct wm *wm, int index) {
	if (index < 1 || index > WORKSPACES || index == wm->workspace) {
		return;
	}
	struct client *client;
	wl_list_for_each(client, &wm->clients, link) {
		wlr_scene_node_set_enabled(&client->group->node,
			client->mapped && client->workspace == index);
	}
	wm->workspace = index;
	wm_set_focus(wm, workspace_top(wm));
	// The windows that just came on screen are laid out now: the others' boxes
	// say nothing about theirs
	arrange(wm);
}

/* Super+Shift+<n>: send the focused window there. It leaves this workspace
 * entirely, so if it had the focus, the focus stays here with what is left. */
static void workspace_move(struct wm *wm, struct client *client, int index) {
	if (client == NULL || index < 1 || index > WORKSPACES
			|| index == client->workspace) {
		return;
	}
	bool was_focused = wm->focused == client->id;
	client->workspace = index;
	if (index != wm->workspace) {
		wlr_scene_node_set_enabled(&client->group->node, false);
	}
	if (was_focused) {
		wm_set_focus(wm, workspace_top(wm));
	}
	arrange(wm);
}

static void focus_last(struct wm *wm) {
	// The window used before this one, among the ones that are on screen: a
	// workspace's windows swap with each other and never with a hidden one
	struct client *client;
	wl_list_for_each(client, &wm->focus_order, focus_link) {
		if (client->id != wm->focused && client_visible(wm, client)) {
			wm_set_focus(wm, client->id);
			return;
		}
	}
}

/* Super, as on every other compositor of this family: the keys shadowed here are
 * not sent to the client, and everything else is. */
static bool handle_keybinding(struct wm *wm, xkb_keysym_t sym, bool shift) {
	if (sym >= XKB_KEY_1 && sym <= XKB_KEY_9) {
		int index = (int)(sym - XKB_KEY_1) + 1;
		if (shift) {
			// The focused window, which is the one the WM acts on everywhere else
			workspace_move(wm, find_client(wm, wm->focused), index);
		} else {
			workspace_switch(wm, index);
		}
		return true;
	}
	switch (sym) {
	case XKB_KEY_Escape:
		wl_display_terminate(wm->display);
		return true;
	case XKB_KEY_q: {
		struct client *client = find_client(wm, wm->focused);
		if (client != NULL) {
			wlr_xdg_toplevel_send_close(client->toplevel);
		}
		return true;
	}
	case XKB_KEY_Tab:
		focus_last(wm);
		return true;
	case XKB_KEY_f:
		toggle_floating(wm);
		return true;
	}
	return false;
}

/* key <name>: one of the keys this WM binds, run through the handler the
 * keyboard runs. A scenario has no keyboard — the fixture has no input at all —
 * and a keybinding is a step like any other: it can be called and its effect
 * asserted on. The names are the WM's own bindings, not every keysym. */
static void cmd_key(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: key <name>");
		return;
	}
	// `shift+2` is Super+Shift+2, and a digit is a workspace, as on the keyboard
	bool shift = false;
	const char *name = argv[1];
	if (strncmp(name, "shift+", 6) == 0) {
		shift = true;
		name += 6;
	}
	xkb_keysym_t sym = 0;
	if (name[0] >= '1' && name[0] <= '9' && name[1] == '\0') {
		sym = XKB_KEY_1 + (name[0] - '1');
	} else {
		static const struct {
			const char *name;
			xkb_keysym_t sym;
		} keys[] = {
			{ "tab", XKB_KEY_Tab },
			{ "escape", XKB_KEY_Escape },
			{ "q", XKB_KEY_q },
			{ "f", XKB_KEY_f },
		};
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			if (strcmp(name, keys[i].name) == 0) {
				sym = keys[i].sym;
			}
		}
	}
	if (sym == 0) {
		control_reply_err(control, argv[0], "unknown key %s", argv[1]);
		return;
	}
	if (!handle_keybinding(wm, sym, shift)) {
		control_reply_err(control, argv[0], "%s is not handled", argv[1]);
		return;
	}
	if (wm->arrange_pending > 0) {
		// A keybinding that changes the layout (a window sent to another
		// workspace, one less in this one) is answered like `layout`: when the
		// windows are the size it just asked for, not before
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

static void handle_keyboard_modifiers(struct wl_listener *listener,
		void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, modifiers);
	// The mouse bindings are gated on it, and the pointer's device path runs
	// through the same press handler a scenario drives
	keyboard->wm->super_held =
		(keyboard->wlr_keyboard->modifiers.depressed & WLR_MODIFIER_LOGO) != 0;
	keyboard->wm->shift_held =
		(keyboard->wlr_keyboard->modifiers.depressed & WLR_MODIFIER_SHIFT) != 0;
	wlr_seat_set_keyboard(keyboard->wm->seat, keyboard->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(keyboard->wm->seat,
		&keyboard->wlr_keyboard->modifiers);
}

static void handle_keyboard_key(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, key);
	struct wm *wm = keyboard->wm;
	struct wlr_keyboard_key_event *event = data;
	struct wlr_keyboard *wlr_keyboard = keyboard->wlr_keyboard;

	wlr_log(WLR_DEBUG, "umbrella: key %u %s", event->keycode,
		event->state == WL_KEYBOARD_KEY_STATE_PRESSED ? "down" : "up");

	// xkb wants the evdev keycode, and the protocol carries it offset by eight
	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms = NULL;
	int nsyms = xkb_state_key_get_syms(wlr_keyboard->xkb_state, keycode, &syms);

	bool handled = false;
	if (event->state == WL_KEYBOARD_KEY_STATE_PRESSED &&
			(wlr_keyboard_get_modifiers(wlr_keyboard) & WLR_MODIFIER_LOGO)) {
		for (int i = 0; i < nsyms; i++) {
			handled = handle_keybinding(wm, syms[i], wm->shift_held) || handled;
		}
	}
	if (!handled) {
		wlr_seat_set_keyboard(wm->seat, wlr_keyboard);
		wlr_seat_keyboard_notify_key(wm->seat, event->time_msec,
			event->keycode, event->state);
	}
}

static void handle_keyboard_destroy(struct wl_listener *listener, void *data) {
	struct keyboard *keyboard = wl_container_of(listener, keyboard, destroy);
	wl_list_remove(&keyboard->modifiers.link);
	wl_list_remove(&keyboard->key.link);
	wl_list_remove(&keyboard->destroy.link);
	wl_list_remove(&keyboard->link);
	free(keyboard);
}

static void keyboard_create(struct wm *wm, struct wlr_input_device *device) {
	struct wlr_keyboard *wlr_keyboard = wlr_keyboard_from_input_device(device);
	struct keyboard *keyboard = calloc(1, sizeof(*keyboard));
	if (keyboard == NULL) {
		return;
	}

	struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct xkb_keymap *keymap = context != NULL
		? xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS)
		: NULL;
	if (keymap == NULL) {
		wlr_log(WLR_ERROR, "umbrella: no keymap for the keyboard");
		xkb_context_unref(context);
		free(keyboard);
		return;
	}
	wlr_keyboard_set_keymap(wlr_keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);
	wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);

	keyboard->wm = wm;
	keyboard->wlr_keyboard = wlr_keyboard;
	keyboard->modifiers.notify = handle_keyboard_modifiers;
	wl_signal_add(&wlr_keyboard->events.modifiers, &keyboard->modifiers);
	keyboard->key.notify = handle_keyboard_key;
	wl_signal_add(&wlr_keyboard->events.key, &keyboard->key);
	keyboard->destroy.notify = handle_keyboard_destroy;
	wl_signal_add(&device->events.destroy, &keyboard->destroy);
	wl_list_insert(&wm->keyboards, &keyboard->link);

	wlr_seat_set_keyboard(wm->seat, wlr_keyboard);
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct wm *wm = wl_container_of(listener, wm, new_input);
	struct wlr_input_device *device = data;

	wlr_log(WLR_DEBUG, "umbrella: input device %s", device->name);

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		keyboard_create(wm, device);
		// A keyboard that arrives after a window has the focus is the one that
		// will type into it, so the seat is told where the focus is again
		seat_set_focus_keyboard(wm, find_client(wm, wm->focused));
		break;
	case WLR_INPUT_DEVICE_POINTER:
	case WLR_INPUT_DEVICE_TOUCH:
	case WLR_INPUT_DEVICE_TABLET:
		wlr_cursor_attach_input_device(wm->cursor, device);
		break;
	default:
		break;
	}

	uint32_t capabilities = WL_SEAT_CAPABILITY_POINTER;
	if (!wl_list_empty(&wm->keyboards)) {
		capabilities |= WL_SEAT_CAPABILITY_KEYBOARD;
	}
	wlr_seat_set_capabilities(wm->seat, capabilities);
}

/* Wires the seat to the devices the backend provides. Called before the backend
 * starts, so the devices it announces during `wlr_backend_start()` reach
 * handle_new_input(). */
static bool wm_input_init(struct wm *wm) {
	wm->cursor = wlr_cursor_create();
	if (wm->cursor == NULL) {
		return false;
	}
	wlr_cursor_attach_output_layout(wm->cursor, wm->output_layout);

	wm->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
	if (wm->cursor_mgr == NULL) {
		return false;
	}
	// The image is per scale, and a cursor set before an output exists is not
	// drawn: the first output is the moment it can be
	wlr_xcursor_manager_load(wm->cursor_mgr, 1);
	wlr_cursor_set_xcursor(wm->cursor, wm->cursor_mgr, "default");

	wm->cursor_motion.notify = handle_cursor_motion;
	wl_signal_add(&wm->cursor->events.motion, &wm->cursor_motion);
	wm->cursor_motion_absolute.notify = handle_cursor_motion_absolute;
	wl_signal_add(&wm->cursor->events.motion_absolute,
		&wm->cursor_motion_absolute);
	wm->cursor_button.notify = handle_cursor_button;
	wl_signal_add(&wm->cursor->events.button, &wm->cursor_button);
	wm->cursor_axis.notify = handle_cursor_axis;
	wl_signal_add(&wm->cursor->events.axis, &wm->cursor_axis);
	wm->cursor_frame.notify = handle_cursor_frame;
	wl_signal_add(&wm->cursor->events.frame, &wm->cursor_frame);

	wm->new_input.notify = handle_new_input;
	wl_signal_add(&wm->backend->events.new_input, &wm->new_input);
	wm->new_input_added = true;
	return true;
}

/* Floating and cascaded: the window keeps the size it asked for and lands 40 px
 * off the one before it. This is what an unplaced window does, and it stays the
 * whole placement when the layout is floating. */
static void place_client(struct wm *wm, struct client *client) {
	struct wlr_box box;
	wlr_output_layout_get_box(wm->output_layout, NULL, &box);
	if (box.width <= 0 || box.height <= 0) {
		return;
	}
	int step = 40;
	int offset = ((client->id - 1) % 8) * step;
	wlr_scene_node_set_position(&client->group->node, box.x + offset,
		box.y + offset);
}

/* The output a window belongs to: the one under the centre of its box, or the
 * first one when that centre is off the layout, so a window dragged half off an
 * edge keeps the output it still covers. */
static struct output *output_of_client(struct wm *wm, struct client *client) {
	int x = 0, y = 0;
	wlr_scene_node_coords(&client->group->node, &x, &y);
	struct wlr_box box = client->effect_box;
	if (box.width <= 0 || box.height <= 0) {
		box.width = client->toplevel->base->surface->current.width;
		box.height = client->toplevel->base->surface->current.height;
	}
	struct wlr_output *wlr_output = wlr_output_layout_output_at(
		wm->output_layout, x + box.x + box.width / 2,
		y + box.y + box.height / 2);
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		if (output->wlr_output == wlr_output) {
			return output;
		}
	}
	if (wl_list_empty(&wm->outputs)) {
		return NULL;
	}
	return wl_container_of(wm->outputs.next, output, link);
}

/* One output's windows, dwl's tile(): one master column on the left at the
 * default mfact, the rest stacked in equal rows on the right, and the last row
 * takes the remainder so the stack ends at the output's edge. The box is the
 * output's usable area, so the space a panel reserved is not used. */
static void arrange_output(struct wm *wm, struct output *output) {
	// The usable area once a layer surface has reserved anything, the output's
	// box before that (and on an output no panel ever touched)
	struct wlr_box box = output->usable;
	if (box.width <= 0 || box.height <= 0) {
		wlr_output_layout_get_box(wm->output_layout, output->wlr_output, &box);
	}
	if (box.width <= 0 || box.height <= 0) {
		return;
	}

	struct client *client;
	int count = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (client_visible(wm, client) && !client->floating
				&& output_of_client(wm, client) == output) {
			count++;
		}
	}
	if (count == 0) {
		return;
	}

	// The list is newest first, so the window that just arrived is the master,
	// and the gap between two tiles is dwl's `gaps` (none when there is nothing
	// to put a gap against)
	const double mfact = 0.55;
	int gap = count > 1 ? wm->gaps : 0;
	int master_width = count > 1 ? (int)(box.width * mfact) : box.width;
	int stacked_y = 0;
	int index = 0;
	wl_list_for_each(client, &wm->clients, link) {
		if (!client->mapped || client->floating
				|| output_of_client(wm, client) != output) {
			continue;
		}
		struct wlr_box tile = {
			.x = box.x, .y = box.y,
			.width = master_width - gap, .height = box.height,
		};
		if (count > 1 && index > 0) {
			int stack = count - 1;
			int row = index - 1;
			// Like dwl: what is left of the height, divided by the rows left,
			// so the gaps that were taken out are not counted again
			int height = (box.height - stacked_y) / (stack - row);
			tile.x = box.x + master_width;
			tile.width = box.width - master_width;
			tile.y = box.y + stacked_y;
			tile.height = height;
			stacked_y += height + gap;
		}
		// The tile is the border's box, as dwl's tile() treats it: the border is
		// drawn outside the window, so the buffer is what is left inside it — a
		// window at the output's edge would otherwise have its frame off-screen
		int border = wm->border_width;
		int width = tile.width - 2 * border;
		int height = tile.height - 2 * border;
		if (width <= 0) {
			width = 1;
		}
		if (height <= 0) {
			height = 1;
		}
		// Only a window whose size really changes has a commit to wait for: a
		// configure with the size it already has needs no ack, and the command
		// that asked for the arrangement would wait for one that never comes
		struct wlr_surface *surface = client->toplevel->base->surface;
		bool resized = width != surface->current.width
			|| height != surface->current.height;
		wlr_xdg_toplevel_set_size(client->toplevel, width, height);
		wlr_scene_node_set_position(&client->group->node, tile.x + border,
			tile.y + border);
		if (resized && !client->arrange_pending) {
			client->arrange_pending = true;
			wm->arrange_pending++;
		}
		index++;
	}
}

/* One function from (clients, outputs) to geometry, the step a scenario can call
 * and assert on: dwl's tile() and arrange() walk the monitor list while they
 * change the clients' state, and nothing outside them can ask for the result. */
/* The space between the tiles: dwl's tile() keeps `gaps` between the master
 * column and the stack, and between two stacked rows. A single window has no
 * gap — there is nothing on the other side of it — and a floating window is not
 * in the layout at all. */
/* workspace [n]: which one is on screen, or show that one. A window belongs to
 * exactly one, so this shows another set of windows instead of filtering one. */
static void cmd_workspace(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc == 1) {
		control_reply(control, "workspace %d\n", wm->workspace);
		control_reply_ok(control, argv[0]);
		return;
	}
	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s [n]", argv[0]);
		return;
	}
	int index = atoi(argv[1]);
	if (index < 1 || index > WORKSPACES) {
		control_reply_err(control, argv[0], "there are %d workspaces",
			WORKSPACES);
		return;
	}
	workspace_switch(wm, index);
	if (wm->arrange_pending > 0) {
		// The windows that came on screen were just configured; the reply waits
		// for them, as `layout` does
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

static void cmd_gaps(struct control *control, int argc, char **argv, void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <px>", argv[0]);
		return;
	}
	int gaps = atoi(argv[1]);
	if (gaps < 0) {
		control_reply_err(control, argv[0], "a gap cannot be negative");
		return;
	}
	wm->gaps = gaps;
	arrange(wm);
	if (wm->arrange_pending > 0) {
		// Like `layout`: answered when the last window is the size this asked
		// for, so a dump after the reply is the layout with the gap in it
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* Super+f: the focused window leaves the layout, or joins it again. It keeps the
 * geometry it had, as dwl's togglefloating() does — a floating window that wants
 * another size is a window that is resized. */
static void toggle_floating(struct wm *wm) {
	struct client *client = find_client(wm, wm->focused);
	if (client == NULL) {
		return;
	}
	client->floating = !client->floating;
	if (wm->wm_mode) {
		wlr_log(WLR_DEBUG, "umbrella: client %d %s", client->id,
			client->floating ? "floating" : "tiled");
	}
	arrange(wm);
}

static void arrange(struct wm *wm) {
	if (wm->shutting_down || wm->layout != LAYOUT_TILE) {
		return;
	}
	struct output *output;
	wl_list_for_each(output, &wm->outputs, link) {
		arrange_output(wm, output);
	}
}

/* layout <tile|float>: the arrangement as a command, so a scenario says what the
 * geometry must be instead of inferring it from a key press. */
/* animations <ms>: a window that maps fades in, for that long. 0 is off — no
 * slot, no pass, the window appears as it would without the effect — which is
 * the default, so every other scenario and the fixture are untouched. */
static void cmd_animations(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: %s <ms>", argv[0]);
		return;
	}
	int ms = atoi(argv[1]);
	if (ms < 0) {
		control_reply_err(control, argv[0], "a duration cannot be negative");
		return;
	}
	if (ms > 0 && !wm->animation_supported) {
		control_reply_err(control, argv[0],
			"the renderer has no animation pass");
		return;
	}
	wm->animations_ms = ms;
	control_reply_ok(control, argv[0]);
}

static void cmd_layout(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc != 2) {
		control_reply_err(control, argv[0], "usage: layout <tile|float>");
		return;
	}
	if (strcmp(argv[1], "tile") == 0) {
		wm->layout = LAYOUT_TILE;
		arrange(wm);
	} else if (strcmp(argv[1], "float") == 0) {
		// The windows stay where the tiling left them, as they do in dwl's
		// floating layout, until something places them again
		wm->layout = LAYOUT_FLOAT;
	} else {
		control_reply_err(control, argv[0], "unknown layout %s", argv[1]);
		return;
	}
	if (wm->arrange_pending > 0) {
		// Answered by the last window's commit: a scenario that dumps after the
		// reply sees the geometry it asked for, not the one before it
		wm->arrange_reply_pending = true;
		snprintf(wm->arrange_reply, sizeof(wm->arrange_reply), "%s", argv[0]);
		return;
	}
	control_reply_ok(control, argv[0]);
}

/* The hit-test and the click at a point, through the handlers the devices go
 * through: a scenario cannot move a mouse, and the parts that can be wrong are
 * the ones after the device — which window the scene says is on top, and whether
 * a press moves the focus there. The answer is that window, 0 for none, so a
 * scenario asserts the hit-test itself and not only its decoration. */
static void cmd_pointer(struct control *control, int argc, char **argv,
		void *data) {
	struct wm *wm = data;

	if (argc < 3 || argc > 4) {
		control_reply_err(control, argv[0], "usage: pointer <x> <y> [button]");
		return;
	}
	int lx = atoi(argv[1]), ly = atoi(argv[2]);
	uint32_t button = argc == 4 ? (uint32_t)atoi(argv[3]) : 0;

	if (wm->cursor != NULL) {
		wlr_cursor_warp(wm->cursor, NULL, lx, ly);
	}
	process_cursor_motion_at(wm, lx, ly, 0);
	if (button != 0) {
		pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_PRESSED);
		pointer_button(wm, 0, button, WL_POINTER_BUTTON_STATE_RELEASED);
	}
	// The surface, not the window: a point over the border is a window to click
	// on and a point no client hears about, and a scenario that only sees the
	// window id cannot tell the two apart
	control_reply(control, "OK pointer %d surface %d\n", wm->pointer_client,
		wm->pointer_on_surface ? 1 : 0);
}

int main(int argc, char **argv) {
	bool debug = false;
	bool wm_mode = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "-d") == 0) {
			debug = true;
		} else if (strcmp(argv[i], "--wm") == 0) {
			wm_mode = true;
		} else {
			fprintf(stderr, "usage: %s [-d] [--wm]\n", argv[0]);
			return 1;
		}
	}
	wlr_log_init(debug ? WLR_DEBUG : WLR_INFO, NULL);

	struct wm wm = {0};
	wm.wm_mode = wm_mode;
	wl_list_init(&wm.outputs);
	wl_list_init(&wm.clients);
	wl_list_init(&wm.focus_order);
	wl_list_init(&wm.keyboards);
	wl_list_init(&wm.layer_surfaces);
	wl_list_init(&wm.popup_watches);
	wm.popup_wait = -1;
	// Solid green, as the rect this replaced was: a scenario that wants a
	// backdrop with something to blur asks for the checker
	wm.wallpaper = (struct wallpaper){ .cell = 0, .a = 0x00ff00, .b = 0xffffff };
	wm.wallpaper_set = true;
	wm.border_width = BORDER_WIDTH;
	// The workspace that is on screen when it starts, and the only one anything
	// is on until a keybinding moves a window
	wm.workspace = 1;

	wm.display = wl_display_create();
	if (wm.display == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create a display");
		return 1;
	}

	if (wm_mode) {
		// The backend the user runs it on: a nested Wayland window, an X11 window,
		// or the seat itself (drm), chosen with WLR_BACKENDS as usual
		wm.backend = wlr_backend_autocreate(wl_display_get_event_loop(wm.display),
			&wm.session);
	} else {
		wm.backend = wlr_headless_backend_create(
			wl_display_get_event_loop(wm.display));
	}
	if (wm.backend == NULL) {
		if (wm_mode) {
			wlr_log(WLR_ERROR, "umbrella: cannot create a backend (see "
				"WLR_BACKENDS)");
		} else {
			wlr_log(WLR_ERROR, "umbrella: cannot create the headless backend");
		}
		goto error_display;
	}

	wm.renderer = wlr_renderer_autocreate(wm.backend);
	if (wm.renderer == NULL) {
		wlr_log(WLR_ERROR, "umbrella: no renderer (is a DRM node available?)");
		goto error_backend;
	}
	wlr_renderer_init_wl_display(wm.renderer, wm.display);

	// The open animation's program, compiled here: an effect program needs the
	// renderer's context, and the one the renderer just made current is still
	// this thread's. There is no program on a renderer without the pass, and then
	// `animate` refuses instead of drawing nothing.
	if (wlr_renderer_is_gles2(wm.renderer)) {
		wm.animation_shader = wlr_fx_effect_shader_create(wm.renderer,
			FX_EFFECT_WINDOW, animation_source, "umbrella: open");
		wm.animation_close_shader = wlr_fx_effect_shader_create(wm.renderer,
			FX_EFFECT_WINDOW, animation_close_source, "umbrella: close");
		if (wm.animation_shader == NULL || wm.animation_close_shader == NULL) {
			wlr_log(WLR_ERROR, "umbrella: the animations' programs did not "
				"build");
			goto error_renderer;
		}
	}
	// Vulkan draws the built-in fades from the pass, with no program at all
	wm.animation_supported = wm.animation_shader != NULL ||
		wlr_renderer_is_vk(wm.renderer);

	wm.allocator = wlr_allocator_autocreate(wm.backend, wm.renderer);
	if (wm.allocator == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the allocator");
		goto error_renderer;
	}

	// Version 6: the surface role and the buffer release events the effects'
	// tests use
	struct wlr_compositor *compositor = wlr_compositor_create(wm.display, 6,
		wm.renderer);
	if (compositor == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create wl_compositor");
		goto error_allocator;
	}

	// The clipboard and the primary selection. A terminal asks for the global
	// before it draws anything and refuses to start without it (`foot`: "no
	// clipboard available"), and drag and drop needs it as well.
	if (wlr_data_device_manager_create(wm.display) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create wl_data_device_manager");
		goto error_allocator;
	}

	// A window can be more than one surface: without the global a client cannot
	// make a subsurface, and the scene's subsurface trees never have anything to
	// draw (`--subsurface` on the test client, and a card has to cover them)
	if (wlr_subcompositor_create(wm.display) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create wl_subcompositor");
		goto error_allocator;
	}

	// A capture is only worth comparing if it is the composed frame. With direct
	// scanout on, the committed buffer is the client's, whose size can differ
	// from the output's — the headless backend accepts any size, so a 800x600
	// window ends up as the "output" buffer of a 400x300 screen. An existing
	// value wins, so a scenario can still ask for the scanout path.
	if (getenv("WLR_SCENE_DISABLE_DIRECT_SCANOUT") == NULL) {
		setenv("WLR_SCENE_DISABLE_DIRECT_SCANOUT", "1", 0);
	}

	wm.output_layout = wlr_output_layout_create(wm.display);
	wm.scene = wlr_scene_create();
	if (wm.output_layout == NULL || wm.scene == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the scene");
		goto error_allocator;
	}
	wm.scene_layout = wlr_scene_attach_output_layout(wm.scene, wm.output_layout);

	// One tree per layer, in the order the protocol names them. The windows come
	// after these, so the top and the overlay layers are raised when they are
	// used (layer_tree_raise())
	for (int i = 0; i <= ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY; i++) {
		wm.layer_trees[i] = wlr_scene_tree_create(&wm.scene->tree);
		if (wm.layer_trees[i] == NULL) {
			wlr_log(WLR_ERROR, "umbrella: cannot create the layer trees");
			goto error_allocator;
		}
	}

	wm.seat = wlr_seat_create(wm.display, "seat0");
	if (wm.seat == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the seat");
		goto error_allocator;
	}

	struct wlr_xdg_shell *xdg_shell = wlr_xdg_shell_create(wm.display, 6);
	if (xdg_shell == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create xdg-shell");
		goto error_allocator;
	}
	wm.new_toplevel.notify = handle_new_toplevel;
	wl_signal_add(&xdg_shell->events.new_toplevel, &wm.new_toplevel);
	wm.new_toplevel_added = true;

	// Server-side decorations, both protocols. xdg-decoration is the one foot
	// and alacritty speak; GTK never adopted it and asks through the obsolete
	// KDE protocol instead, which is why both are here (see docs/wet-wm.md). The
	// KDE one has no answer to give: its default mode is what a client is told
	// when it creates the object, and a later request from the client is what
	// the client gets.
	wm.decoration_manager = wlr_xdg_decoration_manager_v1_create(wm.display, 1);
	if (wm.decoration_manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the decoration manager");
		goto error_allocator;
	}
	wm.new_decoration.notify = handle_new_decoration;
	wl_signal_add(&wm.decoration_manager->events.new_toplevel_decoration,
		&wm.new_decoration);
	wm.kde_decoration_manager = wlr_server_decoration_manager_create(wm.display);
	if (wm.kde_decoration_manager == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the KDE decoration manager");
		goto error_allocator;
	}
	wlr_server_decoration_manager_set_default_mode(wm.kde_decoration_manager,
		WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);

	// 4 is what this compositor arranges: the layers, the anchor, the margin,
	// the size, the exclusive zone and the keyboard interactivity
	struct wlr_layer_shell_v1 *layer_shell = wlr_layer_shell_v1_create(wm.display,
		4);
	if (layer_shell == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the layer shell");
		goto error_allocator;
	}
	wm.new_layer_surface.notify = handle_new_layer_surface;
	wl_signal_add(&layer_shell->events.new_surface, &wm.new_layer_surface);
	wm.new_layer_surface_added = true;

	// ext-background-effect-v1: the capability says this compositor blurs a
	// backdrop. The effect is applied here by hand from the committed region
	// (surface_blur_region()); F3 is wlroots doing it for the common case.
	if (wlr_ext_background_effect_manager_v1_create(wm.display, 1,
			EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the background-effect manager");
		goto error_allocator;
	}

	// wp-fractional-scale-v1: the client speaks it, and the preferred scale it
	// hears is the one output_scale sets. Without this global a client that asks
	// for it has nothing to bind
	(void)wlr_fractional_scale_manager_v1_create(wm.display, 1);

	wm.new_output.notify = handle_new_output;
	wl_signal_add(&wm.backend->events.new_output, &wm.new_output);
	wm.new_output_added = true;

	if (wm_mode && !wm_input_init(&wm)) {
		wlr_log(WLR_ERROR, "umbrella: cannot set up the input");
		goto error_allocator;
	}

	if (!wlr_backend_start(wm.backend)) {
		wlr_log(WLR_ERROR, "umbrella: the backend did not start");
		goto error_allocator;
	}

	// In `--wm` the channel is not the one the tests drive, so a compositor a
	// scenario runs and one you use do not fight over the same socket
	const char *control_path = getenv("UMBRELLA_CONTROL");
	char wm_control_path[256];
	if (control_path == NULL && wm_mode) {
		const char *runtime = getenv("XDG_RUNTIME_DIR");
		snprintf(wm_control_path, sizeof(wm_control_path), "%s/umbrella-wm.sock",
			runtime != NULL ? runtime : "/tmp");
		control_path = wm_control_path;
	}
	wm.control = control_create(wm.display,
		control_path != NULL ? control_path : DEFAULT_CONTROL);
	if (wm.control == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot start the control channel");
		goto error_allocator;
	}
	control_add_command(wm.control, "outputs", cmd_outputs, &wm);
	control_add_command(wm.control, "spawn_client", cmd_spawn_client, &wm);
	control_add_command(wm.control, "settle", cmd_settle, &wm);
	control_add_command(wm.control, "move", cmd_move, &wm);
	control_add_command(wm.control, "layout", cmd_layout, &wm);
	control_add_command(wm.control, "animations", cmd_animations, &wm);
	control_add_command(wm.control, "workspace", cmd_workspace, &wm);
	control_add_command(wm.control, "gaps", cmd_gaps, &wm);
	control_add_command(wm.control, "card", cmd_card, &wm);
	control_add_command(wm.control, "card_clear", cmd_card_clear, &wm);
	control_add_command(wm.control, "card_clip", cmd_card_clip, &wm);
	control_add_command(wm.control, "card_outputs", cmd_card_outputs, &wm);
	control_add_command(wm.control, "signal_client", cmd_signal_client, &wm);
	control_add_command(wm.control, "focus", cmd_focus, &wm);
	control_add_command(wm.control, "key", cmd_key, &wm);
	control_add_command(wm.control, "pointer", cmd_pointer, &wm);
	control_add_command(wm.control, "pointer_press", cmd_pointer_press, &wm);
	control_add_command(wm.control, "pointer_motion", cmd_pointer_motion, &wm);
	control_add_command(wm.control, "pointer_release", cmd_pointer_release,
		&wm);
	control_add_command(wm.control, "wait_mapped", cmd_wait_mapped, &wm);
	control_add_command(wm.control, "wait_committed", cmd_wait_committed, &wm);
	control_add_command(wm.control, "wait_popups", cmd_wait_popups, &wm);
	control_add_command(wm.control, "add_output", cmd_add_output, &wm);
	control_add_command(wm.control, "set_effects", cmd_set_effects, &wm);
	control_add_command(wm.control, "animate", cmd_animate, &wm);
	control_add_command(wm.control, "animation_clock", cmd_animation_clock, &wm);
	control_add_command(wm.control, "set_wallpaper", cmd_set_wallpaper, &wm);
	control_add_command(wm.control, "kill_wallpaper", cmd_kill_wallpaper, &wm);
	control_add_command(wm.control, "blur_cache", cmd_blur_cache, &wm);
	control_add_command(wm.control, "border", cmd_border, &wm);
	control_add_command(wm.control, "blur_rect", cmd_blur_rect, &wm);
	control_add_command(wm.control, "perf_start", cmd_perf_start, &wm);
	control_add_command(wm.control, "perf_frame", cmd_perf_frame, &wm);
	control_add_command(wm.control, "perf_stop", cmd_perf_stop, &wm);
	control_add_command(wm.control, "corner_radii", cmd_corner_radii, &wm);
	control_add_command(wm.control, "frame_stats", cmd_frame_stats, &wm);
	control_add_command(wm.control, "output_transform", cmd_output_transform, &wm);
	control_add_command(wm.control, "output_scale", cmd_output_scale, &wm);
	// The harness and the old scenarios say dump_framebuffer; a scenario written
	// for this project should not have to
	control_add_command(wm.control, "dump_framebuffer", cmd_dump, &wm);
	control_add_command(wm.control, "dump", cmd_dump, &wm);
	// The frame it captures keeps the natural damage: the companion of `dump`
	control_add_command(wm.control, "dump_partial", cmd_dump_partial, &wm);
	control_add_command(wm.control, "quit", cmd_quit, &wm);

	// The output is created after the listeners, so it goes through add_output().
	// In `--wm` the backend brings its own, drawn in a window or on a connector
	if (!wm_mode) {
		struct wlr_output *wlr_output = wlr_headless_add_output(wm.backend,
			env_int("UMBRELLA_WIDTH", DEFAULT_WIDTH),
			env_int("UMBRELLA_HEIGHT", DEFAULT_HEIGHT));
		if (wlr_output == NULL) {
			wlr_log(WLR_ERROR, "umbrella: cannot create the headless output");
			goto error_allocator;
		}
	}

	const char *socket = wl_display_add_socket_auto(wm.display);
	if (socket == NULL) {
		wlr_log(WLR_ERROR, "umbrella: cannot create the wayland socket");
		goto error_allocator;
	}
	// A client started from here connects to this compositor, also when it was
	// started inside another session and inherited that one's socket name
	if (setenv("WAYLAND_DISPLAY", socket, 1) != 0) {
		wlr_log(WLR_ERROR, "umbrella: cannot set WAYLAND_DISPLAY");
		goto error_allocator;
	}
	// The harness reads this line to know where to connect
	printf("umbrella: wayland %s, control %s\n", socket,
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
