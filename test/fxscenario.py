"""The plumbing a scenario needs, so that a scenario is only its steps and its
assertions.

A scenario starts the compositor in its own runtime directory, drives it through
the control channel and reads the PPM captures. Everything here is deliberately
synchronous: a command answers when it has been applied, and a dump answers at
the commit of the frame it captured, so there is no sleep anywhere.

The steps are the ones a dwl scenario uses (`spawn_client`, `move`, `focus`,
`set_effects`, `set_wallpaper`, `dump`); what a compositor does not have, it does not pretend to
have — a dwl scenario that floats or resizes a window omits those steps here
because every window of umbrella is floating at the size its buffer has.
"""

import glob
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time


# The Vulkan loader finds its ICD manifests through XDG_DATA_HOME and
# XDG_DATA_DIRS. A scenario that points those at an empty tree so the menu and
# the bar see only its own .desktop entries would hide the GPU as well, so the
# manifests of the session the harness started in are kept here and handed to
# the compositor through VK_DRIVER_FILES
_VULKAN_ICDS = []
for _home in (os.environ.get("XDG_DATA_HOME"),):
    if _home:
        _VULKAN_ICDS += sorted(glob.glob(os.path.join(_home, "vulkan",
                                                      "icd.d", "*.json")))
for _base in (os.environ.get("XDG_DATA_DIRS")
              or "/usr/local/share:/usr/share").split(":"):
    if _base:
        _VULKAN_ICDS += sorted(glob.glob(os.path.join(_base, "vulkan",
                                                      "icd.d", "*.json")))


class ScenarioError(Exception):
    pass


class Channel:
    """The control channel, read up to the OK or the ERR that ends a reply.

    Same protocol on both ends: the compositor listens and is connected to with a
    path, a client connects to the harness and is accepted with a socket.

    The protocol is one line out and lines back until one starts with OK; what
    comes before that OK is the payload of a command that answers in parts, and
    `line()` is the same exchange read for a compositor that answers in one.
    Both harnesses use this class (the dwl one through its vendored copy), so the
    framing has one implementation.
    """

    def __init__(self, path=None, sock=None, timeout=20):
        if sock is None:
            sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            sock.settimeout(timeout)
            sock.connect(path)
        self.sock = sock
        self.buffer = b""

    def _reply(self, line, timeout=None):
        # A command that waits for a slow event (spawn_client with Firefox: the
        # real process starts long after the child of a shell line) asks for its
        # own timeout, and the channel goes back to the one it had.
        previous = self.sock.gettimeout()
        if timeout is not None:
            self.sock.settimeout(timeout)
        try:
            self.sock.sendall(line.encode() + b"\n")
            lines = []
            while True:
                while b"\n" not in self.buffer:
                    chunk = self.sock.recv(65536)
                    if not chunk:
                        raise ScenarioError(
                            "the channel closed during %r" % line)
                    self.buffer += chunk
                reply, self.buffer = self.buffer.split(b"\n", 1)
                reply = reply.decode()
                if reply.startswith("ERR"):
                    raise ScenarioError(
                        "the channel refused %r: %s" % (line, reply))
                if reply.startswith("OK"):
                    return lines, reply
                lines.append(reply)
        finally:
            if timeout is not None:
                self.sock.settimeout(previous)

    def command(self, line, timeout=None):
        """The payload lines a command answered with, before its OK."""
        return self._reply(line, timeout)[0]

    def line(self, line, timeout=None):
        """The whole reply line, `OK <command> <values>`, for a compositor that
        answers a command in one line and leaves the parsing to its caller."""
        return self._reply(line, timeout)[1]

    def ok(self, line, timeout=None):
        return self.command(line, timeout)

    def close(self):
        try:
            self.sock.close()
        except OSError:
            pass


class Compositor:
    """A running compositor and the captures taken from it."""

    def __init__(self, exe, width, height, renderer=None, args=None, bus=None,
                 runtime=None):
        # `runtime` is the `$XDG_RUNTIME_DIR` to start in, for a scenario that
        # puts something there before the compositor starts; fresh by default
        self.runtime = runtime if runtime is not None else tempfile.mkdtemp()
        os.chmod(self.runtime, 0o700)
        self.control_path = os.path.join(self.runtime, "control.sock")
        # The client's channel runs the other way round: this process listens and
        # the client connects, so the socket exists before the client is spawned
        # and there is nothing to retry
        self.client_control_path = os.path.join(self.runtime, "client.sock")
        self._client_listener = None
        self.client_channel = None

        env = dict(os.environ)
        env["XDG_RUNTIME_DIR"] = self.runtime
        env["UMBRELLA_CONTROL"] = self.control_path
        env["UMBRELLA_WIDTH"] = str(width)
        env["UMBRELLA_HEIGHT"] = str(height)
        if renderer is not None:
            env["WLR_RENDERER"] = renderer
        # the ICDs the loader would find through the session's XDG dirs, not
        # the scenario's empty ones
        if ("VK_DRIVER_FILES" not in env and "VK_ICD_FILENAMES" not in env
                and _VULKAN_ICDS):
            env["VK_DRIVER_FILES"] = ":".join(_VULKAN_ICDS)
        # Never the developer's own session bus: a compositor that answers for a
        # name there would take the notifications of the desktop this test is
        # running on. The default is an address with nothing on it, so a
        # session bus is a thing a scenario asks for (`bus=`, with a daemon of
        # its own) and not something it inherits
        env["DBUS_SESSION_BUS_ADDRESS"] = bus if bus is not None else \
            "unix:path=%s/bus" % self.runtime

        self.log_path = os.path.join(self.runtime, "log")
        self.log = open(self.log_path, "wb")
        # The arguments belong to the compositor: umbrella's fixture is its
        # default, wet's is `--test`, and neither harness should carry the
        # other's spelling
        self.process = subprocess.Popen([exe] + list(args or []), env=env,
                                        stdout=self.log, stderr=self.log)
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

    def spawn_client(self, command, control=False):
        """Starts a client. With `control`, it gets the channel to this process
        (`--control`), and `-c client_channel` talks to it."""
        if control:
            if self._client_listener is None:
                self._client_listener = socket.socket(socket.AF_UNIX,
                                                      socket.SOCK_STREAM)
                self._client_listener.bind(self.client_control_path)
                self._client_listener.listen(1)
            command += " --control %s" % self.client_control_path
        return self.ok("spawn_client %s" % command)

    def client_channel_open(self):
        """The channel to a spawned client, once it has connected. The client
        connects on its own startup, so accepting is what waits for it."""
        if self.client_channel is None:
            if self._client_listener is None:
                raise ScenarioError("no client was spawned with a control channel")
            conn, _ = self._client_listener.accept()
            conn.settimeout(20)
            self.client_channel = Channel(sock=conn)
        return self.client_channel

    def client_command(self, line):
        return self.client_channel_open().command(line)

    def _dump(self, command, output):
        self.capture_count += 1
        path = os.path.join(self.runtime, "capture-%d.ppm" % self.capture_count)
        self.ok("%s %s %s" % (command, output, path))
        return read_ppm(path)

    def dump(self, output="-"):
        """Renders one complete frame and returns it as a PPM image."""
        return self._dump("dump", output)

    def dump_partial(self, output="-"):
        """Renders a frame that keeps only the compositor's own damage: the
        pixels outside it are what earlier frames left there, which is how a
        partial render is looked at. `dump` full-damages the output and can only
        ever show a complete frame."""
        return self._dump("dump_partial", output)

    def wait_mapped(self, id, timeout=20):
        """Waits for a window, including one that does not exist yet.

        `wait_mapped` refuses an id the compositor has never heard of, and a
        second window of a client is made by the client's own connection a moment
        after the command that asked for it: on a loaded machine the channel gets
        there first, and a scenario that calls `ok("wait_mapped 2")` fails with
        "no client 2" instead of waiting.
        """
        deadline = time.monotonic() + timeout
        while True:
            try:
                return self.ok("wait_mapped %d" % id)
            except ScenarioError as error:
                if ("no client %d" % id) not in str(error):
                    raise
                if time.monotonic() > deadline:
                    raise
            time.sleep(0.01)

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
        if self._client_listener is not None:
            self._client_listener.close()
            self._client_listener = None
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


def region_pixels(image, rect):
    """(x, y, colour) for every pixel of an (x, y, w, h) rectangle."""
    x, y, width, height = rect
    if x < 0 or y < 0 or width <= 0 or height <= 0 or x + width > image["width"] \
            or y + height > image["height"]:
        raise ScenarioError("%dx%d at (%d, %d) is outside the %dx%d capture"
                            % (width, height, x, y, image["width"],
                               image["height"]))
    stride = image["width"] * 3
    for row in range(y, y + height):
        start = row * stride + x * 3
        for column in range(width):
            offset = start + column * 3
            yield x + column, row, image["pixels"][offset:offset + 3]


def check_region_equals(a, b, rect, label, max_delta=0):
    """Two captures agree inside a rectangle: at most `max_delta` per channel.
    Zero (the default) means identical, and one byte of difference is the
    finding."""
    worst = 0
    for (x, y, here), (_, _, there) in zip(region_pixels(a, rect),
                                           region_pixels(b, rect)):
        delta = max(abs(p - q) for p, q in zip(here, there))
        if delta > worst:
            worst = delta
            if worst > max_delta:
                raise ScenarioError("%s: (%d, %d) is %s against %s (%d apart, the"
                                    " limit is %d)"
                                    % (label, x, y, tuple(here), tuple(there),
                                       delta, max_delta))
    return worst


def region_metrics(a, b, rect):
    """The three numbers dwl's harness compares between two captures, so a
    ported scenario can use the same kind of limit: the mean absolute difference
    per channel (0-255), the worst difference on any channel, and the fraction
    of pixels that are off by more than 8 on some channel. The last one is what
    a mean hides: a few badly wrong pixels are a finding, a whole region that is
    1 LSB off is not."""
    total = 0
    channels = 0
    worst = 0
    off = 0
    pixels = 0
    for (_, _, here), (_, _, there) in zip(region_pixels(a, rect),
                                           region_pixels(b, rect)):
        deltas = [abs(p - q) for p, q in zip(here, there)]
        total += sum(deltas)
        channels += len(deltas)
        pixels += 1
        delta = max(deltas)
        if delta > worst:
            worst = delta
        if delta > 8:
            off += 1
    return {
        "mae": total / channels if channels else 0.0,
        "max_delta": worst,
        "frac_over_8": off / pixels if pixels else 0.0,
    }


def check_region_within(a, b, rect, label, mae=0.5, max_delta=12,
                        frac_over_8=0.001):
    """Two captures agree inside a rectangle within all three limits at once.

    Exact equality is for a state the compositor reproduces byte for byte; an
    effect that samples what it draws (a blur reads the pixels around it) lands
    a few LSB away from a full render, and dwl's harness compares it exactly
    this way. The limits have to be measured, not guessed: the comment at the
    call site says what the numbers are with the code in place and what they
    are with the behaviour removed."""
    metrics = region_metrics(a, b, rect)
    if (metrics["mae"] > mae or metrics["max_delta"] > max_delta
            or metrics["frac_over_8"] > frac_over_8):
        raise ScenarioError("%s: inside %s: MAE %.2f/%.2f, max_delta %d/%d, %.2f%%"
                            "/%.2f%% of pixels off by >8"
                            % (label, rect, metrics["mae"], mae,
                               metrics["max_delta"], max_delta,
                               100 * metrics["frac_over_8"],
                               100 * frac_over_8))
    return metrics


def check_regions_within(a, rect_a, b, rect_b, label, mae=0.5, max_delta=12,
                         frac_over_8=0.001):
    """Two rectangles, each in its own place, agree within all three limits.

    dwl's `regions_equal` compares a band beside a window's edge with a band in
    the middle of the same window: the edge gets the same pixels as the middle
    unless something in the compositor reaches inwards (a halo, a border drawn
    over the content, a wrong offscreen offset). `check_region_within` compares
    one rectangle of two captures; this one compares two rectangles of one
    capture, or of two, as long as they are the same shape. The limits have the
    same meaning and are measured the same way, at the call site."""
    if tuple(rect_a[2:]) != tuple(rect_b[2:]):
        raise ScenarioError("%s: %s and %s are not the same shape"
                            % (label, rect_a, rect_b))
    total = 0
    channels = 0
    worst = 0
    off = 0
    pixels = 0
    for (_, _, here), (_, _, there) in zip(region_pixels(a, rect_a),
                                           region_pixels(b, rect_b)):
        deltas = [abs(p - q) for p, q in zip(here, there)]
        total += sum(deltas)
        channels += len(deltas)
        pixels += 1
        delta = max(deltas)
        if delta > worst:
            worst = delta
        if delta > 8:
            off += 1
    metrics = {
        "mae": total / channels if channels else 0.0,
        "max_delta": worst,
        "frac_over_8": off / pixels if pixels else 0.0,
    }
    if (metrics["mae"] > mae or metrics["max_delta"] > max_delta
            or metrics["frac_over_8"] > frac_over_8):
        raise ScenarioError("%s: %s against %s: MAE %.2f/%.2f, max_delta %d/%d, "
                            "%.2f%%/%.2f%% of pixels off by >8"
                            % (label, rect_a, rect_b, metrics["mae"], mae,
                               metrics["max_delta"], max_delta,
                               100 * metrics["frac_over_8"],
                               100 * frac_over_8))
    return metrics


def region_mean_difference(a, b, rect):
    """The mean absolute difference per channel inside a rectangle, 0-255."""
    total = 0
    count = 0
    for (_, _, here), (_, _, there) in zip(region_pixels(a, rect),
                                           region_pixels(b, rect)):
        total += sum(abs(p - q) for p, q in zip(here, there))
        count += len(here)
    return total / count if count else 0.0


def region_stats(image, rect):
    """The per-channel numbers that describe what is inside a rectangle: the
    mean (which colour is there), the standard deviation (how much it varies
    from pixel to pixel) and the peak-to-peak range. A blur of a checkerboard is
    a region with a mean between the two colours, a small deviation and a small
    range; a stale or missing blur keeps the cells, and one Kawase pass instead
    of three leaves a wider spread. dwl's harness asserts on exactly these."""
    count = 0
    sums = [0.0, 0.0, 0.0]
    squares = [0.0, 0.0, 0.0]
    low = [255, 255, 255]
    high = [0, 0, 0]
    for _, _, colour in region_pixels(image, rect):
        count += 1
        for i in range(3):
            value = colour[i]
            sums[i] += value
            squares[i] += value * value
            low[i] = min(low[i], value)
            high[i] = max(high[i], value)
    if count == 0:
        raise ScenarioError("the rectangle %s is empty" % (rect,))
    means = [s / count for s in sums]
    stds = [max(0.0, squares[i] / count - means[i] * means[i]) ** 0.5
            for i in range(3)]
    return {
        "mean": means,
        "std": stds,
        "range": [high[i] - low[i] for i in range(3)],
    }


def check_region_stats(image, rect, label, mean_min=None, mean_max=None,
                       std_max=None, range_max=None):
    """What the pixels inside a rectangle are made of, not what they were:
    dwl's `region_stats`. The limits describe the effect (a blur has a mean
    between the pattern's colours and a small spread) rather than a golden image,
    so they survive a driver change that shifts the output by a few LSB."""
    stats = region_stats(image, rect)
    problems = []
    for channel, name in enumerate("rgb"):
        if mean_min is not None and stats["mean"][channel] < mean_min[channel]:
            problems.append("mean %s %.1f below %.1f"
                            % (name, stats["mean"][channel], mean_min[channel]))
        if mean_max is not None and stats["mean"][channel] > mean_max[channel]:
            problems.append("mean %s %.1f above %.1f"
                            % (name, stats["mean"][channel], mean_max[channel]))
        if std_max is not None and stats["std"][channel] > std_max[channel]:
            problems.append("std %s %.1f above %.1f"
                            % (name, stats["std"][channel], std_max[channel]))
        if range_max is not None and stats["range"][channel] > range_max[channel]:
            problems.append("range %s %d above %d"
                            % (name, stats["range"][channel], range_max[channel]))
    if problems:
        raise ScenarioError("%s: inside %s: %s" % (label, rect,
                                                    "; ".join(problems)))
    return stats


def check_region_differs(a, b, rect, label, minimum=1.0):
    """Two captures disagree inside a rectangle by at least `minimum` on
    average. A mean, not a count: a few pixels of antialiasing at the edge of a
    moved window are not a change, a repainted interior is."""
    mean = region_mean_difference(a, b, rect)
    if mean < minimum:
        raise ScenarioError("%s: the mean difference inside %s is %.2f, expected"
                            " at least %.2f" % (label, rect, mean, minimum))
    return mean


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
