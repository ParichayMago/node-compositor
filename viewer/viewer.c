/* Image viewer: drag to pan, scroll to zoom about the pointer. A palette on the left holds
 * nodes that are dragged onto the canvas, where dragging a node moves it and dragging from
 * its output dot to another node's input dot wires the two together. An image node puts
 * out the image, a blend node mixes its two inputs, a colour node adjusts the colours of
 * its input, and the canvas shows whatever is wired into a preview node. A blend node can
 * have a mask, painted on the canvas with a brush, that says where on the image it mixes
 * them. The graph that the nodes and wires make is saved to a file and opened from one
 * again, and what it makes of the image is exported to a PNG file. */

#include <gtk/gtk.h>
#include <math.h>

#define ZOOM_MIN 0.1
#define ZOOM_MAX 64.0
#define ZOOM_STEP 1.2   /* zoom factor per wheel notch */
#define FIT_MARGIN 24   /* empty border left around a fitted image */
#define CLICK_SLOP 4    /* pointer travel beyond which a press is a drag rather than a click */

#define CANVAS_W 960    /* opening size of the canvas */
#define CANVAS_H 640
#define PALETTE_W 152
#define NODE_W 120      /* a node is the same size in the palette and at every zoom on the canvas */
#define NODE_H 40
#define COLOUR_H 104    /* a colour node is taller, to hold a slider for each of its settings */
#define NODE_RADIUS 6
#define NODE_INPUTS 2   /* the most input dots down a node's left edge, numbered from the top */
#define OUTPUT NODE_INPUTS /* the number of the output dot, on the right edge */
#define BODY (-1)       /* the part of a node that is none of its dots */
#define SLIDER (-5)     /* the part of a node that is its slider, or the first of several: the
                         * ones below that are numbered on down from here */
#define SLIDER_X 10     /* where a slider's track starts, from the node's top-left corner... */
#define SLIDER_Y 32
#define SLIDER_W 100    /* ...and its length, which on a blend node is a pixel for each percent */
#define SLIDER_REACH 3.5 /* how far above or below the track the pointer can be to use it */
#define SETTING_Y 47    /* where the track of a colour node's first slider is... */
#define SETTING_ROW 24  /* ...and how far below each one the next is */
#define SETTING_MAX 100 /* a colour node's settings go this far either side of nothing */
#define FIGURE (-2)     /* the part of a blend node that shows its strength in figures... */
#define FIGURE_X 77     /* ...which is a box this far from the node's top-left corner... */
#define FIGURE_Y 7
#define FIGURE_W 35     /* ...and of this size, with room for "100%" */
#define FIGURE_H 17
#define FIGURES 3       /* the most digits a strength is typed with */
#define MENU (-3)       /* the part of a blend node that opens the menu of its modes... */
#define BUTTON_X 63     /* ...which is a box this far from the node's left edge and this wide, */
#define BUTTON_W 13     /* at the height of the strength's */
#define MENU_X 6        /* where that menu opens, from the node's top-left corner... */
#define MENU_Y 25
#define MENU_W 84       /* ...its width, and the height of each mode in it */
#define MENU_ROW 20
#define RESET (-4)      /* the part of a colour node that puts its settings back to nothing,
                         * which is where a blend node shows its strength */
#define FLAG_H 11       /* height of the flags that name a blend node's inputs... */
#define FLAG_GAP 2      /* ...and how far above and below the node they are */
#define STRENGTH 50     /* the strength of a new blend node, in percent */
#define THUMB_W 24      /* the most room the picture on an image node takes up */
#define THUMB_H 18
#define PORT_R 5        /* radius of a dot */
#define PORT_REACH 9    /* how close to a dot's centre the pointer has to be to use it */
#define WIRE_ROOM 20    /* the gap between two nodes that a wire will pass through */
#define WIRE_BELOW 16   /* how far below two nodes a wire goes round them */
#define WIRE_W 2        /* width of a wire, which has a dark edge 1 wide on each side as well */
#define WIRE_REACH 5    /* how close to a wire the pointer has to be to pick it */
#define COLOUR_LIT 0xffffff
#define COLOUR_PICKED 0xffd166
#define PICKED_W 3      /* width of a picked node's outline; odd, to stay on whole pixels */
#define ITEM_X 16       /* where the palette shows the first of its nodes */
#define ITEM_Y 44
#define ITEM_GAP 12     /* the space between one of the palette's nodes and the next */
#define GRAPH_Y 8       /* how far below its nodes the palette's heading for the graph is, */
#define GRAPH_NAME_Y 28 /* the graph's name, */
#define COMMAND_Y 52    /* and the first of the buttons for its commands, which are as wide */
#define COMMAND_H 24    /* as a node, this high... */
#define COMMAND_GAP 6   /* ...and this far apart */
#define MASK_Y 38       /* how much further down the buttons for a mask are, which have a
                         * heading of their own */
#define MASK_TITLE_Y 24 /* how far above the first of them that heading is */
#define STEPS_ROOM (128 << 20) /* how much room the masks that Ctrl+Z can put back may take
                                * up between them, which is how many of them are kept... */
#define STEPS_MIN 4     /* ...though never fewer than this, however large they are... */
#define STEPS_MAX 32    /* ...or more than this, however small */
#define BRUSH 8         /* which of its sizes the brush that paints a mask starts out with */
#define BRUSH_Y 22      /* how far below the last of those buttons the track of the slider
                         * for that size is... */
#define BRUSH_REACH 6   /* ...and how far above or below it the pointer can be to use it */
#define GRAPH_VERSION 1 /* of the layout of a graph file */
#define GRAPH_SUFFIX ".json" /* what the name of a graph file ends in, unless told otherwise */
#define IMAGE_SUFFIX ".png" /* what the name of a file that an image is exported to ends in */
#define EXPORT_BAR 24   /* how long the bar is that moves along the palette's button for that
                         * while an image is exported... */
#define EXPORT_SWEEP 900 /* ...how long it takes to cross the button, in milliseconds... */
#define EXPORT_TICK 40  /* ...and how often it moves */
#define BAND_PIXELS (1 << 18) /* the least of an image that is worth a thread to adjust */
#define MAX_BANDS 16    /* the most threads that an image is shared out among */

/* What a node does, in the order the palette shows them. */
typedef enum { KIND_IMAGE, KIND_BLEND, KIND_COLOUR, KIND_PREVIEW, KINDS } Kind;

static const struct {
    const char *label;
    const char *name;      /* what a graph file calls it */
    int inputs;            /* how many input dots it has */
    gboolean output;       /* whether it has an output dot */
    int sliders;           /* how many sliders it has */
    int height;
} kinds[KINDS] = {
    [KIND_IMAGE] = { "Image", "image", 0, TRUE, 0, NODE_H },
    [KIND_BLEND] = { "Blend", "blend", 2, TRUE, 1, NODE_H },
    [KIND_COLOUR] = { "Color", "color", 1, TRUE, 3, COLOUR_H },
    [KIND_PREVIEW] = { "Preview", "preview", 1, FALSE, 0, NODE_H },
};

/* What a blend node mixes into its first input: its second input as it is, or the two
 * multiplied, or the two screened. They are in the order its menu shows them. */
typedef enum { MODE_NORMAL, MODE_MULTIPLY, MODE_SCREEN, MODES } Mode;

static const char *const modes[MODES] = { "Normal", "Multiply", "Screen" };
/* What a graph file calls them. */
static const char *const mode_names[MODES] = { "normal", "multiply", "screen" };

/* What a blend node's inputs are, from the top: the image that the other is mixed into,
 * and the one laid on top of it. */
static const char *const blend_inputs[NODE_INPUTS] = { "Base", "Layer" };

/* What a colour node adjusts, in the order that it does so and that its sliders are in,
 * from the top. */
typedef enum { BRIGHTNESS, CONTRAST, SATURATION, SETTINGS } Setting;

static const char *const settings[SETTINGS] = { "Brightness", "Contrast", "Saturation" };
/* What a graph file calls them. */
static const char *const setting_names[SETTINGS] = { "brightness", "contrast", "saturation" };

/* What the palette's buttons do, from the top one down: three with the graph, one with
 * what it makes of the image, and then three with the mask of a blend node. */
typedef enum {
    COMMAND_OPEN,
    COMMAND_SAVE,
    COMMAND_SAVE_AS,
    COMMAND_EXPORT,
    COMMAND_PAINT,
    COMMAND_SHOW,
    COMMAND_REMOVE,
    COMMANDS
} Command;

static const char *const commands[COMMANDS] = { "Open\u2026", "Save", "Save As\u2026",
                                                "Export\u2026", "Paint", "Show", "Remove" };

/* What a file is asked for: to open a graph from, to save one to, or to export an image
 * to. */
typedef enum { CHOOSE_OPEN, CHOOSE_SAVE, CHOOSE_EXPORT } Choice;

/* How far across the brush that paints a mask can be. That is on the canvas, at every
 * zoom, so that zooming in is the way to paint finer. */
static const int brushes[] = { 2, 3, 4, 6, 8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256 };

typedef struct Node Node;
struct Node {
    Kind kind;
    double x, y;           /* centre, in image coordinates */
    Node *in[NODE_INPUTS]; /* the node whose output is wired to each input, or NULL */
    Mode mode;             /* of a blend node */
    int strength;          /* of a blend node: how much of that it mixes in, in percent */
    int setting[SETTINGS]; /* of a colour node: how far up or down it takes each, 0 for neither */
    cairo_surface_t *mask; /* of a blend node: how much of its strength each pixel of the
                            * image gets, from none to all of it, or NULL for all of it
                            * everywhere... */
    char *mask_text;       /* ...and that as a graph file holds it, if it is worked out */
    cairo_surface_t *out;  /* what the node puts out, if that is worked out. It is kept for as
                            * long as it holds good and the canvas shows something made from it,
                            * so that a change further on has only what follows to work out. */
    gboolean worked_out;
};

/* A change to a node's mask that can be taken back: the mask as it was before a stroke
 * of the brush or before it was removed, or once the change has been taken back, as it
 * was after. */
typedef struct {
    Node *node;
    cairo_surface_t *mask; /* NULL for no mask */
} Step;

/* An image that is being exported. A thread of its own writes it to its file, so that
 * the window goes on working meanwhile. */
typedef struct {
    GThread *thread;        /* NULL if there was none to be had */
    char *path;             /* the file */
    cairo_surface_t *image; /* what goes into it, which is that thread's alone */
    GByteArray *png;        /* the PNG image that it is turned into, as far as that has got */
    gint stopped;           /* set for the thread to give up, and write no file */
    GError *error;          /* why it could not be written, once the thread has ended */
} Export;

/* How a node's outline or a wire is drawn: plainly, lit under the pointer, or picked. */
typedef enum { LOOK_PLAIN, LOOK_LIT, LOOK_PICKED, LOOKS } Look;

/* A wire, known by the input that it goes into. */
typedef struct {
    Node *node;            /* NULL for no wire */
    int port;
} Wire;

/* What a held button is doing: moving the view, moving a node, pulling a new wire out of
 * an output, sliding one of a node's sliders, nothing more after picking a wire, or
 * painting a node's mask. */
typedef enum {
    DRAG_NONE,
    DRAG_VIEW,
    DRAG_NODE,
    DRAG_WIRE,
    DRAG_SLIDER,
    DRAG_PICK,
    DRAG_PAINT
} Drag;

/* The view that a graph file holds. */
typedef struct {
    gboolean fit;          /* it was fitted to the canvas */
    gboolean placed;       /* it has a zoom and a place, which are these... */
    double zoom;
    double x, y;           /* ...the image point at the canvas's top-left corner... */
    gboolean centred;      /* ...or at its centre, which is what files used to give */
} View;

typedef struct {
    GtkWidget *window, *area, *palette;
    cairo_surface_t *image; /* the image that was opened, which image nodes put out */
    cairo_surface_t *thumb; /* a small copy of it for image nodes to show */
    cairo_surface_t *shown; /* what the canvas shows: that image or a preview, or NULL for nothing */
    char *name;
    int img_w, img_h;
    int view_w, view_h;
    double zoom;           /* device pixels per image pixel */
    double ox, oy;         /* image origin in widget coordinates */
    gboolean fitted;       /* a fitted view follows the window size until the user moves it */
    GdkCursor *hand, *fist, *cross, *point; /* open and closed hand, wiring, picking a wire, */
    GdkCursor *slide, *text; /* sliding a slider, a strength to type... */
    GdkCursor *cursor;     /* ...and which of them is showing */
    guint drag_button;     /* 0 when not dragging */
    Drag drag;             /* what the drag is moving */
    Node *drag_node;       /* the node being moved, the one a wire is being pulled out of, the
                            * one whose mask is being painted, or the one with the slider
                            * that is being slid... */
    int drag_slider;       /* ...and which of its sliders that is, from the top */
    double ptr_x, ptr_y;   /* where the pointer was last seen */
    gboolean ptr_inside;   /* the pointer is over the canvas */
    double press_x, press_y;
    gboolean moved, moved_before; /* whether this press, and the one before it, became drags */
    double grab_x, grab_y; /* image point the drag moves along with the pointer */
    gboolean zooming;      /* the last change to the view was a zoom about (zoom_x, zoom_y) */
    double zoom_x, zoom_y;
    double held_x, held_y; /* image point that zoom is holding at (zoom_x, zoom_y) */
    GPtrArray *nodes;      /* the Nodes on the canvas, drawn in this order */
    Node *lit;             /* the node a drag would act on or is moving, or NULL... */
    int lit_port;          /* ...and which part: BODY to move it, a dot to wire it, one of its
                            * sliders, or FIGURE, MENU or RESET, where a click would start
                            * typing, open the menu or put the settings back */
    Node *menu;            /* the blend node whose menu of modes is open, or NULL... */
    int menu_row;          /* ...the mode in it that is under the pointer, or -1... */
    gboolean menu_shut;    /* ...and whether the press on the moved node shut that node's menu */
    gboolean mode_picked;  /* the last press picked a mode from the menu... */
    guint32 mode_time;     /* ...at this time... */
    double mode_x, mode_y; /* ...and here */
    int press_part;        /* the part of the moved node that was pressed */
    Node *typing;          /* the blend node whose strength is being typed, or NULL... */
    char typed[FIGURES + 1]; /* ...the digits it will be given... */
    gboolean typed_over;   /* ...and whether they are still the old ones, which typing replaces */
    double node_dx, node_dy; /* from the moved node's top-left corner to the pointer */
    double from_x, from_y; /* where the moved node was picked up */
    int from_value;        /* what the slider being slid was set to before */
    Wire hot;              /* the wire that a click would pick */
    Wire picked;           /* the wire that Delete would remove... */
    Node *picked_node;     /* ...or the node that it would; never both */
    Node *keyed;           /* the picked node if it was by one of its sliders that it was picked,
                            * which the arrow keys then nudge, or NULL... */
    int keyed_slider;      /* ...and which of its sliders that is, from the top */
    Node *masking;         /* the blend node whose mask the left button paints on the canvas,
                            * or NULL while it moves the view there instead... */
    int brush;             /* ...which of its sizes the brush has... */
    gboolean erasing;      /* ...whether the stroke under way takes away from the mask... */
    double brush_x, brush_y; /* ...and the image point that it has reached */
    GPtrArray *steps;      /* the Steps that Ctrl+Z takes back, the last of them first: the
                            * newest changes to masks, a stroke under way among them... */
    GPtrArray *redone;     /* ...and those it has taken back, for Ctrl+Shift+Z to make again */
    gboolean mask_view;    /* the canvas shows the mask that is being painted, in black
                            * and white, in place of the image */
    int mask_shown;        /* what the palette's buttons for a mask last had to go by */
    cairo_t *probe;        /* for finding the wire under the pointer; nothing is drawn with it */
    GdkCursor *palette_cursor;   /* which cursor the palette is showing */
    int item_hover;              /* the kind of the palette's node under the pointer, or -1 */
    gboolean placing;            /* a node picked up from the palette is following the pointer */
    Kind place_kind;             /* which kind of node that is */
    double place_dx, place_dy;   /* from that node's top-left corner to the pointer */
    double place_x, place_y;     /* that corner, in canvas coordinates */
    gboolean droppable;          /* the pointer is over the canvas, where letting go leaves it */
    View opening;                /* the view that a graph file gave before the canvas had a
                                  * size, for it to open with */
    char *graph_path;            /* the file that the graph was opened from or last saved to,
                                  * or NULL while it has none... */
    char *saved;                 /* ...what the graph was then, as a file holds it... */
    gboolean modified;           /* ...whether it has changed since... */
    char *saved_view;            /* ...what the view was then, or NULL until the canvas has
                                  * shown the one that the graph was opened with... */
    gboolean savable;            /* ...and whether there is anything for Save to save: such
                                  * a change, or once it has a file a view other than that */
    char *folder;                /* the folder that a graph was last opened from or saved to,
                                  * in this run or one before it, or NULL if none ever was */
    char *exported;              /* the file that an image was last exported to, in this
                                  * run, or NULL if none has been */
    Export *exporting;           /* the image that is being exported, or NULL... */
    guint export_tick;           /* ...and the timer that keeps the palette's sign of it moving */
    GtkWidget *leaving;          /* the box that asks whether to close the window although
                                  * an image is being exported, while that is open */
    int command_hover;           /* the palette's button under the pointer, or -1... */
    int command_pressed;         /* ...and the one that was pressed and not yet let go, or -1 */
    gboolean brush_hover;        /* the pointer is on the palette's slider for the size of
                                  * the brush... */
    gboolean brush_sliding;      /* ...which is being slid... */
    int brush_from;              /* ...from this size */
} Viewer;

static void graph_changed(Viewer *v);
static void palette_changed(Viewer *v);

/* Widget units per image pixel. Widget units are larger than device pixels on HiDPI screens. */
static double view_scale(Viewer *v)
{
    return v->zoom / gtk_widget_get_scale_factor(v->area);
}

static double fit_zoom(Viewer *v)
{
    int sf = gtk_widget_get_scale_factor(v->area);
    double zx = MAX(v->view_w - 2 * FIT_MARGIN, 1) * sf / (double)v->img_w;
    double zy = MAX(v->view_h - 2 * FIT_MARGIN, 1) * sf / (double)v->img_h;
    double z = MIN(zx, zy);
    /* Whole multiples keep every image pixel the same size on screen. */
    return MIN(z > 1 ? floor(z) : z, ZOOM_MAX);
}

static double clamp_zoom(Viewer *v, double zoom)
{
    /* An image larger than ten windows must still be able to zoom out to fit. */
    return CLAMP(zoom, MIN(ZOOM_MIN, fit_zoom(v)), ZOOM_MAX);
}

/* Image edges stop at the window border: a larger image always covers the window and a
 * smaller one stays inside it. The limits sit on device pixels so no sliver shows at a border. */
static double clamp_origin(double origin, double image_extent, double view_extent, int sf)
{
    double slack = view_extent - image_extent;
    return CLAMP(origin, ceil(MIN(slack, 0) * sf) / sf, floor(MAX(slack, 0) * sf) / sf);
}

/* Where the image is drawn: on a device pixel, so that image pixels keep crisp, steady
 * edges while panning. */
static double drawn_origin(Viewer *v, double origin)
{
    int sf = gtk_widget_get_scale_factor(v->area);
    return round(origin * sf) / sf;
}

/* Where a node's top-left corner is drawn: a whole number of device pixels from the image,
 * so that the two pan as one. */
static void node_corner(Viewer *v, Node *node, double *x, double *y)
{
    double s = view_scale(v);
    *x = drawn_origin(v, v->ox) + drawn_origin(v, node->x * s - NODE_W / 2.0);
    *y = drawn_origin(v, v->oy) + drawn_origin(v, node->y * s - kinds[node->kind].height / 2.0);
}

/* Put a node where its top-left corner is drawn at (x, y). */
static void set_node_corner(Viewer *v, Node *node, double x, double y)
{
    double s = view_scale(v);
    node->x = (drawn_origin(v, x) + NODE_W / 2.0 - drawn_origin(v, v->ox)) / s;
    node->y = (drawn_origin(v, y) + kinds[node->kind].height / 2.0 - drawn_origin(v, v->oy)) / s;
}

/* Whether a node of some kind covers the point (x, y) measured from its top-left corner. */
static gboolean in_node(Kind kind, double x, double y)
{
    double r = NODE_RADIUS, h = kinds[kind].height;
    if (x < 0 || x >= NODE_W || y < 0 || y >= h)
        return FALSE;
    return hypot(x - CLAMP(x, r, NODE_W - r), y - CLAMP(y, r, h - r)) <= r;
}

/* Whether a kind of node has the dot of some number. */
static gboolean has_port(Kind kind, int port)
{
    return port == OUTPUT ? kinds[kind].output : port < kinds[kind].inputs;
}

/* The centre of one of the dots of a kind of node, measured from the node's top-left
 * corner. The dots sit on the node's outline. */
static void port_offset(Kind kind, int port, double *x, double *y)
{
    *x = port == OUTPUT ? NODE_W - 0.5 : 0.5;
    *y = kinds[kind].height / 2.0;
    if (port != OUTPUT)
        *y += (port - (kinds[kind].inputs - 1) / 2.0) * 16;
}

/* Where the centre of one of a node's dots is drawn. */
static void port_centre(Viewer *v, Node *node, int port, double *x, double *y)
{
    double px, py;
    node_corner(v, node, x, y);
    port_offset(node->kind, port, &px, &py);
    *x += px;
    *y += py;
}

/* Which of a node's sliders a part of it is, from the top, or -1 if it is not one. */
static int slider_of(int part)
{
    return part <= SLIDER ? SLIDER - part : -1;
}

/* How far below the top of a node of some kind the track of one of its sliders is. */
static double slider_y(Kind kind, int slider)
{
    return kind == KIND_COLOUR ? SETTING_Y + slider * SETTING_ROW : SLIDER_Y;
}

/* What one of a node's sliders sets, and the least and the most that can be. */
static int *slider_value(Node *node, int slider, int *least, int *most)
{
    if (node->kind == KIND_COLOUR) {
        *least = -SETTING_MAX;
        *most = SETTING_MAX;
        return &node->setting[slider];
    }
    *least = 0;
    *most = 100;
    return &node->strength;
}

/* Which slider of a node of some kind is at the point (x, y) measured from the node's
 * top-left corner, or -1. */
static int slider_at(Kind kind, double x, double y)
{
    if (x < SLIDER_X - 0.5 || x > SLIDER_X + SLIDER_W + 0.5)
        return -1;
    for (int slider = 0; slider < kinds[kind].sliders; slider++)
        if (fabs(y - slider_y(kind, slider)) <= SLIDER_REACH)
            return slider;
    return -1;
}

/* Whether a colour node has any setting that is not at nothing. */
static gboolean is_set(const Node *node)
{
    for (int i = 0; i < SETTINGS; i++)
        if (node->setting[i])
            return TRUE;
    return FALSE;
}

/* Whether the strength of a blend node is shown at the point (x, y) measured from the
 * node's top-left corner, which is also where a colour node has its reset. */
static gboolean on_figure(double x, double y)
{
    return x >= FIGURE_X && x < FIGURE_X + FIGURE_W && y >= FIGURE_Y && y < FIGURE_Y + FIGURE_H;
}

/* Whether the button that opens a blend node's menu is at the point (x, y) measured from
 * the node's top-left corner. */
static gboolean on_button(double x, double y)
{
    return x >= BUTTON_X && x < BUTTON_X + BUTTON_W && y >= FIGURE_Y && y < FIGURE_Y + FIGURE_H;
}

/* The topmost node at (x, y) on the canvas, or NULL, and the part of it that is there:
 * the nearest of its dots that is within reach, or else one of its sliders, its FIGURE,
 * its MENU, its RESET if that has anything to put back, or its BODY. */
static Node *node_at(Viewer *v, double x, double y, int *part)
{
    if (x < 0 || x >= v->view_w || y < 0 || y >= v->view_h)
        return NULL;
    for (int i = (int)v->nodes->len - 1; i >= 0; i--) {
        Node *node = g_ptr_array_index(v->nodes, i);
        double nx, ny, nearest = PORT_REACH;
        node_corner(v, node, &nx, &ny);
        *part = BODY;
        for (int port = 0; port <= NODE_INPUTS; port++) {
            double px, py;
            if (!has_port(node->kind, port))
                continue;
            port_offset(node->kind, port, &px, &py);
            double distance = hypot(x - nx - px, y - ny - py);
            if (distance <= nearest) {
                nearest = distance;
                *part = port;
            }
        }
        int slider = slider_at(node->kind, x - nx, y - ny);
        if (*part == BODY && slider >= 0)
            *part = SLIDER - slider;
        if (*part == BODY && node->kind == KIND_BLEND && on_figure(x - nx, y - ny))
            *part = FIGURE;
        if (*part == BODY && node->kind == KIND_BLEND && on_button(x - nx, y - ny))
            *part = MENU;
        if (*part == BODY && node->kind == KIND_COLOUR && is_set(node) && on_figure(x - nx, y - ny))
            *part = RESET;
        if (*part != BODY || in_node(node->kind, x - nx, y - ny))
            return node;
    }
    return NULL;
}

/* Where the top-left corner of the open menu is drawn: under its node's name, or as near
 * to there as keeps it on the canvas. */
static void menu_corner(Viewer *v, double *x, double *y)
{
    node_corner(v, v->menu, x, y);
    *x = CLAMP(*x + MENU_X, 0, MAX(v->view_w - MENU_W, 0));
    *y = CLAMP(*y + MENU_Y, 0, MAX(v->view_h - MODES * MENU_ROW, 0));
}

/* The mode that the open menu shows at (x, y) on the canvas, or -1. */
static int menu_at(Viewer *v, double x, double y)
{
    double mx, my;
    if (!v->menu)
        return -1;
    menu_corner(v, &mx, &my);
    if (x < mx || x >= mx + MENU_W || y < my || y >= my + MODES * MENU_ROW)
        return -1;
    return (int)((y - my) / MENU_ROW);
}

/* Whether what node a puts out reaches node b, as it does when they are the same node. */
static gboolean feeds(Node *a, Node *b)
{
    if (a == b)
        return TRUE;
    for (int i = 0; i < NODE_INPUTS; i++)
        if (b->in[i] && feeds(a, b->in[i]))
            return TRUE;
    return FALSE;
}

/* 0 up to from, 1 beyond to, and a smooth step from one to the other in between. */
static double ramp(double from, double to, double x)
{
    double t = CLAMP((x - from) / (to - from), 0, 1);
    return t * t * (3 - 2 * t);
}

/* Add to the path a wire from an output dot at (x0, y0), on a node whose top and bottom
 * edges are at top0 and bottom0, to an input dot at (x1, y1) on a node whose own are at
 * top1 and bottom1, or to the pointer, for which those are both y1. It leaves the one to
 * the right and arrives at the other from the left.
 *
 * To an input further right that is one curve. To an input further left such a curve
 * would fold back along itself, flat when the two are level, so the wire turns round
 * instead: half a circle out of the output, a level stretch, and half a circle into the
 * input. The level stretch runs between the two nodes if there is room for it there, and
 * otherwise bows out below them both. The turn comes on gradually as the input passes
 * the output, so that the wire bends rather than jumps as a node is dragged across. */
static void wire_path(cairo_t *cr, double x0, double y0, double top0, double bottom0,
                      double x1, double y1, double top1, double bottom1)
{
    double turn = G_PI * ramp(24, 88, x0 - x1);
    double level = MAX(bottom0, bottom1) + WIRE_BELOW;
    if (top1 - bottom0 >= WIRE_ROOM)
        level = (bottom0 + top1) / 2;
    else if (top0 - bottom1 >= WIRE_ROOM)
        level = (bottom1 + top0) / 2;

    /* Each half circle, or the part of it that the turn has reached, lies below its dot
     * if its radius is positive and above if negative. */
    double r0 = (level - y0) / 2, r1 = (level - y1) / 2;
    double ax = x0 + fabs(r0) * sin(turn), ay = y0 + r0 * (1 - cos(turn));
    double bx = x1 - fabs(r1) * sin(turn), by = y1 + r1 * (1 - cos(turn));
    double reach = MAX(fabs(bx - ax), MIN(hypot(bx - ax, by - ay), 80)) / 2;

    cairo_move_to(cr, x0, y0);
    if (r0 > 0)
        cairo_arc(cr, x0, y0 + r0, r0, -G_PI_2, -G_PI_2 + turn);
    else
        cairo_arc_negative(cr, x0, y0 + r0, -r0, G_PI_2, G_PI_2 - turn);
    cairo_curve_to(cr, ax + reach * cos(turn), ay + copysign(reach * sin(turn), r0),
                   bx - reach * cos(turn), by + copysign(reach * sin(turn), r1), bx, by);
    if (r1 > 0)
        cairo_arc(cr, x1, y1 + r1, r1, -G_PI_2 - turn, -G_PI_2);
    else
        cairo_arc_negative(cr, x1, y1 + r1, -r1, G_PI_2 + turn, G_PI_2);
}

/* Add to the path the wire into one of a node's inputs. */
static void input_wire_path(Viewer *v, cairo_t *cr, Node *node, int port)
{
    double x0, y0, x1, y1, x, top0, top1;
    port_centre(v, node->in[port], OUTPUT, &x0, &y0);
    port_centre(v, node, port, &x1, &y1);
    node_corner(v, node->in[port], &x, &top0);
    node_corner(v, node, &x, &top1);
    wire_path(cr, x0, y0, top0, top0 + kinds[node->in[port]->kind].height, x1, y1, top1,
              top1 + kinds[node->kind].height);
}

static gboolean same_wire(Wire a, Wire b)
{
    return a.node == b.node && (!a.node || a.port == b.port);
}

/* The wire at (x, y) on the canvas, if there is one: whichever of those within reach of
 * the point is nearest, to within a pixel, and of two as near the one drawn on top. */
static Wire wire_at(Viewer *v, double x, double y)
{
    Wire found = { NULL, 0 };
    for (int reach = 0; reach <= WIRE_REACH && !found.node; reach++) {
        cairo_set_line_width(v->probe, WIRE_W + 2 + 2 * reach);
        for (guint i = 0; i < v->nodes->len; i++) {
            Node *node = g_ptr_array_index(v->nodes, i);
            for (int port = 0; port < NODE_INPUTS; port++) {
                if (!node->in[port])
                    continue;
                cairo_new_path(v->probe);
                input_wire_path(v, v->probe, node, port);
                if (cairo_in_stroke(v->probe, x, y))
                    found = (Wire){ node, port };
            }
        }
    }
    return found;
}

/* The blend node that the palette's buttons for a mask act on: the one being painted, or
 * failing that the picked node if it is one. NULL if there is neither. */
static Node *mask_node(Viewer *v)
{
    if (v->masking)
        return v->masking;
    return v->picked_node && v->picked_node->kind == KIND_BLEND ? v->picked_node : NULL;
}

/* Show in the palette's buttons for a mask whatever has changed for them: whether there
 * is a node for them to act on, whether it has a mask, whether that is being painted, and
 * whether the canvas shows it then. */
static void update_mask_commands(Viewer *v)
{
    Node *node = mask_node(v);
    int shown = (node ? 1 : 0) | (node && node->mask ? 2 : 0) | (v->masking ? 4 : 0) |
                (v->mask_view ? 8 : 0);
    if (shown != v->mask_shown) {
        v->mask_shown = shown;
        palette_changed(v);
    }
}

/* Put the brush down, which leaves no mask being painted. The canvas shows the image
 * again if it was showing that mask instead. */
static void stop_masking(Viewer *v)
{
    v->masking = NULL;
    v->mask_view = FALSE;
}

/* Give the brush one of its sizes, or the nearest there is to it. */
static void set_brush(Viewer *v, int brush)
{
    brush = CLAMP(brush, 0, (int)G_N_ELEMENTS(brushes) - 1);
    if (brush != v->brush) {
        v->brush = brush;
        palette_changed(v);
        gtk_widget_queue_draw(v->area);
    }
}

/* How far across the brush is on the canvas: the size it has, or an image pixel if that
 * is more, which is the least that a mask can tell apart. */
static double brush_across(Viewer *v)
{
    return MAX(brushes[v->brush], view_scale(v));
}

/* An open hand on the canvas, closing into a fist during a drag, a cross on an output dot
 * and while a wire is pulled out of one, arrows to either side on a slider and while it is
 * slid, a text cursor on a strength that a click would start typing, and a pointing hand
 * on a wire, on the button that opens a menu, on a mode in the menu and on a reset. While
 * a mask is painted, a cross in the middle of the brush wherever a press would paint. */
static void update_cursor(Viewer *v)
{
    GdkWindow *win = gtk_widget_get_window(v->area);
    GdkCursor *cursor = v->drag_button ? v->fist : v->hand;
    if (v->drag == DRAG_WIRE || (!v->drag_button && v->lit && v->lit_port == OUTPUT))
        cursor = v->cross;
    else if (v->drag == DRAG_SLIDER || (!v->drag_button && v->lit && slider_of(v->lit_port) >= 0))
        cursor = v->slide;
    else if (!v->drag_button && v->lit && v->lit_port == FIGURE)
        cursor = v->text;
    else if (v->drag == DRAG_PICK || v->hot.node || v->menu_row >= 0 ||
             (!v->drag_button && v->lit && (v->lit_port == MENU || v->lit_port == RESET)))
        cursor = v->point;
    else if (v->drag == DRAG_PAINT || (v->masking && !v->drag_button && !v->lit))
        cursor = v->cross;
    if (win && cursor != v->cursor) {
        gdk_window_set_cursor(win, cursor);
        v->cursor = cursor;
    }
}

/* What a press at the pointer would act on is lit: a node it would move, an output dot it
 * would pull a wire out of, a slider it would slide, a strength a click would start
 * typing, a button a click would open a menu from, a reset a click would put a node's
 * settings back with, or a wire it would pick. A node stays
 * lit while it moves and a slider while it slides, and while a wire is pulled the input
 * dot it would go into is lit instead. Over the open menu it is the mode there that is
 * lit, and nothing underneath. No wire is lit while a mask is painted, when a press on
 * one would paint. */
static void update_lit(Viewer *v)
{
    Node *lit = NULL;
    int port = BODY;
    Wire hot = { NULL, 0 };
    int row = !v->drag_button && v->ptr_inside ? menu_at(v, v->ptr_x, v->ptr_y) : -1;
    if (v->drag == DRAG_NODE) {
        lit = v->drag_node;
    } else if (v->drag == DRAG_SLIDER) {
        lit = v->drag_node;
        port = SLIDER - v->drag_slider;
    } else if (v->drag == DRAG_WIRE) {
        lit = node_at(v, v->ptr_x, v->ptr_y, &port);
        /* A wire goes into an input, and not one that would lead back to where it began. */
        if (lit && (port < 0 || port == OUTPUT || feeds(lit, v->drag_node)))
            lit = NULL;
    } else if (!v->drag_button && v->ptr_inside && row < 0) {
        lit = node_at(v, v->ptr_x, v->ptr_y, &port);
        if (port >= 0 && port != OUTPUT)
            port = BODY; /* a drag from an input dot moves the node */
        if (!lit && !v->masking)
            hot = wire_at(v, v->ptr_x, v->ptr_y);
    }
    if (!lit)
        port = BODY;
    if (lit != v->lit || port != v->lit_port || !same_wire(hot, v->hot) || row != v->menu_row) {
        v->lit = lit;
        v->lit_port = port;
        v->hot = hot;
        v->menu_row = row;
        gtk_widget_queue_draw(v->area);
    }
    update_cursor(v);
    update_mask_commands(v);
}

/* A new image that is so many percent of the way from one image to what a mode makes of
 * it and another of the same size: that other image, the two multiplied, or the two
 * screened. Either may be NULL, which stands for nothing at all, and so may the result.
 *
 * A mask, if there is one, is as large as they are and gives each pixel its share of that
 * percentage: from all of it down to none, which leaves the first image there as it is. */
static cairo_surface_t *mix(cairo_surface_t *a, cairo_surface_t *b, Mode mode, int percent,
                            cairo_surface_t *mask)
{
    if (percent == 0 || (percent == 100 && mode == MODE_NORMAL && !mask) || (!a && !b)) {
        cairo_surface_t *one = percent == 0 ? a : b;
        return one ? cairo_surface_reference(one) : NULL;
    }
    int w = cairo_image_surface_get_width(a ? a : b);
    int h = cairo_image_surface_get_height(a ? a : b);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(out);
        return NULL;
    }
    int stride = cairo_image_surface_get_stride(out);
    guchar *nothing = g_malloc0(stride);
    if (mask)
        cairo_surface_flush(mask);
    for (int y = 0; y < h; y++) {
        const guchar *from = a ? cairo_image_surface_get_data(a) + y * stride : nothing;
        const guchar *to = b ? cairo_image_surface_get_data(b) + y * stride : nothing;
        const guchar *cover = mask ? cairo_image_surface_get_data(mask) +
                                         y * cairo_image_surface_get_stride(mask)
                                   : NULL;
        guchar *row = cairo_image_surface_get_data(out) + y * stride;
        for (int x = 0; x < w; x++) {
            /* How much of what the mode makes this pixel is, in 25500ths: the percentage
             * in 255ths, as many of them as the mask gives it. */
            int share = percent * (cover ? cover[x] : 255);
            /* Colours are stored multiplied by their alpha, so each byte mixes like the
             * rest. Nothing is all zeros: multiplied with an image it leaves nothing, and
             * screened with one it leaves the image. */
            for (int i = x * 4; i < x * 4 + 4; i++) {
                int mixed = to[i], product = (from[i] * to[i] + 127) / 255;
                if (mode == MODE_MULTIPLY)
                    mixed = product;
                else if (mode == MODE_SCREEN)
                    mixed = from[i] + to[i] - product;
                row[i] = (from[i] * (25500 - share) + mixed * share + 12750) / 25500;
            }
        }
    }
    g_free(nothing);
    cairo_surface_mark_dirty(out);
    return out;
}

/* The adjusting of an image's colours, as each row of it needs: where the image and what
 * is made of it are, and what the settings make of each value a colour can have. */
typedef struct {
    const guchar *from;
    guchar *to;
    int stride, w;
    guchar toned[256];     /* a value after brightness and contrast */
    gboolean saturated;    /* whether saturation does anything after those... */
    int spread[256];       /* ...which is to take a value this far, in 25600ths... */
    int grey[3][256];      /* ...less this for each of the red, green and blue beside it */
} Adjustment;

/* Some of the rows of an image, for one thread to adjust. */
typedef struct {
    const Adjustment *adjustment;
    int top, bottom;
} Band;

/* Each colour value there can be without the alpha that it is stored multiplied by. */
static guchar straight[256][256];

static gpointer adjust_band(gpointer data)
{
    const Band *band = data;
    const Adjustment *a = band->adjustment;
    for (int y = band->top; y < band->bottom; y++) {
        const guint32 *from = (const guint32 *)(a->from + (gsize)y * a->stride);
        guint32 *to = (guint32 *)(a->to + (gsize)y * a->stride);
        for (int x = 0; x < a->w; x++) {
            int alpha = from[x] >> 24;
            int r = from[x] >> 16 & 0xff, g = from[x] >> 8 & 0xff, b = from[x] & 0xff;
            /* Colours are adjusted as they are without their alpha. Where there is
             * nothing there is nothing to adjust. */
            if (alpha == 0) {
                to[x] = from[x];
                continue;
            }
            if (alpha < 255) {
                r = straight[alpha][r];
                g = straight[alpha][g];
                b = straight[alpha][b];
            }
            if (a->saturated) {
                int grey = a->grey[0][r] + a->grey[1][g] + a->grey[2][b];
                r = CLAMP((a->spread[r] - grey) / 25600, 0, 255);
                g = CLAMP((a->spread[g] - grey) / 25600, 0, 255);
                b = CLAMP((a->spread[b] - grey) / 25600, 0, 255);
            } else {
                r = a->toned[r];
                g = a->toned[g];
                b = a->toned[b];
            }
            if (alpha < 255) {
                r = (r * alpha + 127) / 255;
                g = (g * alpha + 127) / 255;
                b = (b * alpha + 127) / 255;
            }
            to[x] = (guint32)alpha << 24 | r << 16 | g << 8 | b;
        }
    }
    return NULL;
}

/* A new image that is another with its colours adjusted, each setting from as far below
 * nothing as it goes to as far above. NULL stands for nothing at all, and stays so.
 *
 * Brightness takes every colour value that share of the way to white, or to black if it
 * is below nothing. Contrast then takes each value 100 / (100 - contrast) times as far
 * from mid-grey, which puts them all at black or white once it is at the top, or if it is
 * below nothing draws them in to (100 + contrast) / 100 times as far, which is all the
 * way at the bottom. Saturation last takes each colour (100 + saturation) / 100 times as
 * far from the grey that is as light as it: none at the bottom, and twice at the top.
 *
 * A slider calls for this at every step, so it is made quick: each setting's sums are
 * done once for each of the 256 values rather than for each pixel, and the rows of a
 * large image are shared out among the processors. */
static cairo_surface_t *adjust(cairo_surface_t *in, const int setting[SETTINGS])
{
    int brightness = setting[BRIGHTNESS], contrast = setting[CONTRAST];
    int saturation = setting[SATURATION];
    if (!in || (!brightness && !contrast && !saturation))
        return in ? cairo_surface_reference(in) : NULL;
    int w = cairo_image_surface_get_width(in), h = cairo_image_surface_get_height(in);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(out);
        return NULL;
    }
    if (!straight[255][255])
        for (int alpha = 1; alpha < 256; alpha++)
            for (int value = 0; value < 256; value++)
                straight[alpha][value] = MIN((value * 255 + alpha / 2) / alpha, 255);

    Adjustment adjustment = { .from = cairo_image_surface_get_data(in),
                              .to = cairo_image_surface_get_data(out),
                              .stride = cairo_image_surface_get_stride(in),
                              .w = w,
                              .saturated = saturation != 0 };
    /* How light a colour is goes mostly by its green and least by its blue, in 256ths. */
    static const int weights[3] = { 54, 183, 19 };
    for (int value = 0; value < 256; value++) {
        /* Whole numbers of hundredths of a value, about a mid-grey of 127.5. */
        int lit = brightness < 0 ? value * (100 + brightness)
                                 : value * 100 + (255 - value) * brightness;
        int away = lit - 12750;
        int times = contrast < 0 ? 100 + contrast : 100, over = contrast < 0 ? 100 : 100 - contrast;
        int toned = away < 0 ? 0 : away > 0 ? 255 : 128;
        if (over)
            toned = CLAMP((2 * (12750 * over + away * times) + 100 * over) / (200 * over), 0, 255);
        adjustment.toned[value] = toned;
        adjustment.spread[value] = toned * 256 * (100 + saturation) + 12800;
        for (int i = 0; i < 3; i++)
            adjustment.grey[i][value] = weights[i] * toned * saturation;
    }

    Band bands[MAX_BANDS];
    GThread *threads[MAX_BANDS];
    int count = CLAMP((gint64)w * h / BAND_PIXELS, 1, MIN((int)g_get_num_processors(), MAX_BANDS));
    for (int i = 0; i < count; i++) {
        bands[i] = (Band){ &adjustment, (gint64)h * i / count, (gint64)h * (i + 1) / count };
        /* The last band is this thread's own, as is any that gets no thread. */
        threads[i] = NULL;
        if (i < count - 1)
            threads[i] = g_thread_try_new("adjust", adjust_band, &bands[i], NULL);
        if (!threads[i])
            adjust_band(&bands[i]);
    }
    for (int i = 0; i < count; i++)
        if (threads[i])
            g_thread_join(threads[i]);
    cairo_surface_mark_dirty(out);
    return out;
}

/* What a node puts out, or NULL for nothing. It is worked out once however many inputs
 * it feeds, and belongs to the node. */
static cairo_surface_t *output_of(Viewer *v, Node *node)
{
    if (!node)
        return NULL;
    if (!node->worked_out) {
        node->worked_out = TRUE;
        if (node->kind == KIND_IMAGE)
            node->out = cairo_surface_reference(v->image);
        else if (node->kind == KIND_BLEND)
            node->out = mix(output_of(v, node->in[0]), output_of(v, node->in[1]), node->mode,
                            node->strength, node->mask);
        else if (node->kind == KIND_COLOUR)
            node->out = adjust(output_of(v, node->in[0]), node->setting);
    }
    return node->out;
}

/* Forget what a node puts out, if it has been worked out. */
static void forget_output(Node *node)
{
    g_clear_pointer(&node->out, cairo_surface_destroy);
    node->worked_out = FALSE;
}

/* Work out what the canvas shows: what goes into the uppermost preview node that has a
 * wire into it, or the image itself when there is none. For after a preview node gains
 * or loses its place or its wire; node_changed is for a change to what a node puts out. */
static void update_shown(Viewer *v)
{
    cairo_surface_t *shown = v->image;
    Node *source = NULL;
    for (guint i = v->nodes->len; i-- > 0 && !source;) {
        Node *node = g_ptr_array_index(v->nodes, i);
        if (node->kind == KIND_PREVIEW)
            source = node->in[0];
    }
    if (source)
        shown = output_of(v, source);
    if (shown)
        cairo_surface_reference(shown);
    /* What the nodes on the way there put out stays worked out for the next change, and
     * what any others did is not worth its memory. */
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *node = g_ptr_array_index(v->nodes, i);
        if (!source || !feeds(node, source))
            forget_output(node);
    }
    g_clear_pointer(&v->shown, cairo_surface_destroy);
    v->shown = shown;
    gtk_widget_queue_draw(v->area);
}

/* Forget what a node puts out and what the nodes it feeds do, none of which holds good
 * any longer. What the rest put out still does. */
static void outdate(Viewer *v, Node *node)
{
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *other = g_ptr_array_index(v->nodes, i);
        if (feeds(node, other))
            forget_output(other);
    }
}

/* Work out again what the canvas shows after a change to what a node puts out: to one
 * of its settings, or to what is wired into it. */
static void node_changed(Viewer *v, Node *node)
{
    outdate(v, node);
    update_shown(v);
    graph_changed(v);
}

/* A new mask for an image of some size, which gives it all of a blend everywhere or else
 * none of it anywhere, or NULL if there is no room for one. */
static cairo_surface_t *new_mask(int w, int h, gboolean all)
{
    cairo_surface_t *mask = cairo_image_surface_create(CAIRO_FORMAT_A8, w, h);
    if (cairo_surface_status(mask) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(mask);
        return NULL;
    }
    if (all) {
        cairo_t *cr = cairo_create(mask);
        cairo_paint(cr);
        cairo_destroy(cr);
    }
    return mask;
}

/* Give a blend node a mask in place of any that it has, or NULL for none. */
static void set_mask(Node *node, cairo_surface_t *mask)
{
    g_clear_pointer(&node->mask, cairo_surface_destroy);
    g_clear_pointer(&node->mask_text, g_free);
    node->mask = mask;
}

static void free_step(gpointer data)
{
    Step *step = data;
    g_clear_pointer(&step->mask, cairo_surface_destroy);
    g_free(step);
}

/* Keep a node's mask as it is, which may be not at all, among those that can be put
 * back, the oldest of which goes if there is no more room. The mask is the caller's to
 * give away. */
static void keep_step(Viewer *v, GPtrArray *steps, Node *node, cairo_surface_t *mask)
{
    Step *step = g_new0(Step, 1);
    gint64 room = STEPS_ROOM / ((gint64)v->img_w * v->img_h);
    step->node = node;
    step->mask = mask;
    g_ptr_array_add(steps, step);
    while (steps->len > CLAMP(room, STEPS_MIN, STEPS_MAX))
        g_ptr_array_remove_index(steps, 0);
}

/* Forget the changes to a node's mask that could be taken back or made again, or those
 * to every node's if none is named. */
static void forget_steps(Viewer *v, Node *node)
{
    for (int redo = 0; redo < 2; redo++) {
        GPtrArray *steps = redo ? v->redone : v->steps;
        for (guint i = steps->len; i-- > 0;)
            if (!node || ((Step *)g_ptr_array_index(steps, i))->node == node)
                g_ptr_array_remove_index(steps, i);
    }
}

/* Take back the last change to a mask that there is among some, by putting the node's
 * mask back as it was kept, and keep the mask that this takes the place of among some
 * others, so that the change can be made again from there. With the two the other way
 * round, that is what it does. FALSE if there is no change to take back. */
static gboolean take_back(Viewer *v, GPtrArray *from, GPtrArray *to)
{
    if (!from->len)
        return FALSE;
    Step *step = g_ptr_array_steal_index(from, from->len - 1);
    Node *node = step->node;
    cairo_surface_t *mask = g_steal_pointer(&step->mask);
    g_free(step);
    keep_step(v, to, node, g_steal_pointer(&node->mask));
    set_mask(node, mask);
    node_changed(v, node);
    update_mask_commands(v);
    return TRUE;
}

/* Bring the brush to the pointer, painting the mask all the way there from where the
 * stroke had got to, or just where it is if the stroke begins here. The brush is round,
 * and adds the blend to what is under it or else takes it away. */
static void paint_to(Viewer *v, gboolean begins)
{
    Node *node = v->drag_node;
    double s = view_scale(v);
    double x = (v->ptr_x - drawn_origin(v, v->ox)) / s;
    double y = (v->ptr_y - drawn_origin(v, v->oy)) / s;
    if (begins) {
        v->brush_x = x;
        v->brush_y = y;
    } else if (x == v->brush_x && y == v->brush_y) {
        return; /* going over the same spot again would only harden the brush's edge */
    }
    cairo_t *cr = cairo_create(node->mask);
    cairo_set_operator(cr, v->erasing ? CAIRO_OPERATOR_DEST_OUT : CAIRO_OPERATOR_OVER);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, brush_across(v) / s);
    cairo_move_to(cr, v->brush_x, v->brush_y);
    cairo_line_to(cr, x, y);
    cairo_stroke(cr);
    cairo_destroy(cr);
    v->brush_x = x;
    v->brush_y = y;
    g_clear_pointer(&node->mask_text, g_free);
    outdate(v, node);
    update_shown(v);
}

/* Start a stroke of the brush at the pointer, on the mask of the node that is being
 * painted. A node with no mask has the blend everywhere, so taking some away starts from
 * that, but a stroke that adds some starts from nowhere: it is there to say where the
 * blend goes, which it could not while the blend was everywhere already. The mask as it
 * was is kept, for the stroke to be taken back, and a change that was taken back before
 * can no longer be made again. */
static void start_stroke(Viewer *v, gboolean erasing)
{
    Node *node = v->masking;
    cairo_surface_t *before = NULL;
    if (node->mask) {
        before = new_mask(v->img_w, v->img_h, FALSE);
        if (!before)
            return;
        cairo_t *cr = cairo_create(before);
        cairo_set_source_surface(cr, node->mask, 0, 0);
        cairo_paint(cr);
        cairo_destroy(cr);
    } else {
        cairo_surface_t *mask = new_mask(v->img_w, v->img_h, erasing);
        if (!mask)
            return;
        set_mask(node, mask);
    }
    keep_step(v, v->steps, node, before);
    g_ptr_array_set_size(v->redone, 0);
    v->drag = DRAG_PAINT;
    v->drag_node = node;
    v->erasing = erasing;
    paint_to(v, TRUE);
    graph_changed(v);
}

/* Put the slider that is held where the pointer is along it. */
static void slide(Viewer *v)
{
    double x, y;
    int least, most;
    int *value = slider_value(v->drag_node, v->drag_slider, &least, &most);
    node_corner(v, v->drag_node, &x, &y);
    double along = CLAMP(v->ptr_x - x - SLIDER_X, 0, SLIDER_W);
    int slid = least + (int)round(along * (most - least) / SLIDER_W);
    if (slid != *value) {
        *value = slid;
        node_changed(v, v->drag_node);
    }
}

/* Take the slider that the arrow keys nudge so many steps up, or down if that is less
 * than none, as far as it goes: a step is as much as sliding it by a pixel. */
static void nudge(Viewer *v, int steps)
{
    int least, most;
    int *value = slider_value(v->keyed, v->keyed_slider, &least, &most);
    int nudged = CLAMP(*value + steps * (most - least) / SLIDER_W, least, most);
    if (nudged != *value) {
        *value = nudged;
        node_changed(v, v->keyed);
    }
}

/* Start typing a blend node's strength. The digits it has are there to be typed over. */
static void start_typing(Viewer *v, Node *node)
{
    v->typing = node;
    g_snprintf(v->typed, sizeof v->typed, "%d", node->strength);
    v->typed_over = TRUE;
    gtk_widget_queue_draw(v->area);
}

/* Stop typing a strength, and either give the node what was typed, which is no more than
 * 100, or leave it as it was. With no digits typed it is left as it was too. */
static void stop_typing(Viewer *v, gboolean keep)
{
    if (!v->typing)
        return;
    int strength = MIN((int)g_ascii_strtoll(v->typed, NULL, 10), 100);
    Node *node = v->typing;
    v->typing = NULL;
    gtk_widget_queue_draw(v->area);
    if (keep && v->typed[0] && strength != node->strength) {
        node->strength = strength;
        node_changed(v, node);
    }
}

/* A key pressed while a strength is typed: a digit to add, or to start again with if
 * the old ones are still there, Backspace to take one off, Enter to keep what is typed
 * or Escape to give it up. */
static void type_key(Viewer *v, guint key)
{
    size_t typed = v->typed_over ? 0 : strlen(v->typed);
    int digit = key >= GDK_KEY_0 && key <= GDK_KEY_9         ? (int)(key - GDK_KEY_0)
                : key >= GDK_KEY_KP_0 && key <= GDK_KEY_KP_9 ? (int)(key - GDK_KEY_KP_0)
                                                             : -1;
    if (key == GDK_KEY_Escape) {
        stop_typing(v, FALSE);
    } else if (key == GDK_KEY_Return || key == GDK_KEY_KP_Enter || key == GDK_KEY_ISO_Enter) {
        stop_typing(v, TRUE);
    } else if (digit >= 0 || key == GDK_KEY_BackSpace || key == GDK_KEY_Delete ||
               key == GDK_KEY_KP_Delete) {
        /* Delete has nothing after the last digit to take off, only all of the old ones. */
        if (key == GDK_KEY_BackSpace && typed > 0)
            typed--;
        if (digit >= 0 && typed < FIGURES)
            v->typed[typed++] = '0' + digit;
        v->typed[typed] = '\0';
        v->typed_over = FALSE;
        gtk_widget_queue_draw(v->area);
    }
}

/* Keep the moved node under the pointer by the spot it was picked up by. That spot stays
 * on the canvas, so that the node can always be picked up again. */
static void carry_node(Viewer *v)
{
    set_node_corner(v, v->drag_node, CLAMP(v->ptr_x, 0, v->view_w - 1) - v->node_dx,
                    CLAMP(v->ptr_y, 0, v->view_h - 1) - v->node_dy);
    gtk_widget_queue_draw(v->area);
    graph_changed(v);
}

/* What the graph is called: its file, or Untitled while it has none, after a star while
 * it has changes that no file has. */
static char *graph_label(Viewer *v)
{
    char *name = v->graph_path ? g_filename_display_basename(v->graph_path) : g_strdup("Untitled");
    char *label = g_strconcat(v->modified ? "*" : "", name, NULL);
    g_free(name);
    return label;
}

/* The window is named for the graph, once there is one to speak of, the image and the zoom. */
static void update_title(Viewer *v)
{
    char *label = graph_label(v);
    char *title = v->graph_path || v->modified
                      ? g_strdup_printf("%s — %s — %.0f%%", label, v->name, v->zoom * 100)
                      : g_strdup_printf("%s — %.0f%%", v->name, v->zoom * 100);
    gtk_window_set_title(GTK_WINDOW(v->window), title);
    g_free(title);
    g_free(label);
}

static void view_changed(Viewer *v)
{
    int sf = gtk_widget_get_scale_factor(v->area);
    double s = view_scale(v);
    v->ox = clamp_origin(v->ox, v->img_w * s, v->view_w, sf);
    v->oy = clamp_origin(v->oy, v->img_h * s, v->view_h, sf);
    v->zooming = FALSE;
    if (v->drag == DRAG_NODE) {
        carry_node(v);
    } else if (v->drag == DRAG_SLIDER) {
        slide(v); /* the node has moved under the pointer */
    } else if (v->drag == DRAG_PAINT) {
        paint_to(v, FALSE); /* as the image has under the brush */
    } else if (v->drag == DRAG_VIEW) {
        /* Pick the image up from wherever it now is, so that after an edge has stopped it,
         * or the zoom has changed, it follows the pointer again at once. */
        v->grab_x = (v->ptr_x - v->ox) / s;
        v->grab_y = (v->ptr_y - v->oy) / s;
    }
    update_lit(v);
    update_title(v);
    graph_changed(v);
    gtk_widget_queue_draw(v->area);
}

static void centre(Viewer *v, double zoom)
{
    v->zoom = zoom;
    double s = view_scale(v);
    v->ox = (v->view_w - v->img_w * s) / 2;
    v->oy = (v->view_h - v->img_h * s) / 2;
    view_changed(v);
}

static void fit(Viewer *v)
{
    v->fitted = TRUE;
    centre(v, fit_zoom(v));
}

/* Show the view that a graph file holds. The image goes where it was from the canvas's
 * top-left corner, at the zoom it had, so that a canvas of another size than the one it
 * was saved from shows the graph where it was. For the same reason a view that was fitted
 * is fitted to this canvas, and follows its size from now on, only if that is the view it
 * already is; one with no place given has to be. */
static void apply_view(Viewer *v, const View *view)
{
    int sf = gtk_widget_get_scale_factor(v->area);
    if (view->placed) {
        v->zoom = clamp_zoom(v, view->zoom);
        double s = view_scale(v);
        v->ox = view->centred ? v->view_w / 2.0 - view->x * s : -view->x * s;
        v->oy = view->centred ? v->view_h / 2.0 - view->y * s : -view->y * s;
        v->fitted = FALSE;
        view_changed(v);
    }
    double zoom = fit_zoom(v), s = zoom / sf;
    if (view->fit && (!view->placed || (fabs(zoom - v->zoom) < 1e-9 &&
                                        fabs((v->view_w - v->img_w * s) / 2 - v->ox) < 1e-6 &&
                                        fabs((v->view_h - v->img_h * s) / 2 - v->oy) < 1e-6)))
        fit(v);
}

/* Change the zoom while keeping the image point at widget position (x, y) in place. */
static void zoom_about(Viewer *v, double x, double y, double zoom)
{
    double s = view_scale(v);
    /* Successive zooms about one spot keep aiming for the same image point, so it returns
     * to that spot once the edges that pushed it away no longer do. */
    if (!v->zooming || x != v->zoom_x || y != v->zoom_y) {
        v->zoom_x = x;
        v->zoom_y = y;
        v->held_x = (x - v->ox) / s;
        v->held_y = (y - v->oy) / s;
    }
    v->zoom = clamp_zoom(v, zoom);
    /* Scrolling away and back must land on exactly 100% so the image is drawn untouched. */
    if (fabs(v->zoom - 1) < 1e-9)
        v->zoom = 1;
    s = view_scale(v);
    v->ox = x - v->held_x * s;
    v->oy = y - v->held_y * s;
    v->fitted = FALSE;
    view_changed(v);
    v->zooming = TRUE;
}

static void end_drag(Viewer *v)
{
    gboolean painted = v->drag == DRAG_PAINT;
    v->drag_button = 0;
    v->drag = DRAG_NONE;
    v->drag_node = NULL;
    update_lit(v);
    /* Whether the graph is still as its file has it is looked into as a stroke begins
     * and here, as it ends, but not at every step between: that takes the mask as a file
     * holds it, which is too slow to work out as often. */
    if (painted)
        graph_changed(v);
}

static void set_colour(cairo_t *cr, guint32 rgb)
{
    cairo_set_source_rgb(cr, (rgb >> 16) / 255.0, (rgb >> 8 & 0xff) / 255.0, (rgb & 0xff) / 255.0);
}

/* The picture that tells a kind of node from the others, centred on (x, y): the image
 * itself, two overlapping discs for blending, a disc in three colours, or an eye. */
static void draw_icon(Viewer *v, cairo_t *cr, Kind kind, double x, double y)
{
    if (kind == KIND_IMAGE) {
        int w = cairo_image_surface_get_width(v->thumb);
        int h = cairo_image_surface_get_height(v->thumb);
        double l = round(x - w / 2.0), t = round(y - h / 2.0);
        cairo_set_source_surface(cr, v->thumb, l, t);
        cairo_rectangle(cr, l, t, w, h);
        cairo_fill(cr);
        cairo_rectangle(cr, l - 0.5, t - 0.5, w + 1, h + 1);
        set_colour(cr, 0x1c1d20);
        cairo_stroke(cr);
    } else if (kind == KIND_BLEND) {
        cairo_arc(cr, x - 4, y, 7, 0, 2 * G_PI);
        set_colour(cr, 0xe8734a);
        cairo_fill(cr);
        cairo_arc(cr, x + 4, y, 7, 0, 2 * G_PI);
        cairo_set_source_rgba(cr, 0.29, 0.61, 0.91, 0.8);
        cairo_fill(cr);
    } else if (kind == KIND_COLOUR) {
        static const guint32 thirds[3] = { 0xe8734a, 0x4a9be8, 0x6cc070 };
        for (int i = 0; i < 3; i++) {
            double from = -G_PI_2 + i * 2 * G_PI / 3;
            cairo_move_to(cr, x, y);
            cairo_arc(cr, x, y, 8, from, from + 2 * G_PI / 3);
            cairo_close_path(cr);
            set_colour(cr, thirds[i]);
            cairo_fill(cr);
        }
    } else {
        cairo_move_to(cr, x - 11, y);
        cairo_curve_to(cr, x - 5, y - 9, x + 5, y - 9, x + 11, y);
        cairo_curve_to(cr, x + 5, y + 9, x - 5, y + 9, x - 11, y);
        set_colour(cr, 0xececec);
        cairo_fill(cr);
        cairo_arc(cr, x, y, 3.5, 0, 2 * G_PI);
        set_colour(cr, 0x2f6fb5);
        cairo_fill(cr);
    }
}

/* A slider whose track starts at (x, y), with its knob so far along and the track filled
 * in between there and where the knob is when the slider is set to nothing. A ring goes
 * round the knob of the one that the arrow keys nudge. */
static void draw_slider(cairo_t *cr, double x, double y, double along, double nothing,
                        gboolean lit, gboolean keyed)
{
    set_colour(cr, 0x1c1d20);
    cairo_rectangle(cr, x, y - 1, SLIDER_W, 2);
    cairo_fill(cr);
    set_colour(cr, 0xaeb4bf);
    cairo_rectangle(cr, x + MIN(along, nothing), y - 1, fabs(along - nothing), 2);
    cairo_fill(cr);
    cairo_arc(cr, x + along, y, 3.5, 0, 2 * G_PI);
    set_colour(cr, lit ? COLOUR_PICKED : 0xececec);
    cairo_fill_preserve(cr);
    set_colour(cr, 0x1c1d20);
    cairo_stroke(cr);
    if (keyed) {
        cairo_arc(cr, x + along, y, 5.5, 0, 2 * G_PI);
        set_colour(cr, COLOUR_PICKED);
        cairo_stroke(cr);
    }
}

/* A node with its top-left corner at (x, y) in the coordinates of widget: one placed on
 * the canvas, or else the palette's, which shows its kind where a placed blend node shows
 * its mode and the button for the menu of them. One part of it may be lit: lit_port is a
 * dot's number, one of its sliders, FIGURE, MENU or RESET, or BODY for none. If its
 * strength is being typed, it shows the digits typed so far instead. */
static void draw_node(Viewer *v, cairo_t *cr, GtkWidget *widget, const Node *node,
                      gboolean placed, double x, double y, Look look, int lit_port,
                      double alpha)
{
    int keyed = node == v->keyed ? v->keyed_slider : -1;
    static const guint32 outlines[LOOKS] = { 0x7a808a, COLOUR_LIT, COLOUR_PICKED };
    Kind kind = node->kind;
    gboolean typing = node == v->typing, moded = placed && kind == KIND_BLEND;
    double r = NODE_RADIUS, l = x + 0.5, t = y + 0.5, w = NODE_W - 1, h = kinds[kind].height - 1;
    /* A node's name moves up to make room for any sliders underneath. */
    double row = y + (kinds[kind].sliders ? 15 : NODE_H / 2.0);

    cairo_push_group(cr);
    cairo_new_sub_path(cr);
    cairo_arc(cr, l + w - r, t + r, r, -G_PI_2, 0);
    cairo_arc(cr, l + w - r, t + h - r, r, 0, G_PI_2);
    cairo_arc(cr, l + r, t + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, l + r, t + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    set_colour(cr, 0x3a3d44);
    cairo_fill_preserve(cr);
    set_colour(cr, outlines[look]);
    cairo_set_line_width(cr, look == LOOK_PICKED ? PICKED_W : 1);
    cairo_stroke(cr);
    cairo_set_line_width(cr, 1);

    /* The name of a mode takes all the room there is before the button, so it does
     * without the picture. */
    if (!moded)
        draw_icon(v, cr, kind, x + 20, row);
    PangoLayout *label = gtk_widget_create_pango_layout(widget, moded ? modes[node->mode]
                                                                      : kinds[kind].label);
    int label_w, label_h;
    pango_layout_get_pixel_size(label, NULL, &label_h);
    set_colour(cr, 0xececec);
    cairo_move_to(cr, x + (moded ? 10 : 38), row - label_h / 2.0);
    pango_cairo_show_layout(cr, label);

    if (moded) {
        /* The button is an arrowhead pointing down to where the menu opens, in a box
         * when a click would open it and while it is open. */
        gboolean open = node == v->menu;
        double mid = x + BUTTON_X + BUTTON_W / 2.0;
        if (open || lit_port == MENU) {
            cairo_rectangle(cr, x + BUTTON_X + 0.5, y + FIGURE_Y + 0.5, BUTTON_W - 1, FIGURE_H - 1);
            set_colour(cr, 0x1c1d20);
            cairo_fill_preserve(cr);
            set_colour(cr, open ? COLOUR_PICKED : 0x7a808a);
            cairo_stroke(cr);
        }
        cairo_move_to(cr, mid - 4, row - 1.5);
        cairo_line_to(cr, mid + 4, row - 1.5);
        cairo_line_to(cr, mid, row + 3.5);
        cairo_close_path(cr);
        set_colour(cr, open || lit_port == MENU ? COLOUR_LIT : 0xb4b8c0);
        cairo_fill(cr);
    }

    if (kind == KIND_BLEND) {
        /* The strength in figures, at the far end from the name with room for "100%"... */
        int strength = node->strength;
        char *percent = typing ? g_strdup_printf("<small>%s%%</small>", v->typed)
                               : g_strdup_printf("<small>%d%%</small>", strength);
        pango_layout_set_markup(label, percent, -1);
        g_free(percent);
        pango_layout_get_pixel_size(label, &label_w, &label_h);
        double fx = x + NODE_W - 9 - label_w, fy = row - label_h / 2.0;
        /* A box round them shows where a click starts typing, and that typing has begun. */
        if (typing || lit_port == FIGURE) {
            cairo_rectangle(cr, x + FIGURE_X + 0.5, y + FIGURE_Y + 0.5, FIGURE_W - 1, FIGURE_H - 1);
            set_colour(cr, 0x1c1d20);
            cairo_fill_preserve(cr);
            set_colour(cr, typing ? COLOUR_PICKED : 0x7a808a);
            cairo_stroke(cr);
        }
        if (typing) {
            /* The old digits are marked as what typing replaces. New ones end at a caret. */
            PangoRectangle caret;
            pango_layout_get_cursor_pos(label, strlen(v->typed), &caret, NULL);
            double end = fx + round((double)caret.x / PANGO_SCALE);
            set_colour(cr, v->typed_over ? 0x2f6fb5 : COLOUR_LIT);
            cairo_rectangle(cr, v->typed_over ? fx : end, fy + 1, v->typed_over ? end - fx : 1,
                            label_h - 2);
            cairo_fill(cr);
        }
        set_colour(cr, typing || lit_port == FIGURE ? COLOUR_LIT : 0xb4b8c0);
        cairo_move_to(cr, fx, fy);
        pango_cairo_show_layout(cr, label);

        /* ...and as a knob along the track, the part behind it filled in. */
        draw_slider(cr, x + SLIDER_X, y + SLIDER_Y, strength * SLIDER_W / 100.0, 0,
                    lit_port == SLIDER, keyed == 0);
    }

    if (kind == KIND_COLOUR) {
        /* The reset, at the far end from the name: faint while there is nothing for it to
         * put back, and in a box when a click would use it. */
        pango_layout_set_markup(label, "<small>Reset</small>", -1);
        pango_layout_get_pixel_size(label, &label_w, &label_h);
        if (lit_port == RESET) {
            cairo_rectangle(cr, x + FIGURE_X + 0.5, y + FIGURE_Y + 0.5, FIGURE_W - 1, FIGURE_H - 1);
            set_colour(cr, 0x1c1d20);
            cairo_fill_preserve(cr);
            set_colour(cr, 0x7a808a);
            cairo_stroke(cr);
        }
        set_colour(cr, lit_port == RESET ? COLOUR_LIT : is_set(node) ? 0xb4b8c0 : 0x6b7079);
        cairo_move_to(cr, x + FIGURE_X + (FIGURE_W - label_w) / 2.0, row - label_h / 2.0);
        pango_cairo_show_layout(cr, label);
    }

    for (int i = 0; kind == KIND_COLOUR && i < SETTINGS; i++) {
        /* Each setting is named above its slider, with how far up or down it is set at
         * the other end. The knob is in the middle of the track for not at all. */
        int set = node->setting[i];
        double track = y + slider_y(kind, i);
        gboolean lit = lit_port == SLIDER - i;
        char *text = g_strdup_printf("<small>%s</small>", settings[i]);
        pango_layout_set_markup(label, text, -1);
        g_free(text);
        pango_layout_get_pixel_size(label, NULL, &label_h);
        set_colour(cr, 0xb4b8c0);
        cairo_move_to(cr, x + SLIDER_X, track - 11 - label_h / 2.0);
        pango_cairo_show_layout(cr, label);
        const char *sign = set > 0 ? "+" : set < 0 ? "\u2212" : "";
        text = g_strdup_printf("<small>%s%d</small>", sign, abs(set));
        pango_layout_set_markup(label, text, -1);
        g_free(text);
        pango_layout_get_pixel_size(label, &label_w, &label_h);
        set_colour(cr, lit ? COLOUR_LIT : 0xb4b8c0);
        cairo_move_to(cr, x + SLIDER_X + SLIDER_W - label_w, track - 11 - label_h / 2.0);
        pango_cairo_show_layout(cr, label);
        draw_slider(cr, x + SLIDER_X, track, (set + SETTING_MAX) * SLIDER_W / (2.0 * SETTING_MAX),
                    SLIDER_W / 2.0, lit, keyed == i);
    }
    g_object_unref(label);

    for (int port = 0; port <= NODE_INPUTS; port++) {
        double px, py;
        if (!has_port(kind, port))
            continue;
        port_offset(kind, port, &px, &py);
        cairo_new_path(cr);
        cairo_arc(cr, x + px, y + py, PORT_R - 0.5, 0, 2 * G_PI);
        set_colour(cr, port == lit_port ? COLOUR_PICKED : 0xaeb4bf);
        cairo_fill_preserve(cr);
        set_colour(cr, 0x1c1d20);
        cairo_stroke(cr);
    }

    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, alpha);
}

/* One of the palette's nodes, with its top-left corner at (x, y) in the coordinates of
 * widget. */
static void draw_item(Viewer *v, cairo_t *cr, GtkWidget *widget, Kind kind, double x,
                      double y, Look look, double alpha)
{
    Node item = { .kind = kind, .strength = STRENGTH };
    draw_node(v, cr, widget, &item, FALSE, x, y, look, BODY, alpha);
}

/* The node being dragged out of the palette, which the palette and the canvas each draw
 * their part of. It is solid where letting go leaves it and faint where that puts it back. */
static void draw_placing(cairo_t *cr, GtkWidget *widget, Viewer *v)
{
    int dx, dy;
    if (!v->placing || !gtk_widget_translate_coordinates(v->area, widget, 0, 0, &dx, &dy))
        return;
    draw_item(v, cr, widget, v->place_kind, dx + drawn_origin(v, v->place_x),
              dy + drawn_origin(v, v->place_y), v->droppable ? LOOK_LIT : LOOK_PLAIN,
              v->droppable ? 0.85 : 0.45);
}

/* The flags that name the inputs of a blend node on the canvas, whose top-left corner is
 * at (x, y): one above the node for its upper input and one below it for its lower, each
 * on a stem from its dot. The node has no room for them inside.
 *
 * A flag that the canvas's edge would cut off goes where it shows whole instead. One with
 * no room above or below goes beside its dot: left of the node, or right of it when the
 * left has no room either. One that reaches past the side of the canvas slides along the
 * node to stay inside. Either way it leaves the canvas only as the node itself does.
 *
 * A node that has a mask, or whose mask is being painted, says so on a third flag, above
 * its right end, which is lit while the brush is this node's. It is on no dot, so with no
 * room above the node it goes below instead. */
static void draw_flags(Viewer *v, cairo_t *cr, GtkWidget *widget, const Node *node, double x,
                       double y)
{
    gboolean masked = node->mask || node == v->masking;
    for (int port = 0; port < NODE_INPUTS + masked; port++) {
        gboolean mask = port == NODE_INPUTS;
        char *markup = g_strdup_printf("<span size=\"x-small\">%s</span>",
                                       mask ? "Mask" : blend_inputs[port]);
        PangoLayout *name = gtk_widget_create_pango_layout(widget, NULL);
        pango_layout_set_markup(name, markup, -1);
        g_free(markup);
        int name_w, name_h;
        pango_layout_get_pixel_size(name, &name_w, &name_h);
        double px, py, r = 3, w = name_w + 8, left = x - PORT_R;
        double top = port == 1 ? y + NODE_H + FLAG_GAP : y - FLAG_GAP - FLAG_H;
        port_offset(KIND_BLEND, port, &px, &py);

        gboolean beside = !mask && (top < 0 || top + FLAG_H > v->view_h);
        if (mask) {
            if (top < 0)
                top = y + NODE_H + FLAG_GAP;
            left = MAX(MIN(x + NODE_W + PORT_R - w, v->view_w - w), 0);
            left = CLAMP(left, x - PORT_R - w, x + NODE_W + PORT_R - w);
        } else if (beside) {
            left = x - PORT_R - FLAG_GAP - w;
            if (left < 0)
                left = x + NODE_W + PORT_R + FLAG_GAP;
            top = port == 0 ? MIN(MAX(y, 0), y + NODE_H - FLAG_H)
                            : MAX(MIN(y + NODE_H, v->view_h) - FLAG_H, y);
        } else {
            left = MAX(MIN(left, v->view_w - w), 0);
            left = CLAMP(left, x - PORT_R - w, x + NODE_W + PORT_R - w);
        }
        /* The stem only reaches a flag that is in its usual place. */
        if (!mask && !beside && left == x - PORT_R) {
            set_colour(cr, 0x5d626b);
            cairo_rectangle(cr, x + px - 0.5, MIN(top, y + py), 1, fabs(top - y - py));
            cairo_fill(cr);
        }
        cairo_new_sub_path(cr);
        cairo_arc(cr, left + w - r, top + r, r, -G_PI_2, 0);
        cairo_arc(cr, left + w - r, top + FLAG_H - r, r, 0, G_PI_2);
        cairo_arc(cr, left + r, top + FLAG_H - r, r, G_PI_2, G_PI);
        cairo_arc(cr, left + r, top + r, r, G_PI, 3 * G_PI_2);
        cairo_close_path(cr);
        set_colour(cr, 0x1c1d20);
        cairo_fill(cr);
        /* Dimmer than a wire, which may cross them. */
        set_colour(cr, mask && node == v->masking ? COLOUR_PICKED : 0x8b9095);
        cairo_move_to(cr, left + 4, top + (FLAG_H - name_h) / 2.0);
        pango_cairo_show_layout(cr, name);
        g_object_unref(name);
    }
}

/* The open menu: the modes one under another, the node's own ticked and the one under
 * the pointer lit. */
static void draw_menu(Viewer *v, cairo_t *cr, GtkWidget *widget)
{
    double x, y;
    menu_corner(v, &x, &y);
    cairo_rectangle(cr, x + 0.5, y + 0.5, MENU_W - 1, MODES * MENU_ROW - 1);
    set_colour(cr, 0x2b2b2e);
    cairo_fill_preserve(cr);
    set_colour(cr, 0x7a808a);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);
    for (int mode = 0; mode < MODES; mode++) {
        double top = y + mode * MENU_ROW, mid = top + MENU_ROW / 2.0;
        if (mode == v->menu_row) {
            cairo_rectangle(cr, x + 1, top + 1, MENU_W - 2, MENU_ROW - 2);
            set_colour(cr, 0x2f6fb5);
            cairo_fill(cr);
        }
        set_colour(cr, mode == v->menu_row ? COLOUR_LIT : 0xececec);
        if (mode == (int)v->menu->mode) {
            cairo_move_to(cr, x + 7, mid);
            cairo_line_to(cr, x + 10.5, mid + 3.5);
            cairo_line_to(cr, x + 16, mid - 4);
            cairo_set_line_width(cr, 1.5);
            cairo_stroke(cr);
        }
        PangoLayout *name = gtk_widget_create_pango_layout(widget, modes[mode]);
        int name_h;
        pango_layout_get_pixel_size(name, NULL, &name_h);
        cairo_move_to(cr, x + 23, mid - name_h / 2.0);
        pango_cairo_show_layout(cr, name);
        g_object_unref(name);
    }
}

/* Draw the wires in the path with one look: either the dark edges that make them show
 * against the image, or the wires themselves on top of those. */
static void stroke_wires(cairo_t *cr, Look look, gboolean edges)
{
    static const guint32 colours[LOOKS] = { 0xd5d9e0, COLOUR_LIT, COLOUR_PICKED };
    double width = look == LOOK_PLAIN ? WIRE_W : WIRE_W + 1;
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    set_colour(cr, edges ? 0x151517 : colours[look]);
    cairo_set_line_width(cr, edges ? width + 2 : width);
    cairo_stroke(cr);
}

/* Draw the wires between the nodes: the edges of them all first, so that wires from one
 * output part smoothly, and the one under the pointer and the picked one above the rest. */
static void draw_wires(Viewer *v, cairo_t *cr)
{
    for (int pass = 0; pass < 2 * LOOKS; pass++) {
        Look look = pass % LOOKS;
        for (guint i = 0; i < v->nodes->len; i++) {
            Node *node = g_ptr_array_index(v->nodes, i);
            for (int port = 0; port < NODE_INPUTS; port++) {
                Wire wire = { node, port };
                Look its = same_wire(wire, v->picked) ? LOOK_PICKED
                           : same_wire(wire, v->hot)  ? LOOK_LIT
                                                      : LOOK_PLAIN;
                if (node->in[port] && its == look)
                    input_wire_path(v, cr, node, port);
            }
        }
        stroke_wires(cr, look, pass < LOOKS);
    }
}

/* Leave a node of some kind on the canvas, on top, with its top-left corner drawn at (x, y). */
static void add_node(Viewer *v, Kind kind, double x, double y)
{
    Node *node = g_new0(Node, 1);
    node->kind = kind;
    node->strength = STRENGTH;
    set_node_corner(v, node, x, y);
    g_ptr_array_add(v->nodes, node);
    graph_changed(v);
}

/* Put a node on top of the others, which among preview nodes makes it the one that shows. */
static void raise_node(Viewer *v, Node *node)
{
    guint index;
    g_ptr_array_find(v->nodes, node, &index);
    g_ptr_array_steal_index(v->nodes, index);
    g_ptr_array_add(v->nodes, node);
    if (node->kind == KIND_PREVIEW)
        update_shown(v);
    graph_changed(v);
}

static void free_node(gpointer data)
{
    forget_output(data);
    set_mask(data, NULL);
    g_free(data);
}

/* Take a node off the canvas, along with the wires into it and out of it. */
static void remove_node(Viewer *v, Node *node)
{
    gboolean dragged = node == v->drag_node;
    outdate(v, node);
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *other = g_ptr_array_index(v->nodes, i);
        for (int port = 0; port < NODE_INPUTS; port++)
            if (other->in[port] == node)
                other->in[port] = NULL;
    }
    if (v->picked_node == node)
        v->picked_node = NULL;
    if (v->keyed == node)
        v->keyed = NULL;
    if (v->typing == node)
        v->typing = NULL;
    if (v->menu == node)
        v->menu = NULL;
    if (v->masking == node)
        stop_masking(v);
    forget_steps(v, node);
    if (v->lit == node)
        v->lit = NULL;
    if (v->hot.node == node)
        v->hot.node = NULL;
    g_ptr_array_remove(v->nodes, node);
    update_shown(v);
    graph_changed(v);
    /* A node that goes while it is being moved leaves the button with nothing to do. */
    if (dragged)
        end_drag(v);
    else
        update_lit(v);
}

static gboolean on_draw(GtkWidget *area, cairo_t *cr, Viewer *v)
{
    double s = view_scale(v);

    cairo_set_source_rgb(cr, 0.13, 0.13, 0.14);
    cairo_paint(cr);

    /* Show real pixels when magnified, and average them properly when shrunk. */
    cairo_filter_t filter = v->zoom >= 2   ? CAIRO_FILTER_NEAREST
                            : v->zoom >= 1 ? CAIRO_FILTER_BILINEAR
                                           : CAIRO_FILTER_GOOD;
    if (v->mask_view && v->masking) {
        /* In place of the image, the mask that is being painted: white where it lets
         * the blend show, through to black where it does not. A node with no mask yet
         * blends everywhere, which is white all over. */
        cairo_surface_t *mask = v->masking->mask;
        cairo_save(cr);
        cairo_translate(cr, drawn_origin(v, v->ox), drawn_origin(v, v->oy));
        cairo_scale(cr, s, s);
        cairo_rectangle(cr, 0, 0, v->img_w, v->img_h);
        cairo_set_source_rgb(cr, mask ? 0 : 1, mask ? 0 : 1, mask ? 0 : 1);
        cairo_fill_preserve(cr);
        cairo_clip(cr);
        if (mask) {
            cairo_pattern_t *pattern = cairo_pattern_create_for_surface(mask);
            cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
            cairo_pattern_set_filter(pattern, filter);
            cairo_set_source_rgb(cr, 1, 1, 1);
            cairo_mask(cr, pattern);
            cairo_pattern_destroy(pattern);
        }
        cairo_restore(cr);
    } else if (v->shown) {
        cairo_save(cr);
        cairo_translate(cr, drawn_origin(v, v->ox), drawn_origin(v, v->oy));
        cairo_scale(cr, s, s);
        cairo_set_source_surface(cr, v->shown, 0, 0);
        cairo_pattern_t *pattern = cairo_get_source(cr);
        cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
        cairo_pattern_set_filter(pattern, filter);
        cairo_rectangle(cr, 0, 0, v->img_w, v->img_h);
        cairo_fill(cr);
        cairo_restore(cr);
    }

    /* The flags on blend nodes' inputs go underneath everything else, since they reach
     * outside their nodes to where wires and other nodes may be. */
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *node = g_ptr_array_index(v->nodes, i);
        double x, y;
        node_corner(v, node, &x, &y);
        if (node->kind == KIND_BLEND)
            draw_flags(v, cr, area, node, x, y);
    }
    /* Wires run from dot to dot wherever the nodes now are, underneath all the nodes. */
    draw_wires(v, cr);
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *node = g_ptr_array_index(v->nodes, i);
        int lit_port = node == v->lit ? v->lit_port : BODY;
        double x, y;
        if (v->drag == DRAG_WIRE && node == v->drag_node)
            lit_port = OUTPUT;
        node_corner(v, node, &x, &y);
        Look look = node == v->picked_node                    ? LOOK_PICKED
                    : node == v->lit && v->lit_port == BODY ? LOOK_LIT
                                                            : LOOK_PLAIN;
        draw_node(v, cr, area, node, TRUE, x, y, look, lit_port, 1);
    }
    /* The wire being pulled out ends at the pointer, or in the input it would go into. It
     * passes over the nodes, but not over the dots at its ends. */
    if (v->drag == DRAG_WIRE) {
        double x0, y0, x1 = v->ptr_x, y1 = v->ptr_y, x, top = y1, bottom = y1, top0;
        port_centre(v, v->drag_node, OUTPUT, &x0, &y0);
        node_corner(v, v->drag_node, &x, &top0);
        cairo_save(cr);
        cairo_rectangle(cr, 0, 0, v->view_w, v->view_h);
        cairo_new_sub_path(cr);
        cairo_arc(cr, x0, y0, PORT_R, 0, 2 * G_PI);
        if (v->lit) {
            port_centre(v, v->lit, v->lit_port, &x1, &y1);
            node_corner(v, v->lit, &x, &top);
            bottom = top + kinds[v->lit->kind].height;
            cairo_new_sub_path(cr);
            cairo_arc(cr, x1, y1, PORT_R, 0, 2 * G_PI);
        }
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_clip(cr);
        for (int edges = 1; edges >= 0; edges--) {
            wire_path(cr, x0, y0, top0, top0 + kinds[v->drag_node->kind].height, x1, y1, top,
                      bottom);
            stroke_wires(cr, LOOK_PLAIN, edges);
        }
        cairo_restore(cr);
    }
    /* The brush is a ring round the pointer wherever a press would paint with it, and
     * for as long as it does: light, with a dark edge either side to show against any
     * image. */
    gboolean brush = v->drag == DRAG_PAINT ||
                     (v->masking && !v->drag_button && !v->lit && v->menu_row < 0);
    /* While its size is slid in the palette, where the pointer is, it shows in the
     * middle of the canvas instead. */
    if (v->brush_sliding || (brush && v->ptr_inside && !v->placing)) {
        double x = v->brush_sliding ? v->view_w / 2.0 : v->ptr_x;
        double y = v->brush_sliding ? v->view_h / 2.0 : v->ptr_y;
        cairo_arc(cr, x, y, brush_across(v) / 2, 0, 2 * G_PI);
        set_colour(cr, 0x151517);
        cairo_set_line_width(cr, 3);
        cairo_stroke_preserve(cr);
        set_colour(cr, COLOUR_LIT);
        cairo_set_line_width(cr, 1);
        cairo_stroke(cr);
    }
    draw_placing(cr, area, v);
    if (v->menu)
        draw_menu(v, cr, area);
    return TRUE;
}

static void on_size_allocate(GtkWidget *area, GtkAllocation *alloc, Viewer *v)
{
    int old_w = v->view_w, old_h = v->view_h;
    v->view_w = alloc->width;
    v->view_h = alloc->height;
    if (old_w == 0 && (v->opening.placed || v->opening.fit)) {
        apply_view(v, &v->opening); /* opening view: what a graph opened with the image had */
    } else if (v->fitted) {
        fit(v);
    } else if (old_w == 0) {
        centre(v, 1); /* opening view: actual size */
    } else {
        /* Keep whatever is at the centre of the window at the centre. */
        v->ox += (v->view_w - old_w) / 2.0;
        v->oy += (v->view_h - old_h) / 2.0;
        view_changed(v);
    }
}

static void on_scale_factor_changed(GtkWidget *area, GParamSpec *pspec, Viewer *v)
{
    if (v->fitted)
        fit(v);
    else
        view_changed(v);
}

static gboolean on_button_press(GtkWidget *area, GdkEventButton *e, Viewer *v)
{
    if (e->button != GDK_BUTTON_PRIMARY && e->button != GDK_BUTTON_MIDDLE)
        return FALSE;

    if (e->type == GDK_2BUTTON_PRESS && e->button == GDK_BUTTON_PRIMARY) {
        /* GDK only compares where and when the two presses happened. Starting a second
         * drag from the same spot straight after the first is not a double-click, and
         * neither is a second press that landed on a node or a wire. */
        if (!v->moved_before && v->drag == DRAG_VIEW) {
            end_drag(v);
            fit(v);
        }
        return TRUE;
    }
    if (e->type != GDK_BUTTON_PRESS || v->drag_button)
        return TRUE;

    /* The second press of a double-click on a mode is meant for the menu that the first
     * one shut, and not for whatever was underneath it. */
    gint within, apart;
    g_object_get(gtk_widget_get_settings(area), "gtk-double-click-time", &within,
                 "gtk-double-click-distance", &apart, NULL);
    gboolean again = v->mode_picked && e->time - v->mode_time <= (guint32)within &&
                     hypot(e->x - v->mode_x, e->y - v->mode_y) <= apart;
    v->mode_picked = FALSE;
    if (again)
        return TRUE;

    stop_typing(v, TRUE); /* a press anywhere keeps the strength that was being typed */
    v->ptr_x = v->press_x = e->x;
    v->ptr_y = v->press_y = e->y;

    /* A press anywhere shuts the open menu too. With the left button on one of its modes,
     * it gives the node that mode and does nothing more. */
    Node *menu = v->menu;
    int mode = e->button == GDK_BUTTON_PRIMARY ? menu_at(v, e->x, e->y) : -1;
    v->menu = NULL;
    if (mode >= 0) {
        if (mode != (int)menu->mode) {
            menu->mode = mode;
            node_changed(v, menu);
        }
        v->mode_picked = TRUE;
        v->mode_time = e->time;
        v->mode_x = e->x;
        v->mode_y = e->y;
        gtk_widget_queue_draw(area);
        update_lit(v);
        return TRUE;
    }

    v->moved_before = v->moved;
    v->moved = FALSE;
    double s = view_scale(v);
    v->drag_button = e->button;
    v->drag = DRAG_VIEW;
    v->grab_x = (e->x - v->ox) / s;
    v->grab_y = (e->y - v->oy) / s;

    /* The left button on a node's output dot pulls a wire out of it. Anywhere else on a
     * node it picks that node, and slides its slider or else moves it, held by the spot
     * that was pressed. On a wire it picks that wire. Whatever was picked before no longer
     * is. Let go again without a drag, a press on a node's strength starts typing it, one
     * on the button for its menu opens that, unless it was open, and one on its reset
     * puts its settings back to nothing.
     *
     * While a mask is painted, the left button anywhere off the nodes is a stroke of the
     * brush instead, which takes the blend away if Shift is held, and picks nothing. On
     * another blend node, it makes that the node whose mask is painted. */
    int part;
    Node *node = e->button == GDK_BUTTON_PRIMARY ? node_at(v, e->x, e->y, &part) : NULL;
    gboolean paints = e->button == GDK_BUTTON_PRIMARY && v->masking && !node;
    if (e->button == GDK_BUTTON_PRIMARY && !paints) {
        v->picked = node ? (Wire){ NULL, 0 } : wire_at(v, e->x, e->y);
        v->picked_node = node && part != OUTPUT ? node : NULL;
        v->keyed = NULL;
        if (v->picked.node)
            v->drag = DRAG_PICK;
    }
    if (paints) {
        start_stroke(v, (e->state & GDK_SHIFT_MASK) != 0);
    } else if (node && part == OUTPUT) {
        v->drag = DRAG_WIRE;
        v->drag_node = node;
    } else if (node) {
        double x, y;
        node_corner(v, node, &x, &y);
        raise_node(v, node);
        if (v->masking && node->kind == KIND_BLEND)
            v->masking = node;
        v->drag = DRAG_NODE;
        v->drag_node = node;
        v->from_x = node->x;
        v->from_y = node->y;
        v->node_dx = e->x - x;
        v->node_dy = e->y - y;
        v->press_part = part;
        v->menu_shut = menu == node;
        if (slider_of(part) >= 0) {
            int least, most;
            v->drag = DRAG_SLIDER;
            v->drag_slider = v->keyed_slider = slider_of(part);
            v->keyed = node;
            v->from_value = *slider_value(node, v->drag_slider, &least, &most);
            slide(v);
        }
    }
    gtk_widget_queue_draw(area);
    update_lit(v);
    return TRUE;
}

static void pointer_moved(Viewer *v, double x, double y)
{
    v->ptr_x = x;
    v->ptr_y = y;
    if (v->masking)
        gtk_widget_queue_draw(v->area); /* the brush is drawn where the pointer is */
    if (!v->drag_button) {
        update_lit(v);
        return;
    }
    if (hypot(x - v->press_x, y - v->press_y) > CLICK_SLOP)
        v->moved = TRUE;
    if (v->drag == DRAG_PAINT) {
        paint_to(v, FALSE);
        return;
    }
    if (v->drag == DRAG_NODE) {
        carry_node(v);
        return;
    }
    if (v->drag == DRAG_SLIDER) {
        slide(v);
        return;
    }
    if (v->drag == DRAG_WIRE) {
        update_lit(v);
        gtk_widget_queue_draw(v->area);
        return;
    }
    if (v->drag == DRAG_PICK)
        return;
    double s = view_scale(v);
    v->ox = x - v->grab_x * s;
    v->oy = y - v->grab_y * s;
    v->fitted = FALSE;
    view_changed(v);
}

static gboolean on_motion(GtkWidget *area, GdkEventMotion *e, Viewer *v)
{
    pointer_moved(v, e->x, e->y);
    return TRUE;
}

static gboolean on_crossing(GtkWidget *area, GdkEventCrossing *e, Viewer *v)
{
    v->ptr_inside = e->type == GDK_ENTER_NOTIFY;
    /* GDK holds back the motion that crossed the canvas's edge until the next event
     * arrives, so the crossing itself has to count as one. */
    pointer_moved(v, e->x, e->y);
    return FALSE;
}

static gboolean on_button_release(GtkWidget *area, GdkEventButton *e, Viewer *v)
{
    if (e->button == v->drag_button) {
        pointer_moved(v, e->x, e->y);
        /* Let go on an input, the wire stays in it, in place of any that was there. */
        if (v->drag == DRAG_WIRE && v->lit) {
            v->lit->in[v->lit_port] = v->drag_node;
            node_changed(v, v->lit);
        }
        if (v->drag == DRAG_NODE && v->press_part == FIGURE && !v->moved)
            start_typing(v, v->drag_node);
        if (v->drag == DRAG_NODE && v->press_part == MENU && !v->moved && !v->menu_shut)
            v->menu = v->drag_node;
        if (v->drag == DRAG_NODE && v->press_part == RESET && !v->moved) {
            memset(v->drag_node->setting, 0, sizeof v->drag_node->setting);
            node_changed(v, v->drag_node);
        }
        gtk_widget_queue_draw(area);
        end_drag(v);
    }
    return TRUE;
}

static gboolean on_grab_broken(GtkWidget *area, GdkEventGrabBroken *e, Viewer *v)
{
    end_drag(v);
    return FALSE;
}

static gboolean on_scroll(GtkWidget *area, GdkEventScroll *e, Viewer *v)
{
    double notches;
    switch (e->direction) {
    case GDK_SCROLL_UP:
        notches = 1;
        break;
    case GDK_SCROLL_DOWN:
        notches = -1;
        break;
    case GDK_SCROLL_SMOOTH:
        notches = -e->delta_y;
        break;
    default:
        return FALSE;
    }
    if (notches != 0)
        zoom_about(v, e->x, e->y, v->zoom * pow(ZOOM_STEP, notches));
    return TRUE;
}

/* Where the palette shows its node of some kind: one below another. */
static double item_y(int kind)
{
    double y = ITEM_Y;
    for (int above = 0; above < kind; above++)
        y += kinds[above].height + ITEM_GAP;
    return y;
}

/* The kind of the palette's node at (x, y), or -1. */
static int item_at(double x, double y)
{
    for (int kind = 0; kind < KINDS; kind++)
        if (in_node(kind, x - ITEM_X, y - item_y(kind)))
            return kind;
    return -1;
}

/* How far down the palette the button for one of its commands is: they are one below
 * another, under the nodes, with those for a mask a little apart from the graph's. */
static double command_y(int command)
{
    return item_y(KINDS) + COMMAND_Y + command * (COMMAND_H + COMMAND_GAP) +
           (command >= COMMAND_PAINT ? MASK_Y : 0);
}

/* Whether there is anything for one of the palette's commands to do. Save needs something
 * to save, and Export no image to be on its way to a file already. Paint needs a blend node to be picked, for its mask to be painted, or one to
 * be painted already, which it then stops. Show needs a mask to be painted, that being
 * the one the canvas shows, and Remove needs the node to have a mask. */
static gboolean command_able(Viewer *v, int command)
{
    Node *node = mask_node(v);
    return command == COMMAND_SAVE     ? v->savable
           : command == COMMAND_EXPORT ? !v->exporting
           : command == COMMAND_PAINT  ? node != NULL
           : command == COMMAND_SHOW   ? v->masking != NULL
           : command == COMMAND_REMOVE ? node && node->mask
                                       : TRUE;
}

/* The command whose button the palette has at (x, y), or -1. One with nothing to do has
 * no button to press. */
static int command_at(Viewer *v, double x, double y)
{
    for (int command = 0; command < COMMANDS; command++)
        if (x >= ITEM_X && x < ITEM_X + NODE_W && y >= command_y(command) &&
            y < command_y(command) + COMMAND_H)
            return command_able(v, command) ? command : -1;
    return -1;
}

/* How far down the palette the track of the slider for the brush's size is: under the
 * buttons for a mask. */
static double brush_y(void)
{
    return command_y(COMMANDS - 1) + COMMAND_H + BRUSH_Y;
}

/* Whether that slider is at (x, y) in the palette. */
static gboolean on_brush(double x, double y)
{
    return x >= ITEM_X + SLIDER_X - 0.5 && x <= ITEM_X + SLIDER_X + SLIDER_W + 0.5 &&
           fabs(y - brush_y()) <= BRUSH_REACH;
}

/* Give the brush the size that the slider has at x in the palette: its sizes are spread
 * evenly along it, from the smallest. */
static void slide_brush(Viewer *v, double x)
{
    double along = CLAMP(x - ITEM_X - SLIDER_X, 0, SLIDER_W);
    set_brush(v, round(along * (G_N_ELEMENTS(brushes) - 1) / SLIDER_W));
}

/* The palette's nodes show an open hand, which closes for as long as a node is carried,
 * its buttons a pointing hand, and its slider arrows to either side. */
static void palette_changed(Viewer *v)
{
    GdkWindow *win = gtk_widget_get_window(v->palette);
    GdkCursor *cursor = v->placing                                            ? v->fist
                        : v->brush_sliding                                    ? v->slide
                        : v->item_hover >= 0                                  ? v->hand
                        : v->command_hover >= 0 || v->command_pressed >= 0 ? v->point
                        : v->brush_hover                                      ? v->slide
                                                                              : NULL;
    if (win && cursor != v->palette_cursor) {
        gdk_window_set_cursor(win, cursor);
        v->palette_cursor = cursor;
    }
    gtk_widget_queue_draw(v->palette);
}

/* Carry the node to the pointer, which is at (x, y) in the palette's coordinates. */
static void place_at(Viewer *v, double x, double y)
{
    int dx, dy;
    gtk_widget_translate_coordinates(v->palette, v->area, 0, 0, &dx, &dy);
    x += dx;
    y += dy;
    v->place_x = x - v->place_dx;
    v->place_y = y - v->place_dy;
    v->droppable = x >= 0 && x < v->view_w && y >= 0 && y < v->view_h;
    palette_changed(v);
    gtk_widget_queue_draw(v->area);
}

static void end_placing(Viewer *v)
{
    if (!v->placing)
        return;
    v->placing = FALSE;
    palette_changed(v);
    gtk_widget_queue_draw(v->area);
}

/* What a graph file calls one of the inputs of a node of some kind. */
static const char *input_name(Kind kind, int port)
{
    static const char *const names[NODE_INPUTS] = { "base", "layer" };
    return kinds[kind].inputs > 1 ? names[port] : "input";
}

/* The point of the image that is at the canvas's top-left corner. */
static void view_corner(Viewer *v, double *x, double *y)
{
    double s = view_scale(v);
    *x = -v->ox / s;
    *y = -v->oy / s;
}

/* The view in a few words, for the caller to free, which are the same for views that show
 * the same: fitted, whatever zoom that takes, or else its zoom and the point of the image
 * at the canvas's top-left corner, each to the nearest millionth. */
static char *view_text(Viewer *v)
{
    double x, y;
    view_corner(v, &x, &y);
    if (v->fitted)
        return g_strdup("fit");
    return g_strdup_printf("%" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %" G_GINT64_FORMAT,
                           (gint64)round(v->zoom * 1e6), (gint64)round(x * 1e6),
                           (gint64)round(y * 1e6));
}

/* Add a number to a text as JSON has it and a reader would write it: a whole number in
 * full, and any other in as few figures as say exactly what it is. */
static void put_number(GString *text, double number)
{
    char figures[G_ASCII_DTOSTR_BUF_SIZE];
    if (number == floor(number) && fabs(number) < 1e15) {
        g_string_append_printf(text, "%" G_GINT64_FORMAT, (gint64)number);
        return;
    }
    for (int digits = 1; digits <= 17; digits++) {
        char format[8];
        g_snprintf(format, sizeof format, "%%.%dg", digits);
        g_ascii_formatd(figures, sizeof figures, format, number);
        if (g_ascii_strtod(figures, NULL) == number)
            break;
    }
    g_string_append(text, figures);
}

static cairo_status_t write_png(void *closure, const unsigned char *data, unsigned int length)
{
    g_byte_array_append(closure, data, length);
    return CAIRO_STATUS_SUCCESS;
}

/* The mask of a blend node that has one as a graph file holds it, which is the node's to
 * keep: a PNG image as large as the mask, white where the node blends through to black
 * where it does not, in base64. It is worked out once for as long as the mask stays as
 * it is. */
static const char *mask_text(Node *node)
{
    if (!node->mask_text) {
        GByteArray *png = g_byte_array_new();
        cairo_surface_write_to_png_stream(node->mask, write_png, png);
        node->mask_text = g_base64_encode(png->data, png->len);
        g_byte_array_unref(png);
    }
    return node->mask_text;
}

/* A PNG image that is being read, and how much of it has been. */
typedef struct {
    const guchar *data;
    gsize length, at;
} Reading;

static cairo_status_t read_png(void *closure, unsigned char *data, unsigned int length)
{
    Reading *reading = closure;
    if (length > reading->length - reading->at)
        return CAIRO_STATUS_READ_ERROR;
    memcpy(data, reading->data + reading->at, length);
    reading->at += length;
    return CAIRO_STATUS_SUCCESS;
}

/* The mask that a graph file holds as a PNG image in base64, for an image of some size,
 * or NULL if that is not what it holds. The lighter the PNG is at a place the more of the
 * blend that place gets, and where it lets through what is behind it the place gets none.
 * One of another size than the image is stretched over it, since a graph can be opened
 * with another image than it was saved with. */
static cairo_surface_t *read_mask(const char *text, int w, int h)
{
    gsize length;
    guchar *png = g_base64_decode(text, &length);
    Reading reading = { png, length, 0 };
    cairo_surface_t *given = cairo_image_surface_create_from_png_stream(read_png, &reading);
    cairo_surface_t *light = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_surface_t *mask = new_mask(w, h, FALSE);
    g_free(png);
    if (mask && cairo_surface_status(given) == CAIRO_STATUS_SUCCESS &&
        cairo_surface_status(light) == CAIRO_STATUS_SUCCESS) {
        cairo_t *cr = cairo_create(light);
        cairo_scale(cr, (double)w / cairo_image_surface_get_width(given),
                    (double)h / cairo_image_surface_get_height(given));
        cairo_set_source_surface(cr, given, 0, 0);
        cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(light);
        cairo_surface_flush(mask);
        const guchar *lights = cairo_image_surface_get_data(light);
        guchar *masks = cairo_image_surface_get_data(mask);
        gsize light_stride = cairo_image_surface_get_stride(light);
        gsize mask_stride = cairo_image_surface_get_stride(mask);
        for (int y = 0; y < h; y++) {
            const guint32 *from = (const guint32 *)(lights + y * light_stride);
            guchar *to = masks + y * mask_stride;
            for (int x = 0; x < w; x++)
                to[x] = from[x] >> 8 & 0xff; /* its green, which says most of how light it is */
        }
        cairo_surface_mark_dirty(mask);
    } else {
        g_clear_pointer(&mask, cairo_surface_destroy);
    }
    cairo_surface_destroy(given);
    cairo_surface_destroy(light);
    return mask;
}

/* The graph as a file holds it, for the caller to free, which is JSON laid out for
 * reading: a line for each node, from the bottom one up. A node has an id, which is its
 * number counting from 1, its kind, where its centre is on the image and what it is set
 * to, and names the node that is wired into each of its inputs by that node's id. A blend
 * node's mask comes last on its line, being the one thing there that is not for reading.
 * The view goes in as well if it is asked for, by its zoom and the image point at the
 * canvas's top-left corner: nodes keep their size at every zoom, so it takes the same view
 * to show them laid out as they were. */
static char *graph_text(Viewer *v, gboolean with_view)
{
    GString *text = g_string_new(NULL);
    g_string_append_printf(text, "{\n  \"version\": %d,\n", GRAPH_VERSION);
    if (with_view) {
        double x, y;
        view_corner(v, &x, &y);
        g_string_append_printf(text, "  \"view\": { \"fit\": %s, \"zoom\": ",
                               v->fitted ? "true" : "false");
        put_number(text, v->zoom);
        g_string_append(text, ", \"left\": ");
        put_number(text, x);
        g_string_append(text, ", \"top\": ");
        put_number(text, y);
        g_string_append(text, " },\n");
    }
    g_string_append(text, "  \"nodes\": [");
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *node = g_ptr_array_index(v->nodes, i);
        g_string_append_printf(text, "%s\n    { \"id\": %u, \"kind\": \"%s\", \"x\": ",
                               i ? "," : "", i + 1, kinds[node->kind].name);
        put_number(text, node->x);
        g_string_append(text, ", \"y\": ");
        put_number(text, node->y);
        if (node->kind == KIND_BLEND)
            g_string_append_printf(text, ", \"mode\": \"%s\", \"strength\": %d",
                                   mode_names[node->mode], node->strength);
        for (int j = 0; node->kind == KIND_COLOUR && j < SETTINGS; j++)
            g_string_append_printf(text, ", \"%s\": %d", setting_names[j], node->setting[j]);
        for (int port = 0; port < kinds[node->kind].inputs; port++) {
            guint from;
            const char *input = input_name(node->kind, port);
            if (node->in[port] && g_ptr_array_find(v->nodes, node->in[port], &from))
                g_string_append_printf(text, ", \"%s\": %u", input, from + 1);
        }
        if (node->mask)
            g_string_append_printf(text, ", \"mask\": \"%s\"", mask_text(node));
        g_string_append(text, " }");
    }
    g_string_append(text, v->nodes->len ? "\n  ]\n}\n" : "]\n}\n");
    return g_string_free(text, FALSE);
}

/* For after a change to anything that a graph file holds. Whether the graph is still as
 * it was last saved or opened shows in its name. Whether the view is too does not, and
 * nothing asks about it, but Save is there to save either. */
static void graph_changed(Viewer *v)
{
    char *text = graph_text(v, FALSE), *view = view_text(v);
    gboolean modified = strcmp(text, v->saved) != 0;
    if (!v->saved_view && v->view_w)
        v->saved_view = g_strdup(view);
    gboolean viewed = v->graph_path && v->saved_view && strcmp(view, v->saved_view) != 0;
    g_free(text);
    g_free(view);
    if (modified != v->modified || (modified || viewed) != v->savable) {
        v->modified = modified;
        v->savable = modified || viewed;
        update_title(v);
        palette_changed(v);
    }
}

/* The file that keeps, from one run to the next, which folder a graph was last opened
 * from or saved to. Its name is the caller's to free. */
static char *folder_file(void)
{
    return g_build_filename(g_get_user_state_dir(), "node-compositor", "graph-folder", NULL);
}

/* Take a folder to be the one that a graph was last opened from or saved to, which is
 * where the next one is looked for. If it cannot be kept for the next run, that run does
 * without. */
static void remember_folder(Viewer *v, const char *folder)
{
    if (!g_strcmp0(folder, v->folder))
        return;
    g_free(v->folder);
    v->folder = g_strdup(folder);
    char *file = folder_file(), *within = g_path_get_dirname(file);
    if (g_mkdir_with_parents(within, 0700) == 0)
        g_file_set_contents(file, folder, -1, NULL);
    g_free(within);
    g_free(file);
}

/* The graph is now what a file holds: the one it was saved to or opened from. The view is
 * what the file holds as well if it was saved to it, and if it was opened from it will
 * be once the canvas shows that one. */
static void graph_kept(Viewer *v, const char *path, gboolean saved)
{
    char *kept = g_canonicalize_filename(path, NULL), *folder = g_path_get_dirname(kept);
    remember_folder(v, folder);
    g_free(folder);
    g_free(v->graph_path);
    v->graph_path = kept;
    g_free(v->saved);
    v->saved = graph_text(v, FALSE);
    g_free(v->saved_view);
    v->saved_view = saved ? view_text(v) : NULL;
    v->modified = v->savable = FALSE;
    update_title(v);
    palette_changed(v);
}

/* A value in a JSON text. */
typedef struct {
    enum { JSON_NULL, JSON_BOOLEAN, JSON_NUMBER, JSON_STRING, JSON_ARRAY, JSON_OBJECT } type;
    char *name;        /* what the value is called, if it is a member of an object */
    double number;     /* what a number is, or whether a boolean is true */
    char *string;      /* what a string says */
    GPtrArray *values; /* what an array holds, or the members of an object, in order */
} Json;

static void json_free(gpointer data)
{
    Json *json = data;
    if (!json)
        return;
    g_free(json->name);
    g_free(json->string);
    g_clear_pointer(&json->values, g_ptr_array_unref);
    g_free(json);
}

static void json_space(const char **at)
{
    while (**at == ' ' || **at == '\t' || **at == '\n' || **at == '\r')
        ++*at;
}

/* Read the four figures of a \u in a JSON string, which *at then follows. */
static gboolean json_code(const char **at, gunichar *code)
{
    *code = 0;
    for (int i = 0; i < 4; i++, ++*at) {
        if (!g_ascii_isxdigit(**at))
            return FALSE;
        *code = *code * 16 + g_ascii_xdigit_value(**at);
    }
    return TRUE;
}

/* What the JSON string that opens at *at says, for the caller to free, which *at then
 * follows. NULL if it is not one, or says what a C string cannot. */
static char *json_string(const char **at)
{
    static const char escapes[] = "\"\"\\\\//b\bf\fn\nr\rt\t"; /* each before what it stands for */
    GString *string = g_string_new(NULL);
    const char *p = *at + 1;
    gboolean sound = TRUE;
    while (sound && (guchar)*p >= ' ' && *p != '"') {
        if (*p != '\\') {
            g_string_append_c(string, *p++);
            continue;
        }
        const char *escape = p[1] ? strchr(escapes, p[1]) : NULL;
        gunichar code = 0, low = 0;
        p += p[1] ? 2 : 1;
        if (escape && (escape - escapes) % 2 == 0) {
            g_string_append_c(string, escape[1]);
        } else if (p[-1] == 'u' && json_code(&p, &code)) {
            /* A character past the first 65536 comes as two halves, one after the other. */
            gboolean half = code >= 0xd800 && code < 0xdc00 && p[0] == '\\' && p[1] == 'u';
            if (half && (p += 2, json_code(&p, &low)) && low >= 0xdc00 && low < 0xe000)
                code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
            sound = code && (code < 0xd800 || code >= 0xe000);
            if (sound)
                g_string_append_unichar(string, code);
        } else {
            sound = FALSE;
        }
    }
    sound = sound && *p == '"';
    *at = p + sound;
    return g_string_free(string, !sound);
}

/* The value that a JSON text has at *at, which *at then follows, or NULL if it has none
 * there, when *at is as far as the text is sound. The caller frees it. Values go inside
 * one another no further than a depth that is more than any graph file needs. */
static Json *json_value(const char **at, int depth)
{
    Json *json = g_new0(Json, 1);
    gboolean sound = FALSE;
    const char *p = *at;
    json_space(&p);
    if ((*p == '{' || *p == '[') && depth < 16) {
        gboolean object = *p++ == '{';
        char shut = object ? '}' : ']';
        json->type = object ? JSON_OBJECT : JSON_ARRAY;
        json->values = g_ptr_array_new_with_free_func(json_free);
        json_space(&p);
        if (*p == shut) {
            p++;
            sound = TRUE;
        }
        while (!sound) {
            char *name = NULL;
            json_space(&p);
            if (object && (*p != '"' || !(name = json_string(&p))))
                break;
            json_space(&p);
            if (object && *p++ != ':') {
                p--;
                g_free(name);
                break;
            }
            Json *value = json_value(&p, depth + 1);
            if (!value) {
                g_free(name);
                break;
            }
            value->name = name;
            g_ptr_array_add(json->values, value);
            json_space(&p);
            if (*p == shut)
                sound = TRUE;
            else if (*p != ',')
                break;
            p++;
        }
    } else if (*p == '"') {
        json->type = JSON_STRING;
        json->string = json_string(&p);
        sound = json->string != NULL;
    } else if (g_str_has_prefix(p, "true") || g_str_has_prefix(p, "false")) {
        json->type = JSON_BOOLEAN;
        json->number = *p == 't';
        p += *p == 't' ? 4 : 5;
        sound = TRUE;
    } else if (g_str_has_prefix(p, "null")) {
        p += 4;
        sound = TRUE;
    } else {
        /* A number: a whole part with no needless noughts, then perhaps a fraction, then
         * perhaps a power of ten. */
        const char *from = p;
        p += *p == '-';
        sound = g_ascii_isdigit(*p);
        if (*p == '0')
            p++;
        else
            while (g_ascii_isdigit(*p))
                p++;
        if (sound && *p == '.') {
            sound = g_ascii_isdigit(*++p);
            while (g_ascii_isdigit(*p))
                p++;
        }
        if (sound && (*p == 'e' || *p == 'E')) {
            p += p[1] == '+' || p[1] == '-' ? 2 : 1;
            sound = g_ascii_isdigit(*p);
            while (g_ascii_isdigit(*p))
                p++;
        }
        char *figures = g_strndup(from, p - from);
        json->type = JSON_NUMBER;
        json->number = g_ascii_strtod(figures, NULL);
        g_free(figures);
    }
    *at = p;
    if (!sound)
        g_clear_pointer(&json, json_free);
    return json;
}

/* The member of a JSON object that goes by a name, or NULL if it has none, or is no
 * object. */
static const Json *json_member(const Json *object, const char *name)
{
    for (guint i = 0; object && object->type == JSON_OBJECT && i < object->values->len; i++) {
        const Json *member = g_ptr_array_index(object->values, i);
        if (!strcmp(member->name, name))
            return member;
    }
    return NULL;
}

/* The JSON value that a text of some length is, for the caller to free, or NULL if it is
 * not one and nothing more. */
static Json *json_parse(const char *text, gsize length, GError **error)
{
    const char *at = text;
    Json *json = g_utf8_validate(text, length, NULL) ? json_value(&at, 0) : NULL;
    if (json)
        json_space(&at);
    if (json && at == text + length)
        return json;
    int line = 1;
    for (const char *p = text; p < at; p++)
        line += *p == '\n';
    g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                "It is not JSON, as a graph file is: see line %d.", line);
    json_free(json);
    return NULL;
}

/* Read the whole number that a graph file gives one of the things about a node, if it
 * gives one, which leaves the number as it was if not. FALSE if what it gives is not a
 * whole number from the least to the most there can be. */
static gboolean read_integer(const Json *given, const char *label, const char *key, int least,
                             int most, int *value, GError **error)
{
    const Json *found = json_member(given, key);
    if (!found)
        return TRUE;
    if (found->type != JSON_NUMBER || found->number != floor(found->number) ||
        found->number < least || found->number > most) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Its %s has a %s that is not a whole number from %d to %d.", label, key,
                    least, most);
        return FALSE;
    }
    *value = found->number;
    return TRUE;
}

/* Read all of a node but its wires from what a graph file has for it, for an image of
 * some size. A blend node that is given no mode or strength, or a colour node no setting,
 * has those of a new one, and a blend node that is given no mask has none. FALSE if the
 * file does not say what the node is or where, or says anything that a node cannot be. */
static gboolean read_node(const Json *given, const char *label, int w, int h, Node *node,
                          GError **error)
{
    const Json *mask = json_member(given, "mask");
    const Json *kind = json_member(given, "kind"), *mode = json_member(given, "mode");
    const Json *x = json_member(given, "x"), *y = json_member(given, "y");
    int known = 0, moded = 0;
    while (known < KINDS &&
           (!kind || kind->type != JSON_STRING || strcmp(kind->string, kinds[known].name)))
        known++;
    while (known == KIND_BLEND && mode && moded < MODES &&
           (mode->type != JSON_STRING || strcmp(mode->string, mode_names[moded])))
        moded++;
    gboolean placed = x && y && x->type == JSON_NUMBER && y->type == JSON_NUMBER &&
                      isfinite(x->number) && isfinite(y->number);

    const char *lack = known == KINDS ? "kind" : moded == MODES ? "mode" : !placed ? "place" : NULL;
    if (lack) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "Its %s has no %s that the viewer knows.", label, lack);
        return FALSE;
    }
    node->kind = known;
    node->mode = moded;
    node->x = x->number;
    node->y = y->number;
    node->strength = STRENGTH;
    if (known == KIND_BLEND &&
        !read_integer(given, label, "strength", 0, 100, &node->strength, error))
        return FALSE;
    if (known == KIND_BLEND && mask) {
        node->mask = mask->type == JSON_STRING ? read_mask(mask->string, w, h) : NULL;
        if (!node->mask) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Its %s has a mask that is not a PNG image in base64.", label);
            return FALSE;
        }
    }
    for (int i = 0; known == KIND_COLOUR && i < SETTINGS; i++)
        if (!read_integer(given, label, setting_names[i], -SETTING_MAX, SETTING_MAX,
                          &node->setting[i], error))
            return FALSE;
    return TRUE;
}

/* The nodes that a graph file holds, wired together, for an image of some size, or NULL
 * if it does not hold a graph that the canvas could have: one whose nodes each have an id
 * of their own, and whose wires each go from a node with an output into an input of
 * another, and never round in a circle. */
static GPtrArray *read_graph(const Json *file, int w, int h, GError **error)
{
    const Json *version = json_member(file, "version"), *list = json_member(file, "nodes");
    if (!version || version->type != JSON_NUMBER || version->number < 1 ||
        version->number != floor(version->number) || !list || list->type != JSON_ARRAY) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "It is not a graph that the viewer saved.");
        return NULL;
    }
    if (version->number > GRAPH_VERSION) {
        g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                    "It was saved by a newer version of the viewer.");
        return NULL;
    }

    guint count = list->values->len;
    GPtrArray *nodes = g_ptr_array_new_with_free_func(free_node);
    int *ids = g_new0(int, count);
    char label[32];
    gboolean sound = TRUE;
    for (guint i = 0; sound && i < count; i++) {
        const Json *given = g_ptr_array_index(list->values, i);
        Node *node = g_new0(Node, 1);
        g_ptr_array_add(nodes, node);
        gboolean own = read_integer(given, "", "id", 1, G_MAXINT, &ids[i], NULL) && ids[i];
        for (guint j = 0; own && j < i; j++)
            own = ids[j] != ids[i];
        if (!own) {
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Number %u in its list of nodes has no id of its own, which is a "
                        "whole number from 1 up.", i + 1);
            sound = FALSE;
            continue;
        }
        g_snprintf(label, sizeof label, "node %d", ids[i]);
        sound = read_node(given, label, w, h, node, error);
    }
    for (guint i = 0; sound && i < count; i++) {
        const Json *given = g_ptr_array_index(list->values, i);
        Node *node = g_ptr_array_index(nodes, i);
        g_snprintf(label, sizeof label, "node %d", ids[i]);
        for (int port = 0; sound && port < kinds[node->kind].inputs; port++) {
            const char *input = input_name(node->kind, port);
            Node *source = NULL;
            int from = 0;
            sound = read_integer(given, label, input, 1, G_MAXINT, &from, error);
            for (guint j = 0; from && j < count; j++)
                if (ids[j] == from)
                    source = g_ptr_array_index(nodes, j);
            if (!sound || !from)
                continue;
            if (source && kinds[source->kind].output && !feeds(node, source)) {
                node->in[port] = source;
                continue;
            }
            g_set_error(error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA,
                        "Its %s has a wire into its %s from node %d, which is not there or "
                        "cannot feed it.", label, input, from);
            sound = FALSE;
        }
    }
    g_free(ids);
    if (!sound)
        g_clear_pointer(&nodes, g_ptr_array_unref);
    return nodes;
}

/* Show the view that a graph file holds, if it holds one: now, or when the canvas opens
 * if it has yet to. Its place is the image point at the canvas's top-left corner, or in
 * a file from before that, the one at its centre. */
static void read_view(Viewer *v, const Json *file)
{
    const Json *given = json_member(file, "view"), *fit = json_member(given, "fit");
    const Json *zoom = json_member(given, "zoom");
    const Json *x = json_member(given, "left"), *y = json_member(given, "top");
    View view = { .fit = fit && fit->type == JSON_BOOLEAN && fit->number, .centred = !x && !y };
    if (view.centred) {
        x = json_member(given, "x");
        y = json_member(given, "y");
    }
    view.placed = zoom && x && y && zoom->type == JSON_NUMBER && x->type == JSON_NUMBER &&
                  y->type == JSON_NUMBER && isfinite(zoom->number) && zoom->number > 0 &&
                  isfinite(x->number) && isfinite(y->number);
    if (view.placed) {
        view.zoom = zoom->number;
        view.x = x->number;
        view.y = y->number;
    }
    if (!view.placed && !view.fit)
        return;
    if (v->view_w)
        apply_view(v, &view);
    else
        v->opening = view;
}

/* Put the graph that a file holds on the canvas in place of the one that is there, with
 * nothing picked. FALSE if the file cannot be read or does not hold one, which leaves the
 * canvas as it is. Nothing may be under way that has a node in hand. */
static gboolean open_graph(Viewer *v, const char *path, GError **error)
{
    char *text = NULL;
    gsize length;
    Json *file = NULL;
    GPtrArray *nodes = NULL;
    if (g_file_get_contents(path, &text, &length, error))
        file = json_parse(text, length, error);
    if (file)
        nodes = read_graph(file, v->img_w, v->img_h, error);
    if (nodes) {
        v->picked = v->hot = (Wire){ NULL, 0 };
        v->picked_node = v->keyed = v->typing = v->menu = v->lit = NULL;
        stop_masking(v);
        forget_steps(v, NULL);
        g_ptr_array_unref(v->nodes);
        v->nodes = nodes;
        graph_kept(v, path, FALSE);
        update_shown(v);
        read_view(v, file);
        graph_changed(v);
        update_lit(v);
    }
    json_free(file);
    g_free(text);
    return nodes != NULL;
}

/* Show a box of buttons over the window until one of them is pressed, and say which. */
static int answer(GtkWidget *dialog)
{
    int response = gtk_dialog_run(GTK_DIALOG(dialog));
    gtk_widget_destroy(dialog);
    return response;
}

/* Tell the user that a file could not be opened, or saved to, and why not. */
static void report(Viewer *v, gboolean saving, const char *path, const GError *error)
{
    char *name = g_filename_display_basename(path);
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(v->window), GTK_DIALOG_MODAL, GTK_MESSAGE_ERROR, GTK_BUTTONS_CLOSE,
        saving ? "Could not save \u201c%s\u201d" : "Could not open \u201c%s\u201d", name);
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog), "%s", error->message);
    g_free(name);
    answer(dialog);
}

/* The name that an image is exported by until it has been by another: the graph's, with
 * an image's ending in place of its own, or failing a graph file one that says so. It is
 * the caller's to free. */
static char *export_name(Viewer *v)
{
    char *name = v->graph_path ? g_filename_display_basename(v->graph_path) : g_strdup("untitled");
    char *ending = strrchr(name, '.');
    if (ending && ending != name)
        *ending = '\0';
    char *ended = g_strconcat(name, IMAGE_SUFFIX, NULL);
    g_free(name);
    return ended;
}

/* Ask which file to open a graph from, to save it to, or to export an image to. The
 * answer is the caller's to free, and NULL for none. A name to save to that is given no
 * ending gets a graph file's, so that it shows among the graphs there are to open, and one
 * to export to gets a PNG image's unless it ends in that already, a PNG image being what
 * the file will hold. A file of any name can be opened: the ending only says which files
 * to show first. */
static char *choose_file(Viewer *v, Choice choice)
{
    gboolean saving = choice != CHOOSE_OPEN, exporting = choice == CHOOSE_EXPORT;
    const char *suffix = exporting ? IMAGE_SUFFIX : GRAPH_SUFFIX;
    const char *kept = exporting ? v->exported : v->graph_path;
    GtkFileChooserNative *native = gtk_file_chooser_native_new(
        exporting ? "Export Image" : saving ? "Save Graph" : "Open Graph", GTK_WINDOW(v->window),
        saving ? GTK_FILE_CHOOSER_ACTION_SAVE : GTK_FILE_CHOOSER_ACTION_OPEN,
        exporting ? "_Export" : saving ? "_Save" : "_Open", "_Cancel");
    GtkFileChooser *chooser = GTK_FILE_CHOOSER(native);
    GtkFileFilter *wanted = gtk_file_filter_new(), *all = gtk_file_filter_new();
    gtk_file_filter_set_name(wanted, exporting ? "PNG images" : "Graphs");
    gtk_file_filter_add_pattern(wanted, exporting ? "*" IMAGE_SUFFIX : "*" GRAPH_SUFFIX);
    gtk_file_chooser_add_filter(chooser, wanted);
    gtk_file_filter_set_name(all, "All files");
    gtk_file_filter_add_pattern(all, "*");
    gtk_file_chooser_add_filter(chooser, all);
    gtk_file_chooser_set_do_overwrite_confirmation(chooser, TRUE);
    /* A graph is saved by the name it has, if it has one. One with none is saved, and one
     * to open is looked for, where a graph was last opened or saved, if that folder is
     * still there. An image is exported there too, by the name that the last one was, and
     * where the last one was only for want of such a folder. */
    gboolean there = v->folder && g_file_test(v->folder, G_FILE_TEST_IS_DIR);
    if (kept && saving && !(exporting && there)) {
        gtk_file_chooser_set_filename(chooser, kept);
    } else {
        if (there)
            gtk_file_chooser_set_current_folder(chooser, v->folder);
        char *offered = !saving     ? NULL
                        : !exporting ? g_strdup("untitled" GRAPH_SUFFIX)
                        : kept       ? g_filename_display_basename(kept)
                                     : export_name(v);
        if (offered)
            gtk_file_chooser_set_current_name(chooser, offered);
        g_free(offered);
    }

    char *path = NULL;
    if (gtk_native_dialog_run(GTK_NATIVE_DIALOG(native)) == GTK_RESPONSE_ACCEPT)
        path = gtk_file_chooser_get_filename(chooser);
    g_object_unref(native);

    char *name = path ? g_path_get_basename(path) : NULL;
    gsize length = name ? strlen(name) : 0, ending = strlen(suffix);
    gboolean ended = exporting ? length >= ending &&
                                     !g_ascii_strcasecmp(name + length - ending, suffix)
                               : name && strchr(name, '.');
    if (saving && name && !ended) {
        /* The chooser asked about replacing a file of the name it was given, and not of
         * this one. */
        char *whole = g_strconcat(path, suffix, NULL);
        g_free(path);
        path = whole;
        if (g_file_test(path, G_FILE_TEST_EXISTS)) {
            GtkWidget *dialog = gtk_message_dialog_new(
                GTK_WINDOW(v->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
                "A file named \u201c%s%s\u201d already exists. Do you want to replace it?", name,
                suffix);
            gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Cancel", GTK_RESPONSE_CANCEL, "_Replace",
                                   GTK_RESPONSE_ACCEPT, NULL);
            if (answer(dialog) != GTK_RESPONSE_ACCEPT)
                g_clear_pointer(&path, g_free);
        }
    }
    g_free(name);
    return path;
}

/* Save the graph to its file, or to one that the user is asked for if it has none or
 * another is wanted. FALSE if it is not saved, of which the user knows. */
static gboolean save_graph(Viewer *v, gboolean elsewhere)
{
    char *path = elsewhere || !v->graph_path ? choose_file(v, CHOOSE_SAVE)
                                             : g_strdup(v->graph_path);
    if (!path)
        return FALSE;
    char *text = graph_text(v, TRUE);
    GError *error = NULL;
    /* The file is whole at every moment: the old one until the new one is all there. */
    gboolean saved = g_file_set_contents(path, text, -1, &error);
    if (saved) {
        graph_kept(v, path, TRUE);
    } else {
        report(v, TRUE, path, error);
        g_error_free(error);
    }
    g_free(text);
    g_free(path);
    return saved;
}

/* Whether the graph can go, to make way for another or as the window closes: it has no
 * changes that would be lost, or the user says either to save them, and they are, or to
 * let them go. */
static gboolean may_discard(Viewer *v, gboolean closing)
{
    if (!v->modified)
        return TRUE;
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(v->window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE,
        closing ? "Save changes to the graph before closing?"
                : "Save changes to the graph before opening another?");
    gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(dialog),
                                             "Changes that are not saved will be lost.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Discard", GTK_RESPONSE_REJECT, "_Cancel",
                           GTK_RESPONSE_CANCEL, "_Save", GTK_RESPONSE_ACCEPT, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_ACCEPT);
    int response = answer(dialog);
    if (response == GTK_RESPONSE_ACCEPT)
        return save_graph(v, FALSE);
    return response == GTK_RESPONSE_REJECT;
}

/* Leave nothing under way, as a press somewhere else would: a strength that was being
 * typed is kept, the open menu shuts, a node that was being carried out of the palette
 * goes back, and whatever a held button was moving stays where it has got to. */
static void settle(Viewer *v)
{
    stop_typing(v, TRUE);
    v->menu = NULL;
    v->command_pressed = -1;
    v->brush_sliding = FALSE;
    end_placing(v);
    if (v->drag_button)
        end_drag(v);
    gtk_widget_queue_draw(v->area);
}

/* Take the next part of the PNG image that an image is exported as, unless it has been
 * stopped, which ends it there. */
static cairo_status_t write_export_png(void *closure, const unsigned char *data,
                                       unsigned int length)
{
    Export *export = closure;
    if (g_atomic_int_get(&export->stopped))
        return CAIRO_STATUS_WRITE_ERROR;
    g_byte_array_append(export->png, data, length);
    return CAIRO_STATUS_SUCCESS;
}

/* Turn the image that is being exported into a PNG image, and write that to its file.
 * Stopped before it has all of that image, it writes nothing. */
static void write_export(Export *export)
{
    export->png = g_byte_array_new();
    cairo_status_t status = cairo_surface_write_to_png_stream(export->image, write_export_png,
                                                              export);
    if (g_atomic_int_get(&export->stopped))
        return;
    if (status != CAIRO_STATUS_SUCCESS)
        g_set_error_literal(&export->error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            cairo_status_to_string(status));
    else /* The file is whole at every moment, as a graph's is. */
        g_file_set_contents(export->path, (const char *)export->png->data, export->png->len,
                            &export->error);
}

static void free_export(Export *export)
{
    g_clear_error(&export->error);
    g_clear_pointer(&export->png, g_byte_array_unref);
    cairo_surface_destroy(export->image);
    g_free(export->path);
    g_free(export);
}

/* The palette's button for exporting shows that an image is being exported, by a bar
 * that this keeps moving. */
static gboolean on_export_tick(gpointer data)
{
    Viewer *v = data;
    gtk_widget_queue_draw_area(v->palette, ITEM_X, command_y(COMMAND_EXPORT), NODE_W, COMMAND_H);
    return G_SOURCE_CONTINUE;
}

/* The image has been exported, or could not be, of which the user is told. Either way
 * the palette's button for it is a button again. If the user is being asked whether to
 * close the window all the same, there is nothing left to ask: it closes now that the
 * image is exported, or stays to say that it could not be. */
static gboolean export_done(gpointer data)
{
    Viewer *v = data;
    if (!v->window)
        return G_SOURCE_REMOVE; /* it is for the viewer to see to, on its way out */
    Export *export = g_steal_pointer(&v->exporting);
    if (export->thread)
        g_thread_join(export->thread);
    g_source_remove(v->export_tick);
    v->export_tick = 0;
    palette_changed(v);
    if (v->leaving) {
        gtk_dialog_response(GTK_DIALOG(v->leaving),
                            export->error ? GTK_RESPONSE_CANCEL : GTK_RESPONSE_ACCEPT);
        gtk_widget_hide(v->leaving);
    }
    if (export->error) {
        settle(v);
        report(v, TRUE, export->path, export->error);
    } else {
        g_free(v->exported);
        v->exported = g_canonicalize_filename(export->path, NULL);
    }
    free_export(export);
    return G_SOURCE_REMOVE;
}

/* What the thread that exports an image does: writes it, and has the window told once
 * that is done. */
static gpointer export_thread(gpointer data)
{
    Viewer *v = data;
    write_export(v->exporting);
    g_idle_add(export_done, v);
    return NULL;
}

/* Export what the graph makes of the image to a PNG file that the user is asked for. The
 * file holds all of it, a pixel for each of the image's, however much of the image the
 * canvas has room for and at whatever zoom it shows it, and nothing of the nodes and
 * wires that lie over it there. Nothing shows through the file: where the graph lets the
 * canvas show through, the file has white behind it instead, for it to look the same on
 * whatever it is put, and so is white all over if the graph makes nothing of the image.
 *
 * A large image takes a while to turn into a PNG image, which is left to a thread of its
 * own. The file gets the image as the graph makes it now, whatever becomes of the graph
 * in the meantime, and until it has it there is no exporting another. */
static void export_image(Viewer *v)
{
    char *path = choose_file(v, CHOOSE_EXPORT);
    if (!path)
        return;
    Export *export = g_new0(Export, 1);
    export->path = path;
    export->image = cairo_image_surface_create(CAIRO_FORMAT_RGB24, v->img_w, v->img_h);
    cairo_t *cr = cairo_create(export->image);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_paint(cr);
    if (v->shown) {
        cairo_set_source_surface(cr, v->shown, 0, 0);
        cairo_paint(cr);
    }
    cairo_status_t status = cairo_status(cr);
    cairo_destroy(cr);

    v->exporting = export;
    v->export_tick = g_timeout_add(EXPORT_TICK, on_export_tick, v);
    palette_changed(v);
    if (status == CAIRO_STATUS_SUCCESS)
        export->thread = g_thread_try_new("export", export_thread, v, NULL);
    else
        g_set_error_literal(&export->error, G_FILE_ERROR, G_FILE_ERROR_FAILED,
                            cairo_status_to_string(status));
    /* With no thread to leave it to, it is done here and now. */
    if (!export->thread) {
        if (!export->error)
            write_export(export);
        export_done(v);
    }
}

/* Do what one of the palette's buttons is for, which a key does as well for all but the
 * last: open a graph from a file in place of this one, save this one to its file if there
 * is anything to save, or save it to another file; export what it makes of the image to
 * a PNG file; start painting the mask of the picked blend node, or stop painting one;
 * have the canvas show the mask that is painted in place of the image, or the image
 * again; or take away the mask of the node that is painted or picked, which leaves it
 * blending everywhere. */
static void run_command(Viewer *v, Command command)
{
    Node *node = mask_node(v);
    /* Showing a mask or not is no reason to end the stroke that is painting it. */
    if (command == COMMAND_SHOW) {
        v->mask_view = !v->mask_view;
        gtk_widget_queue_draw(v->area);
        update_mask_commands(v);
        return;
    }
    settle(v);
    if (command == COMMAND_PAINT) {
        if (v->masking)
            stop_masking(v);
        else
            v->masking = node;
        gtk_widget_queue_draw(v->area);
        update_lit(v);
    } else if (command == COMMAND_REMOVE && node && node->mask) {
        /* The mask is kept, for this to be taken back as a stroke is. */
        keep_step(v, v->steps, node, g_steal_pointer(&node->mask));
        g_ptr_array_set_size(v->redone, 0);
        set_mask(node, NULL);
        node_changed(v, node);
        update_mask_commands(v);
    } else if (command == COMMAND_SAVE && v->savable) {
        save_graph(v, FALSE);
    } else if (command == COMMAND_SAVE_AS) {
        save_graph(v, TRUE);
    } else if (command == COMMAND_EXPORT && !v->exporting) {
        export_image(v);
    } else if (command == COMMAND_OPEN && may_discard(v, FALSE)) {
        char *path = choose_file(v, CHOOSE_OPEN);
        GError *error = NULL;
        if (path && !open_graph(v, path, &error)) {
            report(v, FALSE, path, error);
            g_error_free(error);
        }
        g_free(path);
    }
}

/* Whether the window can close although an image is being exported, which stops that
 * short of its file: none is, or the user says to stop it. If it is exported before the
 * user has said, the window can close as well. */
static gboolean may_stop_export(Viewer *v)
{
    if (!v->exporting)
        return TRUE;
    char *name = g_filename_display_basename(v->exporting->path);
    GtkWidget *dialog = gtk_message_dialog_new(
        GTK_WINDOW(v->window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_NONE,
        "Stop exporting \u201c%s\u201d and close?", name);
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(dialog),
        "The image is still being exported. Closing now stops that, and the file is not "
        "written.");
    gtk_dialog_add_buttons(GTK_DIALOG(dialog), "_Stop and Close", GTK_RESPONSE_ACCEPT,
                           "_Keep Exporting", GTK_RESPONSE_CANCEL, NULL);
    gtk_dialog_set_default_response(GTK_DIALOG(dialog), GTK_RESPONSE_CANCEL);
    g_free(name);
    v->leaving = dialog;
    int response = answer(dialog);
    v->leaving = NULL;
    return response == GTK_RESPONSE_ACCEPT;
}

/* The window closes once the user has been asked about anything that would be lost by
 * it: changes to the graph that no file has, and then an image that is on its way to
 * one. */
static gboolean on_delete(GtkWidget *window, GdkEvent *e, Viewer *v)
{
    settle(v);
    return !may_discard(v, TRUE) || !may_stop_export(v);
}

/* The window has gone, and the palette with it, so there is nowhere left to show that an
 * image is being exported. If one is, the user has said to stop it. */
static void on_destroy(GtkWidget *window, Viewer *v)
{
    if (v->export_tick)
        g_source_remove(v->export_tick);
    v->export_tick = 0;
    v->window = NULL;
    gtk_main_quit();
}

/* The button for one of the palette's commands: lit under the pointer, dark while it is
 * pressed, and faint while there is nothing for it to do. Paint is picked out for as long
 * as a mask is being painted, and Show for as long as the canvas shows that mask. Export
 * is for as long as an image is being exported, when it says so, over a bar that goes to
 * and fro along it to show that it is still at it. */
static void draw_command(Viewer *v, cairo_t *cr, GtkWidget *widget, int command)
{
    gboolean able = command_able(v, command);
    gboolean busy = command == COMMAND_EXPORT && v->exporting;
    gboolean on = busy || (v->masking && (command == COMMAND_PAINT ||
                                          (command == COMMAND_SHOW && v->mask_view)));
    gboolean pressed = !busy && command == v->command_pressed && command == v->command_hover;
    gboolean lit = pressed || (!busy && command == v->command_hover && v->command_pressed < 0);
    double r = NODE_RADIUS, l = ITEM_X + 0.5, t = command_y(command) + 0.5;
    double w = NODE_W - 1, h = COMMAND_H - 1;

    cairo_new_sub_path(cr);
    cairo_arc(cr, l + w - r, t + r, r, -G_PI_2, 0);
    cairo_arc(cr, l + w - r, t + h - r, r, 0, G_PI_2);
    cairo_arc(cr, l + r, t + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, l + r, t + r, r, G_PI, 3 * G_PI_2);
    cairo_close_path(cr);
    set_colour(cr, pressed || on ? 0x1c1d20 : 0x3a3d44);
    cairo_fill_preserve(cr);
    set_colour(cr, lit ? COLOUR_LIT : on ? COLOUR_PICKED : able ? 0x7a808a : 0x4a4d54);
    cairo_set_line_width(cr, 1);
    cairo_stroke(cr);

    PangoLayout *label = gtk_widget_create_pango_layout(
        widget, busy ? "Exporting\u2026" : commands[command]);
    int label_w, label_h;
    pango_layout_get_pixel_size(label, &label_w, &label_h);
    set_colour(cr, on ? COLOUR_PICKED : able ? 0xececec : 0x6b7079);
    cairo_move_to(cr, ITEM_X + (NODE_W - label_w) / 2.0,
                  command_y(command) + (COMMAND_H - label_h) / 2.0);
    pango_cairo_show_layout(cr, label);
    g_object_unref(label);
    if (busy) {
        /* Where the bar is goes by the time, there and back between the button's corners. */
        double room = NODE_W - 2 * NODE_RADIUS - EXPORT_BAR;
        double turn = fmod(g_get_monotonic_time() / 1000.0, 2 * EXPORT_SWEEP) / EXPORT_SWEEP;
        cairo_rectangle(cr, ITEM_X + NODE_RADIUS + round(room * (turn < 1 ? turn : 2 - turn)),
                        command_y(command) + COMMAND_H - 4, EXPORT_BAR, 2);
        cairo_fill(cr);
    }
}

static gboolean on_palette_draw(GtkWidget *palette, cairo_t *cr, Viewer *v)
{
    int h = gtk_widget_get_allocated_height(palette);

    set_colour(cr, 0x2b2b2e);
    cairo_paint(cr);
    set_colour(cr, 0x151517);
    cairo_rectangle(cr, PALETTE_W - 1, 0, 1, h);
    cairo_fill(cr);

    PangoLayout *title = gtk_widget_create_pango_layout(palette, "Nodes");
    set_colour(cr, 0x9a9da3);
    cairo_move_to(cr, ITEM_X, 14);
    pango_cairo_show_layout(cr, title);
    g_object_unref(title);

    /* The node under the pointer is lit, or the one being carried and no other. */
    int lit = v->placing ? (int)v->place_kind : v->item_hover;
    for (int kind = 0; kind < KINDS; kind++)
        draw_item(v, cr, palette, kind, ITEM_X, item_y(kind),
                  kind == lit ? LOOK_LIT : LOOK_PLAIN, 1);

    /* Under the nodes, the graph: what it is called, shortened to fit, and its commands. */
    title = gtk_widget_create_pango_layout(palette, "Graph");
    set_colour(cr, 0x9a9da3);
    cairo_move_to(cr, ITEM_X, item_y(KINDS) + GRAPH_Y);
    pango_cairo_show_layout(cr, title);
    char *label = graph_label(v);
    char *markup = g_markup_printf_escaped("<small>%s</small>", label);
    pango_layout_set_markup(title, markup, -1);
    pango_layout_set_width(title, NODE_W * PANGO_SCALE);
    pango_layout_set_ellipsize(title, PANGO_ELLIPSIZE_MIDDLE);
    set_colour(cr, 0xb4b8c0);
    cairo_move_to(cr, ITEM_X, item_y(KINDS) + GRAPH_NAME_Y);
    pango_cairo_show_layout(cr, title);
    g_free(markup);
    g_free(label);
    g_object_unref(title);
    /* Under those, what there is to do with the mask of a blend node. */
    title = gtk_widget_create_pango_layout(palette, "Mask");
    set_colour(cr, 0x9a9da3);
    cairo_move_to(cr, ITEM_X, command_y(COMMAND_PAINT) - MASK_TITLE_Y);
    pango_cairo_show_layout(cr, title);
    g_object_unref(title);
    for (int command = 0; command < COMMANDS; command++)
        draw_command(v, cr, palette, command);
    /* Last, a slider for how far across the brush is, named above its track as a colour
     * node's are, with the size in figures at the other end. */
    int label_w, label_h;
    gboolean sliding = v->brush_sliding || (v->brush_hover && !v->placing);
    char *size = g_strdup_printf("<small>%d px</small>", brushes[v->brush]);
    title = gtk_widget_create_pango_layout(palette, NULL);
    pango_layout_set_markup(title, "<small>Brush</small>", -1);
    pango_layout_get_pixel_size(title, NULL, &label_h);
    set_colour(cr, 0xb4b8c0);
    cairo_move_to(cr, ITEM_X + SLIDER_X, brush_y() - 11 - label_h / 2.0);
    pango_cairo_show_layout(cr, title);
    pango_layout_set_markup(title, size, -1);
    pango_layout_get_pixel_size(title, &label_w, &label_h);
    set_colour(cr, sliding ? COLOUR_LIT : 0xb4b8c0);
    cairo_move_to(cr, ITEM_X + SLIDER_X + SLIDER_W - label_w, brush_y() - 11 - label_h / 2.0);
    pango_cairo_show_layout(cr, title);
    g_free(size);
    g_object_unref(title);
    cairo_set_line_width(cr, 1);
    draw_slider(cr, ITEM_X + SLIDER_X, brush_y(),
                v->brush * SLIDER_W / (G_N_ELEMENTS(brushes) - 1.0), 0, sliding, FALSE);
    draw_placing(cr, palette, v);
    return TRUE;
}

static gboolean on_palette_press(GtkWidget *palette, GdkEventButton *e, Viewer *v)
{
    int kind = item_at(e->x, e->y);
    if (e->type == GDK_BUTTON_PRESS) {
        stop_typing(v, TRUE);
        v->menu = NULL;
        gtk_widget_queue_draw(v->area);
    }
    if (e->type == GDK_BUTTON_PRESS && e->button == GDK_BUTTON_PRIMARY && !v->placing &&
        kind >= 0) {
        v->placing = TRUE;
        v->place_kind = kind;
        v->place_dx = e->x - ITEM_X;
        v->place_dy = e->y - item_y(kind);
        place_at(v, e->x, e->y);
    } else if (e->type == GDK_BUTTON_PRESS && e->button == GDK_BUTTON_PRIMARY && !v->placing &&
               !v->brush_sliding && on_brush(e->x, e->y)) {
        /* The knob comes to the pointer, as a node's does, and the canvas shows how
         * large that makes the brush. */
        v->brush_sliding = TRUE;
        v->brush_from = v->brush;
        slide_brush(v, e->x);
        palette_changed(v);
        gtk_widget_queue_draw(v->area);
    } else if (e->type == GDK_BUTTON_PRESS && e->button == GDK_BUTTON_PRIMARY && !v->placing &&
               !v->brush_sliding) {
        v->command_pressed = command_at(v, e->x, e->y);
        palette_changed(v);
    }
    return TRUE;
}

/* Leave the slider for the brush's size where it has got to. */
static void end_brush_sliding(Viewer *v)
{
    if (!v->brush_sliding)
        return;
    v->brush_sliding = FALSE;
    palette_changed(v);
    gtk_widget_queue_draw(v->area);
}

static gboolean on_palette_motion(GtkWidget *palette, GdkEventMotion *e, Viewer *v)
{
    int hover = item_at(e->x, e->y), command = command_at(v, e->x, e->y);
    gboolean brush = on_brush(e->x, e->y);
    gboolean changed = hover != v->item_hover || command != v->command_hover ||
                       brush != v->brush_hover;
    v->item_hover = hover;
    v->command_hover = command;
    v->brush_hover = brush;
    if (v->brush_sliding)
        slide_brush(v, e->x);
    if (v->placing)
        place_at(v, e->x, e->y);
    else if (changed)
        palette_changed(v);
    return TRUE;
}

static gboolean on_palette_release(GtkWidget *palette, GdkEventButton *e, Viewer *v)
{
    if (e->button == GDK_BUTTON_PRIMARY && v->brush_sliding) {
        slide_brush(v, e->x);
        end_brush_sliding(v);
        return TRUE;
    }
    /* A button does its command once it is let go, if the pointer is still on it. */
    if (e->button == GDK_BUTTON_PRIMARY && v->command_pressed >= 0) {
        int command = v->command_pressed;
        v->command_pressed = -1;
        palette_changed(v);
        if (command_at(v, e->x, e->y) == command)
            run_command(v, command);
        return TRUE;
    }
    if (e->button != GDK_BUTTON_PRIMARY || !v->placing)
        return TRUE;
    place_at(v, e->x, e->y);
    if (v->droppable)
        add_node(v, v->place_kind, v->place_x, v->place_y);
    end_placing(v);
    return TRUE;
}

static gboolean on_palette_crossing(GtkWidget *palette, GdkEventCrossing *e, Viewer *v)
{
    v->item_hover = e->type == GDK_ENTER_NOTIFY ? item_at(e->x, e->y) : -1;
    v->command_hover = e->type == GDK_ENTER_NOTIFY ? command_at(v, e->x, e->y) : -1;
    v->brush_hover = e->type == GDK_ENTER_NOTIFY && on_brush(e->x, e->y);
    /* GDK holds back the motion that crossed the palette's edge until the next event
     * arrives, so the crossing itself has to move the node. */
    if (v->placing)
        place_at(v, e->x, e->y);
    else
        palette_changed(v);
    return FALSE;
}

static gboolean on_palette_grab_broken(GtkWidget *palette, GdkEventGrabBroken *e, Viewer *v)
{
    v->command_pressed = -1;
    palette_changed(v);
    end_placing(v);
    end_brush_sliding(v);
    return FALSE;
}

static gboolean on_key_press(GtkWidget *window, GdkEventKey *e, Viewer *v)
{
    double cx = v->view_w / 2.0, cy = v->view_h / 2.0;
    /* With Ctrl, O opens a graph and S saves this one, or with Shift as well saves it to
     * another file, and E exports what it makes of the image. Z takes back the last change
     * to a mask, a stroke of the brush or its removal, which is the stroke under way if
     * there is one, and with Shift as well makes again the last change that was taken
     * back, as Y does. A strength that was being typed is kept first. */
    guint held = e->state & gtk_accelerator_get_default_mod_mask();
    guint letter = gdk_keyval_to_lower(e->keyval);
    gboolean shift = (held & GDK_SHIFT_MASK) != 0;
    if ((held & ~GDK_SHIFT_MASK) == GDK_CONTROL_MASK &&
        (letter == GDK_KEY_o || letter == GDK_KEY_s || letter == GDK_KEY_e)) {
        if (letter == GDK_KEY_s)
            run_command(v, shift ? COMMAND_SAVE_AS : COMMAND_SAVE);
        else if (!shift)
            run_command(v, letter == GDK_KEY_o ? COMMAND_OPEN : COMMAND_EXPORT);
        return TRUE;
    }
    if ((held & ~GDK_SHIFT_MASK) == GDK_CONTROL_MASK &&
        (letter == GDK_KEY_z || letter == GDK_KEY_y)) {
        gboolean again = shift || letter == GDK_KEY_y;
        settle(v);
        take_back(v, again ? v->redone : v->steps, again ? v->steps : v->redone);
        return TRUE;
    }
    /* While a strength is typed, every other key goes to it and none does anything else. */
    if (v->typing) {
        type_key(v, e->keyval);
        return TRUE;
    }
    switch (e->keyval) {
    case GDK_KEY_Escape:
        /* Puts back a node that is being dragged, into the palette or to where it was,
         * a wire that is being pulled out, a slider that is being slid, and a mask that
         * a stroke is being painted on. Failing those, shuts the open menu, failing that
         * stops painting a mask, and failing that leaves nothing picked. Before any of
         * those, puts the brush back to the size it had if that is being slid. */
        if (v->brush_sliding) {
            set_brush(v, v->brush_from);
            end_brush_sliding(v);
        } else if (v->placing) {
            end_placing(v);
        } else if (v->menu && !v->drag_button) {
            v->menu = NULL;
            gtk_widget_queue_draw(v->area);
            update_lit(v);
        } else if (v->drag == DRAG_NODE || v->drag == DRAG_WIRE || v->drag == DRAG_SLIDER ||
                   v->drag == DRAG_PAINT) {
            if (v->drag == DRAG_NODE) {
                v->drag_node->x = v->from_x;
                v->drag_node->y = v->from_y;
                graph_changed(v);
            } else if (v->drag == DRAG_SLIDER) {
                int least, most;
                *slider_value(v->drag_node, v->drag_slider, &least, &most) = v->from_value;
                node_changed(v, v->drag_node);
            } else if (v->drag == DRAG_PAINT) {
                take_back(v, v->steps, v->redone); /* the stroke is the last change */
            }
            gtk_widget_queue_draw(v->area);
            end_drag(v);
        } else if (v->masking && !v->drag_button) {
            run_command(v, COMMAND_PAINT);
        } else if (v->picked.node || v->picked_node) {
            v->picked.node = NULL;
            v->picked_node = NULL;
            v->keyed = NULL;
            gtk_widget_queue_draw(v->area);
            update_mask_commands(v);
        } else {
            return FALSE;
        }
        return TRUE;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up: {
        /* Nudges the slider that the node was picked by one step: up for right and up,
         * down for left and down. One that is being slid stays with the pointer. */
        gboolean up = e->keyval == GDK_KEY_Right || e->keyval == GDK_KEY_KP_Right ||
                      e->keyval == GDK_KEY_Up || e->keyval == GDK_KEY_KP_Up;
        if (!v->keyed)
            return FALSE;
        if (v->drag != DRAG_SLIDER)
            nudge(v, up ? 1 : -1);
        return TRUE;
    }
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
    case GDK_KEY_BackSpace:
        /* Removes the wire or the node that is picked. */
        if (v->picked.node) {
            v->picked.node->in[v->picked.port] = NULL;
            node_changed(v, v->picked.node);
            v->picked.node = NULL;
            update_lit(v);
        } else if (v->picked_node) {
            remove_node(v, v->picked_node);
        } else {
            return FALSE;
        }
        return TRUE;
    case GDK_KEY_m:
    case GDK_KEY_M:
        /* Starts painting the mask of the picked blend node, or stops painting one. */
        if (!mask_node(v))
            return FALSE;
        run_command(v, COMMAND_PAINT);
        return TRUE;
    case GDK_KEY_v:
    case GDK_KEY_V:
        /* Has the canvas show the mask that is being painted, or the image again. */
        if (!v->masking)
            return FALSE;
        run_command(v, COMMAND_SHOW);
        return TRUE;
    case GDK_KEY_bracketleft:
    case GDK_KEY_bracketright: {
        /* Takes the brush that paints a mask down a size, or up one, unless its size is
         * being slid, when it stays with the pointer. */
        if (!v->brush_sliding)
            set_brush(v, v->brush + (e->keyval == GDK_KEY_bracketleft ? -1 : 1));
        return TRUE;
    }
    case GDK_KEY_0:
    case GDK_KEY_KP_0:
        fit(v);
        return TRUE;
    case GDK_KEY_1:
    case GDK_KEY_KP_1:
        zoom_about(v, cx, cy, 1);
        return TRUE;
    case GDK_KEY_plus:
    case GDK_KEY_equal:
    case GDK_KEY_KP_Add:
        zoom_about(v, cx, cy, v->zoom * ZOOM_STEP);
        return TRUE;
    case GDK_KEY_minus:
    case GDK_KEY_KP_Subtract:
        zoom_about(v, cx, cy, v->zoom / ZOOM_STEP);
        return TRUE;
    default:
        return FALSE;
    }
}

static void on_realize(GtkWidget *area, Viewer *v)
{
    GdkDisplay *display = gtk_widget_get_display(area);
    v->hand = gdk_cursor_new_from_name(display, "grab");
    v->fist = gdk_cursor_new_from_name(display, "grabbing");
    v->cross = gdk_cursor_new_from_name(display, "crosshair");
    v->point = gdk_cursor_new_from_name(display, "pointer");
    v->slide = gdk_cursor_new_from_name(display, "ew-resize");
    v->text = gdk_cursor_new_from_name(display, "text");
    update_cursor(v);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    if (argc != 2 && argc != 3) {
        g_printerr("usage: %s IMAGE [GRAPH]\n", argv[0]);
        return 2;
    }

    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(argv[1], &error);
    if (!pixbuf) {
        g_printerr("%s: %s\n", argv[0], error->message);
        return 1;
    }

    Viewer v = {0};
    v.img_w = gdk_pixbuf_get_width(pixbuf);
    v.img_h = gdk_pixbuf_get_height(pixbuf);
    /* The image in the one format that blending reads and writes, whatever the file's. */
    cairo_surface_t *loaded = gdk_cairo_surface_create_from_pixbuf(pixbuf, 1, NULL);
    v.image = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, v.img_w, v.img_h);
    double shrink = MIN((double)THUMB_W / v.img_w, (double)THUMB_H / v.img_h);
    v.thumb = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(round(v.img_w * shrink), 1),
                                         MAX(round(v.img_h * shrink), 1));
    for (int small = 0; small < 2; small++) {
        cairo_t *cr = cairo_create(small ? v.thumb : v.image);
        if (small)
            cairo_scale(cr, shrink, shrink);
        cairo_set_source_surface(cr, loaded, 0, 0);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_paint(cr);
        cairo_destroy(cr);
    }
    cairo_surface_destroy(loaded);
    cairo_surface_flush(v.image);
    v.shown = cairo_surface_reference(v.image);
    v.name = g_path_get_basename(argv[1]);
    v.zoom = 1;
    v.nodes = g_ptr_array_new_with_free_func(free_node);
    v.steps = g_ptr_array_new_with_free_func(free_step);
    v.redone = g_ptr_array_new_with_free_func(free_step);
    v.lit_port = BODY;
    v.menu_row = -1;
    v.brush = BRUSH;
    v.item_hover = -1;
    v.command_hover = v.command_pressed = -1;
    cairo_surface_t *nowhere = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    v.probe = cairo_create(nowhere);
    cairo_surface_destroy(nowhere);
    g_object_unref(pixbuf);
    v.saved = graph_text(&v, FALSE);
    char *kept = folder_file();
    g_file_get_contents(kept, &v.folder, NULL, NULL);
    g_free(kept);

    v.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(v.window), PALETTE_W + CANVAS_W, CANVAS_H);
    g_signal_connect(v.window, "delete-event", G_CALLBACK(on_delete), &v);
    g_signal_connect(v.window, "destroy", G_CALLBACK(on_destroy), &v);
    g_signal_connect(v.window, "key-press-event", G_CALLBACK(on_key_press), &v);

    v.area = gtk_drawing_area_new();
    gtk_widget_add_events(v.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                      GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK |
                                      GDK_LEAVE_NOTIFY_MASK | GDK_SCROLL_MASK |
                                      GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(v.area, "draw", G_CALLBACK(on_draw), &v);
    g_signal_connect(v.area, "size-allocate", G_CALLBACK(on_size_allocate), &v);
    g_signal_connect(v.area, "notify::scale-factor", G_CALLBACK(on_scale_factor_changed), &v);
    g_signal_connect(v.area, "realize", G_CALLBACK(on_realize), &v);
    g_signal_connect(v.area, "button-press-event", G_CALLBACK(on_button_press), &v);
    g_signal_connect(v.area, "button-release-event", G_CALLBACK(on_button_release), &v);
    g_signal_connect(v.area, "motion-notify-event", G_CALLBACK(on_motion), &v);
    g_signal_connect(v.area, "enter-notify-event", G_CALLBACK(on_crossing), &v);
    g_signal_connect(v.area, "leave-notify-event", G_CALLBACK(on_crossing), &v);
    g_signal_connect(v.area, "grab-broken-event", G_CALLBACK(on_grab_broken), &v);
    g_signal_connect(v.area, "scroll-event", G_CALLBACK(on_scroll), &v);

    v.palette = gtk_drawing_area_new();
    gtk_widget_set_size_request(v.palette, PALETTE_W, -1);
    gtk_widget_add_events(v.palette, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                         GDK_POINTER_MOTION_MASK | GDK_ENTER_NOTIFY_MASK |
                                         GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(v.palette, "draw", G_CALLBACK(on_palette_draw), &v);
    g_signal_connect(v.palette, "button-press-event", G_CALLBACK(on_palette_press), &v);
    g_signal_connect(v.palette, "button-release-event", G_CALLBACK(on_palette_release), &v);
    g_signal_connect(v.palette, "motion-notify-event", G_CALLBACK(on_palette_motion), &v);
    g_signal_connect(v.palette, "enter-notify-event", G_CALLBACK(on_palette_crossing), &v);
    g_signal_connect(v.palette, "leave-notify-event", G_CALLBACK(on_palette_crossing), &v);
    g_signal_connect(v.palette, "grab-broken-event", G_CALLBACK(on_palette_grab_broken), &v);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(box), v.palette, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), v.area, TRUE, TRUE, 0);
    gtk_container_add(GTK_CONTAINER(v.window), box);

    if (argc == 3 && !open_graph(&v, argv[2], &error)) {
        g_printerr("%s: %s: %s\n", argv[0], argv[2], error->message);
        return 1;
    }
    gtk_widget_show_all(v.window);
    gtk_main();

    /* An image that is still on its way to a file is stopped, as the user said it should
     * be, unless it is so near that the file is being written. */
    if (v.exporting) {
        g_atomic_int_set(&v.exporting->stopped, TRUE);
        if (v.exporting->thread)
            g_thread_join(v.exporting->thread);
        free_export(v.exporting);
    }
    g_clear_object(&v.hand);
    g_clear_object(&v.fist);
    g_clear_object(&v.cross);
    g_clear_object(&v.point);
    g_clear_object(&v.slide);
    g_clear_object(&v.text);
    cairo_destroy(v.probe);
    g_ptr_array_unref(v.steps);
    g_ptr_array_unref(v.redone);
    g_clear_pointer(&v.shown, cairo_surface_destroy);
    cairo_surface_destroy(v.thumb);
    cairo_surface_destroy(v.image);
    g_ptr_array_unref(v.nodes);
    g_free(v.graph_path);
    g_free(v.saved);
    g_free(v.saved_view);
    g_free(v.folder);
    g_free(v.exported);
    g_free(v.name);
    return 0;
}
