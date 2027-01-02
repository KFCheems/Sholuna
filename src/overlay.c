#include "sholuna.h"

#include <ctype.h>
#include <gdk/gdkkeysyms.h>
#include <gdk/gdkx.h>
#include <malloc.h>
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
    BTN_POLYLINE,
    BTN_ARROW,
    BTN_CURVE_ARROW,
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
    BTN_FORMULA,
    BTN_TABLE,
    BTN_TRANSLATE,
    BTN_AI_ASK,
    BTN_QR,
    BTN_MEASURE,
    BTN_WATCH,
    BTN_BEAUTIFY,
    BTN_2X,
    BTN_ACTIONS,
    BTN_SEP3,
    BTN_PIN,
    BTN_SAVE,
    BTN_DONE,
    BTN_CANCEL,
    BTN_MORE,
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
    DRAG_MOVE_ANNOT,
    DRAG_RESIZE_ANNOT
} DragMode;

typedef struct {
    GtkWidget *win;
    GtkWidget *fixed;
    GtkWidget *area;
    GtkWidget *text_view;
    bool text_active;
    double text_x, text_y;
    int editing_text_idx;

    bool kbd_grabbed;
    guint grab_timer_id;
    int grab_retries;
    const char *cur_cursor;

    OverlayMode mode;
    cairo_surface_t *bg;
    Rect screen_bounds;
    WinRectList win_rects;
    int snap_idx; /* 0 = latest capture */

    bool has_sel;
    Rect sel;
    Rect hover_win;
    Rect hover_stack[32];
    int hover_stack_count;
    int hover_level;
    int hover_default_level;
    int hover_win_level;
    int mx, my;
    int press_x, press_y;
    int last_mx, last_my;
    Rect orig_sel;
    DragMode drag;
    int resize_handle;
    int annot_handle;

    ToolType tool;
    Color cur_color;
    double thickness;
    int font_size;
    char font_family[32];
    uint32_t style_flags;
    int mosaic_strength;
    bool filled;
    SelShape sel_shape;
    Pt *lasso_pts;
    int lasso_count, lasso_cap;
    bool upscale_2x;
    bool beautify;
    int beautify_preset;
    bool hide_toolbar;
    bool mag_hidden;
    bool win_detect_disabled;
    bool window_only_mode;
    ColorFormat color_fmt;

    AnnotList annots;
    Annotation draft;
    bool has_draft;
    int sel_annot_idx;
    bool polyline_active;
    bool measure_mode;
    bool measure_dragging;
    Pt m_p1, m_p2;
    char reedit_path[PATH_MAX];

    /* Live QR/Barcode detection banner */
    bool qr_found;
    bool qr_is_barcode;
    char qr_text[1024];
    int qr_bx, qr_by, qr_bw, qr_bh;
    int qr_copy_x, qr_copy_w;
    int qr_open_x, qr_open_w;
    bool qr_is_url;

    ToolbarState tb;
    SubBarState sb;
    bool more_open;
    int more_hover_idx;
    Rect more_rect;
    Rect more_item_rects[20];
    ToolbarBtnId more_item_ids[20];
    int more_item_count;

    /* 60fps ease-out micro-animation state (auto-stops at 0% idle CPU) */
    guint anim_timer_id;
    double anim_hx, anim_hy, anim_hw, anim_hh;
    bool anim_hover_init;
    double anim_tb_t, anim_sb_t, anim_more_t;
    double anim_hp_x, anim_hp_w, anim_hp_a;
    double anim_mag_x, anim_mag_y;
    bool anim_mag_init;

    /* Pre-darkened backdrop (one SOURCE blit instead of full-screen alpha blend) */
    cairo_surface_t *bg_dim;
    bool bg_dim_dark;

    /* Committed-annotation layer cache inside the current selection */
    cairo_surface_t *annot_cache;
    Rect annot_cache_sel;
    int annot_cache_skip;
    uint64_t annot_ver, annot_cache_ver;
    cairo_surface_t *annot_cache_bg;

    /* Async generation guards */
    uint64_t overlay_gen;
    uint64_t qr_req_gen;
} OverlayState;

static OverlayState g_ov;
static Rect g_last_sel = {0};
static uint64_t g_ov_gen_seq = 0;
static uint64_t g_qr_gen_seq = 0;

/* Cached static Pango font descriptors — avoids parsing strings every frame */
enum {
    OVF_MONO_B85 = 0,
    OVF_SANS_75,
    OVF_SANS_9,
    OVF_SANS_B85,
    OVF_MONO_8,
    OVF_MONO_B9,
    OVF_SANS_85,
    OVF_SANS_10,
    OVF_COUNT
};
static PangoFontDescription *ov_font(int id) {
    static const char *const SPEC[OVF_COUNT] = {
        "Noto Sans Mono CJK SC Bold 8.5",
        "Noto Sans CJK SC 7.5",
        "Noto Sans CJK SC 9",
        "Noto Sans CJK SC Bold 8.5",
        "Noto Sans Mono CJK SC 8",
        "Noto Sans Mono CJK SC Bold 9",
        "Noto Sans CJK SC 8.5",
        "Noto Sans CJK SC 10",
    };
    static PangoFontDescription *cache[OVF_COUNT] = {0};
    if (id < 0 || id >= OVF_COUNT) id = OVF_SANS_9;
    if (!cache[id]) cache[id] = pango_font_description_from_string(SPEC[id]);
    /* Copy: callers still free their handle, so no call-site ownership change */
    return pango_font_description_copy(cache[id]);
}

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
} PRIMARY_TB[] = {
    {BTN_SELECT,      false, 28, "选择/移动标注 (Ctrl+E / V)"},
    {BTN_RECT,        false, 28, "矩形 (Shift+1 / 1)"},
    {BTN_ELLIPSE,     false, 28, "椭圆 (再按 Shift+1 / 1)"},
    {BTN_LINE,        false, 28, "直线 (Shift+2 / 2)"},
    {BTN_ARROW,       false, 28, "箭头 (Shift+3 / 3)"},
    {BTN_NUMBER,      false, 28, "序号 ① (Shift+4 / 4)"},
    {BTN_PEN,         false, 28, "画笔 (Shift+5 / 5)"},
    {BTN_HIGHLIGHTER, false, 28, "荧光笔 (Shift+6 / 6)"},
    {BTN_MOSAIC,      false, 28, "马赛克/自动打码 (Shift+7 / 7)"},
    {BTN_TEXT,        false, 28, "文字 (Shift+8 / 8)"},
    {BTN_ERASER,      false, 28, "局部橡皮擦 (Shift+9 / 9)"},
    {BTN_SEP1,        true,  10, NULL},
    {BTN_UNDO,        false, 28, "撤销 (Ctrl+Z)"},
    {BTN_REDO,        false, 28, "重做 (Ctrl+Y)"},
    {BTN_SEP2,        true,  10, NULL},
    {BTN_LONG,        false, 28, "长截图 纵/横 (L)"},
    {BTN_RECORD,      false, 28, "录屏 GIF/MP4/APNG (G)"},
    {BTN_OCR,         false, 33, "OCR 识字 (Shift+C / O)"},
    {BTN_AI_ASK,      false, 29, "AI 视觉副驾 (Ctrl+K)"},
    {BTN_MORE,        false, 28, "更多工具与 AI 功能 (折线/曲线/模糊/公式/表格/翻译/测距/美化)"},
    {BTN_SEP3,        true,  10, NULL},
    {BTN_PIN,         false, 28, "贴图到屏幕 (Tab / Ctrl+T)"},
    {BTN_SAVE,        false, 28, "保存多格式 (Ctrl+S, 快速 Ctrl+Shift+S)"},
    {BTN_DONE,        false, 36, "复制并完成 (Enter / Ctrl+C)"},
    {BTN_CANCEL,      false, 28, "取消 (Esc / Ctrl+W)"},
};
#define PRIMARY_TB_COUNT ((int)(sizeof(PRIMARY_TB) / sizeof(PRIMARY_TB[0])))

static const struct {
    ToolbarBtnId id;
    int group; /* 0=进阶标注, 1=AI 与效率 */
    const char *label;
    const char *key;
} MORE_ITEMS[] = {
    {BTN_POLYLINE,    0, "折线标注",   "2"},
    {BTN_CURVE_ARROW, 0, "曲线箭头",   "3"},
    {BTN_BLUR,        0, "高斯模糊",   "7"},
    {BTN_SPOTLIGHT,   0, "聚光高亮",   "0"},
    {BTN_MAGNIFIER,   0, "局部放大镜", "M"},
    {BTN_FORMULA,     1, "公式识别",   "∑"},
    {BTN_TABLE,       1, "表格识别",   "⊞"},
    {BTN_TRANSLATE,   1, "AI 翻译",    "^Q"},
    {BTN_QR,          1, "扫二维码",   "Q"},
    {BTN_MEASURE,     1, "像素测距",   "D"},
    {BTN_WATCH,       1, "区域监控",   ""},
    {BTN_BEAUTIFY,    1, "美化套壳",   "B"},
    {BTN_2X,          1, "超清放大",   ""},
    {BTN_ACTIONS,     1, "自定义动作", "⇧A"},
};
#define MORE_ITEM_COUNT ((int)(sizeof(MORE_ITEMS) / sizeof(MORE_ITEMS[0])))

static bool is_tb_item_active(ToolbarBtnId id) {
    switch (id) {
        case BTN_SELECT:      return g_ov.tool == TOOL_SELECT;
        case BTN_RECT:        return g_ov.tool == TOOL_RECT;
        case BTN_ELLIPSE:     return g_ov.tool == TOOL_ELLIPSE;
        case BTN_LINE:        return g_ov.tool == TOOL_LINE;
        case BTN_POLYLINE:    return g_ov.tool == TOOL_POLYLINE;
        case BTN_ARROW:       return g_ov.tool == TOOL_ARROW;
        case BTN_CURVE_ARROW: return g_ov.tool == TOOL_CURVE_ARROW;
        case BTN_PEN:         return g_ov.tool == TOOL_PEN;
        case BTN_HIGHLIGHTER: return g_ov.tool == TOOL_HIGHLIGHTER;
        case BTN_TEXT:        return g_ov.tool == TOOL_TEXT;
        case BTN_MOSAIC:      return g_ov.tool == TOOL_MOSAIC;
        case BTN_BLUR:        return g_ov.tool == TOOL_BLUR;
        case BTN_SPOTLIGHT:   return g_ov.tool == TOOL_SPOTLIGHT;
        case BTN_MAGNIFIER:   return g_ov.tool == TOOL_MAGNIFIER;
        case BTN_NUMBER:      return g_ov.tool == TOOL_NUMBER;
        case BTN_ERASER:      return g_ov.tool == TOOL_ERASER;
        case BTN_MEASURE:     return g_ov.measure_mode;
        case BTN_BEAUTIFY:    return g_ov.beautify;
        case BTN_2X:          return g_ov.upscale_2x;
        case BTN_MORE:        return g_ov.more_open;
        default:              return false;
    }
}

static bool has_active_more_item(void) {
    for (int i = 0; i < MORE_ITEM_COUNT; i++) {
        if (is_tb_item_active(MORE_ITEMS[i].id)) return true;
    }
    return false;
}

static bool is_draw_tool(ToolType t) {
    return (t >= TOOL_RECT && t <= TOOL_NUMBER) || t == TOOL_POLYLINE || t == TOOL_CURVE_ARROW;
}

static bool tb_btn_hidden(ToolbarBtnId id) {
    if (id == BTN_ACTIONS && actions_count() == 0) return true;
    if (id < 64 && (g_app.cfg.hidden_tools_mask & (1ULL << (unsigned)id))) return true;
    return false;
}

static const OverlayToolOption CUSTOM_TOOLS[] = {
    {BTN_POLYLINE,    "折线"},
    {BTN_CURVE_ARROW, "曲线箭头"},
    {BTN_NUMBER,      "序号"},
    {BTN_PEN,         "画笔"},
    {BTN_HIGHLIGHTER, "荧光笔"},
    {BTN_MOSAIC,      "马赛克"},
    {BTN_BLUR,        "模糊"},
    {BTN_ERASER,      "橡皮擦"},
    {BTN_SPOTLIGHT,   "聚光灯"},
    {BTN_MAGNIFIER,   "放大镜"},
    {BTN_LONG,        "长截图"},
    {BTN_RECORD,      "录屏"},
    {BTN_OCR,         "OCR"},
    {BTN_FORMULA,     "公式"},
    {BTN_TABLE,       "表格"},
    {BTN_TRANSLATE,   "翻译"},
    {BTN_AI_ASK,      "AI问答"},
    {BTN_QR,          "扫码"},
    {BTN_MEASURE,     "测距"},
    {BTN_WATCH,       "监控"},
    {BTN_BEAUTIFY,    "美化"},
    {BTN_2X,          "2×放大"},
    {BTN_ACTIONS,     "自定义动作"},
};

int overlay_get_customizable_tools(const OverlayToolOption **out) {
    if (out) *out = CUSTOM_TOOLS;
    return (int)(sizeof(CUSTOM_TOOLS) / sizeof(CUSTOM_TOOLS[0]));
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

static void overlay_rebuild_bg_dim(void);
static void update_hover_region(int mx, int my, bool preserve_level);
static void overlay_ensure_anim(void);

/* ---- Async pixel UI detection (overlay shows instantly, rects refine later) ---- */
typedef struct {
    cairo_surface_t *surf;
    WinRectList *list;
    uint64_t gen;
} DetectJob;

static gboolean on_detect_done_idle(gpointer data) {
    DetectJob *job = (DetectJob *)data;
    if (g_app.overlay_active && job->gen == g_ov.overlay_gen) {
        g_ov.win_rects = *job->list;
        /* Run AT-SPI2 on the main thread after pixel detection so libatspi never mutates UI off-thread */
        detect_atspi_regions(&g_ov.win_rects);
        if (!g_ov.has_sel && g_ov.area) {
            update_hover_region(g_ov.mx, g_ov.my, false);
            overlay_ensure_anim();
        }
        if (g_ov.area) gtk_widget_queue_draw(g_ov.area);
    }
    if (job->surf) cairo_surface_destroy(job->surf);
    free(job->list);
    free(job);
    return G_SOURCE_REMOVE;
}

static gpointer detect_worker(gpointer data) {
    DetectJob *job = (DetectJob *)data;
    if (job->surf && job->list) detect_ui_regions_on_surface(job->surf, job->list);
    g_idle_add(on_detect_done_idle, job);
    return NULL;
}

static void overlay_spawn_detect(void) {
    if (!g_ov.bg) return;
    DetectJob *dj = calloc(1, sizeof(*dj));
    if (!dj) return;
    dj->surf = cairo_surface_reference(g_ov.bg);
    dj->list = malloc(sizeof(WinRectList));
    if (!dj->list) { cairo_surface_destroy(dj->surf); free(dj); return; }
    *dj->list = g_ov.win_rects;
    dj->gen = g_ov.overlay_gen;
    GThread *th = g_thread_try_new("sholuna-detect", detect_worker, dj, NULL);
    if (th) g_thread_unref(th);
    else { cairo_surface_destroy(dj->surf); free(dj->list); free(dj); }
}

/* Synchronous scan: only for explicit user actions that need the answer now */
static void run_qr_check_sync(void) {
    g_ov.qr_found = false;
    g_ov.qr_is_barcode = false;
    g_ov.qr_text[0] = '\0';
    g_ov.qr_is_url = false;
    if (!g_ov.has_sel || g_ov.sel.w < 32 || g_ov.sel.h < 24 || !g_ov.bg) return;
    cairo_surface_t *crop = surface_crop(g_ov.bg, g_ov.sel);
    if (!crop) return;
    if (code_decode_surface(crop, g_ov.qr_text, sizeof(g_ov.qr_text), &g_ov.qr_is_barcode)) {
        g_ov.qr_found = true;
        g_ov.qr_is_url = (!g_ov.qr_is_barcode &&
                          (strncmp(g_ov.qr_text, "http://", 7) == 0 ||
                           strncmp(g_ov.qr_text, "https://", 8) == 0));
    }
    cairo_surface_destroy(crop);
}

typedef struct {
    cairo_surface_t *surf;
    Rect sel;
    uint64_t gen;
    bool found;
    bool is_barcode;
    char text[1024];
} QrJob;

static gboolean on_qr_done_idle(gpointer data) {
    QrJob *job = (QrJob *)data;
    if (g_app.overlay_active && job->gen == g_ov.qr_req_gen && g_ov.has_sel) {
        if (job->found) {
            snprintf(g_ov.qr_text, sizeof(g_ov.qr_text), "%s", job->text);
            g_ov.qr_found = true;
            g_ov.qr_is_barcode = job->is_barcode;
            g_ov.qr_is_url = (!job->is_barcode &&
                              (strncmp(job->text, "http://", 7) == 0 ||
                               strncmp(job->text, "https://", 8) == 0));
            if (g_ov.area) gtk_widget_queue_draw(g_ov.area);
        } else {
            g_ov.qr_found = false;
            g_ov.qr_is_url = false;
        }
    }
    free(job);
    return G_SOURCE_REMOVE;
}

static gpointer qr_worker(gpointer data) {
    QrJob *job = (QrJob *)data;
    if (job->surf) {
        cairo_surface_t *crop = surface_crop(job->surf, job->sel);
        if (crop) {
            job->found = code_decode_surface(crop, job->text, sizeof(job->text), &job->is_barcode);
            cairo_surface_destroy(crop);
        }
        cairo_surface_destroy(job->surf);
        job->surf = NULL;
    }
    g_idle_add(on_qr_done_idle, job);
    return NULL;
}

/* Async scan: never blocks the overlay thread while dragging a selection */
static void run_qr_check(void) {
    g_ov.qr_req_gen = ++g_qr_gen_seq;
    g_ov.qr_found = false;
    g_ov.qr_is_barcode = false;
    g_ov.qr_text[0] = '\0';
    g_ov.qr_is_url = false;
    if (!g_ov.has_sel || g_ov.sel.w < 32 || g_ov.sel.h < 24 || !g_ov.bg) return;
    QrJob *job = calloc(1, sizeof(*job));
    if (!job) return;
    job->surf = cairo_surface_reference(g_ov.bg);
    job->sel = g_ov.sel;
    job->gen = g_ov.qr_req_gen;
    GThread *th = g_thread_try_new("sholuna-qr", qr_worker, job, NULL);
    if (!th) { cairo_surface_destroy(job->surf); free(job); return; }
    g_thread_unref(th);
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
    cairo_surface_flush(g_ov.bg);
    overlay_rebuild_bg_dim();
    if (g_ov.has_sel) run_qr_check();
    gtk_widget_queue_draw(g_ov.area);
}

static void overlay_set_cursor(const char *name) {
    if (!g_ov.win || !name) return;
    if (g_ov.cur_cursor && strcmp(g_ov.cur_cursor, name) == 0) return;
    GdkWindow *gw = gtk_widget_get_window(g_ov.win);
    if (!gw) return;
    GdkCursor *cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), name);
    if (cur) {
        gdk_window_set_cursor(gw, cur);
        g_object_unref(cur);
        g_ov.cur_cursor = name;
    }
}

static bool subbar_should_show(void) {
    return is_draw_tool(g_ov.tool) || (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count);
}

static ToolType active_style_tool(void) {
    if (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
        return g_ov.annots.items[g_ov.sel_annot_idx].type;
    }
    return g_ov.tool;
}

static void resize_text_view_to_content(void) {
    if (!g_ov.text_view) return;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view));
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(buf, &s, &e);
    gchar *txt = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
    const char *measure = (txt && *txt) ? txt : "输入文字";

    cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
    cairo_t *tcr = cairo_create(tmp);
    PangoLayout *lo = pango_cairo_create_layout(tcr);
    char fdesc_str[64];
    snprintf(fdesc_str, sizeof(fdesc_str), "Noto Sans CJK SC Bold %d", g_ov.font_size);
    PangoFontDescription *fd = pango_font_description_from_string(fdesc_str);
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_text(lo, measure, -1);
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(lo, &pw, &ph);
    pango_font_description_free(fd);
    g_object_unref(lo);
    cairo_destroy(tcr);
    cairo_surface_destroy(tmp);
    g_free(txt);

    int max_w = g_ov.screen_bounds.w - (int)g_ov.text_x - 16;
    if (max_w < 120) max_w = 120;
    int nw = pw + 26;
    if (nw < 110) nw = 110;
    if (nw > max_w) nw = max_w;
    int nh = ph + 16;
    if (nh < g_ov.font_size + 18) nh = g_ov.font_size + 18;
    gtk_widget_set_size_request(g_ov.text_view, nw, nh);
}

static void on_text_buf_changed(GtkTextBuffer *buf, gpointer d) {
    (void)buf; (void)d;
    if (g_ov.text_active) resize_text_view_to_content();
}

static void apply_text_view_css(void) {
    if (!g_ov.text_view) return;
    char css[320];
    snprintf(css, sizeof(css),
             "textview, textview text { background: rgba(16,18,24,0.84); color: rgb(%d,%d,%d);"
             " caret-color: #22A6F2; }"
             " textview { border: 1.5px dashed #22A6F2; border-radius: 4px; padding: 4px 8px;"
             " font-family: 'Noto Sans CJK SC'; font-size: %dpx; font-weight: bold; }",
             (int)(g_ov.cur_color.r * 255), (int)(g_ov.cur_color.g * 255),
             (int)(g_ov.cur_color.b * 255), g_ov.font_size);
    GtkCssProvider *prov = gtk_css_provider_new();
    gtk_css_provider_load_from_data(prov, css, -1, NULL);
    gtk_style_context_add_provider(gtk_widget_get_style_context(g_ov.text_view),
                                   GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_USER);
    g_object_unref(prov);
}

static void cancel_text_entry(void) {
    if (!g_ov.text_active || !g_ov.text_view) return;
    g_ov.text_active = false;
    g_ov.editing_text_idx = -1;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view));
    gtk_text_buffer_set_text(buf, "", 0);
    gtk_widget_hide(g_ov.text_view);
    gtk_widget_grab_focus(g_ov.area);
    gtk_widget_queue_draw(g_ov.area);
}

static void commit_text_entry(void) {
    if (!g_ov.text_active || !g_ov.text_view) return;
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view));
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(buf, &s, &e);
    gchar *txt = gtk_text_buffer_get_text(buf, &s, &e, FALSE);
    bool has_text = (txt && *txt);
    if (g_ov.editing_text_idx >= 0 && g_ov.editing_text_idx < g_ov.annots.count) {
        Annotation *ea = &g_ov.annots.items[g_ov.editing_text_idx];
        if (has_text) {
            free(ea->text);
            ea->text = strdup(txt);
            ea->color = g_ov.cur_color;
            ea->font_size = g_ov.font_size;
            ea->style_flags = g_ov.style_flags;
            snprintf(ea->font_family, sizeof(ea->font_family), "%s",
                     g_ov.font_family[0] ? g_ov.font_family : "Noto Sans CJK SC");
            ea->bg_color = (Color){0.08, 0.10, 0.14, 0.84};
        } else {
            annot_delete_at(&g_ov.annots, g_ov.editing_text_idx);
            g_ov.sel_annot_idx = -1;
        }
    } else if (has_text) {
        Annotation a = {0};
        a.type = TOOL_TEXT;
        a.color = g_ov.cur_color;
        a.x1 = g_ov.text_x; a.y1 = g_ov.text_y;
        a.font_size = g_ov.font_size;
        a.style_flags = g_ov.style_flags;
        snprintf(a.font_family, sizeof(a.font_family), "%s",
                 g_ov.font_family[0] ? g_ov.font_family : "Noto Sans CJK SC");
        a.bg_color = (Color){0.08, 0.10, 0.14, 0.84};
        a.text = strdup(txt);
        annot_push(&g_ov.annots, &a);
        annot_item_free(&a);
    }
    g_free(txt);
    g_ov.text_active = false;
    g_ov.editing_text_idx = -1;
    gtk_text_buffer_set_text(buf, "", 0);
    gtk_widget_hide(g_ov.text_view);
    gtk_widget_grab_focus(g_ov.area);
    gtk_widget_queue_draw(g_ov.area);
}

static void open_text_entry(double x, double y, int edit_idx) {
    commit_text_entry();
    g_ov.text_active = true;
    g_ov.editing_text_idx = edit_idx;
    g_ov.text_x = x;
    g_ov.text_y = y;

    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view));
    if (edit_idx >= 0 && edit_idx < g_ov.annots.count) {
        Annotation *ea = &g_ov.annots.items[edit_idx];
        g_ov.cur_color = ea->color;
        g_ov.font_size = ea->font_size > 0 ? ea->font_size : 19;
        g_ov.text_x = ea->x1;
        g_ov.text_y = ea->y1;
        gtk_text_buffer_set_text(buf, ea->text ? ea->text : "", -1);
    } else {
        gtk_text_buffer_set_text(buf, "", 0);
    }

    apply_text_view_css();
    resize_text_view_to_content();
    int px = (int)g_ov.text_x, py = (int)g_ov.text_y;
    if (px > g_ov.screen_bounds.w - 140) px = g_ov.screen_bounds.w - 140;
    if (py > g_ov.screen_bounds.h - 48) py = g_ov.screen_bounds.h - 48;
    if (px < 4) px = 4;
    if (py < 4) py = 4;
    gtk_fixed_move(GTK_FIXED(g_ov.fixed), g_ov.text_view, px, py);
    gtk_widget_show(g_ov.text_view);
    gtk_widget_grab_focus(g_ov.text_view);
    overlay_set_cursor("text");
    gtk_widget_queue_draw(g_ov.area);
}

static void layout_toolbar(void) {
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) {
        g_ov.tb.visible = false; g_ov.sb.visible = false; return;
    }
    int total_w = 18;
    for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
        if (!tb_btn_hidden(PRIMARY_TB[i].id)) total_w += PRIMARY_TB[i].width;
    }
    int tb_h = 44, sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    int tx = g_ov.sel.x + g_ov.sel.w - total_w;
    if (tx < 6) tx = 6;
    if (tx + total_w > sw - 6) tx = sw - total_w - 6;

    int ty = g_ov.sel.y + g_ov.sel.h + 12;
    int need_sb = subbar_should_show();
    int sb_h = 42;
    int total_below = tb_h + (need_sb ? (sb_h + 8) : 0);
    if (ty + total_below > sh - 6) {
        ty = g_ov.sel.y - tb_h - 12;
        if (ty < 6) ty = g_ov.sel.y + g_ov.sel.h - tb_h - 12;
        if (ty < 6) ty = 6;
    }

    g_ov.tb.x = tx; g_ov.tb.y = ty; g_ov.tb.w = total_w; g_ov.tb.h = tb_h;
    g_ov.tb.visible = true;
    int cx = tx + 9;
    for (int i = 0; i < BTN_COUNT; i++) g_ov.tb.btns[i] = (TbBtn){0, true, 0, 0, 0, 0, NULL};
    for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
        if (tb_btn_hidden(PRIMARY_TB[i].id)) {
            g_ov.tb.btns[i] = (TbBtn){ PRIMARY_TB[i].id, true, 0, 0, 0, 0, NULL };
            continue;
        }
        g_ov.tb.btns[i] = (TbBtn){ PRIMARY_TB[i].id, PRIMARY_TB[i].is_sep, cx, ty + 5,
                                   PRIMARY_TB[i].width, tb_h - 10, PRIMARY_TB[i].tip };
        cx += PRIMARY_TB[i].width;
    }

    if (need_sb) {
        ToolType st = active_style_tool();
        int sb_w = 368;
        if (st == TOOL_TEXT) sb_w = 524;
        else if (st == TOOL_MOSAIC || st == TOOL_BLUR) sb_w = 606;
        else if (st == TOOL_LINE || st == TOOL_ARROW || st == TOOL_POLYLINE || st == TOOL_CURVE_ARROW) sb_w = 422;
        else if (st == TOOL_HIGHLIGHTER) sb_w = 398;
        if (sb_w > sw - 12) sb_w = sw - 12;
        int sx = tx;
        if (sx + sb_w > sw - 6) sx = sw - sb_w - 6;
        int sy = ty + tb_h + 6;
        if (sy + sb_h > sh - 6) sy = ty - sb_h - 6;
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
        if (fabs(mx - h[i].x) <= 8.0 && fabs(my - h[i].y) <= 8.0) return i;
    }
    /* Full border edge hit-testing (±4px) */
    int x1 = g_ov.sel.x, y1 = g_ov.sel.y;
    int x2 = x1 + g_ov.sel.w, y2 = y1 + g_ov.sel.h;
    if (mx >= x1 && mx <= x2 && abs(my - y1) <= 4) return 1;
    if (mx >= x1 && mx <= x2 && abs(my - y2) <= 4) return 5;
    if (my >= y1 && my <= y2 && abs(mx - x1) <= 4) return 7;
    if (my >= y1 && my <= y2 && abs(mx - x2) <= 4) return 3;
    return -1;
}

static gboolean overlay_anim_tick(gpointer d) {
    (void)d;
    if (!g_app.overlay_active || !g_ov.area) { g_ov.anim_timer_id = 0; return G_SOURCE_REMOVE; }
    bool busy = false;

    /* Gliding smart-element hover outline */
    if (!g_ov.has_sel && g_ov.hover_win.w >= 2 && g_ov.hover_win.h >= 2) {
        if (!g_ov.anim_hover_init) {
            g_ov.anim_hx = g_ov.hover_win.x; g_ov.anim_hy = g_ov.hover_win.y;
            g_ov.anim_hw = g_ov.hover_win.w; g_ov.anim_hh = g_ov.hover_win.h;
            g_ov.anim_hover_init = true;
        } else {
            double k = 0.48;
            double dx = g_ov.hover_win.x - g_ov.anim_hx, dy = g_ov.hover_win.y - g_ov.anim_hy;
            double dw = g_ov.hover_win.w - g_ov.anim_hw, dh = g_ov.hover_win.h - g_ov.anim_hh;
            if (fabs(dx) > 0.4 || fabs(dy) > 0.4 || fabs(dw) > 0.4 || fabs(dh) > 0.4) {
                g_ov.anim_hx += dx * k; g_ov.anim_hy += dy * k;
                g_ov.anim_hw += dw * k; g_ov.anim_hh += dh * k;
                busy = true;
            } else {
                g_ov.anim_hx = g_ov.hover_win.x; g_ov.anim_hy = g_ov.hover_win.y;
                g_ov.anim_hw = g_ov.hover_win.w; g_ov.anim_hh = g_ov.hover_win.h;
            }
        }
    } else {
        g_ov.anim_hover_init = false;
    }

    /* Smooth slide+fade for primary toolbar, subbar, and More popover */
    double tb_tgt = (g_ov.has_sel && !g_ov.hide_toolbar && g_ov.sel.w >= 8 && g_ov.sel.h >= 8) ? 1.0 : 0.0;
    double sb_tgt = (tb_tgt > 0.5 && subbar_should_show()) ? 1.0 : 0.0;
    double mr_tgt = (tb_tgt > 0.5 && g_ov.more_open) ? 1.0 : 0.0;
    if (fabs(tb_tgt - g_ov.anim_tb_t) > 0.005) { g_ov.anim_tb_t += (tb_tgt - g_ov.anim_tb_t) * 0.36; busy = true; }
    else g_ov.anim_tb_t = tb_tgt;
    if (fabs(sb_tgt - g_ov.anim_sb_t) > 0.005) { g_ov.anim_sb_t += (sb_tgt - g_ov.anim_sb_t) * 0.36; busy = true; }
    else g_ov.anim_sb_t = sb_tgt;
    if (fabs(mr_tgt - g_ov.anim_more_t) > 0.005) { g_ov.anim_more_t += (mr_tgt - g_ov.anim_more_t) * 0.38; busy = true; }
    else g_ov.anim_more_t = mr_tgt;

    /* Sliding toolbar hover pill */
    if (!g_ov.more_open && g_ov.tb.visible && g_ov.tb.hover_idx >= 0 && g_ov.tb.hover_idx < PRIMARY_TB_COUNT) {
        TbBtn *hb = &g_ov.tb.btns[g_ov.tb.hover_idx];
        double tx = hb->x + 1.0, tw = hb->w - 2.0;
        if (g_ov.anim_hp_a < 0.05) { g_ov.anim_hp_x = tx; g_ov.anim_hp_w = tw; }
        double dx = tx - g_ov.anim_hp_x, dw = tw - g_ov.anim_hp_w, da = 1.0 - g_ov.anim_hp_a;
        if (fabs(dx) > 0.4 || fabs(dw) > 0.4 || fabs(da) > 0.008) {
            g_ov.anim_hp_x += dx * 0.38; g_ov.anim_hp_w += dw * 0.38; g_ov.anim_hp_a += da * 0.38; busy = true;
        } else { g_ov.anim_hp_x = tx; g_ov.anim_hp_w = tw; g_ov.anim_hp_a = 1.0; }
    } else if (g_ov.anim_hp_a > 0.008) {
        g_ov.anim_hp_a *= 0.65;
        busy = true;
    } else {
        g_ov.anim_hp_a = 0.0;
    }

    /* Silky damped 13x13 loupe position */
    {
        int grid = 13, zoom = 12, box = grid * zoom, info_h = 60, pad = 18;
        int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
        double mlx = g_ov.mx + pad, mly = g_ov.my + pad;
        if (mlx + box + 8 > sw) mlx = g_ov.mx - box - pad;
        if (mly + box + info_h + 8 > sh) mly = g_ov.my - box - info_h - pad;
        if (mlx < 4) mlx = 4;
        if (mly < 4) mly = 4;
        if (!g_ov.anim_mag_init) {
            g_ov.anim_mag_x = mlx; g_ov.anim_mag_y = mly; g_ov.anim_mag_init = true;
        } else {
            double dx = mlx - g_ov.anim_mag_x, dy = mly - g_ov.anim_mag_y;
            if (fabs(dx) > 0.4 || fabs(dy) > 0.4) {
                g_ov.anim_mag_x += dx * 0.48; g_ov.anim_mag_y += dy * 0.48; busy = true;
            } else { g_ov.anim_mag_x = mlx; g_ov.anim_mag_y = mly; }
        }
    }

    gtk_widget_queue_draw(g_ov.area);
    if (!busy) { g_ov.anim_timer_id = 0; return G_SOURCE_REMOVE; }
    return G_SOURCE_CONTINUE;
}

static void overlay_ensure_anim(void) {
    if (g_app.overlay_active && !g_ov.anim_timer_id) {
        g_ov.anim_timer_id = g_timeout_add(16, overlay_anim_tick, NULL);
    }
}

static void close_overlay(void) {
    if (!g_app.overlay_active) return;
    g_app.overlay_active = false;
    /* Invalidate any in-flight async detect/QR worker results */
    g_ov.overlay_gen = ++g_ov_gen_seq;
    g_ov.qr_req_gen = ++g_qr_gen_seq;
    g_ov.text_active = false;
    g_ov.editing_text_idx = -1;
    if (g_ov.anim_timer_id) { g_source_remove(g_ov.anim_timer_id); g_ov.anim_timer_id = 0; }
    if (g_ov.grab_timer_id) { g_source_remove(g_ov.grab_timer_id); g_ov.grab_timer_id = 0; }
    if (g_ov.kbd_grabbed) {
        Display *dpy = capture_xdisplay();
        if (dpy) { XUngrabKeyboard(dpy, CurrentTime); XFlush(dpy); }
        g_ov.kbd_grabbed = false;
    }
    g_ov.cur_cursor = NULL;
    if (g_ov.win) {
        GdkWindow *gw = gtk_widget_get_window(g_ov.win);
        if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
        gtk_widget_destroy(g_ov.win);
        g_ov.win = NULL; g_ov.area = NULL; g_ov.fixed = NULL; g_ov.text_view = NULL;
    }
    annot_item_free(&g_ov.draft);
    g_ov.has_draft = false;
    g_ov.polyline_active = false;
    annot_clear(&g_ov.annots);
    free(g_ov.lasso_pts); g_ov.lasso_pts = NULL; g_ov.lasso_count = 0; g_ov.lasso_cap = 0;
    if (g_ov.bg) { cairo_surface_destroy(g_ov.bg); g_ov.bg = NULL; }
    if (g_ov.bg_dim) { cairo_surface_destroy(g_ov.bg_dim); g_ov.bg_dim = NULL; }
    if (g_ov.annot_cache) { cairo_surface_destroy(g_ov.annot_cache); g_ov.annot_cache = NULL; }
    g_ov.annot_cache_bg = NULL;
    g_ov.annot_cache_ver = 0;
    malloc_trim(0);
}

void overlay_cancel(void) { close_overlay(); }

static cairo_surface_t *bake_selection_with_shape(bool apply_beautify) {
    cairo_surface_t *out = annot_bake_ex(g_ov.bg, g_ov.sel, &g_ov.annots, false);
    if (!out) return NULL;
    if (g_ov.sel_shape != SEL_SHAPE_RECT) {
        Pt *rel = NULL;
        if (g_ov.sel_shape == SEL_SHAPE_FREEHAND && g_ov.lasso_count >= 3) {
            rel = malloc((size_t)g_ov.lasso_count * sizeof(Pt));
            if (rel) {
                for (int i = 0; i < g_ov.lasso_count; i++) {
                    rel[i].x = g_ov.lasso_pts[i].x - g_ov.sel.x;
                    rel[i].y = g_ov.lasso_pts[i].y - g_ov.sel.y;
                }
            }
        }
        cairo_surface_t *masked = surface_apply_shape_mask(
            out, g_ov.sel_shape, g_app.cfg.beautify_radius > 0 ? g_app.cfg.beautify_radius : 18,
            rel, g_ov.lasso_count);
        free(rel);
        cairo_surface_destroy(out);
        out = masked;
    }
    if (out && apply_beautify) {
        cairo_surface_t *b = surface_apply_beautify_ex(
            out, g_ov.beautify_preset, g_app.cfg.beautify_radius,
            g_app.cfg.beautify_shadow, g_app.cfg.beautify_padding,
            g_app.cfg.watermark_text[0] ? g_app.cfg.watermark_text : NULL);
        cairo_surface_destroy(out);
        out = b;
    }
    return out;
}

static gboolean delayed_longshot_cb(gpointer d) { Rect r = *(Rect *)d; free(d); longshot_start(r); return G_SOURCE_REMOVE; }
static gboolean delayed_recorder_cb(gpointer d) { Rect r = *(Rect *)d; free(d); recorder_start(r); return G_SOURCE_REMOVE; }
static gboolean delayed_live_pin_cb(gpointer d) { Rect r = *(Rect *)d; free(d); pin_create_live_region(r); return G_SOURCE_REMOVE; }
static gboolean delayed_watch_cb(gpointer d) { Rect r = *(Rect *)d; free(d); watch_start(r); return G_SOURCE_REMOVE; }

static void clone_annot_list(const AnnotList *src, AnnotList *dst, double dx, double dy) {
    annot_init(dst);
    dst->next_number = src->next_number;
    for (int i = 0; i < src->count; i++) {
        Annotation a = src->items[i];
        a.pts = NULL; a.pt_cap = 0;
        a.text = src->items[i].text ? strdup(src->items[i].text) : NULL;
        if (src->items[i].pt_count > 0 && src->items[i].pts) {
            a.pts = malloc((size_t)src->items[i].pt_count * sizeof(Pt));
            if (a.pts) {
                memcpy(a.pts, src->items[i].pts, (size_t)src->items[i].pt_count * sizeof(Pt));
                a.pt_cap = src->items[i].pt_count;
            } else a.pt_count = 0;
        }
        if (dx != 0.0 || dy != 0.0) annot_translate(&a, dx, dy);
        dst->items[dst->count++] = a;
    }
}

static void save_sidecar_relative(const char *saved_path, cairo_surface_t *raw_crop,
                                  Rect sel, const AnnotList *list, bool beautify, int bpreset) {
    if (!saved_path || !*saved_path || !raw_crop || !list || list->count == 0) return;
    AnnotList rel;
    clone_annot_list(list, &rel, -(double)sel.x, -(double)sel.y);
    annot_save_project_for_image(saved_path, raw_crop, &rel, beautify, bpreset);
    annot_clear(&rel);
}

static void finish_export(CopyMode mode) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    Rect sel = g_ov.sel;
    bool has_ann = g_ov.annots.count > 0;
    bool bfy = g_ov.beautify;
    int bp = g_ov.beautify_preset;
    cairo_surface_t *raw_crop = has_ann ? surface_crop(g_ov.bg, sel) : NULL;
    cairo_surface_t *baked = bake_selection_with_shape(g_ov.beautify);
    bool up = g_ov.upscale_2x;
    AnnotList acopy; annot_init(&acopy);
    if (has_ann) clone_annot_list(&g_ov.annots, &acopy, 0, 0);
    close_overlay();
    if (baked) {
        char saved[PATH_MAX] = {0};
        clipboard_export_surface(baked, mode, up, saved, sizeof(saved));
        if (has_ann && saved[0] && raw_crop) save_sidecar_relative(saved, raw_crop, sel, &acopy, bfy, bp);
        cairo_surface_destroy(baked);
    }
    if (raw_crop) cairo_surface_destroy(raw_crop);
    annot_clear(&acopy);
}

typedef struct { char path[PATH_MAX]; int w, h; } OvActPayload;
static void ov_act_item_cb(GtkMenuItem *mi, gpointer d) {
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(mi), "act-idx"));
    OvActPayload *pl = d;
    if (pl && idx >= 0) actions_run_on_file(idx, pl->path, pl->w, pl->h);
}
static void ov_act_edit_cb(GtkMenuItem *mi, gpointer d) { (void)mi; (void)d; actions_show_editor(NULL); }
static void ov_act_deactivate_cb(GtkMenuShell *ms, gpointer d) {
    (void)ms;
    free(d);
}
static void finish_custom_action_menu(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    g_last_sel = g_ov.sel;
    cairo_surface_t *baked = bake_selection_with_shape(g_ov.beautify);
    bool up = g_ov.upscale_2x;
    /* Release XGrabKeyboard via close_overlay() before popping GTK menu */
    close_overlay();
    if (!baked) return;
    cairo_surface_t *out = up ? surface_upscale_2x_crisp(baked) : surface_clone_preserve(baked);
    int dpi = up ? 192 : 96;
    cairo_surface_destroy(baked);
    if (!out) return;
    config_ensure_dirs(&g_app.cfg);
    OvActPayload *pl = calloc(1, sizeof(OvActPayload));
    pl->w = cairo_image_surface_get_width(out);
    pl->h = cairo_image_surface_get_height(out);
    const char *fmt = g_app.cfg.save_format[0] ? g_app.cfg.save_format : "png";
    expand_filename_template(pl->path, sizeof(pl->path), g_app.cfg.save_dir, g_app.cfg.filename_tpl, pl->w, pl->h, fmt);
    if (!image_save_surface(out, pl->path, fmt, g_app.cfg.save_quality, g_app.cfg.png_level, dpi)) {
        cairo_surface_destroy(out); free(pl); return;
    }
    history_add(pl->path, pl->w, pl->h, 0);
    cairo_surface_destroy(out);

    GtkWidget *menu = gtk_menu_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(menu), "sholuna-dark");
    int ac = actions_count();
    for (int i = 0; i < ac; i++) {
        GtkWidget *mi = gtk_menu_item_new_with_label(actions_get(i)->name);
        g_object_set_data(G_OBJECT(mi), "act-idx", GINT_TO_POINTER(i));
        g_signal_connect(mi, "activate", G_CALLBACK(ov_act_item_cb), pl);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }
    if (ac > 0) gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *me = gtk_menu_item_new_with_label("编辑自定义动作...");
    g_signal_connect(me, "activate", G_CALLBACK(ov_act_edit_cb), NULL);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), me);
    g_signal_connect(menu, "deactivate", G_CALLBACK(ov_act_deactivate_cb), pl);
    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), NULL);
}

static void finish_quick_save(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    g_last_sel = g_ov.sel;
    Rect sel = g_ov.sel;
    bool has_ann = g_ov.annots.count > 0;
    bool bfy = g_ov.beautify;
    int bp = g_ov.beautify_preset;
    cairo_surface_t *raw_crop = has_ann ? surface_crop(g_ov.bg, sel) : NULL;
    cairo_surface_t *baked = bake_selection_with_shape(g_ov.beautify);
    bool up = g_ov.upscale_2x;
    AnnotList acopy; annot_init(&acopy);
    if (has_ann) clone_annot_list(&g_ov.annots, &acopy, 0, 0);
    close_overlay();
    if (!baked) { if (raw_crop) cairo_surface_destroy(raw_crop); annot_clear(&acopy); return; }
    cairo_surface_t *out = up ? surface_upscale_2x_crisp(baked) : surface_clone_preserve(baked);
    int dpi = up ? 192 : 96;
    cairo_surface_destroy(baked);
    if (!out) { if (raw_crop) cairo_surface_destroy(raw_crop); annot_clear(&acopy); return; }
    config_ensure_dirs(&g_app.cfg);
    const char *fmt = g_app.cfg.save_format[0] ? g_app.cfg.save_format : "png";
    char path[PATH_MAX];
    int ow = cairo_image_surface_get_width(out), oh = cairo_image_surface_get_height(out);
    expand_filename_template(path, sizeof(path), g_app.cfg.save_dir, g_app.cfg.filename_tpl, ow, oh, fmt);
    if (image_save_surface(out, path, fmt, g_app.cfg.save_quality, g_app.cfg.png_level, dpi)) {
        if (has_ann && raw_crop) save_sidecar_relative(path, raw_crop, sel, &acopy, bfy, bp);
        history_add(path, ow, oh, 0);
        sholuna_notify("Sholuna 快速保存", path);
    }
    cairo_surface_destroy(out);
    if (raw_crop) cairo_surface_destroy(raw_crop);
    annot_clear(&acopy);
}

static void finish_save_dialog(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    Rect sel = g_ov.sel;
    bool has_ann = g_ov.annots.count > 0;
    bool bfy = g_ov.beautify;
    int bp = g_ov.beautify_preset;
    cairo_surface_t *raw_crop = surface_crop(g_ov.bg, sel);
    cairo_surface_t *baked = bake_selection_with_shape(g_ov.beautify);
    bool up = g_ov.upscale_2x;
    AnnotList acopy; annot_init(&acopy);
    if (has_ann) clone_annot_list(&g_ov.annots, &acopy, 0, 0);
    close_overlay();
    if (!baked) { if (raw_crop) cairo_surface_destroy(raw_crop); annot_clear(&acopy); return; }
    cairo_surface_t *out = up ? surface_upscale_2x_crisp(baked) : surface_clone_preserve(baked);
    int dpi = up ? 192 : 96;
    cairo_surface_destroy(baked);
    if (!out) { if (raw_crop) cairo_surface_destroy(raw_crop); annot_clear(&acopy); return; }

    config_ensure_dirs(&g_app.cfg);
    int ow = cairo_image_surface_get_width(out), oh = cairo_image_surface_get_height(out);
    const char *fmt = g_app.cfg.save_format[0] ? g_app.cfg.save_format : "png";
    char def_path[PATH_MAX];
    expand_filename_template(def_path, sizeof(def_path), g_app.cfg.save_dir, g_app.cfg.filename_tpl, ow, oh, fmt);
    char *slash = strrchr(def_path, '/');

    GtkWidget *dlg = gtk_file_chooser_dialog_new(
        "保存截图 (PNG / SVG矢量 / JPG / WebP / AVIF / BMP / PDF)", NULL, GTK_FILE_CHOOSER_ACTION_SAVE,
        "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), g_app.cfg.save_dir);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), slash ? slash + 1 : "Sholuna.png");

    static const struct { const char *name; const char *pat; } flts[] = {
        {"PNG 无损图像 (*.png)", "*.png"},
        {"SVG 矢量标注工程 (*.svg)", "*.svg"},
        {"JPEG 图像 (*.jpg)", "*.jpg"},
        {"WebP 图像 (*.webp)", "*.webp"},
        {"AVIF 图像 (*.avif)", "*.avif"},
        {"BMP 位图 (*.bmp)", "*.bmp"},
        {"PDF 文档 (*.pdf)", "*.pdf"},
    };
    for (size_t i = 0; i < sizeof(flts) / sizeof(flts[0]); i++) {
        GtkFileFilter *ff = gtk_file_filter_new();
        gtk_file_filter_set_name(ff, flts[i].name);
        gtk_file_filter_add_pattern(ff, flts[i].pat);
        gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(dlg), ff);
    }

    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *chosen = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        bool ok = false;
        if (chosen) {
            const char *dot = strrchr(chosen, '.');
            if (dot && strcasecmp(dot, ".svg") == 0 && raw_crop) {
                AnnotList rel;
                clone_annot_list(&acopy, &rel, -(double)sel.x, -(double)sel.y);
                ok = image_save_svg_annotated(raw_crop, &rel, chosen);
                annot_clear(&rel);
            } else {
                ok = image_save_surface(out, chosen, NULL, g_app.cfg.save_quality, g_app.cfg.png_level, dpi);
                if (ok && has_ann && raw_crop) save_sidecar_relative(chosen, raw_crop, sel, &acopy, bfy, bp);
            }
            if (ok) {
                history_add(chosen, ow, oh, 0);
                clipboard_copy_smart_file(chosen);
                sholuna_notify("Sholuna 已保存", chosen);
            }
        }
        g_free(chosen);
    }
    gtk_widget_destroy(dlg);
    cairo_surface_destroy(out);
    if (raw_crop) cairo_surface_destroy(raw_crop);
    annot_clear(&acopy);
}

static void finish_pin(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    Rect r = g_ov.sel;
    cairo_surface_t *baked = bake_selection_with_shape(g_ov.beautify);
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

static void finish_formula(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) return;
    cairo_surface_t *baked = annot_bake(g_ov.bg, g_ov.sel, &g_ov.annots);
    close_overlay();
    if (baked) { ai_formula_run_on_surface(baked); cairo_surface_destroy(baked); }
}

static void finish_table(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) return;
    cairo_surface_t *baked = annot_bake(g_ov.bg, g_ov.sel, &g_ov.annots);
    close_overlay();
    if (baked) { ai_table_run_on_surface(baked); cairo_surface_destroy(baked); }
}

static bool word_is_sensitive_pii(const char *s) {
    if (!s || !*s) return false;
    if (strchr(s, '@') && strchr(s, '.')) return true;
    int digits = 0, dots = 0;
    for (const char *p = s; *p; p++) {
        if (isdigit((unsigned char)*p)) digits++;
        else if (*p == '.') dots++;
    }
    if (digits >= 11) return true; /* phone / ID / card */
    if (dots == 3 && digits >= 4 && digits <= 12) return true; /* IPv4 */
    return false;
}

static void run_auto_mosaic_pii(void) {
    if (!g_ov.has_sel || g_ov.sel.w < 16 || g_ov.sel.h < 16) return;
    cairo_surface_t *crop = surface_crop(g_ov.bg, g_ov.sel);
    if (!crop) return;
    OcrWordList wl;
    int masked = 0;
    if (ocr_extract_words_sync(crop, &wl)) {
        for (int i = 0; i < wl.count; i++) {
            if (word_is_sensitive_pii(wl.words[i].text)) {
                Annotation a = {0};
                a.type = TOOL_MOSAIC;
                a.strength = g_ov.mosaic_strength > 0 ? g_ov.mosaic_strength : 4;
                a.thickness = 4.0;
                a.x1 = g_ov.sel.x + wl.words[i].x - 2;
                a.y1 = g_ov.sel.y + wl.words[i].y - 2;
                a.x2 = a.x1 + wl.words[i].w + 4;
                a.y2 = a.y1 + wl.words[i].h + 4;
                annot_push(&g_ov.annots, &a);
                masked++;
            }
        }
        ocr_words_free(&wl);
    }
    cairo_surface_destroy(crop);
    char msg[96];
    if (masked > 0) snprintf(msg, sizeof(msg), "已自动打码 %d 处手机号/邮箱/IP/证件号", masked);
    else snprintf(msg, sizeof(msg), "未检测到手机号/邮箱/IP，可手动拉框或画笔打码");
    sholuna_notify("Sholuna 自动马赛克", msg);
    gtk_widget_queue_draw(g_ov.area);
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

static void finish_ai_ask(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 8 || g_ov.sel.h < 8) return;
    cairo_surface_t *baked = annot_bake(g_ov.bg, g_ov.sel, &g_ov.annots);
    close_overlay();
    if (baked) { ai_ask_run_on_surface(baked); cairo_surface_destroy(baked); }
}

static void finish_watch(void) {
    commit_text_entry();
    if (!g_ov.has_sel || g_ov.sel.w < 16 || g_ov.sel.h < 16) return;
    Rect *rp = malloc(sizeof(Rect)); *rp = g_ov.sel;
    close_overlay();
    g_timeout_add(90, delayed_watch_cb, rp);
}

static void run_ai_smart_redact(void) {
    if (!g_ov.has_sel || g_ov.sel.w < 16 || g_ov.sel.h < 16) return;
    cairo_surface_t *crop = surface_crop(g_ov.bg, g_ov.sel);
    if (!crop) return;
    sholuna_notify("Sholuna AI 脱敏", "正在调用本地视觉模型识别隐私文本...");
    OcrWordList wl;
    int masked = 0;
    if (ocr_extract_words_sync(crop, &wl)) {
        Rect rects[64];
        int nr = ai_smart_redact_surface_sync(crop, &wl, rects, 64);
        for (int i = 0; i < nr; i++) {
            Annotation a = {0};
            a.type = TOOL_MOSAIC;
            a.strength = g_ov.mosaic_strength > 0 ? g_ov.mosaic_strength : 4;
            a.thickness = 4.0;
            a.x1 = g_ov.sel.x + rects[i].x;
            a.y1 = g_ov.sel.y + rects[i].y;
            a.x2 = a.x1 + rects[i].w;
            a.y2 = a.y1 + rects[i].h;
            annot_push(&g_ov.annots, &a);
            masked++;
        }
        ocr_words_free(&wl);
    }
    cairo_surface_destroy(crop);
    char msg[96];
    snprintf(msg, sizeof(msg), masked > 0 ? "AI 已智能脱敏打码 %d 处隐私字段" : "未识别到需脱敏的敏感字段", masked);
    sholuna_notify("Sholuna AI 脱敏", msg);
    gtk_widget_queue_draw(g_ov.area);
}

static void finish_qr_action(void) {
    run_qr_check_sync();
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
    bool dk = theme_is_dark();
    cairo_save(cr);
    if (active) {
        if (dk) cairo_set_source_rgb(cr, 0.22, 0.74, 0.97);
        else cairo_set_source_rgb(cr, 0.15, 0.39, 0.92);
    } else if (id == BTN_DONE) {
        cairo_set_source_rgb(cr, dk ? 0.24 : 0.06, dk ? 0.85 : 0.65, dk ? 0.48 : 0.42);
    } else if (id == BTN_CANCEL) {
        cairo_set_source_rgb(cr, dk ? 0.95 : 0.88, dk ? 0.36 : 0.22, dk ? 0.36 : 0.28);
    } else if (dk) {
        cairo_set_source_rgba(cr, 0.94, 0.95, 0.97, 0.95);
    } else {
        cairo_set_source_rgba(cr, 0.12, 0.16, 0.23, 0.94);
    }

    cairo_set_line_width(cr, 1.7);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_new_path(cr);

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
        case BTN_POLYLINE:
            cairo_move_to(cr, cx - 6, cy + 4); cairo_line_to(cr, cx - 1, cy - 4);
            cairo_line_to(cr, cx + 2, cy + 3); cairo_line_to(cr, cx + 6, cy - 4); cairo_stroke(cr); break;
        case BTN_ARROW:
            cairo_move_to(cr, cx - 6, cy + 5); cairo_line_to(cr, cx + 5, cy - 5); cairo_stroke(cr);
            cairo_move_to(cr, cx, cy - 5); cairo_line_to(cr, cx + 5, cy - 5); cairo_line_to(cr, cx + 5, cy); cairo_stroke(cr); break;
        case BTN_CURVE_ARROW:
            cairo_move_to(cr, cx - 6, cy + 4); cairo_curve_to(cr, cx - 3, cy - 5, cx + 2, cy - 5, cx + 5, cy + 2); cairo_stroke(cr);
            cairo_move_to(cr, cx + 1, cy + 1); cairo_line_to(cr, cx + 5, cy + 2); cairo_line_to(cr, cx + 6, cy - 2); cairo_stroke(cr); break;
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
            cairo_set_font_size(cr, 8.2); cairo_move_to(cr, cx - 9, cy + 3); cairo_show_text(cr, "OCR"); break;
        case BTN_FORMULA:
            cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 12); cairo_move_to(cr, cx - 4.5, cy + 4.5); cairo_show_text(cr, "∑"); break;
        case BTN_TABLE:
            cairo_rectangle(cr, cx - 5.5, cy - 5, 11, 10); cairo_stroke(cr);
            cairo_move_to(cr, cx - 5.5, cy - 1); cairo_line_to(cr, cx + 5.5, cy - 1);
            cairo_move_to(cr, cx, cy - 5); cairo_line_to(cr, cx, cy + 5); cairo_stroke(cr); break;
        case BTN_TRANSLATE:
            cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 11); cairo_move_to(cr, cx - 5.5, cy + 4); cairo_show_text(cr, "译"); break;
        case BTN_AI_ASK:
            cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 9.2); cairo_move_to(cr, cx - 5.5, cy + 3.5); cairo_show_text(cr, "AI"); break;
        case BTN_MEASURE:
            cairo_rectangle(cr, cx - 6, cy - 3.5, 12, 7); cairo_stroke(cr);
            cairo_move_to(cr, cx - 2.5, cy - 3.5); cairo_line_to(cr, cx - 2.5, cy);
            cairo_move_to(cr, cx + 1, cy - 3.5); cairo_line_to(cr, cx + 1, cy - 1);
            cairo_move_to(cr, cx + 4, cy - 3.5); cairo_line_to(cr, cx + 4, cy); cairo_stroke(cr); break;
        case BTN_WATCH:
            cairo_arc(cr, cx, cy, 5.5, 0, 2 * M_PI); cairo_stroke(cr);
            cairo_set_source_rgb(cr, 0.14, 0.85, 0.48);
            cairo_arc(cr, cx, cy, 2.3, 0, 2 * M_PI); cairo_fill(cr); break;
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
        case BTN_ACTIONS:
            cairo_set_line_width(cr, 1.5);
            cairo_move_to(cr, cx + 1.5, cy - 6); cairo_line_to(cr, cx - 3.5, cy + 0.5);
            cairo_line_to(cr, cx + 0.5, cy + 0.5); cairo_line_to(cr, cx - 1.5, cy + 6);
            cairo_stroke(cr); break;
        case BTN_PIN:
            cairo_move_to(cr, cx, cy + 6.5); cairo_line_to(cr, cx, cy + 1);
            cairo_move_to(cr, cx - 4.5, cy + 1); cairo_line_to(cr, cx + 4.5, cy + 1);
            cairo_line_to(cr, cx + 2.5, cy - 5); cairo_line_to(cr, cx - 2.5, cy - 5);
            cairo_close_path(cr); cairo_stroke(cr); break;
        case BTN_SAVE:
            cairo_move_to(cr, cx, cy - 5.5); cairo_line_to(cr, cx, cy + 2.5);
            cairo_move_to(cr, cx - 3.5, cy - 1); cairo_line_to(cr, cx, cy + 2.5); cairo_line_to(cr, cx + 3.5, cy - 1);
            cairo_move_to(cr, cx - 5.5, cy + 5.5); cairo_line_to(cr, cx + 5.5, cy + 5.5); cairo_stroke(cr); break;
        case BTN_DONE:
            cairo_set_line_width(cr, 2.2); cairo_move_to(cr, cx - 5.5, cy + 0.5);
            cairo_line_to(cr, cx - 1.5, cy + 4.5); cairo_line_to(cr, cx + 6, cy - 4); cairo_stroke(cr); break;
        case BTN_CANCEL:
            cairo_set_line_width(cr, 2.0); cairo_move_to(cr, cx - 4.5, cy - 4.5); cairo_line_to(cr, cx + 4.5, cy + 4.5);
            cairo_move_to(cr, cx + 4.5, cy - 4.5); cairo_line_to(cr, cx - 4.5, cy + 4.5); cairo_stroke(cr); break;
        case BTN_MORE:
            cairo_arc(cr, cx - 5, cy, 1.5, 0, 2 * M_PI); cairo_fill(cr);
            cairo_arc(cr, cx,     cy, 1.5, 0, 2 * M_PI); cairo_fill(cr);
            cairo_arc(cr, cx + 5, cy, 1.5, 0, 2 * M_PI); cairo_fill(cr);
            if (has_active_more_item()) {
                cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
                cairo_arc(cr, cx + 7.5, cy - 7.5, 2.6, 0, 2 * M_PI); cairo_fill(cr);
            }
            break;
        default: break;
    }
    cairo_restore(cr);
}

static void draw_magnifier(cairo_t *cr) {
    if (g_ov.mag_hidden && g_ov.mode != OVERLAY_COLOR) return;
    if (!g_app.cfg.show_magnifier && g_ov.mode != OVERLAY_COLOR) return;
    if (g_ov.has_sel && g_ov.drag == DRAG_NONE && g_ov.mode != OVERLAY_COLOR) return;
    if (g_ov.drag == DRAG_ANNOT || g_ov.drag == DRAG_MOVE_ANNOT) return;

    bool dk = theme_is_dark();
    int grid = 13, zoom = 12, box = grid * zoom, info_h = 60, pad = 18;
    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    double mlx = g_ov.mx + pad, mly = g_ov.my + pad;
    if (mlx + box + 8 > sw) mlx = g_ov.mx - box - pad;
    if (mly + box + info_h + 8 > sh) mly = g_ov.my - box - info_h - pad;
    if (mlx < 4) mlx = 4;
    if (mly < 4) mly = 4;
    int lx = (int)(g_ov.anim_mag_init ? g_ov.anim_mag_x : mlx);
    int ly = (int)(g_ov.anim_mag_init ? g_ov.anim_mag_y : mly);

    cairo_save(cr);
    round_rect_path(cr, lx - 4, ly + 4, box + 8, box + info_h + 8, 16);
    cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, dk ? 0.42 : 0.14);
    cairo_fill(cr);
    round_rect_path(cr, lx - 2, ly - 2, box + 4, box + info_h + 4, 14);
    if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.95);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.97);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.16 : 0.34);
    cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    cairo_save(cr);
    round_rect_path(cr, lx, ly, box, box, 11); cairo_clip(cr);
    cairo_translate(cr, lx, ly); cairo_scale(cr, zoom, zoom);
    cairo_set_source_surface(cr, g_ov.bg, -(g_ov.mx - grid / 2), -(g_ov.my - grid / 2));
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST);
    cairo_paint(cr);
    cairo_restore(cr);

    /* Subtle pixel grid */
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.06, dk ? 1.0 : 0.09, dk ? 1.0 : 0.16, dk ? 0.08 : 0.07);
    cairo_set_line_width(cr, 0.5);
    for (int i = 1; i < grid; i++) {
        cairo_move_to(cr, lx + i * zoom, ly); cairo_line_to(cr, lx + i * zoom, ly + box);
        cairo_move_to(cr, lx, ly + i * zoom); cairo_line_to(cr, lx + box, ly + i * zoom);
    }
    cairo_stroke(cr);

    /* Translucent moonlight crosshair bars + center pixel frame */
    int cpos = grid / 2;
    cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.22);
    cairo_rectangle(cr, lx, ly + cpos * zoom, box, zoom);
    cairo_rectangle(cr, lx + cpos * zoom, ly, zoom, box);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.95);
    cairo_set_line_width(cr, 1.5);
    cairo_rectangle(cr, lx + cpos * zoom, ly + cpos * zoom, zoom, zoom);
    cairo_stroke(cr);

    int r, g, b; get_pixel_rgb(g_ov.bg, g_ov.mx, g_ov.my, &r, &g, &b);
    char cstr[64], posstr[64];
    format_color(r, g, b, g_ov.color_fmt, cstr, sizeof(cstr));
    if (g_ov.has_sel) snprintf(posstr, sizeof(posstr), "%d×%d  (%d,%d)", g_ov.sel.w, g_ov.sel.h, g_ov.mx, g_ov.my);
    else snprintf(posstr, sizeof(posstr), "X:%d Y:%d", g_ov.mx, g_ov.my);

    cairo_set_source_rgb(cr, r / 255.0, g / 255.0, b / 255.0);
    round_rect_path(cr, lx + 6, ly + box + 7, 14, 14, 4);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.39, dk ? 1.0 : 0.45, dk ? 1.0 : 0.55, 0.45);
    cairo_set_line_width(cr, 0.9); cairo_stroke(cr);

    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = ov_font(OVF_MONO_B85);
    pango_layout_set_font_description(layout, fd);
    if (dk) cairo_set_source_rgb(cr, 0.97, 0.98, 1.0);
    else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
    pango_layout_set_text(layout, cstr, -1); cairo_move_to(cr, lx + 25, ly + box + 6); pango_cairo_show_layout(cr, layout);
    if (dk) cairo_set_source_rgba(cr, 0.78, 0.82, 0.88, 0.95);
    else cairo_set_source_rgba(cr, 0.28, 0.33, 0.41, 0.95);
    pango_layout_set_text(layout, posstr, -1); cairo_move_to(cr, lx + 6, ly + box + 24); pango_cairo_show_layout(cr, layout);
    pango_font_description_free(fd);
    PangoFontDescription *fd2 = ov_font(OVF_SANS_75);
    pango_layout_set_font_description(layout, fd2);
    if (dk) cairo_set_source_rgba(cr, 0.55, 0.60, 0.68, 0.92);
    else cairo_set_source_rgba(cr, 0.39, 0.45, 0.55, 0.95);
    pango_layout_set_text(layout, "C 取色 · Shift 切格式 · Alt 隐藏", -1);
    cairo_move_to(cr, lx + 6, ly + box + 41); pango_cairo_show_layout(cr, layout);
    pango_font_description_free(fd2); g_object_unref(layout);
    cairo_restore(cr);
}

static void draw_qr_banner(cairo_t *cr) {
    if (!g_ov.qr_found || !g_ov.has_sel) return;
    char short_txt[76];
    snprintf(short_txt, sizeof(short_txt), "%s: %.56s%s",
             g_ov.qr_is_barcode ? "条码" : "QR", g_ov.qr_text,
             strlen(g_ov.qr_text) > 56 ? "…" : "");

    PangoLayout *lo = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = ov_font(OVF_SANS_9);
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

    bool dk = theme_is_dark();
    g_ov.qr_bx = bx; g_ov.qr_by = by; g_ov.qr_bw = bw; g_ov.qr_bh = bh;
    round_rect_path(cr, bx, by, bw, bh, 14);
    if (dk) {
        cairo_set_source_rgba(cr, 0.08, 0.22, 0.16, 0.94); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.22, 0.85, 0.55, 0.85);
    } else {
        cairo_set_source_rgba(cr, 0.93, 0.99, 0.96, 0.97); cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.06, 0.73, 0.51, 0.75);
    }
    cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    if (dk) cairo_set_source_rgb(cr, 0.92, 0.99, 0.95);
    else cairo_set_source_rgb(cr, 0.02, 0.37, 0.27);
    cairo_move_to(cr, bx + 10, by + (bh - th) / 2);
    pango_cairo_show_layout(cr, lo);

    g_ov.qr_copy_x = bx + tw + 16; g_ov.qr_copy_w = copy_w;
    round_rect_path(cr, g_ov.qr_copy_x, by + 4, copy_w, bh - 8, 9);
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

static void draw_more_popover(cairo_t *cr) {
    g_ov.more_item_count = 0;
    if (!g_ov.more_open || !g_ov.tb.visible) return;
    int more_bx = g_ov.tb.x + g_ov.tb.w - 130;
    for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
        if (g_ov.tb.btns[i].id == BTN_MORE) {
            more_bx = g_ov.tb.btns[i].x + g_ov.tb.btns[i].w / 2;
            break;
        }
    }

    int g0_n = 0, g1_n = 0;
    for (int i = 0; i < MORE_ITEM_COUNT; i++) {
        if (tb_btn_hidden(MORE_ITEMS[i].id)) continue;
        if (MORE_ITEMS[i].group == 0) g0_n++; else g1_n++;
    }
    int rows0 = (g0_n + 1) / 2;
    int rows1 = (g1_n + 1) / 2;
    int pad = 10, col_w = 152, gap_x = 8, row_h = 32, hdr_h = 20;
    int pop_w = pad * 2 + col_w * 2 + gap_x;
    int pop_h = pad * 2 + hdr_h + rows0 * row_h + (rows0 > 0 && rows1 > 0 ? 10 : 0) +
                (rows1 > 0 ? (hdr_h + rows1 * row_h) : 0);

    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    int px = more_bx - pop_w / 2;
    if (px < 6) px = 6;
    if (px + pop_w > sw - 6) px = sw - pop_w - 6;
    int py = g_ov.tb.y + g_ov.tb.h + 10;
    if (g_ov.sb.visible && py < g_ov.sb.y + g_ov.sb.h + 8 && g_ov.sb.y > g_ov.tb.y)
        py = g_ov.sb.y + g_ov.sb.h + 10;
    if (py + pop_h > sh - 6) py = g_ov.tb.y - pop_h - 10;
    if (py < 6) py = 6;
    g_ov.more_rect = (Rect){px, py, pop_w, pop_h};

    bool dk = theme_is_dark();
    double t = g_ov.anim_more_t > 0.01 ? g_ov.anim_more_t : 1.0;
    double dy_off = (1.0 - t) * 8.0;

    cairo_save(cr);
    cairo_translate(cr, 0, dy_off);
    round_rect_path(cr, px - 2, py + 6, pop_w + 4, pop_h, 18);
    cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, (dk ? 0.36 : 0.13) * t); cairo_fill(cr);
    round_rect_path(cr, px, py, pop_w, pop_h, 16);
    if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.97 * t);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.97 * t);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, (dk ? 0.14 : 0.32) * t);
    cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    PangoLayout *lo = pango_cairo_create_layout(cr);
    PangoFontDescription *hfd = ov_font(OVF_SANS_B85);
    PangoFontDescription *lfd = ov_font(OVF_SANS_9);
    PangoFontDescription *kfd = ov_font(OVF_MONO_8);

    int cy = py + pad;
    for (int grp = 0; grp <= 1; grp++) {
        int gn = (grp == 0) ? g0_n : g1_n;
        if (gn == 0) continue;
        if (grp == 1 && rows0 > 0) {
            cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.09 : 0.24);
            cairo_move_to(cr, px + pad, cy + 2);
            cairo_line_to(cr, px + pop_w - pad, cy + 2);
            cairo_stroke(cr);
            cy += 10;
        }
        pango_layout_set_font_description(lo, hfd);
        pango_layout_set_text(lo, grp == 0 ? "进阶标注" : "AI 与效率", -1);
        if (dk) cairo_set_source_rgba(cr, 0.58, 0.64, 0.74, 0.95);
        else cairo_set_source_rgba(cr, 0.39, 0.45, 0.55, 0.95);
        cairo_move_to(cr, px + pad + 5, cy); pango_cairo_show_layout(cr, lo);
        cy += hdr_h;

        int col = 0;
        for (int i = 0; i < MORE_ITEM_COUNT; i++) {
            if (MORE_ITEMS[i].group != grp || tb_btn_hidden(MORE_ITEMS[i].id)) continue;
            int ix = px + pad + col * (col_w + gap_x);
            int iy = cy;
            int idx = g_ov.more_item_count;
            if (idx < 20) {
                g_ov.more_item_rects[idx] = (Rect){ix, iy, col_w, row_h - 3};
                g_ov.more_item_ids[idx] = MORE_ITEMS[i].id;
                g_ov.more_item_count++;
            }
            bool act = is_tb_item_active(MORE_ITEMS[i].id);
            bool hov = (idx == g_ov.more_hover_idx);
            if (act) {
                round_rect_path(cr, ix, iy, col_w, row_h - 3, 9);
                cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, dk ? 0.24 : 0.14); cairo_fill_preserve(cr);
                cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, dk ? 0.70 : 0.52); cairo_set_line_width(cr, 0.9); cairo_stroke(cr);
            } else if (hov) {
                round_rect_path(cr, ix, iy, col_w, row_h - 3, 9);
                if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.10);
                else cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.09);
                cairo_fill(cr);
            }
            draw_tb_icon(cr, MORE_ITEMS[i].id, ix + 15, iy + (row_h - 3) * 0.5, act);
            pango_layout_set_font_description(lo, lfd);
            pango_layout_set_text(lo, MORE_ITEMS[i].label, -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            if (dk) cairo_set_source_rgb(cr, act ? 1.0 : 0.92, act ? 1.0 : 0.95, act ? 1.0 : 0.98);
            else cairo_set_source_rgb(cr, act ? 0.11 : 0.12, act ? 0.31 : 0.16, act ? 0.85 : 0.23);
            cairo_move_to(cr, ix + 31, iy + (row_h - 3 - th) * 0.5); pango_cairo_show_layout(cr, lo);

            if (MORE_ITEMS[i].key[0]) {
                pango_layout_set_font_description(lo, kfd);
                pango_layout_set_text(lo, MORE_ITEMS[i].key, -1);
                int kw = 0, kh = 0; pango_layout_get_pixel_size(lo, &kw, &kh);
                if (dk) cairo_set_source_rgba(cr, 0.58, 0.64, 0.74, 0.85);
                else cairo_set_source_rgba(cr, 0.39, 0.45, 0.55, 0.88);
                cairo_move_to(cr, ix + col_w - kw - 8, iy + (row_h - 3 - kh) * 0.5);
                pango_cairo_show_layout(cr, lo);
            }
            col++;
            if (col >= 2) { col = 0; cy += row_h; }
        }
        if (col != 0) cy += row_h;
    }
    pango_font_description_free(hfd);
    pango_font_description_free(lfd);
    pango_font_description_free(kfd);
    g_object_unref(lo);
    cairo_restore(cr);
}

static void draw_toolbar_and_subbar(cairo_t *cr) {
    if (g_ov.hide_toolbar) { g_ov.tb.visible = false; g_ov.sb.visible = false; g_ov.more_open = false; return; }
    layout_toolbar();
    if (!g_ov.tb.visible) return;
    bool dk = theme_is_dark();
    double t_tb = g_ov.anim_tb_t > 0.01 ? g_ov.anim_tb_t : 1.0;
    double tb_dy = (1.0 - t_tb) * 8.0;

    cairo_save(cr);
    cairo_translate(cr, 0, tb_dy);
    /* Layered soft glass shadow */
    round_rect_path(cr, g_ov.tb.x - 2, g_ov.tb.y + 6, g_ov.tb.w + 4, g_ov.tb.h, 20);
    cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, (dk ? 0.30 : 0.12) * t_tb); cairo_fill(cr);
    round_rect_path(cr, g_ov.tb.x, g_ov.tb.y + 2, g_ov.tb.w, g_ov.tb.h, 18);
    cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, (dk ? 0.34 : 0.08) * t_tb); cairo_fill(cr);
    round_rect_path(cr, g_ov.tb.x, g_ov.tb.y, g_ov.tb.w, g_ov.tb.h, 18);
    if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.96 * t_tb);
    else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95 * t_tb);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, (dk ? 0.14 : 0.32) * t_tb);
    cairo_set_line_width(cr, 1.0); cairo_stroke(cr);

    /* Smooth sliding hover pill */
    if (!g_ov.more_open && g_ov.anim_hp_a > 0.02) {
        round_rect_path(cr, g_ov.anim_hp_x, g_ov.tb.y + 5, g_ov.anim_hp_w, g_ov.tb.h - 10, 11);
        if (dk) cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.12 * g_ov.anim_hp_a * t_tb);
        else cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.10 * g_ov.anim_hp_a * t_tb);
        cairo_fill(cr);
    }

    for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
        TbBtn *b = &g_ov.tb.btns[i];
        if (b->is_sep) {
            cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.14 : 0.28);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, b->x + b->w * 0.5, b->y + 7);
            cairo_line_to(cr, b->x + b->w * 0.5, b->y + b->h - 7); cairo_stroke(cr);
            continue;
        }
        bool active = is_tb_item_active(b->id);

        if (b->id == BTN_DONE) {
            round_rect_path(cr, b->x + 1, b->y + 2, b->w - 2, b->h - 4, 12);
            cairo_set_source_rgba(cr, 0.06, 0.73, 0.51, i == g_ov.tb.hover_idx ? 0.28 : (dk ? 0.22 : 0.14));
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 0.06, 0.73, 0.51, dk ? 0.62 : 0.55);
            cairo_set_line_width(cr, 1.0); cairo_stroke(cr);
        } else if (active) {
            round_rect_path(cr, b->x + 1, b->y + 1, b->w - 2, b->h - 2, 11);
            cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, dk ? 0.26 : 0.15);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, dk ? 0.68 : 0.52);
            cairo_set_line_width(cr, 1.0); cairo_stroke(cr);
        }
        draw_tb_icon(cr, b->id, b->x + b->w * 0.5, b->y + b->h * 0.5, active);
    }

    if (!g_ov.more_open && g_ov.tb.hover_idx >= 0 && g_ov.tb.hover_idx < PRIMARY_TB_COUNT) {
        TbBtn *hb = &g_ov.tb.btns[g_ov.tb.hover_idx];
        if (hb->tooltip) {
            PangoLayout *lo = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = ov_font(OVF_SANS_9);
            pango_layout_set_font_description(lo, fd);
            pango_layout_set_text(lo, hb->tooltip, -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            int hcx = hb->x + hb->w / 2;
            int px = hcx - (tw + 20) / 2;
            if (px < 6) px = 6;
            if (px + tw + 20 > g_ov.screen_bounds.w - 6) px = g_ov.screen_bounds.w - tw - 26;
            bool above = (g_ov.tb.y >= th + 22);
            int bh = th + 8;
            int py = above ? (g_ov.tb.y - bh - 9) : (g_ov.tb.y + g_ov.tb.h + 9);
            round_rect_path(cr, px, py + 2, tw + 20, bh, bh * 0.5);
            cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, dk ? 0.36 : 0.12); cairo_fill(cr);
            round_rect_path(cr, px, py, tw + 20, bh, bh * 0.5);
            if (dk) cairo_set_source_rgba(cr, 0.07, 0.09, 0.13, 0.96);
            else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.97);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.14 : 0.30);
            cairo_set_line_width(cr, 0.9); cairo_stroke(cr);
            double nx = hcx;
            if (nx < px + 14) nx = px + 14;
            if (nx > px + tw + 6) nx = px + tw + 6;
            cairo_move_to(cr, nx - 5, above ? (py + bh) : py);
            cairo_line_to(cr, nx,     above ? (py + bh + 5) : (py - 5));
            cairo_line_to(cr, nx + 5, above ? (py + bh) : py);
            cairo_close_path(cr);
            if (dk) cairo_set_source_rgba(cr, 0.07, 0.09, 0.13, 0.96);
            else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.97);
            cairo_fill(cr);
            if (dk) cairo_set_source_rgb(cr, 0.95, 0.97, 1.0);
            else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
            cairo_move_to(cr, px + 10, py + 4); pango_cairo_show_layout(cr, lo);
            pango_font_description_free(fd); g_object_unref(lo);
        }
    }

    if (g_ov.sb.visible) {
        double t_sb = g_ov.anim_sb_t > 0.01 ? g_ov.anim_sb_t : 1.0;
        double sb_dy = (1.0 - t_sb) * 6.0;
        cairo_save(cr);
        cairo_translate(cr, 0, sb_dy);
        ToolType st = active_style_tool();
        round_rect_path(cr, g_ov.sb.x - 1, g_ov.sb.y + 4, g_ov.sb.w + 2, g_ov.sb.h, 17);
        cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, (dk ? 0.30 : 0.11) * t_sb); cairo_fill(cr);
        round_rect_path(cr, g_ov.sb.x, g_ov.sb.y, g_ov.sb.w, g_ov.sb.h, 16);
        if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.96 * t_sb);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95 * t_sb);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, (dk ? 0.14 : 0.32) * t_sb);
        cairo_set_line_width(cr, 1); cairo_stroke(cr);

        double nx = g_ov.sb.x + 28;
        for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
            if (is_tb_item_active(g_ov.tb.btns[i].id) && g_ov.tb.btns[i].id != BTN_MORE &&
                g_ov.tb.btns[i].id != BTN_BEAUTIFY && g_ov.tb.btns[i].id != BTN_2X) {
                nx = g_ov.tb.btns[i].x + g_ov.tb.btns[i].w * 0.5;
                break;
            }
        }
        if (nx < g_ov.sb.x + 20) nx = g_ov.sb.x + 20;
        if (nx > g_ov.sb.x + g_ov.sb.w - 20) nx = g_ov.sb.x + g_ov.sb.w - 20;
        bool below = (g_ov.sb.y > g_ov.tb.y);
        cairo_move_to(cr, nx - 6, below ? g_ov.sb.y : g_ov.sb.y + g_ov.sb.h);
        cairo_line_to(cr, nx, below ? g_ov.sb.y - 5 : g_ov.sb.y + g_ov.sb.h + 5);
        cairo_line_to(cr, nx + 6, below ? g_ov.sb.y : g_ov.sb.y + g_ov.sb.h);
        cairo_close_path(cr);
        if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.96 * t_sb);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95 * t_sb);
        cairo_fill(cr);

        int dx = g_ov.sb.x + 20, cy = g_ov.sb.y + g_ov.sb.h / 2;
        if (st == TOOL_TEXT) {
            PangoLayout *lo = pango_cairo_create_layout(cr);
            PangoFontDescription *fd = ov_font(OVF_MONO_B9);
            pango_layout_set_font_description(lo, fd);
            round_rect_path(cr, g_ov.sb.x + 8, cy - 11, 20, 22, 8);
            if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
            cairo_fill(cr);
            pango_layout_set_text(lo, "−", -1);
            int mw = 0, mh = 0; pango_layout_get_pixel_size(lo, &mw, &mh);
            if (dk) cairo_set_source_rgb(cr, 0.94, 0.96, 1.0);
            else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
            cairo_move_to(cr, g_ov.sb.x + 8 + (20 - mw) * 0.5, cy - mh * 0.5); pango_cairo_show_layout(cr, lo);

            char fs_lbl[16]; snprintf(fs_lbl, sizeof(fs_lbl), "%dpx", g_ov.font_size);
            pango_layout_set_text(lo, fs_lbl, -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
            if (dk) cairo_set_source_rgba(cr, 0.90, 0.94, 1.0, 0.96);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.96);
            cairo_move_to(cr, g_ov.sb.x + 28 + (32 - tw) * 0.5, cy - th * 0.5); pango_cairo_show_layout(cr, lo);

            round_rect_path(cr, g_ov.sb.x + 60, cy - 11, 20, 22, 8);
            if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.12);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
            cairo_fill(cr);
            pango_layout_set_text(lo, "+", -1);
            pango_layout_get_pixel_size(lo, &mw, &mh);
            if (dk) cairo_set_source_rgb(cr, 0.94, 0.96, 1.0);
            else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
            cairo_move_to(cr, g_ov.sb.x + 60 + (20 - mw) * 0.5, cy - mh * 0.5); pango_cairo_show_layout(cr, lo);
            pango_font_description_free(fd); g_object_unref(lo);
        } else {
            for (int i = 0; i < 3; i++) {
                double rad = 3.0 + i * 2.2;
                bool sel = fabs(g_ov.thickness - THICKNESS_LEVELS[i]) < 0.8;
                if (sel) {
                    cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, dk ? 0.32 : 0.18);
                    cairo_arc(cr, dx + i * 24, cy, 11, 0, 2 * M_PI); cairo_fill(cr);
                }
                if (dk) cairo_set_source_rgba(cr, 0.92, 0.94, 0.97, sel ? 1.0 : 0.65);
                else cairo_set_source_rgba(cr, sel ? 0.15 : 0.28, sel ? 0.39 : 0.33, sel ? 0.92 : 0.41, sel ? 1.0 : 0.65);
                cairo_arc(cr, dx + i * 24, cy, rad, 0, 2 * M_PI); cairo_fill(cr);
            }
        }
        int sx = g_ov.sb.x + 86;
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.14 : 0.28);
        cairo_move_to(cr, sx, g_ov.sb.y + 10); cairo_line_to(cr, sx, g_ov.sb.y + g_ov.sb.h - 10); cairo_stroke(cr);

        int px0 = sx + 16;
        for (int i = 0; i < 9; i++) {
            int cx = px0 + i * 25;
            bool sel = (fabs(g_ov.cur_color.r - PALETTE[i].r) < 0.02 &&
                        fabs(g_ov.cur_color.g - PALETTE[i].g) < 0.02 &&
                        fabs(g_ov.cur_color.b - PALETTE[i].b) < 0.02);
            cairo_set_source_rgba(cr, PALETTE[i].r, PALETTE[i].g, PALETTE[i].b, 1.0);
            cairo_arc(cr, cx, cy, sel ? 8.8 : 7.0, 0, 2 * M_PI); cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, sel ? 0.23 : (dk ? 1.0 : 0.58),
                                  sel ? 0.51 : (dk ? 1.0 : 0.64),
                                  sel ? 0.96 : (dk ? 1.0 : 0.72),
                                  sel ? 1.0 : 0.45);
            cairo_set_line_width(cr, sel ? 2.2 : 1.0); cairo_stroke(cr);
        }
        if (st == TOOL_RECT || st == TOOL_ELLIPSE || st == TOOL_SPOTLIGHT || st == TOOL_MAGNIFIER) {
            int fx = g_ov.sb.x + g_ov.sb.w - 32;
            round_rect_path(cr, fx, cy - 11, 22, 22, 8);
            if (g_ov.filled) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.92);
            else if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.16);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
            cairo_fill(cr);
            if (g_ov.filled || dk) cairo_set_source_rgb(cr, 1, 1, 1);
            else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
            if (st == TOOL_SPOTLIGHT || st == TOOL_MAGNIFIER) {
                if (g_ov.filled) { cairo_rectangle(cr, fx + 6, cy - 5, 10, 10); }
                else { cairo_arc(cr, fx + 11, cy, 5, 0, 2 * M_PI); }
                cairo_set_line_width(cr, 1.5); cairo_stroke(cr);
            } else {
                cairo_rectangle(cr, fx + 6, cy - 5, 10, 10);
                if (g_ov.filled) cairo_fill(cr);
                else { cairo_set_line_width(cr, 1.4); cairo_stroke(cr); }
            }
        }
        /* Contextual Pro style pills in extended subbar */
        int ex = g_ov.sb.x + 332;
        PangoLayout *slo = pango_cairo_create_layout(cr);
        PangoFontDescription *sfd = ov_font(OVF_SANS_85);
        pango_layout_set_font_description(slo, sfd);
        if (st == TOOL_LINE || st == TOOL_ARROW || st == TOOL_POLYLINE || st == TOOL_CURVE_ARROW) {
            bool dashed = (g_ov.style_flags & ANNOT_STYLE_DASHED) != 0;
            bool dbl = (g_ov.style_flags & ANNOT_STYLE_DOUBLE_ARROW) != 0;
            const char *lbls[2] = { "虚线", "双头" };
            bool on[2] = { dashed, dbl };
            for (int k = 0; k < 2; k++) {
                int bx = ex + k * 42;
                round_rect_path(cr, bx, cy - 11, 38, 22, 8);
                if (on[k]) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.92);
                else if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
                else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
                cairo_fill(cr);
                if (on[k] || dk) cairo_set_source_rgb(cr, 1, 1, 1);
                else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
                pango_layout_set_text(slo, lbls[k], -1);
                int tw = 0, th = 0; pango_layout_get_pixel_size(slo, &tw, &th);
                cairo_move_to(cr, bx + (38 - tw) / 2, cy - th / 2); pango_cairo_show_layout(cr, slo);
            }
        } else if (st == TOOL_HIGHLIGHTER) {
            bool rect_hl = (g_ov.style_flags & ANNOT_STYLE_RECT_HL) != 0;
            round_rect_path(cr, ex, cy - 11, 56, 22, 8);
            if (rect_hl) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.92);
            else if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
            cairo_fill(cr);
            if (rect_hl || dk) cairo_set_source_rgb(cr, 1, 1, 1);
            else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
            pango_layout_set_text(slo, rect_hl ? "矩形高亮" : "画笔高亮", -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(slo, &tw, &th);
            cairo_move_to(cr, ex + (56 - tw) / 2, cy - th / 2); pango_cairo_show_layout(cr, slo);
        } else if (st == TOOL_MOSAIC || st == TOOL_BLUR) {
            bool bm = (g_ov.style_flags & ANNOT_STYLE_BRUSH_MOSAIC) != 0;
            round_rect_path(cr, ex, cy - 11, 40, 22, 8);
            if (bm) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.92);
            else if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
            else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
            cairo_fill(cr);
            if (bm || dk) cairo_set_source_rgb(cr, 1, 1, 1);
            else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
            pango_layout_set_text(slo, bm ? "画笔" : "拉框", -1);
            int tw = 0, th = 0; pango_layout_get_pixel_size(slo, &tw, &th);
            cairo_move_to(cr, ex + (40 - tw) / 2, cy - th / 2); pango_cairo_show_layout(cr, slo);

            for (int lv = 1; lv <= 5; lv++) {
                int lx = ex + 48 + (lv - 1) * 16;
                bool sel = (g_ov.mosaic_strength == lv);
                cairo_arc(cr, lx + 5, cy, sel ? 5.6 : 3.9, 0, 2 * M_PI);
                if (sel) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 1.0);
                else if (dk) cairo_set_source_rgba(cr, 0.85, 0.88, 0.92, 0.55);
                else cairo_set_source_rgba(cr, 0.39, 0.45, 0.55, 0.48);
                cairo_fill(cr);
            }
            round_rect_path(cr, ex + 132, cy - 11, 68, 22, 8);
            cairo_set_source_rgba(cr, 0.97, 0.45, 0.09, 0.94);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 1, 1, 1);
            pango_layout_set_text(slo, "自动打码", -1);
            int tw2 = 0, th2 = 0; pango_layout_get_pixel_size(slo, &tw2, &th2);
            cairo_move_to(cr, ex + 132 + (68 - tw2) / 2, cy - th2 / 2); pango_cairo_show_layout(cr, slo);

            round_rect_path(cr, ex + 205, cy - 11, 58, 22, 8);
            cairo_set_source_rgba(cr, 0.39, 0.40, 0.95, 0.94);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 1, 1, 1);
            pango_layout_set_text(slo, "AI脱敏", -1);
            int tw3 = 0, th3 = 0; pango_layout_get_pixel_size(slo, &tw3, &th3);
            cairo_move_to(cr, ex + 205 + (58 - tw3) / 2, cy - th3 / 2); pango_cairo_show_layout(cr, slo);
        } else if (st == TOOL_TEXT) {
            const char *flbl = strstr(g_ov.font_family, "Serif") ? "衬线" :
                               strstr(g_ov.font_family, "Mono") ? "等宽" : "黑体";
            const char *tlbls[5] = { flbl, "B", "I", "描边", "底色" };
            bool ton[5] = {
                false,
                (g_ov.style_flags & ANNOT_STYLE_BOLD) != 0,
                (g_ov.style_flags & ANNOT_STYLE_ITALIC) != 0,
                (g_ov.style_flags & ANNOT_STYLE_OUTLINE) != 0,
                (g_ov.style_flags & ANNOT_STYLE_TEXT_BG) != 0
            };
            int widths[5] = { 38, 24, 24, 38, 38 };
            int txp = ex;
            for (int k = 0; k < 5; k++) {
                round_rect_path(cr, txp, cy - 11, widths[k], 22, 8);
                if (ton[k]) cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.92);
                else if (dk) cairo_set_source_rgba(cr, 1, 1, 1, 0.14);
                else cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.07);
                cairo_fill(cr);
                if (ton[k] || dk) cairo_set_source_rgb(cr, 1, 1, 1);
                else cairo_set_source_rgb(cr, 0.12, 0.16, 0.23);
                pango_layout_set_text(slo, tlbls[k], -1);
                int tw = 0, th = 0; pango_layout_get_pixel_size(slo, &tw, &th);
                cairo_move_to(cr, txp + (widths[k] - tw) / 2, cy - th / 2); pango_cairo_show_layout(cr, slo);
                txp += widths[k] + 4;
            }
        }
        pango_font_description_free(sfd);
        g_object_unref(slo);
        cairo_restore(cr);
    }
    cairo_restore(cr);
}

static int ruler_gcd(int a, int b) {
    if (a < 0) a = -a;
    if (b < 0) b = -b;
    while (b != 0) { int t = a % b; a = b; b = t; }
    return a > 0 ? a : 1;
}

static void draw_ruler_pill(cairo_t *cr, double x, double y, const char *txt, double r, double g, double b) {
    PangoLayout *lo = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = ov_font(OVF_MONO_B9);
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_text(lo, txt, -1);
    int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
    double bx = x - (tw + 8) * 0.5, by = y - (th + 4) * 0.5;
    round_rect_path(cr, bx, by, tw + 8, th + 4, 4);
    cairo_set_source_rgba(cr, r, g, b, 0.94); cairo_fill(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_move_to(cr, bx + 4, by + 2); pango_cairo_show_layout(cr, lo);
    pango_font_description_free(fd); g_object_unref(lo);
}

static void draw_pixel_ruler(cairo_t *cr) {
    if (!g_ov.measure_mode || !g_ov.bg) return;
    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;
    int mx = g_ov.mx, my = g_ov.my;
    int r0, g0, b0, rr, gg, bb;
    get_pixel_rgb(g_ov.bg, mx, my, &r0, &g0, &b0);

    int xl = mx, xr = mx, yt = my, yb = my;
    while (xl > 0) {
        get_pixel_rgb(g_ov.bg, xl - 1, my, &rr, &gg, &bb);
        if (abs(rr - r0) + abs(gg - g0) + abs(bb - b0) > 26) break;
        xl--;
    }
    while (xr < sw - 1) {
        get_pixel_rgb(g_ov.bg, xr + 1, my, &rr, &gg, &bb);
        if (abs(rr - r0) + abs(gg - g0) + abs(bb - b0) > 26) break;
        xr++;
    }
    while (yt > 0) {
        get_pixel_rgb(g_ov.bg, mx, yt - 1, &rr, &gg, &bb);
        if (abs(rr - r0) + abs(gg - g0) + abs(bb - b0) > 26) break;
        yt--;
    }
    while (yb < sh - 1) {
        get_pixel_rgb(g_ov.bg, mx, yb + 1, &rr, &gg, &bb);
        if (abs(rr - r0) + abs(gg - g0) + abs(bb - b0) > 26) break;
        yb++;
    }

    cairo_save(cr);
    cairo_set_source_rgb(cr, 1.0, 0.23, 0.42);
    cairo_set_line_width(cr, 1.6);
    cairo_move_to(cr, xl, my + 0.5); cairo_line_to(cr, xr, my + 0.5);
    cairo_move_to(cr, mx + 0.5, yt); cairo_line_to(cr, mx + 0.5, yb);
    cairo_move_to(cr, xl, my - 5); cairo_line_to(cr, xl, my + 6);
    cairo_move_to(cr, xr, my - 5); cairo_line_to(cr, xr, my + 6);
    cairo_move_to(cr, mx - 5, yt); cairo_line_to(cr, mx + 6, yt);
    cairo_move_to(cr, mx - 5, yb); cairo_line_to(cr, mx + 6, yb);
    cairo_stroke(cr);

    char buf[128];
    int dw = xr - xl, dh = yb - yt;
    if (dw >= 20) {
        double hy = my - 14;
        if (g_ov.tb.visible && hy >= g_ov.tb.y - 14 && hy <= g_ov.tb.y + g_ov.tb.h + 14)
            hy = (g_ov.tb.y > 26) ? (g_ov.tb.y - 16) : (g_ov.tb.y + g_ov.tb.h + 16);
        snprintf(buf, sizeof(buf), "%dpx", dw);
        draw_ruler_pill(cr, (xl + xr) * 0.5, hy, buf, 1.0, 0.23, 0.42);
    }
    if (dh >= 20) {
        double vy = (yt + yb) * 0.5;
        if (g_ov.tb.visible && mx + 28 >= g_ov.tb.x - 28 && mx + 28 <= g_ov.tb.x + g_ov.tb.w + 28 &&
            vy >= g_ov.tb.y - 16 && vy <= g_ov.tb.y + g_ov.tb.h + 16) {
            vy = (g_ov.tb.y > 28) ? (g_ov.tb.y - 18) : (g_ov.tb.y + g_ov.tb.h + 18);
        }
        snprintf(buf, sizeof(buf), "%dpx", dh);
        draw_ruler_pill(cr, mx + 28, vy, buf, 1.0, 0.23, 0.42);
    }

    if (hypot(g_ov.m_p2.x - g_ov.m_p1.x, g_ov.m_p2.y - g_ov.m_p1.y) >= 3.0) {
        double dx = g_ov.m_p2.x - g_ov.m_p1.x, dy = g_ov.m_p2.y - g_ov.m_p1.y;
        double len = hypot(dx, dy);
        double ang = atan2(dy, dx) * 180.0 / M_PI;
        int ix = (int)fabs(dx), iy = (int)fabs(dy);
        int g = ruler_gcd(ix > 0 ? ix : 1, iy > 0 ? iy : 1);
        cairo_set_source_rgb(cr, 0.13, 0.83, 0.93);
        cairo_set_line_width(cr, 2.0);
        cairo_move_to(cr, g_ov.m_p1.x, g_ov.m_p1.y);
        cairo_line_to(cr, g_ov.m_p2.x, g_ov.m_p2.y);
        cairo_stroke(cr);
        cairo_arc(cr, g_ov.m_p1.x, g_ov.m_p1.y, 4, 0, 2 * M_PI); cairo_fill(cr);
        cairo_arc(cr, g_ov.m_p2.x, g_ov.m_p2.y, 4, 0, 2 * M_PI); cairo_fill(cr);
        snprintf(buf, sizeof(buf), "Δ(%d,%d) · L %.1fpx · %.1f° · %d:%d",
                 ix, iy, len, ang, ix / g, iy / g);
        draw_ruler_pill(cr, (g_ov.m_p1.x + g_ov.m_p2.x) * 0.5, (g_ov.m_p1.y + g_ov.m_p2.y) * 0.5 - 16,
                        buf, 0.06, 0.54, 0.72);
    }
    cairo_restore(cr);
}

/* ---- Cached backdrop & committed-annotation layer (zero-stall redraws) ---- */
static void overlay_rebuild_bg_dim(void) {
    if (g_ov.bg_dim) { cairo_surface_destroy(g_ov.bg_dim); g_ov.bg_dim = NULL; }
    if (!g_ov.bg) return;
    cairo_surface_flush(g_ov.bg);
    int sw = cairo_image_surface_get_width(g_ov.bg);
    int sh = cairo_image_surface_get_height(g_ov.bg);
    if (sw <= 0 || sh <= 0) return;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sw, sh);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return; }
    cairo_surface_flush(s);
    bool dk = theme_is_dark();
    simd_darken_rgb24(cairo_image_surface_get_data(g_ov.bg), cairo_image_surface_get_data(s),
                      sw, sh, cairo_image_surface_get_stride(g_ov.bg),
                      cairo_image_surface_get_stride(s), 15, 23, 41, dk ? 115 : 77);
    cairo_surface_mark_dirty(s);
    g_ov.bg_dim = s;
    g_ov.bg_dim_dark = dk;
}

/* Fast FNV-1a fingerprint of the committed annotation list (auto-invalidates cache) */
static uint64_t overlay_annot_fingerprint(void) {
    uint64_t h = 0xcbf29ce484222325ULL;
#define OV_FNV(v) do { h ^= (uint64_t)(v); h *= 0x100000001b3ULL; } while (0)
    OV_FNV(g_ov.annots.count);
    for (int i = 0; i < g_ov.annots.count; i++) {
        const Annotation *a = &g_ov.annots.items[i];
        OV_FNV(a->type);
        OV_FNV((int64_t)(a->x1 * 8.0));
        OV_FNV((int64_t)(a->y1 * 8.0));
        OV_FNV((int64_t)(a->x2 * 8.0));
        OV_FNV((int64_t)(a->y2 * 8.0));
        OV_FNV((int64_t)(a->thickness * 8.0));
        OV_FNV(a->strength);
        OV_FNV(a->filled);
        OV_FNV(a->style_flags);
        OV_FNV(a->font_size);
        OV_FNV((int64_t)(a->color.r * 255.0));
        OV_FNV((int64_t)(a->color.g * 255.0));
        OV_FNV((int64_t)(a->color.b * 255.0));
        OV_FNV((int64_t)(a->target_x * 4.0));
        OV_FNV((int64_t)(a->target_y * 4.0));
        OV_FNV((int64_t)(a->zoom * 8.0));
        OV_FNV(a->pt_count);
        if (a->pts && a->pt_count > 0) {
            int n = a->pt_count;
            int idx[6] = { 0, 1, n / 2, n / 2 + 1, n - 2, n - 1 };
            for (int k = 0; k < 6; k++) {
                int j = idx[k];
                if (j < 0 || j >= n) continue;
                OV_FNV((int64_t)(a->pts[j].x * 4.0));
                OV_FNV((int64_t)(a->pts[j].y * 4.0));
            }
        }
        OV_FNV((int64_t)(a->ctrl_x * 4.0));
        OV_FNV((int64_t)(a->ctrl_y * 4.0));
        OV_FNV((int64_t)(a->bg_color.r * 255.0));
        OV_FNV(a->number);
        if (a->text) {
            for (const unsigned char *tp = (const unsigned char *)a->text; *tp; tp++) OV_FNV(*tp);
        }
    }
#undef OV_FNV
    return h;
}

static void overlay_build_shape_path(cairo_t *cr, double ax, double ay, double aw, double ah) {
    if (g_ov.has_sel && g_ov.sel_shape == SEL_SHAPE_ROUND_RECT) {
        round_rect_path(cr, ax, ay, aw, ah,
                        g_app.cfg.beautify_radius > 0 ? g_app.cfg.beautify_radius : 18);
    } else if (g_ov.has_sel && g_ov.sel_shape == SEL_SHAPE_ELLIPSE) {
        cairo_save(cr);
        cairo_translate(cr, ax + aw * 0.5, ay + ah * 0.5);
        cairo_scale(cr, aw * 0.5, ah * 0.5);
        cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI);
        cairo_restore(cr);
    } else if (g_ov.has_sel && g_ov.sel_shape == SEL_SHAPE_FREEHAND && g_ov.lasso_count >= 3) {
        cairo_move_to(cr, g_ov.lasso_pts[0].x, g_ov.lasso_pts[0].y);
        for (int i = 1; i < g_ov.lasso_count; i++)
            cairo_line_to(cr, g_ov.lasso_pts[i].x, g_ov.lasso_pts[i].y);
        cairo_close_path(cr);
    } else if (!g_ov.has_sel) {
        round_rect_path(cr, ax, ay, aw, ah, 8);
    } else {
        cairo_rectangle(cr, ax, ay, aw, ah);
    }
}

/* Rebuild the committed-annotation layer only when selection/annotations change */
static void overlay_ensure_annot_cache(void) {
    if (!g_ov.bg || !g_ov.has_sel) return;
    if (g_ov.sel.w < 2 || g_ov.sel.h < 2) return;
    uint64_t fp = overlay_annot_fingerprint();
    if (g_ov.annot_cache &&
        g_ov.annot_cache_ver == fp &&
        g_ov.annot_cache_bg == g_ov.bg &&
        g_ov.annot_cache_skip == g_ov.editing_text_idx &&
        memcmp(&g_ov.annot_cache_sel, &g_ov.sel, sizeof(Rect)) == 0) {
        return;
    }
    if (g_ov.annot_cache) { cairo_surface_destroy(g_ov.annot_cache); g_ov.annot_cache = NULL; }
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, g_ov.sel.w, g_ov.sel.h);
    if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return; }
    cairo_t *cr = cairo_create(s);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, g_ov.bg, -(double)g_ov.sel.x, -(double)g_ov.sel.y);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    double ox = g_ov.sel.x, oy = g_ov.sel.y;
    int spots = 0;
    for (int i = 0; i < g_ov.annots.count; i++)
        if (g_ov.annots.items[i].type == TOOL_SPOTLIGHT) spots++;
    if (spots > 0) {
        cairo_save(cr);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.58);
        cairo_rectangle(cr, 0, 0, g_ov.sel.w, g_ov.sel.h);
        for (int i = 0; i < g_ov.annots.count; i++) {
            const Annotation *a = &g_ov.annots.items[i];
            if (a->type != TOOL_SPOTLIGHT) continue;
            double rx = fmin(a->x1, a->x2) - ox, ry = fmin(a->y1, a->y2) - oy;
            double rw = fabs(a->x2 - a->x1), rh = fabs(a->y2 - a->y1);
            if (rw >= 2.0 && rh >= 2.0) cairo_rectangle(cr, rx, ry, rw, rh);
        }
        cairo_fill(cr);
        cairo_restore(cr);
    }
    for (int i = 0; i < g_ov.annots.count; i++) {
        if (i == g_ov.editing_text_idx) continue;
        annot_render_item(cr, g_ov.bg, &g_ov.annots.items[i], ox, oy);
    }
    cairo_destroy(cr);
    cairo_surface_flush(s);

    g_ov.annot_cache = s;
    g_ov.annot_cache_sel = g_ov.sel;
    g_ov.annot_cache_skip = g_ov.editing_text_idx;
    g_ov.annot_cache_ver = fp;
    g_ov.annot_cache_bg = g_ov.bg;
}

static gboolean on_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    (void)w; (void)data;
    if (!g_ov.bg) return FALSE;
    int sw = g_ov.screen_bounds.w, sh = g_ov.screen_bounds.h;

    bool dk = theme_is_dark();
    if (!g_ov.bg_dim || g_ov.bg_dim_dark != dk) overlay_rebuild_bg_dim();

    Rect active = g_ov.has_sel ? g_ov.sel : g_ov.hover_win;
    double ax = (!g_ov.has_sel && g_ov.anim_hover_init) ? g_ov.anim_hx : (double)active.x;
    double ay = (!g_ov.has_sel && g_ov.anim_hover_init) ? g_ov.anim_hy : (double)active.y;
    double aw = (!g_ov.has_sel && g_ov.anim_hover_init) ? g_ov.anim_hw : (double)active.w;
    double ah = (!g_ov.has_sel && g_ov.anim_hover_init) ? g_ov.anim_hh : (double)active.h;
    bool has_box = (active.w >= 2 && active.h >= 2 && g_ov.mode != OVERLAY_COLOR);

    if (has_box && g_ov.bg_dim) {
        /* Single SOURCE blit of the pre-darkened backdrop: zero full-screen alpha blend */
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_surface(cr, g_ov.bg_dim, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

        cairo_save(cr);
        overlay_build_shape_path(cr, ax, ay, aw, ah);
        cairo_clip(cr);
        if (g_ov.has_sel) {
            overlay_ensure_annot_cache();
            if (g_ov.annot_cache) {
                cairo_set_source_surface(cr, g_ov.annot_cache, g_ov.sel.x, g_ov.sel.y);
                cairo_paint(cr);
            } else {
                cairo_set_source_surface(cr, g_ov.bg, 0, 0);
                cairo_paint(cr);
            }
            if (g_ov.has_draft) annot_render_item(cr, g_ov.bg, &g_ov.draft, 0, 0);
            if (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count &&
                g_ov.sel_annot_idx != g_ov.editing_text_idx) {
                annot_render_selection(cr, &g_ov.annots.items[g_ov.sel_annot_idx], 0, 0);
            }
        } else {
            cairo_set_source_surface(cr, g_ov.bg, 0, 0);
            cairo_paint(cr);
        }
        cairo_restore(cr);
    } else {
        cairo_set_source_surface(cr, g_ov.bg, 0, 0);
        cairo_paint(cr);
        if (g_ov.mode != OVERLAY_COLOR) {
            cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, dk ? 0.25 : 0.18);
            cairo_rectangle(cr, 0, 0, sw, sh);
            cairo_fill(cr);
        }
    }

    /* Pre-selection crosshair guide lines */
    if (!g_ov.has_sel && g_ov.mode != OVERLAY_COLOR) {
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.34);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, 0, g_ov.my + 0.5); cairo_line_to(cr, sw, g_ov.my + 0.5);
        cairo_move_to(cr, g_ov.mx + 0.5, 0); cairo_line_to(cr, g_ov.mx + 0.5, sh);
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    if (has_box) {
        cairo_pattern_t *gp = cairo_pattern_create_linear(ax, ay, ax + aw, ay + ah);
        cairo_pattern_add_color_stop_rgb(gp, 0.0, 0.22, 0.74, 0.97);
        cairo_pattern_add_color_stop_rgb(gp, 0.5, 0.23, 0.51, 0.96);
        cairo_pattern_add_color_stop_rgb(gp, 1.0, 0.31, 0.27, 0.90);
        if (!g_ov.has_sel) {
            round_rect_path(cr, ax, ay, aw, ah, 8);
            cairo_set_source_rgba(cr, 0.23, 0.51, 0.96, 0.08);
            cairo_fill_preserve(cr);
            cairo_set_source(cr, gp);
            cairo_set_line_width(cr, 2.5);
            cairo_stroke(cr);
        } else {
            cairo_set_source(cr, gp);
            cairo_set_line_width(cr, 2.2);
            cairo_rectangle(cr, ax + 0.5, ay + 0.5, aw - 1.0, ah - 1.0);
            cairo_stroke(cr);
        }
        cairo_pattern_destroy(gp);

        if (g_ov.has_sel) {
            Pt h[8]; get_resize_handles(g_ov.sel, h);
            for (int i = 0; i < 8; i++) {
                cairo_arc(cr, h[i].x, h[i].y + 1.0, 5.2, 0, 2 * M_PI);
                cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, 0.22); cairo_fill(cr);
                cairo_arc(cr, h[i].x, h[i].y, 4.5, 0, 2 * M_PI);
                cairo_set_source_rgb(cr, 1, 1, 1); cairo_fill_preserve(cr);
                cairo_set_source_rgb(cr, 0.23, 0.51, 0.96); cairo_set_line_width(cr, 1.8); cairo_stroke(cr);
            }
        }

        char dim[128];
        const char *shp = (g_ov.sel_shape == SEL_SHAPE_ROUND_RECT) ? " · 圆角" :
                          (g_ov.sel_shape == SEL_SHAPE_ELLIPSE) ? " · 椭圆" :
                          (g_ov.sel_shape == SEL_SHAPE_FREEHAND) ? " · 套索" : "";
        const char *scope = "";
        if (!g_ov.has_sel) {
            if (g_ov.window_only_mode ||
                (g_ov.hover_win_level >= 0 && g_ov.hover_level == g_ov.hover_win_level)) {
                scope = " · 整窗";
            } else if (active.x == g_ov.screen_bounds.x && active.y == g_ov.screen_bounds.y &&
                       active.w == g_ov.screen_bounds.w && active.h == g_ov.screen_bounds.h) {
                scope = " · 全屏";
            }
        }
        snprintf(dim, sizeof(dim), "%d × %d%s%s%s%s%s", active.w, active.h, scope, shp,
                 g_ov.beautify ? " · " : "",
                 g_ov.beautify ? beautify_preset_name(g_ov.beautify_preset) : "",
                 g_ov.upscale_2x ? " · 2×" : "");
        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = ov_font(OVF_MONO_B9);
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, dim, -1);
        int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
        int bh = th + 8;
        int px = (int)ax, py = (int)ay - bh - 6;
        if (py < 4) py = (int)ay + 8;
        round_rect_path(cr, px, py + 2, tw + 18, bh, bh * 0.5);
        cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, dk ? 0.34 : 0.12); cairo_fill(cr);
        round_rect_path(cr, px, py, tw + 18, bh, bh * 0.5);
        if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.92);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.16 : 0.32);
        cairo_set_line_width(cr, 0.9); cairo_stroke(cr);
        if (dk) cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
        else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
        cairo_move_to(cr, px + 9, py + 4); pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd); g_object_unref(lo);
    }

    /* Top center hint & snapshot history stepping indicator */
    if (!g_ov.has_sel) {
        int sn = snapshot_count();
        char hint[256];
        if (g_ov.mode == OVERLAY_LONG) snprintf(hint, sizeof(hint), "长截图：框选滚动区域 (支持纵/横向)");
        else if (g_ov.mode == OVERLAY_RECORD) snprintf(hint, sizeof(hint), "录屏：框选录制区域 (GIF/MP4/WebP/APNG + 音频)");
        else if (g_ov.mode == OVERLAY_OCR) snprintf(hint, sizeof(hint), "OCR 识字：框选包含文字的区域");
        else if (g_ov.mode == OVERLAY_FORMULA) snprintf(hint, sizeof(hint), "公式识别：框选数学公式区域 (LaTeX/Typst/MathML)");
        else if (g_ov.mode == OVERLAY_TABLE) snprintf(hint, sizeof(hint), "表格识别：框选表格区域 (Excel/CSV/Markdown)");
        else if (g_ov.mode == OVERLAY_TRANSLATE) snprintf(hint, sizeof(hint), "AI 翻译：框选需要翻译的区域");
        else if (g_ov.mode == OVERLAY_ASK) snprintf(hint, sizeof(hint), "AI 视觉副驾：框选要提问/提取代码/诊断报错的区域");
        else if (g_ov.mode == OVERLAY_WATCH) snprintf(hint, sizeof(hint), "区域变动监控：框选要持续监测变化的区域");
        else if (g_ov.mode == OVERLAY_PIN_LIVE) snprintf(hint, sizeof(hint), "动态窗口贴图：框选需要实时镜像的区域");
        else if (g_ov.mode == OVERLAY_SNIP_COPY) snprintf(hint, sizeof(hint), "截屏并直接复制：框选区域或单击窗口后立即复制");
        else if (g_ov.mode == OVERLAY_COLOR) snprintf(hint, sizeof(hint), "取色器：点击/按 C 复制色值 · Shift 切换 HEX/RGB/HSL");
        else if (g_ov.win_detect_disabled) snprintf(hint, sizeof(hint), "自由框选 · F 切形状 · Shift+F 预设尺寸 · Tab 智能元素 · R 上次 · Esc 取消");
        else if (g_ov.window_only_mode) snprintf(hint, sizeof(hint), "仅窗口模式 · 双击直复制 · F 切形状 · Tab 关探测 · R 上次 · Esc 取消");
        else if (g_ov.hover_stack_count > 1)
            snprintf(hint, sizeof(hint), "智能元素 (%d/%d) · 滚轮/[/] 层级 · 双击直复制 · F 形状 · Tab 仅窗口 · 快照(%d/%d)",
                     g_ov.hover_level + 1, g_ov.hover_stack_count, g_ov.snap_idx + 1, sn > 0 ? sn : 1);
        else snprintf(hint, sizeof(hint), "智能元素 · 单击选区/双击直复制 · 滚轮层级 · F 形状 · Shift+F 尺寸 · Tab 仅窗口");

        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = ov_font(OVF_SANS_10);
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, hint, -1);
        int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
        int px = (sw - tw - 28) / 2;
        int bh = th + 12;
        round_rect_path(cr, px, 17, tw + 28, bh, bh * 0.5);
        cairo_set_source_rgba(cr, 0.06, 0.09, 0.16, dk ? 0.34 : 0.12); cairo_fill(cr);
        round_rect_path(cr, px, 14, tw + 28, bh, bh * 0.5);
        if (dk) cairo_set_source_rgba(cr, 0.09, 0.11, 0.15, 0.92);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.96);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.16 : 0.30);
        cairo_set_line_width(cr, 1.0); cairo_stroke(cr);
        if (dk) cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
        else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
        cairo_move_to(cr, px + 14, 20); pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd); g_object_unref(lo);
    }

    draw_qr_banner(cr);
    draw_pixel_ruler(cr);
    draw_toolbar_and_subbar(cr);
    draw_more_popover(cr);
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

static bool dispatch_tb_action(ToolbarBtnId id) {
    commit_text_entry();
    switch (id) {
        case BTN_SELECT:      g_ov.tool = (g_ov.tool == TOOL_SELECT) ? TOOL_NONE : TOOL_SELECT; break;
        case BTN_RECT:        g_ov.tool = (g_ov.tool == TOOL_RECT) ? TOOL_NONE : TOOL_RECT; break;
        case BTN_ELLIPSE:     g_ov.tool = (g_ov.tool == TOOL_ELLIPSE) ? TOOL_NONE : TOOL_ELLIPSE; break;
        case BTN_LINE:        g_ov.tool = (g_ov.tool == TOOL_LINE) ? TOOL_NONE : TOOL_LINE; g_ov.polyline_active = false; break;
        case BTN_POLYLINE:    g_ov.tool = (g_ov.tool == TOOL_POLYLINE) ? TOOL_NONE : TOOL_POLYLINE; g_ov.polyline_active = false; break;
        case BTN_ARROW:       g_ov.tool = (g_ov.tool == TOOL_ARROW) ? TOOL_NONE : TOOL_ARROW; break;
        case BTN_CURVE_ARROW: g_ov.tool = (g_ov.tool == TOOL_CURVE_ARROW) ? TOOL_NONE : TOOL_CURVE_ARROW; break;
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
        case BTN_FORMULA:     finish_formula(); return true;
        case BTN_TABLE:       finish_table(); return true;
        case BTN_TRANSLATE:   finish_translate(); return true;
        case BTN_AI_ASK:      finish_ai_ask(); return true;
        case BTN_QR:          finish_qr_action(); return true;
        case BTN_MEASURE:     g_ov.measure_mode = !g_ov.measure_mode; break;
        case BTN_WATCH:       finish_watch(); return true;
        case BTN_BEAUTIFY:    g_ov.beautify = !g_ov.beautify; break;
        case BTN_2X:          g_ov.upscale_2x = !g_ov.upscale_2x; break;
        case BTN_ACTIONS:     finish_custom_action_menu(); return true;
        case BTN_PIN:         finish_pin(); return true;
        case BTN_SAVE:        finish_save_dialog(); return true;
        case BTN_DONE:        finish_export(g_app.cfg.copy_mode); return true;
        case BTN_CANCEL:      close_overlay(); return true;
        case BTN_MORE:
            g_ov.more_open = !g_ov.more_open;
            g_ov.more_hover_idx = -1;
            overlay_ensure_anim();
            gtk_widget_queue_draw(g_ov.area);
            return true;
        default: break;
    }
    g_ov.more_open = false;
    overlay_ensure_anim();
    gtk_widget_queue_draw(g_ov.area);
    return true;
}

static bool handle_toolbar_click(int mx, int my) {
    if (g_ov.more_open) {
        if (mx >= g_ov.more_rect.x && mx <= g_ov.more_rect.x + g_ov.more_rect.w &&
            my >= g_ov.more_rect.y && my <= g_ov.more_rect.y + g_ov.more_rect.h) {
            for (int i = 0; i < g_ov.more_item_count; i++) {
                Rect r = g_ov.more_item_rects[i];
                if (mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h) {
                    return dispatch_tb_action(g_ov.more_item_ids[i]);
                }
            }
            return true;
        }
        bool on_more = false;
        if (g_ov.tb.visible) {
            for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
                TbBtn *b = &g_ov.tb.btns[i];
                if (b->id == BTN_MORE && mx >= b->x && mx <= b->x + b->w && my >= b->y && my <= b->y + b->h)
                    on_more = true;
            }
        }
        if (!on_more) {
            g_ov.more_open = false;
            g_ov.more_hover_idx = -1;
            gtk_widget_queue_draw(g_ov.area);
            return true;
        }
    }
    if (!g_ov.tb.visible) return false;
    if (mx >= g_ov.tb.x && mx <= g_ov.tb.x + g_ov.tb.w &&
        my >= g_ov.tb.y && my <= g_ov.tb.y + g_ov.tb.h) {
        for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
            TbBtn *b = &g_ov.tb.btns[i];
            if (b->is_sep) continue;
            if (mx >= b->x && mx <= b->x + b->w && my >= b->y && my <= b->y + b->h) {
                return dispatch_tb_action(b->id);
            }
        }
        return true;
    }

    if (g_ov.sb.visible && mx >= g_ov.sb.x && mx <= g_ov.sb.x + g_ov.sb.w &&
        my >= g_ov.sb.y && my <= g_ov.sb.y + g_ov.sb.h) {
        int cy = g_ov.sb.y + g_ov.sb.h / 2, dx = g_ov.sb.x + 20;
        ToolType st = active_style_tool();
        Annotation *sel_a = (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count)
                                ? &g_ov.annots.items[g_ov.sel_annot_idx] : NULL;
        if (st == TOOL_TEXT) {
            if (mx >= g_ov.sb.x + 8 && mx <= g_ov.sb.x + 28 && my >= cy - 12 && my <= cy + 12) {
                g_ov.font_size = g_ov.font_size > 10 ? g_ov.font_size - 2 : 10;
                if (sel_a && sel_a->type == TOOL_TEXT) sel_a->font_size = g_ov.font_size;
                if (g_ov.text_active) apply_text_view_css();
                gtk_widget_queue_draw(g_ov.area); return true;
            }
            if (mx >= g_ov.sb.x + 60 && mx <= g_ov.sb.x + 80 && my >= cy - 12 && my <= cy + 12) {
                g_ov.font_size = g_ov.font_size < 48 ? g_ov.font_size + 2 : 48;
                if (sel_a && sel_a->type == TOOL_TEXT) sel_a->font_size = g_ov.font_size;
                if (g_ov.text_active) apply_text_view_css();
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        } else {
            for (int i = 0; i < 3; i++) {
                if (hypot(mx - (dx + i * 24), my - cy) <= 11.5) {
                    g_ov.thickness = THICKNESS_LEVELS[i]; g_ov.font_size = 14 + i * 5;
                    if (sel_a) sel_a->thickness = g_ov.thickness;
                    gtk_widget_queue_draw(g_ov.area); return true;
                }
            }
        }
        int px0 = g_ov.sb.x + 102;
        for (int i = 0; i < 9; i++) {
            if (hypot(mx - (px0 + i * 25), my - cy) <= 11.5) {
                g_ov.cur_color = PALETTE[i];
                if (sel_a) sel_a->color = g_ov.cur_color;
                if (g_ov.text_active) apply_text_view_css();
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        }
        if (st == TOOL_RECT || st == TOOL_ELLIPSE || st == TOOL_SPOTLIGHT || st == TOOL_MAGNIFIER) {
            int fx = g_ov.sb.x + g_ov.sb.w - 32;
            if (mx >= fx && mx <= fx + 24 && my >= cy - 13 && my <= cy + 13) {
                g_ov.filled = !g_ov.filled;
                if (sel_a) sel_a->filled = g_ov.filled;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        }
        int ex = g_ov.sb.x + 332;
        if (st == TOOL_LINE || st == TOOL_ARROW || st == TOOL_POLYLINE || st == TOOL_CURVE_ARROW) {
            if (mx >= ex && mx <= ex + 38 && my >= cy - 12 && my <= cy + 12) {
                g_ov.style_flags ^= ANNOT_STYLE_DASHED;
                if (sel_a) sel_a->style_flags ^= ANNOT_STYLE_DASHED;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
            if (mx >= ex + 42 && mx <= ex + 80 && my >= cy - 12 && my <= cy + 12) {
                g_ov.style_flags ^= ANNOT_STYLE_DOUBLE_ARROW;
                if (sel_a) sel_a->style_flags ^= ANNOT_STYLE_DOUBLE_ARROW;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        } else if (st == TOOL_HIGHLIGHTER) {
            if (mx >= ex && mx <= ex + 58 && my >= cy - 12 && my <= cy + 12) {
                g_ov.style_flags ^= ANNOT_STYLE_RECT_HL;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
        } else if (st == TOOL_MOSAIC || st == TOOL_BLUR) {
            if (mx >= ex && mx <= ex + 42 && my >= cy - 12 && my <= cy + 12) {
                g_ov.style_flags ^= ANNOT_STYLE_BRUSH_MOSAIC;
                gtk_widget_queue_draw(g_ov.area); return true;
            }
            for (int lv = 1; lv <= 5; lv++) {
                int lx = ex + 48 + (lv - 1) * 16;
                if (hypot(mx - (lx + 5), my - cy) <= 9.0) {
                    g_ov.mosaic_strength = lv;
                    if (sel_a) sel_a->strength = lv;
                    gtk_widget_queue_draw(g_ov.area); return true;
                }
            }
            if (mx >= ex + 132 && mx <= ex + 202 && my >= cy - 12 && my <= cy + 12) {
                run_auto_mosaic_pii();
                return true;
            }
            if (mx >= ex + 205 && mx <= ex + 264 && my >= cy - 12 && my <= cy + 12) {
                run_ai_smart_redact();
                return true;
            }
        } else if (st == TOOL_TEXT) {
            int widths[5] = { 38, 24, 24, 38, 38 };
            int txp = ex;
            for (int k = 0; k < 5; k++) {
                if (mx >= txp && mx <= txp + widths[k] && my >= cy - 12 && my <= cy + 12) {
                    if (k == 0) {
                        if (strstr(g_ov.font_family, "Serif")) snprintf(g_ov.font_family, sizeof(g_ov.font_family), "Noto Sans Mono CJK SC");
                        else if (strstr(g_ov.font_family, "Mono")) snprintf(g_ov.font_family, sizeof(g_ov.font_family), "Noto Sans CJK SC");
                        else snprintf(g_ov.font_family, sizeof(g_ov.font_family), "Noto Serif CJK SC");
                        if (sel_a) snprintf(sel_a->font_family, sizeof(sel_a->font_family), "%s", g_ov.font_family);
                    } else {
                        uint32_t bit = (k == 1) ? ANNOT_STYLE_BOLD : (k == 2) ? ANNOT_STYLE_ITALIC :
                                       (k == 3) ? ANNOT_STYLE_OUTLINE : ANNOT_STYLE_TEXT_BG;
                        g_ov.style_flags ^= bit;
                        if (sel_a) sel_a->style_flags ^= bit;
                    }
                    gtk_widget_queue_draw(g_ov.area); return true;
                }
                txp += widths[k] + 4;
            }
        }
        return true;
    }
    return false;
}

static void sync_style_from_annot(const Annotation *a) {
    if (!a) return;
    g_ov.cur_color = a->color;
    if (a->thickness > 0.5) g_ov.thickness = a->thickness;
    if (a->font_size > 0) g_ov.font_size = a->font_size;
    g_ov.filled = a->filled;
}

static void update_hover_cursor(int mx, int my) {
    if (g_ov.drag == DRAG_MOVE_SEL || g_ov.drag == DRAG_MOVE_ANNOT) {
        overlay_set_cursor("grabbing");
        return;
    }
    if (g_ov.drag == DRAG_RESIZE_SEL || g_ov.drag == DRAG_RESIZE_ANNOT) {
        return;
    }
    if (g_ov.more_open && mx >= g_ov.more_rect.x && mx <= g_ov.more_rect.x + g_ov.more_rect.w &&
        my >= g_ov.more_rect.y && my <= g_ov.more_rect.y + g_ov.more_rect.h) {
        overlay_set_cursor("pointer"); return;
    }
    if (g_ov.tb.visible && mx >= g_ov.tb.x && mx <= g_ov.tb.x + g_ov.tb.w &&
        my >= g_ov.tb.y && my <= g_ov.tb.y + g_ov.tb.h) {
        overlay_set_cursor("pointer"); return;
    }
    if (g_ov.sb.visible && mx >= g_ov.sb.x && mx <= g_ov.sb.x + g_ov.sb.w &&
        my >= g_ov.sb.y && my <= g_ov.sb.y + g_ov.sb.h) {
        overlay_set_cursor("pointer"); return;
    }
    if (g_ov.qr_found && g_ov.has_sel && my >= g_ov.qr_by && my <= g_ov.qr_by + g_ov.qr_bh &&
        mx >= g_ov.qr_bx && mx <= g_ov.qr_bx + g_ov.qr_bw) {
        overlay_set_cursor("pointer"); return;
    }
    if (g_ov.has_sel) {
        int rh = hit_resize_handle(mx, my);
        if (rh >= 0) {
            static const char *const HCUR[8] = {
                "nwse-resize", "ns-resize", "nesw-resize", "ew-resize",
                "nwse-resize", "ns-resize", "nesw-resize", "ew-resize"
            };
            overlay_set_cursor(HCUR[rh]);
            return;
        }
        if (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
            int ah = annot_hit_handle(&g_ov.annots.items[g_ov.sel_annot_idx], mx, my, 9.0);
            if (ah >= 0) {
                Annotation *sa = &g_ov.annots.items[g_ov.sel_annot_idx];
                if (sa->type == TOOL_LINE || sa->type == TOOL_ARROW || sa->type == TOOL_MAGNIFIER)
                    overlay_set_cursor("move");
                else
                    overlay_set_cursor((ah == 0 || ah == 2) ? "nwse-resize" : "nesw-resize");
                return;
            }
        }
        bool inside = (mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
                       my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h);
        if (inside) {
            if (g_ov.tool == TOOL_TEXT) { overlay_set_cursor("text"); return; }
            if (g_ov.tool == TOOL_SELECT) { overlay_set_cursor("move"); return; }
            if (g_ov.tool == TOOL_NONE) {
                overlay_set_cursor("move");
                return;
            }
        }
    }
    overlay_set_cursor("crosshair");
}

static gboolean on_button_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    int mx = (int)ev->x, my = (int)ev->y;
    g_ov.mx = mx; g_ov.my = my; g_ov.last_mx = mx; g_ov.last_my = my;

    if (ev->button == 3) {
        if (g_ov.text_active) {
            cancel_text_entry();
        } else if (g_ov.has_sel) {
            g_ov.has_sel = false; g_ov.tool = TOOL_NONE; g_ov.qr_found = false;
            g_ov.sel_annot_idx = -1; annot_clear(&g_ov.annots);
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

    if (g_ov.measure_mode) {
        g_ov.measure_dragging = true;
        g_ov.m_p1 = (Pt){mx, my};
        g_ov.m_p2 = (Pt){mx, my};
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }

    /* Commit active text box if user clicked anywhere on canvas outside it */
    if (g_ov.text_active) {
        commit_text_entry();
        return TRUE;
    }

    if (g_ov.has_sel) {
        /* 1. Double-click existing text annotation to re-edit in place */
        if (ev->type == GDK_2BUTTON_PRESS &&
            (g_ov.tool == TOOL_NONE || g_ov.tool == TOOL_SELECT || g_ov.tool == TOOL_TEXT)) {
            int hit = annot_hit_index(&g_ov.annots, mx, my, 10.0);
            if (hit >= 0 && g_ov.annots.items[hit].type == TOOL_TEXT) {
                g_ov.sel_annot_idx = hit;
                open_text_entry(g_ov.annots.items[hit].x1, g_ov.annots.items[hit].y1, hit);
                return TRUE;
            }
            if (g_ov.tool == TOOL_NONE &&
                mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
                my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h) {
                finish_export(g_app.cfg.copy_mode);
                return TRUE;
            }
        }
        /* Double-click commits active multi-vertex polyline */
        if (ev->type == GDK_2BUTTON_PRESS && g_ov.tool == TOOL_POLYLINE && g_ov.polyline_active) {
            if (g_ov.draft.pt_count >= 2) annot_push(&g_ov.annots, &g_ov.draft);
            annot_item_free(&g_ov.draft);
            g_ov.has_draft = false; g_ov.polyline_active = false;
            gtk_widget_queue_draw(g_ov.area);
            return TRUE;
        }

        /* 2. Selected annotation resize handle (always prioritized when active) */
        if (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
            int ah = annot_hit_handle(&g_ov.annots.items[g_ov.sel_annot_idx], mx, my, 9.0);
            if (ah >= 0) {
                g_ov.drag = DRAG_RESIZE_ANNOT;
                g_ov.annot_handle = ah;
                return TRUE;
            }
        }

        /* 3. Always allow resizing the selection crop handles/edges even while drawing */
        int rh = hit_resize_handle(mx, my);
        if (rh >= 0) {
            g_ov.drag = DRAG_RESIZE_SEL; g_ov.resize_handle = rh;
            g_ov.press_x = mx; g_ov.press_y = my; g_ov.orig_sel = g_ov.sel;
            return TRUE;
        }

        bool inside = (mx >= g_ov.sel.x && mx <= g_ov.sel.x + g_ov.sel.w &&
                       my >= g_ov.sel.y && my <= g_ov.sel.y + g_ov.sel.h);

        /* 4. Selecting/moving existing annotations in TOOL_SELECT or TOOL_NONE */
        if (g_ov.tool == TOOL_SELECT || g_ov.tool == TOOL_NONE) {
            int hit = annot_hit_index(&g_ov.annots, mx, my, 10.0);
            if (hit >= 0) {
                g_ov.sel_annot_idx = hit;
                sync_style_from_annot(&g_ov.annots.items[hit]);
                g_ov.drag = DRAG_MOVE_ANNOT;
                overlay_set_cursor("grabbing");
                gtk_widget_queue_draw(g_ov.area);
                return TRUE;
            }
            if (g_ov.sel_annot_idx >= 0) {
                g_ov.sel_annot_idx = -1;
                gtk_widget_queue_draw(g_ov.area);
            }
            if (inside) {
                g_ov.drag = DRAG_MOVE_SEL;
                g_ov.press_x = mx; g_ov.press_y = my; g_ov.orig_sel = g_ov.sel;
                overlay_set_cursor("grabbing");
                return TRUE;
            }
        } else if (inside) {
            g_ov.sel_annot_idx = -1;
            if (g_ov.tool == TOOL_TEXT) { open_text_entry(mx, my, -1); return TRUE; }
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
            if (g_ov.tool == TOOL_POLYLINE) {
                if (!g_ov.polyline_active) {
                    annot_item_free(&g_ov.draft);
                    memset(&g_ov.draft, 0, sizeof(g_ov.draft));
                    g_ov.draft.type = TOOL_POLYLINE;
                    g_ov.draft.color = g_ov.cur_color;
                    g_ov.draft.thickness = g_ov.thickness;
                    g_ov.draft.style_flags = g_ov.style_flags;
                    annot_item_add_pt(&g_ov.draft, mx, my);
                    g_ov.polyline_active = true;
                    g_ov.has_draft = true;
                } else {
                    annot_item_add_pt(&g_ov.draft, mx, my);
                }
                gtk_widget_queue_draw(g_ov.area);
                return TRUE;
            }
            annot_item_free(&g_ov.draft);
            memset(&g_ov.draft, 0, sizeof(g_ov.draft));
            g_ov.draft.type = g_ov.tool;
            g_ov.draft.color = g_ov.cur_color;
            g_ov.draft.thickness = g_ov.thickness;
            g_ov.draft.filled = g_ov.filled;
            g_ov.draft.style_flags = g_ov.style_flags;
            g_ov.draft.strength = g_ov.mosaic_strength;
            g_ov.draft.x1 = mx; g_ov.draft.y1 = my;
            g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
            g_ov.draft.ctrl_x = mx; g_ov.draft.ctrl_y = my;
            g_ov.draft.target_x = mx; g_ov.draft.target_y = my;
            g_ov.draft.zoom = 2.5;
            if (g_ov.tool == TOOL_PEN ||
                (g_ov.tool == TOOL_HIGHLIGHTER && !(g_ov.style_flags & ANNOT_STYLE_RECT_HL)) ||
                ((g_ov.tool == TOOL_MOSAIC || g_ov.tool == TOOL_BLUR) && (g_ov.style_flags & ANNOT_STYLE_BRUSH_MOSAIC))) {
                annot_item_add_pt(&g_ov.draft, mx, my);
            }
            g_ov.has_draft = true; g_ov.drag = DRAG_ANNOT;
            gtk_widget_queue_draw(g_ov.area);
            return TRUE;
        }

        /* 5. Non-destructive protection: never wipe selection or annotations on stray outside click */
        if (g_ov.annots.count > 0 || g_ov.tool != TOOL_NONE) {
            g_ov.sel_annot_idx = -1;
            gtk_widget_queue_draw(g_ov.area);
            return TRUE;
        }
    }

    /* Double-click highlighted element/window before dragging -> instant copy */
    if (ev->type == GDK_2BUTTON_PRESS && !g_ov.has_sel && g_ov.hover_win.w >= 4 && g_ov.hover_win.h >= 4) {
        g_ov.sel = g_ov.hover_win; g_ov.has_sel = true; g_last_sel = g_ov.sel;
        finish_export(g_app.cfg.copy_mode);
        return TRUE;
    }

    g_ov.drag = DRAG_SELECT; g_ov.press_x = mx; g_ov.press_y = my;
    g_ov.has_sel = false; g_ov.qr_found = false; g_ov.tool = TOOL_NONE;
    g_ov.sel_annot_idx = -1; annot_clear(&g_ov.annots);
    if (g_ov.sel_shape == SEL_SHAPE_FREEHAND) {
        g_ov.lasso_count = 0;
        if (!g_ov.lasso_pts) { g_ov.lasso_cap = 256; g_ov.lasso_pts = malloc((size_t)g_ov.lasso_cap * sizeof(Pt)); }
        if (g_ov.lasso_pts) g_ov.lasso_pts[g_ov.lasso_count++] = (Pt){mx, my};
    }
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static Rect find_toplevel_window_at(int mx, int my) {
    int top_group = INT_MAX;
    Rect best = g_ov.screen_bounds;
    bool found = false;
    for (int i = 0; i < g_ov.win_rects.count; i++) {
        const WinRectEntry *e = &g_ov.win_rects.items[i];
        if (e->is_child) continue;
        const Rect *r = &e->rect;
        if (mx >= r->x && mx < r->x + r->w && my >= r->y && my < r->y + r->h) {
            if (!found || e->z_group < top_group) {
                top_group = e->z_group;
                best = *r;
                found = true;
            }
        }
    }
    return best;
}

static void update_hover_region(int mx, int my, bool preserve_level) {
    if (g_ov.win_detect_disabled) {
        g_ov.hover_win = (Rect){0};
        g_ov.hover_stack_count = 0;
        g_ov.hover_level = 0;
        g_ov.hover_default_level = 0;
        g_ov.hover_win_level = -1;
        return;
    }
    if (g_ov.window_only_mode) {
        g_ov.hover_win = find_toplevel_window_at(mx, my);
        g_ov.hover_stack[0] = g_ov.hover_win;
        g_ov.hover_stack_count = 1;
        g_ov.hover_level = 0;
        g_ov.hover_default_level = 0;
        g_ov.hover_win_level = 0;
        overlay_ensure_anim();
        return;
    }
    Rect new_stack[32];
    int def_lvl = 0, win_lvl = -1;
    int n = capture_get_window_stack_ex(&g_ov.win_rects, mx, my, g_ov.screen_bounds,
                                        new_stack, 32, &def_lvl, &win_lvl);
    bool keep = preserve_level;
    if (!keep && g_ov.hover_stack_count > 0 && n > 0 &&
        g_ov.hover_stack[0].x == new_stack[0].x && g_ov.hover_stack[0].y == new_stack[0].y &&
        g_ov.hover_stack[0].w == new_stack[0].w && g_ov.hover_stack[0].h == new_stack[0].h &&
        def_lvl == g_ov.hover_default_level) {
        keep = true;
    }
    for (int i = 0; i < n; i++) g_ov.hover_stack[i] = new_stack[i];
    g_ov.hover_stack_count = n;
    g_ov.hover_default_level = def_lvl;
    g_ov.hover_win_level = win_lvl;
    if (!keep) g_ov.hover_level = def_lvl;
    else if (g_ov.hover_level >= n) g_ov.hover_level = n - 1;
    else if (g_ov.hover_level < 0) g_ov.hover_level = 0;
    g_ov.hover_win = n > 0 ? g_ov.hover_stack[g_ov.hover_level] : g_ov.screen_bounds;
    overlay_ensure_anim();
}

static gboolean on_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    (void)w; (void)data;
    int mx = (int)ev->x, my = (int)ev->y;
    int dmx = mx - g_ov.last_mx, dmy = my - g_ov.last_my;
    g_ov.mx = mx; g_ov.my = my; g_ov.last_mx = mx; g_ov.last_my = my;

    if (g_ov.measure_dragging) {
        g_ov.m_p2 = (Pt){mx, my};
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }

    if (g_ov.drag == DRAG_SELECT) {
        if (g_ov.sel_shape == SEL_SHAPE_FREEHAND && g_ov.lasso_pts) {
            if (g_ov.lasso_count >= g_ov.lasso_cap) {
                int nc = g_ov.lasso_cap * 2;
                Pt *np = realloc(g_ov.lasso_pts, (size_t)nc * sizeof(Pt));
                if (np) { g_ov.lasso_pts = np; g_ov.lasso_cap = nc; }
            }
            if (g_ov.lasso_count < g_ov.lasso_cap &&
                (g_ov.lasso_count == 0 || hypot(mx - g_ov.lasso_pts[g_ov.lasso_count - 1].x,
                                                my - g_ov.lasso_pts[g_ov.lasso_count - 1].y) >= 3.0)) {
                g_ov.lasso_pts[g_ov.lasso_count++] = (Pt){mx, my};
                double minx = g_ov.lasso_pts[0].x, maxx = minx, miny = g_ov.lasso_pts[0].y, maxy = miny;
                for (int i = 1; i < g_ov.lasso_count; i++) {
                    if (g_ov.lasso_pts[i].x < minx) minx = g_ov.lasso_pts[i].x;
                    if (g_ov.lasso_pts[i].x > maxx) maxx = g_ov.lasso_pts[i].x;
                    if (g_ov.lasso_pts[i].y < miny) miny = g_ov.lasso_pts[i].y;
                    if (g_ov.lasso_pts[i].y > maxy) maxy = g_ov.lasso_pts[i].y;
                }
                g_ov.sel = (Rect){(int)minx, (int)miny, (int)(maxx - minx) + 1, (int)(maxy - miny) + 1};
                g_ov.has_sel = (g_ov.sel.w >= 4 && g_ov.sel.h >= 4);
            }
        } else if (abs(mx - g_ov.press_x) >= 3 || abs(my - g_ov.press_y) >= 3) {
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
    } else if (g_ov.drag == DRAG_RESIZE_ANNOT && g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
        annot_move_handle(&g_ov.annots.items[g_ov.sel_annot_idx], g_ov.annot_handle, (double)mx, (double)my);
    } else if (g_ov.drag == DRAG_ANNOT && g_ov.has_draft) {
        g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
        if (g_ov.draft.type == TOOL_CURVE_ARROW) {
            double dx = mx - g_ov.draft.x1, dy = my - g_ov.draft.y1;
            g_ov.draft.ctrl_x = (g_ov.draft.x1 + mx) * 0.5 - dy * 0.22;
            g_ov.draft.ctrl_y = (g_ov.draft.y1 + my) * 0.5 + dx * 0.22;
        } else if (g_ov.draft.type == TOOL_PEN ||
                   (g_ov.draft.type == TOOL_HIGHLIGHTER && !(g_ov.draft.style_flags & ANNOT_STYLE_RECT_HL)) ||
                   ((g_ov.draft.type == TOOL_MOSAIC || g_ov.draft.type == TOOL_BLUR) &&
                    (g_ov.draft.style_flags & ANNOT_STYLE_BRUSH_MOSAIC))) {
            if (g_ov.draft.pt_count == 0 ||
                hypot(mx - g_ov.draft.pts[g_ov.draft.pt_count - 1].x,
                      my - g_ov.draft.pts[g_ov.draft.pt_count - 1].y) >= 2.0) {
                annot_item_add_pt(&g_ov.draft, mx, my);
            }
        }
    } else {
        if (!g_ov.has_sel) {
            update_hover_region(mx, my, false);
        }
        int nh = -1;
        if (g_ov.tb.visible && mx >= g_ov.tb.x && mx <= g_ov.tb.x + g_ov.tb.w &&
            my >= g_ov.tb.y && my <= g_ov.tb.y + g_ov.tb.h) {
            for (int i = 0; i < PRIMARY_TB_COUNT; i++) {
                TbBtn *b = &g_ov.tb.btns[i];
                if (!b->is_sep && mx >= b->x && mx <= b->x + b->w && my >= b->y && my <= b->y + b->h) { nh = i; break; }
            }
        }
        g_ov.tb.hover_idx = nh;
        int mh = -1;
        if (g_ov.more_open && mx >= g_ov.more_rect.x && mx <= g_ov.more_rect.x + g_ov.more_rect.w &&
            my >= g_ov.more_rect.y && my <= g_ov.more_rect.y + g_ov.more_rect.h) {
            for (int i = 0; i < g_ov.more_item_count; i++) {
                Rect r = g_ov.more_item_rects[i];
                if (mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h) { mh = i; break; }
            }
        }
        g_ov.more_hover_idx = mh;
        update_hover_cursor(mx, my);
    }
    overlay_ensure_anim();
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static gboolean on_button_release(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)data;
    if (ev->button != 1) return TRUE;
    int mx = (int)ev->x, my = (int)ev->y;

    if (g_ov.measure_dragging) {
        g_ov.measure_dragging = false;
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }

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
            if (g_ov.mode == OVERLAY_FORMULA) { finish_formula(); return TRUE; }
            if (g_ov.mode == OVERLAY_TABLE) { finish_table(); return TRUE; }
            if (g_ov.mode == OVERLAY_TRANSLATE) { finish_translate(); return TRUE; }
            if (g_ov.mode == OVERLAY_ASK) { finish_ai_ask(); return TRUE; }
            if (g_ov.mode == OVERLAY_WATCH) { finish_watch(); return TRUE; }
            if (g_ov.mode == OVERLAY_PIN_LIVE) { finish_live_pin(); return TRUE; }
            run_qr_check();
        }
    } else if (g_ov.drag == DRAG_MOVE_SEL || g_ov.drag == DRAG_RESIZE_SEL) {
        g_ov.drag = DRAG_NONE;
        if (g_ov.has_sel) { g_last_sel = g_ov.sel; run_qr_check(); }
    } else if (g_ov.drag == DRAG_MOVE_ANNOT || g_ov.drag == DRAG_RESIZE_ANNOT) {
        g_ov.drag = DRAG_NONE;
    } else if (g_ov.drag == DRAG_ANNOT && g_ov.has_draft) {
        g_ov.draft.x2 = mx; g_ov.draft.y2 = my;
        annot_push(&g_ov.annots, &g_ov.draft);
        annot_item_free(&g_ov.draft);
        g_ov.has_draft = false; g_ov.drag = DRAG_NONE;
    }
    update_hover_cursor(mx, my);
    gtk_widget_queue_draw(g_ov.area);
    return TRUE;
}

static gboolean on_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
    (void)w; (void)data;
    if (!g_ov.has_sel && !g_ov.win_detect_disabled && !g_ov.window_only_mode && g_ov.hover_stack_count > 1) {
        if (ev->direction == GDK_SCROLL_UP) {
            if (g_ov.hover_level < g_ov.hover_stack_count - 1) g_ov.hover_level++;
        } else if (ev->direction == GDK_SCROLL_DOWN) {
            if (g_ov.hover_level > 0) g_ov.hover_level--;
        }
        g_ov.hover_win = g_ov.hover_stack[g_ov.hover_level];
        overlay_ensure_anim();
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
    }
    if (subbar_should_show()) {
        Annotation *sel_a = (g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count)
                                ? &g_ov.annots.items[g_ov.sel_annot_idx] : NULL;
        if (ev->direction == GDK_SCROLL_UP) {
            g_ov.thickness = fmin(14.0, g_ov.thickness + 1.0);
            g_ov.font_size = g_ov.font_size < 48 ? g_ov.font_size + 2 : 48;
        } else if (ev->direction == GDK_SCROLL_DOWN) {
            g_ov.thickness = fmax(1.0, g_ov.thickness - 1.0);
            g_ov.font_size = g_ov.font_size > 10 ? g_ov.font_size - 2 : 10;
        }
        if (sel_a) {
            sel_a->thickness = g_ov.thickness;
            if (sel_a->type == TOOL_TEXT) sel_a->font_size = g_ov.font_size;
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
        if (kv == GDK_KEY_Escape) { cancel_text_entry(); return TRUE; }
        if (ctrl && (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter)) { commit_text_entry(); return TRUE; }
        return FALSE;
    }

    if (kv == GDK_KEY_Escape && g_ov.more_open) {
        g_ov.more_open = false;
        g_ov.more_hover_idx = -1;
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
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
        if (g_ov.measure_mode && hypot(g_ov.m_p2.x - g_ov.m_p1.x, g_ov.m_p2.y - g_ov.m_p1.y) >= 3.0) {
            int ix = (int)fabs(g_ov.m_p2.x - g_ov.m_p1.x), iy = (int)fabs(g_ov.m_p2.y - g_ov.m_p1.y);
            char mb[96]; snprintf(mb, sizeof(mb), "dx=%dpx dy=%dpx dist=%.1fpx", ix, iy, hypot(ix, iy));
            clipboard_copy_text(mb); sholuna_notify("Sholuna 测距已复制", mb); return TRUE;
        }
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
            update_hover_region(g_ov.mx, g_ov.my, false);
            gtk_widget_queue_draw(g_ov.area); return TRUE;
        }
        if (kv == GDK_KEY_bracketright && !g_ov.win_detect_disabled && !g_ov.window_only_mode && g_ov.hover_stack_count > 1) {
            if (g_ov.hover_level < g_ov.hover_stack_count - 1) g_ov.hover_level++;
            g_ov.hover_win = g_ov.hover_stack[g_ov.hover_level];
            overlay_ensure_anim();
            gtk_widget_queue_draw(g_ov.area); return TRUE;
        }
        if (kv == GDK_KEY_bracketleft && !g_ov.win_detect_disabled && !g_ov.window_only_mode && g_ov.hover_stack_count > 1) {
            if (g_ov.hover_level > 0) g_ov.hover_level--;
            g_ov.hover_win = g_ov.hover_stack[g_ov.hover_level];
            overlay_ensure_anim();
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
    if (ctrl && (kv == GDK_KEY_k || kv == GDK_KEY_K)) { finish_ai_ask(); return TRUE; }
    if (!ctrl && !alt && (kv == GDK_KEY_d || kv == GDK_KEY_D) && (g_ov.has_sel || g_ov.measure_mode)) {
        g_ov.measure_mode = !g_ov.measure_mode;
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (ctrl && shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) { finish_export(COPY_MODE_FILE); return TRUE; }
    if (ctrl && alt && (kv == GDK_KEY_c || kv == GDK_KEY_C)) { finish_export(COPY_MODE_IMAGE); return TRUE; }
    if (ctrl && (kv == GDK_KEY_c || kv == GDK_KEY_C)) { finish_export(g_app.cfg.copy_mode); return TRUE; }
    if (!ctrl && !alt && shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) { finish_ocr(); return TRUE; }
    if (kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) { finish_export(g_app.cfg.copy_mode); return TRUE; }
    if (ctrl && (kv == GDK_KEY_t || kv == GDK_KEY_T)) { finish_pin(); return TRUE; }
    if (!ctrl && !alt && kv == GDK_KEY_Tab) {
        if (g_ov.has_sel) { finish_pin(); return TRUE; }
        /* Cycle: Smart Element -> Window Only -> Free Crosshair (Off) */
        if (!g_ov.win_detect_disabled && !g_ov.window_only_mode) {
            g_ov.window_only_mode = true;
        } else if (!g_ov.win_detect_disabled && g_ov.window_only_mode) {
            g_ov.window_only_mode = false;
            g_ov.win_detect_disabled = true;
        } else {
            g_ov.win_detect_disabled = false;
            g_ov.window_only_mode = false;
        }
        update_hover_region(g_ov.mx, g_ov.my, false);
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (g_ov.has_sel && !ctrl && !alt && kv == GDK_KEY_space) {
        g_ov.hide_toolbar = !g_ov.hide_toolbar;
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if ((kv == GDK_KEY_Delete || kv == GDK_KEY_BackSpace) &&
        g_ov.sel_annot_idx >= 0 && g_ov.sel_annot_idx < g_ov.annots.count) {
        annot_delete_at(&g_ov.annots, g_ov.sel_annot_idx);
        g_ov.sel_annot_idx = -1;
        gtk_widget_queue_draw(g_ov.area);
        return TRUE;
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

    if (!ctrl && !alt && (kv == GDK_KEY_f || kv == GDK_KEY_F)) {
        if (shift) {
            /* Fixed-size preset selection cycling */
            static const int PW[4] = { 1920, 1280, 800, 512 };
            static const int PH[4] = { 1080, 720, 600, 512 };
            static int pi = 0;
            int pw = PW[pi % 4], ph = PH[pi % 4];
            if (pw > g_ov.screen_bounds.w) pw = g_ov.screen_bounds.w;
            if (ph > g_ov.screen_bounds.h) ph = g_ov.screen_bounds.h;
            pi++;
            g_ov.sel = (Rect){ (g_ov.screen_bounds.w - pw) / 2, (g_ov.screen_bounds.h - ph) / 2, pw, ph };
            g_ov.has_sel = true; g_last_sel = g_ov.sel;
        } else {
            g_ov.sel_shape = (SelShape)((g_ov.sel_shape + 1) % 4);
        }
        gtk_widget_queue_draw(g_ov.area); return TRUE;
    }
    if (g_ov.has_sel && !ctrl && !alt) {
        switch (kv) {
            case GDK_KEY_v: case GDK_KEY_V: g_ov.tool = TOOL_SELECT; break;
            case GDK_KEY_exclam: case GDK_KEY_1:
                g_ov.tool = (g_ov.tool == TOOL_RECT) ? TOOL_ELLIPSE : TOOL_RECT; break;
            case GDK_KEY_at: case GDK_KEY_2:
                g_ov.tool = (g_ov.tool == TOOL_LINE) ? TOOL_POLYLINE : TOOL_LINE; g_ov.polyline_active = false; break;
            case GDK_KEY_numbersign: case GDK_KEY_3:
                g_ov.tool = (g_ov.tool == TOOL_ARROW) ? TOOL_CURVE_ARROW : TOOL_ARROW; break;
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
            case GDK_KEY_B:
                if (shift) {
                    g_ov.beautify = true;
                    g_ov.beautify_preset = (g_ov.beautify_preset + 1) % BEAUTIFY_PRESET_COUNT;
                } else { g_ov.beautify = !g_ov.beautify; }
                break;
            case GDK_KEY_b: g_ov.beautify = !g_ov.beautify; break;
            case GDK_KEY_A: if (shift) { finish_custom_action_menu(); return TRUE; } return FALSE;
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

static bool overlay_try_grab_kbd(void) {
    if (!g_app.overlay_active || !g_ov.win) return true;
    GdkWindow *gw = gtk_widget_get_window(g_ov.win);
    if (!gw) return false;
    Display *dpy = GDK_DISPLAY_XDISPLAY(gdk_window_get_display(gw));
    if (!dpy) return false;
    Window xid = GDK_WINDOW_XID(gw);
    XSetInputFocus(dpy, xid, RevertToPointerRoot, CurrentTime);
    int res = XGrabKeyboard(dpy, xid, True, GrabModeAsync, GrabModeAsync, CurrentTime);
    XFlush(dpy);
    if (res == GrabSuccess) {
        g_ov.kbd_grabbed = true;
        return true;
    }
    return false;
}

static gboolean overlay_grab_retry_cb(gpointer d) {
    (void)d;
    if (!g_app.overlay_active) { g_ov.grab_timer_id = 0; return G_SOURCE_REMOVE; }
    if (overlay_try_grab_kbd() || ++g_ov.grab_retries >= 15) {
        g_ov.grab_timer_id = 0;
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

static gboolean on_text_key_press(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w; (void)data;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    if (ev->keyval == GDK_KEY_Escape) { cancel_text_entry(); return TRUE; }
    if (ctrl && (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter)) {
        commit_text_entry(); return TRUE;
    }
    return FALSE;
}

void overlay_start(OverlayMode mode) {
    if (g_app.overlay_active || g_app.longshot_active || g_app.recorder_active) return;
    memset(&g_ov, 0, sizeof(g_ov));
    g_ov.mode = mode;
    g_ov.cur_color = PALETTE[0];
    g_ov.thickness = 4.0;
    g_ov.font_size = 19;
    snprintf(g_ov.font_family, sizeof(g_ov.font_family), "Noto Sans CJK SC");
    g_ov.style_flags = ANNOT_STYLE_BOLD;
    g_ov.mosaic_strength = 3;
    g_ov.upscale_2x = g_app.cfg.upscale_2x;
    g_ov.beautify = g_app.cfg.beautify_enabled;
    g_ov.beautify_preset = g_app.cfg.beautify_preset;
    g_ov.tb.hover_idx = -1;
    g_ov.sel_annot_idx = -1;
    g_ov.editing_text_idx = -1;
    annot_init(&g_ov.annots);

    g_ov.overlay_gen = ++g_ov_gen_seq;
    capture_list_window_rects(&g_ov.win_rects);
    g_ov.bg = capture_screen_shm(&g_ov.screen_bounds);
    if (!g_ov.bg) { sholuna_notify("Sholuna 错误", "无法抓取 X11 屏幕画面"); return; }
    cairo_surface_flush(g_ov.bg);
    overlay_rebuild_bg_dim();
    snapshot_push_surface_async(g_ov.bg);

    Display *dpy = capture_xdisplay();
    if (dpy) {
        Window r_ret, c_ret; int rx = 0, ry = 0, wx = 0, wy = 0; unsigned int mask = 0;
        if (XQueryPointer(dpy, DefaultRootWindow(dpy), &r_ret, &c_ret, &rx, &ry, &wx, &wy, &mask)) {
            g_ov.mx = rx; g_ov.my = ry;
            update_hover_region(rx, ry, false);
        }
    }

    g_app.overlay_active = true;
    g_ov.win = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_title(GTK_WINDOW(g_ov.win), "Sholuna Overlay");
    gtk_window_set_default_size(GTK_WINDOW(g_ov.win), g_ov.screen_bounds.w, g_ov.screen_bounds.h);
    gtk_widget_set_size_request(g_ov.win, g_ov.screen_bounds.w, g_ov.screen_bounds.h);
    gtk_window_move(GTK_WINDOW(g_ov.win), 0, 0);

    g_ov.fixed = gtk_fixed_new();
    g_ov.area = gtk_drawing_area_new();
    gtk_widget_set_size_request(g_ov.area, g_ov.screen_bounds.w, g_ov.screen_bounds.h);
    gtk_widget_set_can_focus(g_ov.area, TRUE);
    gtk_widget_add_events(g_ov.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_KEY_PRESS_MASK);

    g_ov.text_view = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_ov.text_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(g_ov.text_view), FALSE);
    g_signal_connect(g_ov.text_view, "key-press-event", G_CALLBACK(on_text_key_press), NULL);
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view)),
                     "changed", G_CALLBACK(on_text_buf_changed), NULL);

    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.area, 0, 0);
    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.text_view, 0, 0);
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
    gtk_widget_hide(g_ov.text_view);

    gdk_display_flush(gdk_display_get_default());
    GdkWindow *gw = gtk_widget_get_window(g_ov.win);
    if (gw) {
        app_register_own_window(GDK_WINDOW_XID(gw));
        overlay_set_cursor("crosshair");
    }
    overlay_spawn_detect();
    gtk_widget_grab_focus(g_ov.area);
    if (!overlay_try_grab_kbd()) {
        g_ov.grab_retries = 0;
        g_ov.grab_timer_id = g_timeout_add(25, overlay_grab_retry_cb, NULL);
    }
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

bool overlay_start_reedit(const char *image_path) {
    if (!image_path || !*image_path) return false;
    if (g_app.overlay_active || g_app.longshot_active || g_app.recorder_active) return false;
    cairo_surface_t *raw = NULL;
    AnnotList loaded; annot_init(&loaded);
    bool bfy = false; int bp = 0;
    if (!annot_load_project_for_image(image_path, &raw, &loaded, &bfy, &bp) || !raw) {
        annot_clear(&loaded);
        return false;
    }

    Display *dpy = capture_xdisplay();
    int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    int rw = cairo_image_surface_get_width(raw);
    int rh = cairo_image_surface_get_height(raw);
    int ox = (sw - rw) / 2, oy = (sh - rh) / 2;
    if (ox < 8) ox = 8;
    if (oy < 8) oy = 8;

    cairo_surface_t *canvas = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sw, sh);
    cairo_t *cr = cairo_create(canvas);
    cairo_set_source_rgb(cr, 0.09, 0.10, 0.14);
    cairo_paint(cr);
    cairo_set_source_surface(cr, raw, ox, oy);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(raw);

    memset(&g_ov, 0, sizeof(g_ov));
    g_ov.overlay_gen = ++g_ov_gen_seq;
    g_ov.mode = OVERLAY_SNIP;
    g_ov.bg = canvas;
    cairo_surface_flush(g_ov.bg);
    overlay_rebuild_bg_dim();
    g_ov.screen_bounds = (Rect){0, 0, sw, sh};
    g_ov.sel = (Rect){ox, oy, rw, rh};
    g_ov.has_sel = true;
    g_ov.cur_color = PALETTE[0];
    g_ov.thickness = 4.0;
    g_ov.font_size = 19;
    snprintf(g_ov.font_family, sizeof(g_ov.font_family), "Noto Sans CJK SC");
    g_ov.style_flags = ANNOT_STYLE_BOLD;
    g_ov.mosaic_strength = 3;
    g_ov.beautify = bfy;
    g_ov.beautify_preset = bp;
    g_ov.tb.hover_idx = -1;
    g_ov.sel_annot_idx = -1;
    g_ov.editing_text_idx = -1;
    g_ov.tool = TOOL_SELECT;
    snprintf(g_ov.reedit_path, sizeof(g_ov.reedit_path), "%s", image_path);
    clone_annot_list(&loaded, &g_ov.annots, (double)ox, (double)oy);
    annot_clear(&loaded);

    g_app.overlay_active = true;
    g_ov.win = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_window_set_title(GTK_WINDOW(g_ov.win), "Sholuna Overlay");
    gtk_window_set_default_size(GTK_WINDOW(g_ov.win), sw, sh);
    gtk_widget_set_size_request(g_ov.win, sw, sh);
    gtk_window_move(GTK_WINDOW(g_ov.win), 0, 0);

    g_ov.fixed = gtk_fixed_new();
    g_ov.area = gtk_drawing_area_new();
    gtk_widget_set_size_request(g_ov.area, sw, sh);
    gtk_widget_set_can_focus(g_ov.area, TRUE);
    gtk_widget_add_events(g_ov.area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    g_ov.text_view = gtk_text_view_new();
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_ov.text_view), GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(g_ov.text_view), FALSE);
    g_signal_connect(g_ov.text_view, "key-press-event", G_CALLBACK(on_text_key_press), NULL);
    g_signal_connect(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_ov.text_view)),
                     "changed", G_CALLBACK(on_text_buf_changed), NULL);
    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.area, 0, 0);
    gtk_fixed_put(GTK_FIXED(g_ov.fixed), g_ov.text_view, 0, 0);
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
    gtk_widget_hide(g_ov.text_view);
    gdk_display_flush(gdk_display_get_default());
    GdkWindow *gw = gtk_widget_get_window(g_ov.win);
    if (gw) { app_register_own_window(GDK_WINDOW_XID(gw)); overlay_set_cursor("default"); }
    gtk_widget_grab_focus(g_ov.area);
    if (!overlay_try_grab_kbd()) {
        g_ov.grab_retries = 0;
        g_ov.grab_timer_id = g_timeout_add(25, overlay_grab_retry_cb, NULL);
    }
    return true;
}
