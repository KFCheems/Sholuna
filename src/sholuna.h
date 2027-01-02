#ifndef SHOLUNA_H
#define SHOLUNA_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <limits.h>
#include <cairo.h>
#include <gtk/gtk.h>
#include <X11/Xlib.h>

#define SHOLUNA_VERSION "5.3.0"
#define MAX_ANNOTATIONS 512
#define MAX_HISTORY 64
#define MAX_PINS 64
#define MAX_WIN_RECTS 2048
#define MAX_SNAPSHOTS 5
#define MAX_PIN_TRASH 16
#define MAX_ACTIONS 16

/* Annotation style bitmask flags */
#define ANNOT_STYLE_DASHED       (1u << 0)
#define ANNOT_STYLE_DOUBLE_ARROW (1u << 1)
#define ANNOT_STYLE_BOLD         (1u << 2)
#define ANNOT_STYLE_ITALIC       (1u << 3)
#define ANNOT_STYLE_OUTLINE      (1u << 4)
#define ANNOT_STYLE_TEXT_BG      (1u << 5)
#define ANNOT_STYLE_RECT_HL      (1u << 6)
#define ANNOT_STYLE_BRUSH_MOSAIC (1u << 7)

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
    TOOL_ERASER,
    TOOL_POLYLINE,
    TOOL_CURVE_ARROW,
    TOOL_AUTO_MOSAIC
} ToolType;

typedef enum {
    SEL_SHAPE_RECT = 0,
    SEL_SHAPE_ROUND_RECT,
    SEL_SHAPE_ELLIPSE,
    SEL_SHAPE_FREEHAND
} SelShape;

typedef enum {
    BEAUTIFY_TRANSPARENT = 0,
    BEAUTIFY_AURORA,
    BEAUTIFY_SUNSET,
    BEAUTIFY_MINT,
    BEAUTIFY_OBSIDIAN,
    BEAUTIFY_SAKURA,
    BEAUTIFY_WHITE_CARD,
    BEAUTIFY_MACOS_MOCKUP,
    BEAUTIFY_PRESET_COUNT
} BeautifyPreset;

typedef enum {
    OVERLAY_SNIP = 0,
    OVERLAY_SNIP_COPY,
    OVERLAY_LONG,
    OVERLAY_RECORD,
    OVERLAY_OCR,
    OVERLAY_COLOR,
    OVERLAY_TRANSLATE,
    OVERLAY_PIN_LIVE,
    OVERLAY_FORMULA,
    OVERLAY_TABLE,
    OVERLAY_ASK,
    OVERLAY_WATCH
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
    uint32_t style_flags;
    int strength;              /* 1..5 for mosaic/blur intensity */
    char font_family[32];      /* e.g. "Noto Sans CJK SC", "Noto Serif CJK SC", "Noto Sans Mono CJK SC" */
    Color bg_color;            /* text badge background when ANNOT_STYLE_TEXT_BG */
    double x1, y1, x2, y2;
    double ctrl_x, ctrl_y;     /* quadratic control point for TOOL_CURVE_ARROW */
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
    char name[64];
    char cmd[512];
} CustomAction;

typedef struct {
    uint64_t id;
    int w, h;
    char group[32];
    bool locked;
    bool thumb_mode;
    bool is_live;
    bool is_anim;
} PinInfo;

typedef struct {
    char save_dir[PATH_MAX];
    char save_format[16];     /* "png", "jpg", "webp", "avif", "bmp", "pdf" */
    char ui_theme[16];        /* "light" (default Moonlight Pearl) or "dark" */
    int save_quality;         /* 1..100 */
    char filename_tpl[128];   /* e.g. "Sholuna_%Y%m%d_%H%M%S" */
    CopyMode copy_mode;
    int png_level;            /* 0..9 */
    bool auto_save;
    bool upscale_2x;
    bool show_magnifier;
    bool show_notify;
    bool pin_dblclick_thumb;
    bool beautify_enabled;
    int beautify_preset;      /* BeautifyPreset */
    int beautify_radius;
    int beautify_shadow;
    int beautify_padding;
    bool beautify_transparent;
    char watermark_text[128];
    uint64_t hidden_tools_mask;
    bool pin_auto_ocr;
    bool pin_shadow;
    char pin_border_hex[16];
    int pin_border_width;
    bool show_float_ball;
    int delay_sec;
    int rec_fps;              /* 15, 24, 30, 60 */
    char rec_fmt[16];         /* "gif", "mp4", "mp4rgb", "webp", "apng" */
    bool rec_keymouse_fx;
    bool rec_trim_preview;
    bool rec_sys_audio;
    bool rec_mic_audio;
    bool rec_webcam;
    bool rec_hw_accel;        /* VAAPI H.264 GPU encode auto-probe */
    double watch_thresh_pct;  /* 0.1..50.0% pixel change trigger */
    int watch_interval_ms;    /* 200..5000 ms */
    int rec_countdown;        /* 0, 3, 5 */
    bool rec_draw_mouse;      /* x11grab -draw_mouse */
    char rec_sys_dev[192];    /* "auto" or PulseAudio/PipeWire monitor name */
    char rec_mic_dev[192];    /* "auto" or PulseAudio/PipeWire source name */
    int scroll_interval_ms;   /* 100..2000 */
    int scroll_steps;         /* wheel ticks per auto-scroll */
    char ai_api_url[512];
    char ai_model[128];
    char ai_api_key[256];
    char ai_target_lang[64];
    bool hotkeys_enabled;
    bool hk_disable_fullscreen;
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
    int16_t frame_l, frame_r, frame_t, frame_b; /* SSD WM frame extents (0 for CSD/children) */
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
    bool watch_active;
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
bool theme_is_dark(void);
void theme_reload(void);
void theme_apply_window(GtkWidget *win);
void theme_apply_hud_window(GtkWidget *win);
void theme_apply_menu(GtkWidget *menu);
void theme_apply_dark_window(GtkWidget *win);
void theme_apply_dark_menu(GtkWidget *menu);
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
void history_remove_path(const char *path);
void history_scan_existing(void);
void sholuna_notify(const char *title, const char *body);
void app_register_own_window(Window w);
void app_unregister_own_window(Window w);
bool app_is_own_window(Window w);

/* simd.c */
bool simd_has_avx2(void);
uint64_t simd_row_sad_u8_scalar(const uint8_t *a, const uint8_t *b, int len);
uint64_t simd_row_sad_u8(const uint8_t *a, const uint8_t *b, int len);
void simd_rgb24_to_gray(const uint8_t *rgb, uint8_t *gray, size_t pixels);
void simd_rgb24_to_gray_scalar(const uint8_t *rgb, uint8_t *gray, size_t pixels);
void simd_bgrx_to_rgb24_opaque(const uint8_t *src, uint8_t *dst, int w, int h,
                               int src_stride, int dst_stride);
void simd_bgra_to_rgb24(const uint32_t *src, uint8_t *dst, int w);
void simd_bgra_to_gray(const uint32_t *src, uint8_t *dst, int w);
void simd_bgra_unpremul_rgba(const uint32_t *src, uint8_t *dst, int w);
void simd_darken_rgb24(const uint8_t *src, uint8_t *dst, int w, int h,
                       int src_stride, int dst_stride,
                       uint8_t bg_r, uint8_t bg_g, uint8_t bg_b, int alpha_256);
void simd_box_blur_h_u8(const uint8_t *src, uint8_t *dst, int w, int h, int rad);
void simd_box_blur_v_u8(const uint8_t *src, uint8_t *dst, int w, int h, int rad);
void simd_box_blur_h_rgb(const uint8_t *src, uint8_t *dst, int w, int h, int rad);
void simd_box_blur_v_rgb(const uint8_t *src, uint8_t *dst, int w, int h, int rad);
void simd_extract_edge_mask_row(const uint8_t *gp, const uint8_t *gc, const uint8_t *gn,
                                uint8_t *mask, int w, int thresh);
void simd_match_gray_masked(const uint8_t *g1, const uint8_t *m1,
                            const uint8_t *g2, const uint8_t *m2,
                            int len, int thresh,
                            uint64_t *out_compared, uint64_t *out_mismatch);
size_t simd_diff_row_bgra(const uint32_t *a, const uint32_t *b, uint32_t *heat_out,
                          int w, int thresh, int *out_first_x, int *out_last_x);
size_t simd_diff_count_rgb24_scalar(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh);
size_t simd_diff_count_rgb24(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh);
void simd_qr_threshold_row(const uint8_t *gray_row, const uint32_t *integ_top,
                           const uint32_t *integ_bot, uint8_t *bin_row,
                           int w, int rad, int y0, int y1, uint32_t bias);

/* index.c */
typedef struct {
    char path[PATH_MAX];
    char snippet[256];
    char tags[128];
    bool starred;
    int w, h;
    int64_t mtime;
} IndexHit;

bool index_init(void);
bool index_init_at_path(const char *db_path);
void index_close(void);
void index_enqueue_async(const char *path);
bool index_upsert_sync(const char *path, const char *ocr_text, int w, int h, int64_t mtime);
int index_search(const char *query, bool only_starred, IndexHit *out, int max_n);
bool index_set_star(const char *path, bool starred);
bool index_set_tags(const char *path, const char *tags);
bool index_get_meta(const char *path, bool *starred, char *tags_out, size_t tags_sz);
void index_remove(const char *path);
void index_stats(int *total, int *indexed);
void index_rebuild_all_async(void);

/* actions.c */
void actions_load(void);
bool actions_save(void);
int actions_count(void);
const CustomAction *actions_get(int idx);
bool actions_run_on_file(int idx, const char *filepath, int w, int h);
bool actions_run_by_name(const char *name, const char *filepath, int w, int h);
void actions_show_editor(GtkWindow *parent);

/* capture.c */
cairo_surface_t *capture_region_shm(int x, int y, int w, int h);
cairo_surface_t *capture_screen_shm(Rect *out_bounds);
void capture_cleanup_shm(void);
void capture_list_window_rects(WinRectList *list);
Rect capture_find_window_at(const WinRectList *list, int mx, int my, Rect screen_bounds);
int capture_get_window_stack_at(const WinRectList *list, int mx, int my, Rect screen_bounds,
                                Rect *out_stack, int max_stack);
int capture_get_window_stack_ex(const WinRectList *list, int mx, int my, Rect screen_bounds,
                                Rect *out_stack, int max_stack,
                                int *out_default_level, int *out_win_level);
void detect_ui_regions_on_surface(cairo_surface_t *surf, WinRectList *list);
int detect_atspi_regions(WinRectList *list);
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
cairo_surface_t *surface_apply_shape_mask(cairo_surface_t *src, SelShape shape, int radius,
                                          const Pt *poly_pts, int poly_count);
cairo_surface_t *surface_apply_beautify_ex(cairo_surface_t *src, int preset, int radius,
                                           int shadow_blur, int padding, const char *watermark);
cairo_surface_t *surface_apply_beautify(cairo_surface_t *src, int radius, int shadow_blur,
                                        bool transparent_bg);
const char *beautify_preset_name(int preset);
bool surface_has_alpha(cairo_surface_t *surf);
bool png_save_surface(cairo_surface_t *surf, const char *path, int compression_level, int dpi);
bool image_save_surface(cairo_surface_t *surf, const char *path, const char *fmt,
                        int quality, int png_level, int dpi);
bool image_save_multipage_pdf(cairo_surface_t **pages, int count, const char *path, int dpi);
bool image_save_svg_annotated(cairo_surface_t *base_surf, const AnnotList *list, const char *path);
uint8_t *png_encode_memory(cairo_surface_t *surf, int compression_level, int dpi, size_t *out_len);
cairo_surface_t *png_load_file(const char *path);
void expand_filename_template(char *buf, size_t sz, const char *dir, const char *tpl,
                              int w, int h, const char *ext);
void make_screenshot_path(char *buf, size_t sz, const char *dir, const char *prefix, const char *ext);
void format_size_human(int64_t bytes, char *buf, size_t sz);

/* clipboard.c */
void clipboard_init(void);
void clipboard_cleanup(void);
bool clipboard_is_chat_app_name(const char *name);
bool clipboard_copy_smart(cairo_surface_t *surf, const char *filepath, int png_level, int dpi);
bool clipboard_set_smart_with_bytes(const char *filepath, uint8_t *png_bytes, size_t png_len);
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
bool barcode_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz);
bool code_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz, bool *out_is_barcode);
cairo_surface_t *qr_encode_surface(const char *text, int pixel_scale);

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
bool annot_save_sidecar(const char *slna_path, const AnnotList *list, const char *raw_img_path,
                        bool beautify, int beautify_preset);
bool annot_load_sidecar(const char *slna_path, AnnotList *list, char *raw_img_out, size_t raw_sz,
                        bool *beautify, int *beautify_preset);
bool annot_save_project_for_image(const char *image_path, cairo_surface_t *raw_crop,
                                  const AnnotList *list, bool beautify, int beautify_preset);
bool annot_has_project_for_image(const char *image_path);
bool annot_load_project_for_image(const char *image_path, cairo_surface_t **out_raw,
                                  AnnotList *list, bool *beautify, int *beautify_preset);

/* ocr.c */
void ocr_words_init(OcrWordList *list);
void ocr_words_free(OcrWordList *list);
char *ocr_recognize_surface_sync(cairo_surface_t *surf);
bool ocr_extract_words_sync(cairo_surface_t *surf, OcrWordList *out);
void ocr_run_on_surface(cairo_surface_t *surf);

/* ai_vision.c */
char *ai_vision_chat_surface_sync(cairo_surface_t *surf, const char *prompt, char **out_err);
char *formula_latex_to_typst(const char *latex);
char *formula_latex_to_asciimath(const char *latex);
char *formula_latex_to_mathml(const char *latex);
char *formula_latex_to_pango_preview(const char *latex);
void ai_formula_run_on_surface(cairo_surface_t *surf);
void ai_table_run_on_surface(cairo_surface_t *surf);
void ai_ask_run_on_surface(cairo_surface_t *surf);
int ai_smart_redact_surface_sync(cairo_surface_t *surf, const OcrWordList *wl,
                                 Rect *out_rects, int max_rects);
char *ai_extract_first_code_block(const char *md);
bool table_export_csv(char ***cells, int rows, int cols, const char *path);
bool table_export_markdown(char ***cells, int rows, int cols, char **out_md);
bool table_export_xlsx(char ***cells, int rows, int cols, const char *path);

/* translate.c */
void translate_run_on_surface(cairo_surface_t *surf, int pin_x, int pin_y);

/* diff.c */
typedef struct {
    size_t changed_px;
    size_t total_px;
    double diff_pct;
    Rect bbox;
} DiffStats;

DiffStats diff_compute_stats(cairo_surface_t *a, cairo_surface_t *b, int thresh);
cairo_surface_t *diff_render_heatmap(cairo_surface_t *a, cairo_surface_t *b, int thresh,
                                     DiffStats *out_stats);
void diff_show_surfaces(cairo_surface_t *a, cairo_surface_t *b,
                        const char *label_a, const char *label_b);
bool diff_show_files(const char *path_a, const char *path_b);

/* workspace.c */
typedef struct {
    int x, y;
    double zoom, opacity;
    int rot_deg;
    bool flip_h, flip_v;
    bool has_shadow, locked, thumb_mode, grayscale, invert;
    int brightness;
    char group[32];
} PinWsMeta;

bool workspace_save_named(const char *name);
bool workspace_load_named(const char *name);
int workspace_list_names(char out[][64], int max_n);
bool workspace_delete_named(const char *name);

/* watch.c */
void watch_start(Rect r);
void watch_stop_if_active(void);

/* overlay.c */
typedef struct {
    int bit_id;
    const char *label;
} OverlayToolOption;
int overlay_get_customizable_tools(const OverlayToolOption **out);
void overlay_start(OverlayMode mode);
void overlay_start_delayed(int sec);
bool overlay_start_reedit(const char *image_path);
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
bool pin_create_from_gif_file(const char *path, int x, int y);
void pin_create_from_clipboard(void);
void pin_create_from_text(const char *text);
char *pin_markdown_to_pango_markup(const char *md);
void pin_create_whiteboard(int w, int h);
bool pin_restore_last(void);
void pin_toggle_all_visibility(void);
void pin_disable_all_clickthrough(void);
void pin_close_all_to_trash(void);
void pin_close_all(void);
void pin_all_thumbnail(bool thumb);
void pin_group_toggle(const char *group);
void pin_group_close(const char *group);
bool pin_merge_visible(int mode); /* 0 = horizontal, 1 = vertical, 2 = layout */
int pin_list_snapshot(PinInfo *out, int max_n);
void pin_focus_by_id(uint64_t id);
void pin_close_by_id(uint64_t id);
bool pin_diff_top_two(void);
int pin_export_workspace_items(const char *ws_dir, FILE *manifest_fp);
void pin_create_from_workspace_entry(const char *img_path, const char *slna_path, const PinWsMeta *m);
int pin_count(void);

/* longshot.c */
typedef struct {
    uint8_t *rgb;
    int w;
    int h;
    int cap_h;
    int max_h;
    int frame_h;
    int orig_w;
    int orig_h;
    bool horizontal;       /* true = transpose frames so horizontal stitch reuses vertical engine */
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
    int top_static_streak;
    int frame_count;
    int fail_streak;
    double last_match_err;
} ScrollStitcher;

bool stitcher_init(ScrollStitcher *st, int w, int max_h);
bool stitcher_init_ex(ScrollStitcher *st, int w, int h, int max_extent, bool horizontal);
void stitcher_free(ScrollStitcher *st);
/* Returns >0 delta appended, 0 identical, -2 trimmed scroll-back, -1 mismatch/full */
int stitcher_add_frame(ScrollStitcher *st, const uint8_t *rgb24, int h);
cairo_surface_t *stitcher_finalize_surface(const ScrollStitcher *st);
Rect surface_auto_trim_margins(cairo_surface_t *surf);
void longshot_start(Rect r);

/* recorder.c */
int recorder_list_audio_sources(bool monitors, char out[][192], int max_n);
bool recorder_probe_vaapi(char *dev_out, size_t sz);
void recorder_start(Rect r);
void recorder_stop_if_active(void);

/* gallery.c */
void gallery_show_window(void);

/* tray.c */
void tray_init(void);
void tray_rebuild_menu(void);
void tray_show_preferences(void);
void tray_cleanup(void);

#endif /* SHOLUNA_H */
