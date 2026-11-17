/*
 * The other end of a control channel: the test client's, not the compositor's.
 *
 * The framing is the same one `control.h` describes (`<command> <args...>` one
 * per line, `OK <command>` or `ERR <command>: <why>` back), and the split is the
 * same: this file knows nothing about what a client is.
 *
 * What is different is the clock. The compositor answers from its event loop,
 * with `wl_event_loop_add_fd()`; a wayland client is not a compositor, must not
 * link wayland-server, and already polls its display fd — so a command is read
 * from a plain fd that the client adds to its own poll set, and the reply is
 * written when the command's handler says so. That last part is what makes a
 * scenario deterministic without signals: a handler can commit a buffer, wait
 * for the server's answer on a wl_display_sync() callback, and only then reply,
 * so "OK" means the compositor has seen the change.
 *
 * The client connects; the harness listens. The harness therefore creates its
 * socket before it spawns the client, and there is no retry anywhere.
 */
#ifndef UMBRELLA_LIB_CONTROL_CONTROL_CLIENT_H
#define UMBRELLA_LIB_CONTROL_CONTROL_CLIENT_H

#include <stdbool.h>

struct control_client;

/**
 * One command of the channel, on the client's side. `argv[0]` is the name and
 * the line's trailing newline is gone; `data` is what control_client_add_command()
 * was given.
 */
typedef void (*control_client_command_func_t)(struct control_client *client,
	int argc, char **argv, void *data);

/**
 * Connects to a channel listening on `socket_path`, without blocking the client
 * and without a wayland event loop. Returns NULL and logs if the connection
 * cannot be made.
 */
struct control_client *control_client_connect(const char *socket_path);
void control_client_destroy(struct control_client *client);

/** The fd to poll for readability. */
int control_client_get_fd(const struct control_client *client);

/**
 * Reads what is available and runs the handlers of the complete lines. Lines
 * that arrive in pieces are kept until their newline does.
 */
void control_client_read(struct control_client *client);

bool control_client_add_command(struct control_client *client,
	const char *name, control_client_command_func_t run, void *data);

/**
 * Puts whatever a reply has not been able to write yet on the socket. The reply
 * of these functions is written immediately; a leftover means the harness has
 * stopped reading for the moment, and the caller's loop has to ask for
 * writability (control_client_has_pending()) and call this again.
 */
bool control_client_flush(struct control_client *client);
bool control_client_has_pending(const struct control_client *client);

/**
 * The reply to the command being handled, one line. A handler that has to wait
 * for the compositor calls one of these from the callback that says the wait is
 * over.
 */
void control_client_reply_ok(struct control_client *client, const char *command);
void control_client_reply_err(struct control_client *client, const char *command,
	const char *fmt, ...) __attribute__((format(printf, 3, 4)));

#endif
