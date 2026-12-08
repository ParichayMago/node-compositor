/* Image viewer: drag to pan, scroll to zoom about the pointer. */

#include <gtk/gtk.h>
#include <math.h>

#define ZOOM_MIN 0.1
#define ZOOM_MAX 64.0
#define ZOOM_STEP 1.2   /* zoom factor per wheel notch */
#define FIT_MARGIN 24   /* empty border left around a fitted image */
#define CLICK_SLOP 4    /* pointer travel beyond which a press is a drag rather than a click */

typedef struct {
    GtkWidget *window, *area;
    cairo_surface_t *image;
    char *name;
    int img_w, img_h;
    int view_w, view_h;
    double zoom;           /* device pixels per image pixel */
    double ox, oy;         /* image origin in widget coordinates */
    gboolean fitted;       /* a fitted view follows the window size until the user moves it */
    GdkCursor *hand, *fist, *cursor; /* open hand, closed hand, and which is showing */
    guint drag_button;     /* 0 when not dragging */
    double ptr_x, ptr_y;   /* pointer position during a drag */
    double press_x, press_y;
    gboolean moved, moved_before; /* whether this press, and the one before it, became drags */
    double grab_x, grab_y; /* image point the drag moves along with the pointer */
    gboolean zooming;      /* the last change to the view was a zoom about (zoom_x, zoom_y) */
    double zoom_x, zoom_y;
    double held_x, held_y; /* image point that zoom is holding at (zoom_x, zoom_y) */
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

/* An open hand anywhere in the window, closing into a fist during a drag. */
static void update_cursor(Viewer *v)
{
    GdkWindow *win = gtk_widget_get_window(v->area);
    GdkCursor *cursor = v->drag_button ? v->fist : v->hand;
    if (win && cursor != v->cursor) {
        gdk_window_set_cursor(win, cursor);
        v->cursor = cursor;
    }
}

static void view_changed(Viewer *v)
{
    int sf = gtk_widget_get_scale_factor(v->area);
    double s = view_scale(v);
    v->ox = clamp_origin(v->ox, v->img_w * s, v->view_w, sf);
    v->oy = clamp_origin(v->oy, v->img_h * s, v->view_h, sf);
    v->zooming = FALSE;
    if (v->drag_button) {
        /* Pick the image up from wherever it now is, so that after an edge has stopped it,
         * or the zoom has changed, it follows the pointer again at once. */
        v->grab_x = (v->ptr_x - v->ox) / s;
        v->grab_y = (v->ptr_y - v->oy) / s;
    }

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
    update_cursor(v);
}

static gboolean on_draw(GtkWidget *area, cairo_t *cr, Viewer *v)
{
    double s = view_scale(v);

    cairo_set_source_rgb(cr, 0.13, 0.13, 0.14);
    cairo_paint(cr);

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
         * drag from the same spot straight after the first is not a double-click. */
        if (!v->moved_before) {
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
    v->grab_x = (e->x - v->ox) / s;
    v->grab_y = (e->y - v->oy) / s;
    update_cursor(v);
    return TRUE;
}

static gboolean on_motion(GtkWidget *area, GdkEventMotion *e, Viewer *v)
{
    if (!v->drag_button)
        return FALSE;
    v->ptr_x = e->x;
    v->ptr_y = e->y;
    if (hypot(e->x - v->press_x, e->y - v->press_y) > CLICK_SLOP)
        v->moved = TRUE;
    double s = view_scale(v);
    v->ox = e->x - v->grab_x * s;
    v->oy = e->y - v->grab_y * s;
    v->fitted = FALSE;
    view_changed(v);
    return TRUE;
}

static gboolean on_button_release(GtkWidget *area, GdkEventButton *e, Viewer *v)
{
    if (e->button == v->drag_button)
        end_drag(v);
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

static gboolean on_key_press(GtkWidget *window, GdkEventKey *e, Viewer *v)
{
    double cx = v->view_w / 2.0, cy = v->view_h / 2.0;
    switch (e->keyval) {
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
    g_object_unref(pixbuf);

    v.window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(v.window), 960, 640);
    g_signal_connect(v.window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(v.window, "key-press-event", G_CALLBACK(on_key_press), &v);

    v.area = gtk_drawing_area_new();
    gtk_widget_add_events(v.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                      GDK_BUTTON1_MOTION_MASK | GDK_BUTTON2_MOTION_MASK |
                                      GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK);
    g_signal_connect(v.area, "draw", G_CALLBACK(on_draw), &v);
    g_signal_connect(v.area, "size-allocate", G_CALLBACK(on_size_allocate), &v);
    g_signal_connect(v.area, "notify::scale-factor", G_CALLBACK(on_scale_factor_changed), &v);
    g_signal_connect(v.area, "realize", G_CALLBACK(on_realize), &v);
    g_signal_connect(v.area, "button-press-event", G_CALLBACK(on_button_press), &v);
    g_signal_connect(v.area, "button-release-event", G_CALLBACK(on_button_release), &v);
    g_signal_connect(v.area, "motion-notify-event", G_CALLBACK(on_motion), &v);
    g_signal_connect(v.area, "grab-broken-event", G_CALLBACK(on_grab_broken), &v);
    g_signal_connect(v.area, "scroll-event", G_CALLBACK(on_scroll), &v);
    gtk_container_add(GTK_CONTAINER(v.window), v.area);

    gtk_widget_show_all(v.window);
    gtk_main();

    g_clear_object(&v.hand);
    g_clear_object(&v.fist);
    cairo_surface_destroy(v.image);
    g_free(v.name);
    return 0;
}
