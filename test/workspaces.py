#!/usr/bin/env python3
"""`workspace <n>` and Super+<n>: a window is on one workspace, one is on screen.

The point of the model is exclusivity — a window belongs to exactly one
workspace — so two windows, one per workspace, must never be visible together,
and the workspace that is shown must be laid out as if the others were not there
at all. That is what separates this from dwl's tags, where a window can be on
several tag sets at once and the sets can be shown in combination.

The sequence walks one window through the states:

* one window on workspace 1, tiled: it fills the output, so its border is at the
  output's corner;
* workspace 2: green everywhere — an empty workspace, not an empty window list;
* back on 1: the window again, in the same place;
* a second window maps on 1, so the two tile (master plus stack), and
  Super+Shift+2 sends the focused one away: the first window is alone again and
  fills the output, which it would not do if the hidden one were still counted;
* workspace 2: the second window is there, alone, and the first one is not drawn
  over it — if the hidden windows still rendered, this is where they would show;
* Super+Shift+1 brings the second one home to 1 and leaves the view on 2, which
  is now empty; on 1 both tile again, with the focus on the first — the window
  that never moved, which is why it has the master column.

Every check would be wrong under a tag-like model: a window on two tag sets, or
a tag set shown alongside another, leaves two windows on screen where these
assertions want one, or one fill where they want two.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fxscenario as fx
from fxscenario import check_pixel

EXE = os.path.abspath(sys.argv[1])
CLIENT = os.path.abspath(sys.argv[2])

WIDTH, HEIGHT = 800, 600
WIN_W, WIN_H = 200, 150
# The master column is 55% of the output's width, as in dwl's tile()
MASTER = int(WIDTH * 0.55)
STACK_X = MASTER + 4

BACKGROUND = (0, 255, 0)
WHITE = (255, 255, 255)
FOCUSED = (0, 84, 120)
UNFOCUSED = (68, 68, 68)


def main():
    with fx.Compositor(EXE, WIDTH, HEIGHT) as compositor:
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 1")
        compositor.ok("layout tile")
        one = compositor.dump("-")
        check_pixel(one, 1, 1, "the only window's border on workspace 1",
                    want=FOCUSED)
        check_pixel(one, 400, 300, "the only window filling the output",
                    want=WHITE)

        if compositor.ok("workspace") != ["workspace 1"]:
            raise fx.ScenarioError("the WM did not start on workspace 1")

        compositor.ok("workspace 2")
        empty = compositor.dump("-")
        check_pixel(empty, 1, 1, "workspace 2, where nothing is",
                    want=BACKGROUND)
        check_pixel(empty, 400, 300, "workspace 2 in the middle",
                    want=BACKGROUND)

        compositor.ok("workspace 1")
        back = compositor.dump("-")
        check_pixel(back, 1, 1, "the window after coming back to workspace 1",
                    want=FOCUSED)
        check_pixel(back, 400, 300, "the window in the middle again",
                    want=WHITE)

        # The second window maps on the workspace on screen, and the two tile:
        # the newest takes the master column, the first is stacked
        compositor.ok("spawn_client %s --size %dx%d --color ffffff"
                      % (CLIENT, WIN_W, WIN_H))
        compositor.ok("wait_mapped 2")
        tiled = compositor.dump("-")
        check_pixel(tiled, 1, 1, "the master window's border", want=FOCUSED)
        check_pixel(tiled, STACK_X, 1, "the stacked window's border",
                    want=UNFOCUSED)

        # And Super+Shift+2 sends the master away: the one left takes the whole
        # output, which it only does if the hidden window left the layout
        compositor.ok("key shift+2")
        alone = compositor.dump("-")
        check_pixel(alone, 1, 1, "the window left on workspace 1",
                    want=FOCUSED)
        check_pixel(alone, 400, 300, "the window left on workspace 1, filling "
                    "the output", want=WHITE)
        # No border in the middle of the output: the window that left took the
        # split with it, and the one left is 800 wide, not 440
        check_pixel(alone, MASTER - 2, 300, "the split the sent window left",
                    want=WHITE)

        compositor.ok("workspace 2")
        away = compositor.dump("-")
        check_pixel(away, 1, 1, "the window sent to workspace 2",
                    want=FOCUSED)
        check_pixel(away, 400, 300, "the window sent to workspace 2, alone",
                    want=WHITE)

        # Sent home, and the view stays where it was — as i3, sway and labwc do,
        # and as dwl's tag() does: the window leaves this workspace empty
        compositor.ok("key shift+1")
        sent = compositor.dump("-")
        check_pixel(sent, 400, 300, "the workspace the window was sent from",
                    want=BACKGROUND)

        # Home again: both tile on 1, and the focus stayed with the window that
        # never moved — so it has the master column
        compositor.ok("workspace 1")
        home = compositor.dump("-")
        check_pixel(home, 1, 1, "the window that did not move", want=FOCUSED)
        check_pixel(home, STACK_X, 1, "the window that came back",
                    want=UNFOCUSED)
        check_pixel(home, 400, 300, "the master window's content", want=WHITE)
        check_pixel(home, MASTER - 2, 300, "the split, back with both windows",
                    want=FOCUSED)
        check_pixel(home, STACK_X + 40, 100, "the stacked window's content",
                    want=WHITE)

    print("workspaces: a window is on one, and switching shows that one alone")
    return 0


if __name__ == "__main__":
    sys.exit(fx.run("workspaces", main))
