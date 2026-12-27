#include "sholuna.h"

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

static int safe_xerror_handler(Display *d, XErrorEvent *e) {
    g_xerr_flag = 1;
    return 0;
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
        for (int y = 0; y < h; y++) {
            const uint8_t *src = (const uint8_t *)img->data + (size_t)y * (size_t)img->bytes_per_line;
            uint32_t *dst = (uint32_t *)(dst_base + (size_t)y * (size_t)dst_stride);
            memcpy(dst, src, (size_t)w * 4);
            for (int x = 0; x < w; x++) {
                dst[x] |= 0xFF000000U;
            }
        }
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
        XShmSegmentInfo shminfo;
        memset(&shminfo, 0, sizeof(shminfo));
        shminfo.shmid = -1;
        shminfo.shmaddr = (char *)-1;

        Visual *vis = DefaultVisual(dpy, scr);
        int depth = DefaultDepth(dpy, scr);
        XImage *img = XShmCreateImage(dpy, vis, (unsigned int)depth, ZPixmap,
                                      NULL, &shminfo, (unsigned int)w, (unsigned int)h);
        if (img) {
            size_t sz = (size_t)img->bytes_per_line * (size_t)img->height;
            shminfo.shmid = shmget(IPC_PRIVATE, sz, IPC_CREAT | 0600);
            if (shminfo.shmid >= 0) {
                shminfo.shmaddr = (char *)shmat(shminfo.shmid, NULL, 0);
                if (shminfo.shmaddr != (char *)-1) {
                    img->data = shminfo.shmaddr;
                    shminfo.readOnly = False;
                    if (XShmAttach(dpy, &shminfo)) {
                        XSync(dpy, False);
                        /* Mark for removal immediately so kernel cleans up even on crash */
                        shmctl(shminfo.shmid, IPC_RMID, NULL);
                        shminfo.shmid = -1;

                        if (!g_xerr_flag && XShmGetImage(dpy, root, img, x, y, AllPlanes)) {
                            XSync(dpy, False);
                            if (!g_xerr_flag) {
                                surf = ximage_to_cairo_rgb24(img, w, h);
                            }
                        }
                        XShmDetach(dpy, &shminfo);
                        XSync(dpy, False);
                    }
                    shmdt(shminfo.shmaddr);
                }
                if (shminfo.shmid >= 0) shmctl(shminfo.shmid, IPC_RMID, NULL);
            }
            img->data = NULL;
            XDestroyImage(img);
        }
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

static void winlist_push(WinRectList *list, Rect r, Rect bounds) {
    if (list->count >= MAX_WIN_RECTS) return;
    if (!rect_clip(&r, bounds)) return;
    /* Deduplicate identical rects */
    for (int i = 0; i < list->count; i++) {
        if (list->rects[i].x == r.x && list->rects[i].y == r.y &&
            list->rects[i].w == r.w && list->rects[i].h == r.h) {
            return;
        }
    }
    list->rects[list->count++] = r;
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

static void collect_child_rects(Display *dpy, Window w, int depth, Rect bounds, WinRectList *list) {
    if (depth > 2 || list->count >= MAX_WIN_RECTS) return;
    Window root_ret, parent_ret, *children = NULL;
    unsigned int nchildren = 0;
    g_xerr_flag = 0;
    if (!XQueryTree(dpy, w, &root_ret, &parent_ret, &children, &nchildren) || g_xerr_flag) {
        if (children) XFree(children);
        return;
    }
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
            winlist_push(list, cr, bounds);
            if (depth < 2 && cr.w > 60 && cr.h > 60) {
                collect_child_rects(dpy, c, depth + 1, bounds, list);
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

    Atom atom_stack = XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False);
    Atom atom_state = XInternAtom(dpy, "_NET_WM_STATE", False);
    Atom atom_hidden = XInternAtom(dpy, "_NET_WM_STATE_HIDDEN", False);
    Atom atom_type = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE", False);
    Atom atom_desktop = XInternAtom(dpy, "_NET_WM_WINDOW_TYPE_DESKTOP", False);
    Atom atom_extents = XInternAtom(dpy, "_NET_FRAME_EXTENTS", False);

    XErrorHandler old_handler = XSetErrorHandler(safe_xerror_handler);

    Atom type;
    int fmt;
    unsigned long nitems = 0, after = 0;
    unsigned char *data = NULL;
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

            Rect r = {
                rx - (int)el,
                ry - (int)et,
                attr.width + (int)el + (int)er,
                attr.height + (int)et + (int)eb
            };
            winlist_push(list, r, bounds);
            collect_child_rects(dpy, w, 1, bounds, list);
        }
        XFree(data);
    }

    /* Always include full screen as fallback */
    winlist_push(list, bounds, bounds);
    XSetErrorHandler(old_handler);
}

Rect capture_find_window_at(const WinRectList *list, int mx, int my, Rect screen_bounds) {
    Rect best = screen_bounds;
    int64_t best_area = (int64_t)screen_bounds.w * (int64_t)screen_bounds.h;
    bool found = false;
    for (int i = 0; i < list->count; i++) {
        const Rect *r = &list->rects[i];
        if (mx >= r->x && mx < r->x + r->w && my >= r->y && my < r->y + r->h) {
            int64_t area = (int64_t)r->w * (int64_t)r->h;
            /* Prefer smallest containing rect among visible candidates */
            if (!found || area < best_area) {
                best = *r;
                best_area = area;
                found = true;
            }
        }
    }
    return best;
}

/* ---- Snapshot History Ring (0 MB idle RAM, stored in $XDG_RUNTIME_DIR/sholuna-snaps/) ---- */
static void snap_path_for_idx(int idx, char *buf, size_t sz) {
    char dir[PATH_MAX - 32];
    config_get_runtime_dir("sholuna-snaps", dir, sizeof(dir));
    snprintf(buf, sz, "%s/snap_%d.png", dir, idx);
}

int snapshot_count(void) {
    int cnt = 0;
    for (int i = 0; i < MAX_SNAPSHOTS; i++) {
        char p[PATH_MAX];
        snap_path_for_idx(i, p, sizeof(p));
        struct stat st;
        if (stat(p, &st) == 0 && S_ISREG(st.st_mode)) cnt++;
        else break;
    }
    return cnt;
}

void snapshot_push_surface(cairo_surface_t *s) {
    if (!s) return;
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
}

cairo_surface_t *snapshot_load(int idx) {
    if (idx < 0 || idx >= MAX_SNAPSHOTS) return NULL;
    char p[PATH_MAX];
    snap_path_for_idx(idx, p, sizeof(p));
    cairo_surface_t *raw = png_load_file(p);
    if (!raw) return NULL;
    cairo_surface_t *rgb = surface_clone_rgb24(raw);
    cairo_surface_destroy(raw);
    return rgb;
}
