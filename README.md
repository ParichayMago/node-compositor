# Node-based image compositor

fixtures/still.png is a synthetic color chart for blending and color adjustments.

## Viewer

`make run` opens fixtures/still.png in a GTK 3 window at actual size, centred on the canvas (`make run IMAGE=path` for another file, and `make run GRAPH=path` to open a saved graph along with the image). A palette of nodes runs down the left of the window, with the graph's name and buttons to open and save it underneath.

- Drag the canvas, anywhere but on a node, with the left or middle button to move the image. It stops when an image edge reaches the canvas border. The cursor is an open hand that closes while dragging.
- Scroll to zoom about the pointer.
- Double-click or press `0` to fit the canvas, `1` for actual size, `+`/`-` to zoom about the centre.
- Drag an Image, Blend, Color or Preview node from the palette and let go over the canvas to leave a node of that kind there. Letting go anywhere else, or pressing `Esc` first, puts it back. A node on the canvas moves with the image and stays the same size at every zoom.
- Drag a node on the canvas, anywhere but by its output dot or on a slider, with the left button to move it. It lights up under the pointer, follows by the spot it was pressed at, and goes on top of the other nodes; that spot stops at the canvas border. `Esc` puts it back where it was. The middle button pans from anywhere, and double-clicking a node does not fit the canvas.
- Drag along the slider on a Blend node to set its strength, from 0% to 100% at a pixel a percent. A new Blend node starts at 50%. The knob comes to the pointer and follows it, between arrows, and `Esc` puts it back.
- Click the percentage on a Blend node to type its strength instead: the digits there are replaced by the ones typed, `Backspace` takes one off, and `Enter` gives the node that strength, or 100% for anything higher. `Esc` leaves it as it was, as does `Enter` with no digits. A press anywhere else keeps what was typed. Until then every key goes to the strength, so `0` and `1` do not zoom and `Delete` does not remove the node.
- A Blend node on the canvas is named for its mode: Normal, Multiply or Screen. Click the arrowhead after the name to open the menu of modes and click one to pick it; what the canvas shows follows at once. `Esc`, the arrowhead again, or a press anywhere else shuts the menu with the mode as it was.
- Drag from the dot on a node's right edge, its output, to a dot on another node's left edge, one of its inputs, to wire them together. An Image node has an output only, a Blend node two inputs and an output, a Color node one input and an output, and a Preview node one input. The wire goes into the input when the pointer is near it, and stays attached when either node moves. Letting go anywhere else, or pressing `Esc` first, drops the wire. An output can feed any number of inputs; an input holds one wire, and a new one takes its place. A wire that would feed a node its own output, directly or through other nodes, is refused. A wire to an input further left than the output turns round to reach it: between the two nodes when there is room, and otherwise bowing out below them both.
- The canvas shows what is wired into a Preview node, and the image itself while no Preview node has a wire. An Image node puts out the image. A Blend node mixes its two inputs, which flags above and below its left end name: the upper one is the Base, and the lower one the Layer that goes on top of it. A flag that the edge of the canvas would cut off moves to where it shows whole: beside its dot when there is no room above or below the node, and along the node when it would reach past the canvas's side. Its strength is the share that comes from its mode's result, and the rest comes from the Base. In Normal mode that result is the Layer as it is, in Multiply the two inputs multiplied, which darkens, and in Screen the two screened, which lightens. An input with no wire brings in nothing, so in Normal mode an image mixed with nothing at 50% shows at half strength over the canvas, and an image mixed with a second copy of itself is that image again. Multiplied with nothing an image leaves nothing, and screened with nothing it is unchanged. Of several Preview nodes with wires, the one on top shows, which is the newest or the last one pressed.
- Click a slider, or slide it, and the arrow keys then nudge it a step for each press: `Right` or `Up` a step up, and `Left` or `Down` a step down, as far as its ends. A step is as much as sliding it by a pixel: 1% on a Blend node, and 2 on a Color node. A ring round the knob marks the slider that the keys nudge. A press anywhere else leaves them none, as does `Esc`, which leaves nothing picked.
- A Color node adjusts the colors of what is wired into it, with a slider each for Brightness, Contrast and Saturation. Each goes from −100 to +100 at two to a pixel, and starts in the middle at 0, where it changes nothing. They slide as a Blend node's does: the knob comes to the pointer and follows it, between arrows, the canvas keeps up with it for as long as it is held, and `Esc` puts it back. Brightness takes every color that share of the way to white, or below 0 to black. Contrast then takes colors further from mid-gray, twice as far at +50 and all the way to black or white at +100, or below 0 draws them in, all the way at −100. Saturation last takes each color further from the gray that is as light as it, twice as far at +100, or below 0 draws it in, which leaves only grays at −100. Click Reset, beside the node's name, to put all three back to 0 at once; it is faint while they are all there already. Wired after a Blend node it adjusts what that node mixes. Where its input lets the canvas through, so does what it puts out, and with no wire into it that is nothing.
- Click a wire or a node to pick it, then press `Delete` or `Backspace` to remove it. Removing a node removes the wires into it and out of it as well. A wire lights up when the pointer is on it or within a few pixels, under a pointing hand. What is picked turns yellow, a node with a bolder outline, one thing at a time, and dragging a node picks it too. `Esc`, or a click anywhere else, leaves nothing picked.
- Click Save As…, under the palette's nodes, or press `Ctrl+Shift+S`, to save the graph to a file that a box asks for; a name with no ending gets `.json`. Click Open…, or press `Ctrl+O`, to choose such a file and put its graph on the canvas in place of the one there. The box starts in the folder that a graph was last opened from or saved to, which the viewer remembers from one run to the next, and lists the `.json` files there first; the box that asks where to save a graph with no file starts there as well. A graph file of any name opens, though, there or given to `make run`, and is saved back to that name. Everything comes back as it was saved: the nodes, where they are and which are on top, the wires, each Blend node's mode and strength, and each Color node's Brightness, Contrast and Saturation. So does the view, since nodes keep their size at every zoom and only the same view lays them out as they were. Nothing is picked in a graph that has just been opened.
- The palette and the window's title name the graph for its file, or Untitled while it has none, after a star while it has changes that no file has. Click Save, or press `Ctrl+S`, to save those to the graph's file, or to one that is asked for if it has none. Moving the view or zooming is no change to the graph and puts no star by its name, though bringing a node to the front is one. But once the graph has a file, Save saves a view that the file does not have as well, so that the graph opens again at the zoom and place it was last saved at. Save is faint while it has neither to save. Opening another graph, or closing the window, asks first whether to save the graph's changes, discard them or carry on as before; neither asks about the view.
- A file that is not JSON, or does not hold a graph the canvas could have, is not opened: a box says what is wrong with it, and the canvas stays as it is. Given to `make run`, it is reported in the terminal and no window opens.

### Graph files

A graph file is plain JSON, laid out to be read, with the view on one line and then a line for each node from the bottom one up:

```json
{
  "version": 1,
  "view": { "fit": false, "zoom": 1, "x": 72, "y": 48 },
  "nodes": [
    { "id": 1, "kind": "image", "x": -200, "y": 20 },
    { "id": 2, "kind": "blend", "x": -20, "y": 20, "mode": "multiply", "strength": 73, "base": 1, "layer": 1 },
    { "id": 3, "kind": "preview", "x": 160, "y": 20, "input": 2 }
  ]
}
```

- A node's `id` is a whole number from 1 up that no other node has; the viewer numbers them in order. Its `kind` is `image`, `blend`, `color` or `preview`, and `x` and `y` are where its centre is on the image, in image pixels.
- A Blend node has a `mode` of `normal`, `multiply` or `screen`, and a `strength` from 0 to 100. Its inputs are `base` and `layer`, each the `id` of the node wired into it. A Color node has `brightness`, `contrast` and `saturation` from -100 to 100, and an `input`, as a Preview node has. An input with no wire is left out.
- The `view` is either `fit`, or a `zoom`, where 1 is actual size, with the point of the image, `x` and `y`, that is at the centre of the canvas. A file with no `view` opens in the view there is.

A file written by hand can be laid out any way that is JSON. The viewer takes a setting that is left out to be a new node's, and passes over anything it has no use for.

`make test` drives the viewer, the palette and the nodes with real pointer input on a headless display, and saves graphs to files and opens them again in other viewers.

The Linux desktop environment has GTK 3, Cairo and SDL2 development files. Xvfb and xdotool are installed for headless interaction tests.
