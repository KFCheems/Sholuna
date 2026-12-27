#include "sholuna.h"

#include <gdk/gdkkeysyms.h>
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

#define MAX_REC_SEGS 32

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
    GtkWidget *chk_sys;
    GtkWidget *chk_mic;
    GtkWidget *chk_cam;
    GtkWidget *chk_mouse;
    GtkWidget *combo_cd;
    GtkWidget *cd_win;
    guint cd_timer;
    int cd_rem;
    GtkWidget *btn_draw;
    GtkWidget *btn_pause;
    GtkWidget *lbl_time;
    GtkWidget *btn_rec;
    GtkWidget *btn_cancel;

    bool recording;
    bool paused;
    bool resuming;
    bool converting;
    bool cancelled;
    bool draw_mode;
    bool drawing_now;
    bool has_audio_track;
    GPid ff_pid;
    int ff_stdin;
    guint timer_id;
    int elapsed_sec;

    /* Live annotations drawn during recording (captured by x11grab!) */
    AnnotList live_annots;
    Annotation live_draft;
    bool has_live_draft;

    /* Multi-segment pause/resume files */
    char seg_files[MAX_REC_SEGS][PATH_MAX];
    int seg_count;
    char webcam_dev[64];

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

static bool probe_pactl_line(const char *arg, char *out, size_t sz) {
    char *argv[] = { "/usr/bin/pactl", (char *)arg, NULL };
    gchar *stdout_buf = NULL;
    gint status = 0;
    GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, &stdout_buf, NULL, &status, &err);
    if (err) g_error_free(err);
    if (!ok || status != 0 || !stdout_buf) { g_free(stdout_buf); return false; }
    size_t l = strlen(stdout_buf);
    while (l > 0 && (stdout_buf[l - 1] == '\n' || stdout_buf[l - 1] == '\r' || stdout_buf[l - 1] == ' '))
        stdout_buf[--l] = '\0';
    if (!l) { g_free(stdout_buf); return false; }
    snprintf(out, sz, "%s", stdout_buf);
    g_free(stdout_buf);
    return true;
}

static bool probe_webcam_device(char *out, size_t sz) {
    struct stat st;
    for (int i = 0; i < 4; i++) {
        char p[32]; snprintf(p, sizeof(p), "/dev/video%d", i);
        if (stat(p, &st) == 0) { snprintf(out, sz, "%s", p); return true; }
    }
    return false;
}

int recorder_list_audio_sources(bool monitors, char out[][192], int max_n) {
    if (!out || max_n <= 0) return 0;
    char *argv[] = { "/usr/bin/pactl", "list", "short", "sources", NULL };
    gchar *buf = NULL; gint status = 0; GError *err = NULL;
    gboolean ok = g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, &buf, NULL, &status, &err);
    if (err) g_error_free(err);
    if (!ok || status != 0 || !buf) { g_free(buf); return 0; }
    int count = 0;
    char *sp = NULL;
    for (char *ln = strtok_r(buf, "\n", &sp); ln && count < max_n; ln = strtok_r(NULL, "\n", &sp)) {
        char *t1 = strchr(ln, '\t'); if (!t1) continue;
        char *name = t1 + 1;
        char *t2 = strchr(name, '\t'); if (t2) *t2 = '\0';
        size_t nl = strlen(name);
        bool is_mon = (nl > 8 && strcmp(name + nl - 8, ".monitor") == 0);
        if (is_mon == monitors && nl > 0) {
            snprintf(out[count++], 192, "%s", name);
        }
    }
    g_free(buf);
    return count;
}

static void rec_apply_fx_input_mode(void) {
    if (!g_rec.fx_win) return;
    GdkWindow *gw = gtk_widget_get_window(g_rec.fx_win);
    if (!gw) return;
    if (g_rec.draw_mode) {
        gtk_widget_input_shape_combine_region(g_rec.fx_win, NULL);
        gdk_window_input_shape_combine_region(gw, NULL, 0, 0);
    } else {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(g_rec.fx_win, empty);
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);
        cairo_region_destroy(empty);
    }
}

static gboolean on_fx_press(GtkWidget *w, GdkEventButton *ev, gpointer d) {
    (void)w; (void)d;
    if (!g_rec.draw_mode || ev->button != 1) return FALSE;
    annot_item_free(&g_rec.live_draft);
    memset(&g_rec.live_draft, 0, sizeof(g_rec.live_draft));
    g_rec.live_draft.type = TOOL_PEN;
    g_rec.live_draft.color = (Color){0.98, 0.25, 0.25, 1.0};
    g_rec.live_draft.thickness = 4.0;
    annot_item_add_pt(&g_rec.live_draft, ev->x, ev->y);
    g_rec.has_live_draft = true;
    g_rec.drawing_now = true;
    gtk_widget_queue_draw(g_rec.fx_win);
    return TRUE;
}

static gboolean on_fx_motion(GtkWidget *w, GdkEventMotion *ev, gpointer d) {
    (void)w; (void)d;
    if (!g_rec.drawing_now || !g_rec.has_live_draft) return FALSE;
    annot_item_add_pt(&g_rec.live_draft, ev->x, ev->y);
    gtk_widget_queue_draw(g_rec.fx_win);
    return TRUE;
}

static gboolean on_fx_release(GtkWidget *w, GdkEventButton *ev, gpointer d) {
    (void)w; (void)ev; (void)d;
    if (g_rec.drawing_now && g_rec.has_live_draft) {
        annot_push(&g_rec.live_annots, &g_rec.live_draft);
        annot_item_free(&g_rec.live_draft);
        g_rec.has_live_draft = false;
        g_rec.drawing_now = false;
        gtk_widget_queue_draw(g_rec.fx_win);
    }
    return TRUE;
}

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
    annot_item_free(&g_rec.live_draft); g_rec.has_live_draft = false;
    annot_clear(&g_rec.live_annots);
    g_rec.ripple_count = 0;
    g_rec.key_text[0] = '\0';
}

static gboolean on_fx_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* Render persistent live recording pen annotations */
    annot_render_all(cr, NULL, &g_rec.live_annots, 0, 0);
    if (g_rec.has_live_draft) annot_render_item(cr, NULL, &g_rec.live_draft, 0, 0);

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
            cairo_rectangle(cr, bx, by, tw + 20, th + 10); cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.9 * alpha);
            cairo_set_line_width(cr, 1.4);
            cairo_rectangle(cr, bx, by, tw + 20, th + 10); cairo_stroke(cr);
            cairo_set_source_rgba(cr, 1, 1, 1, alpha);
            cairo_move_to(cr, bx + 10, by + 5); pango_cairo_show_layout(cr, lo);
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
    if (!g_rec.fx_dpy || !g_app.cfg.rec_keymouse_fx) return G_SOURCE_CONTINUE;
    while (XPending(g_rec.fx_dpy) > 0) {
        XEvent ev; XNextEvent(g_rec.fx_dpy, &ev);
        if (ev.xcookie.type == GenericEvent && ev.xcookie.extension == g_rec.xi_opcode &&
            XGetEventData(g_rec.fx_dpy, &ev.xcookie)) {
            XIRawEvent *raw = (XIRawEvent *)ev.xcookie.data;
            if (ev.xcookie.evtype == XI_RawButtonPress && (raw->detail == 1 || raw->detail == 3)) {
                Window r_ret, c_ret; int rx = 0, ry = 0, wx = 0, wy = 0; unsigned int mask = 0;
                if (XQueryPointer(g_rec.fx_dpy, DefaultRootWindow(g_rec.fx_dpy),
                                  &r_ret, &c_ret, &rx, &ry, &wx, &wy, &mask)) {
                    if (rx >= g_rec.rect.x && rx <= g_rec.rect.x + g_rec.rect.w &&
                        ry >= g_rec.rect.y && ry <= g_rec.rect.y + g_rec.rect.h &&
                        g_rec.ripple_count < 8) {
                        g_rec.ripples[g_rec.ripple_count++] = (Ripple){
                            rx - g_rec.rect.x, ry - g_rec.rect.y, raw->detail, g_get_monotonic_time()
                        };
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
    if (g_rec.fx_win) return;
    annot_init(&g_rec.live_annots);
    if (g_app.cfg.rec_keymouse_fx) {
        Display *dpy = XOpenDisplay(NULL);
        int xi_op = 0, ev_b = 0, err_b = 0;
        if (dpy && XQueryExtension(dpy, "XInputExtension", &xi_op, &ev_b, &err_b)) {
            unsigned char mask_bytes[XIMaskLen(XI_LASTEVENT)] = {0};
            XISetMask(mask_bytes, XI_RawKeyPress);
            XISetMask(mask_bytes, XI_RawButtonPress);
            XIEventMask em = { XIAllMasterDevices, sizeof(mask_bytes), mask_bytes };
            XISelectEvents(dpy, DefaultRootWindow(dpy), &em, 1);
            XFlush(dpy);
            g_rec.fx_dpy = dpy; g_rec.xi_opcode = xi_op;
            GIOChannel *ch = g_io_channel_unix_new(ConnectionNumber(dpy));
            g_rec.fx_watch_id = g_io_add_watch(ch, G_IO_IN, on_xi_event, NULL);
            g_io_channel_unref(ch);
        } else if (dpy) {
            XCloseDisplay(dpy);
        }
    }

    GtkWidget *fw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(fw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(fw));
    if (vis) gtk_widget_set_visual(fw, vis);
    gtk_window_set_default_size(GTK_WINDOW(fw), g_rec.rect.w, g_rec.rect.h);
    gtk_window_move(GTK_WINDOW(fw), g_rec.rect.x, g_rec.rect.y);
    gtk_widget_add_events(fw, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK);
    g_signal_connect(fw, "draw", G_CALLBACK(on_fx_draw), NULL);
    g_signal_connect(fw, "button-press-event", G_CALLBACK(on_fx_press), NULL);
    g_signal_connect(fw, "motion-notify-event", G_CALLBACK(on_fx_motion), NULL);
    g_signal_connect(fw, "button-release-event", G_CALLBACK(on_fx_release), NULL);
    gtk_widget_show_all(fw);
    GdkWindow *gw = gtk_widget_get_window(fw);
    if (gw) app_register_own_window(GDK_WINDOW_XID(gw));
    g_rec.fx_win = fw;
    rec_apply_fx_input_mode();
    g_rec.fx_anim_timer = g_timeout_add(30, on_fx_anim, NULL);
}

static void rec_stop_countdown(void) {
    if (g_rec.cd_timer) { g_source_remove(g_rec.cd_timer); g_rec.cd_timer = 0; }
    if (g_rec.cd_win) {
        GdkWindow *gw = gtk_widget_get_window(g_rec.cd_win);
        if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
        gtk_widget_destroy(g_rec.cd_win);
        g_rec.cd_win = NULL;
    }
    g_rec.cd_rem = 0;
}

static void rec_cleanup_ui(void) {
    rec_stop_countdown();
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

static void rec_unlink_segs(void) {
    for (int i = 0; i < g_rec.seg_count; i++) {
        if (g_rec.seg_files[i][0]) unlink(g_rec.seg_files[i]);
        g_rec.seg_files[i][0] = '\0';
    }
    g_rec.seg_count = 0;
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

/* ---- Post-Record Preview, Spatial Crop & Trim Window ---- */
typedef struct {
    GtkWidget *win;
    GtkWidget *s_start, *s_end;
    GtkWidget *s_cl, *s_ct, *s_cr, *s_cb;
    GtkWidget *c_fmt, *c_fps;
    char mkv_path[PATH_MAX];
    char thumb_path[PATH_MAX];
    char out_path[PATH_MAX];
    double dur;
    int vw, vh;
    bool has_audio;
    bool vaapi_used;
    double last_t0, last_t1;
    int last_fps, last_cl, last_ct, last_cr, last_cb;
    char last_fmt[16];
} TrimCtx;

static int g_vaapi_state = -1; /* -1 untested, 0 unavailable, 1 ok */
static char g_vaapi_dev[64] = "";

bool recorder_probe_vaapi(char *dev_out, size_t sz) {
    if (g_vaapi_state < 0) {
        g_vaapi_state = 0;
        for (int i = 128; i <= 129; i++) {
            char dev[64];
            snprintf(dev, sizeof(dev), "/dev/dri/renderD%d", i);
            struct stat st;
            if (stat(dev, &st) != 0) continue;
            char init_arg[96];
            snprintf(init_arg, sizeof(init_arg), "vaapi=va:%s", dev);
            char *argv[] = {
                "/usr/bin/ffmpeg", "-hide_banner", "-loglevel", "error",
                "-init_hw_device", init_arg,
                "-f", "lavfi", "-i", "color=c=black:s=256x256:d=0.05",
                "-vf", "format=nv12,hwupload",
                "-c:v", "h264_vaapi", "-f", "null", "-", NULL
            };
            gint status = -1;
            if (g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                             NULL, NULL, NULL, NULL, &status, NULL) && status == 0) {
                g_vaapi_state = 1;
                snprintf(g_vaapi_dev, sizeof(g_vaapi_dev), "%s", dev);
                break;
            }
        }
    }
    if (g_vaapi_state == 1 && dev_out && sz > 0) snprintf(dev_out, sz, "%s", g_vaapi_dev);
    return g_vaapi_state == 1;
}

static void launch_export_ffmpeg(TrimCtx *ctx, double t0, double t1, const char *fmt, int fps,
                                 int cl, int ct, int cr, int cb, bool allow_vaapi);

static void on_trim_export_done(GPid pid, gint status, gpointer d) {
    TrimCtx *ctx = (TrimCtx *)d;
    g_spawn_close_pid(pid);
    if (status != 0 && ctx->vaapi_used) {
        /* Fallback cleanly to software libx264 on VAAPI encode failure */
        ctx->vaapi_used = false;
        launch_export_ffmpeg(ctx, ctx->last_t0, ctx->last_t1, ctx->last_fmt,
                             ctx->last_fps, ctx->last_cl, ctx->last_ct, ctx->last_cr, ctx->last_cb, false);
        return;
    }
    unlink(ctx->mkv_path);
    unlink(ctx->thumb_path);
    rec_finish_notify(ctx->out_path, status);
    free(ctx);
}

static void launch_export_ffmpeg(TrimCtx *ctx, double t0, double t1, const char *fmt, int fps,
                                 int cl, int ct, int cr, int cb, bool allow_vaapi) {
    if (t1 <= t0 + 0.1) t1 = ctx->dur;
    ctx->last_t0 = t0; ctx->last_t1 = t1; ctx->last_fps = fps;
    ctx->last_cl = cl; ctx->last_ct = ct; ctx->last_cr = cr; ctx->last_cb = cb;
    snprintf(ctx->last_fmt, sizeof(ctx->last_fmt), "%s", fmt);
    ctx->vaapi_used = false;

    const char *ext = (strcmp(fmt, "gif") == 0) ? "gif"
                    : (strcmp(fmt, "webp") == 0) ? "webp"
                    : (strcmp(fmt, "apng") == 0) ? "apng" : "mp4";
    make_screenshot_path(ctx->out_path, sizeof(ctx->out_path), g_app.cfg.save_dir, "Sholuna_rec", ext);

    char ss_arg[32], to_arg[32], vf_arg[280], vdev[64] = "";
    snprintf(ss_arg, sizeof(ss_arg), "%.2f", t0);
    snprintf(to_arg, sizeof(to_arg), "%.2f", t1);

    int cw = (ctx->vw - cl - cr) & ~1;
    int ch = (ctx->vh - ct - cb) & ~1;
    char crop_pre[80] = "";
    if (cw >= 16 && ch >= 16 && (cl > 0 || ct > 0 || cr > 0 || cb > 0)) {
        snprintf(crop_pre, sizeof(crop_pre), "crop=%d:%d:%d:%d,", cw, ch, cl, ct);
    }

    bool use_vaapi = allow_vaapi && strcmp(fmt, "mp4") == 0 &&
                     (cw >= 128 && ch >= 128) &&
                     g_app.cfg.rec_hw_accel && recorder_probe_vaapi(vdev, sizeof(vdev));

    char *argv[40]; int n = 0;
    argv[n++] = "/usr/bin/ffmpeg";
    argv[n++] = "-y"; argv[n++] = "-hide_banner"; argv[n++] = "-loglevel"; argv[n++] = "error";
    if (use_vaapi) {
        argv[n++] = "-vaapi_device"; argv[n++] = vdev;
    }
    argv[n++] = "-ss"; argv[n++] = ss_arg;
    argv[n++] = "-to"; argv[n++] = to_arg;
    argv[n++] = "-i"; argv[n++] = ctx->mkv_path;

    if (strcmp(fmt, "gif") == 0) {
        snprintf(vf_arg, sizeof(vf_arg),
                 "%sfps=%d,split[s0][s1];[s0]palettegen=stats_mode=diff[p];[s1][p]paletteuse=dither=sierra2_4a",
                 crop_pre, fps);
        argv[n++] = "-vf"; argv[n++] = vf_arg;
    } else if (strcmp(fmt, "apng") == 0) {
        snprintf(vf_arg, sizeof(vf_arg), "%sfps=%d", crop_pre, fps);
        argv[n++] = "-vf"; argv[n++] = vf_arg;
        argv[n++] = "-c:v"; argv[n++] = "apng";
        argv[n++] = "-plays"; argv[n++] = "0";
    } else if (strcmp(fmt, "mp4rgb") == 0) {
        if (crop_pre[0]) {
            crop_pre[strlen(crop_pre) - 1] = '\0';
            argv[n++] = "-vf"; argv[n++] = crop_pre;
        }
        argv[n++] = "-c:v"; argv[n++] = "libx264rgb";
        argv[n++] = "-crf"; argv[n++] = "0"; argv[n++] = "-preset"; argv[n++] = "ultrafast";
        if (ctx->has_audio) { argv[n++] = "-c:a"; argv[n++] = "aac"; }
    } else if (strcmp(fmt, "webp") == 0) {
        snprintf(vf_arg, sizeof(vf_arg), "%sfps=%d", crop_pre, fps);
        argv[n++] = "-vf"; argv[n++] = vf_arg;
        argv[n++] = "-c:v"; argv[n++] = "libwebp_anim";
        argv[n++] = "-quality"; argv[n++] = "90"; argv[n++] = "-loop"; argv[n++] = "0";
    } else if (use_vaapi) {
        ctx->vaapi_used = true;
        snprintf(vf_arg, sizeof(vf_arg), "%sformat=nv12,hwupload", crop_pre);
        argv[n++] = "-vf"; argv[n++] = vf_arg;
        argv[n++] = "-c:v"; argv[n++] = "h264_vaapi";
        argv[n++] = "-qp"; argv[n++] = "20";
        if (ctx->has_audio) { argv[n++] = "-c:a"; argv[n++] = "aac"; argv[n++] = "-b:a"; argv[n++] = "128k"; }
    } else {
        if (crop_pre[0]) {
            crop_pre[strlen(crop_pre) - 1] = '\0';
            argv[n++] = "-vf"; argv[n++] = crop_pre;
        }
        argv[n++] = "-c:v"; argv[n++] = "libx264";
        argv[n++] = "-crf"; argv[n++] = "16"; argv[n++] = "-preset"; argv[n++] = "veryfast";
        argv[n++] = "-pix_fmt"; argv[n++] = "yuv420p";
        if (ctx->has_audio) { argv[n++] = "-c:a"; argv[n++] = "aac"; argv[n++] = "-b:a"; argv[n++] = "128k"; }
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
    int cl = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->s_cl));
    int ct = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->s_ct));
    int cr = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->s_cr));
    int cb = gtk_spin_button_get_value_as_int(GTK_SPIN_BUTTON(ctx->s_cb));
    int fi = gtk_combo_box_get_active(GTK_COMBO_BOX(ctx->c_fmt));
    const char *fmts[] = {"gif", "mp4", "mp4rgb", "webp", "apng"};
    if (fi < 0 || fi > 4) fi = 0;
    gchar *fps_s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(ctx->c_fps));
    int fps = fps_s ? atoi(fps_s) : 24; g_free(fps_s);
    if (fps <= 0) fps = 24;
    gtk_widget_destroy(ctx->win);
    ctx->win = NULL;
    launch_export_ffmpeg(ctx, t0, t1, fmts[fi], fps, cl, ct, cr, cb, true);
}

static void on_trim_cancel_cb(GtkButton *b, gpointer d) {
    (void)b; TrimCtx *ctx = (TrimCtx *)d;
    unlink(ctx->mkv_path); unlink(ctx->thumb_path);
    gtk_widget_destroy(ctx->win);
    g_rec.converting = false; g_app.recorder_active = false;
    free(ctx);
}

static void open_trim_window(const char *mkv_path, const char *fmt, int fps) {
    TrimCtx *ctx = calloc(1, sizeof(TrimCtx));
    snprintf(ctx->mkv_path, sizeof(ctx->mkv_path), "%s", mkv_path);
    snprintf(ctx->thumb_path, sizeof(ctx->thumb_path), "/tmp/sholuna-thumb-%d.png", (int)getpid());
    ctx->dur = 3.0; ctx->vw = g_rec.rect.w; ctx->vh = g_rec.rect.h;
    ctx->has_audio = g_rec.has_audio_track;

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
        launch_export_ffmpeg(ctx, 0.0, ctx->dur, fmt, fps, 0, 0, 0, 0, true);
        return;
    }

    GtkWidget *win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Sholuna 录屏预览、裁剪与导出");
    gtk_window_set_default_size(GTK_WINDOW(win), 520, 420);
    gtk_window_set_keep_above(GTK_WINDOW(win), TRUE);
    gtk_window_set_position(GTK_WINDOW(win), GTK_WIN_POS_CENTER);
    theme_apply_dark_window(win);
    ctx->win = win;

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(vb), 12);
    gtk_box_pack_start(GTK_BOX(vb), gtk_image_new_from_file(ctx->thumb_path), TRUE, TRUE, 0);

    char info[96];
    snprintf(info, sizeof(info), "总时长: %.2f 秒 · %dx%d%s", ctx->dur, ctx->vw, ctx->vh,
             ctx->has_audio ? " · 含音频" : "");
    gtk_box_pack_start(GTK_BOX(vb), gtk_label_new(info), FALSE, FALSE, 0);

    ctx->s_start = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, ctx->dur, 0.05);
    ctx->s_end = gtk_scale_new_with_range(GTK_ORIENTATION_HORIZONTAL, 0.0, ctx->dur, 0.05);
    gtk_range_set_value(GTK_RANGE(ctx->s_start), 0.0);
    gtk_range_set_value(GTK_RANGE(ctx->s_end), ctx->dur);

    GtkWidget *g = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(g), 8); gtk_grid_set_row_spacing(GTK_GRID(g), 4);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("起点(秒):"), 0, 0, 1, 1);
    gtk_grid_attach(GTK_GRID(g), ctx->s_start, 1, 0, 3, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("终点(秒):"), 0, 1, 1, 1);
    gtk_grid_attach(GTK_GRID(g), ctx->s_end, 1, 1, 3, 1);
    ctx->s_cl = gtk_spin_button_new_with_range(0, ctx->vw / 2, 2);
    ctx->s_ct = gtk_spin_button_new_with_range(0, ctx->vh / 2, 2);
    ctx->s_cr = gtk_spin_button_new_with_range(0, ctx->vw / 2, 2);
    ctx->s_cb = gtk_spin_button_new_with_range(0, ctx->vh / 2, 2);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("裁左:"), 0, 2, 1, 1); gtk_grid_attach(GTK_GRID(g), ctx->s_cl, 1, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("裁右:"), 2, 2, 1, 1); gtk_grid_attach(GTK_GRID(g), ctx->s_cr, 3, 2, 1, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("裁上:"), 0, 3, 1, 1); gtk_grid_attach(GTK_GRID(g), ctx->s_ct, 1, 3, 1, 1);
    gtk_grid_attach(GTK_GRID(g), gtk_label_new("裁下:"), 2, 3, 1, 1); gtk_grid_attach(GTK_GRID(g), ctx->s_cb, 3, 3, 1, 1);
    gtk_widget_set_hexpand(ctx->s_start, TRUE); gtk_widget_set_hexpand(ctx->s_end, TRUE);
    gtk_box_pack_start(GTK_BOX(vb), g, FALSE, FALSE, 0);

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    ctx->c_fmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "GIF (高清调色板)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "MP4 (H.264 高清)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "MP4 (无损 RGB)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "WebP (动图)");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ctx->c_fmt), "APNG (无损动图)");
    int af = 0;
    if (strcmp(fmt, "mp4") == 0) af = 1;
    else if (strcmp(fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(fmt, "webp") == 0) af = 3;
    else if (strcmp(fmt, "apng") == 0) af = 4;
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

static bool concat_segments_mkv(char *out_mkv, size_t sz) {
    if (g_rec.seg_count == 1) {
        snprintf(out_mkv, sz, "%s", g_rec.seg_files[0]);
        return true;
    }
    char list_path[PATH_MAX];
    snprintf(list_path, sizeof(list_path), "/tmp/sholuna-concat-%d.txt", (int)getpid());
    FILE *fp = fopen(list_path, "w");
    if (!fp) return false;
    for (int i = 0; i < g_rec.seg_count; i++) fprintf(fp, "file '%s'\n", g_rec.seg_files[i]);
    fclose(fp);
    snprintf(out_mkv, sz, "/tmp/sholuna-merged-%d.mkv", (int)getpid());
    char *argv[] = {
        "/usr/bin/ffmpeg", "-y", "-hide_banner", "-loglevel", "error",
        "-f", "concat", "-safe", "0", "-i", list_path, "-c", "copy", out_mkv, NULL
    };
    gint status = 0;
    g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, NULL, NULL, &status, NULL);
    unlink(list_path);
    for (int i = 0; i < g_rec.seg_count; i++) unlink(g_rec.seg_files[i]);
    g_rec.seg_count = 0;
    return status == 0;
}

static bool rec_spawn_segment(void);

static void on_ff_exit(GPid pid, gint status, gpointer d) {
    (void)d;
    g_spawn_close_pid(pid);
    g_rec.ff_pid = 0;
    if (g_rec.ff_stdin >= 0) { close(g_rec.ff_stdin); g_rec.ff_stdin = -1; }

    if (g_rec.paused && !g_rec.cancelled) {
        gtk_widget_set_sensitive(g_rec.btn_pause, TRUE);
        gtk_button_set_label(GTK_BUTTON(g_rec.btn_pause), "继续");
        gtk_widget_set_sensitive(g_rec.btn_rec, TRUE);
        return;
    }

    g_rec.recording = false;
    rec_cleanup_ui();

    if (g_rec.cancelled || (status != 0 && g_rec.seg_count == 0)) {
        rec_unlink_segs();
        g_rec.converting = false; g_app.recorder_active = false;
        return;
    }
    if (!concat_segments_mkv(g_rec.tmp_mkv, sizeof(g_rec.tmp_mkv))) {
        rec_unlink_segs();
        g_rec.converting = false; g_app.recorder_active = false;
        sholuna_notify("Sholuna 录屏失败", "多段视频合并失败");
        return;
    }
    g_rec.converting = true;
    open_trim_window(g_rec.tmp_mkv, g_rec.fmt, g_rec.fps);
}

static gboolean rec_tick_cb(gpointer d) {
    (void)d;
    if (!g_rec.recording) return G_SOURCE_REMOVE;
    if (!g_rec.paused) {
        g_rec.elapsed_sec++;
        char buf[32]; snprintf(buf, sizeof(buf), "%02d:%02d", g_rec.elapsed_sec / 60, g_rec.elapsed_sec % 60);
        if (g_rec.lbl_time) gtk_label_set_text(GTK_LABEL(g_rec.lbl_time), buf);
    }
    return G_SOURCE_CONTINUE;
}

static bool rec_spawn_segment(void) {
    if (g_rec.seg_count >= MAX_REC_SEGS) return false;
    char seg_path[PATH_MAX];
    snprintf(seg_path, sizeof(seg_path), "/tmp/sholuna-rec-%d-%d.mkv", (int)getpid(), g_rec.seg_count);
    snprintf(g_rec.seg_files[g_rec.seg_count], sizeof(g_rec.seg_files[0]), "%s", seg_path);

    const char *disp = getenv("DISPLAY"); if (!disp || !*disp) disp = ":0.0";
    char fps_arg[16], size_arg[32], in_arg[128];
    char sys_src[256] = {0}, mic_src[256] = {0};
    snprintf(fps_arg, sizeof(fps_arg), "%d", g_rec.fps);
    snprintf(size_arg, sizeof(size_arg), "%dx%d", g_rec.rect.w, g_rec.rect.h);
    snprintf(in_arg, sizeof(in_arg), "%s+%d,%d", disp, g_rec.rect.x, g_rec.rect.y);

    bool use_sys = false, use_mic = false;
    if (g_app.cfg.rec_sys_audio) {
        if (g_app.cfg.rec_sys_dev[0] && strcmp(g_app.cfg.rec_sys_dev, "auto") != 0) {
            snprintf(sys_src, sizeof(sys_src), "%s", g_app.cfg.rec_sys_dev);
            use_sys = true;
        } else if (probe_pactl_line("get-default-sink", sys_src, sizeof(sys_src) - 10)) {
            strcat(sys_src, ".monitor");
            use_sys = true;
        }
    }
    if (g_app.cfg.rec_mic_audio) {
        if (g_app.cfg.rec_mic_dev[0] && strcmp(g_app.cfg.rec_mic_dev, "auto") != 0) {
            snprintf(mic_src, sizeof(mic_src), "%s", g_app.cfg.rec_mic_dev);
            use_mic = true;
        } else if (probe_pactl_line("get-default-source", mic_src, sizeof(mic_src))) {
            use_mic = true;
        }
    }
    bool use_cam = g_app.cfg.rec_webcam && g_rec.webcam_dev[0];
    g_rec.has_audio_track = (use_sys || use_mic);

    char *argv[52]; int n = 0;
    argv[n++] = "/usr/bin/ffmpeg";
    argv[n++] = "-y"; argv[n++] = "-hide_banner"; argv[n++] = "-loglevel"; argv[n++] = "error";
    argv[n++] = "-f"; argv[n++] = "x11grab";
    argv[n++] = "-draw_mouse"; argv[n++] = g_app.cfg.rec_draw_mouse ? "1" : "0";
    argv[n++] = "-framerate"; argv[n++] = fps_arg;
    argv[n++] = "-video_size"; argv[n++] = size_arg;
    argv[n++] = "-i"; argv[n++] = in_arg;

    int next_idx = 1;
    int cam_idx = -1, sys_idx = -1, mic_idx = -1;
    if (use_cam) {
        argv[n++] = "-f"; argv[n++] = "v4l2";
        argv[n++] = "-video_size"; argv[n++] = "320x240";
        argv[n++] = "-i"; argv[n++] = g_rec.webcam_dev;
        cam_idx = next_idx++;
    }
    if (use_sys) {
        argv[n++] = "-f"; argv[n++] = "pulse";
        argv[n++] = "-i"; argv[n++] = sys_src;
        sys_idx = next_idx++;
    }
    if (use_mic) {
        argv[n++] = "-f"; argv[n++] = "pulse";
        argv[n++] = "-i"; argv[n++] = mic_src;
        mic_idx = next_idx++;
    }

    char fc[256] = {0};
    if (cam_idx >= 0 && sys_idx >= 0 && mic_idx >= 0) {
        snprintf(fc, sizeof(fc),
                 "[%d:v]hflip,scale=160:-1[cam];[0:v][cam]overlay=W-w-12:H-h-12[v];"
                 "[%d:a][%d:a]amix=inputs=2:duration=longest[a]", cam_idx, sys_idx, mic_idx);
        argv[n++] = "-filter_complex"; argv[n++] = fc;
        argv[n++] = "-map"; argv[n++] = "[v]"; argv[n++] = "-map"; argv[n++] = "[a]";
    } else if (cam_idx >= 0) {
        snprintf(fc, sizeof(fc), "[%d:v]hflip,scale=160:-1[cam];[0:v][cam]overlay=W-w-12:H-h-12[v]", cam_idx);
        argv[n++] = "-filter_complex"; argv[n++] = fc;
        argv[n++] = "-map"; argv[n++] = "[v]";
        if (sys_idx >= 0) { argv[n++] = "-map"; argv[n++] = "2:a"; }
        else if (mic_idx >= 0) { argv[n++] = "-map"; argv[n++] = "2:a"; }
    } else if (sys_idx >= 0 && mic_idx >= 0) {
        snprintf(fc, sizeof(fc), "[%d:a][%d:a]amix=inputs=2:duration=longest[a]", sys_idx, mic_idx);
        argv[n++] = "-filter_complex"; argv[n++] = fc;
        argv[n++] = "-map"; argv[n++] = "0:v"; argv[n++] = "-map"; argv[n++] = "[a]";
    }

    argv[n++] = "-c:v"; argv[n++] = "libx264rgb";
    argv[n++] = "-crf"; argv[n++] = "0"; argv[n++] = "-preset"; argv[n++] = "ultrafast";
    if (g_rec.has_audio_track) { argv[n++] = "-c:a"; argv[n++] = "flac"; }
    argv[n++] = seg_path;
    argv[n] = NULL;

    GPid pid = 0; int stdin_fd = -1;
    if (!g_spawn_async_with_pipes(NULL, argv, NULL, G_SPAWN_DO_NOT_REAP_CHILD,
                                  NULL, NULL, &pid, &stdin_fd, NULL, NULL, NULL)) {
        sholuna_notify("Sholuna 录屏失败", "无法启动 /usr/bin/ffmpeg");
        return false;
    }
    g_rec.seg_count++;
    g_rec.ff_pid = pid; g_rec.ff_stdin = stdin_fd;
    g_child_watch_add(pid, on_ff_exit, NULL);
    return true;
}

static gboolean rec_cd_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    double rad = 24.0;
    cairo_new_sub_path(cr);
    cairo_arc(cr, ww - rad, rad, rad, -M_PI * 0.5, 0);
    cairo_arc(cr, ww - rad, wh - rad, rad, 0, M_PI * 0.5);
    cairo_arc(cr, rad, wh - rad, rad, M_PI * 0.5, M_PI);
    cairo_arc(cr, rad, rad, rad, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
    cairo_set_source_rgba(cr, 0.08, 0.10, 0.14, 0.86); cairo_fill(cr);
    char txt[16]; snprintf(txt, sizeof(txt), "%d", g_rec.cd_rem);
    cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 56);
    cairo_text_extents_t te; cairo_text_extents(cr, txt, &te);
    cairo_move_to(cr, (ww - te.width) * 0.5 - te.x_bearing, (wh - te.height) * 0.5 - te.y_bearing);
    cairo_show_text(cr, txt);
    return TRUE;
}

static void rec_start_now(void) {
    g_rec.seg_count = 0;
    g_rec.paused = false; g_rec.cancelled = false; g_rec.elapsed_sec = 0;
    if (!rec_spawn_segment()) return;
    g_rec.recording = true;
    rec_fx_start();
    g_rec.timer_id = g_timeout_add(1000, rec_tick_cb, NULL);
    gtk_button_set_label(GTK_BUTTON(g_rec.btn_rec), "停止");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_rec.btn_rec), "sholuna-danger");
    gtk_widget_set_sensitive(g_rec.btn_rec, TRUE);
    gtk_widget_set_sensitive(g_rec.btn_pause, TRUE);
    gtk_widget_set_sensitive(g_rec.btn_draw, TRUE);
}

static gboolean rec_cd_tick_cb(gpointer d) {
    (void)d;
    if (!g_rec.cd_win) { g_rec.cd_timer = 0; return G_SOURCE_REMOVE; }
    g_rec.cd_rem--;
    if (g_rec.cd_rem <= 0) {
        rec_stop_countdown();
        rec_start_now();
        return G_SOURCE_REMOVE;
    }
    gtk_widget_queue_draw(g_rec.cd_win);
    return G_SOURCE_CONTINUE;
}

static void rec_begin(void) {
    config_ensure_dirs(&g_app.cfg);
    int fi = gtk_combo_box_get_active(GTK_COMBO_BOX(g_rec.combo_fmt));
    const char *fmts[] = {"gif", "mp4", "mp4rgb", "webp", "apng"};
    if (fi < 0 || fi > 4) fi = 0;
    snprintf(g_rec.fmt, sizeof(g_rec.fmt), "%s", fmts[fi]);
    snprintf(g_app.cfg.rec_fmt, sizeof(g_app.cfg.rec_fmt), "%s", g_rec.fmt);
    gchar *fps_s = gtk_combo_box_text_get_active_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fps));
    g_rec.fps = fps_s ? atoi(fps_s) : 24; g_free(fps_s);
    if (g_rec.fps <= 0) g_rec.fps = 24;
    g_app.cfg.rec_fps = g_rec.fps;
    g_app.cfg.rec_keymouse_fx = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_fx));
    g_app.cfg.rec_sys_audio = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_sys));
    g_app.cfg.rec_mic_audio = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_mic));
    g_app.cfg.rec_draw_mouse = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_mouse));
    int cdi = gtk_combo_box_get_active(GTK_COMBO_BOX(g_rec.combo_cd));
    g_app.cfg.rec_countdown = (cdi == 1) ? 3 : ((cdi == 2) ? 5 : 0);
    if (g_rec.webcam_dev[0])
        g_app.cfg.rec_webcam = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(g_rec.chk_cam));
    config_save(&g_app.cfg);

    gtk_widget_set_sensitive(g_rec.combo_fmt, FALSE);
    gtk_widget_set_sensitive(g_rec.combo_fps, FALSE);
    gtk_widget_set_sensitive(g_rec.chk_sys, FALSE);
    gtk_widget_set_sensitive(g_rec.chk_mic, FALSE);
    gtk_widget_set_sensitive(g_rec.chk_cam, FALSE);
    gtk_widget_set_sensitive(g_rec.chk_mouse, FALSE);
    gtk_widget_set_sensitive(g_rec.combo_cd, FALSE);

    if (g_app.cfg.rec_countdown > 0) {
        g_rec.cd_rem = g_app.cfg.rec_countdown;
        gtk_widget_set_sensitive(g_rec.btn_rec, FALSE);
        GtkWidget *cw = gtk_window_new(GTK_WINDOW_POPUP);
        gtk_widget_set_app_paintable(cw, TRUE);
        GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(cw));
        if (vis) gtk_widget_set_visual(cw, vis);
        gtk_window_set_default_size(GTK_WINDOW(cw), 120, 120);
        gtk_window_move(GTK_WINDOW(cw), g_rec.rect.x + (g_rec.rect.w - 120) / 2,
                        g_rec.rect.y + (g_rec.rect.h - 120) / 2);
        g_signal_connect(cw, "draw", G_CALLBACK(rec_cd_draw), NULL);
        gtk_widget_show_all(cw);
        GdkWindow *cgw = gtk_widget_get_window(cw);
        if (cgw) {
            cairo_region_t *empty = cairo_region_create();
            gtk_widget_input_shape_combine_region(cw, empty);
            gdk_window_input_shape_combine_region(cgw, empty, 0, 0);
            cairo_region_destroy(empty);
            app_register_own_window(GDK_WINDOW_XID(cgw));
        }
        g_rec.cd_win = cw;
        g_rec.cd_timer = g_timeout_add(1000, rec_cd_tick_cb, NULL);
        return;
    }
    rec_start_now();
}

void recorder_stop_if_active(void) {
    if (!g_rec.recording) return;
    if (g_rec.paused && g_rec.ff_pid == 0) {
        /* Stopping while already paused -> directly merge & preview */
        g_rec.paused = false;
        g_rec.recording = false;
        rec_cleanup_ui();
        if (g_rec.cancelled || g_rec.seg_count == 0) {
            rec_unlink_segs(); g_rec.converting = false; g_app.recorder_active = false; return;
        }
        if (concat_segments_mkv(g_rec.tmp_mkv, sizeof(g_rec.tmp_mkv))) {
            g_rec.converting = true;
            open_trim_window(g_rec.tmp_mkv, g_rec.fmt, g_rec.fps);
        } else {
            rec_unlink_segs(); g_rec.converting = false; g_app.recorder_active = false;
        }
        return;
    }
    if (g_rec.ff_stdin >= 0) {
        ssize_t wr = write(g_rec.ff_stdin, "q\n", 2); (void)wr;
        gtk_widget_set_sensitive(g_rec.btn_rec, FALSE);
        gtk_widget_set_sensitive(g_rec.btn_pause, FALSE);
    }
}

static void on_rec_pause(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (!g_rec.recording) return;
    if (!g_rec.paused) {
        g_rec.paused = true;
        gtk_widget_set_sensitive(g_rec.btn_pause, FALSE);
        if (g_rec.ff_stdin >= 0) { ssize_t wr = write(g_rec.ff_stdin, "q\n", 2); (void)wr; }
    } else {
        g_rec.paused = false;
        if (rec_spawn_segment()) {
            gtk_button_set_label(GTK_BUTTON(g_rec.btn_pause), "暂停");
        }
    }
}

static void on_rec_draw_toggle(GtkToggleButton *tb, gpointer d) {
    (void)d;
    g_rec.draw_mode = gtk_toggle_button_get_active(tb);
    rec_apply_fx_input_mode();
}

static void on_rec_btn(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (!g_rec.recording) rec_begin();
    else { g_rec.paused = g_rec.paused && (g_rec.ff_pid == 0); recorder_stop_if_active(); }
}

static void on_rec_cancel(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    if (g_rec.recording) { g_rec.cancelled = true; recorder_stop_if_active(); }
    else rec_cleanup_ui();
}

static gboolean on_rec_delete(GtkWidget *w, GdkEvent *e, gpointer d) {
    (void)w; (void)e; (void)d;
    on_rec_cancel(NULL, NULL);
    return TRUE;
}

static gboolean rec_border_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d; int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, g_rec.paused ? 0.96 : 0.94, g_rec.paused ? 0.72 : 0.25, 0.20, 0.95);
    cairo_set_line_width(cr, 3.0); cairo_rectangle(cr, 1.5, 1.5, ww - 3.0, wh - 3.0); cairo_stroke(cr);
    return TRUE;
}

void recorder_start(Rect r) {
    if (g_app.recorder_active || g_app.longshot_active) return;
    memset(&g_rec, 0, sizeof(g_rec));
    g_rec.ff_stdin = -1;
    r.w &= ~1; r.h &= ~1; if (r.w < 16) r.w = 16; if (r.h < 16) r.h = 16;
    g_rec.rect = r; g_app.recorder_active = true;
    probe_webcam_device(g_rec.webcam_dev, sizeof(g_rec.webcam_dev));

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
    g_signal_connect(hw, "delete-event", G_CALLBACK(on_rec_delete), NULL);

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 5);
    g_rec.combo_fmt = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "GIF");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "MP4");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "MP4无损");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "WebP");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fmt), "APNG");
    int af = 0;
    if (strcmp(g_app.cfg.rec_fmt, "mp4") == 0) af = 1;
    else if (strcmp(g_app.cfg.rec_fmt, "mp4rgb") == 0) af = 2;
    else if (strcmp(g_app.cfg.rec_fmt, "webp") == 0) af = 3;
    else if (strcmp(g_app.cfg.rec_fmt, "apng") == 0) af = 4;
    gtk_combo_box_set_active(GTK_COMBO_BOX(g_rec.combo_fmt), af);

    g_rec.combo_fps = gtk_combo_box_text_new();
    const char *fps_opts[] = {"15", "24", "30", "60"}; int afp = 1;
    for (int i = 0; i < 4; i++) {
        gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_fps), fps_opts[i]);
        if (g_app.cfg.rec_fps == atoi(fps_opts[i])) afp = i;
    }
    gtk_combo_box_set_active(GTK_COMBO_BOX(g_rec.combo_fps), afp);

    g_rec.chk_fx = gtk_check_button_new_with_label("键鼠");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_fx), g_app.cfg.rec_keymouse_fx);
    g_rec.chk_mouse = gtk_check_button_new_with_label("指针");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_mouse), g_app.cfg.rec_draw_mouse);
    g_rec.combo_cd = gtk_combo_box_text_new();
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_cd), "0s");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_cd), "3s");
    gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(g_rec.combo_cd), "5s");
    gtk_combo_box_set_active(GTK_COMBO_BOX(g_rec.combo_cd),
                             g_app.cfg.rec_countdown == 3 ? 1 : (g_app.cfg.rec_countdown == 5 ? 2 : 0));
    g_rec.chk_sys = gtk_check_button_new_with_label("系统音");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_sys), g_app.cfg.rec_sys_audio);
    g_rec.chk_mic = gtk_check_button_new_with_label("麦克风");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_mic), g_app.cfg.rec_mic_audio);
    g_rec.chk_cam = gtk_check_button_new_with_label("摄像头");
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(g_rec.chk_cam), g_rec.webcam_dev[0] && g_app.cfg.rec_webcam);
    if (!g_rec.webcam_dev[0]) {
        gtk_widget_set_sensitive(g_rec.chk_cam, FALSE);
        gtk_widget_set_tooltip_text(g_rec.chk_cam, "未检测到摄像头设备 (/dev/video*)");
    }

    g_rec.btn_draw = gtk_toggle_button_new_with_label("画笔");
    gtk_widget_set_sensitive(g_rec.btn_draw, FALSE);
    g_rec.btn_pause = gtk_button_new_with_label("暂停");
    gtk_widget_set_sensitive(g_rec.btn_pause, FALSE);
    g_rec.lbl_time = gtk_label_new("00:00");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_rec.lbl_time), "sholuna-mono");
    g_rec.btn_rec = gtk_button_new_with_label("开始");
    gtk_style_context_add_class(gtk_widget_get_style_context(g_rec.btn_rec), "sholuna-danger");
    g_rec.btn_cancel = gtk_button_new_with_label("取消");

    g_signal_connect(g_rec.btn_draw, "toggled", G_CALLBACK(on_rec_draw_toggle), NULL);
    g_signal_connect(g_rec.btn_pause, "clicked", G_CALLBACK(on_rec_pause), NULL);
    g_signal_connect(g_rec.btn_rec, "clicked", G_CALLBACK(on_rec_btn), NULL);
    g_signal_connect(g_rec.btn_cancel, "clicked", G_CALLBACK(on_rec_cancel), NULL);

    gtk_box_pack_start(GTK_BOX(box), g_rec.combo_fmt, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.combo_fps, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.combo_cd, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_fx, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_mouse, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_sys, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_mic, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.chk_cam, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), g_rec.btn_draw, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_rec.btn_pause, FALSE, FALSE, 0);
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
