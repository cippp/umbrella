#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "control.h"
#include "framing.h"

struct control_command {
	struct wl_list link;
	const char *name;
	control_command_func_t run;
	void *data;
};

struct control {
	struct wl_display *display;
	struct wl_event_loop *loop;

	char path[108];
	int listen_fd;
	int client_fd;
	struct wl_event_source *listen_source;
	struct wl_event_source *client_source;

	struct wl_list commands; // struct control_command.link, in registration order

	// The reply of the command being handled. It grows: a fixed buffer truncated
	// long replies (a scene dump, an error with a long path), and a truncated
	// line has no newline, so the harness would wait for a reply that never ends.
	char *reply;
	size_t reply_len, reply_cap;

	// Whole lines read but not yet handled: a read can carry half a command, and
	// a command can be longer than the read buffer. It grows like the reply.
	char *lines;
	size_t lines_len, lines_cap;
};

static struct control_command *find_command(struct control *control,
		const char *name) {
	struct control_command *command;
	wl_list_for_each(command, &control->commands, link) {
		if (strcmp(command->name, name) == 0) {
			return command;
		}
	}
	return NULL;
}

void control_reply(struct control *control, const char *fmt, ...) {
	va_list ap;
	int n;

	for (;;) {
		size_t left = control->reply_cap - control->reply_len;
		va_start(ap, fmt);
		n = vsnprintf(control->reply + control->reply_len, left, fmt, ap);
		va_end(ap);
		if (n < 0) {
			return;
		}
		if ((size_t)n >= left) {
			// The terminator was not written: grow and try again from the same
			// point, without the part this call already accounted for
			size_t want = control->reply_len + (size_t)n + 1;
			char *buf = realloc(control->reply, want);
			if (buf == NULL) {
				return;
			}
			control->reply = buf;
			control->reply_cap = want;
			continue;
		}
		control->reply_len += (size_t)n;
		return;
	}
}

void control_reply_ok(struct control *control, const char *command) {
	control_reply(control, "OK %s\n", command);
}

void control_reply_err(struct control *control, const char *command,
		const char *fmt, ...) {
	char msg[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);

	control_reply(control, "ERR %s: %s\n", command, msg);
}

static void handle_line(struct control *control, char *line) {
	char *argv[CONTROL_MAX_ARGV];
	int argc = control_split(line, argv, CONTROL_MAX_ARGV);
	if (argc == 0) {
		return; // an empty line is not a command and gets no reply
	}

	struct control_command *command = find_command(control, argv[0]);
	if (command == NULL) {
		control_reply_err(control, argv[0], "unknown command");
		return;
	}
	command->run(control, argc, argv, command->data);
}

void control_reply_send(struct control *control) {
	if (control->client_fd < 0 || control->reply_len == 0) {
		control->reply_len = 0;
		return;
	}

	size_t off = 0;
	while (off < control->reply_len) {
		ssize_t w = write(control->client_fd, control->reply + off,
			control->reply_len - off);
		if (w <= 0) {
			break;
		}
		off += (size_t)w;
	}
	control->reply_len = 0;
}

static void handle_lines(struct control *control) {
	char *start = control->lines;
	char *nl;

	while ((nl = strchr(start, '\n')) != NULL) {
		*nl = '\0';
		control->reply_len = 0;
		handle_line(control, start);
		control_reply_send(control);
		start = nl + 1;
	}

	control->lines_len = strlen(start);
	memmove(control->lines, start, control->lines_len + 1);
}

static int handle_client_readable(int fd, uint32_t mask, void *data) {
	struct control *control = data;

	// The socket is the one this connection was accepted on. A source that
	// outlived its socket would be woken by whatever fd number came next and
	// read from that instead — a wayland client's socket blocks, and the whole
	// compositor with it.
	if (fd != control->client_fd) {
		return 0;
	}

	char buf[4096];
	ssize_t n = read(fd, buf, sizeof(buf));

	if (n < 0 && (errno == EAGAIN || errno == EINTR)) {
		// The socket is non-blocking (like a wayland client's), so a wakeup
		// without data is not an error and not a disconnect.
		return 0;
	}
	if (n <= 0) {
		// The harness disconnected. The compositor keeps running: a client that
		// goes away (Ctrl-C, a script that ends) must not take the session with
		// it. The harness quits the compositor with a command or a signal.
		//
		// The source goes before the fd: leaving it behind is what made a closed
		// channel freeze the compositor later, when the number was reused.
		if (control->client_source != NULL) {
			wl_event_source_remove(control->client_source);
			control->client_source = NULL;
		}
		close(fd);
		control->client_fd = -1;
		control->lines_len = 0;
		return 0;
	}

	size_t want = control->lines_len + (size_t)n + 1;
	if (want > control->lines_cap) {
		char *buf_new = realloc(control->lines, want);
		if (buf_new == NULL) {
			return 0; // the next read continues where this one stopped
		}
		control->lines = buf_new;
		control->lines_cap = want;
	}
	memcpy(control->lines + control->lines_len, buf, (size_t)n);
	control->lines_len += (size_t)n;
	control->lines[control->lines_len] = '\0';

	handle_lines(control);
	return 0;
}

static int handle_listen_readable(int fd, uint32_t mask, void *data) {
	struct control *control = data;
	int client = accept(fd, NULL, NULL);
	if (client < 0) {
		return 0;
	}

	// Non-blocking, like the clients wayland accepts: the event loop says when
	// there is something, and a read must never be able to block it. A socket
	// left blocking is not a slow connection, it is a stopped compositor, so a
	// failure here refuses the connection instead of watching it.
	fcntl(client, F_SETFD, FD_CLOEXEC);
	int flags = fcntl(client, F_GETFL);
	if (flags < 0 || fcntl(client, F_SETFL, flags | O_NONBLOCK) < 0) {
		wlr_log(WLR_ERROR, "control: cannot make the connection "
			"non-blocking: %s", strerror(errno));
		close(client);
		return 0;
	}
	if (control->client_fd >= 0) {
		// One connection at a time: a second harness on the same socket would
		// interleave its commands with the first one's replies. The second
		// one is answered with `ERR busy` before the close, so a script that
		// was too early can tell a busy channel from a compositor that is
		// gone (the close alone read as "no reply")
		static const char busy[] = "ERR busy\n";
		ssize_t ignored = send(client, busy, sizeof(busy) - 1,
			MSG_NOSIGNAL);
		(void)ignored;
		close(client);
		return 0;
	}

	control->client_fd = client;
	control->client_source = wl_event_loop_add_fd(control->loop, client,
		WL_EVENT_READABLE, handle_client_readable, control);
	return 0;
}

struct control *control_create(struct wl_display *display,
		const char *socket_path) {
	struct control *control = calloc(1, sizeof(*control));
	if (control == NULL) {
		return NULL;
	}

	control->display = display;
	control->loop = wl_display_get_event_loop(display);
	control->listen_fd = -1;
	control->client_fd = -1;
	wl_list_init(&control->commands);

	control->reply_cap = 256;
	control->reply = malloc(control->reply_cap);
	control->lines_cap = 256;
	control->lines = malloc(control->lines_cap);
	if (control->reply == NULL || control->lines == NULL) {
		goto error;
	}
	control->reply[0] = '\0';
	control->lines[0] = '\0';

	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);
	snprintf(control->path, sizeof(control->path), "%s", socket_path);

	unlink(socket_path);
	control->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (control->listen_fd < 0) {
		wlr_log(WLR_ERROR, "control: socket failed: %s", strerror(errno));
		goto error;
	}
	if (bind(control->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		wlr_log(WLR_ERROR, "control: bind %s: %s", socket_path, strerror(errno));
		goto error;
	}
	if (listen(control->listen_fd, 4) < 0) {
		wlr_log(WLR_ERROR, "control: listen failed: %s", strerror(errno));
		goto error;
	}

	control->listen_source = wl_event_loop_add_fd(control->loop,
		control->listen_fd, WL_EVENT_READABLE, handle_listen_readable, control);
	if (control->listen_source == NULL) {
		goto error;
	}

	wlr_log(WLR_INFO, "control: listening on %s", control->path);
	return control;

error:
	control_destroy(control);
	return NULL;
}

void control_destroy(struct control *control) {
	if (control == NULL) {
		return;
	}

	if (control->client_source != NULL) {
		wl_event_source_remove(control->client_source);
	}
	if (control->client_fd >= 0) {
		close(control->client_fd);
	}
	if (control->listen_source != NULL) {
		wl_event_source_remove(control->listen_source);
	}
	if (control->listen_fd >= 0) {
		close(control->listen_fd);
	}
	if (control->path[0] != '\0') {
		unlink(control->path);
	}

	struct control_command *command, *tmp;
	wl_list_for_each_safe(command, tmp, &control->commands, link) {
		wl_list_remove(&command->link);
		free(command);
	}

	free(control->reply);
	free(control->lines);
	free(control);
}

const char *control_get_socket_path(const struct control *control) {
	return control->path;
}

bool control_add_command(struct control *control, const char *name,
		control_command_func_t run, void *data) {
	if (name == NULL || run == NULL) {
		return false;
	}

	struct control_command *command = find_command(control, name);
	if (command == NULL) {
		command = calloc(1, sizeof(*command));
		if (command == NULL) {
			return false;
		}
		command->name = name;
		wl_list_insert(control->commands.prev, &command->link);
	}

	command->run = run;
	command->data = data;
	return true;
}
