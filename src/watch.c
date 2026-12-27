#include "sholuna.h"

#include <gdk/gdkx.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Rect rect;
    GtkWidget *border_win;
    GtkWidget *hud_win;
    GtkWidget *lbl_status;
    GtkWidget *spin_thr;
    GtkWidget *btn_pause;
    uint8_t *base_rgb;
    uint8_t *cur_rgb;
    guint timer_id;
    bool paused;
    int triggers;
    gint64 last_trigger_us;
} WatchState;

static WatchState g_ws = {0};

static void surf_copy_rgb24(cairo_surface_t *s, uint8_t *out) {
    cairo_surface_flush(s);
    int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s);
    const uint8_t *d = cairo_image_surface_get_data(s);
    int stride = cairo_image_surface_get_stride(s);
    for (int y = 0; y < h; y++) {
        const uint32_t *row = (const uint32_t *)(d + (size_t)y * (size_t)stride);
        uint8_t *dp = out + (size_t)y * (size_t)w * 3u;
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];
            dp[x * 3] = (uint8_t)((px >> 16) & 0xFFu);
            dp[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFFu);
            dp[x * 3 + 2] = (uint8_t)(px & 0xFFu);
        }
    }
}

static void watch_update_label(double last_pct) {
    if (!g_ws.lbl_status) return;
    char buf[128];
    snprintf(buf, sizeof(buf), "%s · 变动 %.2f%% · 触发 %d 次",
             g_ws.paused ? "已暂停" : "监控中", last_pct, g_ws.triggers);
    gtk_label_set_text(GTK_LABEL(g_ws.lbl_status), buf);
}

static gboolean watch_border_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    if (g_ws.paused) cairo_set_source_rgba(cr, 0.96, 0.72, 0.20, 0.92);
    else cairo_set_source_rgba(cr, 0.14, 0.85, 0.48, 0.95);
    cairo_set_line_width(cr, 3.0);
    cairo_rectangle(cr, 1.5, 1.5, ww - 3.0, wh - 3.0);
    cairo_stroke(cr);
    return TRUE;
}

static gboolean watch_poll_cb(gpointer d) {
    (void)d;
    if (!g_app.watch_active || g_ws.paused) return G_SOURCE_CONTINUE;
    cairo_surface_t *s = capture_region_shm(g_ws.rect.x, g_ws.rect.y, g_ws.rect.w, g_ws.rect.h);
    if (!s) return G_SOURCE_CONTINUE;
    surf_copy_rgb24(s, g_ws.cur_rgb);

    size_t pixels = (size_t)g_ws.rect.w * (size_t)g_ws.rect.h;
    size_t changed = simd_diff_count_rgb24(g_ws.cur_rgb, g_ws.base_rgb, pixels, 14);
    double pct = pixels ? (100.0 * (double)changed / (double)pixels) : 0.0;
    double thr = g_ws.spin_thr ? gtk_spin_button_get_value(GTK_SPIN_BUTTON(g_ws.spin_thr)) : g_app.cfg.watch_thresh_pct;
    gint64 now = g_get_monotonic_time();

    if (pct >= thr && (now - g_ws.last_trigger_us) >= 1800000) {
        g_ws.last_trigger_us = now;
        g_ws.triggers++;
        memcpy(g_ws.base_rgb, g_ws.cur_rgb, pixels * 3u);
        config_ensure_dirs(&g_app.cfg);
        char path[PATH_MAX];
        make_screenshot_path(path, sizeof(path), g_app.cfg.save_dir, "Sholuna_watch", "png");
        if (png_save_surface(s, path, g_app.cfg.png_level, 96)) {
            history_add(path, g_ws.rect.w, g_ws.rect.h, 0);
            char msg[PATH_MAX + 64];
            snprintf(msg, sizeof(msg), "变动 %.2f%%，已自动保存并入库：%s", pct, path);
            sholuna_notify("Sholuna 区域监控触发", msg);
        }
    }
    watch_update_label(pct);
    cairo_surface_destroy(s);
    return G_SOURCE_CONTINUE;
}

void watch_stop_if_active(void) {
    if (!g_app.watch_active) return;
    g_app.watch_active = false;
    if (g_ws.timer_id) { g_source_remove(g_ws.timer_id); g_ws.timer_id = 0; }
    GtkWidget *ws[2] = { g_ws.border_win, g_ws.hud_win };
    for (int i = 0; i < 2; i++) {
        if (ws[i]) {
            GdkWindow *gw = gtk_widget_get_window(ws[i]);
            if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
            gtk_widget_destroy(ws[i]);
        }
    }
    free(g_ws.base_rgb); free(g_ws.cur_rgb);
    memset(&g_ws, 0, sizeof(g_ws));
}

static void on_watch_pause(GtkButton *b, gpointer d) {
    (void)d;
    g_ws.paused = !g_ws.paused;
    gtk_button_set_label(b, g_ws.paused ? "继续" : "暂停");
    if (g_ws.border_win) gtk_widget_queue_draw(g_ws.border_win);
    watch_update_label(0.0);
}
static void on_watch_stop(GtkButton *b, gpointer d) { (void)b; (void)d; watch_stop_if_active(); }
static gboolean on_watch_delete(GtkWidget *w, GdkEvent *e, gpointer d) {
    (void)w; (void)e; (void)d; watch_stop_if_active(); return TRUE;
}
static gboolean on_watch_key(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)w; (void)d;
    if (ev->keyval == GDK_KEY_Escape) { watch_stop_if_active(); return TRUE; }
    return FALSE;
}

void watch_start(Rect r) {
    if (g_app.watch_active || r.w < 16 || r.h < 16) return;
    cairo_surface_t *s0 = capture_region_shm(r.x, r.y, r.w, r.h);
    if (!s0) return;
    size_t sz = (size_t)r.w * (size_t)r.h * 3u;
    g_ws.base_rgb = malloc(sz);
    g_ws.cur_rgb = malloc(sz);
    if (!g_ws.base_rgb || !g_ws.cur_rgb) {
        free(g_ws.base_rgb); free(g_ws.cur_rgb);
        memset(&g_ws, 0, sizeof(g_ws)); cairo_surface_destroy(s0); return;
    }
    surf_copy_rgb24(s0, g_ws.base_rgb);
    cairo_surface_destroy(s0);
    g_ws.rect = r;
    g_app.watch_active = true;

    int pad = 4;
    GtkWidget *bw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(bw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(bw));
    if (vis) gtk_widget_set_visual(bw, vis);
    gtk_window_set_default_size(GTK_WINDOW(bw), r.w + pad * 2, r.h + pad * 2);
    gtk_window_move(GTK_WINDOW(bw), r.x - pad, r.y - pad);
    g_signal_connect(bw, "draw", G_CALLBACK(watch_border_draw), NULL);
    gtk_widget_show_all(bw);
    GdkWindow *bgw = gtk_widget_get_window(bw);
    if (bgw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(bw, empty);
        gdk_window_input_shape_combine_region(bgw, empty, 0, 0);
        cairo_region_destroy(empty);
        app_register_own_window(GDK_WINDOW_XID(bgw));
    }
    g_ws.border_win = bw;

    GtkWidget *hw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(hw), "Sholuna 区域监控");
    gtk_window_set_decorated(GTK_WINDOW(hw), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(hw), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(hw), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hw), "sholuna-hud");
    g_signal_connect(hw, "delete-event", G_CALLBACK(on_watch_delete), NULL);
    g_signal_connect(hw, "key-press-event", G_CALLBACK(on_watch_key), NULL);

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_ws.lbl_status = gtk_label_new("监控中 · 变动 0.00% · 触发 0 次");
    GtkWidget *lt = gtk_label_new("阈值%:");
    g_ws.spin_thr = gtk_spin_button_new_with_range(0.1, 50.0, 0.5);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(g_ws.spin_thr), g_app.cfg.watch_thresh_pct);
    g_ws.btn_pause = gtk_button_new_with_label("暂停");
    GtkWidget *bs = gtk_button_new_with_label("停止");
    gtk_style_context_add_class(gtk_widget_get_style_context(bs), "sholuna-danger");
    g_signal_connect(g_ws.btn_pause, "clicked", G_CALLBACK(on_watch_pause), NULL);
    g_signal_connect(bs, "clicked", G_CALLBACK(on_watch_stop), NULL);

    gtk_box_pack_start(GTK_BOX(hb), g_ws.lbl_status, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(hb), lt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), g_ws.spin_thr, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), g_ws.btn_pause, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bs, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(hw), hb);

    Display *dpy = capture_xdisplay();
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    int hy = r.y + r.h + 10;
    if (hy + 50 > sh) hy = r.y > 54 ? r.y - 52 : 10;
    gtk_window_move(GTK_WINDOW(hw), r.x < 10 ? 10 : r.x, hy);
    gtk_widget_show_all(hw);
    GdkWindow *hgw = gtk_widget_get_window(hw);
    if (hgw) app_register_own_window(GDK_WINDOW_XID(hgw));
    g_ws.hud_win = hw;

    int iv = g_app.cfg.watch_interval_ms >= 200 ? g_app.cfg.watch_interval_ms : 500;
    g_ws.timer_id = g_timeout_add((guint)iv, watch_poll_cb, NULL);
}
