#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "control_client.h"
#include "framing.h"

struct control_command {
	const char *name;
	control_client_command_func_t run;
	void *data;
};

struct control_client {
	int fd;

	// What arrived and has not been dispatched yet: a command may come in two
	// pieces, and the harness writes it in one
	char *lines;
	size_t lines_len, lines_cap;

	// A reply the socket could not take whole: the harness is not reading fast
	// enough, and the client's loop writes the rest when it can
	char *pending;
	size_t pending_len, pending_cap;

	struct control_command *commands;
	size_t command_count, command_cap;
};

struct control_client *control_client_connect(const char *socket_path) {
	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	if (strlen(socket_path) >= sizeof(addr.sun_path)) {
		fprintf(stderr, "control client: %s is too long for a socket\n",
			socket_path);
		return NULL;
	}
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);

	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		fprintf(stderr, "control client: socket failed: %s\n", strerror(errno));
		return NULL;
	}
	// The harness listens before it spawns the client, so this never waits
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		fprintf(stderr, "control client: connect %s: %s\n", socket_path,
			strerror(errno));
		close(fd);
		return NULL;
	}

	int flags = fcntl(fd, F_GETFL);
	if (flags >= 0) {
		fcntl(fd, F_SETFL, flags | O_NONBLOCK);
	}

	struct control_client *client = calloc(1, sizeof(*client));
	if (client == NULL) {
		close(fd);
		return NULL;
	}
	client->fd = fd;
	client->lines_cap = 256;
	client->lines = malloc(client->lines_cap);
	if (client->lines == NULL) {
		control_client_destroy(client);
		return NULL;
	}
	client->lines[0] = '\0';
	return client;
}

void control_client_destroy(struct control_client *client) {
	if (client == NULL) {
		return;
	}
	close(client->fd);
	free(client->lines);
	free(client->pending);
	free(client->commands);
	free(client);
}

int control_client_get_fd(const struct control_client *client) {
	return client->fd;
}

bool control_client_has_pending(const struct control_client *client) {
	return client->pending_len > 0;
}

bool control_client_flush(struct control_client *client) {
	while (client->pending_len > 0) {
		// MSG_NOSIGNAL: a harness that went away is an error to report, not a
		// signal that kills the client
		ssize_t written = send(client->fd, client->pending,
			client->pending_len, MSG_NOSIGNAL);
		if (written < 0) {
			if (errno == EINTR) {
				continue;
			}
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				return false;
			}
			client->pending_len = 0;
			return true;
		}
		if (written == 0) {
			return false;
		}
		memmove(client->pending, client->pending + written,
			client->pending_len - (size_t)written);
		client->pending_len -= (size_t)written;
	}
	return true;
}

static void reply(struct control_client *client, const char *line) {
	size_t len = strlen(line);
	if (client->pending_len == 0) {
		// The common case: it fits, and the reply is out before the next command
		ssize_t written = send(client->fd, line, len, MSG_NOSIGNAL);
		if (written > 0) {
			line += written;
			len -= (size_t)written;
		} else if (written < 0 && errno != EAGAIN && errno != EINTR
				&& errno != EWOULDBLOCK) {
			return;
		}
	}
	if (len == 0) {
		return;
	}

	size_t want = client->pending_len + len + 1;
	if (want > client->pending_cap) {
		char *grown = realloc(client->pending, want);
		if (grown == NULL) {
			return;
		}
		client->pending = grown;
		client->pending_cap = want;
	}
	memcpy(client->pending + client->pending_len, line, len);
	client->pending_len += len;
	control_client_flush(client);
}

void control_client_reply_ok(struct control_client *client, const char *command) {
	char line[128];
	snprintf(line, sizeof(line), "OK %s\n", command);
	reply(client, line);
}

void control_client_reply_err(struct control_client *client, const char *command,
		const char *fmt, ...) {
	char why[2048];
	va_list args;
	va_start(args, fmt);
	vsnprintf(why, sizeof(why), fmt, args);
	va_end(args);

	char line[2112];
	snprintf(line, sizeof(line), "ERR %s: %s\n", command, why);
	reply(client, line);
}

static void handle_line(struct control_client *client, char *line) {
	char *argv[CONTROL_MAX_ARGV];
	int argc = control_split(line, argv, CONTROL_MAX_ARGV);
	if (argc == 0) {
		return; // an empty line is not a command and gets no reply
	}

	for (size_t i = 0; i < client->command_count; i++) {
		struct control_command *command = &client->commands[i];
		if (strcmp(command->name, argv[0]) == 0) {
			command->run(client, argc, argv, command->data);
			return;
		}
	}
	control_client_reply_err(client, argv[0], "unknown command");
}

void control_client_read(struct control_client *client) {
	control_client_flush(client);

	char buffer[4096];
	for (;;) {
		ssize_t n = read(client->fd, buffer, sizeof(buffer));
		if (n < 0) {
			if (errno == EAGAIN || errno == EINTR) {
				break;
			}
			return;
		}
		if (n == 0) {
			// The harness is gone. The client stays alive and mapped: a scenario
			// that ends without closing it must not take the window with it.
			return;
		}

		size_t want = client->lines_len + (size_t)n + 1;
		if (want > client->lines_cap) {
			char *grown = realloc(client->lines, want);
			if (grown == NULL) {
				return; // the next read continues where this one stopped
			}
			client->lines = grown;
			client->lines_cap = want;
		}
		memcpy(client->lines + client->lines_len, buffer, (size_t)n);
		client->lines_len += (size_t)n;
		client->lines[client->lines_len] = '\0';
	}

	char *start = client->lines;
	char *newline;
	while ((newline = strchr(start, '\n')) != NULL) {
		*newline = '\0';
		handle_line(client, start);
		start = newline + 1;
	}

	client->lines_len = strlen(start);
	memmove(client->lines, start, client->lines_len + 1);
}

bool control_client_add_command(struct control_client *client,
		const char *name, control_client_command_func_t run, void *data) {
	if (name == NULL || run == NULL) {
		return false;
	}

	for (size_t i = 0; i < client->command_count; i++) {
		if (strcmp(client->commands[i].name, name) == 0) {
			client->commands[i].run = run;
			client->commands[i].data = data;
			return true;
		}
	}

	if (client->command_count == client->command_cap) {
		size_t cap = client->command_cap == 0 ? 8 : client->command_cap * 2;
		struct control_command *grown =
			realloc(client->commands, cap * sizeof(*grown));
		if (grown == NULL) {
			return false;
		}
		client->commands = grown;
		client->command_cap = cap;
	}

	client->commands[client->command_count++] = (struct control_command) {
		.name = name,
		.run = run,
		.data = data,
	};
	return true;
}
