# Node-based image compositor

fixtures/still.png is a synthetic color chart for blending and color adjustments.

## Viewer

`make run` opens fixtures/still.png in a GTK 3 window at actual size, centred (`make run IMAGE=path` for another file).

- Drag anywhere in the window with the left or middle button to move the image. It stops when an image edge reaches the window border. The cursor is an open hand that closes while dragging.
- Scroll to zoom about the pointer.
- Double-click or press `0` to fit the window, `1` for actual size, `+`/`-` to zoom about the centre.

`make test` drives the viewer with real pointer input on a headless display.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.
