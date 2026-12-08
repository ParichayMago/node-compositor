# Node-based image compositor

fixtures/still.png is a synthetic color chart for blending and color adjustments.

## Viewer

`make run` opens fixtures/still.png in a GTK 3 window at actual size, centred on the canvas (`make run IMAGE=path` for another file). A palette of nodes runs down the left of the window.

- Drag the canvas, anywhere but on a node, with the left or middle button to move the image. It stops when an image edge reaches the canvas border. The cursor is an open hand that closes while dragging.
- Scroll to zoom about the pointer.
- Double-click or press `0` to fit the canvas, `1` for actual size, `+`/`-` to zoom about the centre.
- Drag the Blend node from the palette and let go over the canvas to leave a blend node there. Letting go anywhere else, or pressing `Esc` first, puts it back. A node on the canvas moves with the image and stays the same size at every zoom.
- Drag a node on the canvas, anywhere but by its output dot, with the left button to move it. It lights up under the pointer, follows by the spot it was pressed at, and goes on top of the other nodes; that spot stops at the canvas border. `Esc` puts it back where it was. The middle button pans from anywhere, and double-clicking a node does not fit the canvas.
- Drag from the dot on a node's right edge, its output, to one of the two dots on another node's left edge, its inputs, to wire them together. The wire goes into the input when the pointer is near it, and stays attached when either node moves. Letting go anywhere else, or pressing `Esc` first, drops the wire. An output can feed any number of inputs; an input holds one wire, and a new one takes its place. A wire that would feed a node its own output, directly or through other nodes, is refused. A wire to an input further left than the output turns round to reach it: between the two nodes when there is room, and otherwise bowing out below them both.
- Click a wire or a node to pick it, then press `Delete` or `Backspace` to remove it. Removing a node removes the wires into it and out of it as well. A wire lights up when the pointer is on it or within a few pixels, under a pointing hand. What is picked turns yellow, a node with a bolder outline, one thing at a time, and dragging a node picks it too. `Esc`, or a click anywhere else, leaves nothing picked.

`make test` drives the viewer, the palette and the nodes with real pointer input on a headless display.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.
