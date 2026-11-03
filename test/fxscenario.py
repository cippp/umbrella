"""The plumbing a scenario needs, so that a scenario is only its steps and its
assertions.

A scenario starts the compositor in its own runtime directory, drives it through
the control channel and reads the PPM captures. Everything here is deliberately
synchronous: a command answers when it has been applied, and a dump answers at
the commit of the frame it captured, so there is no sleep anywhere.

The steps are the ones a dwl scenario uses (`spawn_client`, `move`, `focus`,
`set_effects`, `dump`); what a compositor does not have, it does not pretend to
have — a dwl scenario that floats or resizes a window omits those steps here
because every window of fx-test is floating at the size its buffer has.
"""

import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time


class ScenarioError(Exception):
    pass


class Channel:
    """The control channel, read up to the OK or the ERR that ends a reply."""

    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(20)
        self.sock.connect(path)
        self.buffer = b""

    def command(self, line):
        self.sock.sendall(line.encode() + b"\n")
        lines = []
        while True:
            while b"\n" not in self.buffer:
                chunk = self.sock.recv(65536)
                if not chunk:
                    raise ScenarioError("the channel closed during %r" % line)
                self.buffer += chunk
            reply, self.buffer = self.buffer.split(b"\n", 1)
            reply = reply.decode()
            if reply.startswith("ERR"):
                raise ScenarioError("the compositor refused %r: %s" % (line, reply))
            if reply.startswith("OK "):
                return lines
            lines.append(reply)

    def ok(self, line):
        return self.command(line)


class Compositor:
    """A running compositor and the captures taken from it."""

    def __init__(self, exe, width, height, renderer=None):
        self.runtime = tempfile.mkdtemp()
        os.chmod(self.runtime, 0o700)
        self.control_path = os.path.join(self.runtime, "control.sock")

        env = dict(os.environ)
        env["XDG_RUNTIME_DIR"] = self.runtime
        env["FX_TEST_CONTROL"] = self.control_path
        env["FX_TEST_WIDTH"] = str(width)
        env["FX_TEST_HEIGHT"] = str(height)
        if renderer is not None:
            env["WLR_RENDERER"] = renderer

        self.log_path = os.path.join(self.runtime, "log")
        self.log = open(self.log_path, "wb")
        self.process = subprocess.Popen([exe], env=env, stdout=self.log,
                                        stderr=self.log)
        self.channel = None
        self.capture_count = 0

        try:
            self._wait_for_socket()
            self.channel = Channel(self.control_path)
        except Exception:
            self.close()
            raise

    def _wait_for_socket(self):
        deadline = time.monotonic() + 10
        while not os.path.exists(self.control_path):
            if self.process.poll() is not None:
                raise ScenarioError("the compositor exited: %s"
                                    % self.log_tail())
            if time.monotonic() > deadline:
                raise ScenarioError("the control socket never appeared")
            time.sleep(0.02)

    def ok(self, line):
        return self.channel.ok(line)

    def command(self, line):
        return self.channel.command(line)

    def outputs(self):
        names = []
        for line in self.ok("outputs"):
            if line.startswith("output "):
                names.append(line.split()[1])
        return names

    def dump(self, output="-"):
        """Renders one frame and returns it as a PPM image."""
        self.capture_count += 1
        path = os.path.join(self.runtime, "capture-%d.ppm" % self.capture_count)
        self.ok("dump %s %s" % (output, path))
        return read_ppm(path)

    def log_tail(self):
        try:
            with open(self.log_path, "rb") as f:
                return f.read().decode(errors="replace")[-2000:]
        except OSError:
            return "(no log)"

    def close(self):
        if self.channel is not None:
            try:
                self.ok("quit")
            except OSError:
                pass
            self.channel = None
        try:
            self.process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.process.kill()
            self.process.wait()
        status = self.process.returncode
        self.log.close()
        tail = self.log_tail()
        shutil.rmtree(self.runtime, ignore_errors=True)
        if status != 0:
            raise ScenarioError("the compositor exited with %d\n%s"
                                % (status, tail))

    def __enter__(self):
        return self

    def __exit__(self, kind, value, traceback):
        if kind is None:
            self.close()
        else:
            # The scenario raised: keep its error, just stop the compositor
            if self.channel is not None:
                try:
                    self.ok("quit")
                except (OSError, ScenarioError):
                    self.process.kill()
                self.channel = None
            self.process.wait(timeout=10)
            self.log.close()
            shutil.rmtree(self.runtime, ignore_errors=True)
        return False


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    magic, dims, maxval = data.split(b"\n", 3)[:3]
    if magic != b"P6" or maxval != b"255":
        raise ScenarioError("%s is not a P6 PPM" % path)
    width, height = (int(v) for v in dims.split(b" "))
    pixels = data[len(magic) + len(dims) + len(maxval) + 3:]
    if len(pixels) != width * height * 3:
        raise ScenarioError("%s is %d bytes, expected %d"
                            % (path, len(pixels), width * height * 3))
    return {"width": width, "height": height, "pixels": pixels}


def pixel(image, x, y):
    width, height = image["width"], image["height"]
    if not (0 <= x < width and 0 <= y < height):
        raise ScenarioError("(%d, %d) is outside the %dx%d capture"
                            % (x, y, width, height))
    offset = (y * width + x) * 3
    return tuple(image["pixels"][offset:offset + 3])


def check_pixel(image, x, y, label, want=None, low=None, high=None):
    """One assertion on one pixel: an exact colour, or a range per channel."""
    got = pixel(image, x, y)
    if want is not None:
        if any(abs(a - b) > 12 for a, b in zip(got, want)):
            raise ScenarioError("%s: (%d, %d) is %s, expected %s"
                                % (label, x, y, got, want))
        return
    if low is not None and any(a < b for a, b in zip(got, low)):
        raise ScenarioError("%s: (%d, %d) is %s, below %s" % (label, x, y, got, low))
    if high is not None and any(a > b for a, b in zip(got, high)):
        raise ScenarioError("%s: (%d, %d) is %s, above %s" % (label, x, y, got, high))


def differing_pixels(a, b):
    """How many pixels two captures of the same size disagree about."""
    if (a["width"], a["height"]) != (b["width"], b["height"]):
        raise ScenarioError("the captures are %dx%d and %dx%d, they cannot be"
                            " compared" % (a["width"], a["height"],
                                           b["width"], b["height"]))
    pa, pb = a["pixels"], b["pixels"]
    return sum(1 for i in range(0, len(pa), 3) if pa[i:i + 3] != pb[i:i + 3])


def check_differs(a, b, label, minimum=1):
    count = differing_pixels(a, b)
    if count < minimum:
        raise ScenarioError("%s: the captures are the same picture (%d pixels"
                            " differ, expected at least %d)"
                            % (label, count, minimum))
    return count


def check_equal(a, b, label):
    """Exactly equal, not nearly: the same state reached another way has to give
    the same pixels, and one byte of difference is the finding."""
    count = differing_pixels(a, b)
    if count != 0:
        for i in range(0, len(a["pixels"]), 3):
            if a["pixels"][i:i + 3] != b["pixels"][i:i + 3]:
                offset = i // 3
                x, y = offset % a["width"], offset // a["width"]
                raise ScenarioError("%s: %d pixels differ, the first at (%d, %d):"
                                    " %s against %s"
                                    % (label, count, x, y,
                                       tuple(a["pixels"][i:i + 3]),
                                       tuple(b["pixels"][i:i + 3])))


def run(name, main):
    """Entry point: the scenario prints one line, or one error and a status."""
    try:
        return main()
    except ScenarioError as error:
        print("%s: %s" % (name, error), file=sys.stderr)
        return 1
