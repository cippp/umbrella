#!/bin/sh
# The smallest thing that can be wrong about a compositor: it starts, it answers
# on the control socket, and it leaves when it is told to.
#
# Everything is in a temporary runtime dir, so the test does not touch the real
# session's socket and two runs at once cannot collide.
set -eu

exe=$1
toplevel=$2
tmp=$(mktemp -d)
pid=

cleanup() {
	if [ -n "$pid" ]; then
		kill "$pid" 2>/dev/null || true
	fi
	rm -rf "$tmp"
}
trap cleanup EXIT

export XDG_RUNTIME_DIR="$tmp"
chmod 700 "$tmp"
export UMBRELLA_CONTROL="$tmp/control.sock"
export UMBRELLA_WIDTH=320
export UMBRELLA_HEIGHT=200

"$exe" >"$tmp/log" 2>&1 &
pid=$!

wait_for() {
	# wait_for <description> <command...>
	what=$1
	shift
	i=0
	while ! "$@"; do
		i=$((i + 1))
		if [ "$i" -gt 200 ]; then
			echo "smoke: $what" >&2
			cat "$tmp/log" >&2
			exit 1
		fi
		sleep 0.05
	done
}

socket_exists() {
	[ -S "$UMBRELLA_CONTROL" ]
}
compositor_running() {
	kill -0 "$pid" 2>/dev/null
}

wait_for "the compositor never created the control socket" socket_exists

python3 - "$UMBRELLA_CONTROL" "$toplevel" "$tmp/dump.ppm" <<'PY'
import socket, sys, time

sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
sock.settimeout(10)
sock.connect(sys.argv[1])
buf = b""


def command(line, expect):
    """Send one command and read replies until `expect` shows up. Some commands
    answer later (spawn_client when the window exists, settle at the next frame),
    so waiting for the answer is the only correct thing to do."""
    global buf
    sock.sendall(line.encode() + b"\n")
    deadline = time.monotonic() + 10
    while expect not in buf:
        if time.monotonic() > deadline:
            sys.exit("smoke: no reply matching %r to %r, got %r"
                     % (expect, line, buf))
        chunk = sock.recv(4096)
        if not chunk:
            sys.exit("smoke: the channel closed during %r" % line)
        buf += chunk
    while b"\n" in buf:
        reply, buf = buf.split(b"\n", 1)
        if reply.startswith(b"ERR"):
            sys.exit("smoke: error reply to %r: %r" % (line, reply))
    return None


# The output the scenario asked for, and a scene that has it
command("outputs", b"OK outputs")

# A real client with an xdg toplevel: the ACK carries its id, so a scenario can
# talk about the window
command("spawn_client %s" % sys.argv[2], b"OK spawn_client 1")

# And a frame that is actually committed after all of it
command("settle", b"OK settle")

# Scenario commands: a window can be placed, the effects can be switched on
# without a rebuild, and a frame can be written out
command("move 1 10 20", b"OK move")
command("set_effects blur 2 6 shadow 8 radius 4", b"OK set_effects")
command("set_effects", b"blur 2 6")
command("dump_framebuffer - %s" % sys.argv[3], b"OK dump_framebuffer")

command("quit", b"OK quit")
PY

# The capture is a PPM of the output the scenario asked for: the header says so,
# and the pixel data has to be all there
python3 - "$tmp/dump.ppm" 320 200 <<'PY'
import sys

path, want_w, want_h = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
with open(path, "rb") as f:
    data = f.read()
magic, dims, maxval = data.split(b"\n", 3)[:3]
if magic != b"P6" or maxval != b"255":
    sys.exit("smoke: %s is not a P6 PPM" % path)
w, h = (int(v) for v in dims.split(b" "))
if (w, h) != (want_w, want_h):
    sys.exit("smoke: the dump is %dx%d, the output is %dx%d"
             % (w, h, want_w, want_h))
if len(data) != len(magic) + len(dims) + len(maxval) + 3 + w * h * 3:
    sys.exit("smoke: the dump is truncated")
PY

# It has to leave by itself: a compositor that answers but never terminates
# would make every scenario's cleanup a kill
if compositor_running; then
	i=0
	while compositor_running; do
		i=$((i + 1))
		if [ "$i" -gt 200 ]; then
			echo "smoke: the compositor did not exit after quit" >&2
			cat "$tmp/log" >&2
			exit 1
		fi
		sleep 0.05
	done
fi

status=0
wait "$pid" || status=$?
pid=
if [ "$status" -ne 0 ]; then
	echo "smoke: the compositor exited with status $status" >&2
	cat "$tmp/log" >&2
	exit 1
fi

echo "smoke: the compositor starts, answers on the channel and leaves"
