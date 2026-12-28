#include "sholuna.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *surf_to_rgb24(cairo_surface_t *s, int w, int h) {
    uint8_t *buf = malloc((size_t)w * (size_t)h * 3u);
    if (!buf) return NULL;
    cairo_surface_flush(s);
    int sw = cairo_image_surface_get_width(s), sh = cairo_image_surface_get_height(s);
    const uint8_t *data = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
        uint8_t *dst = buf + (size_t)y * (size_t)w * 3u;
        if (y >= sh) { memset(dst, 0, (size_t)w * 3u); continue; }
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        for (int x = 0; x < w; x++) {
            uint32_t px = (x < sw) ? row[x] : 0;
            dst[x * 3] = (uint8_t)((px >> 16) & 0xFFu);
            dst[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFFu);
            dst[x * 3 + 2] = (uint8_t)(px & 0xFFu);
        }
    }
    return buf;
}

DiffStats diff_compute_stats(cairo_surface_t *a, cairo_surface_t *b, int thresh) {
    DiffStats st = {0};
    if (!a || !b) return st;
    int wa = cairo_image_surface_get_width(a), ha = cairo_image_surface_get_height(a);
    int wb = cairo_image_surface_get_width(b), hb = cairo_image_surface_get_height(b);
    int w = wa > wb ? wa : wb, h = ha > hb ? ha : hb;
    if (w <= 0 || h <= 0) return st;
    uint8_t *ra = surf_to_rgb24(a, w, h);
    uint8_t *rb = surf_to_rgb24(b, w, h);
    if (!ra || !rb) { free(ra); free(rb); return st; }

    st.total_px = (size_t)w * (size_t)h;
    st.changed_px = simd_diff_count_rgb24(ra, rb, st.total_px, thresh);
    st.diff_pct = st.total_px ? (100.0 * (double)st.changed_px / (double)st.total_px) : 0.0;

    int x0 = w, y0 = h, x1 = -1, y1 = -1;
    if (st.changed_px > 0) {
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                size_t off = ((size_t)y * (size_t)w + (size_t)x) * 3u;
                int dr = abs((int)ra[off] - (int)rb[off]);
                int dg = abs((int)ra[off + 1] - (int)rb[off + 1]);
                int db = abs((int)ra[off + 2] - (int)rb[off + 2]);
                if (dr > thresh || dg > thresh || db > thresh) {
                    if (x < x0) x0 = x;
                    if (x > x1) x1 = x;
                    if (y < y0) y0 = y;
                    if (y > y1) y1 = y;
                }
            }
        }
    }
    if (x1 >= x0 && y1 >= y0) st.bbox = (Rect){ x0, y0, x1 - x0 + 1, y1 - y0 + 1 };
    free(ra); free(rb);
    return st;
}

cairo_surface_t *diff_render_heatmap(cairo_surface_t *a, cairo_surface_t *b, int thresh,
                                     DiffStats *out_stats) {
    if (!a || !b) return NULL;
    int wa = cairo_image_surface_get_width(a), ha = cairo_image_surface_get_height(a);
    int wb = cairo_image_surface_get_width(b), hb = cairo_image_surface_get_height(b);
    int w = wa > wb ? wa : wb, h = ha > hb ? ha : hb;
    uint8_t *ra = surf_to_rgb24(a, w, h);
    uint8_t *rb = surf_to_rgb24(b, w, h);
    if (!ra || !rb) { free(ra); free(rb); return NULL; }

    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    uint8_t *od = cairo_image_surface_get_data(out);
    int ostride = cairo_image_surface_get_stride(out);
    size_t changed = 0;
    int x0 = w, y0 = h, x1 = -1, y1 = -1;

    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(od + (size_t)y * (size_t)ostride);
        for (int x = 0; x < w; x++) {
            size_t off = ((size_t)y * (size_t)w + (size_t)x) * 3u;
            int dr = abs((int)ra[off] - (int)rb[off]);
            int dg = abs((int)ra[off + 1] - (int)rb[off + 1]);
            int db = abs((int)ra[off + 2] - (int)rb[off + 2]);
            int mx = dr > dg ? dr : dg; if (db > mx) mx = db;
            if (mx > thresh) {
                changed++;
                if (x < x0) x0 = x;
                if (x > x1) x1 = x;
                if (y < y0) y0 = y;
                if (y > y1) y1 = y;
                /* Vibrant crimson for strong diff, amber for subtle diff */
                double t = fmin(1.0, (double)(mx - thresh) / 48.0);
                uint32_t r = 255;
                uint32_t g = (uint32_t)(176.0 * (1.0 - t) + 45.0 * t);
                uint32_t bl = (uint32_t)(32.0 * (1.0 - t) + 85.0 * t);
                row[x] = 0xFF000000u | (r << 16) | (g << 8) | bl;
            } else {
                uint32_t lum = (((uint32_t)rb[off] * 77u + (uint32_t)rb[off + 1] * 150u +
                                 (uint32_t)rb[off + 2] * 29u) >> 8);
                uint32_t dim = lum / 3u + 24u;
                row[x] = 0xFF000000u | (dim << 16) | (dim << 8) | (dim + 8u);
            }
        }
    }
    cairo_surface_mark_dirty(out);
    if (out_stats) {
        out_stats->total_px = (size_t)w * (size_t)h;
        out_stats->changed_px = changed;
        out_stats->diff_pct = out_stats->total_px ? (100.0 * (double)changed / (double)out_stats->total_px) : 0.0;
        out_stats->bbox = (x1 >= x0 && y1 >= y0) ? (Rect){ x0, y0, x1 - x0 + 1, y1 - y0 + 1 } : (Rect){0};
    }
    free(ra); free(rb);
    return out;
}

typedef struct {
    GtkWidget *win, *area, *scale, *lbl_stats;
    GtkWidget *btn_m[3];
    cairo_surface_t *sa, *sb, *heat;
    int w, h;
    int mode; /* 0 = Swipe, 1 = Onion, 2 = Heatmap */
    double split; /* 0..1 */
    double opacity; /* 0..1 */
    int thresh;
    bool dragging;
    DiffStats stats;
    char lbl_a[64], lbl_b[64];
} DiffCtx;

static void diff_rebuild_heat(DiffCtx *ctx) {
    if (ctx->heat) cairo_surface_destroy(ctx->heat);
    ctx->heat = diff_render_heatmap(ctx->sa, ctx->sb, ctx->thresh, &ctx->stats);
    char buf[160];
    snprintf(buf, sizeof(buf), "变动 %zu px · %.2f%% · %d×%d",
             ctx->stats.changed_px, ctx->stats.diff_pct, ctx->w, ctx->h);
    gtk_label_set_text(GTK_LABEL(ctx->lbl_stats), buf);
}

static cairo_surface_t *diff_render_current(DiffCtx *ctx) {
    if (ctx->mode == 2 && ctx->heat) return surface_clone_rgb24(ctx->heat);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, ctx->w, ctx->h);
    cairo_t *cr = cairo_create(out);
    if (theme_is_dark()) cairo_set_source_rgb(cr, 0.09, 0.10, 0.14);
    else cairo_set_source_rgb(cr, 0.933, 0.949, 0.973);
    cairo_paint(cr);
    if (ctx->mode == 0) {
        int sx = (int)(ctx->w * ctx->split);
        cairo_save(cr); cairo_rectangle(cr, 0, 0, sx, ctx->h); cairo_clip(cr);
        cairo_set_source_surface(cr, ctx->sa, 0, 0); cairo_paint(cr); cairo_restore(cr);
        cairo_save(cr); cairo_rectangle(cr, sx, 0, ctx->w - sx, ctx->h); cairo_clip(cr);
        cairo_set_source_surface(cr, ctx->sb, 0, 0); cairo_paint(cr); cairo_restore(cr);
        cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, sx + 0.5, 0); cairo_line_to(cr, sx + 0.5, ctx->h); cairo_stroke(cr);
    } else {
        cairo_set_source_surface(cr, ctx->sa, 0, 0); cairo_paint(cr);
        cairo_set_source_surface(cr, ctx->sb, 0, 0); cairo_paint_with_alpha(cr, ctx->opacity);
    }
    cairo_destroy(cr);
    return out;
}

static void diff_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    double rr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI * 0.5, 0);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI * 0.5);
    cairo_arc(cr, x + rr, y + h - rr, rr, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static gboolean diff_draw_cb(GtkWidget *w, cairo_t *cr, gpointer d) {
    DiffCtx *ctx = d;
    bool dk = theme_is_dark();
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    if (dk) cairo_set_source_rgb(cr, 0.08, 0.09, 0.12);
    else cairo_set_source_rgb(cr, 0.933, 0.949, 0.973);
    cairo_paint(cr);
    double sc = fmin((double)(ww - 16) / ctx->w, (double)(wh - 16) / ctx->h);
    if (sc > 4.0) sc = 4.0;
    double dw = ctx->w * sc, dh = ctx->h * sc;
    double ox = (ww - dw) * 0.5, oy = (wh - dh) * 0.5;

    cairo_save(cr);
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, sc, sc);
    if (ctx->mode == 2 && ctx->heat) {
        cairo_set_source_surface(cr, ctx->heat, 0, 0); cairo_paint(cr);
        if (ctx->stats.bbox.w > 0 && ctx->stats.bbox.h > 0) {
            cairo_set_source_rgba(cr, 0.13, 0.83, 0.93, 0.85);
            cairo_set_line_width(cr, 1.5 / sc);
            cairo_rectangle(cr, ctx->stats.bbox.x, ctx->stats.bbox.y, ctx->stats.bbox.w, ctx->stats.bbox.h);
            cairo_stroke(cr);
        }
    } else if (ctx->mode == 0) {
        double sx = ctx->w * ctx->split;
        cairo_save(cr); cairo_rectangle(cr, 0, 0, sx, ctx->h); cairo_clip(cr);
        cairo_set_source_surface(cr, ctx->sa, 0, 0); cairo_paint(cr); cairo_restore(cr);
        cairo_save(cr); cairo_rectangle(cr, sx, 0, ctx->w - sx, ctx->h); cairo_clip(cr);
        cairo_set_source_surface(cr, ctx->sb, 0, 0); cairo_paint(cr); cairo_restore(cr);
        cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
        cairo_set_line_width(cr, 2.0 / sc);
        cairo_move_to(cr, sx, 0); cairo_line_to(cr, sx, ctx->h); cairo_stroke(cr);
    } else {
        cairo_set_source_surface(cr, ctx->sa, 0, 0); cairo_paint(cr);
        cairo_set_source_surface(cr, ctx->sb, 0, 0); cairo_paint_with_alpha(cr, ctx->opacity);
    }
    cairo_restore(cr);

    /* Subtle auto-sized labels */
    cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12);
    cairo_text_extents_t ea = {0}, eb = {0};
    cairo_text_extents(cr, ctx->lbl_a, &ea);
    double wa = ea.x_advance + 16.0;
    if (wa > dw * 0.45) wa = dw * 0.45;
    diff_round_rect(cr, ox + 8, oy + 8, wa, 24, 8);
    if (dk) cairo_set_source_rgba(cr, 0.06, 0.08, 0.12, 0.80);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.93);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.14 : 0.36);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);
    cairo_save(cr); cairo_rectangle(cr, ox + 8, oy + 8, wa, 24); cairo_clip(cr);
    if (dk) cairo_set_source_rgb(cr, 0.92, 0.95, 0.98);
    else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
    cairo_move_to(cr, ox + 16, oy + 24); cairo_show_text(cr, ctx->lbl_a);
    cairo_restore(cr);
    if (ctx->mode != 2) {
        cairo_text_extents(cr, ctx->lbl_b, &eb);
        double wb = eb.x_advance + 16.0;
        if (wb > dw * 0.45) wb = dw * 0.45;
        diff_round_rect(cr, ox + dw - wb - 8, oy + 8, wb, 24, 8);
        if (dk) cairo_set_source_rgba(cr, 0.06, 0.08, 0.12, 0.80);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.93);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.14 : 0.36);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        cairo_save(cr); cairo_rectangle(cr, ox + dw - wb - 8, oy + 8, wb, 24); cairo_clip(cr);
        if (dk) cairo_set_source_rgb(cr, 0.22, 0.74, 0.97);
        else cairo_set_source_rgb(cr, 0.15, 0.39, 0.92);
        cairo_move_to(cr, ox + dw - wb, oy + 24); cairo_show_text(cr, ctx->lbl_b);
        cairo_restore(cr);
    }
    return TRUE;
}

static void diff_set_split_from_x(DiffCtx *ctx, double wx) {
    int ww = gtk_widget_get_allocated_width(ctx->area), wh = gtk_widget_get_allocated_height(ctx->area);
    double sc = fmin((double)(ww - 16) / ctx->w, (double)(wh - 16) / ctx->h);
    if (sc > 4.0) sc = 4.0;
    double dw = ctx->w * sc, ox = (ww - dw) * 0.5;
    double v = (wx - ox) / (dw > 1.0 ? dw : 1.0);
    if (v < 0.0) v = 0.0;
    if (v > 1.0) v = 1.0;
    ctx->split = v;
    gtk_range_set_value(GTK_RANGE(ctx->scale), v * 100.0);
    gtk_widget_queue_draw(ctx->area);
}

static gboolean diff_btn_press(GtkWidget *w, GdkEventButton *ev, gpointer d) {
    (void)w; DiffCtx *ctx = d;
    if (ev->button == 1 && ctx->mode == 0) { ctx->dragging = true; diff_set_split_from_x(ctx, ev->x); }
    return TRUE;
}
static gboolean diff_motion(GtkWidget *w, GdkEventMotion *ev, gpointer d) {
    (void)w; DiffCtx *ctx = d;
    if (ctx->dragging && ctx->mode == 0) diff_set_split_from_x(ctx, ev->x);
    return TRUE;
}
static gboolean diff_btn_rel(GtkWidget *w, GdkEventButton *ev, gpointer d) {
    (void)w; (void)ev; DiffCtx *ctx = d; ctx->dragging = false; return TRUE;
}

static void diff_sync_mode(DiffCtx *ctx, int m) {
    ctx->mode = m;
    for (int i = 0; i < 3; i++) {
        GtkStyleContext *sc = gtk_widget_get_style_context(ctx->btn_m[i]);
        if (i == m) gtk_style_context_add_class(sc, "sholuna-accent");
        else gtk_style_context_remove_class(sc, "sholuna-accent");
    }
    if (m == 0) { gtk_range_set_range(GTK_RANGE(ctx->scale), 0, 100); gtk_range_set_value(GTK_RANGE(ctx->scale), ctx->split * 100.0); }
    else if (m == 1) { gtk_range_set_range(GTK_RANGE(ctx->scale), 0, 100); gtk_range_set_value(GTK_RANGE(ctx->scale), ctx->opacity * 100.0); }
    else { gtk_range_set_range(GTK_RANGE(ctx->scale), 0, 48); gtk_range_set_value(GTK_RANGE(ctx->scale), ctx->thresh); }
    gtk_widget_queue_draw(ctx->area);
}
static void diff_mode_cb(GtkButton *b, gpointer d) {
    int m = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(b), "dm"));
    diff_sync_mode(d, m);
}
static void diff_scale_cb(GtkRange *r, gpointer d) {
    DiffCtx *ctx = d; double v = gtk_range_get_value(r);
    if (ctx->mode == 0) ctx->split = v / 100.0;
    else if (ctx->mode == 1) ctx->opacity = v / 100.0;
    else { ctx->thresh = (int)v; diff_rebuild_heat(ctx); }
    gtk_widget_queue_draw(ctx->area);
}
static void diff_copy_cb(GtkButton *b, gpointer d) {
    (void)b; DiffCtx *ctx = d;
    cairo_surface_t *s = diff_render_current(ctx);
    if (s) { clipboard_export_surface(s, g_app.cfg.copy_mode, false, NULL, 0); cairo_surface_destroy(s); }
}
static void diff_pin_cb(GtkButton *b, gpointer d) {
    (void)b; DiffCtx *ctx = d;
    cairo_surface_t *s = diff_render_current(ctx);
    if (s) { pin_create_from_surface(s, 160, 140, NULL); cairo_surface_destroy(s); }
}
static gboolean diff_key_cb(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    DiffCtx *ctx = d;
    if (ev->keyval == GDK_KEY_Escape) { gtk_widget_destroy(w); return TRUE; }
    if (ev->keyval == GDK_KEY_1) { diff_sync_mode(ctx, 0); return TRUE; }
    if (ev->keyval == GDK_KEY_2) { diff_sync_mode(ctx, 1); return TRUE; }
    if (ev->keyval == GDK_KEY_3) { diff_sync_mode(ctx, 2); return TRUE; }
    return FALSE;
}
static void diff_destroy_cb(GtkWidget *w, gpointer d) {
    (void)w; DiffCtx *ctx = d;
    if (ctx->sa) cairo_surface_destroy(ctx->sa);
    if (ctx->sb) cairo_surface_destroy(ctx->sb);
    if (ctx->heat) cairo_surface_destroy(ctx->heat);
    free(ctx);
}

void diff_show_surfaces(cairo_surface_t *a, cairo_surface_t *b,
                        const char *label_a, const char *label_b) {
    if (!a || !b) return;
    DiffCtx *ctx = calloc(1, sizeof(DiffCtx));
    ctx->sa = surface_clone_rgb24(a);
    ctx->sb = surface_clone_rgb24(b);
    int wa = cairo_image_surface_get_width(a), ha = cairo_image_surface_get_height(a);
    int wb = cairo_image_surface_get_width(b), hb = cairo_image_surface_get_height(b);
    ctx->w = wa > wb ? wa : wb; ctx->h = ha > hb ? ha : hb;
    ctx->split = 0.5; ctx->opacity = 0.5; ctx->thresh = 8;
    snprintf(ctx->lbl_a, sizeof(ctx->lbl_a), "%.18s", label_a ? label_a : "图 A");
    snprintf(ctx->lbl_b, sizeof(ctx->lbl_b), "%.18s", label_b ? label_b : "图 B");

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 视觉 Diff 对比器");
    gtk_window_set_default_size(GTK_WINDOW(win), 880, 620);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    theme_apply_dark_window(win);
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 10);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    static const char *MLBLS[3] = { "1 卷帘对比", "2 洋葱皮", "3 热力图" };
    for (int i = 0; i < 3; i++) {
        ctx->btn_m[i] = gtk_button_new_with_label(MLBLS[i]);
        g_object_set_data(G_OBJECT(ctx->btn_m[i]), "dm", GINT_TO_POINTER(i));
        g_signal_connect(ctx->btn_m[i], "clicked", G_CALLBACK(diff_mode_cb), ctx);
        gtk_box_pack_start(GTK_BOX(bar), ctx->btn_m[i], FALSE, FALSE, 0);
    }
    ctx->scale = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0, 100, 1);
    gtk_scale_set_draw_value(GTK_SCALE(ctx->scale), FALSE);
    gtk_widget_set_size_request(ctx->scale, 160, -1);
    g_signal_connect(ctx->scale, "value-changed", G_CALLBACK(diff_scale_cb), ctx);
    ctx->lbl_stats = gtk_label_new("");
    GtkWidget *bc = gtk_button_new_with_label("复制 Diff");
    GtkWidget *bp = gtk_button_new_with_label("贴图");
    g_signal_connect(bc, "clicked", G_CALLBACK(diff_copy_cb), ctx);
    g_signal_connect(bp, "clicked", G_CALLBACK(diff_pin_cb), ctx);
    gtk_box_pack_start(GTK_BOX(bar), ctx->scale, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(bar), ctx->lbl_stats, TRUE, TRUE, 4);
    gtk_box_pack_start(GTK_BOX(bar), bc, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), bp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), bar, FALSE, FALSE, 0);

    ctx->area = gtk_drawing_area_new();
    gtk_widget_add_events(ctx->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(ctx->area, "draw", G_CALLBACK(diff_draw_cb), ctx);
    g_signal_connect(ctx->area, "button-press-event", G_CALLBACK(diff_btn_press), ctx);
    g_signal_connect(ctx->area, "motion-notify-event", G_CALLBACK(diff_motion), ctx);
    g_signal_connect(ctx->area, "button-release-event", G_CALLBACK(diff_btn_rel), ctx);
    gtk_box_pack_start(GTK_BOX(vb), ctx->area, TRUE, TRUE, 0);

    g_signal_connect(win, "key-press-event", G_CALLBACK(diff_key_cb), ctx);
    g_signal_connect(win, "destroy", G_CALLBACK(diff_destroy_cb), ctx);
    gtk_container_add(GTK_CONTAINER(win), vb);
    diff_rebuild_heat(ctx);
    diff_sync_mode(ctx, 0);
    gtk_widget_show_all(win);
}

bool diff_show_files(const char *path_a, const char *path_b) {
    if (!path_a || !path_b) return false;
    cairo_surface_t *a = png_load_file(path_a);
    cairo_surface_t *b = png_load_file(path_b);
    if (!a || !b) {
        if (a) cairo_surface_destroy(a);
        if (b) cairo_surface_destroy(b);
        return false;
    }
    const char *ba = strrchr(path_a, '/'); ba = ba ? ba + 1 : path_a;
    const char *bb = strrchr(path_b, '/'); bb = bb ? bb + 1 : path_b;
    diff_show_surfaces(a, b, ba, bb);
    cairo_surface_destroy(a); cairo_surface_destroy(b);
    return true;
}
