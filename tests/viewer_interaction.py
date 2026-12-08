#!/usr/bin/env python3
"""Drives the viewer with real pointer input and checks what it draws and which cursor it shows.

Run through `make test`, which supplies a headless X display.
"""

import ctypes
import math
import os
import re
import subprocess
import sys
import tempfile
import time

import gi

gi.require_version("GdkPixbuf", "2.0")
from gi.repository import GdkPixbuf  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
IMAGE = os.path.join(ROOT, "fixtures", "still.png")
IMAGE_W, IMAGE_H = 144, 96
ZOOM_STEP = 1.2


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


class Cursor:
    """Reads the name of the cursor the X server is showing."""

    def __init__(self):
        self.x11 = ctypes.CDLL("libX11.so.6")
        self.xfixes = ctypes.CDLL("libXfixes.so.3")
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XFree.argtypes = [ctypes.c_void_p]
        self.xfixes.XFixesGetCursorImage.restype = ctypes.POINTER(XFixesCursorImage)
        self.xfixes.XFixesGetCursorImage.argtypes = [ctypes.c_void_p]
        self.display = self.x11.XOpenDisplay(None)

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


class Window:
    def __init__(self, wid):
        self.wid = wid
        self.background = None  # known once the opening view has been checked
        geo = dict(
            line.split("=") for line in xdo("getwindowgeometry", "--shell", wid).splitlines()
        )
        self.x, self.y = int(geo["X"]), int(geo["Y"])
        self.w, self.h = int(geo["WIDTH"]), int(geo["HEIGHT"])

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

    def capture(self):
        """The window's pixels as rows of (r, g, b) bytes."""
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "shot.png")
            subprocess.run(["scrot", "-o", path], check=True, capture_output=True)
            shot = GdkPixbuf.Pixbuf.new_from_file(path)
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
        """The window's pixels once it has stopped redrawing."""
        deadline = time.monotonic() + 3
        rows = self.capture()
        while True:
            time.sleep(0.05)
            again = self.capture()
            if again == rows:
                return rows
            assert time.monotonic() < deadline, "window keeps changing"
            rows = again

    def wait_for_bounds(self, expected, tolerance=0, what=""):
        deadline = time.monotonic() + 3
        while True:
            bounds = self.image_bounds()
            if bounds and all(abs(a - b) <= tolerance for a, b in zip(bounds, expected)):
                return bounds
            if time.monotonic() > deadline:
                raise AssertionError(f"{what}: expected image at {expected}, found {bounds}")
            time.sleep(0.05)


def main():
    viewer = subprocess.Popen([os.path.join(ROOT, "build", "viewer"), IMAGE])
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

        assert viewer.poll() is None, "viewer exited"
    finally:
        viewer.terminate()
        viewer.wait()
    print("ok")


if __name__ == "__main__":
    sys.exit(main())
