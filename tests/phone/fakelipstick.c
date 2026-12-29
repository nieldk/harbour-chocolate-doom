/*
 * fakelipstick - minimal Wayland compositor that reproduces how Sailfish OS
 * lipstick treats an xdg_shell window on the Jolla Phone 2026 (panel 1032x2272).
 *
 * Behaviour copied from source, not guessed:
 *  - xdgtoplevel.cpp: configure(1032x2272) when the toplevel is created, state is
 *    always MAXIMIZED (+ACTIVATED), FULLSCREEN is never reported.
 *  - XdgWindowWrapper.qml: once the window is mapped, a second configure with the
 *    usable size: 1032x2186, or 2186x1032 when the buffer transform is 90/270.
 *  - the window is placed below the 86 px camera cut-out, the rest is black.
 *
 * Usage: fakelipstick [--delay MS] [--transform N] [--transform-at MS:N]
 *                     [--phys WxH] [--shot MS:FILE.ppm]... [--tap MS:X,Y]...
 *                     [--drag MS:X1,Y1,X2,Y2,DURATION]... [--quit MS]
 *   --delay      time between "mapped" and the second configure, -1 = at once
 *   --transform  wl_output transform at start (0 portrait, 3 camera left, 1 right)
 *   --phys       physical size in mm sent to the client, default 65x143
 *   --tap        finger down+up at window-local pixel X,Y (panel orientation)
 *   --drag       finger down, straight move, up; same coordinates
 * Shots are the whole 1032x2272 panel exactly as the user would see it.
 */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-server.h>
#include "xdg-shell-server-protocol.h"

#define PW 1032
#define PH 2272
#define CUTOUT 86
#define MAXEV 512

static struct wl_display *dpy;
static struct wl_event_loop *loop;
static uint64_t t0;
static int delay_ms = 0, out_transform = 0, phys_w = 65, phys_h = 143;

typedef struct surface {
    struct wl_resource *res, *pending, *xdg, *top;
    struct wl_list frames;
    int newbuf, transform, mapped, w, h;
    uint32_t *pix;
} surface_t;

static surface_t *win;               /* the one game window */
static struct wl_resource *outputs[8], *touch_res;
static int n_outputs;

enum { EV_SHOT, EV_TAP, EV_UP, EV_MOVE, EV_TRANSFORM, EV_QUIT, EV_SIZE };
typedef struct { int kind, ms, a, b, done, keep; const char *file; } ev_t;
static ev_t evs[MAXEV];
static int n_evs, last_client;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
#define LOG(...) do { printf("[%5d] ", (int) (now_ms() - t0)); \
                      printf(__VA_ARGS__); printf("\n"); fflush(stdout); } while (0)

static void add_ev(int kind, int ms, int a, int b, const char *file)
{
    if (n_evs < MAXEV)
        evs[n_evs++] = (ev_t) { kind, ms, a, b, 0, 0, file };
}

static void res_destroy(struct wl_client *c, struct wl_resource *r)
{ (void) c; wl_resource_destroy(r); }
static void noop() {}

/* ---- xdg_shell ------------------------------------------------------- */

static void send_size(surface_t *s, int w, int h)
{
    struct wl_array st;
    uint32_t *p;

    if (!s->top)
        return;
    wl_array_init(&st);
    p = wl_array_add(&st, 4); *p = XDG_TOPLEVEL_STATE_MAXIMIZED;
    p = wl_array_add(&st, 4); *p = XDG_TOPLEVEL_STATE_ACTIVATED;
    xdg_toplevel_send_configure(s->top, w, h, &st);
    wl_array_release(&st);
    xdg_surface_send_configure(s->xdg, wl_display_next_serial(dpy));
    LOG("configure %dx%d (maximized, not fullscreen)", w, h);
}

static void request_usable_size(surface_t *s)
{
    int turned = s->transform == 1 || s->transform == 3;
    send_size(s, turned ? PH - CUTOUT : PW, turned ? PW : PH - CUTOUT);
}

static const struct xdg_toplevel_interface toplevel_impl = {
    .destroy = res_destroy, .set_parent = noop, .set_title = noop,
    .set_app_id = noop, .show_window_menu = noop, .move = noop,
    .resize = noop, .set_max_size = noop, .set_min_size = noop,
    .set_maximized = noop, .unset_maximized = noop,
    .set_fullscreen = noop, .unset_fullscreen = noop, .set_minimized = noop,
};

static void get_toplevel(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    surface_t *s = wl_resource_get_user_data(r);

    s->top = wl_resource_create(c, &xdg_toplevel_interface,
                                wl_resource_get_version(r), id);
    wl_resource_set_implementation(s->top, &toplevel_impl, s, NULL);
    win = s;
    send_size(s, PW, PH);
}

static const struct xdg_surface_interface xdg_surface_impl = {
    .destroy = res_destroy, .get_toplevel = get_toplevel, .get_popup = noop,
    .set_window_geometry = noop, .ack_configure = noop,
};

static void get_xdg_surface(struct wl_client *c, struct wl_resource *r,
                            uint32_t id, struct wl_resource *surf)
{
    surface_t *s = wl_resource_get_user_data(surf);

    s->xdg = wl_resource_create(c, &xdg_surface_interface,
                                wl_resource_get_version(r), id);
    wl_resource_set_implementation(s->xdg, &xdg_surface_impl, s, NULL);
}

static const struct xdg_wm_base_interface wm_impl = {
    .destroy = res_destroy, .create_positioner = noop,
    .get_xdg_surface = get_xdg_surface, .pong = noop,
};

/* ---- wl_surface ------------------------------------------------------ */

static void s_attach(struct wl_client *c, struct wl_resource *r,
                     struct wl_resource *buf, int32_t x, int32_t y)
{
    surface_t *s = wl_resource_get_user_data(r);
    (void) c; (void) x; (void) y;
    s->pending = buf;
    s->newbuf = 1;
}

static void frame_gone(struct wl_resource *cb)
{
    wl_list_remove(wl_resource_get_link(cb));
}

static void s_frame(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    surface_t *s = wl_resource_get_user_data(r);
    struct wl_resource *cb = wl_resource_create(c, &wl_callback_interface, 1, id);
    wl_resource_set_implementation(cb, NULL, NULL, frame_gone);
    wl_list_insert(s->frames.prev, wl_resource_get_link(cb));
}

static void s_transform(struct wl_client *c, struct wl_resource *r, int32_t t)
{
    surface_t *s = wl_resource_get_user_data(r);
    (void) c;
    LOG("set_buffer_transform %d", t);
    if (s->transform != t)
    {
        s->transform = t;
        if (s->mapped)
            request_usable_size(s);
    }
}

static void s_commit(struct wl_client *c, struct wl_resource *r)
{
    surface_t *s = wl_resource_get_user_data(r);
    struct wl_shm_buffer *b;
    int w, h, y, stride;
    (void) c;

    if (!s->newbuf)
        return;
    s->newbuf = 0;
    if (!s->pending || !(b = wl_shm_buffer_get(s->pending)))
        return;

    w = wl_shm_buffer_get_width(b);
    h = wl_shm_buffer_get_height(b);
    stride = wl_shm_buffer_get_stride(b);
    if (w != s->w || h != s->h)
    {
        LOG("window buffer is now %dx%d", w, h);
        free(s->pix);
        s->pix = malloc((size_t) w * h * 4);
        s->w = w;
        s->h = h;
    }
    wl_shm_buffer_begin_access(b);
    for (y = 0; y < h; ++y)
        memcpy(s->pix + (size_t) y * w,
               (char *) wl_shm_buffer_get_data(b) + (size_t) y * stride, w * 4);
    wl_shm_buffer_end_access(b);
    wl_buffer_send_release(s->pending);
    s->pending = NULL;

    if (!s->mapped)
    {
        s->mapped = 1;
        LOG("mapped");
        if (delay_ms < 0)
            request_usable_size(s);
        else
            add_ev(EV_SIZE, (int) (now_ms() - t0) + delay_ms, 0, 0, NULL);
    }
}

static const struct wl_surface_interface surface_impl = {
    .destroy = res_destroy, .attach = s_attach, .damage = noop, .frame = s_frame,
    .set_opaque_region = noop, .set_input_region = noop, .commit = s_commit,
    .set_buffer_transform = s_transform, .set_buffer_scale = noop,
    .damage_buffer = noop,
};

static void surface_gone(struct wl_resource *r)
{
    surface_t *s = wl_resource_get_user_data(r);
    struct wl_resource *cb, *next;
    if (win == s)
        win = NULL;
    wl_resource_for_each_safe(cb, next, &s->frames)
    {
        wl_list_remove(wl_resource_get_link(cb));
        wl_list_init(wl_resource_get_link(cb));
    }
    free(s->pix);
    free(s);
}

static void create_surface(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    surface_t *s = calloc(1, sizeof(*s));
    wl_list_init(&s->frames);
    s->res = wl_resource_create(c, &wl_surface_interface,
                                wl_resource_get_version(r), id);
    wl_resource_set_implementation(s->res, &surface_impl, s, surface_gone);
}

static const struct wl_region_interface region_impl = {
    .destroy = res_destroy, .add = noop, .subtract = noop,
};
static void create_region(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    struct wl_resource *reg = wl_resource_create(c, &wl_region_interface, 1, id);
    (void) r;
    wl_resource_set_implementation(reg, &region_impl, NULL, NULL);
}
static const struct wl_compositor_interface compositor_impl = {
    .create_surface = create_surface, .create_region = create_region,
};

/* ---- wl_output, wl_seat ---------------------------------------------- */

/* Like qwloutput.cpp: everything on bind, only geometry + done on a turn. */
static void send_output(struct wl_resource *r, int turn_only)
{
    wl_output_send_geometry(r, 0, 0, phys_w, phys_h, 0, "Jolla", "fake", out_transform);
    if (!turn_only)
        wl_output_send_mode(r, 3, PW, PH, 60000);
    if (wl_resource_get_version(r) >= 2)
    {
        if (!turn_only)
            wl_output_send_scale(r, 1);
        wl_output_send_done(r);
    }
}

static const struct wl_touch_interface touch_impl = { .release = res_destroy };
static void get_touch(struct wl_client *c, struct wl_resource *r, uint32_t id)
{
    touch_res = wl_resource_create(c, &wl_touch_interface,
                                   wl_resource_get_version(r), id);
    wl_resource_set_implementation(touch_res, &touch_impl, NULL, NULL);
}
static const struct wl_seat_interface seat_impl = {
    .get_pointer = noop, .get_keyboard = noop, .get_touch = get_touch,
    .release = res_destroy,
};

#define BIND(name, iface, impl, after)                                         \
    static void name(struct wl_client *c, void *d, uint32_t v, uint32_t id)    \
    {                                                                          \
        struct wl_resource *r = wl_resource_create(c, &iface, v, id);          \
        (void) d;                                                              \
        wl_resource_set_implementation(r, impl, NULL, NULL);                   \
        after;                                                                 \
    }
BIND(bind_compositor, wl_compositor_interface, &compositor_impl, )
BIND(bind_wm, xdg_wm_base_interface, &wm_impl, )
BIND(bind_output, wl_output_interface, NULL,
     { if (n_outputs < 8) outputs[n_outputs++] = r; send_output(r, 0); })
BIND(bind_seat, wl_seat_interface, &seat_impl,
     wl_seat_send_capabilities(r, WL_SEAT_CAPABILITY_TOUCH))

/* ---- panel screenshot ------------------------------------------------ */

static void shot(const char *file)
{
    uint8_t *img = calloc(PW * PH, 3);
    FILE *f = fopen(file, "wb");
    int x, y;

    if (win && win->pix)
    {
        for (y = 0; y < win->h; ++y)
        {
            for (x = 0; x < win->w; ++x)
            {
                uint32_t p = win->pix[(size_t) y * win->w + x];
                int px = x, py = CUTOUT + y;            /* plain window */
                if (win->transform == 1) { px = PW - 1 - y; py = CUTOUT + x; }
                if (win->transform == 3) { px = y; py = PH - 1 - x; }
                if (px < 0 || py < 0 || px >= PW || py >= PH)
                    continue;
                img[(py * PW + px) * 3 + 0] = p >> 16;
                img[(py * PW + px) * 3 + 1] = p >> 8;
                img[(py * PW + px) * 3 + 2] = p;
            }
        }
    }
    fprintf(f, "P6\n%d %d\n255\n", PW, PH);
    fwrite(img, 3, PW * PH, f);
    fclose(f);
    free(img);
    LOG("shot %s (window %dx%d)", file, win ? win->w : 0, win ? win->h : 0);
}

/* ---- 60 Hz tick ------------------------------------------------------ */

static int tick(void *data)
{
    struct wl_event_source **src = data;
    int t = (int) (now_ms() - t0), i;

    if (win)
    {
        struct wl_resource *cb, *next;
        wl_resource_for_each_safe(cb, next, &win->frames)
        {
            wl_callback_send_done(cb, t);
            wl_resource_destroy(cb);
        }
    }

    for (i = 0; i < n_evs; ++i)
    {
        ev_t *e = &evs[i];
        if (e->done || t < e->ms)
            continue;
        e->done = 1;
        switch (e->kind)
        {
            case EV_SIZE: if (win) request_usable_size(win); break;
            case EV_SHOT: shot(e->file); break;
            case EV_TRANSFORM:
            {
                int k;
                out_transform = e->a;
                LOG("phone turned, wl_output transform %d", out_transform);
                for (k = 0; k < n_outputs; ++k)
                    send_output(outputs[k], 1);
                break;
            }
            case EV_TAP:
                if (win && touch_res)
                {
                    LOG("tap window px %d,%d", e->a, e->b);
                    wl_touch_send_down(touch_res, wl_display_next_serial(dpy), t,
                                       win->res, 0, wl_fixed_from_int(e->a),
                                       wl_fixed_from_int(e->b));
                    wl_touch_send_frame(touch_res);
                    if (!e->keep)
                        add_ev(EV_UP, t + 80, 0, 0, NULL);
                }
                break;
            case EV_MOVE:
                if (touch_res)
                {
                    wl_touch_send_motion(touch_res, t, 0, wl_fixed_from_int(e->a),
                                         wl_fixed_from_int(e->b));
                    wl_touch_send_frame(touch_res);
                }
                break;
            case EV_UP:
                if (touch_res)
                {
                    wl_touch_send_up(touch_res, wl_display_next_serial(dpy), t, 0);
                    wl_touch_send_frame(touch_res);
                }
                break;
            case EV_QUIT: wl_display_terminate(dpy); break;
        }
    }
    /* Done once the app has been gone for a second. It may close its first
     * connection and open another one, Doom's exit screen does that. */
    if (!wl_list_empty(wl_display_get_client_list(dpy)))
        last_client = t;
    else if (last_client && t > last_client + 1000)
        wl_display_terminate(dpy);
    wl_event_source_timer_update(*src, 16);
    return 0;
}

int main(int argc, char **argv)
{
    static struct wl_event_source *src;
    const char *sock = "fakelipstick";
    int i;

    t0 = now_ms();
    for (i = 1; i + 1 < argc; i += 2)
    {
        char *o = argv[i], *v = argv[i + 1], *colon = strchr(v, ':');
        if (!strcmp(o, "--delay")) delay_ms = atoi(v);
        else if (!strcmp(o, "--transform")) out_transform = atoi(v);
        else if (!strcmp(o, "--transform-at"))
            add_ev(EV_TRANSFORM, atoi(v), atoi(colon + 1), 0, NULL);
        else if (!strcmp(o, "--shot")) add_ev(EV_SHOT, atoi(v), 0, 0, colon + 1);
        else if (!strcmp(o, "--tap"))
            add_ev(EV_TAP, atoi(v), atoi(colon + 1),
                   atoi(strchr(colon, ',') + 1), NULL);
        else if (!strcmp(o, "--phys")) sscanf(v, "%dx%d", &phys_w, &phys_h);
        else if (!strcmp(o, "--drag"))
        {
            int at, x1, y1, x2, y2, dur, k;
            if (sscanf(v, "%d:%d,%d,%d,%d,%d", &at, &x1, &y1, &x2, &y2, &dur) != 6)
                return 2;
            add_ev(EV_TAP, at, x1, y1, NULL);
            evs[n_evs - 1].keep = 1;
            for (k = 1; k <= 10; ++k)
                add_ev(EV_MOVE, at + dur * k / 10, x1 + (x2 - x1) * k / 10,
                       y1 + (y2 - y1) * k / 10, NULL);
            add_ev(EV_UP, at + dur + 30, 0, 0, NULL);
        }
        else if (!strcmp(o, "--quit")) add_ev(EV_QUIT, atoi(v), 0, 0, NULL);
        else { fprintf(stderr, "bad option %s\n", o); return 2; }
    }

    dpy = wl_display_create();
    loop = wl_display_get_event_loop(dpy);
    if (wl_display_add_socket(dpy, sock) < 0) { perror("socket"); return 1; }
    wl_display_init_shm(dpy);
    wl_global_create(dpy, &wl_compositor_interface, 4, NULL, bind_compositor);
    wl_global_create(dpy, &wl_output_interface, 2, NULL, bind_output);
    wl_global_create(dpy, &wl_seat_interface, 1, NULL, bind_seat);
    wl_global_create(dpy, &xdg_wm_base_interface, 1, NULL, bind_wm);
    src = wl_event_loop_add_timer(loop, tick, &src);
    wl_event_source_timer_update(src, 16);
    LOG("ready on %s, second configure %d ms after map", sock, delay_ms);
    wl_display_run(dpy);
    wl_display_destroy(dpy);
    return 0;
}
