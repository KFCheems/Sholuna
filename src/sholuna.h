#ifndef SHOLUNA_H
#define SHOLUNA_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include <cairo.h>
#include <gtk/gtk.h>
#include <X11/Xlib.h>

#define SHOLUNA_VERSION "3.1.0"
#define MAX_ANNOTATIONS 512
#define MAX_HISTORY 24
#define MAX_PINS 64
#define MAX_WIN_RECTS 2048
#define MAX_SNAPSHOTS 5
#define MAX_PIN_TRASH 16

typedef enum {
    COPY_MODE_AUTO = 0,   /* Default: smart per-app X11 clipboard (chat apps -> file URI only; others -> lossless PNG) */
    COPY_MODE_FILE = 1,   /* Always text/uri-list + x-special/gnome-copied-files only */
    COPY_MODE_IMAGE = 2   /* Always image/png lossless bytes */
} CopyMode;

typedef enum {
    TOOL_NONE = 0,
    TOOL_SELECT,
    TOOL_RECT,
    TOOL_ELLIPSE,
    TOOL_LINE,
    TOOL_ARROW,
    TOOL_PEN,
    TOOL_HIGHLIGHTER,
    TOOL_TEXT,
    TOOL_MOSAIC,
    TOOL_BLUR,
    TOOL_SPOTLIGHT,
    TOOL_MAGNIFIER,
    TOOL_NUMBER,
    TOOL_ERASER
} ToolType;

typedef enum {
    OVERLAY_SNIP = 0,
    OVERLAY_SNIP_COPY,
    OVERLAY_LONG,
    OVERLAY_RECORD,
    OVERLAY_OCR,
    OVERLAY_COLOR,
    OVERLAY_TRANSLATE,
    OVERLAY_PIN_LIVE
} OverlayMode;

typedef enum {
    COLOR_FMT_HEX = 0,
    COLOR_FMT_RGB,
    COLOR_FMT_HSL
} ColorFormat;

typedef struct {
    int x, y, w, h;
} Rect;

typedef struct {
    double r, g, b, a;
} Color;

typedef struct {
    double x, y;
} Pt;

typedef struct {
    ToolType type;
    Color color;
    double thickness;
    bool filled;
    double x1, y1, x2, y2;
    double target_x, target_y; /* Magnifier callout focal point */
    double zoom;               /* Magnifier callout zoom (default 2.5) */
    Pt *pts;
    int pt_count;
    int pt_cap;
    char *text;
    int font_size;
    int number;
} Annotation;

typedef struct {
    Annotation items[MAX_ANNOTATIONS];
    int count;
    Annotation redo_items[MAX_ANNOTATIONS];
    int redo_count;
    int next_number;
} AnnotList;

typedef struct {
    int x, y, w, h;
    int par_id;
    int line_id;
    char *text;
} OcrWord;

typedef struct {
    OcrWord *words;
    int count;
    int cap;
} OcrWordList;

typedef struct {
    char save_dir[PATH_MAX];
    CopyMode copy_mode;
    int png_level;          /* 0..9 */
    bool auto_save;
    bool upscale_2x;
    bool show_magnifier;
    bool show_notify;
    bool pin_dblclick_thumb;
    bool beautify_enabled;
    int beautify_radius;
    int beautify_shadow;
    bool beautify_transparent;
    bool pin_auto_ocr;
    bool pin_shadow;
    bool show_float_ball;
    int delay_sec;
    int rec_fps;            /* 15, 24, 30, 60 */
    char rec_fmt[16];       /* "gif", "mp4", "mp4rgb", "webp" */
    bool rec_keymouse_fx;
    bool rec_trim_preview;
    int scroll_interval_ms; /* 100..2000 */
    int scroll_steps;       /* wheel ticks per auto-scroll */
    char ai_api_url[512];
    char ai_model[128];
    char ai_api_key[256];
    char ai_target_lang[64];
    bool hotkeys_enabled;
    char hk_snip[64];         /* default "Ctrl+1" */
    char hk_delay[64];        /* default "Alt+1" */
    char hk_snip_copy[64];    /* default "Ctrl+Alt+1" */
    char hk_pin[64];          /* default "Ctrl+2" */
    char hk_restore_pin[64];  /* default "Ctrl+3" */
    char hk_close_pins[64];   /* default "Alt+2" */
    char hk_toggle_pins[64];  /* default "Ctrl+Shift+2" */
    char hk_ocr[64];          /* default "Ctrl+Alt+O" */
    char hk_record[64];       /* default "Ctrl+Alt+G" */
    char hk_translate[64];    /* default "Ctrl+Alt+Q" */
} PixConfig;

typedef struct {
    char path[PATH_MAX];
    int w, h;
    int64_t size_bytes;
    int64_t mtime;
} HistoryItem;

typedef struct {
    Rect rect;
    int z_group;   /* 0 = topmost visible top-level window, increasing downward */
    bool is_child; /* true for child subwindow belonging to z_group */
} WinRectEntry;

typedef struct {
    WinRectEntry items[MAX_WIN_RECTS];
    int count;
} WinRectList;

typedef struct {
    PixConfig cfg;
    HistoryItem history[MAX_HISTORY];
    int history_count;
    bool overlay_active;
    bool longshot_active;
    bool recorder_active;
    bool headless_mode;
    char socket_path[PATH_MAX];
    char config_path[PATH_MAX];
    int ipc_fd;
    guint ipc_watch_id;
    Window own_windows[MAX_PINS + 24];
    int own_win_count;
} PixApp;

extern PixApp g_app;

/* theme.c */
void theme_init(void);
void float_ball_set_visible(bool show);
void float_ball_toggle(void);
bool float_ball_is_visible(void);
void float_ball_cleanup(void);

/* config.c */
void config_init_defaults(PixConfig *cfg);
void config_get_paths(char *cfg_dir, size_t dir_sz, char *cfg_file, size_t file_sz);
void config_get_runtime_dir(const char *sub, char *out, size_t sz);
bool config_ensure_dirs(const PixConfig *cfg);
bool config_load(PixConfig *cfg);
bool config_save(const PixConfig *cfg);
void history_add(const char *path, int w, int h, int64_t size_bytes);
void history_scan_existing(void);
void sholuna_notify(const char *title, const char *body);
void app_register_own_window(Window w);
void app_unregister_own_window(Window w);
bool app_is_own_window(Window w);

/* capture.c */
cairo_surface_t *capture_region_shm(int x, int y, int w, int h);
cairo_surface_t *capture_screen_shm(Rect *out_bounds);
void capture_list_window_rects(WinRectList *list);
Rect capture_find_window_at(const WinRectList *list, int mx, int my, Rect screen_bounds);
int capture_get_window_stack_at(const WinRectList *list, int mx, int my, Rect screen_bounds,
                                Rect *out_stack, int max_stack);
void detect_ui_regions_on_surface(cairo_surface_t *surf, WinRectList *list);
Display *capture_xdisplay(void);
void snapshot_push_surface(cairo_surface_t *s);
void snapshot_push_surface_async(cairo_surface_t *s);
int snapshot_count(void);
cairo_surface_t *snapshot_load(int idx);

/* png_io.c */
cairo_surface_t *surface_crop(cairo_surface_t *src, Rect r);
cairo_surface_t *surface_clone_rgb24(cairo_surface_t *src);
cairo_surface_t *surface_clone_preserve(cairo_surface_t *src);
cairo_surface_t *surface_upscale_2x_crisp(cairo_surface_t *src);
cairo_surface_t *surface_apply_beautify(cairo_surface_t *src, int radius, int shadow_blur,
                                        bool transparent_bg);
bool surface_has_alpha(cairo_surface_t *surf);
bool png_save_surface(cairo_surface_t *surf, const char *path, int compression_level, int dpi);
uint8_t *png_encode_memory(cairo_surface_t *surf, int compression_level, int dpi, size_t *out_len);
cairo_surface_t *png_load_file(const char *path);
void make_screenshot_path(char *buf, size_t sz, const char *dir, const char *prefix, const char *ext);
void format_size_human(int64_t bytes, char *buf, size_t sz);

/* clipboard.c */
void clipboard_init(void);
void clipboard_cleanup(void);
bool clipboard_is_chat_app_name(const char *name);
bool clipboard_copy_smart(cairo_surface_t *surf, const char *filepath, int png_level, int dpi);
bool clipboard_copy_smart_file(const char *filepath);
bool clipboard_copy_file(const char *filepath);
bool clipboard_copy_image(cairo_surface_t *surf, int png_level, int dpi);
void clipboard_copy_text(const char *text);
bool clipboard_export_surface(cairo_surface_t *surf, CopyMode mode, bool upscale_2x,
                              char *out_path, size_t out_sz);
cairo_surface_t *clipboard_read_image(void);
char *clipboard_read_text(void);
char *uri_from_path(const char *filepath);
char *path_from_uri(const char *uri);

/* qr.c */
bool qr_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz);

/* annotate.c */
void annot_init(AnnotList *list);
void annot_clear(AnnotList *list);
void annot_item_free(Annotation *a);
void annot_item_add_pt(Annotation *a, double x, double y);
bool annot_push(AnnotList *list, const Annotation *a);
bool annot_undo(AnnotList *list);
bool annot_redo(AnnotList *list);
int annot_hit_index(const AnnotList *list, double x, double y, double radius);
void annot_get_bounds(const Annotation *a, double *x1, double *y1, double *x2, double *y2);
int annot_hit_handle(const Annotation *a, double x, double y, double radius);
void annot_move_handle(Annotation *a, int handle, double x, double y);
void annot_render_selection(cairo_t *cr, const Annotation *a, double ox, double oy);
bool annot_delete_at(AnnotList *list, int idx);
void annot_translate(Annotation *a, double dx, double dy);
bool annot_erase_at(AnnotList *list, double x, double y, double radius);
void annot_render_item(cairo_t *cr, cairo_surface_t *base_surf, const Annotation *a,
                       double ox, double oy);
void annot_render_all(cairo_t *cr, cairo_surface_t *base_surf, const AnnotList *list,
                      double ox, double oy);
cairo_surface_t *annot_bake(cairo_surface_t *base_surf, Rect crop, const AnnotList *list);
cairo_surface_t *annot_bake_ex(cairo_surface_t *base_surf, Rect crop, const AnnotList *list,
                               bool beautify);

/* ocr.c */
void ocr_words_init(OcrWordList *list);
void ocr_words_free(OcrWordList *list);
char *ocr_recognize_surface_sync(cairo_surface_t *surf);
bool ocr_extract_words_sync(cairo_surface_t *surf, OcrWordList *out);
void ocr_run_on_surface(cairo_surface_t *surf);

/* translate.c */
void translate_run_on_surface(cairo_surface_t *surf, int pin_x, int pin_y);

/* overlay.c */
void overlay_start(OverlayMode mode);
void overlay_start_delayed(int sec);
void overlay_cancel(void);

/* hotkey.c */
typedef enum {
    HK_SNIP = 0,
    HK_DELAY,
    HK_SNIP_COPY,
    HK_PIN,
    HK_RESTORE_PIN,
    HK_CLOSE_PINS,
    HK_TOGGLE_PINS,
    HK_OCR,
    HK_RECORD,
    HK_TRANSLATE,
    HK_COUNT
} HotkeyAction;

bool hotkey_parse_spec(const char *spec, unsigned int *out_mods, KeySym *out_sym);
void hotkey_init(void);
void hotkey_reload(void);
void hotkey_cleanup(void);
bool hotkey_is_grabbed(HotkeyAction act);
const char *hotkey_get_spec(HotkeyAction act);

/* pin.c */
void pin_create_from_surface(cairo_surface_t *surf, int x, int y, const char *saved_path);
void pin_create_live_region(Rect r);
void pin_create_from_file(const char *path);
void pin_create_from_clipboard(void);
void pin_create_from_text(const char *text);
bool pin_restore_last(void);
void pin_toggle_all_visibility(void);
void pin_disable_all_clickthrough(void);
void pin_close_all_to_trash(void);
void pin_close_all(void);
int pin_count(void);

/* longshot.c */
typedef struct {
    uint8_t *rgb;
    int w;
    int h;
    int cap_h;
    int max_h;
    int frame_h;
    int cur_y;             /* Logical canvas Y corresponding to row 0 of anchor_rgb */
    uint8_t *anchor_rgb;   /* Last matched frame RGB24 (never overwritten on failed match) */
    uint8_t *anchor_gray;  /* Cached grayscale of anchor_rgb */
    uint8_t *bot_static_rgb;
    int top_cut;           /* Top of active scrolling band */
    int bot_cut;           /* Bottom (exclusive) of active scrolling band */
    int bot_static;        /* Height of bottom static footer (frame_h - bot_cut) */
    int dyn_x0;
    int dyn_x1;
    int sidebar_fill_y;
    int prev_copy_x0;
    bool sbar_locked;
    int sbar_x0;
    int sbar_fill_y;
    uint8_t sbar_col_rgb[24 * 3];
    bool static_locked;
    int frame_count;
    int fail_streak;
    double last_match_err;
} ScrollStitcher;

bool stitcher_init(ScrollStitcher *st, int w, int max_h);
void stitcher_free(ScrollStitcher *st);
/* Returns >0 delta_y appended, 0 identical, -2 trimmed scroll-back, -1 mismatch/full */
int stitcher_add_frame(ScrollStitcher *st, const uint8_t *rgb24, int h);
cairo_surface_t *stitcher_finalize_surface(const ScrollStitcher *st);
void longshot_start(Rect r);

/* recorder.c */
void recorder_start(Rect r);
void recorder_stop_if_active(void);

/* tray.c */
void tray_init(void);
void tray_rebuild_menu(void);
void tray_show_preferences(void);
void tray_cleanup(void);

#endif /* SHOLUNA_H */
