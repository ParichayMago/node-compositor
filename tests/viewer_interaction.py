#!/usr/bin/env python3
"""Drives the viewer and its node palette with real pointer input and checks what they draw
and which cursor they show, that a mask painted on the canvas keeps a blend to where the
brush went, that a graph comes back from the file it is saved to, and that what it makes of
an image larger than the canvas is exported whole.

Run through `make test`, which supplies a headless X display.
"""

import base64
import ctypes
import json
import math
import os
import re
import subprocess
import sys
import tempfile
import time
from fractions import Fraction

import gi

gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf, GLib  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
VIEWER = os.path.join(ROOT, "build", "viewer")
IMAGE = os.path.join(ROOT, "fixtures", "still.png")
IMAGE_W, IMAGE_H = 144, 96
ZOOM_STEP = 1.2
PALETTE_W = 152
ITEM_X = 16 - PALETTE_W  # the palette's nodes, in canvas coordinates...
IMAGE_Y, ITEM_Y, COLOR_Y, PREVIEW_Y = 44, 96, 148, 264  # ...of which the Blend node is the one most checks use
NODE_W, NODE_H, NODE_RADIUS = 120, 40, 6
COLOR_H = 104  # a Color node is taller than the others, to hold its three sliders
NODE_EDGE = bytes((0x7A, 0x80, 0x8A))  # outline of a node on the canvas
NODE_LIT = bytes((0xFF, 0xFF, 0xFF))  # its outline under the pointer
NODE_PICKED = bytes((0xFF, 0xD1, 0x66))  # its outline once pressed, when Delete would remove it
PICKED_W = 3  # how wide that outline is, where the others are 1
PORT_R = 5  # radius of the dots on a node's left and right edges
OUTPUT = 2  # the number of a node's output dot, after its two inputs
DOT = bytes((0xAE, 0xB4, 0xBF))
DOT_LIT = bytes((0xFF, 0xD1, 0x66))  # a dot that a wire would come out of or go into
SLIDER_X, SLIDER_Y = 10, 32  # where the track of a Blend node's slider starts, a pixel a percent
SETTING_Y, SETTING_ROW = 47, 24  # the track of a Color node's first slider, and how far down the next is
SETTINGS = ("brightness", "contrast", "saturation")  # what those sliders set, from the top
KNOB = bytes((0xEC, 0xEC, 0xEC))  # the knob on a slider's track
KNOB_LIT = DOT_LIT  # the knob under the pointer or in its grip
FIGURE_X, FIGURE_Y = 77, 7  # the corner of the box that a Blend node's strength is typed into
BUTTON = (69, 15)  # the middle of the button that opens a Blend node's menu of modes
MENU_X, MENU_Y, MENU_W, MENU_ROW = 6, 25, 84, 20  # where that menu opens, and the size of a mode in it
MODES = ("normal", "multiply", "screen")  # in the menu's order
FLAG = bytes((0x1C, 0x1D, 0x20))  # behind the names of a Blend node's inputs, above and below it
FLAG_REACH = 13  # how far above and below the node those flags reach
GRAPH_Y = 316  # how far down the palette its nodes end, and what it shows of the graph begins
COMMAND_Y, COMMAND_ROW = 368, 30  # the first of the buttons there, and how far down the next is
COMMANDS = ("open", "save", "save as", "export")  # what those buttons do, from the top
MASK_Y = 526  # the first of the buttons under those, which are for a Blend node's mask
MASK_COMMANDS = ("paint", "show", "remove")
BRUSHES = (2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256)  # how far across a brush can be
BRUSH = 32  # how far across the brush that paints a mask is, until told otherwise
BRUSH_Y = 632  # how far down the palette the track of the slider for that is


def xdo(*args):
    return subprocess.run(
        ["xdotool", *map(str, args)], check=True, capture_output=True, text=True
    ).stdout.strip()


class XFixesCursorImage(ctypes.Structure):
    _fields_ = [
        ("x", ctypes.c_short),
        ("y", ctypes.c_short),
        ("width", ctypes.c_ushort),
        ("height", ctypes.c_ushort),
        ("xhot", ctypes.c_ushort),
        ("yhot", ctypes.c_ushort),
        ("cursor_serial", ctypes.c_ulong),
        ("pixels", ctypes.POINTER(ctypes.c_ulong)),
        ("atom", ctypes.c_ulong),
        ("name", ctypes.c_char_p),
    ]


class XClientMessageEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p),
        ("window", ctypes.c_ulong),
        ("message_type", ctypes.c_ulong),
        ("format", ctypes.c_int),
        ("data", ctypes.c_long * 5),
        ("room", ctypes.c_long * 24),  # for the largest event there is, which Xlib may read
    ]


class Cursor:
    """Reads the name of the cursor the X server is showing, and asks windows to close."""

    def __init__(self):
        self.x11 = ctypes.CDLL("libX11.so.6")
        self.xfixes = ctypes.CDLL("libXfixes.so.3")
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XFree.argtypes = [ctypes.c_void_p]
        self.xfixes.XFixesGetCursorImage.restype = ctypes.POINTER(XFixesCursorImage)
        self.xfixes.XFixesGetCursorImage.argtypes = [ctypes.c_void_p]
        self.display = self.x11.XOpenDisplay(None)

    def ask_to_close(self, wid):
        """Ask a window to close, as a window manager does when its close button is pressed."""
        self.x11.XInternAtom.restype = ctypes.c_ulong
        self.x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        self.x11.XSendEvent.argtypes = [
            ctypes.c_void_p,
            ctypes.c_ulong,
            ctypes.c_int,
            ctypes.c_long,
            ctypes.POINTER(XClientMessageEvent),
        ]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        event = XClientMessageEvent(
            type=33,  # ClientMessage
            window=int(wid),
            message_type=self.x11.XInternAtom(self.display, b"WM_PROTOCOLS", False),
            format=32,
        )
        event.data[0] = self.x11.XInternAtom(self.display, b"WM_DELETE_WINDOW", False)
        self.x11.XSendEvent(self.display, int(wid), False, 0, ctypes.byref(event))
        self.x11.XFlush(self.display)

    def name(self):
        image = self.xfixes.XFixesGetCursorImage(self.display)
        name = (image.contents.name or b"").decode()
        self.x11.XFree(image)
        return name

    def expect(self, hand, what):
        deadline = time.monotonic() + 2
        while True:
            name = self.name()
            if name == hand:
                return
            if time.monotonic() > deadline:
                raise AssertionError(f"{what}: expected cursor {hand!r}, found {name!r}")
            time.sleep(0.02)

    def expect_plain(self, what):
        """Neither hand is showing."""
        deadline = time.monotonic() + 2
        while self.name() in ("grab", "grabbing"):
            assert time.monotonic() < deadline, f"{what}: found cursor {self.name()!r}"
            time.sleep(0.02)


def rgb_rows(pixbuf):
    data, stride, n = pixbuf.get_pixels(), pixbuf.get_rowstride(), pixbuf.get_n_channels()
    w, h = pixbuf.get_width(), pixbuf.get_height()
    rows = []
    for y in range(h):
        row = data[y * stride : y * stride + w * n]
        rows.append(row if n == 3 else b"".join(row[x * n : x * n + 3] for x in range(w)))
    return rows


def assert_shows(rows, source, background, ox, oy, zoom, what):
    """Every image pixel whose centre falls in the window is drawn there, with the image
    origin at (ox, oy), and the image reaches into all four corners of the window."""
    h, w = len(rows), len(rows[0]) // 3
    checked = 0
    for j in range(IMAGE_H):
        y = int(oy + (j + 0.5) * zoom)
        for i in range(IMAGE_W):
            x = int(ox + (i + 0.5) * zoom)
            if 0 <= x < w and 0 <= y < h:
                shown, wanted = rows[y][x * 3 : x * 3 + 3], source[j][i * 3 : i * 3 + 3]
                assert shown == wanted, f"{what}: image pixel {i},{j} is not at {x},{y}"
                checked += 1
    assert checked, what
    corners = [rows[y][x * 3 : x * 3 + 3] for y in (0, h - 1) for x in (0, w - 1)]
    assert background not in corners, f"{what}: background shows in a window corner"


def changed_bounds(rows, before):
    """Rectangle (left, top, right, bottom) of the pixels that differ between two captures."""
    left, top, right, bottom = len(rows[0]) // 3, None, 0, None
    for y, (row, old) in enumerate(zip(rows, before)):
        if row == old:
            continue
        top = y if top is None else top
        bottom = y + 1
        changed = [
            x for x in range(len(row) // 3) if row[x * 3 : x * 3 + 3] != old[x * 3 : x * 3 + 3]
        ]
        left, right = min(left, changed[0]), max(right, changed[-1] + 1)
    return None if top is None else (left, top, right, bottom)


def outlines(rows, colour, width=1, height=NODE_H):
    """Top-left corners of the nodes of one height that show in full and whose outlines are
    of one colour and exactly so many pixels wide. The corner is that of the middle of the
    outline."""
    w, h = len(rows[0]) // 3, len(rows)
    straight = NODE_W - 2 * NODE_RADIUS
    half = width // 2

    def edge(x, y):
        return rows[y][x * 3 : x * 3 + 3] == colour

    def side(x, y):
        """Whether the outline runs down through x, y, counting what is cut off by the
        canvas's left and right borders."""
        across = range(x - half, x + half + 1)
        return all(not 0 <= i < w or edge(i, y) for i in across) and not (
            0 <= x + half + 1 < w and edge(x + half + 1, y)
        )

    found = []
    for top in range(h - height - width + 2):
        y = top + half
        at = 0
        while (at := rows[top].find(colour, at)) >= 0:
            if at % 3:
                at += 1
                continue
            start = end = at // 3
            while end < w and edge(end, top):
                end += 1
            at = end * 3
            # The straight run along the top of an outline, with the rest of it around.
            if abs(end - start - straight) > 2 or edge(start + 2, top + width):
                continue
            run = range(start + 2, end - 2)
            rows_down = [top + i + j for i in range(width) for j in (0, height - 1)]
            if not all(edge(x, row) for x in run for row in rows_down):
                continue
            # The dots leave the top of the right edge bare, and of the left edge either the
            # middle or, on a node with one input, the parts above and below it.
            for x in range(max(start - NODE_RADIUS - 2, 0), min(start, w - NODE_W + 1)):
                bare = side(x, y + height // 2) or (side(x, y + 8) and side(x, y + height - 8))
                if bare and side(x + NODE_W - 1, y + NODE_RADIUS + 2):
                    found.append((x, y))
    return found


def nodes_shown(rows, height=NODE_H):
    """Top-left corners, in order, of the nodes that nothing hides any of: those as tall as
    all but a Color node are, unless told otherwise."""
    plain = outlines(rows, NODE_EDGE, height=height) + outlines(rows, NODE_LIT, height=height)
    return sorted(plain + picked_shown(rows, height))


def lit_shown(rows, height=NODE_H):
    """The same for the nodes that are lit."""
    return outlines(rows, NODE_LIT, height=height)


def picked_shown(rows, height=NODE_H):
    """The same for the nodes that are picked, which have a bolder outline."""
    return outlines(rows, NODE_PICKED, PICKED_W, height)


def node_box(corner, picked=False, flags=False, height=NODE_H):
    """Rectangle (left, top, right, bottom) that the node at a corner is drawn in, dots and all,
    and with the flags on its inputs if it is a Blend node on the canvas."""
    grown = FLAG_REACH if flags else PICKED_W // 2 if picked else 0
    return (
        corner[0] - PORT_R,
        corner[1] - grown,
        corner[0] + NODE_W + PORT_R,
        corner[1] + height + grown,
    )


def dot(corner, port, inputs=2, height=NODE_H):
    """The pixel at the centre of one of the dots of the node at a corner, which is a Blend
    node, with two inputs, unless told otherwise."""
    if port == OUTPUT:
        return (corner[0] + NODE_W, corner[1] + height // 2)
    return (corner[0], corner[1] + height // 2 - 8 * (inputs - 1) + 16 * port)


def dot_colour(rows, corner, port):
    """The colour of a dot, taken beside its centre where no wire covers it."""
    x, y = dot(corner, port)
    x += -3 if port == OUTPUT else 2
    return rows[y + 1][x * 3 : x * 3 + 3]


def wire_from(rows, corner, height=NODE_H):
    """The pixels of the wires that leave the output dot of the node at a corner: everything
    light that is joined to what is light just right of the dot."""
    w, h = len(rows[0]) // 3, len(rows)
    x0, y0 = dot(corner, OUTPUT, height=height)

    def light(x, y):
        return 0 <= x < w and 0 <= y < h and max(rows[y][x * 3 : x * 3 + 3]) >= 150

    around = [(x, y) for x in range(x0 + 1, x0 + 10) for y in range(y0 - 9, y0 + 10)]
    todo = [(x, y) for x, y in around if 6 <= math.hypot(x - x0, y - y0) <= 9 and light(x, y)]
    found = set(todo)
    while todo:
        x, y = todo.pop()
        for near in ((x + i, y + j) for i in (-1, 0, 1) for j in (-1, 0, 1)):
            if near not in found and light(*near):
                found.add(near)
                todo.append(near)
    return found


def wire_middle(source, target, port):
    """The middle of the wire from the output of the node at one corner across to an input
    of a node further right."""
    (x0, y0), (x1, y1) = dot(source, OUTPUT), dot(target, port)
    return ((x0 + x1) // 2, (y0 + y1) // 2)


def wire_look(rows, point):
    """How the wire through a point is drawn: "plain", "lit" as under the pointer, or
    "picked". None if no wire is there."""
    x0, y0 = point
    near = [rows[y][x * 3 : x * 3 + 3] for y in range(y0 - 2, y0 + 3) for x in range(x0 - 2, x0 + 3)]
    r, g, b = max(near, key=sum)
    if min(r, g, b) >= 0xF5:
        return "lit"
    if r >= 0xF0 and b < 0x90:
        return "picked"
    return "plain" if min(r, g, b) >= 0xC0 else None


def wire_into(rows, corner, port, inputs=2, height=NODE_H):
    """Whether a wire arrives at an input dot of the node at a corner: something light just
    left of the dot."""
    x0, y0 = dot(corner, port, inputs, height)
    around = [(x, y) for x in range(max(x0 - 9, 0), x0 - 2) for y in range(y0 - 9, y0 + 10)]
    return any(
        6 <= math.hypot(x - x0, y - y0) <= 9 and max(rows[y][x * 3 : x * 3 + 3]) >= 150 for x, y in around
    )


def ends_at(pixels, point, within=3):
    """Whether any of a wire's pixels are at a point."""
    return any(math.hypot(x - point[0], y - point[1]) <= within for x, y in pixels)


def wires_shown(rows, nodes):
    """The wires between the nodes at some corners, each as (source, target, input)."""
    found = []
    for source in nodes:
        pixels = wire_from(rows, source)
        for target in nodes:
            for port in (0, 1):
                if target != source and ends_at(pixels, dot(target, port), within=PORT_R + 3):
                    found.append((source, target, port))
    return sorted(found)


class Window:
    """The viewer's window. Positions are relative to the canvas, which lies right of the
    palette, and x, y, w and h are the canvas's own."""

    def __init__(self, wid):
        self.wid = wid
        self.background = None  # known once the opening view has been checked
        geo = dict(
            line.split("=") for line in xdo("getwindowgeometry", "--shell", wid).splitlines()
        )
        self.x, self.y = int(geo["X"]) + PALETTE_W, int(geo["Y"])
        self.w, self.h = int(geo["WIDTH"]) - PALETTE_W, int(geo["HEIGHT"])

    def zoom_percent(self):
        return int(re.search(r"(\d+)%$", xdo("getwindowname", self.wid)).group(1))

    def move(self, x, y):
        xdo("mousemove", self.x + x, self.y + y)

    def drag(self, *points, steps=8):
        """Press at the first point and release at the last, passing through the others."""
        self.move(*points[0])
        xdo("mousedown", 1)
        for start, end in zip(points, points[1:]):
            for i in range(1, steps + 1):
                self.move(
                    round(start[0] + (end[0] - start[0]) * i / steps),
                    round(start[1] + (end[1] - start[1]) * i / steps),
                )
                time.sleep(0.02)
        xdo("mouseup", 1)

    def scroll(self, at, notches):
        self.move(*at)
        xdo("click", "--repeat", abs(notches), "--delay", 30, 4 if notches > 0 else 5)

    def capture(self, palette=False):
        """The canvas's pixels as rows of (r, g, b) bytes, or the palette's."""
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "shot.png")
            subprocess.run(["scrot", "-o", path], check=True, capture_output=True)
            shot = GdkPixbuf.Pixbuf.new_from_file(path)
        if palette:
            return rgb_rows(shot.new_subpixbuf(self.x - PALETTE_W, self.y, PALETTE_W, self.h))
        return rgb_rows(shot.new_subpixbuf(self.x, self.y, self.w, self.h))

    def image_bounds(self):
        """Rectangle (left, top, right, bottom) of the window not showing the background."""
        rows = self.capture()
        background = self.background or rows[0][:3]
        blank_row = background * self.w
        left, top, right, bottom = self.w, None, 0, None
        for y, row in enumerate(rows):
            if row == blank_row:
                continue
            top = y if top is None else top
            bottom = y + 1
            first = next(x for x in range(self.w) if row[x * 3 : x * 3 + 3] != background)
            last = next(x for x in reversed(range(self.w)) if row[x * 3 : x * 3 + 3] != background)
            left, right = min(left, first), max(right, last + 1)
        return None if top is None else (left, top, right, bottom)

    def settled(self):
        """The canvas's pixels once it has stopped redrawing."""
        deadline = time.monotonic() + 3
        rows = self.capture()
        while True:
            time.sleep(0.05)
            again = self.capture()
            if again == rows:
                return rows
            assert time.monotonic() < deadline, "window keeps changing"
            rows = again

    def wait_for(self, expected, what, check, palette=False):
        """Capture until check(rows) gives the expected result."""
        deadline = time.monotonic() + 3
        while True:
            found = check(self.capture(palette))
            if found == expected:
                return
            if time.monotonic() > deadline:
                raise AssertionError(f"{what}: expected {expected}, found {found}")
            time.sleep(0.05)

    def wait_for_bounds(self, expected, tolerance=0, what=""):
        deadline = time.monotonic() + 3
        while True:
            bounds = self.image_bounds()
            if bounds and all(abs(a - b) <= tolerance for a, b in zip(bounds, expected)):
                return bounds
            if time.monotonic() > deadline:
                raise AssertionError(f"{what}: expected image at {expected}, found {bounds}")
            time.sleep(0.05)


def palette_checks(win, cursor, opened):
    """Blend nodes are dragged out of the palette and left on the canvas."""
    left, top = opened[:2]
    xdo("key", "1")
    win.wait_for_bounds(opened, what="before using the palette")
    hold = (30, 12)  # where on the node the pointer picks it up
    pick = (ITEM_X + hold[0], ITEM_Y + hold[1])

    def carry(*corners, release=True):
        """Pick the palette's node up and take its top-left corner to each place in turn."""
        points = [(x + hold[0], y + hold[1]) for x, y in corners]
        if release:
            win.drag(pick, *points)
        else:
            win.move(*pick)
            xdo("mousedown", 1)
            for point in points:
                win.move(*point)

    def changes(before, below=0, above=None):
        """Check for wait_for: the bounds of what differs from before, from a row down, and
        as far as another if one is given."""
        return lambda rows: changed_bounds(rows[below:above], before[below:above])

    # The palette's node shows an open hand and the rest of the palette does not.
    win.move(ITEM_X + 30, ITEM_Y + NODE_H + 6)
    cursor.expect_plain("beside the palette's node")
    empty, palette = win.settled(), win.capture(palette=True)
    assert nodes_shown(empty) == []
    win.move(*pick)
    cursor.expect("grab", "over the palette's node")

    # Picked up, the node follows the pointer by the spot it was taken by, under a fist.
    first = (left + 12, top + 20)
    carry(first, release=False)
    cursor.expect("grabbing", "carrying a node")
    win.wait_for(node_box(first), "carrying a node over the canvas", changes(empty))
    assert nodes_shown(win.capture()) == [], "the node is on the canvas before it is let go"

    # Crossing between the palette and the canvas, it shows in both.
    win.move(hold[0] - 50, 300 + hold[1])
    across = (0, 300, NODE_W - 50 + PORT_R, 300 + NODE_H)
    win.wait_for(across, "carrying a node across the edge", changes(empty))
    win.wait_for(
        (PALETTE_W - 50 - PORT_R, 0, PALETTE_W, NODE_H),
        "carrying a node across the edge, in the palette",
        changes(palette, below=300),
        palette=True,
    )
    cursor.expect("grabbing", "carrying a node over the palette")

    # Let go over the canvas, it stays exactly where it was shown, on top of the image.
    win.move(first[0] + hold[0], first[1] + hold[1])
    xdo("mouseup", 1)
    win.wait_for([first], "after dropping a node", nodes_shown)
    win.wait_for([first], "the dropped node under the pointer", lit_shown)
    cursor.expect("grab", "after dropping a node")
    win.wait_for_bounds(opened, what="after dropping a node on the image")
    # Below its nodes the palette shows that the graph is no longer the empty one it was.
    win.wait_for(
        None, "the palette after dropping a node", changes(palette, below=300, above=GRAPH_Y), palette=True
    )

    # The node belongs to the canvas: it pans with the image.
    dx, dy = 70, -40
    win.drag((100, 100), (100 + dx, 100 + dy))
    panned = (first[0] + dx, first[1] + dy)
    win.wait_for([panned], "after panning under a node", nodes_shown)
    win.wait_for_bounds(
        tuple(v + (dx, dy)[i % 2] for i, v in enumerate(opened)), what="after panning under a node"
    )

    # Zooming keeps the node's size, and its centre on the same spot of the image.
    pointer = (panned[0] + NODE_W + 40, panned[1] + NODE_H + 30)
    size, factor = (NODE_W, NODE_H), ZOOM_STEP**3
    zoomed = [
        round(pointer[i] + (panned[i] + size[i] / 2 - pointer[i]) * factor - size[i] / 2) for i in range(2)
    ]
    win.scroll(pointer, 3)
    win.wait_for(
        [(0, 0)],
        f"after zooming under a node, its distance from {zoomed}",
        lambda rows: [(abs(x - zoomed[0]) // 2, abs(y - zoomed[1]) // 2) for x, y in nodes_shown(rows)],
    )
    win.scroll(pointer, -3)
    win.wait_for([panned], "after zooming under a node and back", nodes_shown)

    # A second node goes down beside the first, on the empty part of the canvas.
    second = (60, 500)
    carry(second)
    win.wait_for([second, panned], "after dropping a second node", nodes_shown)
    win.move(300, 200)
    win.wait_for([], "pointing at the empty canvas", lit_shown)
    both = win.settled()

    # Let go over the palette, or outside the window, the node is put back.
    carry((300, 200), (ITEM_X, ITEM_Y + 200))
    win.move(300, 200)
    cursor.expect("grab", "after putting a node back")
    assert win.settled() == both, "a node dropped on the palette changed the canvas"
    carry((300, 200), (300, win.h + 40))
    win.move(300, 200)
    assert win.settled() == both, "a node dropped outside the window changed the canvas"

    # Escape puts it back too, and letting go afterwards leaves nothing.
    carry((300, 200), release=False)
    win.wait_for(node_box((300, 200)), "carrying a third node", changes(both))
    xdo("key", "Escape")
    win.wait_for(None, "after pressing Escape", changes(both))
    win.move(320, 220)
    xdo("mouseup", 1)
    cursor.expect("grab", "after letting go of nothing")
    assert win.settled() == both, "a node was dropped after Escape"
    assert win.capture(palette=True)[300:GRAPH_Y] == palette[300:GRAPH_Y], "the palette is left changed"
    return panned, second


def node_checks(win, cursor, a, b):
    """Nodes a and b on the canvas are dragged about, each held by the spot that was pressed."""

    def add(point, *offsets):
        return tuple(v + sum(offset[i] for offset in offsets) for i, v in enumerate(point))

    def shows(*corners, what):
        win.wait_for(sorted(corners), what, nodes_shown)

    empty = (300, 200)  # a place on the canvas with no node or image
    win.move(*empty)
    before = win.settled()

    # A node lights up under the pointer, which is an open hand there too.
    win.move(*add(b, (60, 20)))
    win.wait_for([b], "pointing at a node", lit_shown)
    cursor.expect("grab", "pointing at a node")

    # Pressed, it stays put. Dragged, it moves by the pointer's travel from whichever spot
    # was pressed, lit and under a fist, and nothing else moves.
    start = b
    for spot, travel in (((8, 30), (150, -90)), ((112, 6), (-45, 25))):
        halfway = (travel[0] // 2, travel[1] // 2)
        win.move(*add(b, spot))
        xdo("mousedown", 1)
        cursor.expect("grabbing", "pressing a node")
        win.wait_for([b], "pressing a node", picked_shown)
        shows(a, b, what="pressing a node")
        win.move(*add(b, spot, halfway))
        shows(a, add(b, halfway), what=f"dragging a node by {spot}")
        b = add(b, travel)
        win.move(*add(b, spot))
        shows(a, b, what=f"dragging a node further by {spot}")
        win.wait_for([b], "dragging a node", picked_shown)
        cursor.expect("grabbing", "dragging a node")
        xdo("mouseup", 1)
        cursor.expect("grab", "after dragging a node")
        shows(a, b, what=f"after dragging a node by {spot}")
    win.move(*empty)
    there = node_box(b, flags=True)
    moved = tuple((min, min, max, max)[i](node_box(start, flags=True)[i], there[i]) for i in range(4))
    win.wait_for(moved, "all that moving a node changed", lambda rows: changed_bounds(rows, before))

    # The empty canvas still pans, taking the nodes with the image.
    pan = (20, 10)
    xdo("key", "Escape")  # panning leaves the node no longer picked, and so a little smaller
    win.wait_for([], "after pressing Escape with a node picked", picked_shown)
    drawn = win.image_bounds()
    win.drag(empty, add(empty, pan))
    shows(add(a, pan), add(b, pan), what="after panning beside the nodes")
    win.wait_for_bounds(add(drawn[:2], pan) + add(drawn[2:], pan), what="after panning beside the nodes")
    # So does the canvas that shows past a node's rounded corner.
    win.drag(add(b, pan, (1, 1)), add(b, (1, 1)))
    shows(a, b, what="after panning from a node's corner")
    # And so does the middle button, even on a node.
    win.move(*add(b, (60, 20)))
    xdo("mousedown", 2)
    win.move(*add(b, (60, 20), pan))
    shows(add(a, pan), add(b, pan), what="panning with the middle button on a node")
    win.move(*add(b, (60, 20)))
    xdo("mouseup", 2)
    win.wait_for_bounds(drawn, what="after panning back")

    # A dragged node goes on top of the others. Pressing a node below brings that one up,
    # and where two overlap it is the upper one that moves.
    win.drag(add(b, (60, 20)), add(a, (100, 35)))
    b = add(a, (40, 15))
    shows(b, what="after dragging one node onto another")
    win.move(*add(a, (10, 8)))
    xdo("click", 1)
    shows(a, what="after clicking the node underneath")
    win.drag(add(a, (60, 25)), add(a, (60, -35)))
    a = add(a, (0, -60))
    shows(a, b, what="after dragging the upper of two nodes")

    # The spot a node is held by stops at the canvas's edge, and is back under the pointer
    # when the pointer returns.
    spot = (30, 12)
    win.move(*add(b, spot))
    xdo("mousedown", 1)
    win.move(-80, 400)
    shows(a, what="a node held past the edge")
    win.move(200, 450)
    shows(a, (200 - spot[0], 450 - spot[1]), what="a node brought back from the edge")
    win.move(-80, 400)
    xdo("mouseup", 1)
    shows(a, what="a node left at the edge")
    # Left there, it is picked up by the part that still shows.
    b = (-spot[0], 400 - spot[1])
    win.drag(add(b, (50, 12)), add(b, (150, 32)))
    b = add(b, (100, 20))
    shows(a, b, what="after dragging a node in from the edge")

    # Escape puts a dragged node back where it was.
    win.move(*add(b, spot))
    xdo("mousedown", 1)
    win.move(*add(b, spot, (90, -60)))
    shows(a, add(b, (90, -60)), what="dragging a node before Escape")
    xdo("key", "Escape")
    shows(a, b, what="after pressing Escape on a dragged node")
    cursor.expect("grab", "after pressing Escape on a dragged node")
    win.move(*add(b, spot, (120, -80)))
    xdo("mouseup", 1)
    shows(a, b, what="after letting go of a node put back")

    # Zooming with a node in hand leaves it in the hand.
    win.move(*add(b, spot))
    xdo("mousedown", 1)
    xdo("click", "--repeat", 2, "--delay", 30, 4)
    win.wait_for([b], "zooming with a node held", picked_shown)
    assert win.zoom_percent() == round(ZOOM_STEP**2 * 100), win.zoom_percent()
    xdo("click", "--repeat", 2, "--delay", 30, 5)
    xdo("mouseup", 1)
    shows(a, b, what="after zooming with a node held")

    # Double-clicking fits the window from the empty canvas, as before, and not from a node.
    win.move(*add(b, (80, 28)))  # away from the last press, which would make this a triple click
    xdo("click", "--repeat", 2, "--delay", 60, 1)
    win.settled()
    shows(a, b, what="after double-clicking a node")
    assert win.zoom_percent() == 100, win.zoom_percent()
    win.move(*empty)
    xdo("click", "--repeat", 2, "--delay", 60, 1)
    win.settled()
    assert win.zoom_percent() > 100, win.zoom_percent()


def wire_checks(win, cursor):
    """Wires are pulled from one node's output dot into another's input and stay attached."""

    def move_node(start, end):
        win.drag((start[0] + 60, start[1] + 20), (end[0] + 60, end[1] + 20))
        win.move(*rest)

    def pull(source, *points):
        """Drag from the output dot of the node at a corner through each point."""
        win.drag(dot(source, OUTPUT), *points)
        win.move(*rest)

    def wires(*expected, what, nodes=None):
        win.wait_for(sorted(expected), what, lambda rows: wires_shown(rows, nodes or [a, b, c]))

    # Three nodes at actual size, where no wire between them will cross the image or another.
    xdo("key", "1")
    a, b, c = (60, 60), (300, 130), (620, 430)
    rest = (300, 560)  # a place on the canvas with nothing near it
    was_a, was_b = nodes_shown(win.settled())
    move_node(was_a, a)
    move_node(was_b, b)
    win.drag((ITEM_X + 30, ITEM_Y + 12), (c[0] + 30, c[1] + 12))
    win.move(*rest)
    win.wait_for([a, b, c], "before wiring", nodes_shown)
    wires(what="before wiring")

    # An output dot lights up under the pointer, which is a cross there, and the node does not.
    win.move(*dot(a, OUTPUT))
    win.wait_for(DOT_LIT, "pointing at an output dot", lambda rows: dot_colour(rows, a, OUTPUT))
    cursor.expect("crosshair", "pointing at an output dot")
    assert lit_shown(win.capture()) == [], "the node is lit as well as its output dot"

    # Dragged from there, a wire follows the pointer and nothing else moves.
    xdo("mousedown", 1)
    win.move(200, 100)
    win.move(240, 200)
    win.wait_for(True, "pulling a wire out", lambda rows: ends_at(wire_from(rows, a), (240, 200)))
    cursor.expect("crosshair", "pulling a wire out")
    pulling = win.capture()
    assert nodes_shown(pulling) == [a, b, c], "pulling a wire out moved something"
    assert dot_colour(pulling, a, OUTPUT) == DOT_LIT, "the dot the wire comes from is not lit"

    # Near another node's input the wire goes into that dot, which lights up.
    x, y = dot(b, 0)
    win.move(x - 5, y + 6)
    win.wait_for(DOT_LIT, "a wire near an input", lambda rows: dot_colour(rows, b, 0))
    wires((a, b, 0), what="a wire near an input")
    assert ends_at(wire_from(win.capture(), a), (x - 7, y), within=1), "the wire misses the dot"

    # Let go, it stays there.
    xdo("mouseup", 1)
    cursor.expect("grab", "after wiring")
    win.move(*rest)
    wires((a, b, 0), what="after wiring")
    wired = win.capture()
    assert dot_colour(wired, b, 0) == DOT and dot_colour(wired, a, OUTPUT) == DOT

    # The wire stays attached while either node is moved, and when the canvas is.
    win.move(b[0] + 60, b[1] + 20)
    xdo("mousedown", 1)
    win.move(280, 300)
    b = (220, 280)
    wires((a, b, 0), what="while moving the node a wire goes into")
    b = (250, 420)
    win.move(b[0] + 60, b[1] + 20)
    xdo("mouseup", 1)
    win.move(*rest)
    wires((a, b, 0), what="after moving the node a wire goes into")
    move_node(a, (100, 300))
    a = (100, 300)
    wires((a, b, 0), what="after moving the node a wire comes out of")
    win.drag(rest, (rest[0] + 30, rest[1] + 20))
    panned = [(x + 30, y + 20) for x, y in (a, b, c)]
    wires((panned[0], panned[1], 0), what="after panning under a wire", nodes=panned)
    win.drag((rest[0] + 30, rest[1] + 20), rest)
    wires((a, b, 0), what="after panning back under a wire")
    before = win.settled()

    # Let go anywhere but on an input of another node, the wire is gone.
    pull(c, (500, 520))
    assert win.settled() == before, "a wire dropped on the empty canvas changed something"
    pull(c, dot(c, 0))
    assert win.settled() == before, "a wire dropped on its own node changed something"
    pull(c, (b[0] + 60, b[1] + 20))
    assert win.settled() == before, "a wire dropped on the middle of a node changed something"

    # A wire cannot go round in a circle: b's output is refused by a, whose output b takes in.
    win.move(*dot(b, OUTPUT))
    xdo("mousedown", 1)
    win.move(300, 350)
    win.move(*dot(a, 1))
    at_a = lambda rows: ends_at(wire_from(rows, b), dot(a, 1), within=PORT_R + 3)  # noqa: E731
    win.wait_for(True, "pulling a wire back to where it would loop", at_a)
    assert dot_colour(win.capture(), a, 1) == DOT, "an input lights up for a wire that would loop"
    xdo("mouseup", 1)
    win.move(*rest)
    assert win.settled() == before, "a wire that would loop was made"

    # Escape drops a wire that is being pulled.
    win.move(*dot(b, OUTPUT))
    xdo("mousedown", 1)
    win.move(500, 520)
    win.move(*dot(c, 1))
    wires((a, b, 0), (b, c, 1), what="pulling a wire before Escape")
    xdo("key", "Escape")
    wires((a, b, 0), what="after pressing Escape on a wire")
    cursor.expect("grab", "after pressing Escape on a wire")
    xdo("mouseup", 1)
    win.move(*rest)
    assert win.settled() == before, "a wire was made after Escape"

    # One output feeds as many inputs as are wired to it.
    pull(a, dot(c, 0))
    wires((a, b, 0), (a, c, 0), what="after wiring one output twice")
    pull(b, dot(c, 1))
    wires((a, b, 0), (a, c, 0), (b, c, 1), what="after wiring three nodes together")

    # An input holds one wire: a new one takes the place of the old.
    pull(b, dot(c, 0))
    wires((a, b, 0), (b, c, 0), (b, c, 1), what="after wiring to an input that had a wire")

    # A drag from an input dot moves the node, as from the rest of it.
    win.drag(dot(c, 0), (dot(c, 0)[0] + 20, dot(c, 0)[1] + 10))
    win.move(*rest)
    c = (c[0] + 20, c[1] + 10)
    win.wait_for([a, b, c], "after dragging a node by an input dot", nodes_shown)
    wires((a, b, 0), (b, c, 0), (b, c, 1), what="after dragging a node by an input dot")
    return a, b, c


def wire_shape_checks(win, a, b, c):
    """A wire to an input further left goes round rather than folding back along itself."""
    rest = (300, 560)  # a place on the canvas with nothing near it
    room, below = 20, 16  # WIRE_ROOM and WIRE_BELOW

    def extent(source, left=0, right=None):
        """Check for wait_for: the rectangle (left, top, right, bottom) around the wires from
        a node's output, or around the part of them between two columns."""

        def measure(rows):
            pixels = [(x, y) for x, y in wire_from(rows, source) if left <= x < (right or win.w)]
            xs, ys = [x for x, y in pixels], [y for x, y in pixels]
            return (min(xs), min(ys), max(xs) + 1, max(ys) + 1) if pixels else None

        return measure

    def about(*expected, slack=3):
        """Stands for any rectangle within a few pixels of the expected one. None in the
        expected one stands for any value."""

        class About:
            def __eq__(self, found):
                pairs = zip(found or (), expected)
                return bool(found) and all(e is None or abs(f - e) <= slack for f, e in pairs)

            def __repr__(self):
                return f"about {expected}"

        return About()

    # A wire to an input further right goes straight across, between the heights of its ends.
    top, bottom = dot(b, OUTPUT)[1], dot(c, 1)[1]
    straight = about(None, top, None, bottom, slack=PORT_R + 1)
    win.wait_for(straight, "the wires to the right", extent(b))

    # Two more nodes side by side, the output of the right one level with an input of the left.
    target, source = (60, 100), (420, 92)
    start, end = dot(source, OUTPUT), dot(target, 0)
    assert start[1] == end[1]
    for corner in (target, source):
        win.drag((ITEM_X + 30, ITEM_Y + 12), (corner[0] + 30, corner[1] + 12))
    win.drag(start, end)
    win.move(*rest)
    attached = lambda rows: wires_shown(rows, [source, target])  # noqa: E731
    win.wait_for([(source, target, 0)], "after wiring to the left", attached)

    # The wire bows out below the two nodes. It turns round to the right of the output and
    # to the left of the input, by half the distance down, and hides behind neither node.
    level = target[1] + NODE_H + below
    turn = (level - start[1]) // 2
    round_both = about(end[0] - turn, None, start[0] + turn, level)
    win.wait_for(round_both, "the wire between level nodes", extent(source))
    gap = (target[0] + NODE_W + PORT_R, source[0] - PORT_R)
    win.wait_for(about(gap[0], level, gap[1], level), "the wire between level nodes", extent(source, *gap))

    # Moved, the left node still has the wire come round below it while there is no room
    # between the two.
    lower = source[1] + NODE_H + room - 12 - target[1]  # where room for the wire opens up
    win.move(target[0] + 60, target[1] + 20)
    xdo("mousedown", 1)
    win.move(target[0] + 60, target[1] + 40)
    win.move(target[0] + 60, target[1] + 20 + lower)
    level += lower
    across = about(gap[0], level, gap[1], level)
    win.wait_for(across, "the wire to a node a little lower", extent(source, *gap))

    # Once there is room, the wire passes between the two instead of going round them.
    target = (target[0], target[1] + lower + 12)
    win.move(target[0] + 60, target[1] + 20)
    level = (source[1] + NODE_H + target[1]) // 2
    win.wait_for(about(gap[0], level, gap[1], level), "the wire to a node clear below", extent(source, *gap))
    xdo("mouseup", 1)
    win.move(*rest)
    end = dot(target, 0)
    win.wait_for([(source, target, 0)], "after moving a node clear of the other", attached)
    turns = ((level - start[1]) // 2, (end[1] - level) // 2)
    win.wait_for(
        about(end[0] - turns[1], start[1], start[0] + turns[0], end[1], slack=PORT_R + 1),
        "the wire to a node clear below",
        extent(source),
    )

    # The same holds for a node clear above, which the wire reaches from underneath.
    win.drag((target[0] + 60, target[1] + 20), (target[0] + 60, 30), (target[0] + 60, 24))
    win.move(*rest)
    target = (target[0], 4)
    end = dot(target, 0)
    win.wait_for([(source, target, 0)], "after moving a node clear above the other", attached)
    level = (target[1] + NODE_H + source[1]) // 2
    win.wait_for(about(gap[0], level, gap[1], level), "the wire to a node clear above", extent(source, *gap))

    # The wire does not jump round as soon as the input passes the output. Just past, it
    # still goes straight across, with only the bends of a wire that does.
    win.drag((source[0] + 60, source[1] + 20), (200, 200), (12, 200))
    win.move(*rest)
    source = (-48, 180)
    start = dot(source, OUTPUT)
    assert 0 < start[0] - end[0] < 24
    level = (target[1] + NODE_H + source[1]) // 2
    turns = ((start[1] - level) // 2, (level - end[1]) // 2)
    win.wait_for([(source, target, 0)], "after moving a node just across the other", attached)
    found = extent(source)(win.capture())
    assert end[0] - turns[1] // 2 < found[0], f"the wire reaches left to {found[0]}"
    assert found[2] < start[0] + turns[0] // 2, f"the wire reaches right to {found[2]}"

    # A little further past it is part of the way round, still joined to both and no wider
    # than when it has gone all the way.
    win.drag((12, 200), (60, 200))
    win.move(*rest)
    source = (0, 180)
    start = dot(source, OUTPUT)
    assert 24 < start[0] - end[0] < 88
    win.wait_for([(source, target, 0)], "after moving a node across the other", attached)
    found = extent(source)(win.capture())
    assert end[0] - turns[1] - 3 <= found[0], f"the wire reaches left to {found[0]}"
    assert found[2] <= start[0] + turns[0] + 3, f"the wire reaches right to {found[2]}"
    assert end[1] - PORT_R <= found[1] and found[3] <= start[1] + PORT_R + 1, found
    return [a, b, c, source, target]


def wire_pick_checks(win, cursor, wid, nodes):
    """A wire lights up under the pointer, a click picks it, and Delete removes the picked one."""
    a, b, c, source, target = nodes
    rest = (300, 560)  # a place on the canvas with nothing near it
    upper, lower, other = wire_middle(b, c, 0), wire_middle(b, c, 1), wire_middle(a, b, 0)
    assert lower[1] - upper[1] == 8  # two wires that run side by side

    def looks(*expected, what):
        """Wait for the upper, lower and other wires to be drawn as expected."""
        found = lambda rows: tuple(wire_look(rows, at) for at in (upper, lower, other))  # noqa: E731
        win.wait_for(expected, what, found)

    def wires(*expected, what):
        win.wait_for(sorted(expected), what, lambda rows: wires_shown(rows, nodes))

    everything = [(a, b, 0), (b, c, 0), (b, c, 1), (source, target, 0)]
    win.move(*rest)
    xdo("click", 1)  # leaves the node that was last moved no longer picked
    wires(*everything, what="before picking a wire")
    looks("plain", "plain", "plain", what="before picking a wire")
    before = win.settled()

    # A wire lights up when the pointer is on it or a few pixels to the side, under a
    # pointing hand, and no longer does when the pointer leaves.
    win.move(*upper)
    looks("lit", "plain", "plain", what="pointing at a wire")
    cursor.expect("pointer", "pointing at a wire")
    win.move(lower[0], lower[1] + 5)
    looks("plain", "lit", "plain", what="pointing beside a wire")
    cursor.expect("pointer", "pointing beside a wire")
    win.move(lower[0], lower[1] + 12)
    looks("plain", "plain", "plain", what="pointing well beside a wire")
    cursor.expect("grab", "pointing well beside a wire")
    # Between two wires it is the nearer one.
    win.move(upper[0], upper[1] + 3)
    looks("lit", "plain", "plain", what="pointing between two wires, nearer the upper")
    win.move(lower[0], lower[1] - 3)
    looks("plain", "lit", "plain", what="pointing between two wires, nearer the lower")

    # A click picks the wire, which stays picked when the pointer leaves.
    xdo("click", 1)
    win.move(*rest)
    looks("plain", "picked", "plain", what="after clicking a wire")
    cursor.expect("grab", "after clicking a wire")
    assert nodes_shown(win.capture()) == sorted(nodes), "clicking a wire moved a node"

    # Another wire still lights up, and a click on it picks that one instead.
    win.move(*other)
    looks("plain", "picked", "lit", what="pointing at a wire while another is picked")
    xdo("click", 1)
    win.move(*rest)
    looks("plain", "plain", "picked", what="after clicking another wire")

    # Escape, or a click on the empty canvas, leaves none picked, and then Delete does nothing.
    xdo("windowfocus", "--sync", wid)
    xdo("key", "Escape")
    looks("plain", "plain", "plain", what="after pressing Escape with a wire picked")
    xdo("key", "Delete")
    win.move(*other)
    xdo("click", 1)
    win.move(*rest)
    looks("plain", "plain", "picked", what="after clicking a wire again")
    xdo("click", 1)
    looks("plain", "plain", "plain", what="after clicking the empty canvas")
    xdo("key", "Delete")
    assert win.settled() == before, "Delete removed something with no wire picked"
    # That holds for a wire that is only lit, too.
    win.move(*upper)
    looks("lit", "plain", "plain", what="pointing at a wire with none picked")
    xdo("key", "Delete")
    win.move(*rest)
    win.wait_for(before, "after pressing Delete over a wire that is not picked", lambda rows: rows)

    # A drag that starts on a wire picks it and moves nothing, and a double-click on one
    # does not fit the window.
    win.drag(upper, (upper[0] + 40, upper[1] + 60))
    win.move(*rest)
    looks("picked", "plain", "plain", what="after dragging from a wire")
    wires(*everything, what="after dragging from a wire")
    win.move(*upper)
    xdo("click", "--repeat", 2, "--delay", 60, 1)
    win.move(*rest)
    looks("picked", "plain", "plain", what="after double-clicking a wire")
    assert win.zoom_percent() == 100, win.zoom_percent()
    xdo("key", "Escape")
    win.wait_for(before, "after picking wires and letting them go", lambda rows: rows)

    # Delete removes the picked wire and nothing else.
    win.move(*lower)
    xdo("click", 1)
    win.move(*rest)
    looks("plain", "picked", "plain", what="before deleting a wire")
    xdo("key", "Delete")
    looks("plain", None, "plain", what="after deleting a wire")
    wires((a, b, 0), (b, c, 0), (source, target, 0), what="after deleting a wire")
    assert nodes_shown(win.capture()) == sorted(nodes), "deleting a wire moved a node"
    # With it gone nothing is picked, so Delete again does nothing, and nothing lights up
    # where it was.
    after = win.settled()
    xdo("key", "Delete")
    win.move(lower[0], lower[1] + 2)
    cursor.expect("grab", "pointing where a wire was")
    assert win.settled() == after, "a second Delete removed something"
    win.move(*rest)

    # Backspace does the same.
    win.move(*other)
    xdo("click", 1)
    xdo("key", "BackSpace")
    win.move(*rest)
    wires((b, c, 0), (source, target, 0), what="after deleting a wire with Backspace")

    # An input that has lost its wire takes a new one.
    win.drag(dot(a, OUTPUT), dot(b, 0))
    win.move(*rest)
    wires((a, b, 0), (b, c, 0), (source, target, 0), what="after wiring an input that lost its wire")
    looks("plain", None, "plain", what="after wiring an input that lost its wire")
    return nodes


def node_pick_checks(win, cursor, nodes):
    """Pressing a node picks it, and Delete removes the picked node with its wires."""
    a, b, c, source, target = nodes
    rest = (300, 560)  # a place on the canvas with nothing near it
    wire = wire_middle(b, c, 0)

    def middle(corner):
        return (corner[0] + NODE_W // 2, corner[1] + NODE_H // 2)

    def picked(*corners, what):
        win.wait_for(sorted(corners), what, picked_shown)

    def shows(shown, *wires, what):
        """Wait for these nodes, in these places, to be all there are, and these wires."""
        win.wait_for(sorted(shown), what, nodes_shown)
        win.wait_for(sorted(wires), what, lambda rows: wires_shown(rows, nodes))

    def nothing_to_delete(what):
        xdo("key", "Delete")
        win.move(*rest)
        win.wait_for(before, what, lambda rows: rows)

    win.move(*rest)
    shows(nodes, (a, b, 0), (b, c, 0), (source, target, 0), what="before picking a node")
    picked(what="before picking a node")
    before = win.settled()
    assert wire_into(before, c, 0) and wire_into(before, target, 0) and not wire_into(before, c, 1)

    # A node that is only lit under the pointer is not picked, and Delete leaves it alone.
    win.move(*middle(b))
    win.wait_for([b], "pointing at a node", lit_shown)
    nothing_to_delete("after pressing Delete over a node that is not picked")

    # A click picks the node, which stays picked when the pointer leaves.
    win.move(*middle(b))
    xdo("click", 1)
    picked(b, what="after clicking a node")
    win.move(*rest)
    picked(b, what="after clicking a node and moving away")
    assert nodes_shown(win.capture()) == sorted(nodes), "clicking a node moved one"

    # A click on another node picks that one instead.
    win.move(*middle(c))
    xdo("click", 1)
    picked(c, what="after clicking another node")

    # Escape, or a click on the empty canvas, leaves none picked, and then Delete does nothing.
    xdo("key", "Escape")
    picked(what="after pressing Escape with a node picked")
    nothing_to_delete("after pressing Delete with the node no longer picked")
    win.move(*middle(b))
    xdo("click", 1)
    picked(b, what="after clicking a node again")
    win.move(*rest)
    xdo("click", 1)
    picked(what="after clicking the empty canvas")
    nothing_to_delete("after pressing Delete with nothing picked")

    # Only one thing is picked: a node takes over from a wire, and a wire from a node.
    win.move(*wire)
    xdo("click", 1)
    win.wait_for("picked", "after clicking a wire", lambda rows: wire_look(rows, wire))
    win.move(*middle(b))
    xdo("click", 1)
    picked(b, what="after clicking a node with a wire picked")
    win.move(*rest)
    win.wait_for("plain", "after clicking a node with a wire picked", lambda rows: wire_look(rows, wire))
    win.move(*wire)
    xdo("click", 1)
    win.move(*rest)
    win.wait_for("picked", "after clicking a wire with a node picked", lambda rows: wire_look(rows, wire))
    picked(what="after clicking a wire with a node picked")

    # Pulling a wire out of a node's output does not pick the node.
    win.drag(dot(c, OUTPUT), (c[0] + NODE_W + 60, c[1] + 80))
    picked(what="after pulling a wire out of a node")
    nothing_to_delete("after pressing Delete with a wire pulled out and dropped")

    # Delete removes the picked node and the wires into it and out of it, and nothing else.
    win.move(*middle(b))
    xdo("click", 1)
    picked(b, what="before deleting a node")
    xdo("key", "Delete")
    win.move(*rest)
    shows([a, c, source, target], (source, target, 0), what="after deleting a node")
    gone = win.settled()
    assert not wire_from(gone, a), "the wire into the deleted node is still there"
    assert wire_look(gone, wire) is None, "the wire out of the deleted node is still there"
    assert not wire_into(gone, c, 0), "a wire still goes into the input the deleted node fed"
    picked(what="after deleting a node")
    xdo("key", "Delete")
    assert win.settled() == gone, "a second Delete removed something"

    # An input that lost its wire with the node takes a new one.
    win.drag(dot(a, OUTPUT), dot(c, 0))
    win.move(*rest)
    shows([a, c, source, target], (a, c, 0), (source, target, 0), what="after wiring to a freed input")

    # A node that has been dragged is picked, and Backspace removes it as Delete does.
    win.drag(middle(a), (middle(a)[0] - 20, middle(a)[1] + 60))
    a = (a[0] - 20, a[1] + 60)
    win.move(*rest)
    picked(a, what="after dragging a node")
    xdo("key", "BackSpace")
    shows([c, source, target], (source, target, 0), what="after deleting a dragged node")
    assert not wire_from(win.capture(), a), "the wire out of the deleted node is still there"

    # Delete takes a node out of the hand that is dragging it, which then holds nothing.
    win.move(*middle(c))
    xdo("mousedown", 1)
    win.move(middle(c)[0] + 30, middle(c)[1] + 30)
    picked((c[0] + 30, c[1] + 30), what="dragging a node before deleting it")
    xdo("key", "Delete")
    shows([source, target], (source, target, 0), what="after deleting a node being dragged")
    cursor.expect("grab", "after deleting a node being dragged")
    held = win.settled()
    win.move(middle(c)[0] - 40, middle(c)[1] + 10)
    xdo("mouseup", 1)
    win.move(*rest)
    assert win.settled() == held, "something moved after the dragged node was deleted"

    # Deleting the node a wire comes out of frees the input at the wire's other end.
    win.move(*middle(source))
    xdo("click", 1)
    xdo("key", "Delete")
    win.move(*rest)
    shows([target], what="after deleting the node a wire comes out of")
    alone = win.capture()
    assert not wire_from(alone, source), "the wire out of the deleted node is still there"
    assert not wire_into(alone, target, 0), "a wire still goes into the input the deleted node fed"
    fresh = (300, 70)
    win.drag((ITEM_X + 30, ITEM_Y + 12), (fresh[0] + 30, fresh[1] + 12))
    win.drag(dot(fresh, OUTPUT), dot(target, 0))
    win.move(*rest)
    nodes[:] = [fresh, target]
    shows(nodes, (fresh, target, 0), what="after wiring a new node to the freed input")


def faded(source, background, keep):
    """What the canvas shows where an image is mixed with nothing, which keeps so many
    percent of the image and lets the background through the rest: rows of colour values."""
    alpha = (255 * keep + 50) // 100
    through = [value * (255 - alpha) / 255 for value in background]
    return [[(value * keep + 50) // 100 + through[i % 3] for i, value in enumerate(row)] for row in source]


def doubled(source, mode, percent):
    """What the canvas shows where a mode mixes an image with a second copy of itself at
    a strength: rows of pixels."""

    def mixed(value):
        product = (value * value + 127) // 255
        other = {"normal": value, "multiply": product, "screen": 2 * value - product}[mode]
        return (value * (100 - percent) + other * percent + 50) // 100

    return [bytes(mixed(value) for value in row) for row in source]


def flag_at(rows, left, top):
    """How wide the flag is whose top-left corner is at a place on the canvas: 0 if none is."""
    row, across = rows[top + 5], range(left, min(left + 45, len(rows[0]) // 3))
    behind = [x for x in across if row[x * 3 : x * 3 + 3] == FLAG]
    return behind[-1] + 1 - left if behind and behind[0] == left else 0


def flag_widths(rows, corner):
    """How wide the flags above and below the left end of the node at a corner are."""
    left = corner[0] - PORT_R
    return (
        flag_at(rows, left, corner[1] - FLAG_REACH),
        flag_at(rows, left, corner[1] + NODE_H + FLAG_REACH - 11),
    )


def knob(rows, corner, y=SLIDER_Y):
    """How many pixels along its track the knob is on a slider of the node at a corner, and
    whether it is lit. On the slider of a Blend node, that is its strength in percent."""
    row = rows[corner[1] + y]
    colours = {x: row[x * 3 : x * 3 + 3] for x in range(corner[0] + 4, corner[0] + NODE_W - 4)}
    found = [x for x, colour in colours.items() if colour in (KNOB, KNOB_LIT)]
    assert found, "the slider has no knob"
    # The knob is the widest stretch of its colour: a ring round it has a dark edge between.
    runs = [[found[0]]]
    for x in found[1:]:
        if x == runs[-1][-1] + 1:
            runs[-1].append(x)
        else:
            runs.append([x])
    found = max(runs, key=len)
    return (found[0] + found[-1] + 1) // 2 - corner[0] - SLIDER_X, colours[found[0]] == KNOB_LIT


def ringed(rows, corner, y=SLIDER_Y):
    """Whether the knob on a slider of the node at a corner has a ring round it, which marks
    the slider that the arrow keys nudge: yellow just above the knob."""
    x = corner[0] + SLIDER_X + knob(rows, corner, y)[0]
    r, g, b = rows[corner[1] + y - 6][x * 3 : x * 3 + 3]
    return r >= 0xE0 and b < 0xA0


def blend_checks(win, cursor, nodes, source, opened):
    """The canvas shows what is wired into a Preview node: the image, from an Image node, or
    two inputs mixed by a Blend node, at the strength its slider is set to."""
    left, top = opened[:2]
    rest = (300, 560)  # a place on the canvas with nothing near it
    first, second, blend, preview = (40, 60), (40, 140), (300, 100), (560, 100)
    blank = [win.background * IMAGE_W] * IMAGE_H

    def body(corner):
        """A point on the node at a corner that is on none of its dots, nor on a slider."""
        return (corner[0] + NODE_W // 2, corner[1] + 12)

    def place(item_y, corner):
        win.drag((ITEM_X + 30, item_y + 12), (corner[0] + 30, corner[1] + 12))
        win.move(*rest)

    def wire(start, end):
        win.drag(dot(start, OUTPUT), end)
        win.move(*rest)

    def remove(corner):
        win.move(*body(corner))
        xdo("click", 1)
        xdo("key", "Delete")
        win.move(*rest)

    def image(rows):
        """The part of the canvas where the image is."""
        return [row[left * 3 : (left + IMAGE_W) * 3] for row in rows[top : top + IMAGE_H]]

    def shows(expected, what):
        """Wait for the image's place to show these rows exactly."""
        win.wait_for(True, what, lambda rows: image(rows) == expected)

    def shows_faded(keep, what):
        """Wait for it to show so many percent of the image, to within a rounding."""
        wanted = faded(source, win.background, keep)

        def furthest(rows):
            pairs = zip(image(rows), wanted)
            return max(abs(a - b) for row, want in pairs for a, b in zip(row, want))

        win.wait_for(True, what, lambda rows: furthest(rows) <= 1)

    def slider(percent):
        """The point on the Blend node's slider that stands for a strength."""
        return (blend[0] + SLIDER_X + percent, blend[1] + SLIDER_Y)

    def slid(percent, what, lit=True):
        win.wait_for((percent, lit), what, lambda rows: knob(rows, blend))

    def figure():
        """A point on the Blend node's strength in figures."""
        return (blend[0] + FIGURE_X + 18, blend[1] + FIGURE_Y + 8)

    def typing(rows):
        """Whether that strength is in the box it is typed into."""
        x, y = blend[0] + FIGURE_X + 3, blend[1] + FIGURE_Y
        return rows[y][x * 3 : x * 3 + 3] == NODE_PICKED

    def type_strength(*keys):
        """Click the strength and press some keys."""
        win.move(*figure())
        xdo("click", 1)
        win.wait_for(True, "after clicking a strength", typing)
        for key in keys:
            xdo("key", key)

    def button():
        """The middle of the button for the Blend node's menu."""
        return (blend[0] + BUTTON[0], blend[1] + BUTTON[1])

    def menu(rows):
        """Whether that menu is open: its top edge shows below the node's name."""
        x, y = blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y
        return rows[y][x * 3 : x * 3 + 3] == NODE_EDGE

    def open_menu():
        win.move(*button())
        xdo("click", 1)
        win.wait_for(True, "after clicking the button for a menu", menu)

    def pick(mode, clicks=1):
        """Open the menu and click a mode in it."""
        open_menu()
        win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + MENU_ROW * MODES.index(mode) + 10)
        cursor.expect("pointer", "pointing at a mode")
        xdo("click", "--repeat", clicks, "--delay", 60, 1)
        win.wait_for(False, f"after picking {mode}", menu)
        win.move(*rest)

    # Starting again with nothing on the canvas, which shows the image at actual size.
    for corner in nodes:
        remove(corner)
    win.wait_for([], "after removing every node", nodes_shown)
    shows(source, "with no nodes")

    # Each of the palette's four nodes shows an open hand and leaves its own kind of node.
    for item_y in (IMAGE_Y, ITEM_Y, COLOR_Y, PREVIEW_Y):
        win.move(ITEM_X + 30, item_y + 12)
        cursor.expect("grab", "over each of the palette's nodes")
    # The Color node is taller than the others, and the hand shows all the way down it.
    win.move(ITEM_X + 30, COLOR_Y - 6)
    cursor.expect_plain("between two of the palette's nodes")
    win.move(ITEM_X + 30, COLOR_Y + COLOR_H - 6)
    cursor.expect("grab", "at the foot of the palette's Color node")
    win.move(ITEM_X + 30, COLOR_Y + COLOR_H + 6)
    cursor.expect_plain("below the palette's Color node")
    place(IMAGE_Y, first)
    place(IMAGE_Y, second)
    place(PREVIEW_Y, preview)
    win.wait_for([first, second, preview], "after dropping image and preview nodes", nodes_shown)
    shows(source, "with a Preview node that has no wire")
    before = win.settled()

    # An Image node has no input for a wire to go into, and a Preview node no output to
    # pull one out of: a drag from where that would be moves the node.
    wire(first, (second[0], second[1] + NODE_H // 2))
    assert win.settled() == before, "a wire went into an Image node"
    edge = (preview[0] + NODE_W - 2, preview[1] + NODE_H // 2)
    win.drag(edge, (edge[0] + 20, edge[1] + 10))
    preview = (preview[0] + 20, preview[1] + 10)
    win.wait_for([first, second, preview], "after dragging a Preview node by its right edge", nodes_shown)
    into = dot(preview, 0, inputs=1)

    # Wired straight into the Preview node, the image shows as it is.
    wire(first, into)
    assert wire_into(win.settled(), preview, 0, inputs=1), "no wire into the Preview node"
    shows(source, "an Image node wired to the Preview node")

    # Through a new Blend node, with nothing in its other input, half of it shows: the
    # slider starts in the middle.
    place(ITEM_Y, blend)
    wire(first, dot(blend, 0))
    wire(blend, into)
    slid(50, "a new Blend node", lit=False)
    shows_faded(50, "an image mixed with nothing at half strength")

    # The Blend node's inputs are named on flags above and below its left end, the lower
    # with the longer name, and those of the other nodes are not.
    placed = win.settled()
    flags = flag_widths(placed, blend)
    assert 0 < flags[0] < flags[1], f"flags {flags} on a Blend node's inputs"
    assert [flag_widths(placed, corner) for corner in (first, second, preview)] == [(0, 0)] * 3
    # A Blend node being carried from the palette has none yet.
    carried = (150, 300)
    win.move(ITEM_X + 30, ITEM_Y + 12)
    xdo("mousedown", 1)
    win.move(carried[0] + 30, carried[1] + 12)
    win.wait_for(node_box(carried), "carrying a Blend node", lambda rows: changed_bounds(rows, placed))
    xdo("key", "Escape")
    xdo("mouseup", 1)
    win.move(*rest)
    win.wait_for(None, "after putting a Blend node back", lambda rows: changed_bounds(rows, placed))

    # A flag that the canvas's edge would cut off shows whole somewhere else. With no room
    # above or below the node it goes beside the dot it names, on the left, or on the right
    # when the node is in a corner. Past the side of the canvas it slides along the node.
    def flagged(corner, upper, lower, what):
        """Take the Blend node to a corner and wait for its flags to be at two places."""
        nonlocal blend
        win.drag((blend[0] + 8, blend[1] + 20), (corner[0] + 8, corner[1] + 20))
        blend = corner
        win.move(*rest)
        win.wait_for(flags, what, lambda rows: (flag_at(rows, *upper), flag_at(rows, *lower)))

    home, above, below, beside = blend, -FLAG_REACH, NODE_H + 2, PORT_R + 2
    x, y = 300, 5
    flagged((x, y), (x - beside - flags[0], y), (x - PORT_R, y + below), "at the top edge")
    y = win.h - NODE_H - 5
    flagged((x, y), (x - PORT_R, y + above), (x - beside - flags[1], y + NODE_H - 11), "at the bottom edge")
    x, y = 2, 200
    flagged((x, y), (0, y + above), (0, y + below), "at the left edge")
    y = 5
    flagged((x, y), (x + NODE_W + beside, y), (0, y + below), "in the top-left corner")
    y = win.h - NODE_H - 5
    flagged((x, y), (0, y + above), (x + NODE_W + beside, y + NODE_H - 11), "in the bottom-left corner")
    x, y = win.w - 20, 200
    flagged((x, y), (win.w - flags[0], y + above), (win.w - flags[1], y + below), "at the right edge")
    flagged(home, (home[0] - PORT_R, home[1] + above), (home[0] - PORT_R, home[1] + below), "back in the open")
    xdo("click", 1)

    # Mixed with a second copy of itself, at any strength, it is the image again exactly.
    wire(second, dot(blend, 1))
    shows(source, "an image mixed with a second copy at half strength")

    # The slider's knob lights up under the pointer, between arrows, and the node does not.
    win.move(*slider(30))
    slid(50, "pointing at a slider")
    cursor.expect("ew-resize", "pointing at a slider")
    assert lit_shown(win.capture()) == [], "the node is lit as well as its slider"

    # Pressed, the knob comes to the pointer and follows it, and the node is picked and stays put.
    xdo("mousedown", 1)
    slid(30, "pressing a slider")
    win.move(blend[0] + SLIDER_X + 80, blend[1] - 30)
    slid(80, "sliding")
    cursor.expect("ew-resize", "sliding")
    win.wait_for([blend], "sliding", picked_shown)
    xdo("mouseup", 1)
    win.move(*rest)
    slid(80, "after sliding", lit=False)
    cursor.expect("grab", "after sliding")
    win.wait_for(sorted([first, second, blend, preview]), "after sliding", nodes_shown)
    shows(source, "an image mixed with a second copy at another strength")

    # Without the second copy, what is left of the image is what the slider has not taken.
    win.move(*wire_middle(second, blend, 1))
    xdo("click", 1)
    xdo("key", "Delete")
    win.move(*rest)
    shows_faded(20, "after removing the wire into a Blend node's second input")

    # The slider stops at its ends: all of the second input, which is nothing, or none.
    win.drag(slider(80), slider(140))
    slid(100, "a slider taken past its right end", lit=False)
    shows(blank, "nothing at full strength")
    win.drag(slider(100), slider(-40))
    slid(0, "a slider taken past its left end", lit=False)
    shows(source, "nothing at no strength")

    # Escape puts a slider back where it was.
    win.move(*slider(0))
    xdo("mousedown", 1)
    win.move(*slider(60))
    slid(60, "sliding before Escape")
    shows_faded(40, "sliding before Escape")
    xdo("key", "Escape")
    shows(source, "after pressing Escape on a slider")
    win.move(*slider(70))
    xdo("mouseup", 1)
    slid(0, "after letting go of a slider put back")
    win.drag(slider(0), slider(60))
    win.move(*rest)
    shows_faded(40, "after sliding again")

    # The strength in figures shows a text cursor, and the node does not light up there.
    win.move(*figure())
    cursor.expect("text", "pointing at a strength")
    resting = win.settled()
    assert lit_shown(resting) == [] and not typing(resting)

    # A click there starts typing, which changes nothing until Enter gives the node what
    # was typed in place of what it had.
    type_strength("2", "5")
    typed = win.settled()
    assert knob(typed, blend) == (60, False), "typing moved the slider before Enter"
    assert picked_shown(typed) == [blend] and typing(typed)
    xdo("key", "Return")
    slid(25, "after typing a strength", lit=False)
    shows_faded(75, "after typing a strength")
    win.wait_for(False, "after typing a strength", typing)

    # The digits go to the strength, not to the keys that zoom, and stop at 100.
    type_strength("1", "0", "0")
    win.settled()
    assert win.zoom_percent() == 100, win.zoom_percent()
    xdo("key", "KP_Enter")
    slid(100, "after typing 100", lit=False)
    shows(blank, "after typing 100")
    type_strength("4", "0", "Return")
    slid(40, "after typing 40", lit=False)
    type_strength("2", "5", "0", "Return")
    slid(100, "after typing 250", lit=False)

    # Escape gives up what was typed, and leaves the node picked.
    type_strength("7", "Escape")
    win.wait_for(False, "after pressing Escape on a typed strength", typing)
    slid(100, "after pressing Escape on a typed strength", lit=False)
    win.wait_for([blend], "after pressing Escape on a typed strength", picked_shown)

    # Backspace and Delete take digits off rather than the node, and Enter with none typed
    # leaves the strength alone.
    type_strength("3", "5", "BackSpace", "0", "Return")
    slid(30, "after correcting a typed strength", lit=False)
    type_strength("Delete", "Delete", "BackSpace", "Return")
    win.wait_for(False, "after typing no strength", typing)
    slid(30, "after typing no strength", lit=False)
    win.wait_for(sorted([first, second, blend, preview]), "after typing no strength", nodes_shown)

    # A press anywhere else keeps what was typed.
    type_strength("6", "0")
    win.move(*rest)
    xdo("click", 1)
    win.wait_for(False, "after clicking away from a typed strength", typing)
    slid(60, "after clicking away from a typed strength", lit=False)
    shows_faded(40, "after clicking away from a typed strength")

    # A drag from the strength moves the node, as from the rest of it, and types nothing.
    win.drag(figure(), (figure()[0] + 30, figure()[1] + 20))
    blend = (blend[0] + 30, blend[1] + 20)
    win.wait_for([blend], "after dragging a node by its strength", picked_shown)
    assert not typing(win.settled()), "a drag from a strength started typing"
    assert flag_widths(win.settled(), blend) == flags, "the flags did not move with their node"
    win.drag(figure(), (figure()[0] - 30, figure()[1] - 20))
    blend = (blend[0] - 30, blend[1] - 20)
    win.move(*rest)
    win.wait_for([blend], "after dragging a node back by its strength", picked_shown)
    slid(60, "after dragging a node by its strength", lit=False)

    # The button beside the node's mode shows a pointing hand, and a click on it opens the
    # menu of modes. Pointing at one changes nothing.
    wire(second, dot(blend, 1))
    shows(source, "an image mixed with a second copy again")
    win.move(*button())
    cursor.expect("pointer", "pointing at the button for a menu")
    assert not menu(win.settled()), "the menu is open before a click"
    open_menu()
    win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + MENU_ROW + 10)
    cursor.expect("pointer", "pointing at a mode")
    assert image(win.settled()) == source, "pointing at a mode changed what shows"

    # A click on a mode shuts the menu and what shows follows at once, at the node's strength.
    xdo("click", 1)
    win.wait_for(False, "after picking a mode", menu)
    shows(doubled(source, "multiply", 60), "an image multiplied with a second copy")
    win.move(*rest)
    win.wait_for(sorted([first, second, blend, preview]), "after picking a mode", nodes_shown)
    slid(60, "after picking a mode", lit=False)
    type_strength("1", "0", "0", "Return")
    shows(doubled(source, "multiply", 100), "an image multiplied with a second copy in full")
    pick("screen")
    shows(doubled(source, "screen", 100), "an image screened with a second copy in full")
    type_strength("3", "5", "Return")
    shows(doubled(source, "screen", 35), "an image screened with a second copy")

    # Escape shuts the menu and nothing else, as do a click on the button again and a
    # press anywhere else. A click elsewhere on the node does not open it.
    open_menu()
    xdo("key", "Escape")
    win.wait_for(False, "after pressing Escape on a menu", menu)
    win.wait_for([blend], "after pressing Escape on a menu", picked_shown)
    open_menu()
    xdo("click", 1)
    win.wait_for(False, "after clicking the button of an open menu", menu)
    open_menu()
    win.move(*rest)
    xdo("click", 1)
    win.wait_for(False, "after clicking away from a menu", menu)
    win.move(*body(blend))
    xdo("click", 1)
    win.move(*rest)
    win.wait_for([blend], "after clicking a Blend node", picked_shown)
    assert not menu(win.settled()), "a click on a node's name opened its menu"
    shows(doubled(source, "screen", 35), "after shutting a menu without picking a mode")

    # With nothing in the second input, screening leaves the image and multiplying nothing.
    win.move(*wire_middle(second, blend, 1))
    xdo("click", 1)
    xdo("key", "Delete")
    win.move(*rest)
    shows(source, "an image screened with nothing")
    pick("multiply")
    shows_faded(65, "an image multiplied with nothing")

    # A double-click on a mode picks it and does no more: it neither fits the canvas nor
    # reaches the slider underneath.
    pick("normal", clicks=2)
    win.settled()
    assert win.zoom_percent() == 100, win.zoom_percent()
    slid(35, "after double-clicking a mode", lit=False)
    shows_faded(65, "an image mixed with nothing again")
    type_strength("6", "0", "Return")
    win.move(*rest)
    shows_faded(40, "after typing a strength again")

    # Of two Preview nodes with wires into them, the one on top shows: the newer one, until
    # the other is pressed.
    newer = (560, 200)
    place(PREVIEW_Y, newer)
    wire(first, dot(newer, 0, inputs=1))
    shows(source, "a second Preview node")
    win.move(*body(preview))
    xdo("click", 1)
    win.move(*rest)
    shows_faded(40, "after pressing the first Preview node")
    win.move(*body(newer))
    xdo("click", 1)
    shows(source, "after pressing the second Preview node")
    xdo("key", "Delete")
    win.move(*rest)
    shows_faded(40, "after removing the second Preview node")

    # With no wire into a Preview node, the canvas goes back to the image.
    remove(blend)
    win.wait_for([first, second, preview], "after removing the Blend node", nodes_shown)
    shows(source, "after removing the Blend node")
    return first, second, preview


def adjusted(rows, brightness=0, contrast=0, saturation=0):
    """What a Color node makes of rows of pixels that nothing shows through, with each of
    its settings somewhere from -100 to 100: rows of pixels."""
    half = Fraction(1, 2)

    def whole(value):
        return min(max(math.floor(value + half), 0), 255)

    def toned(value):
        """Brightness takes a value that share of the way to white, or to black, and contrast
        then takes it further from mid-grey, to any distance, or draws it in, all the way."""
        white = Fraction(abs(brightness), 100) * (255 if brightness > 0 else 0)
        away = value * Fraction(100 - abs(brightness), 100) + white - 255 * half
        if contrast == 100:
            return 255 if away > 0 else 0 if away < 0 else whole(255 * half)
        times = Fraction(100, 100 - contrast) if contrast > 0 else Fraction(100 + contrast, 100)
        return whole(255 * half + away * times)

    tones = [toned(value) for value in range(256)]
    made = {}

    def pixel(colour):
        """Saturation takes each colour further from the grey as light as it, up to twice as
        far, or draws it in, all the way."""
        if colour not in made:
            r, g, b = (tones[value] for value in colour)
            grey = Fraction(54 * r + 183 * g + 19 * b, 256)
            times = Fraction(100 + saturation, 100)
            made[colour] = bytes(whole(grey + (value - grey) * times) for value in (r, g, b))
        return made[colour]

    return [b"".join(pixel(row[i : i + 3]) for i in range(0, len(row), 3)) for row in rows]


def color_checks(win, cursor, nodes, source, opened):
    """A Color node adjusts the brightness, contrast and saturation of what is wired into it,
    and the canvas keeps up with each of its sliders for as long as it is slid."""
    left, top = opened[:2]
    rest = (300, 560)  # a place on the canvas with nothing near it
    first, second, preview = nodes
    blend, color = (210, 100), (380, 68)
    into = dot(preview, 0, inputs=1)
    blank = [win.background * IMAGE_W] * IMAGE_H
    now = dict.fromkeys(SETTINGS, 0)  # what the Color node's sliders are set to

    def place(item_y, corner):
        win.drag((ITEM_X + 30, item_y + 12), (corner[0] + 30, corner[1] + 12))
        win.move(*rest)

    def wire(start, end):
        win.drag(start, end)
        win.move(*rest)

    def image(rows):
        """The part of the canvas where the image is."""
        return [row[left * 3 : (left + IMAGE_W) * 3] for row in rows[top : top + IMAGE_H]]

    def shows(expected, what):
        """Wait for the image's place to show these rows exactly."""
        win.wait_for(True, what, lambda rows: image(rows) == expected)

    def shows_through(keep, what):
        """Wait for it to show, to within a rounding, what the Color node makes of so many
        percent of the image, which lets the background through the rest. The node adjusts
        the image's colours as they are before that share is taken of them."""
        alpha = (255 * keep + 50) // 100
        kept = [bytes((value * keep + 50) // 100 for value in row) for row in source]
        whole = [bytes(min((value * 255 + alpha // 2) // alpha, 255) for value in row) for row in kept]
        through = [value * (255 - alpha) / 255 for value in win.background]
        wanted = [
            [(value * alpha + 127) // 255 + through[i % 3] for i, value in enumerate(row)]
            for row in adjusted(whole, **now)
        ]

        def furthest(rows):
            pairs = zip(image(rows), wanted)
            return max(abs(a - b) for row, want in pairs for a, b in zip(row, want))

        win.wait_for(True, what, lambda rows: furthest(rows) <= 1)

    def track(setting):
        """How far below the top of the Color node the track of one of its sliders is."""
        return SETTING_Y + SETTING_ROW * SETTINGS.index(setting)

    def slider(setting, value):
        """The point on one of the Color node's sliders that stands for a value: its track
        is half as many pixels long as there are values from one end to the other."""
        return (color[0] + SLIDER_X + (value + 100) // 2, color[1] + track(setting))

    def slid(setting, value, what, lit=True):
        win.wait_for(((value + 100) // 2, lit), what, lambda rows: knob(rows, color, track(setting)))

    def reset():
        """A point on the Color node's Reset, at the far end from its name."""
        return (color[0] + FIGURE_X + 18, color[1] + FIGURE_Y + 8)

    def rings(rows):
        """Check for wait_for: the sliders of the Color node whose knobs have rings round them."""
        return [setting for setting in SETTINGS if ringed(rows, color, track(setting))]

    def click_slider(setting):
        """Click one of the sliders where its knob is, which leaves it set as it is."""
        win.move(*slider(setting, now[setting]))
        xdo("click", 1)
        win.move(*rest)
        win.wait_for([setting], f"after clicking the {setting} slider", rings)

    def nudge(key, setting, steps):
        """Press an arrow key and wait for one of the sliders to be a step up, or down, which
        is as far as sliding it by a pixel takes it, and for the canvas to show that."""
        xdo("key", key)
        now[setting] += 2 * steps
        slid(setting, now[setting], f"after pressing {key} to take {setting} to {now[setting]}", lit=False)
        shows(adjusted(source, **now), f"after pressing {key} to take {setting} to {now[setting]}")

    def unmoved(what):
        """Give the canvas time to change, and check that it shows what it did."""
        assert image(win.settled()) == adjusted(source, **now), what

    def slide(setting, value):
        """Take one of the sliders from where it is to a value, or as far that way as it goes."""
        win.drag(slider(setting, now[setting]), slider(setting, value))
        now[setting] = min(max(value, -100), 100)
        win.move(*rest)
        slid(setting, now[setting], f"after sliding {setting} to {value}", lit=False)

    # A Color node from the palette is taller than the other nodes, and has three sliders
    # that start in the middle. On its own it changes nothing.
    place(COLOR_Y, color)
    win.wait_for([color], "after dropping a Color node", lambda rows: nodes_shown(rows, COLOR_H))
    win.wait_for([first, second, preview], "after dropping a Color node", nodes_shown)
    for setting in SETTINGS:
        slid(setting, 0, f"the {setting} of a new Color node", lit=False)
    shows(source, "a Color node with no wires")
    # With every slider at 0 its Reset has nothing to put back, and is a part of the node
    # like any other.
    win.move(*reset())
    cursor.expect("grab", "pointing at the Reset of a new Color node")
    win.wait_for([color], "pointing at the Reset of a new Color node", lambda rows: lit_shown(rows, COLOR_H))
    win.move(*rest)

    # It has one input and an output, half-way down its sides. An image wired through it
    # shows as it is while the sliders are in the middle.
    wire(dot(first, OUTPUT), dot(color, 0, inputs=1, height=COLOR_H))
    wire(dot(color, OUTPUT, height=COLOR_H), into)
    wired = win.settled()
    assert wire_into(wired, color, 0, inputs=1, height=COLOR_H), "no wire into the Color node"
    assert wire_into(wired, preview, 0, inputs=1), "no wire out of the Color node"
    shows(source, "an image through a new Color node")

    # A slider's knob lights up under the pointer, between arrows, and the node does not.
    win.move(*slider("brightness", -20))
    slid("brightness", 0, "pointing at a Color node's slider")
    cursor.expect("ew-resize", "pointing at a Color node's slider")
    assert lit_shown(win.capture(), COLOR_H) == [], "the node is lit as well as its slider"

    # Pressed, the knob comes to the pointer, and for as long as it is held the canvas
    # keeps up with it: at each place it is taken to, the image shows that much brighter
    # or darker before it is taken on to the next.
    xdo("mousedown", 1)
    for value in (-20, 30, 64, -100, 40):
        point = slider("brightness", value)
        win.move(point[0], point[1] + (value - 30) // 4)
        slid("brightness", value, f"sliding brightness to {value}")
        shows(adjusted(source, brightness=value), f"while sliding brightness to {value}")
    cursor.expect("ew-resize", "sliding brightness")
    win.wait_for([color], "sliding brightness", lambda rows: picked_shown(rows, COLOR_H))
    xdo("mouseup", 1)
    win.move(*rest)
    now["brightness"] = 40
    slid("brightness", 40, "after sliding brightness", lit=False)
    cursor.expect("grab", "after sliding brightness")
    shows(adjusted(source, **now), "after sliding brightness")

    # Contrast works on what brightness made, and saturation on what the two made.
    slide("contrast", 50)
    shows(adjusted(source, **now), "after sliding contrast")
    slide("saturation", -60)
    shows(adjusted(source, **now), "after sliding saturation")
    for setting in SETTINGS:
        slid(setting, now[setting], f"the {setting} once all three are set", lit=False)

    # Escape puts a slider back where it was, and the canvas with it.
    win.move(*slider("saturation", -60))
    xdo("mousedown", 1)
    win.move(*slider("saturation", 80))
    slid("saturation", 80, "sliding saturation before Escape")
    shows(adjusted(source, **{**now, "saturation": 80}), "sliding saturation before Escape")
    xdo("key", "Escape")
    shows(adjusted(source, **now), "after pressing Escape on a Color node's slider")
    win.move(*slider("saturation", 90))
    xdo("mouseup", 1)
    slid("saturation", -60, "after letting go of a slider put back")
    win.move(*rest)

    # The slider that was pressed last has a ring round its knob, and no other has. A click
    # on a slider's knob leaves it set as it was and brings the ring to it.
    win.wait_for(["saturation"], "after sliding saturation", rings)
    click_slider("brightness")
    slid("brightness", 40, "after clicking the brightness slider", lit=False)
    unmoved("a click on a slider's knob changed what shows")

    # The arrow keys then nudge that slider, a step for each press: right and up take it
    # up and left and down take it down, by 2, as sliding it by a pixel does. The other
    # sliders stay as they are.
    for key in ("Right", "Right", "Up", "Left", "Down", "Left", "Left"):
        nudge(key, "brightness", 1 if key in ("Right", "Up") else -1)
    assert now == dict(brightness=38, contrast=50, saturation=-60), now
    nudge("Right", "brightness", 1)
    win.wait_for(["brightness"], "after nudging brightness", rings)
    slid("brightness", 40, "after nudging brightness there and back", lit=False)

    # They stop at the slider's ends.
    slide("saturation", 180)
    xdo("key", "Right")
    xdo("key", "Up")
    unmoved("an arrow key nudged a slider past its top end")
    slid("saturation", 100, "after nudging a slider at its top end", lit=False)
    nudge("Left", "saturation", -1)
    nudge("Right", "saturation", 1)
    slide("saturation", -180)
    xdo("key", "Left")
    xdo("key", "Down")
    unmoved("an arrow key nudged a slider past its bottom end")
    slid("saturation", -100, "after nudging a slider at its bottom end", lit=False)
    nudge("Right", "saturation", 1)
    slide("saturation", -60)

    # A click on another slider takes the ring and the keys to it.
    click_slider("contrast")
    nudge("Down", "contrast", -1)
    nudge("Up", "contrast", 1)

    # A press anywhere else leaves the keys no slider to nudge, as on the node's name,
    # which picks the node. So does Escape, which leaves nothing picked.
    win.move(color[0] + 60, color[1] + 15)
    xdo("click", 1)
    win.move(*rest)
    win.wait_for([], "after clicking a Color node's name", rings)
    win.wait_for([color], "after clicking a Color node's name", lambda rows: picked_shown(rows, COLOR_H))
    for key in ("Right", "Up", "Left", "Left"):
        xdo("key", key)
    unmoved("an arrow key nudged a slider after a click on the node's name")
    click_slider("saturation")
    xdo("key", "Escape")
    win.wait_for([], "after pressing Escape on a slider that was clicked", rings)
    win.wait_for([], "after pressing Escape on a slider", lambda rows: picked_shown(rows, COLOR_H))
    for key in ("Right", "Up", "Left", "Left"):
        xdo("key", key)
    unmoved("an arrow key nudged a slider after Escape")
    for setting in SETTINGS:
        slid(setting, now[setting], f"the {setting} after the arrow keys had no slider", lit=False)

    # The sliders stop at their ends. With saturation all the way down only greys are
    # left, and all the way up colours are twice as far from grey.
    slide("saturation", -180)
    greys = adjusted(source, **now)
    assert all(row[i] == row[i + 1] == row[i + 2] for row in greys for i in range(0, len(row), 3))
    shows(greys, "with no saturation")
    slide("saturation", 180)
    shows(adjusted(source, **now), "with all the saturation there is")
    # With contrast all the way down everything is mid-grey, and all the way up every
    # colour value is either none or all.
    slide("contrast", -180)
    shows([bytes((128, 128, 128)) * IMAGE_W] * IMAGE_H, "with no contrast")
    slide("contrast", 180)
    stark = adjusted(source, **now)
    assert {value for row in stark for value in row} == {0, 255}
    shows(stark, "with all the contrast there is")
    # With brightness all the way up everything is white, and all the way down black.
    slide("brightness", 180)
    shows([bytes((255, 255, 255)) * IMAGE_W] * IMAGE_H, "with all the brightness there is")
    slide("brightness", -180)
    shows([bytes((0, 0, 0)) * IMAGE_W] * IMAGE_H, "with no brightness")
    assert now == dict(brightness=-100, contrast=100, saturation=100), now

    # After a Blend node, it adjusts what that node mixes.
    slide("brightness", -20)
    slide("contrast", 30)
    slide("saturation", 40)
    place(ITEM_Y, blend)
    wire(dot(first, OUTPUT), dot(blend, 0))
    wire(dot(second, OUTPUT), dot(blend, 1))
    win.move(blend[0] + BUTTON[0], blend[1] + BUTTON[1])
    xdo("click", 1)
    win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + MENU_ROW * MODES.index("multiply") + 10)
    xdo("click", 1)
    win.move(*rest)
    shows(adjusted(source, **now), "with a Blend node that is not wired to the Color node")
    wire(dot(blend, OUTPUT), dot(color, 0, inputs=1, height=COLOR_H))
    shows(adjusted(doubled(source, "multiply", 50), **now), "a Color node after a Blend node")

    # The canvas keeps up with the Blend node's slider through the Color node...
    win.move(blend[0] + SLIDER_X + 50, blend[1] + SLIDER_Y)
    xdo("mousedown", 1)
    for percent in (80, 15, 70):
        win.move(blend[0] + SLIDER_X + percent, blend[1] + SLIDER_Y)
        shows(adjusted(doubled(source, "multiply", percent), **now), f"while sliding a strength to {percent}")
    xdo("mouseup", 1)
    win.move(*rest)
    # ...as it does when the arrow keys nudge that slider, a percent for each press...
    win.wait_for(True, "after sliding a strength", lambda rows: ringed(rows, blend) and rings(rows) == [])
    for key, percent in (("Left", 69), ("Down", 68), ("Right", 69), ("Up", 70)):
        xdo("key", key)
        shows(adjusted(doubled(source, "multiply", percent), **now), f"after pressing {key} on a strength")
    # ...and with the Color node's own sliders after that.
    slide("brightness", 10)
    shows(adjusted(doubled(source, "multiply", 70), **now), "after sliding brightness after a Blend node")

    # Where the Blend node lets the canvas through, so does the Color node, which adjusts
    # the colours of what there is. Brightness all the way up leaves that much white.
    win.move(*wire_middle(second, blend, 1))
    xdo("click", 1)
    xdo("key", "Delete")
    win.move(*rest)
    shows_through(30, "after removing the wire into the Blend node's second input")
    slide("brightness", 180)
    alpha = (255 * 30 + 50) // 100
    win.wait_for(
        True,
        "a see-through image at full brightness",
        lambda rows: all(
            abs(value - alpha - win.background[i % 3] * (255 - alpha) / 255) <= 1
            for row in image(rows)
            for i, value in enumerate(row)
        ),
    )
    slide("brightness", 10)
    shows_through(30, "after sliding brightness back")

    # With no Blend node there is nothing for it to adjust, whatever its settings, until
    # an image is wired into it again.
    win.move(blend[0] + NODE_W // 2, blend[1] + 12)
    xdo("click", 1)
    xdo("key", "Delete")
    win.move(*rest)
    win.wait_for([first, second, preview], "after removing the Blend node", nodes_shown)
    shows(blank, "a Color node with nothing wired into it")
    slide("contrast", -40)
    shows(blank, "after sliding the contrast of nothing")
    wire(dot(second, OUTPUT), dot(color, 0, inputs=1, height=COLOR_H))
    shows(adjusted(source, **now), "with an image wired into the Color node again")

    # A drag from anywhere but a dot or a slider moves the node, with its wires, and
    # changes none of its settings: from its name, or from a setting's.
    for hold in ((60, 15), (30, SETTING_Y + SETTING_ROW - 11)):
        win.drag((color[0] + hold[0], color[1] + hold[1]), (color[0] + hold[0] + 30, color[1] + hold[1] + 20))
        color = (color[0] + 30, color[1] + 20)
        win.move(*rest)
        win.wait_for([color], "after dragging a Color node", lambda rows: picked_shown(rows, COLOR_H))
        for setting in SETTINGS:
            slid(setting, now[setting], f"the {setting} of a Color node that was dragged", lit=False)
    moved = win.settled()
    assert wire_into(moved, color, 0, inputs=1, height=COLOR_H), "the wire in did not follow the node"
    assert ends_at(wire_from(moved, color, COLOR_H), into, within=PORT_R + 3), "nor did the wire out"
    shows(adjusted(source, **now), "after dragging a Color node")

    # Once a slider is off 0, Reset shows a pointing hand, and the node does not light up
    # there. A drag from it moves the node and puts nothing back.
    win.move(*reset())
    cursor.expect("pointer", "pointing at Reset")
    win.move(*rest)
    xdo("click", 1)
    win.move(*reset())
    win.wait_for([color], "pointing at Reset", lambda rows: nodes_shown(rows, COLOR_H))
    assert lit_shown(win.settled(), COLOR_H) == [], "the node is lit as well as its Reset"
    win.drag(reset(), (reset()[0] - 30, reset()[1] - 20))
    color = (color[0] - 30, color[1] - 20)
    win.move(*rest)
    win.wait_for([color], "after dragging a Color node by its Reset", lambda rows: picked_shown(rows, COLOR_H))
    for setting in SETTINGS:
        slid(setting, now[setting], f"the {setting} of a Color node dragged by its Reset", lit=False)
    shows(adjusted(source, **now), "after dragging a Color node by its Reset")

    # A click on it puts all three sliders back to 0 at once, which leaves the image as it
    # is and Reset with nothing more to do. That goes for a slider that the arrow keys
    # were nudging, which loses its ring.
    click_slider("contrast")
    nudge("Up", "contrast", 1)
    assert all(now.values()), now
    win.move(*reset())
    xdo("click", 1)
    now.update(dict.fromkeys(SETTINGS, 0))
    for setting in SETTINGS:
        slid(setting, 0, f"the {setting} after Reset", lit=False)
    shows(source, "after Reset")
    win.wait_for([], "after Reset", rings)
    cursor.expect("grab", "pointing at Reset with nothing to put back")
    # The keys then nudge nothing, so what was put back stays put back.
    for key in ("Right", "Up", "Left", "Left", "Down"):
        xdo("key", key)
    unmoved("an arrow key nudged a slider after Reset")
    for setting in SETTINGS:
        slid(setting, 0, f"the {setting} after Reset and the arrow keys", lit=False)
    xdo("click", 1)
    win.move(*rest)
    win.wait_for([color], "after clicking Reset twice", lambda rows: picked_shown(rows, COLOR_H))
    shows(source, "after clicking Reset twice")
    # The sliders go on from there.
    slide("contrast", 30)
    shows(adjusted(source, **now), "after sliding contrast after Reset")

    # Delete removes the picked Color node and its wires, which leaves the Preview node
    # with none, and the canvas with the image as it is.
    xdo("key", "Delete")
    win.wait_for([], "after removing the Color node", lambda rows: nodes_shown(rows, COLOR_H))
    win.wait_for([first, second, preview], "after removing the Color node", nodes_shown)
    shows(source, "after removing the Color node")

class Session:
    """A viewer of its own, opened on the image, or on another if one is given, and on a
    graph file if one is given, with the boxes that it opens over its window. It keeps its
    settings, its list of recent files and the folder it last used in a folder of its own,
    away from those of whoever runs the checks, and its boxes for choosing a file start in
    that folder unless the viewer says otherwise."""

    def __init__(self, tmp, *graph, image=IMAGE):
        settings = os.path.join(tmp, "config", "glib-2.0", "settings")
        os.makedirs(settings, exist_ok=True)
        with open(os.path.join(settings, "keyfile"), "w", encoding="utf-8") as file:
            file.write("[org/gtk/settings/file-chooser]\nstartup-mode='cwd'\n")
        env = dict(
            os.environ,
            GSETTINGS_BACKEND="keyfile",
            XDG_CONFIG_HOME=os.path.join(tmp, "config"),
            XDG_DATA_HOME=os.path.join(tmp, "data"),
            XDG_STATE_HOME=os.path.join(tmp, "state"),
        )
        self.name = os.path.basename(image)
        self.viewer = subprocess.Popen([VIEWER, image, *graph], env=env, cwd=tmp)
        try:
            self.wid = xdo(
                "search", "--sync", "--all", "--onlyvisible", "--pid", self.viewer.pid, "--name", self.name
            ).split()[0]
            self.win = Window(self.wid)
            xdo("windowfocus", "--sync", self.wid)
        except BaseException:
            self.close()
            raise

    def close(self):
        self.viewer.terminate()
        self.viewer.wait()

    def boxes(self):
        """The boxes that are open over the window, each with its title."""
        found = subprocess.run(
            ["xdotool", "search", "--onlyvisible", "--pid", str(self.viewer.pid)],
            capture_output=True,
            text=True,
        ).stdout.split()
        boxes = {}
        for wid in found:
            try:
                if wid != self.wid:
                    boxes[wid] = xdo("getwindowname", wid)
            except subprocess.CalledProcessError:
                pass  # it shut in the meantime
        return boxes

    def box(self, title, what):
        """Wait for a box with some title to open, which then takes what is typed. The ones
        that ask or tell something have no title, and the ones that choose a file do."""
        deadline = time.monotonic() + 5
        while True:
            boxes = self.boxes()
            if list(boxes.values()) == [title]:
                xdo("windowfocus", "--sync", *boxes)
                return next(iter(boxes))
            assert time.monotonic() < deadline, f"{what}: expected a box titled {title!r}, found {boxes}"
            time.sleep(0.05)

    def alone(self, what):
        """Wait for the window to have no box over it, and give it the keys again."""
        deadline = time.monotonic() + 5
        while self.boxes():
            assert time.monotonic() < deadline, f"{what}: left open {self.boxes()}"
            time.sleep(0.05)
        xdo("windowfocus", "--sync", self.wid)

    def choose(self, title, path, what):
        """Give a file's name to the box that asks for one, and accept it, or accept the
        name that the box offers if none is given."""
        chooser = self.box(title, what)
        # A box to save or export with has the name ready to type over, and one to open
        # with takes a name once it is asked to.
        if path is not None:
            xdo("key", "ctrl+l" if title == "Open Graph" else "ctrl+a")
            xdo("type", path)
        # It takes the name as it was typed once it has looked through the folder, which
        # takes it a moment: before that, Enter would have it finish the name off with
        # that of a file there, or do nothing. Enter is pressed again if nothing comes of
        # it, though not at once, when it would answer whatever box opens next.
        time.sleep(0.6)
        deadline = time.monotonic() + 8
        while chooser in self.boxes():
            assert time.monotonic() < deadline, f"{what}: the box did not take {path}"
            xdo("key", "Return")
            patience = time.monotonic() + 1.5
            while chooser in self.boxes() and time.monotonic() < patience:
                time.sleep(0.05)

    def answer(self, key, what):
        """Press a key in the box that asks or tells something."""
        self.box("", what)
        xdo("key", key)

    def titled(self, graph, zoom, what):
        """Wait for the window's title to name a graph, if there is one to speak of, then
        the image and the zoom."""
        title = f"{graph} \u2014 {self.name} \u2014 {zoom}%" if graph else f"{self.name} \u2014 {zoom}%"
        deadline = time.monotonic() + 3
        while (found := xdo("getwindowname", self.wid)) != title:
            assert time.monotonic() < deadline, f"{what}: expected the title {title!r}, found {found!r}"
            time.sleep(0.05)

    def quiet(self, what):
        """Give a box time to open, and check that none has."""
        time.sleep(0.4)
        assert not self.boxes(), f"{what}: opened {self.boxes()}"


def graph_checks(cursor, source):
    """A graph is saved to a file and opened from it again, in another viewer, with its
    nodes, its wires and what each node is set to as they were."""
    rest = (300, 560)  # a place on the canvas with nothing near it
    pan = (40, 30)  # how far the view is moved before the graph is saved
    notch = (360, 200)  # where it is later zoomed about
    track = SETTING_Y + 2 * SETTING_ROW  # how far down a Color node its Saturation slider is

    def moved(corner, zoom=1):
        """Where the node that was dropped at a corner is once the view has been moved, and
        then zoomed if it has: a node keeps its size, and its centre a place on the image."""
        size = (NODE_W, COLOR_H if corner == color else NODE_H)
        middle = [corner[i] + pan[i] + size[i] / 2 for i in range(2)]
        return tuple(round(notch[i] + (middle[i] - notch[i]) * zoom - size[i] / 2) for i in range(2))

    def command(name):
        """The middle of one of the palette's buttons for the graph."""
        return (ITEM_X + NODE_W // 2, COMMAND_Y + 12 + COMMAND_ROW * COMMANDS.index(name))

    def saturation(corner, value):
        """The point on a Color node's Saturation slider that stands for a value."""
        return (corner[0] + SLIDER_X + (value + 100) // 2, corner[1] + track)

    def held(path):
        """What a graph file holds, which is JSON."""
        with open(path, encoding="utf-8") as file:
            return json.load(file)

    def set_to(path, kind, setting):
        """What a graph file has one of the settings of its node of some kind as."""
        return next(node[setting] for node in held(path)["nodes"] if node["kind"] == kind)

    first, second, blend, color, preview = (40, 60), (40, 160), (230, 100), (420, 80), (620, 110)
    mixed = adjusted(doubled(source, "multiply", 73), brightness=20, contrast=-30, saturation=40)

    with tempfile.TemporaryDirectory() as tmp:
        kept, other = os.path.join(tmp, "first.json"), os.path.join(tmp, "second.json")

        # A viewer opens with no graph to speak of, and so with nothing for Save to do: its
        # button is no button, where Open and Save As show a pointing hand.
        session = Session(tmp)
        try:
            win = session.win
            left, top = (win.w - IMAGE_W) // 2, (win.h - IMAGE_H) // 2
            win.wait_for_bounds((left, top, left + IMAGE_W, top + IMAGE_H), what="on opening again")
            session.titled(None, 100, "on opening again")
            for name in ("open", "save as"):
                win.move(*command(name))
                cursor.expect("pointer", f"pointing at the button to {name}")
            win.move(*command("save"))
            deadline = time.monotonic() + 2
            while cursor.name() == "pointer":
                assert time.monotonic() < deadline, "a pointing hand on Save with nothing to save"
                time.sleep(0.02)
            xdo("click", 1)
            xdo("key", "ctrl+s")
            session.quiet("Save with nothing to save")
            # Nor has it a view to save while there is no file for that to go in.
            xdo("key", "plus")
            session.titled(None, 120, "after zooming with no graph")
            win.move(*command("open"))
            win.move(*command("save"))
            xdo("click", 1)
            session.quiet("Save with only a view to save")
            assert cursor.name() != "pointer", "a pointing hand on Save with only a view to save"
            xdo("key", "1")
            win.wait_for_bounds((left, top, left + IMAGE_W, top + IMAGE_H), what="back at actual size")
            win.move(*rest)
            empty = win.capture(palette=True)

            # Two Image nodes go into a Blend node, that into a Color node and that into a
            # Preview node, and every setting there is gets one that a new node does not have.
            items = (IMAGE_Y, IMAGE_Y, ITEM_Y, COLOR_Y, PREVIEW_Y)
            for item_y, corner in zip(items, (first, second, blend, color, preview)):
                win.drag((ITEM_X + 30, item_y + 12), (corner[0] + 30, corner[1] + 12))
            win.drag(dot(first, OUTPUT), dot(blend, 0))
            win.drag(dot(second, OUTPUT), dot(blend, 1))
            win.drag(dot(blend, OUTPUT), dot(color, 0, inputs=1, height=COLOR_H))
            win.drag(dot(color, OUTPUT, height=COLOR_H), dot(preview, 0, inputs=1))
            win.move(blend[0] + BUTTON[0], blend[1] + BUTTON[1])
            xdo("click", 1)
            row = MENU_ROW * MODES.index("multiply") + 10
            win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + row)
            cursor.expect("pointer", "pointing at a mode to save")
            xdo("click", 1)
            win.move(blend[0] + FIGURE_X + 18, blend[1] + FIGURE_Y + 8)
            cursor.expect("text", "pointing at a strength to save")
            xdo("click", 1)
            xdo("key", "7", "3", "Return")
            for slider, value in enumerate((20, -30, 40)):
                y = color[1] + SETTING_Y + slider * SETTING_ROW
                win.drag((color[0] + SLIDER_X + 50, y), (color[0] + SLIDER_X + (value + 100) // 2, y))
            # The view moves too, and nothing is left picked.
            win.drag(rest, (rest[0] + pan[0], rest[1] + pan[1]))
            xdo("key", "Escape")
            win.move(*rest)
            before = win.settled()

            def image(rows):
                """The part of the canvas where the image is."""
                x, y = left + pan[0], top + pan[1]
                return [row[x * 3 : (x + IMAGE_W) * 3] for row in rows[y : y + IMAGE_H]]

            def whole(rows, zoom=1):
                """Whether the canvas shows the whole graph: each node, with a wire into
                each of its inputs."""
                low = sorted(moved(corner, zoom) for corner in (first, second, blend, preview))
                tall = moved(color, zoom)
                return (
                    nodes_shown(rows) == low
                    and nodes_shown(rows, COLOR_H) == [tall]
                    and wire_into(rows, moved(blend, zoom), 0)
                    and wire_into(rows, moved(blend, zoom), 1)
                    and wire_into(rows, tall, 0, inputs=1, height=COLOR_H)
                    and wire_into(rows, moved(preview, zoom), 0, inputs=1)
                )

            assert whole(before), "the graph to save is not all there"
            assert knob(before, moved(blend)) == (73, False), knob(before, moved(blend))
            assert image(before) == mixed, "the graph to save does not show what it makes of the image"
            session.titled("*Untitled", 100, "with a graph that no file has")
            changed = win.capture(palette=True)
            assert changed[:GRAPH_Y] == empty[:GRAPH_Y], "a graph changed the palette's nodes"
            assert changed[GRAPH_Y:] != empty[GRAPH_Y:], "the palette shows no change to the graph"

            # Ctrl+S asks where to save a graph that has no file, and saves it there. The
            # window is then named for the file, and Save has nothing more to do.
            xdo("key", "ctrl+s")
            session.choose("Save Graph", kept, "saving a graph for the first time")
            session.alone("after saving a graph")
            session.titled("first.json", 100, "after saving a graph")
            # The file is JSON that reads as the graph does: the view, by the point of the
            # image at the canvas's top-left corner, then a line for each node from the bottom
            # one up, which are the ones that were pressed last. A node has its centre's
            # place on the image, and the ids of the nodes that are wired into it.
            image, blended = {"kind": "image", "x": -308}, {"mode": "multiply", "strength": 73}
            adjusted_by = {"brightness": 20, "contrast": -30, "saturation": 40}
            assert held(kept) == {
                "version": 1,
                "view": {"fit": False, "zoom": 1, "left": -left - pan[0], "top": -top - pan[1]},
                "nodes": [
                    {"id": 1, **image, "y": -192},
                    {"id": 2, **image, "y": -92},
                    {"id": 3, "kind": "preview", "x": 272, "y": -142, "input": 5},
                    {"id": 4, "kind": "blend", "x": -118, "y": -152, **blended, "base": 1, "layer": 2},
                    {"id": 5, "kind": "color", "x": 72, "y": -140, **adjusted_by, "input": 4},
                ],
            }, held(kept)
            # It is laid out for reading, with numbers as they would be written by hand.
            with open(kept, encoding="utf-8") as file:
                lines = file.read().split("\n")
            assert lines == [
                "{",
                '  "version": 1,',
                '  "view": { "fit": false, "zoom": 1, "left": -448, "top": -302 },',
                '  "nodes": [',
                '    { "id": 1, "kind": "image", "x": -308, "y": -192 },',
                '    { "id": 2, "kind": "image", "x": -308, "y": -92 },',
                '    { "id": 3, "kind": "preview", "x": 272, "y": -142, "input": 5 },',
                '    { "id": 4, "kind": "blend", "x": -118, "y": -152, "mode": "multiply", "strength": 73,'
                ' "base": 1, "layer": 2 },',
                '    { "id": 5, "kind": "color", "x": 72, "y": -140, "brightness": 20, "contrast": -30,'
                ' "saturation": 40, "input": 4 }',
                "  ]",
                "}",
                "",
            ], lines
            win.wait_for(True, "after saving a graph", lambda rows: rows == before)
            saved = win.capture(palette=True)
            assert saved[GRAPH_Y:] not in (empty[GRAPH_Y:], changed[GRAPH_Y:]), "the palette shows no file"
            xdo("key", "ctrl+s")
            session.quiet("Save with nothing more to save")
        finally:
            session.close()

        # Another viewer opens with none of it. Ctrl+O asks which file to open, and puts on
        # the canvas all that was there when it was saved, where it was, in the same view.
        session = Session(tmp)
        try:
            win = session.win
            win.wait_for([], "on opening without the graph", nodes_shown)
            xdo("key", "ctrl+o")
            session.choose("Open Graph", kept, "opening a graph")
            session.alone("after opening a graph")
            win.wait_for(True, "after opening a graph", lambda rows: rows == before)
            session.titled("first.json", 100, "after opening a graph")
            win.wait_for(True, "the palette after opening a graph", lambda rows: rows == saved, palette=True)

            # Those are nodes like any others. Clicking the one on top, by a slider where its
            # knob is, changes nothing; nudging the slider does, which a star in the title
            # says for as long as the graph is not what the file has.
            tall = moved(color)
            win.move(*saturation(tall, 40))
            xdo("click", 1)
            win.move(*rest)
            win.wait_for(True, "after clicking a slider", lambda rows: ringed(rows, tall, track))
            session.titled("first.json", 100, "after clicking a slider of a graph from a file")
            xdo("key", "Right")
            session.titled("*first.json", 100, "after nudging a slider of a graph from a file")
            win.wait_for((71, False), "after nudging a slider", lambda rows: knob(rows, tall, track))
            xdo("key", "Left")
            session.titled("first.json", 100, "after nudging the slider back")
            xdo("key", "Up")
            session.titled("*first.json", 100, "after nudging the slider again")

            # Ctrl+S saves that to the graph's file, without asking where, and Save then has
            # nothing more to do.
            xdo("key", "Escape", "ctrl+s")
            session.titled("first.json", 100, "after saving a graph to its file")
            session.quiet("saving a graph to its file")
            assert set_to(kept, "color", "saturation") == 42 and held(kept)["view"]["zoom"] == 1, held(kept)
            win.wait_for(True, "the palette after saving a graph", lambda rows: rows == saved, palette=True)

            # Zooming, which moves the view as well, is no change to the graph: the title has
            # no star. But the file has the view too, so Save is there to save this one,
            # until the view is back as the file has it.
            win.scroll(notch, 1)
            win.move(*rest)
            session.titled("first.json", 120, "after zooming a graph from a file")
            win.wait_for(True, "Save after zooming", lambda rows: rows != saved, palette=True)
            win.scroll(notch, -1)
            win.move(*rest)
            win.wait_for(True, "the palette after zooming back", lambda rows: rows == saved, palette=True)
            xdo("key", "ctrl+s")
            session.quiet("Save with the view as it was saved")
            win.scroll(notch, 1)
            win.move(*rest)
            zoomed = win.settled()
            assert whole(zoomed, ZOOM_STEP), "the graph is not all there after zooming"
            assert knob(zoomed, moved(color, ZOOM_STEP), track) == (71, False)
            xdo("key", "ctrl+s")
            win.wait_for(True, "the palette after saving a view", lambda rows: rows == saved, palette=True)
            session.titled("first.json", 120, "after saving a view")
            session.quiet("saving a view")
            assert set_to(kept, "color", "saturation") == 42 and held(kept)["view"]["zoom"] == 1.2, held(kept)
            with open(kept, encoding="utf-8") as file:
                assert '"zoom": 1.2, ' in file.read(), "the zoom is not written as it would be by hand"
            assert win.settled() == zoomed, "saving a view changed the canvas"
        finally:
            session.close()

        # A graph file named along with the image is on the canvas from the start.
        session = Session(tmp, kept)
        try:
            win = session.win
            tall = moved(color, ZOOM_STEP)
            win.wait_for(True, "on opening with a graph", lambda rows: rows == zoomed)
            session.titled("first.json", 120, "on opening with a graph")

            # The Save As button asks where to save even a graph that has a file, which is
            # then the other one. A name with no ending is given a graph file's, .json.
            win.move(*command("save as"))
            xdo("click", 1)
            session.choose("Save Graph", other[: -len(".json")], "saving a graph to another file")
            session.alone("after saving a graph to another file")
            session.titled("second.json", 120, "after saving a graph to another file")
            assert held(other) == held(kept), "the other file does not hold the same graph"

            # That might be the name of a file that is there, which is replaced only if
            # the answer is that it should be.
            win.move(*saturation(tall, 42))
            xdo("click", 1)
            xdo("key", "Up")
            session.titled("*second.json", 120, "after changing a graph saved twice")
            for key, title in (("Escape", "*second.json"), ("alt+r", "second.json")):
                win.move(*command("save as"))
                xdo("click", 1)
                session.choose("Save Graph", other[: -len(".json")], "saving a graph over a file")
                session.answer(key, "saving a graph over a file")
                session.alone(f"after answering {key} to saving a graph over a file")
                session.titled(title, 120, f"after answering {key}")
                assert set_to(other, "color", "saturation") == (44 if key == "alt+r" else 42), held(other)
            assert set_to(kept, "color", "saturation") == 42, "saving to another file changed the first"

            # Opening a graph over one with changes asks first. Escape leaves it be, on the
            # Open button or with Ctrl+O, and Discard goes on to ask for the file to open.
            xdo("key", "Up", "Escape")
            win.move(*rest)
            session.titled("*second.json", 120, "after changing a graph again")
            changed = win.settled()
            win.move(*command("open"))
            xdo("click", 1)
            session.answer("Escape", "opening over a changed graph")
            session.alone("after declining to open over a changed graph")
            win.move(*rest)
            assert win.settled() == changed, "declining to open a graph changed the canvas"
            # The graph that is opened comes with the view it was saved in, whatever the
            # view is by now.
            xdo("key", "1")
            session.titled("*second.json", 100, "before opening over a changed graph")
            xdo("key", "ctrl+o")
            session.answer("alt+d", "opening over a changed graph with Ctrl+O")
            session.choose("Open Graph", kept, "opening over a changed graph")
            session.alone("after opening over a changed graph")
            win.wait_for(True, "after opening over a changed graph", lambda rows: rows == zoomed)
            session.titled("first.json", 120, "after opening over a changed graph")
            assert set_to(other, "color", "saturation") == 44, "discarded changes were saved"

            # A file that holds no graph is not opened, which a box says, and the graph on
            # the canvas stays.
            xdo("key", "ctrl+o")
            session.choose("Open Graph", IMAGE, "opening an image as a graph")
            session.answer("Return", "opening an image as a graph")
            session.alone("after opening an image as a graph")
            session.titled("first.json", 120, "after opening an image as a graph")
            assert win.settled() == zoomed, "a file with no graph changed the canvas"

            # Closing the window asks first as well, if the graph has changes. Escape keeps
            # the window open, and Save saves them to the graph's file before it closes.
            win.move(*saturation(tall, 42))
            xdo("click", 1)
            xdo("key", "Down")
            session.titled("*first.json", 120, "before closing")
            cursor.ask_to_close(session.wid)
            session.answer("Escape", "closing with changes")
            session.alone("after declining to close")
            assert session.viewer.poll() is None, "the viewer closed all the same"
            cursor.ask_to_close(session.wid)
            session.answer("alt+s", "closing with changes again")
            assert session.viewer.wait(timeout=5) == 0, "the viewer did not close cleanly"
            assert set_to(kept, "color", "saturation") == 40, held(kept)
        finally:
            session.close()

        # With no changes it closes without asking, whatever has become of the view.
        session = Session(tmp, kept)
        try:
            session.win.wait_for(True, "on opening with a graph again", lambda rows: whole(rows, ZOOM_STEP))
            xdo("key", "1")
            session.titled("first.json", 100, "after zooming a graph before closing")
            cursor.ask_to_close(session.wid)
            assert session.viewer.wait(timeout=5) == 0, "the viewer did not close cleanly"
        finally:
            session.close()

        # The boxes that ask for a file to open, or for one to save a graph that has none
        # to, start in the folder that a graph was last opened from or saved to, be that by
        # a viewer before this one, where a name alone is enough for a file. Here that is
        # the folder a graph was last saved to...
        apart = os.path.join(tmp, "apart")
        os.mkdir(apart)
        third = os.path.join(apart, "third.json")
        session = Session(tmp, kept)
        try:
            xdo("key", "ctrl+shift+s")
            session.choose("Save Graph", third, "saving a graph to another folder")
            session.alone("after saving a graph to another folder")
            session.titled("third.json", 120, "after saving a graph to another folder")
        finally:
            session.close()
        session = Session(tmp)
        try:
            xdo("key", "ctrl+o")
            session.choose("Open Graph", "third.json", "opening a graph from the folder last saved to")
            session.alone("after opening a graph from the folder last saved to")
            session.titled("third.json", 120, "after opening a graph from the folder last saved to")
            # ...which a graph opened from another folder puts an end to...
            xdo("key", "ctrl+o")
            session.choose("Open Graph", kept, "opening a graph from the first folder again")
            session.alone("after opening a graph from the first folder again")
            session.titled("first.json", 120, "after opening a graph from the first folder again")
        finally:
            session.close()
        # ...and here the folder of the graph that the viewer before was started with.
        Session(tmp, third).close()
        session = Session(tmp)
        try:
            session.win.drag((ITEM_X + 30, ITEM_Y + 12), (330, 212))
            session.titled("*Untitled", 100, "with a graph to save to the folder last opened from")
            xdo("key", "ctrl+s")
            session.choose("Save Graph", "fourth", "saving a graph to the folder last opened from")
            session.alone("after saving a graph to the folder last opened from")
            session.titled("fourth.json", 100, "after saving a graph to the folder last opened from")
            assert os.path.exists(os.path.join(apart, "fourth.json")), os.listdir(apart)
            assert not os.path.exists(os.path.join(tmp, "fourth.json")), os.listdir(tmp)
            xdo("key", "ctrl+o")
            session.choose("Open Graph", "third.json", "opening a graph from the folder last opened from")
            session.alone("after opening a graph from the folder last opened from")
            session.titled("third.json", 120, "after opening a graph from the folder last opened from")
        finally:
            session.close()
        # A folder that has gone since is not looked in: the box starts where it otherwise
        # would, which for these viewers is the folder they were started in.
        os.rename(apart, apart + "-moved")
        session = Session(tmp)
        try:
            xdo("key", "ctrl+o")
            session.choose("Open Graph", "second.json", "opening a graph after its folder has gone")
            session.alone("after opening a graph after its folder has gone")
            session.titled("second.json", 120, "after opening a graph after its folder has gone")
        finally:
            session.close()

        # A file need not be laid out as the viewer lays one out, so long as it is JSON:
        # its nodes may have any ids, and it may say more than the viewer has a use for. One
        # that leaves the view out opens in the view there is.
        hand = os.path.join(tmp, "hand.graph")
        with open(hand, "w", encoding="utf-8") as file:
            file.write(
                '{"nodes":[{"kind":"preview","id":20,"input":7,"x":3.0e2,"y":-100,"note":"by hand \\u2713"},'
                '\n{"id":7,"kind":"\\u0069mage","x":-2E2,"y":-100.0,"tags":[null,true,{}]}],"version":1}'
            )
        session = Session(tmp, hand)
        try:
            win = session.win
            left, top = (win.w - IMAGE_W) // 2, (win.h - IMAGE_H) // 2
            source_at, preview_at = (left - 200 - 60, top - 100 - 20), (left + 300 - 60, top - 100 - 20)
            win.move(*rest)
            win.wait_for([source_at, preview_at], "on opening a graph written by hand", nodes_shown)
            assert wire_into(win.settled(), preview_at, 0, inputs=1), "a graph written by hand has no wire"
            session.titled("hand.graph", 100, "on opening a graph written by hand")

            # Nor need its name end as the viewer ends one, to be opened by name: that one
            # did not, and nor does this, which is typed into the box that asks for a file.
            # Its view is as files used to have it, by the point of the image at the centre
            # of the canvas, which here is 20 right of the image's own.
            plain, spot = os.path.join(tmp, "hand.txt"), (left - 20 - 200 - 60, top + 100 - 20)
            with open(plain, "w", encoding="utf-8") as file:
                file.write(
                    '{"version": 1, "view": {"zoom": 1, "x": 92, "y": 48},'
                    ' "nodes": [{"id": 1, "kind": "blend", "x": -200, "y": 100}]}'
                )
            xdo("key", "ctrl+o")
            session.choose("Open Graph", plain, "opening a graph by another name")
            session.alone("after opening a graph by another name")
            win.wait_for([spot], "after opening a graph by another name", nodes_shown)
            session.titled("hand.txt", 100, "after opening a graph by another name")
            # It is saved to the file it came from, whatever that is called.
            win.drag((spot[0] + 60, spot[1] + 12), (spot[0] + 80, spot[1] + 42))
            session.titled("*hand.txt", 100, "after moving a node of a graph by another name")
            xdo("key", "ctrl+s")
            session.titled("hand.txt", 100, "after saving a graph by another name")
            session.quiet("saving a graph by another name")
            assert held(plain)["nodes"] == [
                {"id": 1, "kind": "blend", "x": -180, "y": 130, "mode": "normal", "strength": 50}
            ], held(plain)
            view = {"fit": False, "zoom": 1, "left": 20 - left, "top": -top}
            assert held(plain)["view"] == view, held(plain)
        finally:
            session.close()

        # A graph comes back where it was from the canvas's top-left corner, at the zoom it
        # had, even in a window of another size. One is saved here with the view moved,
        # and another with the view fitted to the canvas, which a larger canvas would
        # otherwise fit at a higher zoom, and so move the nodes apart.
        still = (250, 500)  # a place with nothing near it, on a canvas of any of the sizes
        sized, filled = os.path.join(tmp, "sized.json"), os.path.join(tmp, "filled.json")
        session = Session(tmp)
        try:
            win = session.win
            win.drag((ITEM_X + 30, IMAGE_Y + 12), (330, 212))
            win.drag((ITEM_X + 30, PREVIEW_Y + 12), (630, 112))
            win.drag(dot((300, 200), OUTPUT), dot((600, 100), 0, inputs=1))
            win.drag(still, (still[0] - 70, still[1] + 25))
            xdo("key", "Escape", "ctrl+s")
            session.choose("Save Graph", sized, "saving a graph to open at another size")
            session.alone("after saving a graph to open at another size")
            win.move(*still)
            session.titled("sized.json", 100, "after saving a graph to open at another size")
            moved_view = win.settled()
            assert nodes_shown(moved_view) == [(230, 225), (530, 125)], nodes_shown(moved_view)
            xdo("key", "0")
            session.titled("sized.json", 600, "after fitting a view to save")
            win.drag((ITEM_X + 30, ITEM_Y + 12), (90, 52))
            xdo("key", "Escape", "ctrl+shift+s")
            session.choose("Save Graph", filled, "saving a fitted graph to open at another size")
            session.alone("after saving a fitted graph to open at another size")
            win.move(*still)
            session.titled("filled.json", 600, "after saving a fitted graph to open at another size")
            fitted_view = win.settled()
            assert nodes_shown(fitted_view) == [(60, 40)], nodes_shown(fitted_view)
            assert held(filled)["view"]["fit"] is True, held(filled)
        finally:
            session.close()
        for wider, taller in ((160, 100), (-100, -80)):
            session = Session(tmp)
            try:
                xdo("windowsize", "--sync", session.wid, PALETTE_W + 960 + wider, 640 + taller)
                win = Window(session.wid)
                assert (win.w, win.h) == (960 + wider, 640 + taller), (win.w, win.h)
                left, top = (win.w - IMAGE_W) // 2, (win.h - IMAGE_H) // 2
                win.wait_for_bounds((left, top, left + IMAGE_W, top + IMAGE_H), what="after sizing a window")
                win.move(*still)

                def as_before(before):
                    """Check for wait_for: whether as much of the canvas as there was before, or
                    as there is now if that is less, shows what it did then."""
                    w, h = min(win.w, 960) * 3, min(win.h, 640)
                    return lambda rows: [row[:w] for row in rows[:h]] == [row[:w] for row in before[:h]]

                xdo("key", "ctrl+o")
                session.choose("Open Graph", sized, "opening a graph at another size")
                session.alone("after opening a graph at another size")
                what = f"a graph in a canvas {wider} wider and {taller} taller"
                win.wait_for(True, what, as_before(moved_view))
                session.titled("sized.json", 100, "after opening a graph at another size")
                # A fitted view would not fit a canvas that is smaller than the image is in it.
                if wider > 0:
                    xdo("key", "ctrl+o")
                    session.choose("Open Graph", filled, "opening a fitted graph at another size")
                    session.alone("after opening a fitted graph at another size")
                    win.wait_for(True, "a fitted graph in a larger canvas", as_before(fitted_view))
                    session.titled("filled.json", 600, "after opening a fitted graph at another size")
            finally:
                session.close()
        # In a canvas of the size it was fitted to, that view is fitted still, and goes on
        # following the size of the window.
        session = Session(tmp, filled)
        try:
            session.win.move(*still)
            session.win.wait_for(True, "a fitted graph at the same size", lambda rows: rows == fitted_view)
            session.titled("filled.json", 600, "on opening a fitted graph")
            xdo("windowsize", "--sync", session.wid, PALETTE_W + 960 + 160, 640 + 100)
            session.titled("filled.json", 700, "after sizing the window of a fitted graph")
        finally:
            session.close()

        # A file that is not JSON is not opened, nor is one that could not have been saved
        # from the canvas, and the viewer says what is wrong with it.
        def graph(*nodes):
            return json.dumps({"version": 1, "nodes": nodes})

        one, two = {"id": 1, "kind": "blend", "x": 0, "y": 0}, {"id": 2, "kind": "blend", "x": 200, "y": 0}
        eye, color = {"id": 2, "kind": "preview", "x": 0, "y": 0}, {"id": 2, "kind": "color", "x": 0, "y": 0}
        wrong = [
            ("", "not JSON, as a graph file is: see line 1"),
            ("[graph]\nversion=1\nnodes=0\n", "not JSON, as a graph file is: see line 1"),
            ('{\n  "version": 1,\n  "nodes": [\n    { "id": 1 "kind": "image" }\n  ]\n}\n', "see line 4"),
            ('{"version": 1, "nodes": [],}', "see line 1"),
            ('{"version": 1, "nodes": []} 2', "see line 1"),
            ('{"version": 01, "nodes": []}', "see line 1"),
            ('{"version": 1, "nodes": [{"id": 1, "kind": "im\\age", "x": 0, "y": 0}]}', "see line 1"),
            ('{"version": 1, "nodes": [{"id": 1, "kind": "image", "x": 0, "y": NaN}]}', "see line 1"),
            ("[" * 40 + "]" * 40, "see line 1"),
            ("[]", "not a graph"),
            ('{"nodes": []}', "not a graph"),
            ('{"version": 1, "nodes": {}}', "not a graph"),
            ('{"version": 2, "nodes": []}', "newer version"),
            (graph(one, 2), "Number 2 in its list of nodes has no id of its own"),
            (graph(one, {**eye, "id": 1}), "Number 2 in its list of nodes has no id of its own"),
            (graph(one, {**eye, "id": 2.5}), "Number 2 in its list of nodes has no id of its own"),
            (graph(one, {"id": 2, "x": 0, "y": 0}), "node 2 has no kind"),
            (graph(one, {**eye, "kind": "curves"}), "node 2 has no kind"),
            (graph(one, {"id": 2, "kind": "preview", "x": 0}), "node 2 has no place"),
            (graph(one, {**eye, "y": "0"}), "node 2 has no place"),
            (graph(one, eye).replace('"y": 0}]', '"y": 1e999}]'), "node 2 has no place"),
            (graph({**one, "mode": "overlay"}, two), "node 1 has no mode"),
            (graph({**one, "strength": 101}, two), "node 1 has a strength"),
            (graph({**one, "strength": 50.5}, two), "node 1 has a strength"),
            (graph(one, {**color, "contrast": -101}), "node 2 has a contrast"),
            (graph(one, {**color, "contrast": "much"}), "node 2 has a contrast"),
            (graph({**one, "layer": 3}, two), "node 1 has a wire into its layer from node 3"),
            (graph({**one, "base": 1}, two), "node 1 has a wire into its base from node 1"),
            (graph({**one, "base": 2}, {**two, "layer": 1}), "node 2 has a wire into its layer from node 1"),
            (graph(one, {**eye, "input": 2}), "node 2 has a wire into its input from node 2"),
            (graph({**one, "base": 2}, eye), "node 1 has a wire into its base from node 2"),
            (graph({**one, "mask": 255}, two), "node 1 has a mask that is not a PNG image"),
            (graph({**one, "mask": ""}, two), "node 1 has a mask that is not a PNG image"),
            (graph(one, {**two, "mask": "bm90IGEgUE5H"}), "node 2 has a mask that is not a PNG image"),
        ]
        env = dict(os.environ, GSETTINGS_BACKEND="memory")
        for text, why in wrong:
            path = os.path.join(tmp, "wrong.json")
            with open(path, "w", encoding="utf-8") as file:
                file.write(text)
            tried = subprocess.run([VIEWER, IMAGE, path], env=env, capture_output=True, text=True, timeout=10)
            assert tried.returncode == 1 and why in tried.stderr, (text, tried.returncode, tried.stderr)
        # Nor is one that is not there.
        missing = os.path.join(tmp, "third.json")
        tried = subprocess.run([VIEWER, IMAGE, missing], env=env, capture_output=True, text=True, timeout=10)
        assert tried.returncode == 1 and "third.json" in tried.stderr, tried.stderr


def brushed(strokes, everywhere=False):
    """Where on the image a mask lets a blend show after some strokes of the brush, each
    given as whether it adds the blend or takes it away, how far across the brush is, and
    the points of the image that it starts and ends at. A row for each row of the image,
    with True or False for each pixel, or None for one on the soft edge of a stroke that
    changed it, which is somewhere between. With no mask to start from the blend is
    everywhere for a stroke that takes it away, and nowhere for one that adds it."""
    if strokes and not everywhere:
        everywhere = not strokes[0][0]
    cover = [[everywhere] * IMAGE_W for _ in range(IMAGE_H)]
    for adds, across, (x0, y0), (x1, y1) in strokes:
        dx, dy = x1 - x0, y1 - y0
        for j, row in enumerate(cover):
            for i in range(IMAGE_W):
                x, y = i + 0.5 - x0, j + 0.5 - y0
                along = max(0, min(1, (x * dx + y * dy) / (dx * dx + dy * dy))) if dx or dy else 0
                away = math.hypot(x - along * dx, y - along * dy)
                if away <= across / 2 - 1.5:
                    row[i] = adds
                elif away < across / 2 + 1.5 and row[i] != adds:
                    row[i] = None
    return cover


def strays(shown, cover, inside, outside):
    """How many pixels of some rows are not what a mask makes them: those of one image
    where it lets the blend show, and those of another where it does not. The pixels that
    are in between count for nothing."""
    count = 0
    for row, covered, within, without in zip(shown, cover, inside, outside):
        for i, blended in enumerate(covered):
            wanted = within if blended else without
            count += blended is not None and row[i * 3 : i * 3 + 3] != wanted[i * 3 : i * 3 + 3]
    return count


def mask_flag(rows, corner):
    """What the flag above the right end of the Blend node at a corner says of its mask:
    None if there is no flag, "lit" if its name is, as while the mask is painted, and
    otherwise "plain"."""
    right, top = corner[0] + NODE_W + PORT_R, corner[1] - FLAG_REACH
    if rows[top + 5][(right - 2) * 3 : (right - 1) * 3] != FLAG:
        return None
    name = [rows[y][x * 3 : x * 3 + 3] for y in range(top, top + 11) for x in range(right - 30, right)]
    return "lit" if any(r >= 0xC0 and b < 0x90 for r, g, b in name) else "plain"


def mask_checks(cursor, source):
    """A Blend node is given a mask that is painted on the canvas with a brush: it blends
    where the brush has been and leaves the rest of the image as it was. The mask is saved
    with the graph and comes back with it."""
    rest = (300, 560)  # a place on the canvas with nothing near it
    first, blend, other, preview = (40, 60), (230, 100), (230, 200), (620, 110)
    dark = doubled(source, "multiply", 100)
    everywhere = brushed([], everywhere=True)
    white, black = [b"\xff" * IMAGE_W * 3] * IMAGE_H, [b"\0" * IMAGE_W * 3] * IMAGE_H
    # Multiplied by itself, nearly all of the image is darker, which shows where a mask
    # lets that through.
    darker = strays(dark, everywhere, source, source)
    assert darker > IMAGE_W * IMAGE_H * 9 // 10, f"the blend changes only {darker} pixels of the image"

    def body(corner):
        """A point on the node at a corner that is on none of its dots, nor on a slider."""
        return (corner[0] + NODE_W // 2, corner[1] + 12)

    def command(name):
        """The middle of one of the palette's buttons for a mask."""
        return (ITEM_X + NODE_W // 2, MASK_Y + 12 + COMMAND_ROW * MASK_COMMANDS.index(name))

    def held(path):
        """What a graph file holds, which is JSON."""
        with open(path, encoding="utf-8") as file:
            return json.load(file)

    def mask_of(path):
        """The mask that a graph file has for its Blend node: a row of values for each row
        of the image, from 0 for none of the blend to 255 for all of it."""
        given = next(node for node in held(path)["nodes"] if "base" in node)["mask"]
        loader = GdkPixbuf.PixbufLoader.new_with_type("png")
        loader.write(base64.b64decode(given, validate=True))
        loader.close()
        pixbuf = loader.get_pixbuf()
        assert (pixbuf.get_width(), pixbuf.get_height()) == (IMAGE_W, IMAGE_H), "a mask of another size"
        return [row[::3] for row in rgb_rows(pixbuf)]

    with tempfile.TemporaryDirectory() as tmp:
        kept = os.path.join(tmp, "masked.json")
        session = Session(tmp)
        try:
            win = session.win
            left, top = (win.w - IMAGE_W) // 2, (win.h - IMAGE_H) // 2
            win.wait_for_bounds((left, top, left + IMAGE_W, top + IMAGE_H), what="on opening to paint a mask")

            def image(rows):
                """The part of the canvas where the image is."""
                return [row[left * 3 : (left + IMAGE_W) * 3] for row in rows[top : top + IMAGE_H]]

            def at(x, y):
                """Where a point of the image is on the canvas."""
                return (left + x, top + y)

            def shows(cover, what, brush=None, view=False):
                """Wait for the canvas to show the image blended where a mask lets it be,
                and as it is everywhere else, or if it is to show the mask itself, white
                where that lets the blend be and black everywhere else. A brush that is
                still at a point of the image has a ring round it, which is left out."""

                def ring(i, j):
                    away = math.hypot(i + 0.5 - brush[0], j + 0.5 - brush[1]) if brush else 0
                    return abs(away - BRUSH / 2) < 2.5

                seen = [
                    [None if ring(i, j) else lets for i, lets in enumerate(row)]
                    for j, row in enumerate(cover)
                ]
                within, without = (white, black) if view else (dark, source)
                win.wait_for(0, what, lambda rows: strays(image(rows), seen, within, without))

            def stroke(*points, erase=False):
                """Drag the brush through some points of the image, with Shift held if it is
                to take the blend away, and leave the pointer away from the image."""
                if erase:
                    xdo("keydown", "shift")
                win.drag(*(at(*point) for point in points))
                if erase:
                    xdo("keyup", "shift")
                win.move(*rest)

            def button(name, able, what):
                """Point at one of the palette's buttons for a mask, and check whether it is
                a button just now: one shows a pointing hand."""
                win.move(*command(name))
                if able:
                    cursor.expect("pointer", what)
                    return
                deadline = time.monotonic() + 2
                while cursor.name() == "pointer":
                    assert time.monotonic() < deadline, f"{what}: a pointing hand"
                    time.sleep(0.02)

            def flags(*expected, what):
                """Wait for the two Blend nodes to say this of their masks."""
                win.wait_for(expected, what, lambda rows: (mask_flag(rows, blend), mask_flag(rows, other)))

            def size(across):
                """The point on the palette's slider for the brush that stands for a size."""
                along = round(BRUSHES.index(across) * 100 / (len(BRUSHES) - 1))
                return (ITEM_X + SLIDER_X + along, BRUSH_Y)

            def sized(across, what, lit=False):
                """Wait for that slider's knob to be where a size is, to within a pixel."""

                def off(rows):
                    along, shown = knob(rows, (PALETTE_W + ITEM_X, 0), BRUSH_Y)
                    return abs(along - BRUSHES.index(across) * 100 / (len(BRUSHES) - 1)) > 1 or shown != lit

                win.wait_for(False, what, off, palette=True)

            def brush_ring(point, across, what):
                """Wait for the brush to show round the pointer at a place on the canvas:
                a ring so far across, with a dark edge a pixel wide inside and out."""
                win.move(ITEM_X + 60, 20)
                without = win.settled()
                win.move(*point)
                reach = across // 2 + 2
                box = (point[0] - reach, point[1] - reach, point[0] + reach, point[1] + reach)
                win.wait_for(box, what, lambda rows: changed_bounds(rows, without))

            # An Image node goes into both inputs of a Blend node, which multiplies them at
            # full strength, and that into a Preview node: the canvas shows the image
            # darkened all over. A second Blend node has no wires.
            items = (IMAGE_Y, ITEM_Y, ITEM_Y, PREVIEW_Y)
            for item_y, corner in zip(items, (first, blend, other, preview)):
                win.drag((ITEM_X + 30, item_y + 12), (corner[0] + 30, corner[1] + 12))
            win.drag(dot(first, OUTPUT), dot(blend, 0))
            win.drag(dot(first, OUTPUT), dot(blend, 1))
            win.drag(dot(blend, OUTPUT), dot(preview, 0, inputs=1))
            win.move(blend[0] + BUTTON[0], blend[1] + BUTTON[1])
            xdo("click", 1)
            row = MENU_ROW * MODES.index("multiply") + 10
            win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + row)
            cursor.expect("pointer", "pointing at a mode to mask")
            xdo("click", 1)
            win.move(blend[0] + FIGURE_X + 18, blend[1] + FIGURE_Y + 8)
            cursor.expect("text", "pointing at a strength to mask")
            xdo("click", 1)
            xdo("key", "1", "0", "0", "Return", "Escape")
            win.move(*rest)
            shows(everywhere, "a Blend node with no mask")
            flags(None, None, what="Blend nodes with no masks")

            # With no Blend node picked there is no mask to paint: Paint is no button, M
            # does nothing, and the canvas is still dragged about by the image.
            button("paint", False, "Paint with nothing picked")
            xdo("click", 1)
            xdo("key", "m")
            button("remove", False, "Remove with nothing picked")
            win.move(*at(40, 30))
            cursor.expect("grab", "over the image with no mask to paint")
            plain = win.settled()
            win.move(*body(first))
            xdo("click", 1)
            button("paint", False, "Paint with an Image node picked")
            xdo("key", "m", "Escape")
            win.move(*at(40, 30))
            cursor.expect("grab", "over the image with an Image node picked")
            assert win.settled() == plain, "M did something with no Blend node picked"

            # With one picked, Paint is a button, and it takes up a brush: over the canvas
            # the pointer is a cross in a ring as far across as the brush, and the node
            # has a flag that says so. Nothing is painted yet, and the graph is as it was.
            win.move(*body(blend))
            xdo("click", 1)
            button("remove", False, "Remove with a Blend node picked that has no mask")
            button("show", False, "Show with no mask being painted")
            button("paint", True, "Paint with a Blend node picked")
            picked = win.settled()
            xdo("click", 1)
            flags("lit", None, what="after clicking Paint")
            painting = win.settled()
            flag = changed_bounds(painting, picked)
            right, above = blend[0] + NODE_W + PORT_R, blend[1] - FLAG_REACH
            assert flag[1:] == (above, right, above + 11) and 20 < right - flag[0] < 45, flag
            brush_ring(at(40, 30), BRUSH, "the brush over the image")
            cursor.expect("crosshair", "over the image with a mask to paint")
            brush_ring((left - 60, top + 30), BRUSH, "the brush beside the image")
            cursor.expect("crosshair", "beside the image with a mask to paint")
            # It shows wherever a press would paint, which is not on a node, where the
            # pointer is as it ever was.
            win.move(*body(preview))
            cursor.expect("grab", "over a node with a mask to paint")
            lit = (preview[0], preview[1], preview[0] + NODE_W, preview[1] + NODE_H)
            win.wait_for(lit, "over a node with a mask to paint", lambda rows: changed_bounds(rows, painting))
            win.move(*rest)
            shows(everywhere, "before the brush has painted anything")

            # A stroke across the image leaves the blend where the brush went and nowhere
            # else: the rest of the image is as the Image node puts it out. It starts as
            # soon as the button goes down, with a dab the size of the brush.
            strokes = [(True, BRUSH, (30, 48), (30, 48))]
            win.move(*at(30, 48))
            xdo("mousedown", 1)
            shows(brushed(strokes), "a dab of the brush", brush=(30, 48))
            cursor.expect("crosshair", "while painting a mask")
            strokes.append((True, BRUSH, (30, 48), (110, 48)))
            for x in range(40, 111, 10):
                win.move(*at(x, 48))
                time.sleep(0.02)
            xdo("mouseup", 1)
            win.move(*rest)
            shows(brushed(strokes), "a stroke of the brush")
            # V has the canvas show the mask itself in place of the image, white where the
            # brush went and black everywhere else, and then the image again.
            masked = win.settled()
            xdo("key", "v")
            shows(brushed(strokes), "the mask of a stroke of the brush", view=True)
            xdo("key", "v")
            win.wait_for(True, "after pressing V again", lambda rows: rows == masked)
            flags("lit", None, what="after painting a mask")
            button("remove", True, "Remove with a mask to remove")
            win.move(*rest)

            # Another adds to it, and with Shift held one takes the blend away again.
            strokes.append((True, BRUSH, (100, 20), (120, 80)))
            stroke((100, 20), (120, 80))
            shows(brushed(strokes), "a second stroke of the brush")
            strokes.append((False, BRUSH, (72, 10), (72, 90)))
            stroke((72, 10), (72, 90), erase=True)
            shows(brushed(strokes), "a stroke with Shift held")
            masked = win.settled()

            # Ctrl+Z takes back the last stroke, whole, and then the one before it, as far
            # back as the first, which leaves the node with no mask again. With nothing
            # left to take back it does nothing.
            xdo("key", "ctrl+z")
            shows(brushed(strokes[:3]), "after taking back a stroke")
            xdo("key", "ctrl+z")
            shows(brushed(strokes[:2]), "after taking back a second stroke")
            button("remove", True, "Remove with one stroke left of a mask")
            xdo("key", "ctrl+z")
            win.move(*rest)
            shows(everywhere, "after taking back the first stroke")
            button("remove", False, "Remove after taking back the first stroke")
            win.move(*rest)
            bare = win.settled()
            xdo("key", "ctrl+z")
            time.sleep(0.3)
            assert win.settled() == bare, "Ctrl+Z did something with no stroke to take back"
            # Ctrl+Shift+Z makes again what was last taken back, and so does Ctrl+Y, until
            # there is a new stroke: what was taken back before that is gone for good.
            xdo("key", "ctrl+shift+z")
            shows(brushed(strokes[:2]), "after making the first stroke again")
            xdo("key", "ctrl+y")
            shows(brushed(strokes[:3]), "after making the second stroke again")
            stroke((72, 10), (72, 90), erase=True)
            shows(brushed(strokes), "after a new stroke in place of one taken back")
            xdo("key", "ctrl+y", "ctrl+shift+z")
            time.sleep(0.3)
            win.wait_for(True, "after Ctrl+Y with nothing to make again", lambda rows: rows == masked)

            # Esc puts the mask back as it was before the stroke that is under way, and
            # the brush is still there for the next.
            win.move(*at(20, 20))
            xdo("mousedown", 1)
            win.move(*at(60, 80))
            given_up = strokes + [(True, BRUSH, (20, 20), (60, 80))]
            shows(brushed(given_up), "a stroke to give up", brush=(60, 80))
            xdo("key", "Escape")
            win.move(*at(70, 85))
            xdo("mouseup", 1)
            cursor.expect("crosshair", "after giving up a stroke")
            win.move(*rest)
            win.wait_for(True, "after giving up a stroke", lambda rows: rows == masked)

            # ] makes the brush larger and [ smaller, a size at a time, and the ring shows
            # how large. A click is a dab of it.
            xdo("key", "bracketright")
            strokes.append((True, 48, (40, 60), (40, 60)))
            win.move(*at(40, 60))
            xdo("click", 1)
            win.move(*rest)
            shows(brushed(strokes), "a dab of a larger brush")
            xdo("key", "bracketleft", "bracketleft")
            strokes.append((False, 24, (40, 60), (40, 60)))
            win.move(*at(40, 60))
            xdo("keydown", "shift")
            xdo("click", 1)
            xdo("keyup", "shift")
            win.move(*rest)
            shows(brushed(strokes), "a dab of a smaller brush with Shift held")
            brush_ring(rest, 24, "a smaller brush")
            xdo("key", "bracketright")
            brush_ring(rest, BRUSH, "the brush at the size it had")

            # The palette has a slider for the size of the brush, whose knob has kept up
            # with those keys. Sliding it shows the brush in the middle of the canvas, as
            # large as it is making it, and Esc puts it back to the size it had.
            sized(BRUSH, "the slider for a brush of the size it had")
            win.move(ITEM_X + 60, 20)
            unslid = win.settled()
            win.move(*size(BRUSH))
            cursor.expect("ew-resize", "over the slider for the brush")
            xdo("mousedown", 1)
            win.move(*size(64))
            sized(64, "the slider for a larger brush", lit=True)
            middle = (win.w // 2 - 34, win.h // 2 - 34, win.w // 2 + 34, win.h // 2 + 34)
            win.wait_for(middle, "the brush while it is sized", lambda rows: changed_bounds(rows, unslid))
            xdo("key", "Escape")
            xdo("mouseup", 1)
            sized(BRUSH, "the slider after giving up a size", lit=True)
            win.wait_for(None, "after giving up a size", lambda rows: changed_bounds(rows, unslid))
            # Slid to the left it makes a brush small enough for an edge, down to one that
            # is two pixels across, and [ still takes that down a size.
            win.drag(size(BRUSH), size(6))
            sized(6, "the slider for a smaller brush", lit=True)
            strokes.append((True, 6, (132, 8), (132, 8)))
            win.move(*at(132, 8))
            xdo("click", 1)
            win.move(*rest)
            shows(brushed(strokes), "a dab of a brush small enough for an edge")
            unmarked = strays(image(win.capture()), brushed(strokes[:-1]), dark, source)
            assert unmarked, "a dab of a brush small enough for an edge left no mark"
            brush_ring(rest, 6, "a brush small enough for an edge")
            xdo("key", "bracketleft")
            sized(4, "the slider after pressing [")
            win.drag(size(4), (ITEM_X - 10, BRUSH_Y))
            sized(2, "the slider at its left end")
            win.drag(size(2), size(BRUSH))
            sized(BRUSH, "the slider back at the size it had", lit=True)
            brush_ring(rest, BRUSH, "the brush back at the size it had")

            # Nodes are still moved while a mask is painted, and the middle button still
            # moves the view, neither of which paints anything.
            win.drag(body(first), (body(first)[0], body(first)[1] + 30))
            first = (first[0], first[1] + 30)
            win.move(*rest)
            nodes = sorted([first, blend, other, preview])
            panned = sorted((x + 30, y + 20) for x, y in nodes)
            win.wait_for(nodes, "after moving a node with a mask to paint", nodes_shown)
            shows(brushed(strokes), "after moving a node with a mask to paint")
            win.move(*at(40, 30))
            xdo("mousedown", 2)
            cursor.expect("grabbing", "with the middle button down and a mask to paint")
            win.move(*at(70, 50))
            xdo("mouseup", 2)
            win.move(rest[0] + 30, rest[1] + 20)
            win.wait_for(panned, "after moving the view with a mask to paint", nodes_shown)
            win.move(*at(70, 50))
            xdo("mousedown", 2)
            win.move(*at(40, 30))
            xdo("mouseup", 2)
            win.move(*rest)
            win.wait_for(nodes, "after moving the view back", nodes_shown)
            shows(brushed(strokes), "after moving the view with a mask to paint")

            # A press on another Blend node takes the brush to that node's mask, which a
            # stroke then starts. That node feeds nothing, so the canvas shows no change.
            # A press on the first one brings the brush back.
            win.move(*body(other))
            xdo("click", 1)
            flags("plain", "lit", what="after pressing another Blend node")
            stroke((20, 80), (60, 80))
            shows(brushed(strokes), "after painting the mask of a node that feeds nothing")
            # The mask that the canvas can show is the one being painted, so that node's
            # is there to be seen all the same. Show is a button for it, as V is a key.
            unshown = win.settled()
            button("show", True, "Show while painting a mask")
            xdo("click", 1)
            win.move(*rest)
            unseen = brushed([(True, BRUSH, (20, 80), (60, 80))])
            shows(unseen, "the mask of a node that feeds nothing", view=True)
            # A press on the first node shows that one's mask instead.
            win.move(*body(blend))
            xdo("click", 1)
            win.move(*rest)
            shows(brushed(strokes), "the mask of the first node again", view=True)
            win.move(*body(other))
            xdo("click", 1)
            button("show", True, "Show while the canvas shows a mask")
            xdo("click", 1)
            win.move(*rest)
            win.wait_for(True, "after clicking Show again", lambda rows: rows == unshown)
            win.move(*body(blend))
            xdo("click", 1)
            flags("lit", "plain", what="after pressing the first Blend node again")

            # The brush is as large on the canvas at every zoom, so on a fitted image it
            # covers less of it. That zoom shows six pixels for each of the image's.
            xdo("key", "0")
            session.titled("*Untitled", 600, "after fitting a view to paint in")
            fitted = ((win.w - IMAGE_W * 6) // 2, (win.h - IMAGE_H * 6) // 2)
            fine = (70, 60)
            win.move(fitted[0] + fine[0] * 6, fitted[1] + fine[1] * 6)
            cursor.expect("crosshair", "over a fitted image with a mask to paint")
            xdo("click", 1)
            xdo("key", "1")
            session.titled("*Untitled", 100, "after painting in a fitted view")
            win.move(*rest)
            strokes.append((True, BRUSH / 6, fine, fine))
            shows(brushed(strokes), "a dab on a fitted image")
            unmarked = strays(image(win.capture()), brushed(strokes[:-1]), dark, source)
            assert unmarked, "a dab on a fitted image left no mark"

            # Esc puts the brush down, as do M and Paint, each of which also takes it up
            # again. The mask stays, with a flag that says the node has one, and the
            # canvas is dragged about by the image once more. It shows a mask only for as
            # long as the brush is there to paint it, which it can be seen to do there:
            # putting it down brings the image back, and Show is no button without it.
            xdo("key", "v")
            shows(brushed(strokes), "a mask showing before the brush is put down", view=True)
            strokes.append((True, BRUSH, (20, 75), (50, 75)))
            stroke((20, 75), (50, 75))
            shows(brushed(strokes), "a stroke on a mask that is showing", view=True)
            xdo("key", "Escape")
            flags("plain", "plain", what="after putting the brush down")
            button("show", False, "Show with the brush put down")
            win.move(*at(40, 30))
            cursor.expect("grab", "over the image with the brush put down")
            win.drag(at(40, 30), at(70, 50))
            win.move(rest[0] + 30, rest[1] + 20)
            win.wait_for(panned, "after dragging the image with the brush put down", nodes_shown)
            win.drag(at(70, 50), at(40, 30))
            win.move(*rest)
            shows(brushed(strokes), "after dragging the image with the brush put down")
            win.move(*body(blend))
            xdo("click", 1)
            xdo("key", "m")
            flags("lit", "plain", what="after pressing M")
            win.move(*rest)
            shows(brushed(strokes), "after taking the brush up again")
            xdo("key", "m")
            flags("plain", "plain", what="after pressing M again")
            button("paint", True, "Paint with the brush put down")
            xdo("click", 1)
            flags("lit", "plain", what="after clicking Paint again")
            xdo("click", 1)
            flags("plain", "plain", what="after clicking Paint a third time")

            # The graph is saved with its masks, each last on its node's line: a PNG image
            # the size of the image, white where the node blends and black where it does
            # not.
            xdo("key", "Escape")
            win.move(*rest)
            before = win.settled()
            xdo("key", "ctrl+s")
            session.choose("Save Graph", kept, "saving a graph with a mask")
            session.alone("after saving a graph with a mask")
            session.titled("masked.json", 100, "after saving a graph with a mask")
            cover = brushed(strokes)
            painted = list(strokes)
            mask = mask_of(kept)
            wrong = [
                (i, j, mask[j][i])
                for j in range(IMAGE_H)
                for i in range(IMAGE_W)
                if cover[j][i] is not None and mask[j][i] != (255 if cover[j][i] else 0)
            ]
            assert not wrong, f"the mask in the file is not as it was painted: {wrong[:8]}"
            soft = any(0 < value < 255 for row in mask for value in row)
            assert soft, "the mask in the file has no soft edge"
            with open(kept, encoding="utf-8") as file:
                lines = [line for line in file.read().split("\n") if '"blend"' in line]
            ended = [re.search(r', "mask": "[A-Za-z0-9+/]+=*" },?$', line) is not None for line in lines]
            assert ended == [True, True], lines
        finally:
            session.close()

        # Another viewer, started with the graph, has the mask as it was painted, and
        # that is no change to the graph.
        session = Session(tmp, kept)
        try:
            session.win.move(*rest)
            session.win.wait_for(True, "on opening with a masked graph", lambda rows: rows == before)
            session.titled("masked.json", 100, "on opening with a masked graph")
        finally:
            session.close()
        # So has one that opens it from the box that asks for a file.
        session = Session(tmp)
        try:
            win = session.win
            win.wait_for([], "on opening without the masked graph", nodes_shown)
            xdo("key", "ctrl+o")
            session.choose("Open Graph", kept, "opening a graph with a mask")
            session.alone("after opening a graph with a mask")
            win.move(*rest)
            win.wait_for(True, "after opening a graph with a mask", lambda rows: rows == before)
            session.titled("masked.json", 100, "after opening a graph with a mask")

            # Remove is there for the picked Blend node if it has a mask, which it takes
            # away: the node blends everywhere again, and has no flag.
            button("remove", False, "Remove with nothing picked in a graph with masks")
            win.move(*body(blend))
            xdo("click", 1)
            button("remove", True, "Remove with a masked Blend node picked")
            xdo("click", 1)
            win.move(*rest)
            shows(everywhere, "after removing a mask")
            flags(None, "plain", what="after removing a mask")
            session.titled("*masked.json", 100, "after removing a mask")
            # Ctrl+Z takes that back as it does a stroke, which leaves the graph as its
            # file has it, and Ctrl+Shift+Z removes the mask again.
            xdo("key", "ctrl+z")
            flags("plain", "plain", what="after taking back the removal of a mask")
            shows(brushed(painted), "after taking back the removal of a mask")
            session.titled("masked.json", 100, "after taking back the removal of a mask")
            xdo("key", "ctrl+shift+z")
            shows(everywhere, "after removing a mask again")
            flags(None, "plain", what="after removing a mask again")
            session.titled("*masked.json", 100, "after removing a mask again")
            button("remove", False, "Remove after removing a mask")

            # With no mask the blend is everywhere, which is what a first stroke with
            # Shift held takes it away from.
            xdo("key", "m")
            flags("lit", "plain", what="after pressing M in a graph from a file")
            strokes = [(False, BRUSH, (20, 30), (120, 60))]
            stroke(*strokes[0][2:], erase=True)
            shows(brushed(strokes), "a first stroke with Shift held")

            # Remove also takes away the mask that is being painted, and leaves the brush
            # for a new one. A stroke that Esc gives up leaves the node with none again.
            button("remove", True, "Remove while painting a mask")
            xdo("click", 1)
            win.move(*rest)
            shows(everywhere, "after removing a mask while painting it")
            flags("lit", "plain", what="after removing a mask while painting it")
            # A node with no mask blends everywhere, so what the canvas shows for its
            # mask is white all over.
            xdo("key", "v")
            shows(everywhere, "the mask of a node that has none", view=True)
            xdo("key", "v")
            shows(everywhere, "after showing the mask of a node that has none")
            win.move(*at(30, 30))
            xdo("mousedown", 1)
            shows(brushed([(True, BRUSH, (30, 30), (30, 30))]), "a first stroke to give up", brush=(30, 30))
            xdo("key", "Escape")
            xdo("mouseup", 1)
            win.move(*rest)
            shows(everywhere, "after giving up a first stroke")
            button("remove", False, "Remove after giving up a first stroke")

            # Saved again, the node has no mask in the file, and the other still has.
            xdo("key", "Escape", "ctrl+s")
            session.titled("masked.json", 100, "after saving a graph with a mask removed")
            blends = [node for node in held(kept)["nodes"] if node["kind"] == "blend"]
            assert {"base" in node: "mask" in node for node in blends} == {True: False, False: True}, blends
        finally:
            session.close()

        # A mask written by hand need not be as large as the image: it is stretched over
        # it. This one is two pixels, white and black, which leaves the blend on the left
        # of the image and none of it on the right.
        hand = os.path.join(tmp, "hand.json")
        two = GdkPixbuf.Pixbuf.new_from_bytes(
            GLib.Bytes.new(bytes((255, 255, 255, 0, 0, 0))), GdkPixbuf.Colorspace.RGB, False, 8, 2, 1, 6
        )
        png = base64.b64encode(two.save_to_bufferv("png", [], [])[1]).decode()
        with open(hand, "w", encoding="utf-8") as file:
            json.dump(
                {
                    "version": 1,
                    "nodes": [
                        {"id": 1, "kind": "image", "x": -200, "y": -100},
                        {"id": 2, "kind": "blend", "x": 0, "y": -100, "mode": "multiply", "strength": 100}
                        | {"base": 1, "layer": 1, "mask": png},
                        {"id": 3, "kind": "preview", "x": 200, "y": -100, "input": 2},
                    ],
                },
                file,
            )
        session = Session(tmp, hand)
        try:
            win = session.win
            win.move(*rest)
            half = [True if i < 34 else False if i >= 110 else None for i in range(IMAGE_W)]
            shows([half] * IMAGE_H, "a mask of another size than the image")
            # In between it goes from the one to the other by degrees.
            middle = slice(IMAGE_W // 2 * 3, IMAGE_W // 2 * 3 + 3)
            shown = image(win.capture())
            ends = [(dark[j][middle], source[j][middle]) for j in range(IMAGE_H)]
            graded = [j for j in range(IMAGE_H) if shown[j][middle] not in ends[j]]
            assert len(graded) > IMAGE_H // 2, "a stretched mask has a hard edge"
            session.titled("hand.json", 100, "on opening a mask of another size")
        finally:
            session.close()


def export_checks(cursor):
    """What a graph makes of the image is exported to a PNG file: all of it, a pixel for
    each of the image's, however little of the image the canvas has room for and whatever
    the zoom, and without the nodes that lie over it there."""
    wide, high = 1200, 800  # an image that is larger than the canvas both ways
    rest = (300, 560)  # a place on the canvas with no node near it
    first, blend, half, preview = (40, 60), (230, 100), (230, 200), (620, 110)
    # No two pixels next to each other are alike, so that one out of place shows.
    source = [
        bytes(v for x in range(wide) for v in ((x * 7 + y * 3) & 255, (x ^ y) & 255, (x // 5 + y * 2) & 255))
        for y in range(high)
    ]
    darker = doubled([bytes(range(256))], "multiply", 100)[0]
    dark = [row.translate(darker) for row in source]
    assert sum(a != b for a, b in zip(dark[high // 2], source[high // 2])) > wide * 2, "the blend changes little"

    def command(name):
        """The middle of one of the palette's buttons for the graph."""
        return (ITEM_X + NODE_W // 2, COMMAND_Y + 12 + COMMAND_ROW * COMMANDS.index(name))

    def body(corner):
        """A point on the node at a corner that is on none of its dots, nor on a slider."""
        return (corner[0] + NODE_W // 2, corner[1] + 12)

    def button(rows):
        """The part of the palette that its Export button is in."""
        top = COMMAND_Y + COMMAND_ROW * COMMANDS.index("export")
        return rows[top : top + 24]

    def exporting(win, what):
        """Whether the palette says that an image is being exported: the button for that
        says so, with a bar that goes to and fro along it."""
        win.move(*rest)
        first = button(win.capture(palette=True))
        if first == idle:
            return False
        deadline = time.monotonic() + 2
        while button(win.capture(palette=True)) in (first, idle):
            assert time.monotonic() < deadline, f"{what}: nothing moves on the button while an image is exported"
            time.sleep(0.03)
        return True

    def holds(win, path, rows, what, within=0):
        """Wait for a file to hold an image of these rows of pixels, or ones whose colour
        values are as near them as is said, that nothing shows through, and for the
        palette's Export button to be as it is while no image is being exported."""
        deadline = time.monotonic() + 10
        while True:
            try:
                pixbuf = GdkPixbuf.Pixbuf.new_from_file(path)
            except GLib.Error:
                found = f"{path} holds no image"
            else:
                size = (pixbuf.get_width(), pixbuf.get_height())
                assert size == (wide, high), f"{what}: the file's image is {size}, not {(wide, high)}"
                assert not pixbuf.get_has_alpha(), f"{what}: the file lets what is behind it show through"
                shown = rgb_rows(pixbuf)
                wrong = [
                    y
                    for y in range(high)
                    if shown[y] != rows[y] and max(abs(a - b) for a, b in zip(shown[y], rows[y])) > within
                ]
                if not wrong:
                    break
                found = f"{len(wrong)} rows of the file are not the image's, from row {wrong[0]}"
            assert time.monotonic() < deadline, f"{what}: {found}"
            time.sleep(0.05)
        win.move(*rest)
        win.wait_for(True, f"{what}: the Export button afterwards", lambda rows: button(rows) == idle, palette=True)

    with tempfile.TemporaryDirectory() as tmp:
        big, out, graphs = os.path.join(tmp, "big.png"), os.path.join(tmp, "out"), os.path.join(tmp, "graphs")
        graph = os.path.join(graphs, "look.json")
        os.mkdir(out)
        os.mkdir(graphs)
        idle = None  # how the palette's Export button looks while no image is being exported
        GdkPixbuf.Pixbuf.new_from_bytes(
            GLib.Bytes.new(b"".join(source)), GdkPixbuf.Colorspace.RGB, False, 8, wide, high, wide * 3
        ).savev(big, "png", [], [])

        session = Session(tmp, image=big)
        try:
            win = session.win
            assert win.w < wide and win.h < high, "the canvas has room for all of the image"
            session.titled(None, 100, "on opening a large image")
            win.move(*rest)
            win.settled()
            idle = button(win.capture(palette=True))

            # Ctrl+E asks for a file to export to, and offers a name for it. With no graph
            # that is the image as it is, though the canvas shows only the middle of it.
            # It is no change to the graph, so the window is named as it was.
            xdo("key", "ctrl+e")
            session.choose("Export Image", None, "exporting an image")
            session.alone("after exporting an image")
            holds(win, os.path.join(tmp, "untitled.png"), source, "an image exported with no graph")
            session.titled(None, 100, "after exporting an image")

            # The Export button asks as well, and Escape then exports nothing.
            win.move(*command("export"))
            cursor.expect("pointer", "pointing at the button to export")
            xdo("click", 1)
            session.box("Export Image", "pressing Export")
            xdo("key", "Escape")
            session.alone("after declining to export")
            assert os.listdir(out) == [], os.listdir(out)

            # An Image node goes into both inputs of a Blend node that multiplies them at
            # full strength, and that into a Preview node. A second Blend node, which
            # nothing is wired out of yet, has the image as its Base alone.
            items = (IMAGE_Y, ITEM_Y, ITEM_Y, PREVIEW_Y)
            for item_y, corner in zip(items, (first, blend, half, preview)):
                win.drag((ITEM_X + 30, item_y + 12), (corner[0] + 30, corner[1] + 12))
            win.drag(dot(first, OUTPUT), dot(blend, 0))
            win.drag(dot(first, OUTPUT), dot(blend, 1))
            win.drag(dot(first, OUTPUT), dot(half, 0))
            win.drag(dot(blend, OUTPUT), dot(preview, 0, inputs=1))
            win.move(blend[0] + BUTTON[0], blend[1] + BUTTON[1])
            xdo("click", 1)
            row = MENU_ROW * MODES.index("multiply") + 10
            win.move(blend[0] + MENU_X + MENU_W // 2, blend[1] + MENU_Y + row)
            cursor.expect("pointer", "pointing at a mode to export")
            xdo("click", 1)
            win.move(blend[0] + FIGURE_X + 18, blend[1] + FIGURE_Y + 8)
            cursor.expect("text", "pointing at a strength to export")
            xdo("click", 1)
            xdo("key", "1", "0", "0", "Return", "Escape")
            win.move(*rest)
            win.settled()

            # Zoomed in and moved, the canvas shows a small part of the image under the
            # nodes. The file still has all of what the graph makes of it, and only that.
            # A name with no ending is given a PNG image's.
            win.scroll((500, 330), 3)
            win.drag((500, 450), (380, 400))
            session.titled("*Untitled", 173, "after zooming in on a graph to export")
            win.move(*command("export"))
            xdo("click", 1)
            session.choose("Export Image", os.path.join(out, "dark"), "exporting a graph zoomed in")
            session.alone("after exporting a graph zoomed in")
            holds(win, os.path.join(out, "dark.png"), dark, "a graph exported zoomed in")
            session.titled("*Untitled", 173, "after exporting a graph")

            # Fitted to the canvas, the image shows whole but smaller than it is, and the
            # file is no smaller for that. No graph has been opened or saved yet, so the
            # box starts where the last image was exported to, and a name alone is enough.
            # One with another ending than a PNG image's gets that as well, since that is
            # what the file holds.
            xdo("key", "0")
            session.titled("*Untitled", 74, "after fitting a graph to export")
            xdo("key", "ctrl+e")
            session.choose("Export Image", "small.tif", "exporting a fitted graph")
            session.alone("after exporting a fitted graph")
            holds(win, os.path.join(out, "small.tif.png"), dark, "a graph exported fitted to the canvas")

            # While the canvas shows a mask in place of the image, the file is still the
            # image. A name that ends as a PNG image's does, in capitals or not, is kept.
            xdo("key", "1")
            session.titled("*Untitled", 100, "back at actual size to export")
            win.move(*body(blend))
            xdo("click", 1)
            xdo("key", "m", "v")
            win.move(*rest)
            win.wait_for(True, "showing a mask to export", lambda rows: rows[300][1200:1500] == b"\xff" * 300)
            xdo("key", "ctrl+e")
            session.choose("Export Image", "masked.PNG", "exporting while a mask shows")
            session.alone("after exporting while a mask shows")
            holds(win, os.path.join(out, "masked.PNG"), dark, "a graph exported while a mask shows")
            xdo("key", "Escape", "Escape")

            # The graph is saved, for another viewer to export, in a folder of its own.
            xdo("key", "ctrl+s")
            session.choose("Save Graph", graph, "saving a graph to export")
            session.alone("after saving a graph to export")
            session.titled("look.json", 100, "after saving a graph to export")

            # Nothing shows through the file. Where the graph lets the canvas show through,
            # the file has white behind it instead: the image mixed with nothing at 50% is
            # half there all over, and the rest of the way to white. The box now starts in
            # the folder that the graph was saved to, and no longer where the last image
            # was exported to, so that is where a name alone puts the file.
            win.drag(dot(half, OUTPUT), dot(preview, 0, inputs=1))
            session.titled("*look.json", 100, "after wiring another node to export")
            xdo("key", "ctrl+e")
            session.choose("Export Image", "half", "exporting an image that shows through")
            session.alone("after exporting an image that shows through")
            paler = bytes(round(value) for value in faded([bytes(range(256))], (255, 255, 255), 50)[0])
            pale = [row.translate(paler) for row in source]
            holds(win, os.path.join(graphs, "half.png"), pale, "an image that shows through", within=1)
            assert not os.path.exists(os.path.join(out, "half.png")), "the box started where an image was last exported"

            # With the Image node gone the graph makes nothing of the image, and the file
            # is white all over. The name is that of a file that is there, which is
            # replaced only if the answer is that it should be.
            win.move(*body(first))
            xdo("click", 1)
            xdo("key", "Delete")
            win.move(*rest)
            win.settled()
            for key in ("Escape", "alt+r"):
                xdo("key", "ctrl+e")
                session.choose("Export Image", "half", "exporting over a file")
                session.answer(key, "exporting over a file")
                session.alone(f"after answering {key} to exporting over a file")
                if key == "Escape":
                    session.quiet("declining to export over a file")
                    holds(win, os.path.join(graphs, "half.png"), pale, "a file that was not to be replaced", within=1)
            holds(win, os.path.join(graphs, "half.png"), [b"\xff" * wide * 3] * high, "a graph that makes nothing")
            assert sorted(os.listdir(out)) == ["dark.png", "masked.PNG", "small.tif.png"], os.listdir(out)
            assert sorted(os.listdir(graphs)) == ["half.png", "look.json"], os.listdir(graphs)
            assert session.viewer.poll() is None, "viewer exited"
        finally:
            session.close()

        # A viewer that is started with a graph exports what it makes without the graph
        # being touched. The name it offers is the graph's, with a PNG image's ending, in
        # the folder that the graph was opened from.
        session = Session(tmp, graph, image=big)
        try:
            win = session.win
            session.titled("look.json", 100, "on opening a graph to export")
            xdo("key", "ctrl+e")
            session.choose("Export Image", None, "exporting a graph from a file")
            session.alone("after exporting a graph from a file")
            holds(win, os.path.join(graphs, "look.png"), dark, "a graph from a file, exported")
            session.titled("look.json", 100, "after exporting a graph from a file")
            # An image can be exported to another folder, by a name that says which. The
            # box starts in the graph's folder again all the same, where it offers the
            # name that the image was last exported by.
            xdo("key", "ctrl+e")
            session.choose("Export Image", os.path.join(out, "apart"), "exporting to another folder")
            session.alone("after exporting to another folder")
            holds(win, os.path.join(out, "apart.png"), dark, "a graph exported to another folder")
            xdo("key", "ctrl+e")
            session.choose("Export Image", None, "exporting after exporting to another folder")
            session.alone("after exporting again")
            holds(win, os.path.join(graphs, "apart.png"), dark, "a graph exported after one to another folder")
        finally:
            session.close()

        # An image of many more pixels takes seconds to export, and the window goes on
        # working meanwhile. Until the file is there the Export button says that it is on
        # its way, and is no button: Ctrl+E asks for no other file.
        vast = (6000, 4000)
        huge, slow = os.path.join(tmp, "huge.png"), os.path.join(out, "slow.png")
        last = os.path.join(graphs, "last.png")  # where a name alone puts a file, in a viewer after those
        # Pixels that are alike enough to be worth packing down and unlike enough to make
        # that slow, in a file that is not packed down at all, to be quick to make.
        noise = os.urandom(vast[0] * vast[1] * 3).translate(bytes(value & 15 for value in range(256)))
        GdkPixbuf.Pixbuf.new_from_bytes(
            GLib.Bytes.new(noise), GdkPixbuf.Colorspace.RGB, False, 8, *vast, vast[0] * 3
        ).savev(huge, "png", ["compression"], ["0"])
        del noise
        session = Session(tmp, image=huge)
        try:
            win = session.win
            session.titled(None, 100, "on opening a vast image")
            win.move(*rest)
            win.settled()
            assert button(win.capture(palette=True)) == idle, "the Export button of a viewer that exports nothing"
            xdo("key", "ctrl+e")
            session.choose("Export Image", slow, "exporting a vast image")
            session.alone("after asking to export a vast image")
            said = exporting(win, "exporting a vast image")
            xdo("key", "plus")
            session.titled(None, 120, "zooming while a vast image is exported")
            xdo("key", "ctrl+e")
            session.quiet("Ctrl+E while an image is exported")
            assert not os.path.exists(slow), "the image was exported before the window could be seen to work"
            assert said, "the Export button did not say that an image was being exported"
            deadline = time.monotonic() + 60
            while not os.path.exists(slow):
                assert time.monotonic() < deadline, "a vast image was not exported"
                time.sleep(0.05)
            assert GdkPixbuf.Pixbuf.get_file_info(slow)[1:] == vast, GdkPixbuf.Pixbuf.get_file_info(slow)[1:]
            win.wait_for(True, "the Export button after a vast image", lambda rows: button(rows) == idle, palette=True)

            # Closing the window while an image is on its way to a file asks first, since
            # that would stop it. Escape keeps the window, and the image goes on being
            # exported.
            xdo("key", "ctrl+e")
            session.choose("Export Image", "last", "exporting before closing")
            session.alone("after asking to export before closing")
            cursor.ask_to_close(session.wid)
            session.answer("Escape", "closing while an image is exported")
            session.alone("after declining to close while an image is exported")
            assert session.viewer.poll() is None, "the viewer closed all the same"
            assert exporting(win, "after declining to close"), "the export did not go on after declining to close"
            # Asked again and given no answer, the window closes once the image is
            # exported, when there is nothing left to ask about.
            cursor.ask_to_close(session.wid)
            session.box("", "closing while an image is exported again")
            assert not os.path.exists(last), "the image was exported before closing could be asked about"
            assert session.viewer.wait(timeout=60) == 0, "the viewer did not close once the image was exported"
            assert GdkPixbuf.Pixbuf.get_file_info(last)[1:] == vast, "the image was not exported before the viewer went"
        finally:
            session.close()

        # Stop and Close closes it there and then, and no file is written.
        session = Session(tmp, image=huge)
        try:
            session.titled(None, 100, "on opening a vast image again")
            before = sorted(os.listdir(out))
            xdo("key", "ctrl+e")
            session.choose("Export Image", os.path.join(out, "gone"), "exporting an image to stop")
            session.alone("after asking to export an image to stop")
            cursor.ask_to_close(session.wid)
            session.answer("alt+s", "closing while an image is exported, to stop it")
            assert session.viewer.wait(timeout=5) == 0, "the viewer did not close when told to stop exporting"
            assert sorted(os.listdir(out)) == before, f"a stopped export left {sorted(os.listdir(out))}"
        finally:
            session.close()


def main():
    viewer = subprocess.Popen([VIEWER, IMAGE])
    try:
        wid = xdo("search", "--sync", "--onlyvisible", "--name", "still.png").split()[0]
        win = Window(wid)

        # Opens at actual size in the centre, drawn pixel for pixel.
        left, top = (win.w - IMAGE_W) // 2, (win.h - IMAGE_H) // 2
        opened = (left, top, left + IMAGE_W, top + IMAGE_H)
        win.wait_for_bounds(opened, what="on opening")
        win.background = background = win.capture()[0][:3]
        assert win.zoom_percent() == 100, win.zoom_percent()
        source = rgb_rows(GdkPixbuf.Pixbuf.new_from_file(IMAGE))
        shown = [row[left * 3 : (left + IMAGE_W) * 3] for row in win.capture()[top : top + IMAGE_H]]
        assert shown == source, "image is not drawn pixel for pixel at 100%"

        # An open hand shows across the window, and closes into a fist while dragging.
        cursor = Cursor()
        win.move(left - 10, top + 30)
        cursor.expect("grab", "beside the image")
        win.move(left + 40, top + 30)
        cursor.expect("grab", "over the image")
        xdo("mousedown", 1)
        cursor.expect("grabbing", "pressed on the image")
        win.move(left + 60, top + 40)
        cursor.expect("grabbing", "while dragging")
        xdo("mouseup", 1)
        cursor.expect("grab", "after letting go")
        win.drag((left + 60, top + 40), (left + 40, top + 30))
        win.wait_for_bounds(opened, what="after dragging back")

        # Dragging from the empty background pans as well, with the same fist.
        win.move(left - 10, top + 30)
        xdo("mousedown", 1)
        cursor.expect("grabbing", "pressed beside the image")
        win.move(left + 90, top + 60)
        win.wait_for_bounds(
            (opened[0] + 100, opened[1] + 30, opened[2] + 100, opened[3] + 30),
            what="after dragging the background",
        )
        cursor.expect("grabbing", "while dragging the background")
        xdo("mouseup", 1)
        cursor.expect("grab", "after letting go beside the image")
        win.drag((left + 90, top + 60), (left - 10, top + 30))
        win.wait_for_bounds(opened, what="after dragging the background back")

        # Dragging moves the image by exactly the pointer's travel.
        dx, dy = 130, -85
        grab = (left + 40, top + 30)
        win.drag(grab, (grab[0] + dx, grab[1] + dy))
        dragged = tuple(v + (dx, dy)[i % 2] for i, v in enumerate(opened))
        win.wait_for_bounds(dragged, what="after drag")
        assert win.zoom_percent() == 100

        def zoomed(notches):
            factor = ZOOM_STEP**notches
            return tuple(pointer[i % 2] + (v - pointer[i % 2]) * factor for i, v in enumerate(dragged))

        # Scrolling up enlarges the image about the pointer, continuing from 100%.
        pointer = (dragged[0] + 100, dragged[1] + 20)
        win.scroll(pointer, 3)
        win.wait_for_bounds(zoomed(3), tolerance=1, what="after zooming in")
        assert win.zoom_percent() == round(ZOOM_STEP**3 * 100), win.zoom_percent()

        # Scrolling back down restores the same view, then shrinks it.
        win.scroll(pointer, -3)
        win.wait_for_bounds(dragged, what="after zooming back out")
        assert win.zoom_percent() == 100
        win.scroll(pointer, -3)
        win.wait_for_bounds(zoomed(-3), tolerance=1, what="after zooming out")
        assert win.zoom_percent() == round(ZOOM_STEP**-3 * 100), win.zoom_percent()
        win.scroll(pointer, 3)

        # Zoomed past the window, the image fills it with the pointer's spot still under the
        # pointer, although the top edge held the image back on the way there.
        far = ZOOM_STEP**14
        far_ox, far_oy = pointer[0] - 100 * far, pointer[1] - 20 * far
        win.scroll(pointer, 14)
        assert win.zoom_percent() == round(far * 100), win.zoom_percent()
        before = win.settled()
        assert_shows(before, source, background, far_ox, far_oy, far, "after zooming far in")

        # Dragging then pans: everything on screen moves with the pointer.
        dx, dy = 200, -120
        win.drag((300, 300), (300 + dx, 300 + dy))
        assert_shows(win.settled(), source, background, far_ox + dx, far_oy + dy, far, "after panning")
        win.drag((300 + dx, 300 + dy), (300, 300))
        assert win.settled() == before, "dragging back did not restore the view"
        win.scroll(pointer, -14)
        win.wait_for_bounds(dragged, what="after zooming far in and back")

        # Panning stops when the image's edges reach the window border.
        win.scroll(pointer, 14)
        win.drag((100, 100), (1200, 760))
        assert_shows(win.settled(), source, background, 0, 0, far, "panned to the top-left corner")
        # Past that point the pointer keeps going, yet turning back moves the image at once.
        win.drag((100, 100), (1200, 760), (1160, 730))
        assert_shows(win.settled(), source, background, -40, -30, far, "after overshooting and turning back")
        for _ in range(2):
            win.drag((900, 600), (5, 5))
        assert_shows(
            win.settled(),
            source,
            background,
            math.ceil(win.w - IMAGE_W * far),
            math.ceil(win.h - IMAGE_H * far),
            far,
            "panned to the bottom-right corner",
        )

        # Double-click fits the window at a whole-number zoom, leaving the pointer beside it.
        zoom = min((win.w - 48) // IMAGE_W, (win.h - 48) // IMAGE_H)
        w, h = IMAGE_W * zoom, IMAGE_H * zoom
        fitted = ((win.w - w) // 2, (win.h - h) // 2, (win.w + w) // 2, (win.h + h) // 2)
        win.move(win.w - 20, win.h - 20)
        cursor.expect("grab", "over the zoomed image")
        xdo("click", "--repeat", 2, "--delay", 60, 1)
        win.wait_for_bounds(fitted, what="after double-click")
        assert win.zoom_percent() == zoom * 100
        cursor.expect("grab", "beside the fitted image")

        # Keys: 1 shows actual size about the centre, 0 fits.
        xdo("windowfocus", "--sync", wid)
        xdo("key", "1")
        win.wait_for_bounds(opened, what="after pressing 1")
        assert win.zoom_percent() == 100
        xdo("key", "0")
        win.wait_for_bounds(fitted, what="after pressing 0")
        xdo("key", "1")
        win.wait_for_bounds(opened, what="after pressing 1 again")

        # + and - zoom about the centre.
        centre = (win.w // 2, win.h // 2)
        xdo("key", "plus")
        grown = tuple(centre[i % 2] + (v - centre[i % 2]) * ZOOM_STEP for i, v in enumerate(opened))
        win.wait_for_bounds(grown, tolerance=1, what="after pressing +")
        xdo("key", "minus")
        win.wait_for_bounds(opened, what="after pressing -")

        # Two quick drags from the same spot are two drags, not a double-click.
        win.drag(centre, (centre[0] + 40, centre[1] + 20), steps=1)
        win.drag(centre, (centre[0] + 20, centre[1] + 10), steps=1)
        win.wait_for_bounds(
            (opened[0] + 60, opened[1] + 30, opened[2] + 60, opened[3] + 30),
            what="after two quick drags",
        )

        # A smaller image moves freely inside the window and stops at its border.
        win.drag((centre[0] + 60, centre[1] + 30), (1250, 790))
        corner = (win.w - IMAGE_W, win.h - IMAGE_H, win.w, win.h)
        win.wait_for_bounds(corner, what="dragged into the bottom-right corner")
        win.drag((900, 600), (1200, 760), (1160, 730))
        win.wait_for_bounds(
            (corner[0] - 40, corner[1] - 30, corner[2] - 40, corner[3] - 30),
            what="after overshooting and turning back",
        )
        win.drag((800, 550), (0, 0))
        win.wait_for_bounds((0, 0, IMAGE_W, IMAGE_H), what="dragged into the top-left corner")
        cursor.expect("grab", "over the image in the corner")
        xdo("click", "--repeat", 2, "--delay", 60, 1)
        win.wait_for_bounds(fitted, what="after double-clicking the image")

        node_checks(win, cursor, *palette_checks(win, cursor, opened))
        nodes = wire_shape_checks(win, *wire_checks(win, cursor))
        node_pick_checks(win, cursor, wire_pick_checks(win, cursor, wid, nodes))
        color_checks(win, cursor, blend_checks(win, cursor, nodes, source, opened), source, opened)

        assert viewer.poll() is None, "viewer exited"
    finally:
        viewer.terminate()
        viewer.wait()
    graph_checks(cursor, source)
    mask_checks(cursor, source)
    export_checks(cursor)
    print("ok")


if __name__ == "__main__":
    sys.exit(main())
