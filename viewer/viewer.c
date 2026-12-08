/* Image viewer: drag to pan, scroll to zoom about the pointer. A palette on the left holds
 * nodes that are dragged onto the canvas, where dragging a node moves it and dragging from
 * its output dot to another node's input dot wires the two together. */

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
#define NODE_RADIUS 6
#define NODE_INPUTS 2   /* input dots down a node's left edge, numbered from the top */
#define OUTPUT NODE_INPUTS /* the number of the output dot, on the right edge */
#define BODY (-1)       /* the part of a node that is none of its dots */
#define PORT_R 5        /* radius of a dot */
#define PORT_REACH 9    /* how close to a dot's centre the pointer has to be to use it */
#define WIRE_ROOM 20    /* the gap between two nodes that a wire will pass through */
#define WIRE_BELOW 16   /* how far below two nodes a wire goes round them */
#define WIRE_W 2        /* width of a wire, which has a dark edge 1 wide on each side as well */
#define WIRE_REACH 5    /* how close to a wire the pointer has to be to pick it */
#define COLOUR_LIT 0xffffff
#define COLOUR_PICKED 0xffd166
#define PICKED_W 3      /* width of a picked node's outline; odd, to stay on whole pixels */
#define ITEM_X 16       /* where the palette shows its node */
#define ITEM_Y 44

typedef struct Node Node;
struct Node {
    double x, y;           /* centre, in image coordinates */
    Node *in[NODE_INPUTS]; /* the node whose output is wired to each input, or NULL */
};

/* How a node's outline or a wire is drawn: plainly, lit under the pointer, or picked. */
typedef enum { LOOK_PLAIN, LOOK_LIT, LOOK_PICKED, LOOKS } Look;

/* A wire, known by the input that it goes into. */
typedef struct {
    Node *node;            /* NULL for no wire */
    int port;
} Wire;

/* What a held button is doing: moving the view, moving a node, pulling a new wire out of
 * an output, or nothing more after picking a wire. */
typedef enum { DRAG_NONE, DRAG_VIEW, DRAG_NODE, DRAG_WIRE, DRAG_PICK } Drag;

typedef struct {
    GtkWidget *window, *area, *palette;
    cairo_surface_t *image;
    char *name;
    int img_w, img_h;
    int view_w, view_h;
    double zoom;           /* device pixels per image pixel */
    double ox, oy;         /* image origin in widget coordinates */
    gboolean fitted;       /* a fitted view follows the window size until the user moves it */
    GdkCursor *hand, *fist, *cross, *point; /* open and closed hand, wiring, picking a wire... */
    GdkCursor *cursor;     /* ...and which of them is showing */
    guint drag_button;     /* 0 when not dragging */
    Drag drag;             /* what the drag is moving */
    Node *drag_node;       /* the node being moved, or the one a wire is being pulled out of */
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
    int lit_port;          /* ...and which part: BODY to move it, a dot to wire it */
    double node_dx, node_dy; /* from the moved node's top-left corner to the pointer */
    double from_x, from_y; /* where the moved node was picked up */
    Wire hot;              /* the wire that a click would pick */
    Wire picked;           /* the wire that Delete would remove... */
    Node *picked_node;     /* ...or the node that it would; never both */
    cairo_t *probe;        /* for finding the wire under the pointer; nothing is drawn with it */
    GdkCursor *palette_cursor;   /* which cursor the palette is showing */
    gboolean item_hover;         /* the pointer is over the palette's node */
    gboolean placing;            /* a node picked up from the palette is following the pointer */
    double place_dx, place_dy;   /* from that node's top-left corner to the pointer */
    double place_x, place_y;     /* that corner, in canvas coordinates */
    gboolean droppable;          /* the pointer is over the canvas, where letting go leaves it */
} Viewer;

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
    *y = drawn_origin(v, v->oy) + drawn_origin(v, node->y * s - NODE_H / 2.0);
}

/* Put a node where its top-left corner is drawn at (x, y). */
static void set_node_corner(Viewer *v, Node *node, double x, double y)
{
    double s = view_scale(v);
    node->x = (drawn_origin(v, x) + NODE_W / 2.0 - drawn_origin(v, v->ox)) / s;
    node->y = (drawn_origin(v, y) + NODE_H / 2.0 - drawn_origin(v, v->oy)) / s;
}

/* Whether a node covers the point (x, y) measured from its top-left corner. */
static gboolean in_node(double x, double y)
{
    double r = NODE_RADIUS;
    if (x < 0 || x >= NODE_W || y < 0 || y >= NODE_H)
        return FALSE;
    return hypot(x - CLAMP(x, r, NODE_W - r), y - CLAMP(y, r, NODE_H - r)) <= r;
}

/* The centre of one of a node's dots, measured from the node's top-left corner. The dots
 * sit on the node's outline. */
static void port_offset(int port, double *x, double *y)
{
    *x = port == OUTPUT ? NODE_W - 0.5 : 0.5;
    *y = port == OUTPUT ? NODE_H / 2.0 : NODE_H / 2.0 + (port - (NODE_INPUTS - 1) / 2.0) * 16;
}

/* Where the centre of one of a node's dots is drawn. */
static void port_centre(Viewer *v, Node *node, int port, double *x, double *y)
{
    double px, py;
    node_corner(v, node, x, y);
    port_offset(port, &px, &py);
    *x += px;
    *y += py;
}

/* The topmost node at (x, y) on the canvas, or NULL, and the part of it that is there:
 * the nearest of its dots that is within reach, or else BODY. */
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
            port_offset(port, &px, &py);
            double distance = hypot(x - nx - px, y - ny - py);
            if (distance <= nearest) {
                nearest = distance;
                *part = port;
            }
        }
        if (*part != BODY || in_node(x - nx, y - ny))
            return node;
    }
    return NULL;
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

/* Add to the path a wire from an output dot at (x0, y0) to an input dot at (x1, y1) on a
 * node whose top and bottom edges are at top1 and bottom1, or to the pointer, for which
 * those are both y1. It leaves the one to the right and arrives at the other from the left.
 *
 * To an input further right that is one curve. To an input further left such a curve
 * would fold back along itself, flat when the two are level, so the wire turns round
 * instead: half a circle out of the output, a level stretch, and half a circle into the
 * input. The level stretch runs between the two nodes if there is room for it there, and
 * otherwise bows out below them both. The turn comes on gradually as the input passes
 * the output, so that the wire bends rather than jumps as a node is dragged across. */
static void wire_path(cairo_t *cr, double x0, double y0, double x1, double y1, double top1,
                      double bottom1)
{
    double top0 = y0 - NODE_H / 2.0, bottom0 = y0 + NODE_H / 2.0;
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
    double x0, y0, x1, y1, x, y;
    port_centre(v, node->in[port], OUTPUT, &x0, &y0);
    port_centre(v, node, port, &x1, &y1);
    node_corner(v, node, &x, &y);
    wire_path(cr, x0, y0, x1, y1, y, y + NODE_H);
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

/* An open hand on the canvas, closing into a fist during a drag, a cross on an output dot
 * and while a wire is pulled out of one, and a pointing hand on a wire. */
static void update_cursor(Viewer *v)
{
    GdkWindow *win = gtk_widget_get_window(v->area);
    GdkCursor *cursor = v->drag_button ? v->fist : v->hand;
    if (v->drag == DRAG_WIRE || (!v->drag_button && v->lit && v->lit_port == OUTPUT))
        cursor = v->cross;
    else if (v->drag == DRAG_PICK || v->hot.node)
        cursor = v->point;
    if (win && cursor != v->cursor) {
        gdk_window_set_cursor(win, cursor);
        v->cursor = cursor;
    }
}

/* What a press at the pointer would act on is lit: a node it would move, an output dot it
 * would pull a wire out of, or a wire it would pick. A node stays lit while it moves, and
 * while a wire is pulled the input dot it would go into is lit instead. */
static void update_lit(Viewer *v)
{
    Node *lit = NULL;
    int port = BODY;
    Wire hot = { NULL, 0 };
    if (v->drag == DRAG_NODE) {
        lit = v->drag_node;
    } else if (v->drag == DRAG_WIRE) {
        lit = node_at(v, v->ptr_x, v->ptr_y, &port);
        /* A wire goes into an input, and not one that would lead back to where it began. */
        if (lit && (port == BODY || port == OUTPUT || feeds(lit, v->drag_node)))
            lit = NULL;
    } else if (!v->drag_button && v->ptr_inside) {
        lit = node_at(v, v->ptr_x, v->ptr_y, &port);
        if (port != OUTPUT)
            port = BODY; /* a drag from an input dot moves the node */
        if (!lit)
            hot = wire_at(v, v->ptr_x, v->ptr_y);
    }
    if (!lit)
        port = BODY;
    if (lit != v->lit || port != v->lit_port || !same_wire(hot, v->hot)) {
        v->lit = lit;
        v->lit_port = port;
        v->hot = hot;
        gtk_widget_queue_draw(v->area);
    }
    update_cursor(v);
}

/* Keep the moved node under the pointer by the spot it was picked up by. That spot stays
 * on the canvas, so that the node can always be picked up again. */
static void carry_node(Viewer *v)
{
    set_node_corner(v, v->drag_node, CLAMP(v->ptr_x, 0, v->view_w - 1) - v->node_dx,
                    CLAMP(v->ptr_y, 0, v->view_h - 1) - v->node_dy);
    gtk_widget_queue_draw(v->area);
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
    } else if (v->drag == DRAG_VIEW) {
        /* Pick the image up from wherever it now is, so that after an edge has stopped it,
         * or the zoom has changed, it follows the pointer again at once. */
        v->grab_x = (v->ptr_x - v->ox) / s;
        v->grab_y = (v->ptr_y - v->oy) / s;
    }
    update_lit(v);

    char *title = g_strdup_printf("%s — %.0f%%", v->name, v->zoom * 100);
    gtk_window_set_title(GTK_WINDOW(v->window), title);
    g_free(title);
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
    v->drag_button = 0;
    v->drag = DRAG_NONE;
    v->drag_node = NULL;
    update_lit(v);
}

static void set_colour(cairo_t *cr, guint32 rgb)
{
    cairo_set_source_rgb(cr, (rgb >> 16) / 255.0, (rgb >> 8 & 0xff) / 255.0, (rgb & 0xff) / 255.0);
}

/* A blend node with its top-left corner at (x, y) in the coordinates of widget. One of its
 * dots may be lit: lit_port is that dot's number, or BODY for none. */
static void draw_node(cairo_t *cr, GtkWidget *widget, double x, double y, Look look,
                      int lit_port, double alpha)
{
    static const guint32 outlines[LOOKS] = { 0x7a808a, COLOUR_LIT, COLOUR_PICKED };
    double r = NODE_RADIUS, l = x + 0.5, t = y + 0.5, w = NODE_W - 1, h = NODE_H - 1;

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

    /* Two overlapping discs stand for blending. */
    cairo_arc(cr, x + 18, y + NODE_H / 2.0, 7, 0, 2 * G_PI);
    set_colour(cr, 0xe8734a);
    cairo_fill(cr);
    cairo_arc(cr, x + 26, y + NODE_H / 2.0, 7, 0, 2 * G_PI);
    cairo_set_source_rgba(cr, 0.29, 0.61, 0.91, 0.8);
    cairo_fill(cr);

    PangoLayout *label = gtk_widget_create_pango_layout(widget, "Blend");
    int label_h;
    pango_layout_get_pixel_size(label, NULL, &label_h);
    set_colour(cr, 0xececec);
    cairo_move_to(cr, x + 44, y + (NODE_H - label_h) / 2.0);
    pango_cairo_show_layout(cr, label);
    g_object_unref(label);

    for (int port = 0; port <= NODE_INPUTS; port++) {
        double px, py;
        port_offset(port, &px, &py);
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

/* The node being dragged out of the palette, which the palette and the canvas each draw
 * their part of. It is solid where letting go leaves it and faint where that puts it back. */
static void draw_placing(cairo_t *cr, GtkWidget *widget, Viewer *v)
{
    int dx, dy;
    if (!v->placing || !gtk_widget_translate_coordinates(v->area, widget, 0, 0, &dx, &dy))
        return;
    draw_node(cr, widget, dx + drawn_origin(v, v->place_x), dy + drawn_origin(v, v->place_y),
              v->droppable ? LOOK_LIT : LOOK_PLAIN, BODY, v->droppable ? 0.85 : 0.45);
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

/* Leave a node on the canvas, on top, with its top-left corner drawn at (x, y). */
static void add_node(Viewer *v, double x, double y)
{
    Node *node = g_new0(Node, 1);
    set_node_corner(v, node, x, y);
    g_ptr_array_add(v->nodes, node);
}

/* Take a node off the canvas, along with the wires into it and out of it. */
static void remove_node(Viewer *v, Node *node)
{
    gboolean dragged = node == v->drag_node;
    for (guint i = 0; i < v->nodes->len; i++) {
        Node *other = g_ptr_array_index(v->nodes, i);
        for (int port = 0; port < NODE_INPUTS; port++)
            if (other->in[port] == node)
                other->in[port] = NULL;
    }
    if (v->picked_node == node)
        v->picked_node = NULL;
    if (v->lit == node)
        v->lit = NULL;
    if (v->hot.node == node)
        v->hot.node = NULL;
    g_ptr_array_remove(v->nodes, node);
    gtk_widget_queue_draw(v->area);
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

    cairo_save(cr);
    cairo_translate(cr, drawn_origin(v, v->ox), drawn_origin(v, v->oy));
    cairo_scale(cr, s, s);
    cairo_set_source_surface(cr, v->image, 0, 0);
    cairo_pattern_t *pattern = cairo_get_source(cr);
    cairo_pattern_set_extend(pattern, CAIRO_EXTEND_PAD);
    /* Show real pixels when magnified, and average them properly when shrunk. */
    cairo_pattern_set_filter(pattern, v->zoom >= 2   ? CAIRO_FILTER_NEAREST
                                      : v->zoom >= 1 ? CAIRO_FILTER_BILINEAR
                                                     : CAIRO_FILTER_GOOD);
    cairo_rectangle(cr, 0, 0, v->img_w, v->img_h);
    cairo_fill(cr);
    cairo_restore(cr);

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
        draw_node(cr, area, x, y, look, lit_port, 1);
    }
    /* The wire being pulled out ends at the pointer, or in the input it would go into. It
     * passes over the nodes, but not over the dots at its ends. */
    if (v->drag == DRAG_WIRE) {
        double x0, y0, x1 = v->ptr_x, y1 = v->ptr_y, x, top = y1, bottom = y1;
        port_centre(v, v->drag_node, OUTPUT, &x0, &y0);
        cairo_save(cr);
        cairo_rectangle(cr, 0, 0, v->view_w, v->view_h);
        cairo_new_sub_path(cr);
        cairo_arc(cr, x0, y0, PORT_R, 0, 2 * G_PI);
        if (v->lit) {
            port_centre(v, v->lit, v->lit_port, &x1, &y1);
            node_corner(v, v->lit, &x, &top);
            bottom = top + NODE_H;
            cairo_new_sub_path(cr);
            cairo_arc(cr, x1, y1, PORT_R, 0, 2 * G_PI);
        }
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_clip(cr);
        for (int edges = 1; edges >= 0; edges--) {
            wire_path(cr, x0, y0, x1, y1, top, bottom);
            stroke_wires(cr, LOOK_PLAIN, edges);
        }
        cairo_restore(cr);
    }
    draw_placing(cr, area, v);
    return TRUE;
}

static void on_size_allocate(GtkWidget *area, GtkAllocation *alloc, Viewer *v)
{
    int old_w = v->view_w, old_h = v->view_h;
    v->view_w = alloc->width;
    v->view_h = alloc->height;
    if (v->fitted) {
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

    v->ptr_x = v->press_x = e->x;
    v->ptr_y = v->press_y = e->y;
    v->moved_before = v->moved;
    v->moved = FALSE;
    double s = view_scale(v);
    v->drag_button = e->button;
    v->drag = DRAG_VIEW;
    v->grab_x = (e->x - v->ox) / s;
    v->grab_y = (e->y - v->oy) / s;

    /* The left button on a node's output dot pulls a wire out of it. Anywhere else on a
     * node it picks that node and moves it, held by the spot that was pressed. On a wire
     * it picks that wire. Whatever was picked before no longer is. */
    int part;
    Node *node = e->button == GDK_BUTTON_PRIMARY ? node_at(v, e->x, e->y, &part) : NULL;
    if (e->button == GDK_BUTTON_PRIMARY) {
        v->picked = node ? (Wire){ NULL, 0 } : wire_at(v, e->x, e->y);
        v->picked_node = node && part != OUTPUT ? node : NULL;
        if (v->picked.node)
            v->drag = DRAG_PICK;
    }
    if (node && part == OUTPUT) {
        v->drag = DRAG_WIRE;
        v->drag_node = node;
    } else if (node) {
        double x, y;
        node_corner(v, node, &x, &y);
        guint index;
        g_ptr_array_find(v->nodes, node, &index);
        g_ptr_array_steal_index(v->nodes, index);
        g_ptr_array_add(v->nodes, node); /* on top of the others */
        v->drag = DRAG_NODE;
        v->drag_node = node;
        v->from_x = node->x;
        v->from_y = node->y;
        v->node_dx = e->x - x;
        v->node_dy = e->y - y;
    }
    gtk_widget_queue_draw(area);
    update_lit(v);
    return TRUE;
}

static void pointer_moved(Viewer *v, double x, double y)
{
    v->ptr_x = x;
    v->ptr_y = y;
    if (!v->drag_button) {
        update_lit(v);
        return;
    }
    if (hypot(x - v->press_x, y - v->press_y) > CLICK_SLOP)
        v->moved = TRUE;
    if (v->drag == DRAG_NODE) {
        carry_node(v);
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
        if (v->drag == DRAG_WIRE && v->lit)
            v->lit->in[v->lit_port] = v->drag_node;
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

static gboolean over_item(double x, double y)
{
    return in_node(x - ITEM_X, y - ITEM_Y);
}

/* The palette's node shows an open hand, which closes for as long as a node is carried. */
static void palette_changed(Viewer *v)
{
    GdkWindow *win = gtk_widget_get_window(v->palette);
    GdkCursor *cursor = v->placing ? v->fist : v->item_hover ? v->hand : NULL;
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

    Look look = v->item_hover || v->placing ? LOOK_LIT : LOOK_PLAIN;
    draw_node(cr, palette, ITEM_X, ITEM_Y, look, BODY, 1);
    draw_placing(cr, palette, v);
    return TRUE;
}

static gboolean on_palette_press(GtkWidget *palette, GdkEventButton *e, Viewer *v)
{
    if (e->type == GDK_BUTTON_PRESS && e->button == GDK_BUTTON_PRIMARY && !v->placing &&
        over_item(e->x, e->y)) {
        v->placing = TRUE;
        v->place_dx = e->x - ITEM_X;
        v->place_dy = e->y - ITEM_Y;
        place_at(v, e->x, e->y);
    }
    return TRUE;
}

static gboolean on_palette_motion(GtkWidget *palette, GdkEventMotion *e, Viewer *v)
{
    gboolean hover = over_item(e->x, e->y);
    gboolean changed = hover != v->item_hover;
    v->item_hover = hover;
    if (v->placing)
        place_at(v, e->x, e->y);
    else if (changed)
        palette_changed(v);
    return TRUE;
}

static gboolean on_palette_release(GtkWidget *palette, GdkEventButton *e, Viewer *v)
{
    if (e->button != GDK_BUTTON_PRIMARY || !v->placing)
        return TRUE;
    place_at(v, e->x, e->y);
    if (v->droppable)
        add_node(v, v->place_x, v->place_y);
    end_placing(v);
    return TRUE;
}

static gboolean on_palette_crossing(GtkWidget *palette, GdkEventCrossing *e, Viewer *v)
{
    v->item_hover = e->type == GDK_ENTER_NOTIFY && over_item(e->x, e->y);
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
    end_placing(v);
    return FALSE;
}

static gboolean on_key_press(GtkWidget *window, GdkEventKey *e, Viewer *v)
{
    double cx = v->view_w / 2.0, cy = v->view_h / 2.0;
    switch (e->keyval) {
    case GDK_KEY_Escape:
        /* Puts back a node that is being dragged, into the palette or to where it was,
         * and a wire that is being pulled out. Failing those, leaves nothing picked. */
        if (v->placing) {
            end_placing(v);
        } else if (v->drag == DRAG_NODE || v->drag == DRAG_WIRE) {
            if (v->drag == DRAG_NODE) {
                v->drag_node->x = v->from_x;
                v->drag_node->y = v->from_y;
            }
            gtk_widget_queue_draw(v->area);
            end_drag(v);
        } else if (v->picked.node || v->picked_node) {
            v->picked.node = NULL;
            v->picked_node = NULL;
            gtk_widget_queue_draw(v->area);
        } else {
            return FALSE;
        }
        return TRUE;
    case GDK_KEY_Delete:
    case GDK_KEY_KP_Delete:
    case GDK_KEY_BackSpace:
        /* Removes the wire or the node that is picked. */
        if (v->picked.node) {
            v->picked.node->in[v->picked.port] = NULL;
            v->picked.node = NULL;
            gtk_widget_queue_draw(v->area);
            update_lit(v);
        } else if (v->picked_node) {
            remove_node(v, v->picked_node);
        } else {
            return FALSE;
        }
        return TRUE;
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
    update_cursor(v);
}

int main(int argc, char **argv)
{
    gtk_init(&argc, &argv);
    if (argc != 2) {
        g_printerr("usage: %s IMAGE\n", argv[0]);
        return 2;
    }

    GError *error = NULL;
    GdkPixbuf *pixbuf = gdk_pixbuf_new_from_file(argv[1], &error);
    if (!pixbuf) {
        g_printerr("%s: %s\n", argv[0], error->message);
        return 1;
    }

    Viewer v = {0};
    v.image = gdk_cairo_surface_create_from_pixbuf(pixbuf, 1, NULL);
    v.img_w = gdk_pixbuf_get_width(pixbuf);
    v.img_h = gdk_pixbuf_get_height(pixbuf);
    v.name = g_path_get_basename(argv[1]);
    v.zoom = 1;
    v.nodes = g_ptr_array_new_with_free_func(g_free);
    v.lit_port = BODY;
    cairo_surface_t *nowhere = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    v.probe = cairo_create(nowhere);
    cairo_surface_destroy(nowhere);
    g_object_unref(pixbuf);

    v.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(v.window), PALETTE_W + CANVAS_W, CANVAS_H);
    g_signal_connect(v.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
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

    gtk_widget_show_all(v.window);
    gtk_main();

    g_clear_object(&v.hand);
    g_clear_object(&v.fist);
    g_clear_object(&v.cross);
    g_clear_object(&v.point);
    cairo_destroy(v.probe);
    cairo_surface_destroy(v.image);
    g_ptr_array_unref(v.nodes);
    g_free(v.name);
    return 0;
}
