/*
 * The control channel as the harness sees it: a socket, lines in, lines out.
 *
 * The library has no compositor inside, so this is a real socket client against
 * a real listener on the event loop — the same path the harness takes. What is
 * checked is the framing a scenario depends on, because every one of these
 * failures is a hang rather than an error message:
 *
 * - a command that does not exist is answered with ERR, not with silence;
 * - the reply comes after the command ran, in one piece;
 * - two commands in one write get two replies, in order (a harness pipeline
 *   writes several lines before reading);
 * - a reply longer than the initial buffer arrives whole and ends with a
 *   newline — the truncation this file exists to prevent;
 * - a command split across two writes is handled once, not twice;
 * - after the client disconnects, the next one can connect.
 */
#include <assert.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <wlr/util/log.h>

#include "control.h"

#define SOCKET_PATH "/tmp/umbrella-control.sock"

struct fixture {
	struct wl_display *display;
	struct wl_event_loop *loop;
	struct control *control;
	int fd;
	char reply[65536];
};

static bool fixture_init(struct fixture *fx) {
	fx->display = wl_display_create();
	assert(fx->display != NULL);
	fx->loop = wl_display_get_event_loop(fx->display);

	fx->control = control_create(fx->display, SOCKET_PATH);
	if (fx->control == NULL) {
		fprintf(stderr, "control: the channel did not start\n");
		return false;
	}

	fx->fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	assert(fx->fd >= 0);

	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", SOCKET_PATH);
	if (connect(fx->fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("connect");
		return false;
	}
	return true;
}

static void fixture_fini(struct fixture *fx) {
	close(fx->fd);
	control_destroy(fx->control);
	wl_display_destroy(fx->display);
}

/*
 * Both ends are this process, but the channel still needs several rounds of the
 * loop: accept, then the read of the line, then the reply. A bounded number of
 * dispatch + poll rounds gives all of them without a sleep, and a channel that
 * never answers fails the test instead of hanging it.
 */
#define PUMP_ROUNDS 100

static size_t read_reply_upto(struct fixture *fx, void *buf, size_t size) {
	for (int round = 0; round < PUMP_ROUNDS; round++) {
		wl_event_loop_dispatch(fx->loop, 0);

		struct pollfd pfd = {.fd = fx->fd, .events = POLLIN};
		if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
			ssize_t n = read(fx->fd, buf, size - 1);
			if (n <= 0) {
				return 0;
			}
			((char *)buf)[n] = '\0';
			return (size_t)n;
		}
	}
	return 0;
}

static size_t read_reply(struct fixture *fx) {
	return read_reply_upto(fx, fx->reply, sizeof(fx->reply));
}

static void send_line(struct fixture *fx, const char *line) {
	size_t len = strlen(line);
	assert(write(fx->fd, line, len) == (ssize_t)len);
}

/* --- the commands the test registers ------------------------------------ */

static int calls;

static void cmd_echo(struct control *control, int argc, char **argv, void *data) {
	calls++;
	if (argc != 3) {
		control_reply_err(control, argv[0], "expected 2 arguments");
		return;
	}
	control_reply_ok(control, argv[0]);
	control_reply(control, "argc=%d argv1=%s argv2=%s\n", argc, argv[1],
		argv[2]);
}

static void cmd_fail(struct control *control, int argc, char **argv, void *data) {
	control_reply_err(control, argv[0], "the reason %d", 42);
}

static void cmd_big(struct control *control, int argc, char **argv, void *data) {
	char chunk[512];
	memset(chunk, 'x', sizeof(chunk) - 1);
	chunk[sizeof(chunk) - 1] = '\0';
	for (int i = 0; i < 16; i++) {
		control_reply(control, "%s", chunk);
	}
	control_reply(control, "\n");
}

int main(void) {
	wlr_log_init(WLR_ERROR, NULL);

	struct fixture fx = {0};
	if (!fixture_init(&fx)) {
		fixture_fini(&fx);
		return 1;
	}

	assert(control_add_command(fx.control, "echo", cmd_echo, NULL));
	assert(control_add_command(fx.control, "fail", cmd_fail, NULL));
	assert(control_add_command(fx.control, "big", cmd_big, NULL));

	bool ok = true;

	// 1. Unknown command: an answer, not silence
	send_line(&fx, "nope\n");
	if (read_reply(&fx) == 0) {
		fprintf(stderr, "control: an unknown command got no reply\n");
		ok = false;
	} else if (strncmp(fx.reply, "ERR nope: unknown command", 25) != 0) {
		fprintf(stderr, "control: wrong reply to an unknown command: %s",
			fx.reply);
		ok = false;
	}

	// 2. A command runs and answers; the argv it got is the line's
	calls = 0;
	send_line(&fx, "echo one two\n");
	if (read_reply(&fx) == 0) {
		fprintf(stderr, "control: echo got no reply\n");
		ok = false;
	} else if (calls != 1) {
		fprintf(stderr, "control: the command ran %d times\n", calls);
		ok = false;
	} else if (strcmp(fx.reply, "OK echo\nargc=3 argv1=one argv2=two\n") != 0) {
		fprintf(stderr, "control: wrong reply: %s", fx.reply);
		ok = false;
	}

	// 3. Two lines in one write: two replies, in order
	send_line(&fx, "echo a b\necho c d\n");
	char both[4096] = {0};
	if (read_reply_upto(&fx, both, sizeof(both)) == 0) {
		fprintf(stderr, "control: two commands in one write got no reply\n");
		ok = false;
	}
	char *first = strstr(both, "argv1=a argv2=b");
	char *second = strstr(both, "argv1=c argv2=d");
	if (first == NULL || second == NULL || first > second) {
		fprintf(stderr, "control: two commands in one write: %s\n", both);
		ok = false;
	}

	// 4. A reply bigger than the first buffer arrives whole, with its newline
	send_line(&fx, "big\n");
	size_t got = read_reply(&fx);
	if (got < 16 * 511 + 1) {
		fprintf(stderr, "control: the big reply was %zu bytes\n", got);
		ok = false;
	} else if (fx.reply[got - 1] != '\n') {
		fprintf(stderr, "control: the big reply does not end with a newline\n");
		ok = false;
	}

	// 5. A command split across two writes is handled once
	calls = 0;
	send_line(&fx, "ec");
	if (read_reply(&fx) != 0) {
		fprintf(stderr, "control: half a line got a reply: %s", fx.reply);
		ok = false;
	}
	send_line(&fx, "ho x y\n");
	if (read_reply(&fx) == 0 || calls != 1) {
		fprintf(stderr, "control: the split command ran %d times\n", calls);
		ok = false;
	}

	// 6. A failed command still answers, with the reason
	send_line(&fx, "fail\n");
	if (read_reply(&fx) == 0 || strcmp(fx.reply, "ERR fail: the reason 42\n") != 0) {
		fprintf(stderr, "control: wrong error reply: %s", fx.reply);
		ok = false;
	}

	// 7. The client goes away; the channel takes the next one
	close(fx.fd);
	for (int round = 0; round < PUMP_ROUNDS; round++) {
		wl_event_loop_dispatch(fx.loop, 0);
	}

	fx.fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	assert(fx.fd >= 0);
	struct sockaddr_un addr = {0};
	addr.sun_family = AF_UNIX;
	snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", SOCKET_PATH);
	if (connect(fx.fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
		perror("reconnect");
		ok = false;
	} else {
		send_line(&fx, "echo again\n");
		if (read_reply(&fx) == 0) {
			fprintf(stderr, "control: the channel did not accept a new client\n");
			ok = false;
		}
	}

	fixture_fini(&fx);

	if (!ok) {
		fprintf(stderr, "control: FAILED\n");
		return 1;
	}
	printf("control: lines in, lines out, on the compositor's loop\n");
	return 0;
}
