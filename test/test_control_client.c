/*
 * The client's end of the control channel, from the harness' side: a listener in
 * this process, `control_client_connect()` on the other end, and the replies read
 * off the accepted socket exactly as a scenario reads them.
 *
 * It is the mirror of `test_control.c`, and the failures it guards against are the
 * same kind — every one of them would be a hang in a scenario rather than an
 * error message:
 *
 * - a command the client does not know is answered with ERR, not with silence;
 * - two commands in one write get two replies, in order;
 * - a command split across two writes is handled once, not twice;
 * - a reply longer than a socket write arrives whole and ends with a newline;
 * - a reply can be sent from a later callback (that is what a handler that waits
 *   for the compositor does), and it still reaches the harness.
 *
 * The library has no wayland in it at all, which is the point: a client links it
 * without wayland-server and without a compositor.
 */
#include <errno.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "control_client.h"

#define SOCKET_PATH "/tmp/umbrella-control-client.sock"

struct fixture {
	int listen_fd;
	int fd;
	struct control_client *client;
	char reply[65536];
};

/* Answers two of the commands itself, and the third one is answered later to
 * stand in for a handler that waits for the compositor. */
static void handle_echo(struct control_client *client, int argc, char **argv,
		void *data) {
	struct fixture *fx = data;
	if (argc != 2) {
		control_client_reply_err(client, argv[0], "usage: echo <text>");
		return;
	}
	control_client_reply_ok(client, argv[1]);
	(void)fx;
}

static void handle_long(struct control_client *client, int argc, char **argv,
		void *data) {
	// Longer than the library's reply buffer was, and longer than the line buffer
	// the harness reads into on its first call
	char big[2001];
	memset(big, 'x', sizeof(big) - 1);
	big[sizeof(big) - 1] = '\0';
	control_client_reply_err(client, argv[0], "%s", big);
}

static struct fixture *deferred_fixture;

static void handle_later(struct control_client *client, int argc, char **argv,
		void *data) {
	// The name is copied: the line it points into is gone when the reply comes
	snprintf(deferred_fixture->reply, 32, "%s", argv[0]);
	deferred_fixture->fd = deferred_fixture->fd; // the reply is sent below
}

static bool fixture_init(struct fixture *fixture) {
	fixture->listen_fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fixture->listen_fd < 0) {
		perror("socket");
		return false;
	}

	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", SOCKET_PATH);
	unlink(SOCKET_PATH);
	if (bind(fixture->listen_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("bind");
		return false;
	}
	if (listen(fixture->listen_fd, 1) != 0) {
		perror("listen");
		return false;
	}

	fixture->client = control_client_connect(SOCKET_PATH);
	if (fixture->client == NULL) {
		fprintf(stderr, "control_client: the client did not connect\n");
		return false;
	}

	fixture->fd = accept(fixture->listen_fd, NULL, NULL);
	if (fixture->fd < 0) {
		perror("accept");
		return false;
	}

	control_client_add_command(fixture->client, "echo", handle_echo, fixture);
	control_client_add_command(fixture->client, "long", handle_long, fixture);
	control_client_add_command(fixture->client, "later", handle_later, fixture);
	deferred_fixture = fixture;
	return true;
}

static void fixture_fini(struct fixture *fixture) {
	control_client_destroy(fixture->client);
	if (fixture->fd >= 0) {
		close(fixture->fd);
	}
	if (fixture->listen_fd >= 0) {
		close(fixture->listen_fd);
	}
	unlink(SOCKET_PATH);
}

/* One read of whatever the client has to say, ending at the last newline in
 * what arrived. Returns false on timeout, which is how a missing reply shows up. */
static bool read_replies(struct fixture *fixture, char *out, size_t out_size) {
	struct pollfd pfd = { .fd = fixture->fd, .events = POLLIN };
	if (poll(&pfd, 1, 2000) <= 0) {
		fprintf(stderr, "control_client: no reply within 2s\n");
		return false;
	}

	ssize_t n = read(fixture->fd, out, out_size - 1);
	if (n <= 0) {
		fprintf(stderr, "control_client: the client hung up\n");
		return false;
	}
	out[n] = '\0';
	return true;
}

static void client_reads(struct control_client *client) {
	struct pollfd pfd = {
		.fd = control_client_get_fd(client),
		.events = POLLIN,
	};
	if (poll(&pfd, 1, 2000) > 0) {
		control_client_read(client);
	}
}

/* 1. An unknown command is answered, not ignored. */
static bool test_unknown_command(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	const char *line = "nonsense 1 2\n";
	if (write(fixture.fd, line, strlen(line)) < 0) {
		ok = false;
	}
	client_reads(fixture.client);

	char reply[4096];
	if (!read_replies(&fixture, reply, sizeof(reply))) {
		ok = false;
	} else if (strncmp(reply, "ERR nonsense: ", 14) != 0) {
		fprintf(stderr, "unknown_command: got %s", reply);
		ok = false;
	}

	fixture_fini(&fixture);
	return ok;
}

/* 2. Two commands in one write, two replies in order. */
static bool test_two_commands(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	const char *lines = "echo one\necho two\n";
	if (write(fixture.fd, lines, strlen(lines)) < 0) {
		ok = false;
	}
	client_reads(fixture.client);

	char reply[4096];
	if (!read_replies(&fixture, reply, sizeof(reply))) {
		ok = false;
	} else if (strcmp(reply, "OK one\nOK two\n") != 0) {
		fprintf(stderr, "two_commands: got %s", reply);
		ok = false;
	}

	fixture_fini(&fixture);
	return ok;
}

/* 3. A command split across two writes is handled once. */
static bool test_split_command(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	const char *first = "echo spl";
	const char *second = "it\n";
	if (write(fixture.fd, first, strlen(first)) < 0 ||
			write(fixture.fd, second, strlen(second)) < 0) {
		ok = false;
	}
	client_reads(fixture.client);

	char reply[4096];
	if (!read_replies(&fixture, reply, sizeof(reply))) {
		ok = false;
	} else if (strcmp(reply, "OK split\n") != 0) {
		fprintf(stderr, "split_command: got %s", reply);
		ok = false;
	}

	// One command, one reply: a second read has nothing
	struct pollfd pfd = { .fd = fixture.fd, .events = POLLIN };
	if (poll(&pfd, 1, 100) > 0) {
		fprintf(stderr, "split_command: the command was handled twice\n");
		ok = false;
	}

	fixture_fini(&fixture);
	return ok;
}

/* 4. A reply far longer than a socket write arrives whole. */
static bool test_long_reply(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	const char *line = "long\n";
	if (write(fixture.fd, line, strlen(line)) < 0) {
		ok = false;
	}
	client_reads(fixture.client);

	// A line of about 2000 bytes: more than the harness reads in one go, so the
	// library's own buffers are what it has to survive
	char *reply = calloc(1, 8192);
	if (reply == NULL) {
		fixture_fini(&fixture);
		return false;
	}
	size_t got = 0;
	while (got < 8191 && (got == 0 || reply[got - 1] != '\n')) {
		struct pollfd pfd = { .fd = fixture.fd, .events = POLLIN };
		if (poll(&pfd, 1, 2000) <= 0) {
			break;
		}
		ssize_t n = read(fixture.fd, reply + got, 8191 - got);
		if (n <= 0) {
			break;
		}
		got += (size_t)n;
		// What the client's own loop does when a reply did not fit: the socket
		// has room again, so the rest goes out
		control_client_flush(fixture.client);
	}
	if (got < 2000 || reply[got - 1] != '\n' ||
			strncmp(reply, "ERR long: xxx", 13) != 0) {
		fprintf(stderr, "long_reply: %zu bytes, expected a whole line\n", got);
		ok = false;
	}
	free(reply);

	fixture_fini(&fixture);
	return ok;
}

/* 5. A handler that answers later still reaches the harness. */
static bool test_deferred_reply(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	const char *line = "later now\n";
	if (write(fixture.fd, line, strlen(line)) < 0) {
		ok = false;
	}
	client_reads(fixture.client);

	// The name the handler kept, answered from here: this is the shape of a
	// command whose reply waits for the compositor
	control_client_reply_ok(fixture.client, fixture.reply);

	char reply[4096];
	if (!read_replies(&fixture, reply, sizeof(reply))) {
		ok = false;
	} else if (strcmp(reply, "OK later\n") != 0) {
		fprintf(stderr, "deferred_reply: got %s", reply);
		ok = false;
	}

	fixture_fini(&fixture);
	return ok;
}

/* 6. The harness going away leaves the client alive. */
static bool test_disconnect(void) {
	struct fixture fixture = { .listen_fd = -1, .fd = -1 };
	if (!fixture_init(&fixture)) {
		fixture_fini(&fixture);
		return false;
	}

	bool ok = true;
	close(fixture.fd);
	fixture.fd = -1;

	// Twice, because the first read is the one that sees the end
	for (int i = 0; i < 2; i++) {
		struct pollfd pfd = {
			.fd = control_client_get_fd(fixture.client),
			.events = POLLIN,
		};
		if (poll(&pfd, 1, 2000) > 0) {
			control_client_read(fixture.client);
		}
	}
	// The reply after that goes nowhere, and that is not a crash either
	control_client_reply_ok(fixture.client, "echo");

	fixture_fini(&fixture);
	return ok;
}

struct check {
	const char *name;
	bool (*run)(void);
};

int main(void) {
	const struct check checks[] = {
		{"unknown_command", test_unknown_command},
		{"two_commands", test_two_commands},
		{"split_command", test_split_command},
		{"long_reply", test_long_reply},
		{"deferred_reply", test_deferred_reply},
		{"disconnect", test_disconnect},
	};

	bool ok = true;
	for (size_t i = 0; i < sizeof(checks) / sizeof(checks[0]); i++) {
		bool pass = checks[i].run();
		fprintf(stderr, "control_client: %s: %s\n", checks[i].name,
			pass ? "ok" : "FAILED");
		ok = pass && ok;
	}

	if (!ok) {
		fprintf(stderr, "control_client: FAILED\n");
		return 1;
	}
	fprintf(stderr, "control_client: the client's end of the channel behaves\n");
	return 0;
}
