#include "sholuna.h"

#include <ctype.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkx.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef enum {
    BTN_SELECT = 0,
    BTN_RECT,
    BTN_ELLIPSE,
    BTN_LINE,
    BTN_ARROW,
    BTN_PEN,
    BTN_HIGHLIGHTER,
    BTN_TEXT,
    BTN_MOSAIC,
    BTN_BLUR,
    BTN_SPOTLIGHT,
    BTN_MAGNIFIER,
    BTN_NUMBER,
    BTN_ERASER,
    BTN_SEP1,
    BTN_UNDO,
    BTN_REDO,
    BTN_SEP2,
    BTN_LONG,
    BTN_RECORD,
    BTN_OCR,
    BTN_TRANSLATE,
    BTN_QR,
    BTN_BEAUTIFY,
    BTN_2X,
    BTN_SEP3,
    BTN_PIN,
    BTN_SAVE,
    BTN_COPY_FILE,
    BTN_COPY_IMG,
    BTN_DONE,
    BTN_CANCEL,
    BTN_COUNT
} ToolbarBtnId;

typedef struct {
    ToolbarBtnId id;
    bool is_sep;
    int x, y, w, h;
    const char *tooltip;
} TbBtn;

typedef struct {
    int x, y, w, h;
    bool visible;
    TbBtn btns[BTN_COUNT];
    int hover_idx;
} ToolbarState;

typedef struct {
    int x, y, w, h;
    bool visible;
} SubBarState;

typedef enum {
    DRAG_NONE = 0,
    DRAG_SELECT,
    DRAG_MOVE_SEL,
    DRAG_RESIZE_SEL,
    DRAG_ANNOT,
    DRAG_MOVE_ANNOT
} DragMode;

typedef struct {
    GtkWidget *win;
    GtkWidget *fixed;
    GtkWidget *area;
    GtkWidget *text_entry;
    bool text_active;
    double text_x, text_y;

    OverlayMode mode;
    cairo_surface_t *bg;
    Rect screen_bounds;
    WinRectList win_rects;
    int snap_idx; /* 0 = latest capture */

    bool has_sel;
    Rect sel;
    Rect hover_win;
    int mx, my;
    int press_x, press_y;
    int last_mx, last_my;
    Rect orig_sel;
    DragMode drag;
    int resize_handle;

    ToolType tool;
    Color cur_color;
    double thickness;
    int font_size;
    bool filled;
    bool upscale_2x;
    bool beautify;
    bool hide_toolbar;
    bool mag_hidden;
    bool win_detect_disabled;
    ColorFormat color_fmt;

    AnnotList annots;
    Annotation draft;
    bool has_draft;
    int sel_annot_idx;

    /* Live QR detection banner */
    bool qr_found;
    char qr_text[1024];
    int qr_bx, qr_by, qr_bw, qr_bh;
    int qr_copy_x, qr_copy_w;
    int qr_open_x, qr_open_w;
    bool qr_is_url;

    ToolbarState tb;
    SubBarState sb;
} OverlayState;

static OverlayState g_ov;
static Rect g_last_sel = {0};

static const Color PALETTE[9] = {
    {0.93, 0.24, 0.24, 1.0},
    {0.98, 0.56, 0.14, 1.0},
    {0.98, 0.80, 0.10, 1.0},
    {0.18, 0.78, 0.35, 1.0},
    {0.13, 0.65, 0.95, 1.0},
    {0.62, 0.36, 0.95, 1.0},
    {0.96, 0.38, 0.68, 1.0},
    {0.12, 0.12, 0.14, 1.0},
    {1.00, 1.00, 1.00, 1.0},
};
static const double THICKNESS_LEVELS[3] = {2.0, 4.0, 7.0};

static const struct {
    ToolbarBtnId id;
    bool is_sep;
    int width;
    const char *tip;
} TB_DEFS[BTN_COUNT] = {
    {BTN_SELECT,      false, 26, "选择/移动标注 (Ctrl+E / V)"},
    {BTN_RECT,        false, 26, "矩形 (Shift+1 / 1)"},
    {BTN_ELLIPSE,     false, 26, "椭圆 (再按 Shift+1 / 1)"},
    {BTN_LINE,        false, 26, "直线 (Shift+2 / 2)"},
    {BTN_ARROW,       false, 26, "箭头 (Shift+3 / 3)"},
    {BTN_NUMBER,      false, 26, "序号 ① (Shift+4 / 4)"},
    {BTN_PEN,         false, 26, "画笔 (Shift+5 / 5)"},
    {BTN_HIGHLIGHTER, false, 26, "荧光笔 (Shift+6 / 6)"},
    {BTN_MOSAIC,      false, 26, "马赛克 (Shift+7 / 7)"},
    {BTN_BLUR,        false, 26, "模糊 (再按 Shift+7 / 7)"},
    {BTN_TEXT,        false, 26, "文字 (Shift+8 / 8)"},
    {BTN_ERASER,      false, 26, "橡皮擦 (Shift+9 / 9)"},
    {BTN_SPOTLIGHT,   false, 26, "聚光灯高亮 (Shift+0 / 0)"},
    {BTN_MAGNIFIER,   false, 26, "局部放大镜 (Shift+= / M)"},
    {BTN_SEP1,        true,   7, NULL},
    {BTN_UNDO,        false, 24, "撤销 (Ctrl+Z)"},
    {BTN_REDO,        false, 24, "重做 (Ctrl+Y)"},
    {BTN_SEP2,        true,   7, NULL},
    {BTN_LONG,        false, 26, "长截图 (L)"},
    {BTN_RECORD,      false, 26, "录屏 GIF/MP4 (G)"},
    {BTN_OCR,         false, 30, "OCR 识字 (Shift+C / O)"},
    {BTN_TRANSLATE,   false, 26, "AI 翻译 (Ctrl+Q)"},
    {BTN_QR,          false, 26, "识别二维码 (Q)"},
    {BTN_BEAUTIFY,    false, 26, "圆角阴影美化 (B)"},
    {BTN_2X,          false, 26, "2× 超清放大开关"},
    {BTN_SEP3,        true,   7, NULL},
    {BTN_PIN,         false, 26, "贴图到屏幕 (Tab / Ctrl+T)"},
    {BTN_SAVE,        false, 26, "保存 PNG (Ctrl+S, 快速 Ctrl+Shift+S)"},
    {BTN_COPY_FILE,   false, 32, "防压缩文件复制 [微信/QQ不糊] (Ctrl+Shift+C)"},
    {BTN_COPY_IMG,    false, 26, "复制无损 PNG 图像 (Ctrl+Alt+C)"},
    {BTN_DONE,        false, 28, "完成并按默认模式复制 (Enter / Ctrl+C)"},
    {BTN_CANCEL,      false, 24, "取消 (Esc / Ctrl+W)"},
};

static bool is_draw_tool(ToolType t) {
    return (t >= TOOL_RECT && t <= TOOL_NUMBER);
}

static void round_rect_path(cairo_t *cr, double x, double y, double w, double h, double r) {
    double rr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI * 0.5, 0);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI * 0.5);
    cairo_arc(cr, x + rr, y + h - rr, rr, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static Rect normalize_rect(int x1, int y1, int x2, int y2) {
    Rect r;
    r.x = x1 < x2 ? x1 : x2;
    r.y = y1 < y2 ? y1 : y2;
    r.w = abs(x2 - x1);
    r.h = abs(y2 - y1);
    return r;
}

static void get_pixel_rgb(cairo_surface_t *surf, int x, int y, int *r, int *g, int *b) {
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= w) x = w - 1;
    if (y >= h) y = h - 1;
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint32_t px = *(const uint32_t *)(data + (size_t)y * (size_t)stride + (size_t)x * 4);
    *r = (int)((px >> 16) & 0xFF);
    *g = (int)((px >> 8) & 0xFF);
    *b = (int)(px & 0xFF);
}

static void format_color(int r, int g, int b, ColorFormat fmt, char *buf, size_t sz) {
    if (fmt == COLOR_FMT_HEX) snprintf(buf, sz, "#%02X%02X%02X", r, g, b);
    else if (fmt == COLOR_FMT_RGB) snprintf(buf, sz, "rgb(%d, %d, %d)", r, g, b);
    else {
        double rf = r / 255.0, gf = g / 255.0, bf = b / 255.0;
        double mx = fmax(rf, fmax(gf, bf)), mn = fmin(rf, fmin(gf, bf));
        double l = (mx + mn) * 0.5, h = 0.0, s = 0.0, d = mx - mn;
        if (d > 1e-6) {
            s = l > 0.5 ? d / (2.0 - mx - mn) : d / (mx + mn);
            if (mx == rf) h = fmod((gf - bf) / d + 6.0, 6.0);
            else if (mx == gf) h = (bf - rf) / d + 2.0;
            else h = (rf - gf) / d + 4.0;
            h *= 60.0;
        }
        snprintf(buf, sz, "hsl(%.0f, %.0f%%, %.0f%%)", h, s * 100.0, l * 100.0);
    }
}

static void run_qr_check(void) {
    g_ov.qr_found = false;
    g_ov.qr_text[0] = '\0';
    g_ov.qr_is_url = false;
    if (!g_ov.has_sel || g_ov.sel.w < 36 || g_ov.sel.h < 36) return;
    cairo_surface_t *crop = surface_crop(g_ov.bg, g_ov.sel);
    if (!crop) return;
    if (qr_decode_surface(crop, g_ov.qr_text, sizeof(g_ov.qr_text))) {
        g_ov.qr_found = true;
        g_ov.qr_is_url = (strncmp(g_ov.qr_text, "http://", 7) == 0 ||
                          strncmp(g_ov.qr_text, "https://", 8) == 0);
    }
    cairo_surface_destroy(crop);
}

static void switch_snapshot(int delta) {
    int total = snapshot_count();
    if (total <= 1) return;
    int next = g_ov.snap_idx + delta;
    if (next < 0) next = 0;
    if (next >= total) next = total - 1;
    if (next == g_ov.snap_idx) return;
    cairo_surface_t *ns = snapshot_load(next);
    if (!ns) return;
    if (g_ov.bg) cairo_surface_destroy(g_ov.bg);
    g_ov.bg = ns;
    g_ov.snap_idx = next;
    if (g_ov.has_sel) run_qr_check();
    gtk_widget_queue_draw(g_ov.area);
}

static void commit_text_entry(void) {
    if (!g_ov.text_active || !g_ov.text_entry) return;
    const char *txt = gtk_entry_get_text(GTK_ENTRY(g_ov.text_entry));
    if (txt && *txt) {
        Annotation a = {0};
        a.type = TOOL_TEXT;
        a.color = g_ov.cur_color;
        a.x1 = g_ov.text_x; a.y1 = g_ov.text_y;
        a.font_size = g_ov.font_size;
        a.text = strdup(txt);
        annot_push(&g_ov.annots, &a);
        annot_item_free(&a);
    }
    g_ov.text_active = false;
    gtk_entry_set_text(GTK_ENTRY(g_ov.text_entry), "");
    gtk_widget_hide(g_ov.text_entry);
    gtk_widget_grab_focus(g_ov.area);
    gtk_widget_queue_draw(g_ov.area);
}

static void open_text_entry(double x, double y) {
    commit_text_entry();
    g_ov.text_active = true; g_ov.text_x = x; g_ov.text_y = y;
    char css[256];
    snprintf(css, sizeof(css),
             "entry { background: rgba(20,22,28,0.78); color: rgb(%d,%d,%d);"
             " border: 1px dashed #22A6F2; border-radius: 3px; padding: 2px 6px;"
             " font-family: 'Noto Sans CJK SC'; font-size: %dpx; font-weight: bold; }",
             (int)(g_ov.cur_color.r * 255), (int)(g_ov.cur_color.g * 255),
             (int)(g_ov.cur_color.b * 255), g_ov.font_size);
    GtkCssProvider *prov = gtk_css_provider_new();
    gtk_css_provider_load_from_data(prov, css, -1, NULL);
    gtk_style_context_add_provider(gtk_widget_get_style_context(g_ov.text_entry),
                                   GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(prov);
    int px = (int)x, py = (int)y;
    if (px > g_ov.screen_bounds.w - 220) px = g_ov.screen_bounds.w - 220;
    if (py > g_ov.screen_bounds.h - 44) py = g_ov.screen_bounds.h - 44;
    gtk_fixed_move(GTK_FIXED(g_ov.fixed), g_ov.text_entry, px, py);
    gtk_widget_show(g_ov.text_entry);
    gtk_widget_grab_focus(g_ov.text_entry);
}

static void layout_toolbar(void) {
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) {
        g_ov.tb.visible = false; g_ov.sb.visible = false; return;
    }
    int total_w = 12;
    for (int i = 0; i < BTN_COUNT; i++) total_w += TB_DEFS[i].width;
    int tb_h = 36, sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    int tx = g_ov.sel.x + g_ov.sel.w - total_w;
    if (tx < 6) tx = 6;
    if (tx + total_w > sw - 6) tx = sw - total_w - 6;

    int ty = g_ov.sel.y + g_ov.sel.h + 8;
    int need_sb = is_draw_tool(g_ov.tool);
    int sb_h = 34;
    int total_below = tb_h + (need_sb ? (sb_h + 4) : 0);
    if (ty + total_below > sh - 6) {
        ty = g_ov.sel.y - tb_h - 8;
        if (ty < 6) ty = g_ov.sel.y + g_ov.sel.h - tb_h - 8;
        if (ty < 6) ty = 6;
    }

    g_ov.tb.x = tx; g_ov.tb.y = ty; g_ov.tb.w = total_w; g_ov.tb.h = tb_h;
    g_ov.tb.visible = true;
    int cx = tx + 6;
    for (int i = 0; i < BTN_COUNT; i++) {
        g_ov.tb.btns[i] = (TbBtn){ TB_DEFS[i].id, TB_DEFS[i].is_sep, cx, ty + 3,
                                   TB_DEFS[i].width, tb_h - 6, TB_DEFS[i].tip };
        cx += TB_DEFS[i].width;
    }

    if (need_sb) {
        int sb_w = 344, sx = tx;
        if (sx + sb_w > sw - 6) sx = sw - sb_w - 6;
        int sy = ty + tb_h + 4;
        if (sy + sb_h > sh - 6) sy = ty - sb_h - 4;
        g_ov.sb.x = sx; g_ov.sb.y = sy; g_ov.sb.w = sb_w; g_ov.sb.h = sb_h;
        g_ov.sb.visible = true;
    } else {
        g_ov.sb.visible = false;
    }
}

static void get_resize_handles(Rect s, Pt h[8]) {
    double x1 = s.x, y1 = s.y, x2 = s.x + s.w, y2 = s.y + s.h;
    double mx = (x1 + x2) * 0.5, my = (y1 + y2) * 0.5;
    h[0] = (Pt){x1, y1}; h[1] = (Pt){mx, y1}; h[2] = (Pt){x2, y1};
    h[3] = (Pt){x2, my}; h[4] = (Pt){x2, y2}; h[5] = (Pt){mx, y2};
    h[6] = (Pt){x1, y2}; h[7] = (Pt){x1, my};
}

static int hit_resize_handle(int mx, int my) {
    if (!g_ov.has_sel) return -1;
    Pt h[8]; get_resize_handles(g_ov.sel, h);
    for (int i = 0; i < 8; i++) {
        if (fabs(mx - h[i].x) <= 7.0 && fabs(my - h[i].y) <= 7.0) return i;
    }
    return -1;
}

static void close_overlay(void) {
    if (!g_app.overlay_active) return;
    g_app.overlay_active = false;
    g_ov.text_active = false;
    if (g_ov.win) {
        GdkWindow *gw = gtk_widget_get_window(g_ov.win);
        if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
        gtk_widget_destroy(g_ov.win);
        g_ov.win = NULL; g_ov.area = NULL; g_ov.fixed = NULL; g_ov.text_entry = NULL;
    }
    annot_item_free(&g_ov.draft);
    g_ov.has_draft = false;
    annot_clear(&g_ov.annots);
    if (g_ov.bg) { cairo_surface_destroy(g_ov.bg); g_ov.bg = NULL; }
}

void overlay_cancel(void) { close_overlay(); }

static gboolean delayed_longshot_cb(gpointer d) { Rect r = *(Rect *)d; free(d); longshot_start(r); return G_SOURCE_REMOVE; }
static gboolean delayed_recorder_cb(gpointer d) { Rect r = *(Rect *)d; free(d); recorder_start(r); return G_SOURCE_REMOVE; }
static gboolean delayed_live_pin_cb(gpointer d) { Rect r = *(Rect *)d; free(d); pin_create_live_region(r); return G_SOURCE_REMOVE; }

static void finish_export(CopyMode mode) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    cairo_surface_t *baked = annot_bake_ex(g_ov.bg, g_ov.sel, &g_ov.annots, g_ov.beautify);
    bool up = g_ov.upscale_2x;
    close_overlay();
    if (baked) {
        clipboard_export_surface(baked, mode, up, NULL, 0);
        cairo_surface_destroy(baked);
    }
}

static void finish_quick_save(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    g_last_sel = g_ov.sel;
    cairo_surface_t *baked = annot_bake_ex(g_ov.bg, g_ov.sel, &g_ov.annots, g_ov.beautify);
    bool up = g_ov.upscale_2x;
    close_overlay();
    if (!baked) return;
    cairo_surface_t *out = up ? surface_upscale_2x_crisp(baked) : surface_clone_preserve(baked);
    int dpi = up ? 192 : 96;
    cairo_surface_destroy(baked);
    if (!out) return;
    config_ensure_dirs(&g_app.cfg);
    char path[PATH_MAX];
    make_screenshot_path(path, sizeof(path), g_app.cfg.save_dir, "Sholuna", "png");
    if (png_save_surface(out, path, g_app.cfg.png_level, dpi)) {
        history_add(path, cairo_image_surface_get_width(out),
                    cairo_image_surface_get_height(out), 0);
        sholuna_notify("Sholuna 快速保存", path);
    }
    cairo_surface_destroy(out);
}

static void finish_save_dialog(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    cairo_surface_t *baked = annot_bake_ex(g_ov.bg, g_ov.sel, &g_ov.annots, g_ov.beautify);
    bool up = g_ov.upscale_2x;
    close_overlay();
    if (!baked) return;
    cairo_surface_t *out = up ? surface_upscale_2x_crisp(baked) : surface_clone_preserve(baked);
    int dpi = up ? 192 : 96;
    cairo_surface_destroy(baked);
    if (!out) return;

    config_ensure_dirs(&g_app.cfg);
    char def_path[PATH_MAX];
    make_screenshot_path(def_path, sizeof(def_path), g_app.cfg.save_dir, "Sholuna", "png");
    char *slash = strrchr(def_path, '/');

    GtkWidget *dlg = gtk_file_chooser_dialog_new(
        "保存无损 PNG 截图", NULL, GTK_FILE_CHOOSER_ACTION_SAVE,
        "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), g_app.cfg.save_dir);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), slash ? slash + 1 : "Sholuna.png");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *chosen = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (chosen && png_save_surface(out, chosen, g_app.cfg.png_level, dpi)) {
            history_add(chosen, cairo_image_surface_get_width(out),
                        cairo_image_surface_get_height(out), 0);
            clipboard_copy_file(chosen);
            sholuna_notify("Sholuna 已保存", chosen);
        }
        g_free(chosen);
    }
    gtk_widget_destroy(dlg);
    cairo_surface_destroy(out);
}

static void finish_pin(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    Rect r = g_ov.sel;
    cairo_surface_t *baked = annot_bake_ex(g_ov.bg, r, &g_ov.annots, false);
    bool up = g_ov.upscale_2x;
    close_overlay();
    if (!baked) return;
    if (up) {
        cairo_surface_t *hi = surface_upscale_2x_crisp(baked);
        cairo_surface_destroy(baked);
        baked = hi;
    }
    if (baked) {
        pin_create_from_surface(baked, r.x, r.y, NULL);
        cairo_surface_destroy(baked);
    }
}

static void finish_live_pin(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 24 || g_ov.sel.h < 24) return;
    Rect *rp = malloc(sizeof(Rect)); *rp = g_ov.sel;
    close_overlay();
    g_timeout_add(90, delayed_live_pin_cb, rp);
}

static void finish_ocr(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    cairo_surface_t *baked = annot_bake(g_ov.bg, g_ov.sel, &g_ov.annots);
    close_overlay();
    if (baked) { ocr_run_on_surface(baked); cairo_surface_destroy(baked); }
}

static void finish_translate(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) return;
    Rect r = g_ov.sel;
    cairo_surface_t *baked = annot_bake(g_ov.bg, r, &g_ov.annots);
    close_overlay();
    if (baked) { translate_run_on_surface(baked, r.x, r.y); cairo_surface_destroy(baked); }
}

static void finish_qr_action(void) {
    run_qr_check();
    if (g_ov.qr_found) {
        clipboard_copy_text(g_ov.qr_text);
        sholuna_notify("Sholuna 二维码已复制", g_ov.qr_text);
        gtk_widget_queue_draw(g_ov.area);
    } else {
        sholuna_notify("Sholuna 二维码", "当前选区内未检测到二维码");
    }
}

static void finish_longshot(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 40 || g_ov.sel.h < 80) {
        sholuna_notify("Sholuna 长截图", "选区太小，请框选需要滚动的内容区域");
        return;
    }
    Rect *rp = malloc(sizeof(Rect)); *rp = g_ov.sel;
    close_overlay();
    g_timeout_add(90, delayed_longshot_cb, rp);
}

static void finish_recorder(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 16 || g_ov.sel.h < 16) {
        sholuna_notify("Sholuna 录屏", "选区太小，请至少框选 16×16 区域");
        return;
    }
    Rect *rp = malloc(sizeof(Rect)); *rp = g_ov.sel;
    close_overlay();
    g_timeout_add(90, delayed_recorder_cb, rp);
}

static void draw_tb_icon(cairo_t *cr, ToolbarBtnId id, double cx, double cy, bool active) {
    cairo_save(cr);
    if (active) cairo_set_source_rgb(cr, 0.13, 0.65, 0.95);
    else if (id == BTN_DONE) cairo_set_source_rgb(cr, 0.22, 0.85, 0.45);
    else if (id == BTN_CANCEL) cairo_set_source_rgb(cr, 0.95, 0.36, 0.36);
    else if (id == BTN_COPY_FILE) cairo_set_source_rgb(cr, 0.30, 0.88, 0.62);
    else cairo_set_source_rgba(cr, 0.94, 0.95, 0.97, 0.95);

    cairo_set_line_width(cr, 1.6);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);

    switch (id) {
        case BTN_SELECT:
            cairo_move_to(cr, cx - 4, cy - 6);
            cairo_line_to(cr, cx - 4, cy + 5);
            cairo_line_to(cr, cx - 1, cy + 2);
            cairo_line_to(cr, cx + 1.5, cy + 6.5);
            cairo_line_to(cr, cx + 3.5, cy + 5.5);
            cairo_line_to(cr, cx + 1, cy + 1);
            cairo_line_to(cr, cx + 5, cy + 1);
            cairo_close_path(cr);
            cairo_stroke(cr);
            break;
        case BTN_RECT: cairo_rectangle(cr, cx - 6, cy - 5, 12, 10); cairo_stroke(cr); break;
        case BTN_ELLIPSE:
            cairo_save(cr); cairo_translate(cr, cx, cy); cairo_scale(cr, 6.5, 5);
            cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI); cairo_restore(cr); cairo_stroke(cr); break;
        case BTN_LINE: cairo_move_to(cr, cx - 6, cy + 5); cairo_line_to(cr, cx + 6, cy - 5); cairo_stroke(cr); break;
        case BTN_ARROW:
            cairo_move_to(cr, cx - 6, cy + 5); cairo_line_to(cr, cx + 5, cy - 5); cairo_stroke(cr);
            cairo_move_to(cr, cx, cy - 5); cairo_line_to(cr, cx + 5, cy - 5); cairo_line_to(cr, cx + 5, cy); cairo_stroke(cr); break;
        case BTN_PEN:
            cairo_move_to(cr, cx - 5, cy + 5); cairo_curve_to(cr, cx - 2, cy - 5, cx + 2, cy + 5, cx + 5, cy - 4); cairo_stroke(cr); break;
        case BTN_HIGHLIGHTER:
            cairo_set_line_width(cr, 4); cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
            cairo_move_to(cr, cx - 5, cy + 3); cairo_line_to(cr, cx + 5, cy - 3); cairo_stroke(cr);
            cairo_set_line_width(cr, 1.2); cairo_move_to(cr, cx - 6, cy + 6); cairo_line_to(cr, cx + 6, cy + 6); cairo_stroke(cr); break;
        case BTN_TEXT:
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 13.5); cairo_move_to(cr, cx - 4, cy + 5); cairo_show_text(cr, "T"); break;
        case BTN_MOSAIC:
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) if ((r + c) % 2 == 0) {
                cairo_rectangle(cr, cx - 5.2 + c * 3.5, cy - 5.2 + r * 3.5, 3.5, 3.5); cairo_fill(cr);
            }
            cairo_rectangle(cr, cx - 5.2, cy - 5.2, 10.5, 10.5); cairo_set_line_width(cr, 1); cairo_stroke(cr); break;
        case BTN_BLUR:
            cairo_arc(cr, cx, cy, 5.8, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_set_source_rgba(cr, 0.94, 0.95, 0.97, 0.5);
            cairo_arc(cr, cx, cy, 3.2, 0, 2 * M_PI); cairo_fill(cr); break;
        case BTN_SPOTLIGHT:
            cairo_arc(cr, cx, cy, 6.2, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_set_source_rgba(cr, 0.98, 0.85, 0.25, active ? 0.95 : 0.75);
            cairo_arc(cr, cx, cy, 2.8, 0, 2 * M_PI); cairo_fill(cr); break;
        case BTN_MAGNIFIER:
            cairo_arc(cr, cx - 1.5, cy - 1.5, 4.5, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_move_to(cr, cx + 2, cy + 2); cairo_line_to(cr, cx + 6, cy + 6); cairo_stroke(cr); break;
        case BTN_NUMBER:
            cairo_arc(cr, cx, cy, 6.2, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 9); cairo_move_to(cr, cx - 2.6, cy + 3.2); cairo_show_text(cr, "1"); break;
        case BTN_ERASER:
            cairo_move_to(cr, cx - 5, cy + 2.5); cairo_line_to(cr, cx - 1, cy - 5);
            cairo_line_to(cr, cx + 5, cy - 1.5); cairo_line_to(cr, cx + 1, cy + 5);
            cairo_close_path(cr); cairo_stroke(cr);
            cairo_move_to(cr, cx - 5, cy + 5); cairo_line_to(cr, cx + 5, cy + 5); cairo_stroke(cr); break;
        case BTN_UNDO:
            cairo_arc(cr, cx + 1, cy + 1, 5, -M_PI * 0.85, M_PI * 0.45); cairo_stroke(cr);
            cairo_move_to(cr, cx - 4, cy - 5); cairo_line_to(cr, cx - 4, cy - 1.5); cairo_line_to(cr, cx - 0.5, cy - 1.5); cairo_stroke(cr); break;
        case BTN_REDO:
            cairo_arc_negative(cr, cx - 1, cy + 1, 5, -M_PI * 0.15, M_PI * 0.55); cairo_stroke(cr);
            cairo_move_to(cr, cx + 4, cy - 5); cairo_line_to(cr, cx + 4, cy - 1.5); cairo_line_to(cr, cx + 0.5, cy - 1.5); cairo_stroke(cr); break;
        case BTN_LONG:
            cairo_rectangle(cr, cx - 5, cy - 6.5, 10, 13); cairo_stroke(cr);
            cairo_move_to(cr, cx, cy - 3.5); cairo_line_to(cr, cx, cy + 3.5);
            cairo_move_to(cr, cx - 2.2, cy + 1.2); cairo_line_to(cr, cx, cy + 3.5); cairo_line_to(cr, cx + 2.2, cy + 1.2); cairo_stroke(cr); break;
        case BTN_RECORD:
            cairo_arc(cr, cx, cy, 6, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_set_source_rgb(cr, 0.95, 0.25, 0.25); cairo_arc(cr, cx, cy, 3, 0, 2 * M_PI); cairo_fill(cr); break;
        case BTN_OCR:
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 8.8); cairo_move_to(cr, cx - 9.5, cy + 3); cairo_show_text(cr, "OCR"); break;
        case BTN_TRANSLATE:
            cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 11); cairo_move_to(cr, cx - 5.5, cy + 4); cairo_show_text(cr, "译"); break;
        case BTN_QR:
            cairo_rectangle(cr, cx - 5.5, cy - 5.5, 4, 4); cairo_stroke(cr);
            cairo_rectangle(cr, cx + 1.5, cy - 5.5, 4, 4); cairo_stroke(cr);
            cairo_rectangle(cr, cx - 5.5, cy + 1.5, 4, 4); cairo_stroke(cr);
            cairo_rectangle(cr, cx + 2, cy + 2, 3, 3); cairo_fill(cr); break;
        case BTN_BEAUTIFY:
            round_rect_path(cr, cx - 5.5, cy - 5.5, 11, 11, 3.5); cairo_stroke(cr);
            cairo_arc(cr, cx + 3, cy - 3, 1.5, 0, 2 * M_PI); cairo_fill(cr); break;
        case BTN_2X:
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 9.5); cairo_move_to(cr, cx - 6, cy + 3.5); cairo_show_text(cr, "2×"); break;
        case BTN_PIN:
            cairo_move_to(cr, cx, cy + 6.5); cairo_line_to(cr, cx, cy + 1);
            cairo_move_to(cr, cx - 4.5, cy + 1); cairo_line_to(cr, cx + 4.5, cy + 1);
            cairo_line_to(cr, cx + 2.5, cy - 5); cairo_line_to(cr, cx - 2.5, cy - 5);
            cairo_close_path(cr); cairo_stroke(cr); break;
        case BTN_SAVE:
            cairo_move_to(cr, cx, cy - 5.5); cairo_line_to(cr, cx, cy + 2.5);
            cairo_move_to(cr, cx - 3.5, cy - 1); cairo_line_to(cr, cx, cy + 2.5); cairo_line_to(cr, cx + 3.5, cy - 1);
            cairo_move_to(cr, cx - 5.5, cy + 5.5); cairo_line_to(cr, cx + 5.5, cy + 5.5); cairo_stroke(cr); break;
        case BTN_COPY_FILE:
            cairo_rectangle(cr, cx - 8, cy - 6, 9, 12); cairo_stroke(cr);
            cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 7.5); cairo_move_to(cr, cx + 2.5, cy + 3); cairo_show_text(cr, "文"); break;
        case BTN_COPY_IMG:
            cairo_rectangle(cr, cx - 6, cy - 5, 12, 10); cairo_stroke(cr);
            cairo_move_to(cr, cx - 4.5, cy + 3); cairo_line_to(cr, cx - 1, cy - 1);
            cairo_line_to(cr, cx + 2, cy + 1.5); cairo_line_to(cr, cx + 4.5, cy - 2); cairo_stroke(cr); break;
        case BTN_DONE:
            cairo_set_line_width(cr, 2.2); cairo_move_to(cr, cx - 5.5, cy + 0.5);
            cairo_line_to(cr, cx - 1.5, cy + 4.5); cairo_line_to(cr, cx + 6, cy - 4); cairo_stroke(cr); break;
        case BTN_CANCEL:
            cairo_set_line_width(cr, 2.0); cairo_move_to(cr, cx - 4.5, cy - 4.5); cairo_line_to(cr, cx + 4.5, cy + 4.5);
            cairo_move_to(cr, cx + 4.5, cy - 4.5); cairo_line_to(cr, cx - 4.5, cy + 4.5); cairo_stroke(cr); break;
        default: break;
    }
    cairo_restore(cr);
}

static void draw_magnifier(cairo_t *cr) {
    if (g_ov.mag_hidden && g_ov.mode != OVERLAY_COLOR) return;
    if (!g_app.cfg.show_magnifier && g_ov.mode != OVERLAY_COLOR) return;
    if (g_ov.has_sel && g_ov.drag == DRAG_NONE && g_ov.mode != OVERLAY_COLOR) return;
    if (g_ov.drag == DRAG_ANNOT || g_ov.drag == DRAG_MOVE_ANNOT) return;

    int grid = 11, zoom = 12, box = grid * zoom, info_h = 46, pad = 18;
    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    int lx = g_ov.mx + pad, ly = g_ov.my + pad;
    if (lx + box + 8 > sw) lx = g_ov.mx - box - pad;
    if (ly + box + info_h + 8 > sh) ly = g_ov.my - box - info_h - pad;
    if (lx < 4) lx = 4;
    if (ly < 4) ly = 4;

    cairo_save(cr);
    round_rect_path(cr, lx - 2, ly - 2, box + 4, box + info_h + 4, 6);
    cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.25); cairo_set_line_width(cr, 1); cairo_stroke(cr);

    cairo_save(cr);
    cairo_rectangle(cr, lx, ly, box, box); cairo_clip(cr);
    cairo_translate(cr, lx, ly); cairo_scale(cr, zoom, zoom);
    cairo_set_source_surface(cr, g_ov.bg, -(g_ov.mx - grid / 2), -(g_ov.my - grid / 2));
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);

    int cpos = grid / 2;
    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.9);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, lx + cpos * zoom, ly + cpos * zoom, zoom, zoom);
    cairo_stroke(cr);

    int r, g, b; get_pixel_rgb(g_ov.bg, g_ov.mx, g_ov.my, &r, &g, &b);
    char cstr[64], posstr[64];
    format_color(r, g, b, g_ov.color_fmt, cstr, sizeof(cstr));
    if (g_ov.has_sel) snprintf(posstr, sizeof(posstr), "%d×%d  (%d,%d)", g_ov.sel.w, g_ov.sel.h, g_ov.mx, g_ov.my);
    else snprintf(posstr, sizeof(posstr), "X:%d Y:%d", g_ov.mx, g_ov.my);

    cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0);
    round_rect_path(cr, lx + 6, ly + box + 7, 14, 14, 3);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.5); cairo_set_line_width(cr, 0.8); cairo_stroke(cr);

    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string("Noto Sans Mono CJK SC 9");
    pango_layout_set_font_description(layout, fd);
    cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
    pango_layout_set_text(layout, cstr, -1); cairo_move_to(cr, lx + 25, ly + box + 6); pango_cairo_show_layout(cr, layout);
    cairo_set_source_rgba(cr, 0.72, 0.76, 0.82, 0.95);
    pango_layout_set_text(layout, posstr, -1); cairo_move_to(cr, lx + 6, ly + box + 24); pango_cairo_show_layout(cr, layout);
    pango_font_description_free(fd); g_object_unref(layout);
    cairo_restore(cr);
}

static void draw_qr_banner(cairo_t *cr) {
    if (!g_ov.qr_found || !g_ov.has_sel) return;
    char short_txt[72];
    snprintf(short_txt, sizeof(short_txt), "QR: %.56s%s", g_ov.qr_text,
             strlen(g_ov.qr_text) > 56 ? "…" : "");

    PangoLayout *lo = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 9");
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_text(lo, short_txt, -1);
    int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);

    int copy_w = 54, open_w = g_ov.qr_is_url ? 54 : 0;
    int bw = tw + 24 + copy_w + (open_w ? open_w + 6 : 0);
    int bh = 28;
    int bx = g_ov.sel.x;
    if (bx + bw > g_ov.screen_bounds.w - 6) bx = g_ov.screen_bounds.w - bw - 6;
    if (bx < 6) bx = 6;
    int by = g_ov.sel.y - bh - 34;
    if (by < 6) by = g_ov.sel.y + 8;

    g_ov.qr_bx = bx; g_ov.qr_by = by; g_ov.qr_bw = bw; g_ov.qr_bh = bh;
    round_rect_path(cr, bx, by, bw, bh, 6);
    cairo_set_source_rgba(cr, 0.08, 0.22, 0.16, 0.94);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.22, 0.85, 0.55, 0.85);
    cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    cairo_set_source_rgb(cr, 0.92, 0.99, 0.95);
    cairo_move_to(cr, bx + 8, by + (bh - th) / 2);
    pango_cairo_show_layout(cr, lo);

    g_ov.qr_copy_x = bx + tw + 16; g_ov.qr_copy_w = copy_w;
    round_rect_path(cr, g_ov.qr_copy_x, by + 4, copy_w, bh - 8, 4);
    cairo_set_source_rgba(cr, 0.18, 0.78, 0.45, 0.9); cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    pango_layout_set_text(lo, "复制", -1);
    int ctw = 0, cth = 0; pango_layout_get_pixel_size(lo, &ctw, &cth);
    cairo_move_to(cr, g_ov.qr_copy_x + (copy_w - ctw) / 2, by + (bh - cth) / 2);
    pango_cairo_show_layout(cr, lo);

    if (open_w) {
        g_ov.qr_open_x = g_ov.qr_copy_x + copy_w + 6; g_ov.qr_open_w = open_w;
        round_rect_path(cr, g_ov.qr_open_x, by + 4, open_w, bh - 8, 4);
        cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.9); cairo_fill(cr);
        cairo_set_source_rgb(cr, 1, 1, 1);
        pango_layout_set_text(lo, "打开", -1);
        pango_layout_get_pixel_size(lo, &ctw, &cth);
        cairo_move_to(cr, g_ov.qr_open_x + (open_w - ctw) / 2, by + (bh - cth) / 2);
        pango_cairo_show_layout(cr, lo);
    } else {
        g_ov.qr_open_w = 0;
    }

    pango_font_description_free(fd);
    g_object_unref(lo);
}

static void draw_toolbar_and_subbar(cairo_t *cr) {
    if (g_ov.hide_toolbar) { g_ov.tb.visible = false; g_ov.sb.visible = false; return; }
    layout_toolbar();
    if (!g_ov.tb.visible) return;
    cairo_save(cr);
    round_rect_path(cr, g_ov.tb.x, g_ov.tb.y + 2, g_ov.tb.w, g_ov.tb.h, 8);
    cairo_set_source_rgba(cr, 0, 0, 0, 0.35); cairo_fill(cr);
    round_rect_path(cr, g_ov.tb.x, g_ov.tb.y, g_ov.tb.w, g_ov.tb.h, 8);
    cairo_set_source_rgba(cr, 0.11, 0.12, 0.16, 0.95); cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.16); cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    for (int i = 0; i < BTN_COUNT; i++) {
        TbBtn *b = &g_ov.tb.btns[i];
        if (b->is_sep) {
            cairo_set_source_rgba(cr, 1, 1, 1, 0.16); cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, b->x + b->w * 0.5, b->y + 6);
            cairo_line_to(cr, b->x + b->w * 0.5, b->y + b->h - 6); cairo_stroke(cr);
            continue;
        }
        bool active = false;
        if (b->id == BTN_SELECT && g_ov.tool == TOOL_SELECT) active = true;
        else if (b->id == BTN_RECT && g_ov.tool == TOOL_RECT) active = true;
        else if (b->id == BTN_ELLIPSE && g_ov.tool == TOOL_ELLIPSE) active = true;
        else if (b->id == BTN_LINE && g_ov.tool == TOOL_LINE) active = true;
        else if (b->id == BTN_ARROW && g_ov.tool == TOOL_ARROW) active = true;
        else if (b->id == BTN_PEN && g_ov.tool == TOOL_PEN) active = true;
        else if (b->id == BTN_HIGHLIGHTER && g_ov.tool == TOOL_HIGHLIGHTER) active = true;
        else if (b->id == BTN_TEXT && g_ov.tool == TOOL_TEXT) active = true;
        else if (b->id == BTN_MOSAIC && g_ov.tool == TOOL_MOSAIC) active = true;
        else if (b->id == BTN_BLUR && g_ov.tool == TOOL_BLUR) active = true;
        else if (b->id == BTN_SPOTLIGHT && g_ov.tool == TOOL_SPOTLIGHT) active = true;
        else if (b->id == BTN_MAGNIFIER && g_ov.tool == TOOL_MAGNIFIER) active = true;
        else if (b->id == BTN_NUMBER && g_ov.tool == TOOL_NUMBER) active = true;
        else if (b->id == BTN_ERASER && g_ov.tool == TOOL_ERASER) active = true;
        else if (b->id == BTN_BEAUTIFY && g_ov.beautify) active = true;
        else if (b->id == BTN_2X && g_ov.upscale_2x) active = true;

        if (active) {
            round_rect_path(cr, b->x + 1, b->y + 1, b->w - 2, b->h - 2, 5);
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.25); cairo_fill(cr);
        } else if (i == g_ov.tb.hover_idx) {
            round_rect_path(cr, b->x + 1, b->y + 1, b->w - 2, b->h - 2, 5);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.12); cairo_fill(cr);
        }
        draw_tb_icon(cr, b->id, b->x + b->w * 0.5, b->y + b->h * 0.5, active);
    }

    if (g_ov.tb.hover_idx >= 0 && g_ov.tb.hover_idx < BTN_COUNT) {
        TbBtn *hb = &g_ov.tb.btns[g_ov.tb.hover_idx];
        if (hb->tooltip) {
            PangoLayout *lo = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 9");
            pango_layout_set_font_description(lo, fd);
            pango_layout_set_text(lo, hb->tooltip, -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            int px = hb->x + hb->w / 2 - (tw + 12) / 2;
            if (px < 4) px = 4;
            if (px + tw + 12 > g_ov.screen_bounds.w - 4) px = g_ov.screen_bounds.w - tw - 16;
            int py = g_ov.tb.y - th - 12;
            if (py < 4) py = g_ov.tb.y + g_ov.tb.h + 6;
            round_rect_path(cr, px, py, tw + 12, th + 6, 4);
            cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.95); cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.95, 0.97, 1.0);
            cairo_move_to(cr, px + 6, py + 3); pango_cairo_show_layout(cr, lo);
            pango_font_description_free(fd); g_object_unref(lo);
        }
    }

    if (g_ov.sb.visible) {
        round_rect_path(cr, g_ov.sb.x, g_ov.sb.y, g_ov.sb.w, g_ov.sb.h, 7);
        cairo_set_source_rgba(cr, 0.11, 0.12, 0.16, 0.94); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.15); cairo_set_line_width(cr, 1); cairo_stroke(cr);

        int dx = g_ov.sb.x + 18, cy = g_ov.sb.y + g_ov.sb.h / 2;
        for (int i = 0; i < 3; i++) {
            double rad = 3.0 + i * 2.2;
            bool sel = fabs(g_ov.thickness - THICKNESS_LEVELS[i]) < 0.8;
            if (sel) {
                cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.35);
                cairo_arc(cr, dx + i * 22, cy, 9.5, 0, 2 * M_PI); cairo_fill(cr);
            }
            cairo_set_source_rgba(cr, 0.92, 0.94, 0.97, sel ? 1.0 : 0.65);
            cairo_arc(cr, dx + i * 22, cy, rad, 0, 2 * M_PI); cairo_fill(cr);
        }
        int sx = g_ov.sb.x + 76;
        cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
        cairo_move_to(cr, sx, g_ov.sb.y + 8); cairo_line_to(cr, sx, g_ov.sb.y + g_ov.sb.h - 8); cairo_stroke(cr);

        int px0 = sx + 14;
        for (int i = 0; i < 9; i++) {
            int cx = px0 + i * 24;
            bool sel = (fabs(g_ov.cur_color.r - PALETTE[i].r) < 0.02 &&
                        fabs(g_ov.cur_color.g - PALETTE[i].g) < 0.02 &&
                        fabs(g_ov.cur_color.b - PALETTE[i].b) < 0.02);
            cairo_set_source_rgba(cr, PALETTE[i].r, PALETTE[i].g, PALETTE[i].b, 1.0);
            cairo_arc(cr, cx, cy, sel ? 8.0 : 6.5, 0, 2 * M_PI); cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, sel ? 0.13 : 1.0, sel ? 0.65 : 1.0, sel ? 0.95 : 1.0, sel ? 1.0 : 0.45);
            cairo_set_line_width(cr, sel ? 2.0 : 1.0); cairo_stroke(cr);
        }
        if (g_ov.tool == TOOL_RECT || g_ov.tool == TOOL_ELLIPSE ||
            g_ov.tool == TOOL_SPOTLIGHT || g_ov.tool == TOOL_MAGNIFIER) {
            int fx = g_ov.sb.x + g_ov.sb.w - 30;
            round_rect_path(cr, fx, cy - 10, 20, 20, 4);
            cairo_set_source_rgba(cr, g_ov.filled ? 0.13 : 1.0, g_ov.filled ? 0.65 : 1.0,
                                  g_ov.filled ? 0.95 : 1.0, g_ov.filled ? 0.85 : 0.18);
            cairo_fill(cr);
            if (g_ov.tool == TOOL_SPOTLIGHT || g_ov.tool == TOOL_MAGNIFIER) {
                cairo_set_source_rgb(cr, 1, 1, 1);
                if (g_ov.filled) { cairo_rectangle(cr, fx + 5, cy - 5, 10, 10); }
                else { cairo_arc(cr, fx + 10, cy, 5, 0, 2 * M_PI); }
                cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
            } else {
                cairo_rectangle(cr, fx + 5, cy - 5, 10, 10);
                cairo_set_source_rgb(cr, 1, 1, 1);
                if (g_ov.filled) cairo_fill(cr);
                else { cairo_set_line_width(cr, 1.4); cairo_stroke(cr); }
            }
        }
    }
    cairo_restore(cr);
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)w; (void)data;
    if (!g_ov.bg) return FALSE;
    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;

    cairo_set_source_surface(cr, g_ov.bg, 0, 0);
    cairo_paint(cr);

    Rect active = g_ov.has_sel ? g_ov.sel : g_ov.hover_win;
    bool has_box = (active.w >= 2 && active.h >= 2 && g_ov.mode != OVERLAY_COLOR);
    if (has_box) {
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.45);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_rectangle(cr, 0, 0, sw, sh);
        cairo_rectangle(cr, active.x, active.y, active.w, active.h);
        cairo_fill(cr);
        cairo_restore(cr);
    } else if (g_ov.mode != OVERLAY_COLOR) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0.25);
        cairo_rectangle(cr, 0, 0, sw, sh);
        cairo_fill(cr);
    }

    if (g_ov.has_sel) {
        cairo_save(cr);
        cairo_rectangle(cr, g_ov.sel.x, g_ov.sel.y, g_ov.sel.w, g_ov.sel.h);
        cairo_clip(cr);
        annot_render_all(cr, g_ov.bg, &g_ov.annots, 0, 0);
        if (g_ov.has_draft) annot_render_item(cr, g_ov.bg, &g_ov.draft, 0, 0);
        cairo_restore(cr);
    }

    if (has_box) {
        cairo_set_source_rgb(cr, 0.13, 0.65, 0.95);
        cairo_set_line_width(cr, g_ov.has_sel ? 2.0 : 2.5);
        cairo_rectangle(cr, active.x + 0.5, active.y + 0.5, active.w - 1.0, active.h - 1.0);
        cairo_stroke(cr);

        if (g_ov.has_sel) {
            Pt h[8]; get_resize_handles(g_ov.sel, h);
            for (int i = 0; i < 8; i++) {
                cairo_arc(cr, h[i].x, h[i].y, 4.0, 0, 2 * M_PI);
                cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
                cairo_set_source_rgb(cr, 0.13, 0.65, 0.95); cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
            }
        }

        char dim[96];
        snprintf(dim, sizeof(dim), "%d × %d%s%s", active.w, active.h,
                 g_ov.beautify ? " · 美化" : "",
                 g_ov.upscale_2x ? " · 2×" : "");
        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Noto Sans Mono CJK SC 9");
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, dim, -1);
        int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
        int px = active.x, py = active.y - th - 10;
        if (py < 4) py = active.y + 6;
        round_rect_path(cr, px, py, tw + 12, th + 6, 4);
        cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.88); cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
        cairo_move_to(cr, px + 6, py + 3); pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd); g_object_unref(lo);
    }

    /* Top center hint & snapshot history stepping indicator */
    if (!g_ov.has_sel) {
        int sn = snapshot_count();
        char hint[256];
        if (g_ov.mode == OVERLAY_LONG) snprintf(hint, sizeof(hint), "长截图：框选滚动区域");
        else if (g_ov.mode == OVERLAY_RECORD) snprintf(hint, sizeof(hint), "录屏：框选录制区域 (GIF/MP4/WebP)");
        else if (g_ov.mode == OVERLAY_OCR) snprintf(hint, sizeof(hint), "OCR 识字：框选包含文字的区域");
        else if (g_ov.mode == OVERLAY_TRANSLATE) snprintf(hint, sizeof(hint), "AI 翻译：框选需要翻译的区域");
        else if (g_ov.mode == OVERLAY_PIN_LIVE) snprintf(hint, sizeof(hint), "动态窗口贴图：框选需要实时镜像的区域");
        else if (g_ov.mode == OVERLAY_SNIP_COPY) snprintf(hint, sizeof(hint), "截屏并直接复制：框选区域或单击窗口后立即复制");
        else if (g_ov.mode == OVERLAY_COLOR) snprintf(hint, sizeof(hint), "取色器：点击/按 C 复制色值 · Shift 切换 HEX/RGB/HSL");
        else if (sn > 1) snprintf(hint, sizeof(hint), "拖动框选/单击窗口 · R 上次区域 · , / . 历史快照 (%d/%d) · Esc 取消", g_ov.snap_idx + 1, sn);
        else snprintf(hint, sizeof(hint), "拖动框选/单击窗口 · R 上次区域 · WASD 微调 · C 取色 · Alt 放大镜 · Esc 取消");

        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 10");
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, hint, -1);
        int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
        int px = (sw - tw - 24) / 2;
        round_rect_path(cr, px, 14, tw + 24, th + 10, 16);
        cairo_set_source_rgba(cr, 0.08, 0.09, 0.12, 0.88); cairo_fill(cr);
        cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
        cairo_move_to(cr, px + 12, 19); pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd); g_object_unref(lo);
    }

    draw_qr_banner(cr);
    draw_toolbar_and_subbar(cr);
    draw_magnifier(cr);
    return TRUE;
}

static bool handle_qr_banner_click(int mx, int my) {
    if (!g_ov.qr_found || !g_ov.has_sel) return false;
    if (my < g_ov.qr_by || my > g_ov.qr_by + g_ov.qr_bh) return false;
    if (mx >= g_ov.qr_copy_x && mx <= g_ov.qr_copy_x + g_ov.qr_copy_w) {
        clipboard_copy_text(g_ov.qr_text);
        sholuna_notify("Sholuna 二维码已复制", g_ov.qr_text);
        return true;
    }
    if (g_ov.qr_open_w > 0 && mx >= g_ov.qr_open_x && mx <= g_ov.qr_open_x + g_ov.qr_open_w) {
        char *argv[] = {"xdg-open", g_ov.qr_text, NULL};
        g_spawn_async(NULL, argv, NULL, G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL);
        close_overlay();
        return true;
    }
    return false;
}

static bool handle_toolbar_click(int mx, int my) {
    if (!g_ov.tb.visible) return false;
    if (mx >= g_ov.tb.x && mx <= g_ov.tb.x + g_ov.tb.w &&
        my >= g_ov.tb.y && my <= g_ov.tb.y + g_ov.tb.h) {
        for (int i = 0; i < BTN_COUNT; i++) {
            TbBtn *b = &g_ov.tb.btns[i];
            if (b->is_sep) continue;
            if (mx >= b->x && mx <= b->x + b->w && my >= b->y && my <= b->y + b->h) {
                commit_text_entry();
                switch (b->id) {
                    case BTN_SELECT:      g_ov.tool = (g_ov.tool == TOOL_SELECT) ? TOOL_NONE : TOOL_SELECT; break;
                    case BTN_RECT:        g_ov.tool = (g_ov.tool == TOOL_RECT) ? TOOL_NONE : TOOL_RECT; break;
                    case BTN_ELLIPSE:     g_ov.tool = (g_ov.tool == TOOL_ELLIPSE) ? TOOL_NONE : TOOL_ELLIPSE; break;
                    case BTN_LINE:        g_ov.tool = (g_ov.tool == TOOL_LINE) ? TOOL_NONE : TOOL_LINE; break;
                    case BTN_ARROW:       g_ov.tool = (g_ov.tool == TOOL_ARROW) ? TOOL_NONE : TOOL_ARROW; break;
                    case BTN_PEN:         g_ov.tool = (g_ov.tool == TOOL_PEN) ? TOOL_NONE : TOOL_PEN; break;
                    case BTN_HIGHLIGHTER: g_ov.tool = (g_ov.tool == TOOL_HIGHLIGHTER) ? TOOL_NONE : TOOL_HIGHLIGHTER; break;
                    case BTN_TEXT:        g_ov.tool = (g_ov.tool == TOOL_TEXT) ? TOOL_NONE : TOOL_TEXT; break;
                    case BTN_MOSAIC:      g_ov.tool = (g_ov.tool == TOOL_MOSAIC) ? TOOL_NONE : TOOL_MOSAIC; break;
                    case BTN_BLUR:        g_ov.tool = (g_ov.tool == TOOL_BLUR) ? TOOL_NONE : TOOL_BLUR; break;
                    case BTN_SPOTLIGHT:   g_ov.tool = (g_ov.tool == TOOL_SPOTLIGHT) ? TOOL_NONE : TOOL_SPOTLIGHT; break;
                    case BTN_MAGNIFIER:   g_ov.tool = (g_ov.tool == TOOL_MAGNIFIER) ? TOOL_NONE : TOOL_MAGNIFIER; break;
                    case BTN_NUMBER:      g_ov.tool = (g_ov.tool == TOOL_NUMBER) ? TOOL_NONE : TOOL_NUMBER; break;
                    case BTN_ERASER:      g_ov.tool = (g_ov.tool == TOOL_ERASER) ? TOOL_NONE : TOOL_ERASER; break;
                    case BTN_UNDO:        annot_undo(&g_ov.annots); break;
                    case BTN_REDO:        annot_redo(&g_ov.annots); break;
                    case BTN_LONG:        finish_longshot(); return true;
                    case BTN_RECORD:      finish_recorder(); return true;
                    case BTN_OCR:         finish_ocr(); return true;
                    case BTN_TRANSLATE:   finish_translate(); return true;
                    case BTN_QR:          finish_qr_action(); return true;
                    case BTN_BEAUTIFY:    g_ov.beautify = !g_ov.beautify; break;
                    case BTN_2X:          g_ov.upscale_2x = !g_ov.upscale_2x; break;
                    case BTN_PIN:         finish_pin(); return true;
                    case BTN_SAVE:        finish_save_dialog(); return true;
                    case BTN_COPY_FILE:   finish_export(COPY_MODE_FILE); return true;
                    case BTN_COPY_IMG:    finish_export(COPY_MODE_IMAGE); return true;
                    case BTN_DONE:        finish_export(g_app.cfg.copy_mode); return true;
                    case BTN_CANCEL:      close_overlay(); return true;
                    default: break;
                }
                gtk_widget_queue_draw(g_ov.area);
                return true;
            }
        }
        return true;
    }

    if (g_ov.sb.visible && mx >= g_ov.sb.x && mx <= g_ov.sb.x + g_ov.sb.w &&
        my >= g_ov.sb.y && my <= g_ov.sb.y + g_ov.sb.h) {
        int cy = g_ov.sb.y + g_ov.sb.h / 2, dx = g_ov.sb.x + 18;
        for (int i = 0; i < 3; i++) {
            if (hypot(mx - (dx + i * 22), my - cy) <= 10.5) {
                g_ov.thickness = THICKNESS_LEVELS[i]; g_ov.font_size = 14 + i * 5;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        }
        int px0 = g_ov.sb.x + 90;
        for (int i = 0; i < 9; i++) {
            if (hypot(mx - (px0 + i * 24), my - cy) <= 10.5) {
                g_ov.cur_color = PALETTE[i]; gtk_widget_queue_draw(g_ov.area); return true;
            }
        }
        if (g_ov.tool == TOOL_RECT || g_ov.tool == TOOL_ELLIPSE ||
            g_ov.tool == TOOL_SPOTLIGHT || g_ov.tool == TOOL_MAGNIFIER) {
            int fx = g_ov.sb.x + g_ov.sb.w - 30;
            if (mx >= fx && mx <= fx + 22 && my >= cy - 12 && my <= cy + 12) {
                g_ov.filled = !g_ov.filled; gtk_widget_queue_draw(g_ov.area); return true;
            }
        }
        return true;
    }
    return false;
}

static gboolean on_button_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    int mx = (int)ev->x, my = (int)ev->y;
    g_ov.mx = mx; g_ov.my = my; g_ov.last_mx = mx; g_ov.last_my = my;

    if (ev->button == 3) {
        if (g_ov.text_active) {
            g_ov.text_active = false; gtk_widget_hide(g_ov.text_entry); gtk_widget_grab_focus(g_ov.area);
        } else if (g_ov.has_sel) {
            g_ov.has_sel = false; g_ov.tool = TOOL_NONE; g_ov.qr_found = false; annot_clear(&g_ov.annots);
        } else { close_overlay(); return TRUE; }
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }
    if (ev->button != 1) return TRUE;

    if (g_ov.mode == OVERLAY_COLOR) {
        int r, g, b; get_pixel_rgb(g_ov.bg, mx, my, &r, &g, &b);
        char cstr[64]; format_color(r, g, b, g_ov.color_fmt, cstr, sizeof(cstr));
        clipboard_copy_text(cstr); sholuna_notify("Sholuna 取色已复制", cstr);
        close_overlay(); return TRUE;
    }

    if (handle_qr_banner_click(mx, my)) return TRUE;
    if (handle_toolbar_click(mx, my)) return TRUE;

    if (ev->type == GDK_2BUTTON_PRESS && g_ov.has_sel && g_ov.tool == TOOL_NONE &&
        mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
        my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h) {
        finish_export(g_app.cfg.copy_mode);
        return TRUE;
    }

    if (g_ov.has_sel) {
        if (g_ov.tool == TOOL_SELECT) {
            int hit = annot_hit_index(&g_ov.annots, mx, my, 10.0);
            if (hit >= 0) {
                g_ov.sel_annot_idx = hit;
                g_ov.drag = DRAG_MOVE_ANNOT;
                return TRUE;
            }
            g_ov.sel_annot_idx = -1;
        }
        if (g_ov.tool == TOOL_NONE || g_ov.tool == TOOL_SELECT) {
            int rh = hit_resize_handle(mx, my);
            if (rh >= 0) {
                g_ov.drag = DRAG_RESIZE_SEL; g_ov.resize_handle = rh;
                g_ov.press_x = mx; g_ov.press_y = my; g_ov.orig_sel = g_ov.sel;
                return TRUE;
            }
            if (mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
                my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h) {
                g_ov.drag = DRAG_MOVE_SEL;
                g_ov.press_x = mx; g_ov.press_y = my; g_ov.orig_sel = g_ov.sel;
                return TRUE;
            }
        } else if (mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
                   my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h) {
            if (g_ov.tool == TOOL_TEXT) { open_text_entry(mx, my); return TRUE; }
            if (g_ov.tool == TOOL_NUMBER) {
                Annotation a = {0};
                a.type = TOOL_NUMBER; a.color = g_ov.cur_color; a.thickness = g_ov.thickness;
                a.x1 = mx; a.y1 = my; annot_push(&g_ov.annots, &a);
                gtk_widget_queue_draw(g_ov.area); return TRUE;
            }
            if (g_ov.tool == TOOL_ERASER) {
                annot_erase_at(&g_ov.annots, mx, my, 10.0);
                gtk_widget_queue_draw(g_ov.area); return TRUE;
            }
            annot_item_free(&g_ov.draft);
            memset(&g_ov.draft, 0, sizeof(g_ov.draft));
            g_ov.draft.type = g_ov.tool;
            g_ov.draft.color = g_ov.cur_color;
            g_ov.draft.thickness = g_ov.thickness;
            g_ov.draft.filled = g_ov.filled;
            g_ov.draft.x1 = mx; g_ov.draft.y1 = my;
            g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
            g_ov.draft.target_x = mx; g_ov.draft.target_y = my;
            g_ov.draft.zoom = 2.5;
            if (g_ov.tool == TOOL_PEN || g_ov.tool == TOOL_HIGHLIGHTER) annot_item_add_pt(&g_ov.draft, mx, my);
            g_ov.has_draft = true; g_ov.drag = DRAG_ANNOT;
            gtk_widget_queue_draw(g_ov.area);
            return TRUE;
        }
    }

    commit_text_entry();
    g_ov.drag = DRAG_SELECT; g_ov.press_x = mx; g_ov.press_y = my;
    g_ov.has_sel = false; g_ov.qr_found = false; g_ov.tool = TOOL_NONE;
    g_ov.sel_annot_idx = -1; annot_clear(&g_ov.annots);
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    (void)w; (void)data;
    int mx = (int)ev->x, my = (int)ev->y;
    int dmx = mx - g_ov.last_mx, dmy = my - g_ov.last_my;
    g_ov.mx = mx; g_ov.my = my; g_ov.last_mx = mx; g_ov.last_my = my;

    if (g_ov.drag == DRAG_SELECT) {
        if (abs(mx - g_ov.press_x) >= 3 || abs(my - g_ov.press_y) >= 3) {
            g_ov.has_sel = true;
            g_ov.sel = normalize_rect(g_ov.press_x, g_ov.press_y, mx, my);
        }
    } else if (g_ov.drag == DRAG_MOVE_SEL) {
        int nx = g_ov.orig_sel.x + (mx - g_ov.press_x);
        int ny = g_ov.orig_sel.y + (my - g_ov.press_y);
        if (nx < 0) nx = 0;
        if (ny < 0) ny = 0;
        if (nx + g_ov.orig_sel.w > g_ov.screen_bounds.w) nx = g_ov.screen_bounds.w - g_ov.orig_sel.w;
        if (ny + g_ov.orig_sel.h > g_ov.screen_bounds.h) ny = g_ov.screen_bounds.h - g_ov.orig_sel.h;
        g_ov.sel.x = nx; g_ov.sel.y = ny;
    } else if (g_ov.drag == DRAG_RESIZE_SEL) {
        int x1 = g_ov.orig_sel.x, y1 = g_ov.orig_sel.y;
        int x2 = x1 + g_ov.orig_sel.w, y2 = y1 + g_ov.orig_sel.h, h = g_ov.resize_handle;
        if (h == 0 || h == 6 || h == 7) x1 = mx;
        if (h == 2 || h == 3 || h == 4) x2 = mx;
        if (h == 0 || h == 1 || h == 2) y1 = my;
        if (h == 4 || h == 5 || h == 6) y2 = my;
        g_ov.sel = normalize_rect(x1, y1, x2, y2);
    } else if (g_ov.drag == DRAG_MOVE_ANNOT && g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
        annot_translate(&g_ov.annots.items[g_ov.sel_annot_idx], (double)dmx, (double)dmy);
    } else if (g_ov.drag == DRAG_ANNOT && g_ov.has_draft) {
        g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
        if (g_ov.draft.type == TOOL_PEN || g_ov.draft.type == TOOL_HIGHLIGHTER) annot_item_add_pt(&g_ov.draft, mx, my);
    } else {
        if (!g_ov.has_sel) {
            if (g_ov.win_detect_disabled) g_ov.hover_win = (Rect){0};
            else g_ov.hover_win = capture_find_window_at(&g_ov.win_rects, mx, my, g_ov.screen_bounds);
        }
        int nh = -1;
        if (g_ov.tb.visible && mx >= g_ov.tb.x && mx <= g_ov.tb.x + g_ov.tb.w &&
            my >= g_ov.tb.y && my <= g_ov.tb.y + g_ov.tb.h) {
            for (int i = 0; i < BTN_COUNT; i++) {
                TbBtn *b = &g_ov.tb.btns[i];
                if (!b->is_sep && mx >= b->x && mx <= b->x + b->w && my >= b->y && my <= b->y + b->h) { nh = i; break; }
            }
        }
        g_ov.tb.hover_idx = nh;
    }
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static gboolean on_button_release(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->button != 1) return TRUE;
    int mx = (int)ev->x, my = (int)ev->y;

    if (g_ov.drag == DRAG_SELECT) {
        g_ov.drag = DRAG_NONE;
        if (!g_ov.has_sel && g_ov.hover_win.w >= 4 && g_ov.hover_win.h >= 4) {
            g_ov.sel = g_ov.hover_win; g_ov.has_sel = true;
        }
        if (g_ov.has_sel) {
            g_last_sel = g_ov.sel;
            if (g_ov.mode == OVERLAY_SNIP_COPY) { finish_export(g_app.cfg.copy_mode); return TRUE; }
            if (g_ov.mode == OVERLAY_LONG) { finish_longshot(); return TRUE; }
            if (g_ov.mode == OVERLAY_RECORD) { finish_recorder(); return TRUE; }
            if (g_ov.mode == OVERLAY_OCR) { finish_ocr(); return TRUE; }
            if (g_ov.mode == OVERLAY_TRANSLATE) { finish_translate(); return TRUE; }
            if (g_ov.mode == OVERLAY_PIN_LIVE) { finish_live_pin(); return TRUE; }
            run_qr_check();
        }
    } else if (g_ov.drag == DRAG_MOVE_SEL || g_ov.drag == DRAG_RESIZE_SEL) {
        g_ov.drag = DRAG_NONE;
        if (g_ov.has_sel) { g_last_sel = g_ov.sel; run_qr_check(); }
    } else if (g_ov.drag == DRAG_MOVE_ANNOT) {
        g_ov.drag = DRAG_NONE;
    } else if (g_ov.drag == DRAG_ANNOT && g_ov.has_draft) {
        g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
        annot_push(&g_ov.annots, &g_ov.draft);
        annot_item_free(&g_ov.draft);
        g_ov.has_draft = false; g_ov.drag = DRAG_NONE;
    }
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
    (void)w; (void)data;
    if (is_draw_tool(g_ov.tool)) {
        if (ev->direction == GDK_SCROLL_UP) {
            g_ov.thickness = fmin(14.0, g_ov.thickness + 1.0);
            g_ov.font_size = g_ov.font_size < 48 ? g_ov.font_size + 2 : 48;
        } else if (ev->direction == GDK_SCROLL_DOWN) {
            g_ov.thickness = fmax(1.0, g_ov.thickness - 1.0);
            g_ov.font_size = g_ov.font_size > 10 ? g_ov.font_size - 2 : 10;
        }
        gtk_widget_queue_draw(g_ov.area);
    }
    return TRUE;
}

static gboolean on_key_press(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w; (void)data;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
    bool alt = (ev->state & GDK_MOD1_MASK) != 0;
    guint kv = ev->keyval;

    if (g_ov.text_active) {
        if (kv == GDK_KEY_Escape) { g_ov.text_active = false; gtk_widget_hide(g_ov.text_entry); gtk_widget_grab_focus(g_ov.area); return TRUE; }
        if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) { commit_text_entry(); return TRUE; }
        return FALSE;
    }

    if (kv == GDK_KEY_Escape || (ctrl && (kv == GDK_KEY_w || kv == GDK_KEY_W))) { close_overlay(); return TRUE; }
    if (kv == GDK_KEY_comma) { switch_snapshot(1); return TRUE; }
    if (kv == GDK_KEY_period) { switch_snapshot(-1); return TRUE; }
    if ((kv == GDK_KEY_Shift_L || kv == GDK_KEY_Shift_R) &&
        (!g_ov.has_sel || g_ov.mode == OVERLAY_COLOR)) {
        g_ov.color_fmt = (ColorFormat)((g_ov.color_fmt + 1) % 3); gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (!ctrl && !shift && (kv == GDK_KEY_Alt_L || kv == GDK_KEY_Alt_R)) {
        g_ov.mag_hidden = !g_ov.mag_hidden; gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (!ctrl && alt && (kv == GDK_KEY_c || kv == GDK_KEY_C)) {
        char pos[64]; snprintf(pos, sizeof(pos), "%d, %d", g_ov.mx, g_ov.my);
        clipboard_copy_text(pos); sholuna_notify("Sholuna 坐标已复制", pos); return TRUE;
    }
    if (!ctrl && !alt && !shift && (kv == GDK_KEY_c || kv == GDK_KEY_C)) {
        int r, g, b; get_pixel_rgb(g_ov.bg, g_ov.mx, g_ov.my, &r, &g, &b);
        char cstr[64]; format_color(r, g, b, g_ov.color_fmt, cstr, sizeof(cstr));
        clipboard_copy_text(cstr); sholuna_notify("Sholuna 色值已复制", cstr);
        if (g_ov.mode == OVERLAY_COLOR) close_overlay();
        return TRUE;
    }
    if (!g_ov.has_sel && !ctrl && !alt && !shift) {
        int dx = 0, dy = 0;
        if (kv == GDK_KEY_w || kv == GDK_KEY_W) dy = -1;
        else if (kv == GDK_KEY_s || kv == GDK_KEY_S) dy = 1;
        else if (kv == GDK_KEY_a || kv == GDK_KEY_A) dx = -1;
        else if (kv == GDK_KEY_d || kv == GDK_KEY_D) dx = 1;
        if (dx != 0 || dy != 0) {
            Display *dpy = capture_xdisplay();
            if (dpy) { XWarpPointer(dpy, None, None, 0, 0, 0, 0, dx, dy); XFlush(dpy); }
            g_ov.mx += dx; g_ov.my += dy;
            if (g_ov.mx < 0) g_ov.mx = 0;
            if (g_ov.my < 0) g_ov.my = 0;
            if (g_ov.mx >= g_ov.screen_bounds.w) g_ov.mx = g_ov.screen_bounds.w - 1;
            if (g_ov.my >= g_ov.screen_bounds.h) g_ov.my = g_ov.screen_bounds.h - 1;
            if (!g_ov.win_detect_disabled) g_ov.hover_win = capture_find_window_at(&g_ov.win_rects, g_ov.mx, g_ov.my, g_ov.screen_bounds);
            gtk_widget_queue_draw(g_ov.area); return TRUE;
        }
        if (kv == GDK_KEY_r || kv == GDK_KEY_R) {
            if (g_last_sel.w >= 4 && g_last_sel.h >= 4) {
                g_ov.sel = g_last_sel; g_ov.has_sel = true; run_qr_check();
                gtk_widget_queue_draw(g_ov.area);
            }
            return TRUE;
        }
    }
    if (ctrl && (kv == GDK_KEY_a || kv == GDK_KEY_A)) {
        g_ov.sel = g_ov.screen_bounds; g_ov.has_sel = true; g_last_sel = g_ov.sel;
        run_qr_check(); gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (ctrl && (kv == GDK_KEY_z || kv == GDK_KEY_Z)) {
        if (shift) annot_clear(&g_ov.annots); else annot_undo(&g_ov.annots);
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (ctrl && (kv == GDK_KEY_y || kv == GDK_KEY_Y)) { annot_redo(&g_ov.annots); gtk_widget_queue_draw(g_ov.area); return TRUE; }
    if (ctrl && (kv == GDK_KEY_e || kv == GDK_KEY_E)) {
        g_ov.tool = (g_ov.tool == TOOL_SELECT) ? TOOL_NONE : TOOL_SELECT;
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (ctrl && shift && (kv == GDK_KEY_s || kv == GDK_KEY_S)) { finish_quick_save(); return TRUE; }
    if (ctrl && (kv == GDK_KEY_s || kv == GDK_KEY_S)) { finish_save_dialog(); return TRUE; }
    if (ctrl && (kv == GDK_KEY_q || kv == GDK_KEY_Q)) { finish_translate(); return TRUE; }
    if (ctrl && shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) { finish_export(COPY_MODE_FILE); return TRUE; }
    if (ctrl && alt && (kv == GDK_KEY_c || kv == GDK_KEY_C)) { finish_export(COPY_MODE_IMAGE); return TRUE; }
    if (ctrl && (kv == GDK_KEY_c || kv == GDK_KEY_C)) { finish_export(g_app.cfg.copy_mode); return TRUE; }
    if (!ctrl && !alt && shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) { finish_ocr(); return TRUE; }
    if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) { finish_export(g_app.cfg.copy_mode); return TRUE; }
    if (ctrl && (kv == GDK_KEY_t || kv == GDK_KEY_T)) { finish_pin(); return TRUE; }
    if (!ctrl && !alt && kv == GDK_KEY_Tab) {
        if (g_ov.has_sel) { finish_pin(); return TRUE; }
        g_ov.win_detect_disabled = !g_ov.win_detect_disabled;
        g_ov.hover_win = g_ov.win_detect_disabled ? (Rect){0} : capture_find_window_at(&g_ov.win_rects, g_ov.mx, g_ov.my, g_ov.screen_bounds);
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (g_ov.has_sel && !ctrl && !alt && kv == GDK_KEY_space) {
        g_ov.hide_toolbar = !g_ov.hide_toolbar;
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (kv == GDK_KEY_Delete && g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
        annot_item_free(&g_ov.annots.items[g_ov.sel_annot_idx]);
        memmove(&g_ov.annots.items[g_ov.sel_annot_idx], &g_ov.annots.items[g_ov.sel_annot_idx + 1],
                (size_t)(g_ov.annots.count - g_ov.sel_annot_idx - 1) * sizeof(Annotation));
        g_ov.annots.count--; g_ov.sel_annot_idx = -1; gtk_widget_queue_draw(g_ov.area); return TRUE;
    }

    /* Selection nudge / shrink (Shift+Arrow) / expand (Ctrl+Arrow) */
    if (g_ov.has_sel && !alt &&
        (kv == GDK_KEY_Left || kv == GDK_KEY_Right || kv == GDK_KEY_Up || kv == GDK_KEY_Down)) {
        if (ctrl && !shift) {
            if (kv == GDK_KEY_Left && g_ov.sel.x > 0) { g_ov.sel.x--; g_ov.sel.w++; }
            else if (kv == GDK_KEY_Right && g_ov.sel.x + g_ov.sel.w < g_ov.screen_bounds.w) g_ov.sel.w++;
            else if (kv == GDK_KEY_Up && g_ov.sel.y > 0) { g_ov.sel.y--; g_ov.sel.h++; }
            else if (kv == GDK_KEY_Down && g_ov.sel.y + g_ov.sel.h < g_ov.screen_bounds.h) g_ov.sel.h++;
        } else if (shift && !ctrl) {
            if (kv == GDK_KEY_Left && g_ov.sel.w > 4) g_ov.sel.w--;
            else if (kv == GDK_KEY_Right && g_ov.sel.w > 4) { g_ov.sel.x++; g_ov.sel.w--; }
            else if (kv == GDK_KEY_Up && g_ov.sel.h > 4) g_ov.sel.h--;
            else if (kv == GDK_KEY_Down && g_ov.sel.h > 4) { g_ov.sel.y++; g_ov.sel.h--; }
        } else if (!ctrl && !shift) {
            if (kv == GDK_KEY_Left && g_ov.sel.x > 0) g_ov.sel.x--;
            else if (kv == GDK_KEY_Right && g_ov.sel.x + g_ov.sel.w < g_ov.screen_bounds.w) g_ov.sel.x++;
            else if (kv == GDK_KEY_Up && g_ov.sel.y > 0) g_ov.sel.y--;
            else if (kv == GDK_KEY_Down && g_ov.sel.y + g_ov.sel.h < g_ov.screen_bounds.h) g_ov.sel.y++;
        }
        g_last_sel = g_ov.sel;
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }

    if (g_ov.has_sel && !ctrl && !alt) {
        switch (kv) {
            case GDK_KEY_v: case GDK_KEY_V: g_ov.tool = TOOL_SELECT; break;
            case GDK_KEY_exclam: case GDK_KEY_1:
                g_ov.tool = (g_ov.tool == TOOL_RECT) ? TOOL_ELLIPSE : TOOL_RECT; break;
            case GDK_KEY_at: case GDK_KEY_2: g_ov.tool = TOOL_LINE; break;
            case GDK_KEY_numbersign: case GDK_KEY_3: g_ov.tool = TOOL_ARROW; break;
            case GDK_KEY_dollar: case GDK_KEY_4: g_ov.tool = TOOL_NUMBER; break;
            case GDK_KEY_percent: case GDK_KEY_5: g_ov.tool = TOOL_PEN; break;
            case GDK_KEY_asciicircum: case GDK_KEY_6: g_ov.tool = TOOL_HIGHLIGHTER; break;
            case GDK_KEY_ampersand: case GDK_KEY_7:
                g_ov.tool = (g_ov.tool == TOOL_MOSAIC) ? TOOL_BLUR : TOOL_MOSAIC; break;
            case GDK_KEY_asterisk: case GDK_KEY_8: g_ov.tool = TOOL_TEXT; break;
            case GDK_KEY_parenleft: case GDK_KEY_9: g_ov.tool = TOOL_ERASER; break;
            case GDK_KEY_parenright: case GDK_KEY_0: g_ov.tool = TOOL_SPOTLIGHT; break;
            case GDK_KEY_plus: case GDK_KEY_m: case GDK_KEY_M: g_ov.tool = TOOL_MAGNIFIER; break;
            case GDK_KEY_equal:
                if (shift) g_ov.tool = TOOL_MAGNIFIER;
                else { g_ov.thickness = fmin(14.0, g_ov.thickness + 1.0); g_ov.font_size = g_ov.font_size < 48 ? g_ov.font_size + 2 : 48; }
                break;
            case GDK_KEY_minus:
                g_ov.thickness = fmax(1.0, g_ov.thickness - 1.0); g_ov.font_size = g_ov.font_size > 10 ? g_ov.font_size - 2 : 10;
                break;
            case GDK_KEY_b: case GDK_KEY_B: g_ov.beautify = !g_ov.beautify; break;
            case GDK_KEY_q: case GDK_KEY_Q: finish_qr_action(); return TRUE;
            case GDK_KEY_l: case GDK_KEY_L: finish_longshot(); return TRUE;
            case GDK_KEY_g: case GDK_KEY_G: finish_recorder(); return TRUE;
            case GDK_KEY_o: case GDK_KEY_O: finish_ocr(); return TRUE;
            default: return FALSE;
        }
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }
    return FALSE;
}

static void on_text_activate(GtkEntry *e, gpointer data) { (void)e; (void)data; commit_text_entry(); }

void overlay_start(OverlayMode mode) {
    if (g_app.overlay_active || g_app.longshot_active || g_app.recorder_active) return;
    memset(&g_ov, 0, sizeof(g_ov));
    g_ov.mode = mode;
    g_ov.cur_color = PALETTE[0];
    g_ov.thickness = 3.0;
    g_ov.font_size = 19;
    g_ov.upscale_2x = g_app.cfg.upscale_2x;
    g_ov.beautify = g_app.cfg.beautify_enabled;
    g_ov.tb.hover_idx = -1;
    g_ov.sel_annot_idx = -1;
    annot_init(&g_ov.annots);

    capture_list_window_rects(&g_ov.win_rects);
    g_ov.bg = capture_screen_shm(&g_ov.screen_bounds);
    if (!g_ov.bg) { sholuna_notify("Sholuna 错误", "无法抓取 X11 屏幕画面"); return; }
    snapshot_push_surface(g_ov.bg);

    Display *dpy = capture_xdisplay();
    if (dpy) {
        Window r_ret, c_ret; int rx = 0, ry = 0, wx = 0, wy = 0; unsigned int mask = 0;
        if (XQueryPointer(dpy, DefaultRootWindow(dpy), &r_ret, &c_ret, &rx, &ry, &wx, &wy, &mask)) {
            g_ov.mx = rx; g_ov.my = ry;
            g_ov.hover_win = capture_find_window_at(&g_ov.win_rects, rx, ry, g_ov.screen_bounds);
        }
    }

    g_app.overlay_active = true;
    g_ov.win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_ov.win), "Sholuna Overlay");
    gtk_window_set_decorated(GTK_WINDOW(g_ov.win), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(g_ov.win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(g_ov.win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(g_ov.win), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(g_ov.win), TRUE);
    gtk_window_set_default_size(GTK_WINDOW(g_ov.win), g_ov.screen_bounds.w, g_ov.screen_bounds.h);
    gtk_window_move(GTK_WINDOW(g_ov.win), 0, 0);
    gtk_window_fullscreen(GTK_WINDOW(g_ov.win));

    g_ov.fixed = gtk_fixed_new();
    g_ov.area = gtk_drawing_area_new();
    gtk_widget_set_size_request(g_ov.area, g_ov.screen_bounds.w, g_ov.screen_bounds.h);
    gtk_widget_set_can_focus(g_ov.area, TRUE);
    gtk_widget_add_events(g_ov.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_KEY_PRESS_MASK);

    g_ov.text_entry = gtk_entry_new();
    gtk_entry_set_has_frame(GTK_ENTRY(g_ov.text_entry), FALSE);
    gtk_entry_set_width_chars(GTK_ENTRY(g_ov.text_entry), 18);
    g_signal_connect(g_ov.text_entry, "activate", G_CALLBACK(on_text_activate), NULL);

    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.area, 0, 0);
    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.text_entry, 0, 0);
    gtk_container_add(GTK_CONTAINER(g_ov.win), g_ov.fixed);

    g_signal_connect(g_ov.area, "draw", G_CALLBACK(on_draw), NULL);
    g_signal_connect(g_ov.area, "button-press-event", G_CALLBACK(on_button_press), NULL);
    g_signal_connect(g_ov.area, "button-release-event", G_CALLBACK(on_button_release), NULL);
    g_signal_connect(g_ov.area, "motion-notify-event", G_CALLBACK(on_motion), NULL);
    g_signal_connect(g_ov.area, "scroll-event", G_CALLBACK(on_scroll), NULL);
    g_signal_connect(g_ov.win, "key-press-event", G_CALLBACK(on_key_press), NULL);

    gtk_widget_show(g_ov.area);
    gtk_widget_show(g_ov.fixed);
    gtk_widget_show(g_ov.win);
    gtk_widget_hide(g_ov.text_entry);

    GdkWindow *gw = gtk_widget_get_window(g_ov.win);
    if (gw) {
        app_register_own_window(GDK_WINDOW_XID(gw));
        GdkCursor *cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), "crosshair");
        if (cur) { gdk_window_set_cursor(gw, cur); g_object_unref(cur); }
    }
    gtk_window_present(GTK_WINDOW(g_ov.win));
    gtk_widget_grab_focus(g_ov.area);
}

/* ---- Delayed Capture Countdown HUD ---- */
typedef struct {
    GtkWidget *win;
    int remain;
} DelayCtx;

static gboolean delay_launch_cb(gpointer d) { (void)d; overlay_start(OVERLAY_SNIP); return G_SOURCE_REMOVE; }

static gboolean on_delay_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    DelayCtx *ctx = (DelayCtx *)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_arc(cr, ww * 0.5, wh * 0.5, 42, 0, 2 * M_PI);
    cairo_set_source_rgba(cr, 0.08, 0.10, 0.14, 0.88); cairo_fill_preserve(cr);
    cairo_set_source_rgb(cr, 0.13, 0.65, 0.95); cairo_set_line_width(cr, 3); cairo_stroke(cr);
    char num[16]; snprintf(num, sizeof(num), "%d", ctx->remain);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 36);
    cairo_text_extents_t te; cairo_text_extents(cr, num, &te);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, ww * 0.5 - (te.width * 0.5 + te.x_bearing), wh * 0.5 - (te.height * 0.5 + te.y_bearing));
    cairo_show_text(cr, num);
    return TRUE;
}

static gboolean delay_tick_cb(gpointer d) {
    DelayCtx *ctx = (DelayCtx *)d;
    ctx->remain--;
    if (ctx->remain <= 0) {
        gtk_widget_destroy(ctx->win);
        free(ctx);
        g_timeout_add(140, delay_launch_cb, NULL);
        return G_SOURCE_REMOVE;
    }
    gtk_widget_queue_draw(ctx->win);
    return G_SOURCE_CONTINUE;
}

void overlay_start_delayed(int sec) {
    if (sec <= 0) sec = g_app.cfg.delay_sec;
    if (sec <= 0) sec = 3;
    DelayCtx *ctx = calloc(1, sizeof(DelayCtx));
    ctx->remain = sec;
    GtkWidget *w = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(w, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(w));
    if (vis) gtk_widget_set_visual(w, vis);
    gtk_window_set_default_size(GTK_WINDOW(w), 100, 100);
    Display *dpy = capture_xdisplay();
    int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
    gtk_window_move(GTK_WINDOW(w), (sw - 100) / 2, 48);
    g_signal_connect(w, "draw", G_CALLBACK(on_delay_draw), ctx);
    gtk_widget_show_all(w);
    GdkWindow *gw = gtk_widget_get_window(w);
    if (gw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(w, empty);
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);
        cairo_region_destroy(empty);
    }
    ctx->win = w;
    g_timeout_add(1000, delay_tick_cb, ctx);
}
