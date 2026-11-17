/*
 * The control channel: a Unix socket the test harness writes text commands to,
 * one per line, and reads one reply per command — "OK <command>" or
 * "ERR <command>: <why>". The reply is what makes the harness deterministic:
 * a command is answered on the compositor's event loop, after it has been
 * applied, so a scenario never has to sleep to wait for it.
 *
 * What is here is the transport and the framing only. Which commands exist is
 * the compositor's business: it registers a callback per command and those
 * callbacks get the argv and their own data. That split is the point — the
 * library has no way to reach into the window manager's state, so it cannot
 * grow a dependency on it (docs/design-decisions/dwl-is-a-consumer.md).
 */
#ifndef UMBRELLA_LIB_CONTROL_CONTROL_H
#define UMBRELLA_LIB_CONTROL_CONTROL_H

#include <stdbool.h>

#include <wayland-server-core.h>

struct control;

/**
 * One command of the channel.
 *
 * `argv[0]` is the command name, `argc` counts it, and the line's trailing
 * newline is already gone. `data` is the pointer given to control_add_command().
 */
typedef void (*control_command_func_t)(struct control *control, int argc,
	char **argv, void *data);

/**
 * Creates the channel and starts listening on `socket_path`.
 *
 * The socket is unlinked and rebound on create, so a stale one from a crashed
 * run cannot make the harness talk to a process that is gone. Returns NULL if
 * the socket cannot be created; the log says why.
 */
struct control *control_create(struct wl_display *display,
	const char *socket_path);
void control_destroy(struct control *control);

const char *control_get_socket_path(const struct control *control);

/**
 * Adds a command to the channel. The name is not copied and must outlive the
 * channel. A second command with the same name replaces the first.
 */
bool control_add_command(struct control *control, const char *name,
	control_command_func_t run, void *data);

/**
 * Writes into the reply of the command being handled. The reply is flushed when
 * the whole line of the request has been handled, in one write — a harness
 * reading line by line must never see half a reply.
 */
void control_reply(struct control *control, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

void control_reply_ok(struct control *control, const char *command);
void control_reply_err(struct control *control, const char *command,
	const char *fmt, ...) __attribute__((format(printf, 3, 4)));

/**
 * Sends the reply built so far, outside the handling of a line.
 *
 * A command is not always answerable when it arrives: "settle" is answered at
 * the next frame commit, whose handler runs later on the same loop. The command
 * stores whatever it needs and calls this when the answer is ready.
 */
void control_reply_send(struct control *control);

#endif
