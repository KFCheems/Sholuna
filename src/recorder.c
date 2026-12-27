#include "sholuna.h"

#include <gdk/gdkx.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <X11/XKBlib.h>
#include <X11/extensions/XInput2.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct {
    int x, y;
    int btn;
    gint64 t0_us;
} Ripple;

typedef struct {
    Rect rect;
    GtkWidget *border_win;
    GtkWidget *fx_win;
    GtkWidget *hud_win;
    GtkWidget *combo_fmt;
    GtkWidget *combo_fps;
    GtkWidget *chk_fx;
    GtkWidget *lbl_time;
    GtkWidget *btn_rec;
    GtkWidget *btn_cancel;

    bool recording;
    bool converting;
    bool cancelled;
    GPid ff_pid;
    int ff_stdin;
    guint timer_id;
    int elapsed_sec;

    /* XInput2 live keystroke & mouse click effects */
    Display *fx_dpy;
    int xi_opcode;
    guint fx_watch_id;
    guint fx_anim_timer;
    char key_text[64];
    gint64 key_t0_us;
    Ripple ripples[8];
    int ripple_count;

    char fmt[16];
    int fps;
    char tmp_mkv[PATH_MAX];
    char out_path[PATH_MAX];
} RecorderState;

static RecorderState g_rec;

static void rec_fx_stop(void) {
    if (g_rec.fx_anim_timer) { g_source_remove(g_rec.fx_anim_timer); g_rec.fx_anim_timer = 0; }
    if (g_rec.fx_watch_id) { g_source_remove(g_rec.fx_watch_id); g_rec.fx_watch_id = 0; }
    if (g_rec.fx_dpy) { XCloseDisplay(g_rec.fx_dpy); g_rec.fx_dpy = NULL; }
    if (g_rec.fx_win) {
        GdkWindow *gw = gtk_widget_get_window(g_rec.fx_win);
        if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
        gtk_widget_destroy(g_rec.fx_win);
        g_rec.fx_win = NULL;
    }
    g_rec.ripple_count = 0;
    g_rec.key_text[0] = '\0';
}

static gboolean on_fx_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    gint64 now = g_get_monotonic_time();
    for (int i = 0; i < g_rec.ripple_count; i++) {
        double dt = (double)(now - g_rec.ripples[i].t0_us) / 1e6;
        if (dt < 0 || dt > 0.45) continue;
        double prog = dt / 0.45;
        double rad = 8.0 + prog * 28.0;
        double alpha = (1.0 - prog) * 0.85;
        if (g_rec.ripples[i].btn == 3) cairo_set_source_rgba(cr, 0.96, 0.52, 0.14, alpha);
        else cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, alpha);
        cairo_set_line_width(cr, 2.8 * (1.0 - prog * 0.5));
        cairo_arc(cr, g_rec.ripples[i].x, g_rec.ripples[i].y, rad, 0, 2 * M_PI);
        cairo_stroke(cr);
    }

    if (g_rec.key_text[0]) {
        double dt = (double)(now - g_rec.key_t0_us) / 1e6;
        if (dt < 1.3) {
            double alpha = dt > 0.9 ? (1.3 - dt) / 0.4 : 1.0;
            PangoLayout *lo = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = pango_font_description_from_string("Noto Sans Mono CJK SC Bold 13");
            pango_layout_set_font_description(lo, fd);
            pango_layout_set_text(lo, g_rec.key_text, -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            double bx = (ww - tw - 20) * 0.5, by = wh - th - 26;
            cairo_set_source_rgba(cr, 0.08, 0.10, 0.14, 0.86 * alpha);
            cairo_rectangle(cr, bx, by, tw + 20, th + 10);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.9 * alpha);
            cairo_set_line_width(cr, 1.4);
            cairo_rectangle(cr, bx, by, tw + 20, th + 10);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, 1, 1, 1, alpha);
            cairo_move_to(cr, bx + 10, by + 5);
            pango_cairo_show_layout(cr, lo);
            pango_font_description_free(fd); g_object_unref(lo);
        }
    }
    return TRUE;
}

static gboolean on_fx_anim(gpointer d) {
    (void)d;
    gint64 now = g_get_monotonic_time();
    int w = 0;
    for (int i = 0; i < g_rec.ripple_count; i++) {
        if ((now - g_rec.ripples[i].t0_us) < 460000) g_rec.ripples[w++] = g_rec.ripples[i];
    }
    g_rec.ripple_count = w;
    if (g_rec.key_text[0] && (now - g_rec.key_t0_us) >= 1300000) g_rec.key_text[0] = '\0';
    if (g_rec.fx_win) gtk_widget_queue_draw(g_rec.fx_win);
    return G_SOURCE_CONTINUE;
}

static gboolean on_xi_event(GIOChannel *src, GIOCondition cond, gpointer d) {
    (void)src; (void)cond; (void)d;
    if (!g_rec.fx_dpy) return G_SOURCE_REMOVE;
    while (XPending(g_rec.fx_dpy) > 0) {
        XEvent ev;
        XNextEvent(g_rec.fx_dpy, &ev);
        if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == g_rec.xi_opcode &&
            XGetEventData(g_rec.fx_dpy, &ev.xcookie)) {
            XIRawEvent *raw = (XIRawEvent *)ev.xcookie.data;
            if (ev.xcookie.evtype == XI_RawButtonPress && (raw->detail == 1 || raw->detail == 3)) {
                Window r_ret, c_ret; int rx = 0, ry = 0, wx = 0, wy = 0; unsigned int mask = 0;
                if (XQueryPointer(g_rec.fx_dpy, DefaultRootWindow(g_rec.fx_dpy),
                                  &r_ret, &c_ret, &rx, &ry, &wx, &wy, &mask)) {
                    if (rx >= g_rec.rect.x && rx <= g_rec.rect.x + g_rec.rect.w &&
                        ry >= g_rec.rect.y && ry <= g_rec.rect.y + g_rec.rect.h) {
                        if (g_rec.ripple_count < 8) {
                            g_rec.ripples[g_rec.ripple_count++] = (Ripple){
                                rx - g_rec.rect.x, ry - g_rec.rect.y, raw->detail, g_get_monotonic_time()
                            };
                        }
                    }
                }
            } else if (ev.xcookie.evtype == XI_RawKeyPress) {
                KeySym ks = XkbKeycodeToKeysym(g_rec.fx_dpy, (KeyCode)raw->detail, 0, 0);
                const char *kn = XKeysymToString(ks);
                if (kn && *kn) {
                    snprintf(g_rec.key_text, sizeof(g_rec.key_text), "%s", kn);
                    g_rec.key_t0_us = g_get_monotonic_time();
                }
            }
            XFreeEventData(g_rec.fx_dpy, &ev.xcookie);
        }
    }
    return G_SOURCE_CONTINUE;
}

static void rec_fx_start(void) {
    if (!g_app.cfg.rec_keymouse_fx) return;
    Display *dpy = XOpenDisplay(NULL);
    if (!dpy) return;
    int xi_op = 0, ev_b = 0, err_b = 0;
    if (!XQueryExtension(dpy, "XInputExtension", &xi_op, &ev_b, &err_b)) {
        XCloseDisplay(dpy); return;
    }
    unsigned char mask_bytes[XIMaskLen(XI_LASTEVENT)] = {0};
    XISetMask(mask_bytes, XI_RawKeyPress);
    XISetMask(mask_bytes, XI_RawButtonPress);
    XIEventMask em = { XIAllMasterDevices, sizeof(mask_bytes), mask_bytes };
    XISelectEvents(dpy, DefaultRootWindow(dpy), &em, 1);
    XFlush(dpy);

    g_rec.fx_dpy = dpy;
    g_rec.xi_opcode = xi_op;
    GIOChannel *ch = g_io_channel_unix_new(ConnectionNumber(dpy));
    g_rec.fx_watch_id = g_io_add_watch(ch, G_IO_IN, on_xi_event, NULL);
    g_io_channel_unref(ch);

    GtkWidget *fw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(fw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(fw));
    if (vis) gtk_widget_set_visual(fw, vis);
    gtk_window_set_default_size(GTK_WINDOW(fw), g_rec.rect.w, g_rec.rect.h);
    gtk_window_move(GTK_WINDOW(fw), g_rec.rect.x, g_rec.rect.y);
    g_signal_connect(fw, "draw", G_CALLBACK(on_fx_draw), NULL);
    gtk_widget_show_all(fw);
    GdkWindow *gw = gtk_widget_get_window(fw);
    if (gw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(fw, empty);
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);
        cairo_region_destroy(empty);
        app_register_own_window(GDK_WINDOW_XID(gw));
    }
    g_rec.fx_win = fw;
    g_rec.fx_anim_timer = g_timeout_add(30, on_fx_anim, NULL);
}

static void rec_cleanup_ui(void) {
    rec_fx_stop();
    if (g_rec.timer_id) { g_source_remove(g_rec.timer_id); g_rec.timer_id = 0; }
    GtkWidget *ws[] = { g_rec.border_win, g_rec.hud_win };
    for (int i = 0; i < 2; i++) {
        if (ws[i]) {
            GdkWindow *gw = gtk_widget_get_window(ws[i]);
            if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
            gtk_widget_destroy(ws[i]);
        }
    }
    g_rec.border_win = g_rec.hud_win = NULL;
    if (!g_rec.converting) g_app.recorder_active = false;
}

static void rec_finish_notify(const char *path, int status) {
    g_rec.converting = false;
    g_app.recorder_active = false;
    struct stat st;
    if (status == 0 && stat(path, &st) == 0 && st.st_size > 0) {
        clipboard_copy_file(path);
        char sz[32], msg[PATH_MAX + 128];
        format_size_human((int64_t)st.st_size, sz, sizeof(sz));
        snprintf(msg, sizeof(msg), "已保存并复制无损文件 (%s)：%s", sz, path);
        sholuna_notify("Sholuna 录屏完成", msg);
    } else {
        sholuna_notify("Sholuna 录屏失败", "ffmpeg 编码未正常完成");
    }
}

/* ---- Post-Record Preview & Start/End Trim Window ---- */
typedef struct {
    GtkWidget *win;
    GtkWidget *s_start;
    GtkWidget *s_end;
    GtkWidget *c_fmt;
    GtkWidget *c_fps;
    char mkv_path[PATH_MAX];
    char thumb_path[PATH_MAX];
    char out_path[PATH_MAX];
    double dur;
} TrimCtx;

static void on_trim_export_done(GPid pid, gint status, gpointer d) {
    TrimCtx *ctx = (TrimCtx *)d;
    g_spawn_close_pid(pid);
    unlink(ctx->mkv_path);
    unlink(ctx->thumb_path);
    rec_finish_notify(ctx->out_path, status);
    free(ctx);
}

static void launch_export_ffmpeg(TrimCtx *ctx, double t0, double t1, const char *fmt, int fps) {
    if (t1 <= t0 + 0.1) t1 = ctx->dur;
    const char *ext = (strcmp(fmt, "gif") == 0) ? "gif"
                    : (strcmp(fmt, "webp") == 0) ? "webp" : "mp4";
    make_screenshot_path(ctx->out_path, sizeof(ctx->out_path), g_app.cfg.save_dir, "Sholuna_rec", ext);

    char ss_arg[32], to_arg[32], vf_arg[160];
    snprintf(ss_arg, sizeof(ss_arg), "%.2f", t0);
    snprintf(to_arg, sizeof(to_arg), "%.2f", t1);

    char *argv[28]; int n = 0;
    argv[n++] = "/usr/bin/ffmpeg";
    argv[n++] = "-y"; argv[n++] = "-hide_banner"; argv[n++] = "-loglevel"; argv[n++] = "error";
    argv[n++] = "-ss"; argv[n++] = ss_arg;
    argv[n++] = "-to"; argv[n++] = to_arg;
    argv[n++] = "-i"; argv[n++] = ctx->mkv_path;

    if (strcmp(fmt, "gif") == 0) {
        snprintf(vf_arg, sizeof(vf_arg),
                 "fps=%d,split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=sierra2_4a",
                 fps);
        argv[n++] = "-vf"; argv[n++] = vf_arg;
    } else if (strcmp(fmt, "mp4rgb") == 0) {
        argv[n++] = "-c:v"; argv[n++] = "libx264rgb";
        argv[n++] = "-crf"; argv[n++] = "0"; argv[n++] = "-preset"; argv[n++] = "ultrafast";
    } else if (strcmp(fmt, "webp") == 0) {
        argv[n++] = "-c:v"; argv[n++] = "libwebp_anim";
        argv[n++] = "-quality"; argv[n++] = "90"; argv[n++] = "-loop"; argv[n++] = "0";
    } else {
        argv[n++] = "-c:v"; argv[n++] = "libx264";
        argv[n++] = "-crf"; argv[n++] = "16"; argv[n++] = "-preset"; argv[n++] = "veryfast";
        argv[n++] = "-pix_fmt"; argv[n++] = "yuv420p";
    }
    argv[n++] = ctx->out_path;
    argv[n] = NULL;

    GPid pid = 0;
    sholuna_notify("Sholuna 录屏", "正在导出剪裁后的高清文件...");
    if (g_spawn_async(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD, NULL, NULL, &pid, NULL)) {
        g_child_watch_add(pid, on_trim_export_done, ctx);
    } else {
        unlink(ctx->mkv_path); unlink(ctx->thumb_path);
        rec_finish_notify(ctx->out_path, 1);
        free(ctx);
    }
}

static void on_trim_export_cb(GtkButton *b, gpointer d) {
    (void)b;
    TrimCtx *ctx = (TrimCtx *)d;
    double t0 = gtk_range_get_value(GTK_RANGE(ctx->s_start));
    double t1 = gtk_range_get_value(GTK_RANGE(ctx->s_end));
    int fi = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->c_fmt));
    const char *fmts[] = {"gif", "mp4", "mp4rgb", "webp"};
    if (fi < 0 || fi > 3) fi = 0;
    gchar *fps_s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ctx->c_fps));
    int fps = fps_s ? atoi(fps_s) : 24; g_free(fps_s);
    if (fps <= 0) fps = 24;
    gtk_widget_destroy(ctx->win);
    ctx->win = NULL;
    launch_export_ffmpeg(ctx, t0, t1, fmts[fi], fps);
}

static void on_trim_cancel_cb(GtkButton *b, gpointer d) {
    (void)b;
    TrimCtx *ctx = (TrimCtx *)d;
    unlink(ctx->mkv_path); unlink(ctx->thumb_path);
    gtk_widget_destroy(ctx->win);
    g_rec.converting = false;
    g_app.recorder_active = false;
    free(ctx);
}

static void open_trim_window(const char *mkv_path, const char *fmt, int fps) {
    TrimCtx *ctx = calloc(1, sizeof(TrimCtx));
    snprintf(ctx->mkv_path, sizeof(ctx->mkv_path), "%s", mkv_path);
    snprintf(ctx->thumb_path, sizeof(ctx->thumb_path), "/tmp/sholuna-thumb-%d.png", (int)getpid());
    ctx->dur = 3.0;

    char *pargv[] = {
        "/usr/bin/ffprobe", "-v", "error", "-show_entries", "format=duration",
        "-of", "default=noprint_wrappers=1:nokey=1", (char *)mkv_path, NULL
    };
    gchar *pout = NULL;
    if (g_spawn_sync(NULL, pargv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &pout, NULL, NULL, NULL) && pout) {
        double d = atof(pout); if (d > 0.2) ctx->dur = d;
        g_free(pout);
    }

    char *targv[] = {
        "/usr/bin/ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-i", (char *)mkv_path, "-vframes", "1", "-vf", "scale=420:-1", ctx->thumb_path, NULL
    };
    g_spawn_sync(NULL, targv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, NULL, NULL);

    if (!g_app.cfg.rec_trim_preview) {
        launch_export_ffmpeg(ctx, 0.0, ctx->dur, fmt, fps);
        return;
    }

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 录屏预览与剪裁");
    gtk_window_set_default_size(GTK_WINDOW(win), 480, 360);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    gtk_style_context_add_class(gtk_widget_get_style_context(win), "sholuna-dark");
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);

    GtkWidget *img = gtk_image_new_from_file(ctx->thumb_path);
    gtk_box_pack_start(GTK_BOX(vb), img, TRUE, TRUE, 0);

    char info[64]; snprintf(info, sizeof(info), "总时长: %.2f 秒 — 拖动滑块剪裁头尾", ctx->dur);
    gtk_box_pack_start(GTK_BOX(vb), gtk_label_new(info), FALSE, FALSE, 0);

    ctx->s_start = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, ctx->dur, 0.05);
    ctx->s_end = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, ctx->dur, 0.05);
    gtk_range_set_value(GTK_RANGE(ctx->s_start), 0.0);
    gtk_range_set_value(GTK_RANGE(ctx->s_end), ctx->dur);

    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 8);
    gtk_grid_set_row_spacing(GTK_GRID(g), 4);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("起点(秒):"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), ctx->s_start, 1, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("终点(秒):"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(g), ctx->s_end, 1, 1, 1, 1);
    gtk_widget_set_hexpand(ctx->s_start, TRUE);
    gtk_widget_set_hexpand(ctx->s_end, TRUE);
    gtk_box_pack_start(GTK_BOX(vb), g, FALSE, FALSE, 0);

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ctx->c_fmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "GIF (高清调色板)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "MP4 (H.264 高清)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "MP4 (无损 RGB)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "WebP (动图)");
    int af = 0;
    if (strcmp(fmt, "mp4") == 0) af = 1;
    else if (strcmp(fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(fmt, "webp") == 0) af = 3;
    gtk_combo_box_set_active(GTK_COMBO_BOX(ctx->c_fmt), af);

    ctx->c_fps = gtk_combo_box_text_new();
    const char *fopts[] = {"15", "24", "30", "60"}; int afp = 1;
    for (int i = 0; i < 4; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fps), fopts[i]);
        if (fps == atoi(fopts[i])) afp = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(ctx->c_fps), afp);

    GtkWidget *b_exp = gtk_button_new_with_label("导出并防压缩复制");
    gtk_style_context_add_class(gtk_widget_get_style_context(b_exp), "sholuna-accent");
    GtkWidget *b_can = gtk_button_new_with_label("丢弃");
    g_signal_connect(b_exp, "clicked", G_CALLBACK(on_trim_export_cb), ctx);
    g_signal_connect(b_can, "clicked", G_CALLBACK(on_trim_cancel_cb), ctx);

    gtk_box_pack_start(GTK_BOX(hb), ctx->c_fmt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), ctx->c_fps, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hb), b_can, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(hb), b_exp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), hb, FALSE, FALSE, 0);

    gtk_container_add(GTK_CONTAINER(win), vb);
    gtk_widget_show_all(win);
}

static void on_ff_exit(GPid pid, gint status, gpointer d) {
    (void)d;
    g_spawn_close_pid(pid);
    g_rec.ff_pid = 0;
    if (g_rec.ff_stdin >= 0) { close(g_rec.ff_stdin); g_rec.ff_stdin = -1; }
    g_rec.recording = false;
    rec_cleanup_ui();

    if (g_rec.cancelled || status != 0 || !g_rec.tmp_mkv[0]) {
        if (g_rec.tmp_mkv[0]) unlink(g_rec.tmp_mkv);
        g_rec.converting = false; g_app.recorder_active = false;
        return;
    }
    g_rec.converting = true;
    open_trim_window(g_rec.tmp_mkv, g_rec.fmt, g_rec.fps);
}

static gboolean rec_tick_cb(gpointer d) {
    (void)d;
    if (!g_rec.recording) return G_SOURCE_REMOVE;
    g_rec.elapsed_sec++;
    char buf[32]; snprintf(buf, sizeof(buf), "%02d:%02d", g_rec.elapsed_sec / 60, g_rec.elapsed_sec % 60);
    if (g_rec.lbl_time) gtk_label_set_text(GTK_LABEL(g_rec.lbl_time), buf);
    return G_SOURCE_CONTINUE;
}

static void rec_begin(void) {
    config_ensure_dirs(&g_app.cfg);
    int fi = gtk_combo_box_get_active(GTK_COMBO_BOX(g_rec.combo_fmt));
    const char *fmts[] = {"gif", "mp4", "mp4rgb", "webp"};
    if (fi < 0 || fi > 3) fi = 0;
    snprintf(g_rec.fmt, sizeof(g_rec.fmt), "%s", fmts[fi]);
    snprintf(g_app.cfg.rec_fmt, sizeof(g_app.cfg.rec_fmt), "%s", g_rec.fmt);
    gchar *fps_s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fps));
    g_rec.fps = fps_s ? atoi(fps_s) : 24; g_free(fps_s);
    if (g_rec.fps <= 0) g_rec.fps = 24;
    g_app.cfg.rec_fps = g_rec.fps;
    g_app.cfg.rec_keymouse_fx = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_fx));
    config_save(&g_app.cfg);

    snprintf(g_rec.tmp_mkv, sizeof(g_rec.tmp_mkv), "/tmp/sholuna-rec-%d.mkv", (int)getpid());
    const char *disp = getenv("DISPLAY"); if (!disp || !*disp) disp = ":0.0";
    char fps_arg[16], size_arg[32], in_arg[128];
    snprintf(fps_arg, sizeof(fps_arg), "%d", g_rec.fps);
    snprintf(size_arg, sizeof(size_arg), "%dx%d", g_rec.rect.w, g_rec.rect.h);
    snprintf(in_arg, sizeof(in_arg), "%s+%d,%d", disp, g_rec.rect.x, g_rec.rect.y);

    char *argv[] = {
        "/usr/bin/ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-f", "x11grab", "-framerate", fps_arg, "-video_size", size_arg, "-i", in_arg,
        "-c:v", "libx264rgb", "-crf", "0", "-preset", "ultrafast", g_rec.tmp_mkv, NULL
    };

    GPid pid = 0; int stdin_fd = -1;
    if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD,
                                  NULL, NULL, &pid, &stdin_fd, NULL, NULL, NULL)) {
        sholuna_notify("Sholuna 录屏失败", "无法启动 /usr/bin/ffmpeg"); return;
    }
    g_rec.ff_pid = pid; g_rec.ff_stdin = stdin_fd; g_rec.recording = true;
    g_rec.cancelled = false; g_rec.elapsed_sec = 0;
    rec_fx_start();
    g_child_watch_add(pid, on_ff_exit, NULL);
    g_rec.timer_id = g_timeout_add(1000, rec_tick_cb, NULL);
    gtk_button_set_label(GTK_BUTTON(g_rec.btn_rec), "停止并预览");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_rec.btn_rec), "sholuna-danger");
    gtk_widget_set_sensitive(g_rec.combo_fmt, FALSE);
    gtk_widget_set_sensitive(g_rec.combo_fps, FALSE);
    gtk_widget_set_sensitive(g_rec.chk_fx, FALSE);
}

void recorder_stop_if_active(void) {
    if (!g_rec.recording || g_rec.ff_stdin < 0) return;
    ssize_t wr = write(g_rec.ff_stdin, "q\n", 2); (void)wr;
    gtk_widget_set_sensitive(g_rec.btn_rec, FALSE);
}

static void on_rec_btn(GtkButton *b, gpointer d) { (void)b; (void)d; if (!g_rec.recording) rec_begin(); else recorder_stop_if_active(); }
static void on_rec_cancel(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (g_rec.recording) { g_rec.cancelled = true; recorder_stop_if_active(); }
    else rec_cleanup_ui();
}

static gboolean rec_border_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d; int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, 0.94, 0.25, 0.25, 0.95);
    cairo_set_line_width(cr, 3.0); cairo_rectangle(cr, 1.5, 1.5, ww - 3.0, wh - 3.0); cairo_stroke(cr);
    return TRUE;
}

void recorder_start(Rect r) {
    if (g_app.recorder_active || g_app.longshot_active) return;
    memset(&g_rec, 0, sizeof(g_rec));
    g_rec.ff_stdin = -1;
    r.w &= ~1; r.h &= ~1; if (r.w < 16) r.w = 16; if (r.h < 16) r.h = 16;
    g_rec.rect = r; g_app.recorder_active = true;

    int pad = 4;
    GtkWidget *bw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(bw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(bw));
    if (vis) gtk_widget_set_visual(bw, vis);
    gtk_window_set_default_size(GTK_WINDOW(bw), r.w + pad * 2, r.h + pad * 2);
    gtk_window_move(GTK_WINDOW(bw), r.x - pad, r.y - pad);
    g_signal_connect(bw, "draw", G_CALLBACK(rec_border_draw), NULL);
    gtk_widget_show_all(bw);
    GdkWindow *bgw = gtk_widget_get_window(bw);
    if (bgw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(bw, empty);
        gdk_window_input_shape_combine_region(bgw, empty, 0, 0);
        cairo_region_destroy(empty);
        app_register_own_window(GDK_WINDOW_XID(bgw));
    }
    g_rec.border_win = bw;

    GtkWidget *hw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(hw), "Sholuna 录屏");
    gtk_window_set_decorated(GTK_WINDOW(hw), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(hw), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(hw), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hw), "sholuna-hud");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_rec.combo_fmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "GIF (高清调色板)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "MP4 (H.264 高清)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "MP4 (无损 RGB)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "WebP (动图)");
    int af = 0;
    if (strcmp(g_app.cfg.rec_fmt, "mp4") == 0) af = 1;
    else if (strcmp(g_app.cfg.rec_fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(g_app.cfg.rec_fmt, "webp") == 0) af = 3;
    gtk_combo_box_set_active(GTK_COMBO_BOX(g_rec.combo_fmt), af);

    g_rec.combo_fps = gtk_combo_box_text_new();
    const char *fps_opts[] = {"15", "24", "30", "60"}; int afp = 1;
    for (int i = 0; i < 4; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fps), fps_opts[i]);
        if (g_app.cfg.rec_fps == atoi(fps_opts[i])) afp = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(g_rec.combo_fps), afp);

    g_rec.chk_fx = gtk_check_button_new_with_label("键鼠特效");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_fx), g_app.cfg.rec_keymouse_fx);
    g_rec.lbl_time = gtk_label_new("00:00");
    g_rec.btn_rec = gtk_button_new_with_label("开始录制");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_rec.btn_rec), "sholuna-accent");
    g_rec.btn_cancel = gtk_button_new_with_label("取消");

    g_signal_connect(g_rec.btn_rec, "clicked", G_CALLBACK(on_rec_btn), NULL);
    g_signal_connect(g_rec.btn_cancel, "clicked", G_CALLBACK(on_rec_cancel), NULL);

    gtk_box_pack_start(GTK_BOX(box), g_rec.combo_fmt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.combo_fps, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_fx, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.lbl_time, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), g_rec.btn_rec, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.btn_cancel, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(hw), box);

    Display *dpy = capture_xdisplay();
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    int hy = r.y + r.h + 10;
    if (hy + 50 > sh) hy = r.y > 54 ? r.y - 52 : 10;
    gtk_window_move(GTK_WINDOW(hw), r.x < 10 ? 10 : r.x, hy);
    gtk_widget_show_all(hw);
    GdkWindow *hgw = gtk_widget_get_window(hw);
    if (hgw) app_register_own_window(GDK_WINDOW_XID(hgw));
    g_rec.hud_win = hw;
}
