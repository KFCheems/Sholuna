#include "sholuna.h"

#include <limits.h>
#include <malloc.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ipc.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <unistd.h>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <X11/extensions/XShm.h>

static Display *g_xdisp = NULL;
static volatile int g_xerr_flag = 0;

static pthread_mutex_t g_shm_mu = PTHREAD_MUTEX_INITIALIZER;
static XShmSegmentInfo g_shm_cache = {0};
static Display *g_shm_dpy = NULL;
static size_t g_shm_cap = 0;
static bool g_shm_attached = false;
static bool g_shm_atexit_set = false;
static guint g_shm_idle_timer = 0;
static gint64 g_shm_last_use_us = 0;

static int safe_xerror_handler(Display *d, XErrorEvent *e) {
    (void)d; (void)e;
    g_xerr_flag = 1;
    return 0;
}

static void shm_detach_locked(void) {
    if (g_shm_attached && g_shm_dpy) {
        XErrorHandler old_h = XSetErrorHandler(safe_xerror_handler);
        g_xerr_flag = 0;
        XShmDetach(g_shm_dpy, &g_shm_cache);
        XSync(g_shm_dpy, False);
        XSetErrorHandler(old_h);
    }
    if (g_shm_cache.shmaddr && g_shm_cache.shmaddr != (char *)-1) {
        shmdt(g_shm_cache.shmaddr);
    }
    if (g_shm_cache.shmid >= 0 && g_shm_attached == false && g_shm_cap > 0) {
        shmctl(g_shm_cache.shmid, IPC_RMID, NULL);
    }
    memset(&g_shm_cache, 0, sizeof(g_shm_cache));
    g_shm_cache.shmid = -1;
    g_shm_cache.shmaddr = (char *)-1;
    g_shm_dpy = NULL;
    g_shm_cap = 0;
    g_shm_attached = false;
}

static gboolean shm_idle_release_cb(gpointer d) {
    (void)d;
    pthread_mutex_lock(&g_shm_mu);
    if (!g_shm_attached) {
        g_shm_idle_timer = 0;
        pthread_mutex_unlock(&g_shm_mu);
        return G_SOURCE_REMOVE;
    }
    gint64 idle_us = g_get_monotonic_time() - g_shm_last_use_us;
    if (idle_us < 4500000) {
        pthread_mutex_unlock(&g_shm_mu);
        return G_SOURCE_CONTINUE;
    }
    shm_detach_locked();
    g_shm_idle_timer = 0;
    pthread_mutex_unlock(&g_shm_mu);
    malloc_trim(0);
    return G_SOURCE_REMOVE;
}

void capture_cleanup_shm(void) {
    pthread_mutex_lock(&g_shm_mu);
    if (g_shm_idle_timer) {
        g_source_remove(g_shm_idle_timer);
        g_shm_idle_timer = 0;
    }
    shm_detach_locked();
    pthread_mutex_unlock(&g_shm_mu);
}

Display *capture_xdisplay(void) {
    if (!g_xdisp) {
        g_xdisp = XOpenDisplay(NULL);
    }
    return g_xdisp;
}

static uint32_t mask_shift_and_bits(unsigned long mask, int *shift) {
    int s = 0;
    if (mask == 0) {
        *shift = 0;
        return 0;
    }
    while ((mask & 1UL) == 0) {
        mask >>= 1;
        s++;
    }
    *shift = s;
    return (uint32_t)mask;
}

static cairo_surface_t *ximage_to_cairo_rgb24(XImage *img, int w, int h) {
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surf);
        return NULL;
    }
    cairo_surface_flush(surf);
    uint8_t *dst_base = cairo_image_surface_get_data(surf);
    int dst_stride = cairo_image_surface_get_stride(surf);

    bool fast_bgrx = (img->bits_per_pixel == 32 &&
                      img->byte_order == LSBFirst &&
                      img->red_mask == 0xFF0000UL &&
                      img->green_mask == 0x00FF00UL &&
                      img->blue_mask == 0x0000FFUL);

    if (fast_bgrx) {
        simd_bgrx_to_rgb24_opaque((const uint8_t *)img->data, dst_base, w, h,
                                  img->bytes_per_line, dst_stride);
    } else {
        int rs, gs, bs;
        uint32_t rm = mask_shift_and_bits(img->red_mask, &rs);
        uint32_t gm = mask_shift_and_bits(img->green_mask, &gs);
        uint32_t bm = mask_shift_and_bits(img->blue_mask, &bs);
        for (int y = 0; y < h; y++) {
            uint32_t *dst = (uint32_t *)(dst_base + (size_t)y * (size_t)dst_stride);
            for (int x = 0; x < w; x++) {
                unsigned long px = XGetPixel(img, x, y);
                uint32_t r = rm ? (uint32_t)(((px >> rs) & rm) * 255U / rm) : 0;
                uint32_t g = gm ? (uint32_t)(((px >> gs) & gm) * 255U / gm) : 0;
                uint32_t b = bm ? (uint32_t)(((px >> bs) & bm) * 255U / bm) : 0;
                dst[x] = 0xFF000000U | (r << 16) | (g << 8) | b;
            }
        }
    }

    cairo_surface_mark_dirty(surf);
    return surf;
}

cairo_surface_t *capture_region_shm(int x, int y, int w, int h) {
    Display *dpy = capture_xdisplay();
    if (!dpy || w <= 0 || h <= 0) return NULL;

    int scr = DefaultScreen(dpy);
    Window root = RootWindow(dpy, scr);
    int sw = DisplayWidth(dpy, scr);
    int sh = DisplayHeight(dpy, scr);

    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    if (w <= 0 || h <= 0) return NULL;

    cairo_surface_t *surf = NULL;
    XErrorHandler old_handler = XSetErrorHandler(safe_xerror_handler);
    g_xerr_flag = 0;

    if (XShmQueryExtension(dpy)) {
        Visual *vis = DefaultVisual(dpy, scr);
        int depth = DefaultDepth(dpy, scr);
        pthread_mutex_lock(&g_shm_mu);
        if (!g_shm_atexit_set) {
            g_shm_atexit_set = true;
            atexit(capture_cleanup_shm);
        }
        size_t need = (size_t)sw * (size_t)sh * 4u;
        size_t req = (size_t)w * (size_t)h * 4u;
        if (req > need) need = req;

        if (!g_shm_attached || g_shm_dpy != dpy || g_shm_cap < req) {
            shm_detach_locked();
            /* Allocate full-screen sized segment so any region size reuses 1 attach */
            XImage *probe = XShmCreateImage(dpy, vis, (unsigned int)depth, ZPixmap,
                                            NULL, &g_shm_cache, (unsigned int)sw, (unsigned int)sh);
            size_t alloc_sz = need;
            if (probe) {
                size_t psz = (size_t)probe->bytes_per_line * (size_t)probe->height;
                if (psz > alloc_sz) alloc_sz = psz;
                probe->data = NULL;
                XDestroyImage(probe);
            }
            g_shm_cache.shmid = shmget(IPC_PRIVATE, alloc_sz, IPC_CREAT | 0600);
            if (g_shm_cache.shmid >= 0) {
                g_shm_cache.shmaddr = (char *)shmat(g_shm_cache.shmid, NULL, 0);
                if (g_shm_cache.shmaddr != (char *)-1) {
                    g_shm_cache.readOnly = False;
                    if (XShmAttach(dpy, &g_shm_cache)) {
                        XSync(dpy, False);
                        /* Mark for kernel cleanup immediately so even crash leaks zero SHM */
                        shmctl(g_shm_cache.shmid, IPC_RMID, NULL);
                        g_shm_cache.shmid = -1;
                        if (!g_xerr_flag) {
                            g_shm_dpy = dpy;
                            g_shm_cap = alloc_sz;
                            g_shm_attached = true;
                        } else {
                            shm_detach_locked();
                        }
                    } else {
                        shmctl(g_shm_cache.shmid, IPC_RMID, NULL);
                        g_shm_cache.shmid = -1;
                        shmdt(g_shm_cache.shmaddr);
                        g_shm_cache.shmaddr = (char *)-1;
                    }
                } else {
                    shmctl(g_shm_cache.shmid, IPC_RMID, NULL);
                    g_shm_cache.shmid = -1;
                }
            }
        }

        if (g_shm_attached && g_shm_dpy == dpy) {
            XImage *img = XShmCreateImage(dpy, vis, (unsigned int)depth, ZPixmap,
                                          g_shm_cache.shmaddr, &g_shm_cache,
                                          (unsigned int)w, (unsigned int)h);
            if (img) {
                size_t imgsz = (size_t)img->bytes_per_line * (size_t)img->height;
                if (imgsz <= g_shm_cap) {
                    if (!g_xerr_flag && XShmGetImage(dpy, root, img, x, y, AllPlanes) && !g_xerr_flag) {
                        surf = ximage_to_cairo_rgb24(img, w, h);
                    }
                }
                img->data = NULL;
                XDestroyImage(img);
            }
            g_shm_last_use_us = g_get_monotonic_time();
            if (!g_app.headless_mode && g_shm_idle_timer == 0) {
                g_shm_idle_timer = g_timeout_add_seconds(5, shm_idle_release_cb, NULL);
            }
        }
        pthread_mutex_unlock(&g_shm_mu);
    }

    if (!surf) {
        g_xerr_flag = 0;
        XImage *img = XGetImage(dpy, root, x, y, (unsigned int)w, (unsigned int)h,
                                AllPlanes, ZPixmap);
        if (img && !g_xerr_flag) {
            surf = ximage_to_cairo_rgb24(img, w, h);
        }
        if (img) XDestroyImage(img);
    }

    XSetErrorHandler(old_handler);
    return surf;
}

cairo_surface_t *capture_screen_shm(Rect *out_bounds) {
    Display *dpy = capture_xdisplay();
    if (!dpy) return NULL;
    int scr = DefaultScreen(dpy);
    int sw = DisplayWidth(dpy, scr);
    int sh = DisplayHeight(dpy, scr);
    if (out_bounds) {
        out_bounds->x = 0;
        out_bounds->y = 0;
        out_bounds->w = sw;
        out_bounds->h = sh;
    }
    return capture_region_shm(0, 0, sw, sh);
}

static bool rect_clip(Rect *r, Rect bounds) {
    int x1 = r->x < bounds.x ? bounds.x : r->x;
    int y1 = r->y < bounds.y ? bounds.y : r->y;
    int x2 = (r->x + r->w) > (bounds.x + bounds.w) ? (bounds.x + bounds.w) : (r->x + r->w);
    int y2 = (r->y + r->h) > (bounds.y + bounds.h) ? (bounds.y + bounds.h) : (r->y + r->h);
    if (x2 - x1 < 8 || y2 - y1 < 8) return false;
    r->x = x1;
    r->y = y1;
    r->w = x2 - x1;
    r->h = y2 - y1;
    return true;
}

static void winlist_push_ex(WinRectList *list, Rect r, Rect clip_bounds, int z_group,
                            bool is_child, int16_t fl, int16_t fr, int16_t ft, int16_t fb) {
    if (list->count >= MAX_WIN_RECTS) return;
    int orig_x = r.x, orig_y = r.y, orig_w = r.w, orig_h = r.h;
    if (!rect_clip(&r, clip_bounds)) return;
    if (fl > 0) { int cut = r.x - orig_x; if (cut > 0) fl = (int16_t)(fl > cut ? fl - cut : 0); }
    if (fr > 0) { int cut = (orig_x + orig_w) - (r.x + r.w); if (cut > 0) fr = (int16_t)(fr > cut ? fr - cut : 0); }
    if (ft > 0) { int cut = r.y - orig_y; if (cut > 0) ft = (int16_t)(ft > cut ? ft - cut : 0); }
    if (fb > 0) { int cut = (orig_y + orig_h) - (r.y + r.h); if (cut > 0) fb = (int16_t)(fb > cut ? fb - cut : 0); }
    /* Deduplicate identical rects within the same Z-group */
    for (int i = 0; i < list->count; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->z_group == z_group && e->is_child == is_child &&
            e->rect.x == r.x && e->rect.y == r.y &&
            e->rect.w == r.w && e->rect.h == r.h) {
            return;
        }
    }
    WinRectEntry *ent = &list->items[list->count++];
    ent->rect = r;
    ent->z_group = z_group;
    ent->is_child = is_child;
    ent->frame_l = fl; ent->frame_r = fr; ent->frame_t = ft; ent->frame_b = fb;
}

static void winlist_push(WinRectList *list, Rect r, Rect clip_bounds, int z_group, bool is_child) {
    winlist_push_ex(list, r, clip_bounds, z_group, is_child, 0, 0, 0, 0);
}

static bool win_get_cardinal_prop(Display *dpy, Window w, Atom prop, unsigned long *out_val) {
    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
    g_xerr_flag = 0;
    if (XGetWindowProperty(dpy, w, prop, 0, 1, False, XA_CARDINAL,
                           &type, &fmt, &nitems, &after, &data) != Success || !data) {
        return false;
    }
    bool ok = false;
    if (!g_xerr_flag && fmt == 32 && nitems >= 1) {
        *out_val = *(unsigned long *)data;
        ok = true;
    }
    XFree(data);
    return ok;
}

static bool win_has_atom_prop(Display *dpy, Window w, Atom prop, Atom target) {
    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
    g_xerr_flag = 0;
    if (XGetWindowProperty(dpy, w, prop, 0, 32, False, XA_ATOM,
                           &type, &fmt, &nitems, &after, &data) != Success || !data) {
        return false;
    }
    bool found = false;
    if (!g_xerr_flag && fmt == 32) {
        Atom *atoms = (Atom *)data;
        for (unsigned long i = 0; i < nitems; i++) {
            if (atoms[i] == target) {
                found = true;
                break;
            }
        }
    }
    XFree(data);
    return found;
}

static void collect_child_rects(Display *dpy, Window w, int depth, Rect parent_frame,
                                Rect bounds, int z_group, WinRectList *list) {
    if (depth > 2 || list->count >= MAX_WIN_RECTS) return;
    Window root_ret, parent_ret, *children = NULL;
    unsigned int nchildren = 0;
    g_xerr_flag = 0;
    if (!XQueryTree(dpy, w, &root_ret, &parent_ret, &children, &nchildren) || g_xerr_flag) {
        if (children) XFree(children);
        return;
    }
    Rect clip_rect = parent_frame;
    if (!rect_clip(&clip_rect, bounds)) {
        if (children) XFree(children);
        return;
    }
    int64_t parent_area = (int64_t)clip_rect.w * (int64_t)clip_rect.h;
    for (int i = (int)nchildren - 1; i >= 0 && list->count < MAX_WIN_RECTS; i--) {
        Window c = children[i];
        if (app_is_own_window(c)) continue;
        XWindowAttributes attr;
        g_xerr_flag = 0;
        if (!XGetWindowAttributes(dpy, c, &attr) || g_xerr_flag) continue;
        if (attr.map_state != IsViewable || attr.class != InputOutput) continue;
        if (attr.width < 24 || attr.height < 24) continue;
        int rx = 0, ry = 0;
        Window dummy;
        g_xerr_flag = 0;
        if (XTranslateCoordinates(dpy, c, root_ret, 0, 0, &rx, &ry, &dummy) && !g_xerr_flag) {
            Rect cr = {rx, ry, attr.width, attr.height};
            if (!rect_clip(&cr, clip_rect)) continue;
            int64_t carea = (int64_t)cr.w * (int64_t)cr.h;
            if (parent_area > 0 && carea <= parent_area * 96 / 100) {
                winlist_push(list, cr, clip_rect, z_group, true);
            }
            if (depth < 2 && cr.w > 60 && cr.h > 60) {
                collect_child_rects(dpy, c, depth + 1, cr, bounds, z_group, list);
            }
        }
    }
    if (children) XFree(children);
}

void capture_list_window_rects(WinRectList *list) {
    list->count = 0;
    Display *dpy = capture_xdisplay();
    if (!dpy) return;

    int scr = DefaultScreen(dpy);
    Window root = RootWindow(dpy, scr);
    Rect bounds = {0, 0, DisplayWidth(dpy, scr), DisplayHeight(dpy, scr)};

    static Display *s_atom_dpy = NULL;
    static Atom atom_stack = None, atom_state = None, atom_hidden = None, atom_type = None;
    static Atom atom_desktop = None, atom_extents = None, atom_gtk_extents = None;
    static Atom atom_cur_desk = None, atom_win_desk = None;
    if (s_atom_dpy != dpy) {
        s_atom_dpy = dpy;
        atom_stack = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
        atom_state = XInternAtom(dpy, "_NET_WM_STATE", False);
        atom_hidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
        atom_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
        atom_desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
        atom_extents = XInternAtom(dpy, "_NET_FRAME_EXTENTS", False);
        atom_gtk_extents = XInternAtom(dpy, "_GTK_FRAME_EXTENTS", False);
        atom_cur_desk = XInternAtom(dpy, "_NET_CURRENT_DESKTOP", False);
        atom_win_desk = XInternAtom(dpy, "_NET_WM_DESKTOP", False);
    }

    XErrorHandler old_handler = XSetErrorHandler(safe_xerror_handler);

    unsigned long cur_desk_val = 0;
    long cur_desk = win_get_cardinal_prop(dpy, root, atom_cur_desk, &cur_desk_val)
                        ? (long)cur_desk_val : -1;

    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
    int next_group = 0;
    g_xerr_flag = 0;
    if (XGetWindowProperty(dpy, root, atom_stack, 0, 1024, False, XA_WINDOW,
                           &type, &fmt, &nitems, &after, &data) == Success && data && !g_xerr_flag) {
        Window *wins = (Window *)data;
        /* Iterate top-to-bottom */
        for (int i = (int)nitems - 1; i >= 0 && list->count < MAX_WIN_RECTS; i--) {
            Window w = wins[i];
            if (app_is_own_window(w)) continue;
            if (win_has_atom_prop(dpy, w, atom_state, atom_hidden)) continue;
            if (win_has_atom_prop(dpy, w, atom_type, atom_desktop)) continue;

            if (cur_desk >= 0) {
                unsigned long win_desk = 0;
                if (win_get_cardinal_prop(dpy, w, atom_win_desk, &win_desk) &&
                    win_desk != (unsigned long)cur_desk && win_desk != 0xFFFFFFFFUL) {
                    continue;
                }
            }

            XWindowAttributes attr;
            g_xerr_flag = 0;
            if (!XGetWindowAttributes(dpy, w, &attr) || g_xerr_flag) continue;
            if (attr.map_state != IsViewable || attr.width < 16 || attr.height < 16) continue;

            int rx = 0, ry = 0;
            Window dummy;
            g_xerr_flag = 0;
            if (!XTranslateCoordinates(dpy, w, root, 0, 0, &rx, &ry, &dummy) || g_xerr_flag) continue;

            long el = 0, er = 0, et = 0, eb = 0;
            Atom etype;
            int efmt;
            unsigned long en = 0, eafter = 0;
            unsigned char *edata = NULL;
            g_xerr_flag = 0;
            if (XGetWindowProperty(dpy, w, atom_extents, 0, 4, False, XA_CARDINAL,
                                   &etype, &efmt, &en, &eafter, &edata) == Success && edata) {
                if (!g_xerr_flag && efmt == 32 && en == 4) {
                    long *ex = (long *)edata;
                    el = ex[0]; er = ex[1]; et = ex[2]; eb = ex[3];
                }
                XFree(edata);
            }

            int vis_w = attr.width, vis_h = attr.height;
            /* Trim invisible client-side-decoration shadows declared via _GTK_FRAME_EXTENTS */
            if (el == 0 && er == 0 && et == 0 && eb == 0) {
                long gl = 0, gr = 0, gt = 0, gb = 0;
                unsigned char *gdata = NULL;
                en = 0; eafter = 0; edata = NULL;
                g_xerr_flag = 0;
                if (XGetWindowProperty(dpy, w, atom_gtk_extents, 0, 4, False, XA_CARDINAL,
                                       &etype, &efmt, &en, &eafter, &gdata) == Success && gdata) {
                    if (!g_xerr_flag && efmt == 32 && en == 4) {
                        long *gx = (long *)gdata;
                        gl = gx[0]; gr = gx[1]; gt = gx[2]; gb = gx[3];
                    }
                    XFree(gdata);
                }
                if (gl >= 0 && gr >= 0 && gt >= 0 && gb >= 0 &&
                    gl <= 128 && gr <= 128 && gt <= 128 && gb <= 128 &&
                    attr.width > gl + gr + 32 && attr.height > gt + gb + 32) {
                    rx += (int)gl;
                    ry += (int)gt;
                    vis_w = attr.width - (int)gl - (int)gr;
                    vis_h = attr.height - (int)gt - (int)gb;
                }
            }

            Rect client = { rx, ry, vis_w, vis_h };
            Rect r = {
                rx - (int)el,
                ry - (int)et,
                vis_w + (int)el + (int)er,
                vis_h + (int)et + (int)eb
            };
            if (!rect_clip(&r, bounds)) continue;
            int z_group = next_group++;
            winlist_push_ex(list, r, bounds, z_group, false,
                            (int16_t)el, (int16_t)er, (int16_t)et, (int16_t)eb);
            Rect client_clip = client;
            if ((el + er >= 4 || et >= 12 || eb >= 4) && rect_clip(&client_clip, r)) {
                winlist_push(list, client_clip, r, z_group, true);
            } else {
                client_clip = r;
            }
            collect_child_rects(dpy, w, 1, client_clip, bounds, z_group, list);
        }
        XFree(data);
    }

    /* Always include full screen as fallback */
    winlist_push(list, bounds, bounds, INT_MAX, false);
    XSetErrorHandler(old_handler);
}

typedef struct {
    Rect rect;
    int64_t area;
    bool is_top;
} RectArea;

static int cmp_rect_area(const void *a, const void *b) {
    const RectArea *ra = (const RectArea *)a;
    const RectArea *rb = (const RectArea *)b;
    if (ra->area != rb->area) return (ra->area > rb->area) - (ra->area < rb->area);
    /* Equal area: prefer child before parent */
    return (int)ra->is_top - (int)rb->is_top;
}

static bool rect_near_equal(const Rect *a, const Rect *b, int tol) {
    return abs(a->x - b->x) <= tol && abs(a->y - b->y) <= tol &&
           abs(a->w - b->w) <= tol && abs(a->h - b->h) <= tol;
}

int capture_get_window_stack_ex(const WinRectList *list, int mx, int my, Rect screen_bounds,
                                Rect *out_stack, int max_stack,
                                int *out_default_level, int *out_win_level) {
    if (out_default_level) *out_default_level = 0;
    if (out_win_level) *out_win_level = -1;
    if (!out_stack || max_stack <= 0) return 0;
    if (!list || list->count <= 0) {
        out_stack[0] = screen_bounds;
        return 1;
    }

    /* Step 1: find topmost visible top-level window (minimum z_group) containing (mx, my) */
    int top_group = INT_MAX;
    Rect top_win = screen_bounds;
    int top_fl = 0, top_fr = 0, top_ft = 0, top_fb = 0;
    bool found_top = false;
    for (int i = 0; i < list->count; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->is_child) continue;
        const Rect *r = &e->rect;
        if (mx >= r->x && mx < r->x + r->w && my >= r->y && my < r->y + r->h) {
            if (!found_top || e->z_group < top_group) {
                top_group = e->z_group;
                top_win = *r;
                top_fl = e->frame_l; top_fr = e->frame_r;
                top_ft = e->frame_t; top_fb = e->frame_b;
                found_top = true;
            }
        }
    }
    if (!found_top) {
        out_stack[0] = screen_bounds;
        return 1;
    }

    /* Step 2: gather all entries belonging to top_group containing (mx, my) */
    RectArea cands[128];
    int nc = 0;
    for (int i = 0; i < list->count && nc < 128; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->z_group != top_group) continue;
        const Rect *r = &e->rect;
        if (mx >= r->x && mx < r->x + r->w && my >= r->y && my < r->y + r->h) {
            cands[nc].rect = *r;
            cands[nc].area = (int64_t)r->w * (int64_t)r->h;
            cands[nc].is_top = !e->is_child;
            nc++;
        }
    }
    if (nc == 0) {
        cands[0].rect = top_win;
        cands[0].area = (int64_t)top_win.w * (int64_t)top_win.h;
        cands[0].is_top = true;
        nc = 1;
    }

    qsort(cands, (size_t)nc, sizeof(RectArea), cmp_rect_area);

    int out_n = 0;
    int win_idx = -1;
    for (int i = 0; i < nc && out_n < max_stack; i++) {
        const Rect *r = &cands[i].rect;
        bool dup = false;
        int dup_idx = -1;
        for (int k = 0; k < out_n; k++) {
            if (rect_near_equal(&out_stack[k], r, 4)) {
                dup = true;
                dup_idx = k;
                break;
            }
        }
        if (dup) {
            if (cands[i].is_top) {
                out_stack[dup_idx] = top_win;
                win_idx = dup_idx;
            }
            continue;
        }
        if (cands[i].is_top) win_idx = out_n;
        out_stack[out_n++] = *r;
    }

    if (out_n < max_stack) {
        int64_t sarea = (int64_t)screen_bounds.w * (int64_t)screen_bounds.h;
        int64_t larea = out_n > 0 ? (int64_t)out_stack[out_n - 1].w * (int64_t)out_stack[out_n - 1].h : 0;
        if (out_n == 0 || sarea > larea + 100) {
            out_stack[out_n++] = screen_bounds;
        }
    }

    /* Step 3: Window-Edge & Titlebar Whole-Window Snap */
    int def_idx = 0;
    if (win_idx >= 0 && top_group != INT_MAX) {
        int dl = mx - top_win.x;
        int dr = (top_win.x + top_win.w - 1) - mx;
        int dt = my - top_win.y;
        int db = (top_win.y + top_win.h - 1) - my;
        bool is_normal = (top_win.w >= 180 && top_win.h >= 120);
        int edge = is_normal ? 10 : 3;
        int el_z = (top_fl > 0 && top_fl + 4 > edge) ? (top_fl + 4) : edge;
        int er_z = (top_fr > 0 && top_fr + 4 > edge) ? (top_fr + 4) : edge;
        int eb_z = (top_fb > 0 && top_fb + 4 > edge) ? (top_fb + 4) : edge;
        int et_z = (top_ft > edge) ? top_ft : edge;
        bool on_rail = (dl < el_z || dr < er_z || db < eb_z || dt < et_z);
        bool on_csd_titlebar = false;
        if (!on_rail && is_normal && top_ft == 0 && dt < 40 && win_idx > 0) {
            /* Keep compact titlebar buttons/icons selectable; blank titlebar selects whole window */
            if (!(out_stack[0].w <= 240 && out_stack[0].h <= 46)) on_csd_titlebar = true;
        }
        if (on_rail || on_csd_titlebar) def_idx = win_idx;
    }

    if (out_default_level) *out_default_level = def_idx;
    if (out_win_level) *out_win_level = win_idx;
    return out_n;
}

int capture_get_window_stack_at(const WinRectList *list, int mx, int my, Rect screen_bounds,
                                Rect *out_stack, int max_stack) {
    return capture_get_window_stack_ex(list, mx, my, screen_bounds, out_stack, max_stack, NULL, NULL);
}

Rect capture_find_window_at(const WinRectList *list, int mx, int my, Rect screen_bounds) {
    Rect stack[32];
    int def_lvl = 0;
    int n = capture_get_window_stack_ex(list, mx, my, screen_bounds, stack, 32, &def_lvl, NULL);
    if (n <= 0) return screen_bounds;
    if (def_lvl < 0) def_lvl = 0;
    if (def_lvl >= n) def_lvl = n - 1;
    return stack[def_lvl];
}

/* ---- Snapshot History Ring (0 MB idle RAM, stored in $XDG_RUNTIME_DIR/sholuna-snaps/) ---- */
static GMutex g_snap_mtx;

static void snap_path_for_idx(int idx, char *buf, size_t sz) {
    char dir[PATH_MAX - 32];
    config_get_runtime_dir("sholuna-snaps", dir, sizeof(dir));
    snprintf(buf, sz, "%s/snap_%d.png", dir, idx);
}

int snapshot_count(void) {
    g_mutex_lock(&g_snap_mtx);
    int cnt = 0;
    for (int i = 0; i < MAX_SNAPSHOTS; i++) {
        char p[PATH_MAX];
        snap_path_for_idx(i, p, sizeof(p));
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) cnt++;
        else break;
    }
    g_mutex_unlock(&g_snap_mtx);
    return cnt;
}

void snapshot_push_surface(cairo_surface_t *s) {
    if (!s) return;
    g_mutex_lock(&g_snap_mtx);
    /* Shift older snapshots: 3->4, 2->3, 1->2, 0->1 */
    for (int i = MAX_SNAPSHOTS - 1; i > 0; i--) {
        char oldp[PATH_MAX], newp[PATH_MAX];
        snap_path_for_idx(i - 1, oldp, sizeof(oldp));
        snap_path_for_idx(i, newp, sizeof(newp));
        struct stat st;
        if (stat(oldp, &st) == 0) rename(oldp, newp);
    }
    char p0[PATH_MAX];
    snap_path_for_idx(0, p0, sizeof(p0));
    png_save_surface(s, p0, 1, 96);
    g_mutex_unlock(&g_snap_mtx);
}

static gpointer snap_thread_fn(gpointer d) {
    cairo_surface_t *copy = (cairo_surface_t *)d;
    snapshot_push_surface(copy);
    cairo_surface_destroy(copy);
    malloc_trim(0);
    return NULL;
}

void snapshot_push_surface_async(cairo_surface_t *s) {
    if (!s) return;
    cairo_surface_flush(s);
    cairo_surface_t *ref = cairo_surface_reference(s);
    GThread *th = g_thread_new("snap-save", snap_thread_fn, ref);
    g_thread_unref(th);
}

cairo_surface_t *snapshot_load(int idx) {
    if (idx < 0 || idx >= MAX_SNAPSHOTS) return NULL;
    g_mutex_lock(&g_snap_mtx);
    char p[PATH_MAX];
    snap_path_for_idx(idx, p, sizeof(p));
    cairo_surface_t *raw = png_load_file(p);
    g_mutex_unlock(&g_snap_mtx);
    if (!raw) return NULL;
    cairo_surface_t *rgb = surface_clone_rgb24(raw);
    cairo_surface_destroy(raw);
    return rgb;
}
