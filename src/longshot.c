#include "sholuna.h"

#include <gdk/gdkx.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/extensions/XTest.h>

#define SIG_BINS 32

bool stitcher_init(ScrollStitcher *st, int w, int max_h) {
    memset(st, 0, sizeof(*st));
    if (w <= 0 || max_h <= 0) return false;
    st->w = w; st->max_h = max_h;
    st->cap_h = max_h < 4096 ? max_h : 4096;
    st->rgb = malloc((size_t)w * (size_t)st->cap_h * 3);
    return st->rgb != NULL;
}

void stitcher_free(ScrollStitcher *st) {
    if (!st) return;
    free(st->rgb); free(st->prev_rgb); free(st->top_static_rgb); free(st->bot_static_rgb);
    memset(st, 0, sizeof(*st));
}

static bool stitcher_ensure_cap(ScrollStitcher *st, int need_h) {
    if (need_h > st->max_h) return false;
    if (need_h <= st->cap_h) return true;
    int ncap = st->cap_h * 2;
    if (ncap < need_h) ncap = need_h;
    if (ncap > st->max_h) ncap = st->max_h;
    uint8_t *nb = realloc(st->rgb, (size_t)st->w * (size_t)ncap * 3);
    if (!nb) return false;
    st->rgb = nb; st->cap_h = ncap;
    return true;
}

static double row_mean_diff(const uint8_t *a, const uint8_t *b, int x0, int x1) {
    if (x1 <= x0) return 0.0;
    uint64_t sum = 0;
    for (int x = x0; x < x1; x++) {
        int i = x * 3;
        sum += (uint64_t)abs((int)a[i] - (int)b[i]);
        sum += (uint64_t)abs((int)a[i + 1] - (int)b[i + 1]);
        sum += (uint64_t)abs((int)a[i + 2] - (int)b[i + 2]);
    }
    return (double)sum / (double)((x1 - x0) * 3);
}

static void compute_row_sig(const uint8_t *row, int x0, int x1, uint8_t sig[SIG_BINS]) {
    int span = x1 - x0;
    if (span <= 0) { memset(sig, 0, SIG_BINS); return; }
    for (int b = 0; b < SIG_BINS; b++) {
        int bx0 = x0 + (b * span) / SIG_BINS;
        int bx1 = x0 + ((b + 1) * span) / SIG_BINS;
        if (bx1 <= bx0) bx1 = bx0 + 1;
        uint32_t sum = 0;
        for (int x = bx0; x < bx1; x++) {
            const uint8_t *p = row + x * 3;
            sum += (uint32_t)((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
        }
        sig[b] = (uint8_t)(sum / (uint32_t)(bx1 - bx0));
    }
}

static double sig_diff(const uint8_t *a, const uint8_t *b, int rows) {
    uint64_t sum = 0;
    int total = rows * SIG_BINS;
    for (int i = 0; i < total; i++) sum += (uint64_t)abs((int)a[i] - (int)b[i]);
    return (double)sum / (double)total;
}

static double strip_full_sad(const uint8_t *canvas, int canvas_w, int cy,
                             const uint8_t *frame, int fy, int x0, int x1, int strip_h) {
    uint64_t sum = 0;
    int cols = x1 - x0;
    size_t rowbytes = (size_t)canvas_w * 3;
    for (int r = 0; r < strip_h; r++) {
        const uint8_t *ca = canvas + (size_t)(cy + r) * rowbytes + (size_t)x0 * 3;
        const uint8_t *fr = frame + (size_t)(fy + r) * rowbytes + (size_t)x0 * 3;
        for (int x = 0; x < cols * 3; x++) sum += (uint64_t)abs((int)ca[x] - (int)fr[x]);
    }
    return (double)sum / (double)((size_t)strip_h * (size_t)cols * 3);
}

int stitcher_add_frame(ScrollStitcher *st, const uint8_t *rgb24, int h) {
    if (!st || !st->rgb || !rgb24 || h < 20) return -1;
    size_t rowbytes = (size_t)st->w * 3;
    size_t frame_bytes = rowbytes * (size_t)h;

    if (st->frame_count == 0) {
        if (!stitcher_ensure_cap(st, h)) return -1;
        memcpy(st->rgb, rgb24, frame_bytes);
        st->h = h;
        st->prev_rgb = malloc(frame_bytes);
        if (st->prev_rgb) memcpy(st->prev_rgb, rgb24, frame_bytes);
        st->frame_count = 1;
        return h;
    }

    int ml = st->w >= 100 ? 16 : 2;
    int mr = st->w >= 100 ? 22 : 2;
    int x0 = ml, x1 = st->w - mr;
    if (x1 <= x0 + 8) { x0 = 0; x1 = st->w; }

    if (st->prev_rgb) {
        int diff_rows = 0;
        for (int y = 0; y < h; y += (h > 200 ? 2 : 1)) {
            if (row_mean_diff(st->prev_rgb + (size_t)y * rowbytes,
                              rgb24 + (size_t)y * rowbytes, x0, x1) > 1.5) {
                if (++diff_rows > 2) break;
            }
        }
        if (diff_rows == 0) return 0;
    }

    if (!st->static_locked && st->prev_rgb) {
        int top_s = 0, max_top = h / 3;
        while (top_s < max_top &&
               row_mean_diff(st->prev_rgb + (size_t)top_s * rowbytes,
                             rgb24 + (size_t)top_s * rowbytes, x0, x1) < 1.5) top_s++;
        int bot_s = 0, max_bot = h / 3;
        while (bot_s < max_bot &&
               row_mean_diff(st->prev_rgb + (size_t)(h - 1 - bot_s) * rowbytes,
                             rgb24 + (size_t)(h - 1 - bot_s) * rowbytes, x0, x1) < 1.5) bot_s++;
        if (top_s + bot_s < (h * 2) / 3) {
            st->top_static = top_s; st->bot_static = bot_s;
            if (top_s > 0) {
                st->top_static_rgb = malloc(rowbytes * (size_t)top_s);
                if (st->top_static_rgb) memcpy(st->top_static_rgb, rgb24, rowbytes * (size_t)top_s);
            }
            if (bot_s > 0) {
                st->bot_static_rgb = malloc(rowbytes * (size_t)bot_s);
                if (st->bot_static_rgb) {
                    memcpy(st->bot_static_rgb, rgb24 + rowbytes * (size_t)(h - bot_s), rowbytes * (size_t)bot_s);
                }
                if (st->h > bot_s) st->h -= bot_s;
            }
            st->static_locked = true;
        }
    }

    int content_h = h - st->top_static - st->bot_static;
    if (content_h < 24) return -1;

    int T = content_h / 4;
    if (T < 24) T = 24;
    if (T > 48) T = 48;
    if (T > content_h - 8) T = content_h - 8;

    int min_dy = 8;
    int max_dy = (int)(content_h * 0.85);
    if (max_dy > content_h - T) max_dy = content_h - T;
    if (max_dy > st->h - st->top_static - T) max_dy = st->h - st->top_static - T;

    /* Stage 1: Forward downward scroll match */
    if (max_dy >= min_dy) {
        int canvas_ty = st->h - T;
        uint8_t *t_sig = malloc((size_t)T * SIG_BINS);
        uint8_t *f_sig = malloc((size_t)content_h * SIG_BINS);
        if (t_sig && f_sig) {
            for (int r = 0; r < T; r++) compute_row_sig(st->rgb + (size_t)(canvas_ty + r) * rowbytes, x0, x1, t_sig + r * SIG_BINS);
            for (int r = 0; r < content_h; r++) compute_row_sig(rgb24 + (size_t)(st->top_static + r) * rowbytes, x0, x1, f_sig + r * SIG_BINS);

            typedef struct { int dy; double err; } Cand;
            Cand top6[6];
            for (int i = 0; i < 6; i++) { top6[i].dy = -1; top6[i].err = 1e9; }
            for (int dy = min_dy; dy <= max_dy; dy++) {
                int fy_rel = content_h - T - dy;
                if (fy_rel < 0) continue;
                double e = sig_diff(t_sig, f_sig + (size_t)fy_rel * SIG_BINS, T);
                if (e < top6[5].err) {
                    top6[5].dy = dy; top6[5].err = e;
                    for (int k = 5; k > 0 && top6[k].err < top6[k - 1].err; k--) {
                        Cand tmp = top6[k]; top6[k] = top6[k - 1]; top6[k - 1] = tmp;
                    }
                }
            }
            free(t_sig); free(f_sig);

            int best_dy = -1; double best_sad = 1e9;
            for (int i = 0; i < 6; i++) {
                if (top6[i].dy < 0) continue;
                int fy = st->top_static + (content_h - T - top6[i].dy);
                double sad = strip_full_sad(st->rgb, st->w, canvas_ty, rgb24, fy, x0, x1, T);
                if (sad < best_sad) { best_sad = sad; best_dy = top6[i].dy; }
            }
            if (best_dy >= min_dy && best_sad < 7.0) {
                if (!stitcher_ensure_cap(st, st->h + best_dy)) return -1;
                int append_src_y = h - st->bot_static - best_dy;
                memcpy(st->rgb + (size_t)st->h * rowbytes,
                       rgb24 + (size_t)append_src_y * rowbytes, rowbytes * (size_t)best_dy);
                st->h += best_dy;
                if (st->bot_static > 0 && st->bot_static_rgb) {
                    memcpy(st->bot_static_rgb, rgb24 + rowbytes * (size_t)(h - st->bot_static), rowbytes * (size_t)st->bot_static);
                }
                if (st->prev_rgb) memcpy(st->prev_rgb, rgb24, frame_bytes);
                st->frame_count++;
                return best_dy;
            }
        } else {
            free(t_sig); free(f_sig);
        }
    }

    /* Stage 2: Scroll-back auto-trim (if user scrolled back up, trim canvas cleanly!) */
    int min_canvas_y = st->top_static;
    int search_start = st->h - content_h - content_h;
    if (search_start < min_canvas_y) search_start = min_canvas_y;
    int search_end = st->h - content_h - 4;
    if (search_end >= search_start) {
        int srows = search_end - search_start + T + 1;
        uint8_t *ftop_sig = malloc((size_t)T * SIG_BINS);
        uint8_t *c_sig = malloc((size_t)srows * SIG_BINS);
        if (ftop_sig && c_sig) {
            for (int r = 0; r < T; r++) compute_row_sig(rgb24 + (size_t)(st->top_static + r) * rowbytes, x0, x1, ftop_sig + r * SIG_BINS);
            for (int r = 0; r < srows && (search_start + r) < st->h; r++) {
                compute_row_sig(st->rgb + (size_t)(search_start + r) * rowbytes, x0, x1, c_sig + r * SIG_BINS);
            }
            int best_cy = -1; double best_sad = 1e9;
            for (int cy = search_start; cy <= search_end; cy++) {
                double se = sig_diff(ftop_sig, c_sig + (size_t)(cy - search_start) * SIG_BINS, T);
                if (se < 8.0) {
                    double sad = strip_full_sad(st->rgb, st->w, cy, rgb24, st->top_static, x0, x1, T);
                    if (sad < best_sad) { best_sad = sad; best_cy = cy; }
                }
            }
            free(ftop_sig); free(c_sig);
            if (best_cy >= min_canvas_y && best_sad < 5.0) {
                int new_h = best_cy + content_h;
                if (new_h >= st->top_static + content_h && new_h < st->h) {
                    st->h = new_h;
                    if (st->prev_rgb) memcpy(st->prev_rgb, rgb24, frame_bytes);
                    return -2; /* trimmed overshoot */
                }
            }
        } else {
            free(ftop_sig); free(c_sig);
        }
    }

    if (st->prev_rgb) memcpy(st->prev_rgb, rgb24, frame_bytes);
    return -1;
}

cairo_surface_t *stitcher_finalize_surface(const ScrollStitcher *st) {
    if (!st || !st->rgb || st->w <= 0 || st->h <= 0) return NULL;
    int add_bot = (st->static_locked && st->bot_static > 0 && st->bot_static_rgb) ? st->bot_static : 0;
    int total_h = st->h + add_bot;
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, st->w, total_h);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(surf); return NULL; }
    cairo_surface_flush(surf);
    uint8_t *dst_base = cairo_image_surface_get_data(surf);
    int dst_stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < total_h; y++) {
        const uint8_t *src = (y < st->h)
            ? (st->rgb + (size_t)y * (size_t)st->w * 3)
            : (st->bot_static_rgb + (size_t)(y - st->h) * (size_t)st->w * 3);
        uint32_t *dst = (uint32_t *)(dst_base + (size_t)y * (size_t)dst_stride);
        for (int x = 0; x < st->w; x++) {
            dst[x] = 0xFF000000U | ((uint32_t)src[x * 3] << 16) |
                     ((uint32_t)src[x * 3 + 1] << 8) | src[x * 3 + 2];
        }
    }
    cairo_surface_mark_dirty(surf);
    return surf;
}

/* ---- Interactive Long Screenshot UI + Live Side Thumbnail Preview ---- */
typedef struct {
    Rect rect;
    GtkWidget *border_win;
    GtkWidget *hud_win;
    GtkWidget *preview_win;
    GtkWidget *preview_area;
    GtkWidget *lbl_info;
    GtkWidget *btn_auto;
    ScrollStitcher st;
    uint8_t *scratch_rgb;
    guint poll_timer;
    guint scroll_timer;
    bool auto_scrolling;
    int same_streak;
} LongShotState;

static LongShotState g_ls;

static void surface_to_rgb24(cairo_surface_t *surf, uint8_t *out_rgb) {
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf), h = cairo_image_surface_get_height(surf);
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < h; y++) {
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        uint8_t *d = out_rgb + (size_t)y * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];
            d[x * 3] = (uint8_t)((px >> 16) & 0xFF);
            d[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFF);
            d[x * 3 + 2] = (uint8_t)(px & 0xFF);
        }
    }
}

static void ls_update_label(void) {
    char buf[128];
    int total_h = g_ls.st.h + (g_ls.st.static_locked ? g_ls.st.bot_static : 0);
    snprintf(buf, sizeof(buf), "%d × %d px · %d 帧", g_ls.st.w, total_h, g_ls.st.frame_count);
    gtk_label_set_text(GTK_LABEL(g_ls.lbl_info), buf);
    if (g_ls.preview_area) gtk_widget_queue_draw(g_ls.preview_area);
}

static gboolean ls_preview_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_source_rgb(cr, 0.10, 0.11, 0.15);
    cairo_paint(cr);
    if (!g_ls.st.rgb || g_ls.st.w <= 0 || g_ls.st.h <= 0) return TRUE;

    cairo_surface_t *full = stitcher_finalize_surface(&g_ls.st);
    if (!full) return TRUE;
    int fw = cairo_image_surface_get_width(full), fh = cairo_image_surface_get_height(full);
    double scale = (double)(ww - 8) / fw;
    double drawn_h = fh * scale;
    cairo_save(cr);
    cairo_rectangle(cr, 4, 4, ww - 8, wh - 8);
    cairo_clip(cr);
    double oy = drawn_h > (wh - 8) ? (wh - 4 - drawn_h) : 4.0;
    cairo_translate(cr, 4.0, oy);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, full, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(full);

    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.7);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, 0.5, 0.5, ww - 1.0, wh - 1.0);
    cairo_stroke(cr);
    return TRUE;
}

static void ls_cleanup(void) {
    if (g_ls.poll_timer) { g_source_remove(g_ls.poll_timer); g_ls.poll_timer = 0; }
    if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
    g_ls.auto_scrolling = false;
    GtkWidget *ws[] = { g_ls.border_win, g_ls.hud_win, g_ls.preview_win };
    for (int i = 0; i < 3; i++) {
        if (ws[i]) {
            GdkWindow *gw = gtk_widget_get_window(ws[i]);
            if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
            gtk_widget_destroy(ws[i]);
        }
    }
    g_ls.border_win = g_ls.hud_win = g_ls.preview_win = g_ls.preview_area = NULL;
    free(g_ls.scratch_rgb); g_ls.scratch_rgb = NULL;
    stitcher_free(&g_ls.st);
    g_app.longshot_active = false;
}

static void ls_capture_step(void) {
    cairo_surface_t *s = capture_region_shm(g_ls.rect.x, g_ls.rect.y, g_ls.rect.w, g_ls.rect.h);
    if (!s) return;
    if (cairo_image_surface_get_width(s) == g_ls.rect.w &&
        cairo_image_surface_get_height(s) == g_ls.rect.h) {
        surface_to_rgb24(s, g_ls.scratch_rgb);
        int dy = stitcher_add_frame(&g_ls.st, g_ls.scratch_rgb, g_ls.rect.h);
        if (dy > 0 || dy == -2) { g_ls.same_streak = 0; ls_update_label(); }
        else if (dy == 0 && g_ls.auto_scrolling) {
            if (++g_ls.same_streak >= 3) {
                g_ls.auto_scrolling = false;
                if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
                gtk_button_set_label(GTK_BUTTON(g_ls.btn_auto), "自动滚动");
                sholuna_notify("Sholuna 长截图", "已滚动到底部，自动停止");
            }
        }
    }
    cairo_surface_destroy(s);
}

static gboolean ls_poll_cb(gpointer d) { (void)d; ls_capture_step(); return G_SOURCE_CONTINUE; }

static gboolean ls_auto_scroll_cb(gpointer d) {
    (void)d;
    if (!g_ls.auto_scrolling) return G_SOURCE_REMOVE;
    Display *dpy = capture_xdisplay();
    if (dpy) {
        XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0,
                     g_ls.rect.x + g_ls.rect.w / 2, g_ls.rect.y + g_ls.rect.h / 2);
        for (int i = 0; i < g_app.cfg.scroll_steps; i++) {
            XTestFakeButtonEvent(dpy, 5, True, CurrentTime);
            XTestFakeButtonEvent(dpy, 5, False, CurrentTime);
        }
        XFlush(dpy);
    }
    return G_SOURCE_CONTINUE;
}

static void ls_toggle_auto_cb(GtkButton *b, gpointer d) {
    (void)d; g_ls.auto_scrolling = !g_ls.auto_scrolling; g_ls.same_streak = 0;
    if (g_ls.auto_scrolling) {
        gtk_button_set_label(b, "暂停滚动");
        if (g_ls.scroll_timer) g_source_remove(g_ls.scroll_timer);
        g_ls.scroll_timer = g_timeout_add((guint)g_app.cfg.scroll_interval_ms, ls_auto_scroll_cb, NULL);
    } else {
        gtk_button_set_label(b, "自动滚动");
        if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
    }
}

static void ls_finish_cb(GtkButton *b, gpointer d) {
    (void)b; bool to_pin = GPOINTER_TO_INT(d) != 0;
    cairo_surface_t *out = stitcher_finalize_surface(&g_ls.st);
    Rect r = g_ls.rect; ls_cleanup();
    if (!out) return;
    if (to_pin) pin_create_from_surface(out, r.x, r.y, NULL);
    else clipboard_export_surface(out, g_app.cfg.copy_mode, g_app.cfg.upscale_2x, NULL, 0);
    cairo_surface_destroy(out);
}

static void ls_cancel_cb(GtkButton *b, gpointer d) { (void)b; (void)d; ls_cleanup(); }

static gboolean ls_key_cb(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)w; (void)d;
    guint kv = ev->keyval;
    if (kv == GDK_KEY_Escape) { ls_cleanup(); return TRUE; }
    if (kv == GDK_KEY_space || kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) {
        ls_finish_cb(NULL, GINT_TO_POINTER(0)); return TRUE;
    }
    if (kv == GDK_KEY_a || kv == GDK_KEY_A) {
        ls_toggle_auto_cb(NULL, NULL); return TRUE;
    }
    return FALSE;
}

static gboolean ls_border_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.95);
    cairo_set_line_width(cr, 3.0); cairo_rectangle(cr, 1.5, 1.5, ww - 3.0, wh - 3.0); cairo_stroke(cr);
    return TRUE;
}

void longshot_start(Rect r) {
    if (g_app.longshot_active || g_app.recorder_active) return;
    memset(&g_ls, 0, sizeof(g_ls));
    g_ls.rect = r;
    if (!stitcher_init(&g_ls.st, r.w, 32000)) return;
    g_ls.scratch_rgb = malloc((size_t)r.w * (size_t)r.h * 3);
    if (!g_ls.scratch_rgb) { stitcher_free(&g_ls.st); return; }
    g_app.longshot_active = true;

    int pad = 4;
    GtkWidget *bw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(bw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(bw));
    if (vis) gtk_widget_set_visual(bw, vis);
    gtk_window_set_default_size(GTK_WINDOW(bw), r.w + pad * 2, r.h + pad * 2);
    gtk_window_move(GTK_WINDOW(bw), r.x - pad, r.y - pad);
    g_signal_connect(bw, "draw", G_CALLBACK(ls_border_draw), NULL);
    gtk_widget_show_all(bw);
    GdkWindow *bgw = gtk_widget_get_window(bw);
    if (bgw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(bw, empty);
        gdk_window_input_shape_combine_region(bgw, empty, 0, 0);
        cairo_region_destroy(empty);
        app_register_own_window(GDK_WINDOW_XID(bgw));
    }
    g_ls.border_win = bw;

    /* Live side thumbnail preview window */
    Display *dpy = capture_xdisplay();
    int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    int pw = 160, ph = r.h < 420 ? r.h : 420;
    if (ph < 180) ph = 180;
    int px = r.x + r.w + 14;
    if (px + pw > sw - 6) px = r.x > pw + 14 ? r.x - pw - 14 : sw - pw - 8;
    int py = r.y;
    if (py + ph > sh - 6) py = sh - ph - 6;

    GtkWidget *prw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_default_size(GTK_WINDOW(prw), pw, ph);
    gtk_window_move(GTK_WINDOW(prw), px, py);
    g_ls.preview_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(g_ls.preview_area, pw, ph);
    g_signal_connect(g_ls.preview_area, "draw", G_CALLBACK(ls_preview_draw), NULL);
    gtk_container_add(GTK_CONTAINER(prw), g_ls.preview_area);
    gtk_widget_show_all(prw);
    GdkWindow *pgw = gtk_widget_get_window(prw);
    if (pgw) app_register_own_window(GDK_WINDOW_XID(pgw));
    g_ls.preview_win = prw;

    /* Dark frosted control HUD */
    GtkWidget *hw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(hw), "Sholuna 长截图");
    gtk_window_set_decorated(GTK_WINDOW(hw), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(hw), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(hw), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hw), "sholuna-hud");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_ls.lbl_info = gtk_label_new("等待滚动...");
    g_ls.btn_auto = gtk_button_new_with_label("自动滚动");
    GtkWidget *btn_done = gtk_button_new_with_label("完成并复制");
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_done), "sholuna-accent");
    GtkWidget *btn_pin = gtk_button_new_with_label("贴图");
    GtkWidget *btn_cancel = gtk_button_new_with_label("取消");

    g_signal_connect(g_ls.btn_auto, "clicked", G_CALLBACK(ls_toggle_auto_cb), NULL);
    g_signal_connect(btn_done, "clicked", G_CALLBACK(ls_finish_cb), GINT_TO_POINTER(0));
    g_signal_connect(btn_pin, "clicked", G_CALLBACK(ls_finish_cb), GINT_TO_POINTER(1));
    g_signal_connect(btn_cancel, "clicked", G_CALLBACK(ls_cancel_cb), NULL);

    gtk_box_pack_start(GTK_BOX(box), g_ls.lbl_info, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), g_ls.btn_auto, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_done, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_pin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_cancel, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(hw), box);

    int hy = r.y + r.h + 10;
    if (hy + 50 > sh) hy = r.y > 54 ? r.y - 52 : 10;
    gtk_widget_add_events(hw, GDK_KEY_PRESS_MASK);
    g_signal_connect(hw, "key-press-event", G_CALLBACK(ls_key_cb), NULL);
    gtk_window_move(GTK_WINDOW(hw), r.x < 10 ? 10 : r.x, hy);
    gtk_widget_show_all(hw);
    GdkWindow *hgw = gtk_widget_get_window(hw);
    if (hgw) app_register_own_window(GDK_WINDOW_XID(hgw));
    g_ls.hud_win = hw;

    ls_capture_step();
    g_ls.poll_timer = g_timeout_add(150, ls_poll_cb, NULL);
}
