# Node-based image compositor

fixtures/still.png is a synthetic color chart for blending and color adjustments.

## Viewer

`make run` opens fixtures/still.png in a GTK 3 window at actual size, centred on the canvas (`make run IMAGE=path` for another file). A palette of nodes runs down the left of the window.

- Drag the canvas, anywhere but on a node, with the left or middle button to move the image. It stops when an image edge reaches the canvas border. The cursor is an open hand that closes while dragging.
- Scroll to zoom about the pointer.
- Double-click or press `0` to fit the canvas, `1` for actual size, `+`/`-` to zoom about the centre.
- Drag an Image, Blend or Preview node from the palette and let go over the canvas to leave a node of that kind there. Letting go anywhere else, or pressing `Esc` first, puts it back. A node on the canvas moves with the image and stays the same size at every zoom.
- Drag a node on the canvas, anywhere but by its output dot or on its slider, with the left button to move it. It lights up under the pointer, follows by the spot it was pressed at, and goes on top of the other nodes; that spot stops at the canvas border. `Esc` puts it back where it was. The middle button pans from anywhere, and double-clicking a node does not fit the canvas.
- Drag along the slider on a Blend node to set its strength, from 0% to 100% at a pixel a percent. A new Blend node starts at 50%. The knob comes to the pointer and follows it, between arrows, and `Esc` puts it back.
- Click the percentage on a Blend node to type its strength instead: the digits there are replaced by the ones typed, `Backspace` takes one off, and `Enter` gives the node that strength, or 100% for anything higher. `Esc` leaves it as it was, as does `Enter` with no digits. A press anywhere else keeps what was typed. Until then every key goes to the strength, so `0` and `1` do not zoom and `Delete` does not remove the node.
- A Blend node on the canvas is named for its mode: Normal, Multiply or Screen. Click the arrowhead after the name to open the menu of modes and click one to pick it; what the canvas shows follows at once. `Esc`, the arrowhead again, or a press anywhere else shuts the menu with the mode as it was.
- Drag from the dot on a node's right edge, its output, to a dot on another node's left edge, one of its inputs, to wire them together. An Image node has an output only, a Blend node two inputs and an output, and a Preview node one input. The wire goes into the input when the pointer is near it, and stays attached when either node moves. Letting go anywhere else, or pressing `Esc` first, drops the wire. An output can feed any number of inputs; an input holds one wire, and a new one takes its place. A wire that would feed a node its own output, directly or through other nodes, is refused. A wire to an input further left than the output turns round to reach it: between the two nodes when there is room, and otherwise bowing out below them both.
- The canvas shows what is wired into a Preview node, and the image itself while no Preview node has a wire. An Image node puts out the image. A Blend node mixes its two inputs, which flags above and below its left end name: the upper one is the Base, and the lower one the Layer that goes on top of it. Its strength is the share that comes from its mode's result, and the rest comes from the Base. In Normal mode that result is the Layer as it is, in Multiply the two inputs multiplied, which darkens, and in Screen the two screened, which lightens. An input with no wire brings in nothing, so in Normal mode an image mixed with nothing at 50% shows at half strength over the canvas, and an image mixed with a second copy of itself is that image again. Multiplied with nothing an image leaves nothing, and screened with nothing it is unchanged. Of several Preview nodes with wires, the one on top shows, which is the newest or the last one pressed.
- Click a wire or a node to pick it, then press `Delete` or `Backspace` to remove it. Removing a node removes the wires into it and out of it as well. A wire lights up when the pointer is on it or within a few pixels, under a pointing hand. What is picked turns yellow, a node with a bolder outline, one thing at a time, and dragging a node picks it too. `Esc`, or a click anywhere else, leaves nothing picked.

`make test` drives the viewer, the palette and the nodes with real pointer input on a headless display.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.
