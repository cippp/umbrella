#!/usr/bin/env python3
"""The focus scenario: two windows, two outputs, and the decoration that says
who has the focus.

The border is the whole feedback a focus change has, and the shadow is the
effect that has to follow the window: the point is that both are on the right
output, that the unfocused window does not get the focused decoration, and that
the content of neither window is touched by the swap.

Everything is driven through the control channel, so there is no sleep and no
retry: a dump answers when the frame it captured has been committed.
"""

import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 400, 300
WIN_W, WIN_H = 120, 80
SHADOW_SIGMA = 10
SHADOW_RADIUS = 6

# The colours are the compositor's, not a choice of the scenario: a window's
# border is blue when it has the focus and grey when it does not, and the
# background is solid green.
BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)


def fail(message):
    print("focus: %s" % message, file=sys.stderr)
    sys.exit(1)


class Channel:
    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(20)
        self.sock.connect(path)
        self.buffer = b""

    def command(self, line):
        """Sends one command and returns its reply lines, without the final OK.
        A reply is read until an OK or an ERR line: a command can have something
        to report (`outputs`, `set_effects`), and the sentinel is what says the
        reply is complete."""
        self.sock.sendall(line.encode() + b"\n")
        lines = []
        while True:
            while b"\n" not in self.buffer:
                chunk = self.sock.recv(65536)
                if not chunk:
                    fail("the channel closed during %r" % line)
                self.buffer += chunk
            reply, self.buffer = self.buffer.split(b"\n", 1)
            reply = reply.decode()
            if reply.startswith("ERR"):
                fail("the compositor refused %r: %s" % (line, reply))
            if reply.startswith("OK "):
                return lines
            lines.append(reply)


def ok(channel, line):
    return channel.command(line)


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, dims, maxval = data.split(b"\n", 3)[:3]
    if magic != b"P6" or maxval != b"255":
        fail("%s is not a P6 PPM" % path)
    width, height = (int(v) for v in dims.split(b" "))
    pixels = data[len(magic) + len(dims) + len(maxval) + 3:]
    if len(pixels) != width * height * 3:
        fail("%s is %d bytes, expected %d" % (path, len(pixels),
                                             width * height * 3))
    return width, height, pixels


def pixel(image, x, y):
    width, height, pixels = image
    if not (0 <= x < width and 0 <= y < height):
        fail("(%d, %d) is outside the %dx%d capture" % (x, y, width, height))
    offset = (y * width + x) * 3
    return tuple(pixels[offset:offset + 3])


def near(image, x, y, want, tolerance=12):
    got = pixel(image, x, y)
    if any(abs(a - b) > tolerance for a, b in zip(got, want)):
        return False, "(%d, %d) is %s, expected %s" % (x, y, got, want)
    return True, ""


def main():
    runtime = tempfile.mkdtemp()
    os.chmod(runtime, 0o700)
    control_path = os.path.join(runtime, "control.sock")

    env = dict(os.environ)
    env["XDG_RUNTIME_DIR"] = runtime
    env["FX_TEST_CONTROL"] = control_path
    env["FX_TEST_WIDTH"] = str(WIDTH)
    env["FX_TEST_HEIGHT"] = str(HEIGHT)

    log = open(os.path.join(runtime, "log"), "wb")
    compositor = subprocess.Popen([EXE], env=env, stdout=log, stderr=log)

    def cleanup():
        if compositor.poll() is None:
            compositor.kill()
            compositor.wait()
        log.close()
        shutil.rmtree(runtime, ignore_errors=True)

    try:
        deadline = time.monotonic() + 10
        while not os.path.exists(control_path):
            if compositor.poll() is not None:
                with open(os.path.join(runtime, "log"), "rb") as f:
                    fail("the compositor exited: %s" % f.read().decode(
                        errors="replace")[-2000:])
            if time.monotonic() > deadline:
                fail("the control socket never appeared")
            time.sleep(0.02)

        channel = Channel(control_path)

        # The second output goes to the right of the first one, so a window at
        # x=440 is on the second and its local column is 40
        ok(channel, "add_output %d %d" % (WIDTH, HEIGHT))
        outputs = ok(channel, "outputs")
        # The list comes newest first, and the output from the environment is the
        # first one the compositor ever created
        names = [line.split()[1] for line in outputs if line.startswith("output ")]
        if len(names) != 2:
            fail("expected two outputs, got %r" % outputs)
        first, second = sorted(names)

        ok(channel, "set_effects shadow %d radius %d"
           % (SHADOW_SIGMA, SHADOW_RADIUS))

        ok(channel, "spawn_client %s --size %dx%d --color ffffff"
           % (CLIENT, WIN_W, WIN_H))
        ok(channel, "wait_mapped 1")
        ok(channel, "move 1 40 40")

        ok(channel, "spawn_client %s --size %dx%d --color ffffff"
           % (CLIENT, WIN_W, WIN_H))
        ok(channel, "wait_mapped 2")
        ok(channel, "move 2 %d 40" % (WIDTH + 40))

        # A: focused, B: not
        ok(channel, "focus 1")
        a1 = os.path.join(runtime, "a1.ppm")
        a2 = os.path.join(runtime, "a2.ppm")
        ok(channel, "dump %s %s" % (first, a1))
        ok(channel, "dump %s %s" % (second, a2))

        # and the other way round
        ok(channel, "focus 2")
        b1 = os.path.join(runtime, "b1.ppm")
        b2 = os.path.join(runtime, "b2.ppm")
        ok(channel, "dump %s %s" % (first, b1))
        ok(channel, "dump %s %s" % (second, b2))

        # The same state with the shadow off: the pixel that was dimmed has to be
        # the background again. A shadow that is there and a background that was
        # never touched are the same picture, and only the difference tells them
        # apart.
        ok(channel, "focus 1")
        ok(channel, "set_effects shadow 0")
        c1 = os.path.join(runtime, "c1.ppm")
        ok(channel, "dump %s %s" % (first, c1))

        ok(channel, "quit")
        compositor.wait(timeout=10)
        if compositor.returncode != 0:
            fail("the compositor exited with %d" % compositor.returncode)

        images = {name: read_ppm(path) for name, path in
                  (("a1", a1), ("a2", a2), ("b1", b1), ("b2", b2), ("c1", c1))}
        for name, image in images.items():
            if image[:2] != (WIDTH, HEIGHT):
                fail("%s is %dx%d, expected %dx%d"
                     % (name, image[0], image[1], WIDTH, HEIGHT))

        # Window A on the first output, at (40, 40), 120x80, with a 4 px border.
        # The border's outer edge is (36, 36), so (37, 80) is inside it.
        border_x, border_y = 40 - 4 + 1, 80
        content_x, content_y = 100, 80
        # Just outside the border, where only the shadow can be: 2 px out, close
        # enough that the falloff is still visible
        shadow_x, shadow_y = 40 - 4 - 2, 80
        corner = (10, 10)

        checks = [
            # --- A has the focus -------------------------------------------------
            ("A focused: its border is the focus colour", "a1", border_x, border_y,
             (0, 84, 120)),
            ("A focused: the content is untouched", "a1", content_x, content_y, WHITE),
            ("A focused: the shadow falls outside the border", "a1", shadow_x,
             shadow_y, None),
            ("A focused: away from the window the background is clean", "a1",
             corner[0], corner[1], BACKGROUND),
            # --- B does not have it ----------------------------------------------
            ("B unfocused: its border is the normal colour", "a2", border_x,
             border_y, (68, 68, 68)),
            ("B unfocused: the content is untouched", "a2", content_x, content_y,
             WHITE),
            # --- and the swap ----------------------------------------------------
            ("after the swap A's border is the normal colour", "b1", border_x,
             border_y, (68, 68, 68)),
            ("after the swap A's content is still untouched", "b1", content_x,
             content_y, WHITE),
            ("after the swap B's border is the focus colour", "b2", border_x,
             border_y, (0, 84, 120)),
            ("after the swap B's content is still untouched", "b2", content_x,
             content_y, WHITE),
            ("after the swap the shadow is on the focused window", "b2", shadow_x,
             shadow_y, None),
            # --- and neither output sees the other's window -----------------------
            ("the far end of the second output is clean", "b2", 200, 250, BACKGROUND),
            ("the far end of the first output is clean", "b1", 200, 250, BACKGROUND),
            # --- the shadow is the effect, and it can be taken away --------------
            ("with the shadow off that pixel is the background again", "c1",
             shadow_x, shadow_y, BACKGROUND),
            ("the border survives the shadow going away", "c1", border_x, border_y,
             (0, 84, 120)),
            ("the content is untouched by the shadow going away", "c1",
             content_x, content_y, WHITE),
        ]

        for label, name, x, y, want in checks:
            image = images[name]
            if want is None:
                # A shadow over the green background: black at some alpha, so
                # the green is dimmer and the other two channels stay at zero
                got = pixel(image, x, y)
                if got[0] > 20 or got[2] > 20:
                    fail("%s: (%d, %d) is %s, expected a darkened background"
                         % (label, x, y, got))
                # 255 is the untouched background; the falloff at this distance
                # is a few percent, so "darker than the background" is the whole
                # claim being checked here
                if got[1] >= 250:
                    fail("%s: (%d, %d) is %s, the shadow is missing"
                         % (label, x, y, got))
                continue
            passed, why = near(image, x, y, want)
            if not passed:
                fail("%s: %s" % (label, why))

        print("focus: two outputs, the border and the shadow follow the focus")
        return 0
    finally:
        cleanup()


if __name__ == "__main__":
    sys.exit(main())
