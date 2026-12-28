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
#include <sys/stat.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

typedef struct PinWin {
    uint64_t id;
    GtkWidget *win;
    GtkWidget *area;
    GtkWidget *edit_bar;
    GtkWidget *edit_tool_btns[19];
    int edit_tool_ids[19];
    int edit_tool_count;
    GtkWidget *edit_color_btns[6];
    GtkWidget *edit_thick_btns[3];
    GtkWidget *edit_dash_btn;
    GtkWidget *edit_fill_btn;
    cairo_surface_t *surf;
    cairo_surface_t *disp_surf; /* Cached filtered RGB24 surface (grayscale/invert/brightness) */
    char saved_path[PATH_MAX];

    int base_x, base_y;
    double zoom;
    double opacity;
    int rot_deg;
    bool flip_h, flip_v;
    bool has_shadow;
    bool locked;
    bool hide_marks;
    bool grayscale;
    bool invert;
    int brightness; /* -80..+80 step 10 */
    bool others_hidden;
    bool thumb_mode;
    double saved_zoom;
    int saved_x, saved_y;
    bool click_through;
    bool hovered;

    /* Live region mirror pin */
    bool is_live;
    bool live_paused;
    Rect live_rect;
    guint live_timer;

    /* Animated GIF/WebP pin */
    bool is_anim;
    bool anim_paused;
    GdkPixbufAnimation *anim;
    GdkPixbufAnimationIter *anim_iter;
    guint anim_timer;

    /* Group & In-Pin Crop */
    char group[32];
    bool cropping;
    bool crop_dragging;
    Rect crop_rect;
    int crop_px, crop_py;

    /* Direct OCR text selection on Pin (贴图直接划词复制) */
    OcrWordList ocr_words;
    bool ocr_ready;
    bool selecting_text;
    int sel_start_idx;
    int sel_end_idx;

    bool dragging;
    bool shift_drag_ready;
    int drag_start_rx, drag_start_ry;
    int drag_win_x, drag_win_y;
    uint8_t snap_edges; /* 1=L, 2=R, 4=T, 8=B */

    bool edit_mode;
    ToolType edit_tool;
    Color edit_color;
    double edit_thickness;
    uint32_t edit_flags;
    bool edit_filled;
    int sel_annot_idx;
    int annot_handle;
    bool moving_annot;
    bool resizing_annot;
    double last_ix, last_iy;
    bool polyline_active;
    AnnotList annots;
    Annotation draft;
    bool has_draft;
    bool drawing_annot;

    char hud_text[64];
    guint hud_timer;

    /* In-Pin Ctrl+F OCR live search bar */
    GtkWidget *find_bar;
    GtkWidget *find_entry;
    GtkWidget *find_lbl;
    char find_query[128];
    int find_matches[256];
    int find_count;
    int find_idx;
} PinWin;

static PinWin *g_pins[MAX_PINS];
static int g_pin_count = 0;
static bool g_pins_hidden = false;
static uint64_t g_next_pin_id = 1;

static void pin_update_size(PinWin *p);
static void pin_start_ocr(PinWin *p);
static void pin_reposition_edit_bar(PinWin *p);

static void pin_invalidate_disp(PinWin *p) {
    if (p->disp_surf) { cairo_surface_destroy(p->disp_surf); p->disp_surf = NULL; }
}

static void apply_pin_filters(cairo_surface_t *surf, bool gray, bool inv, int bright) {
    if (!surf || (!gray && !inv && bright == 0)) return;
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint8_t *data = cairo_image_surface_get_data(surf);
    bool argb = (cairo_image_surface_get_format(surf) == CAIRO_FORMAT_ARGB32);
    int delta = bright * 255 / 100;
    for (int y = 0; y < h; y++) {
        uint32_t *row = (uint32_t *)(data + (size_t)y * (size_t)stride);
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];
            uint32_t a = argb ? ((px >> 24) & 0xFFu) : 255u;
            if (argb && a == 0) { row[x] = 0; continue; }
            int r, g, b;
            if (argb && a < 255u) {
                r = (int)(((px >> 16) & 0xFFu) * 255u / a);
                g = (int)(((px >> 8) & 0xFFu) * 255u / a);
                b = (int)((px & 0xFFu) * 255u / a);
            } else {
                r = (int)((px >> 16) & 0xFFu);
                g = (int)((px >> 8) & 0xFFu);
                b = (int)(px & 0xFFu);
            }
            r += delta; g += delta; b += delta;
            if (r < 0) r = 0; else if (r > 255) r = 255;
            if (g < 0) g = 0; else if (g > 255) g = 255;
            if (b < 0) b = 0; else if (b > 255) b = 255;
            if (gray) {
                int l = (77 * r + 150 * g + 29 * b) >> 8;
                r = g = b = l;
            }
            if (inv) {
                r = 255 - r; g = 255 - g; b = 255 - b;
            }
            if (argb && a < 255u) {
                r = (int)((uint32_t)r * a / 255u);
                g = (int)((uint32_t)g * a / 255u);
                b = (int)((uint32_t)b * a / 255u);
            }
            row[x] = (a << 24) | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
        }
    }
    cairo_surface_mark_dirty(surf);
}

static cairo_surface_t *pin_display_surface(PinWin *p) {
    if (!p->grayscale && !p->invert && p->brightness == 0) return p->surf;
    if (!p->disp_surf) {
        p->disp_surf = surface_clone_preserve(p->surf);
        apply_pin_filters(p->disp_surf, p->grayscale, p->invert, p->brightness);
    }
    return p->disp_surf ? p->disp_surf : p->surf;
}

static PinWin *find_pin_by_id(uint64_t id) {
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i]->id == id) return g_pins[i];
    }
    return NULL;
}

int pin_count(void) { return g_pin_count; }

static int pin_shadow_pad(const PinWin *p) {
    return (p->has_shadow && !p->thumb_mode) ? 10 : 0;
}

static void pin_display_size(const PinWin *p, int *out_w, int *out_h) {
    if (p->thumb_mode) { *out_w = 76; *out_h = 76; return; }
    int sw = cairo_image_surface_get_width(p->surf);
    int sh = cairo_image_surface_get_height(p->surf);
    bool swap = (p->rot_deg == 90 || p->rot_deg == 270);
    int dw = swap ? sh : sw, dh = swap ? sw : sh;
    *out_w = (int)(dw * p->zoom + 0.5);
    *out_h = (int)(dh * p->zoom + 0.5);
    if (*out_w < 16) *out_w = 16;
    if (*out_h < 16) *out_h = 16;
}

static gboolean hud_clear_cb(gpointer data) {
    PinWin *p = (PinWin *)data;
    p->hud_timer = 0; p->hud_text[0] = '\0';
    if (p->area) gtk_widget_queue_draw(p->area);
    return G_SOURCE_REMOVE;
}

static void pin_show_hud(PinWin *p, const char *txt) {
    snprintf(p->hud_text, sizeof(p->hud_text), "%s", txt);
    if (p->hud_timer) g_source_remove(p->hud_timer);
    p->hud_timer = g_timeout_add(1100, hud_clear_cb, p);
    if (p->area) gtk_widget_queue_draw(p->area);
}

static cairo_surface_t *pin_build_rendered_surface(PinWin *p) {
    int sw = cairo_image_surface_get_width(p->surf);
    int sh = cairo_image_surface_get_height(p->surf);
    cairo_surface_t *src = pin_display_surface(p);
    bool has_alpha = surface_has_alpha(src);
    cairo_surface_t *baked = p->hide_marks
        ? surface_clone_preserve(src)
        : annot_bake(src, (Rect){0, 0, sw, sh}, &p->annots);
    if (!baked) return NULL;
    bool swap = (p->rot_deg == 90 || p->rot_deg == 270);
    int dw = swap ? sh : sw, dh = swap ? sw : sh;
    cairo_format_t fmt = (has_alpha || surface_has_alpha(baked)) ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24;
    cairo_surface_t *out = cairo_image_surface_create(fmt, dw, dh);
    cairo_t *cr = cairo_create(out);
    if (fmt == CAIRO_FORMAT_ARGB32) {
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
        cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    }
    cairo_translate(cr, dw * 0.5, dh * 0.5);
    cairo_rotate(cr, (double)p->rot_deg * M_PI / 180.0);
    cairo_scale(cr, p->flip_h ? -1.0 : 1.0, p->flip_v ? -1.0 : 1.0);
    cairo_set_source_surface(cr, baked, -sw * 0.5, -sh * 0.5);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_destroy(baked);
    cairo_surface_flush(out);
    return out;
}

static void pin_ensure_saved_file(PinWin *p) {
    struct stat st;
    if (p->saved_path[0] && stat(p->saved_path, &st) == 0 && p->annots.count == 0 &&
        p->rot_deg == 0 && !p->flip_h && !p->flip_v && !p->is_live &&
        !p->grayscale && !p->invert && p->brightness == 0) return;
    config_ensure_dirs(&g_app.cfg);
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (!out) return;
    make_screenshot_path(p->saved_path, sizeof(p->saved_path), g_app.cfg.save_dir, "Sholuna_pin", "png");
    if (png_save_surface(out, p->saved_path, g_app.cfg.png_level, 96)) {
        history_add(p->saved_path, cairo_image_surface_get_width(out),
                    cairo_image_surface_get_height(out), 0);
    }
    cairo_surface_destroy(out);
}

/* ---- Pin Trash / Restore ---- */
static void trash_paths(int idx, char *png_p, size_t psz, char *meta_p, size_t msz) {
    char dir[PATH_MAX - 32];
    config_get_runtime_dir("sholuna-trash", dir, sizeof(dir));
    snprintf(png_p, psz, "%s/pin_%d.png", dir, idx);
    snprintf(meta_p, msz, "%s/pin_%d.meta", dir, idx);
}

static int trash_count(void) {
    int n = 0;
    for (int i = 0; i < MAX_PIN_TRASH; i++) {
        char pp[PATH_MAX], mp[PATH_MAX]; trash_paths(i, pp, sizeof(pp), mp, sizeof(mp));
        struct stat st;
        if (stat(pp, &st) == 0) n++;
        else break;
    }
    return n;
}

static void trash_push_pin(PinWin *p) {
    if (!p->surf) return;
    for (int i = MAX_PIN_TRASH - 1; i > 0; i--) {
        char op[PATH_MAX], om[PATH_MAX], np[PATH_MAX], nm[PATH_MAX];
        trash_paths(i - 1, op, sizeof(op), om, sizeof(om));
        trash_paths(i, np, sizeof(np), nm, sizeof(nm));
        struct stat st;
        if (stat(op, &st) == 0) { rename(op, np); rename(om, nm); }
    }
    char p0[PATH_MAX], m0[PATH_MAX];
    trash_paths(0, p0, sizeof(p0), m0, sizeof(m0));
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { png_save_surface(out, p0, 2, 96); cairo_surface_destroy(out); }
    int wx = p->base_x, wy = p->base_y;
    if (p->win) gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
    FILE *fp = fopen(m0, "w");
    if (fp) {
        fprintf(fp, "%d %d %.4f %.4f %d\n", wx, wy, p->zoom, p->opacity, p->rot_deg);
        fclose(fp);
    }
}

bool pin_restore_last(void) {
    if (trash_count() == 0) {
        sholuna_notify("Sholuna 贴图", "没有可还原的已关闭贴图");
        return false;
    }
    char p0[PATH_MAX], m0[PATH_MAX];
    trash_paths(0, p0, sizeof(p0), m0, sizeof(m0));
    int wx = 160, wy = 140, rot = 0; double z = 1.0, op = 1.0;
    FILE *fp = fopen(m0, "r");
    if (fp) { if (fscanf(fp, "%d %d %lf %lf %d", &wx, &wy, &z, &op, &rot) < 2) {} fclose(fp); }
    cairo_surface_t *s = png_load_file(p0);
    unlink(p0); unlink(m0);
    for (int i = 1; i < MAX_PIN_TRASH; i++) {
        char op_p[PATH_MAX], om[PATH_MAX], np[PATH_MAX], nm[PATH_MAX];
        trash_paths(i, op_p, sizeof(op_p), om, sizeof(om));
        trash_paths(i - 1, np, sizeof(np), nm, sizeof(nm));
        struct stat st;
        if (stat(op_p, &st) == 0) { rename(op_p, np); rename(om, nm); }
    }
    if (!s) return false;
    pin_create_from_surface(s, wx, wy, NULL);
    cairo_surface_destroy(s);
    if (g_pin_count > 0) {
        PinWin *np = g_pins[g_pin_count - 1];
        np->zoom = z > 0.1 ? z : 1.0;
        np->opacity = op > 0.2 ? op : 1.0;
        np->rot_deg = rot;
        gtk_widget_set_opacity(np->win, np->opacity);
        pin_update_size(np);
    }
    return true;
}

static void pin_update_size(PinWin *p) {
    int sw = cairo_image_surface_get_width(p->surf);
    int sh = cairo_image_surface_get_height(p->surf);
    bool swap = (p->rot_deg == 90 || p->rot_deg == 270);
    int dw = swap ? sh : sw, dh = swap ? sw : sh;
    int pad = pin_shadow_pad(p);
    int ww, wh;
    if (p->thumb_mode) { ww = 76; wh = 76; }
    else {
        ww = (int)(dw * p->zoom + 0.5) + pad * 2;
        wh = (int)(dh * p->zoom + 0.5) + pad * 2;
        if (ww < 36) ww = 36;
        if (wh < 36) wh = 36;
    }
    gtk_window_resize(GTK_WINDOW(p->win), ww, wh);
    gtk_widget_set_size_request(p->area, ww, wh);
    gtk_widget_queue_draw(p->area);
    pin_reposition_edit_bar(p);
}

static void pin_destroy_edit_bar(PinWin *p) {
    if (!p->edit_bar) return;
    GdkWindow *bw = gtk_widget_get_window(p->edit_bar);
    if (bw) app_unregister_own_window(GDK_WINDOW_XID(bw));
    gtk_widget_destroy(p->edit_bar);
    p->edit_bar = NULL;
    memset(p->edit_tool_btns, 0, sizeof(p->edit_tool_btns));
    memset(p->edit_color_btns, 0, sizeof(p->edit_color_btns));
    memset(p->edit_thick_btns, 0, sizeof(p->edit_thick_btns));
    p->edit_tool_count = 0;
    p->edit_dash_btn = NULL;
    p->edit_fill_btn = NULL;
}

static void pin_destroy_find_bar(PinWin *p) {
    if (!p->find_bar) return;
    GdkWindow *fw = gtk_widget_get_window(p->find_bar);
    if (fw) app_unregister_own_window(GDK_WINDOW_XID(fw));
    gtk_widget_destroy(p->find_bar);
    p->find_bar = p->find_entry = p->find_lbl = NULL;
    p->find_count = 0; p->find_idx = 0; p->find_query[0] = '\0';
    if (p->area) gtk_widget_queue_draw(p->area);
}

static void pin_update_find_matches(PinWin *p) {
    p->find_count = 0;
    if (!p->find_query[0] || !p->ocr_ready) {
        if (p->find_lbl) gtk_label_set_text(GTK_LABEL(p->find_lbl), p->ocr_ready ? "0/0" : "OCR中...");
        if (p->area) gtk_widget_queue_draw(p->area);
        return;
    }
    char *lq = g_utf8_strdown(p->find_query, -1);
    for (int i = 0; i < p->ocr_words.count && p->find_count < 256; i++) {
        char *lw = g_utf8_strdown(p->ocr_words.words[i].text, -1);
        if (strstr(lw, lq)) p->find_matches[p->find_count++] = i;
        g_free(lw);
    }
    g_free(lq);
    if (p->find_count == 0) p->find_idx = 0;
    else if (p->find_idx >= p->find_count) p->find_idx = 0;
    if (p->find_lbl) {
        char b[32];
        if (p->find_count == 0) snprintf(b, sizeof(b), "0/0");
        else snprintf(b, sizeof(b), "%d/%d", p->find_idx + 1, p->find_count);
        gtk_label_set_text(GTK_LABEL(p->find_lbl), b);
    }
    if (p->area) gtk_widget_queue_draw(p->area);
}

static void pin_find_changed_cb(GtkEntry *e, gpointer d) {
    PinWin *p = d;
    snprintf(p->find_query, sizeof(p->find_query), "%s", gtk_entry_get_text(e));
    p->find_idx = 0;
    pin_update_find_matches(p);
}

static void pin_find_step(PinWin *p, int dir) {
    if (p->find_count <= 0) return;
    p->find_idx = (p->find_idx + dir + p->find_count) % p->find_count;
    if (p->find_lbl) {
        char b[32]; snprintf(b, sizeof(b), "%d/%d", p->find_idx + 1, p->find_count);
        gtk_label_set_text(GTK_LABEL(p->find_lbl), b);
    }
    if (p->area) gtk_widget_queue_draw(p->area);
}

static void pin_find_prev_cb(GtkButton *b, gpointer d) { (void)b; pin_find_step(d, -1); }
static void pin_find_next_cb(GtkButton *b, gpointer d) { (void)b; pin_find_step(d, 1); }
static void pin_find_close_cb(GtkButton *b, gpointer d) { (void)b; pin_destroy_find_bar(d); }

static gboolean pin_find_key_cb(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)w; PinWin *p = d;
    if (ev->keyval == GDK_KEY_Escape) { pin_destroy_find_bar(p); return TRUE; }
    if (ev->keyval == GDK_KEY_Return || ev->keyval == GDK_KEY_KP_Enter) {
        pin_find_step(p, (ev->state & GDK_SHIFT_MASK) ? -1 : 1);
        return TRUE;
    }
    return FALSE;
}

static void pin_show_find_bar(PinWin *p) {
    if (!p->ocr_ready) pin_start_ocr(p);
    if (p->find_bar) {
        gtk_window_present(GTK_WINDOW(p->find_bar));
        gtk_widget_grab_focus(p->find_entry);
        return;
    }
    GtkWidget *fb = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    theme_apply_hud_window(fb);
    gtk_window_set_keep_above(GTK_WINDOW(fb), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(fb), TRUE);

    GtkWidget *hb = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_style_context_add_class(gtk_widget_get_style_context(hb), "sholuna-hud");
    p->find_entry = gtk_entry_new();
    gtk_entry_set_width_chars(GTK_ENTRY(p->find_entry), 16);
    gtk_entry_set_placeholder_text(GTK_ENTRY(p->find_entry), "搜图中文字...");
    p->find_lbl = gtk_label_new(p->ocr_ready ? "0/0" : "OCR中...");
    GtkWidget *bp = gtk_button_new_with_label("↑");
    GtkWidget *bn = gtk_button_new_with_label("↓");
    GtkWidget *bx = gtk_button_new_with_label("×");
    g_signal_connect(p->find_entry, "changed", G_CALLBACK(pin_find_changed_cb), p);
    g_signal_connect(p->find_entry, "key-press-event", G_CALLBACK(pin_find_key_cb), p);
    g_signal_connect(bp, "clicked", G_CALLBACK(pin_find_prev_cb), p);
    g_signal_connect(bn, "clicked", G_CALLBACK(pin_find_next_cb), p);
    g_signal_connect(bx, "clicked", G_CALLBACK(pin_find_close_cb), p);
    gtk_box_pack_start(GTK_BOX(hb), p->find_entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(hb), p->find_lbl, FALSE, FALSE, 2);
    gtk_box_pack_start(GTK_BOX(hb), bp, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bn, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(hb), bx, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(fb), hb);

    int wx = p->base_x, wy = p->base_y;
    if (p->win) gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
    int fy = wy > 46 ? wy - 42 : wy + 6;
    gtk_window_move(GTK_WINDOW(fb), wx < 6 ? 6 : wx, fy);
    gtk_widget_show_all(fb);
    GdkWindow *fgw = gtk_widget_get_window(fb);
    if (fgw) app_register_own_window(GDK_WINDOW_XID(fgw));
    p->find_bar = fb;
    gtk_widget_grab_focus(p->find_entry);
}

static void pin_close_internal(PinWin *p, bool push_trash) {
    if (!p) return;
    if (push_trash) trash_push_pin(p);
    if (p->live_timer) { g_source_remove(p->live_timer); p->live_timer = 0; }
    if (p->anim_timer) { g_source_remove(p->anim_timer); p->anim_timer = 0; }
    if (p->hud_timer) { g_source_remove(p->hud_timer); p->hud_timer = 0; }
    if (p->anim_iter) { g_object_unref(p->anim_iter); p->anim_iter = NULL; }
    if (p->anim) { g_object_unref(p->anim); p->anim = NULL; }
    pin_destroy_find_bar(p);
    pin_destroy_edit_bar(p);
    if (p->win) {
        GdkWindow *gw = gtk_widget_get_window(p->win);
        if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
        gtk_widget_destroy(p->win);
        p->win = NULL;
    }
    ocr_words_free(&p->ocr_words);
    annot_item_free(&p->draft);
    annot_clear(&p->annots);
    pin_invalidate_disp(p);
    if (p->surf) { cairo_surface_destroy(p->surf); p->surf = NULL; }
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i] == p) { g_pins[i] = g_pins[--g_pin_count]; break; }
    }
    free(p);
    malloc_trim(0);
}

static void pin_close(PinWin *p) { pin_close_internal(p, true); }
static void pin_destroy(PinWin *p) { pin_close_internal(p, false); }

void pin_close_all_to_trash(void) {
    for (int i = g_pin_count - 1; i >= 0; i--) {
        if (!g_pins[i]->locked) pin_close_internal(g_pins[i], true);
    }
}

void pin_close_all(void) { while (g_pin_count > 0) pin_close_internal(g_pins[g_pin_count - 1], false); }

static void pin_set_click_through(PinWin *p, bool on) {
    p->click_through = on;
    GdkWindow *gw = gtk_widget_get_window(p->win);
    if (!gw) return;
    if (on) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(p->win, empty);
        gdk_window_input_shape_combine_region(gw, empty, 0, 0);
        cairo_region_destroy(empty);
        sholuna_notify("Sholuna 贴图穿透已开启", "鼠标将直接穿过贴图；可在托盘菜单恢复");
    } else {
        gtk_widget_input_shape_combine_region(p->win, NULL);
        gdk_window_input_shape_combine_region(gw, NULL, 0, 0);
    }
    gtk_widget_queue_draw(p->area);
}

void pin_disable_all_clickthrough(void) {
    for (int i = 0; i < g_pin_count; i++) if (g_pins[i]->click_through) pin_set_click_through(g_pins[i], false);
}

void pin_toggle_all_visibility(void) {
    if (g_pin_count == 0) return;
    g_pins_hidden = !g_pins_hidden;
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins_hidden) gtk_widget_hide(g_pins[i]->win);
        else gtk_widget_show_all(g_pins[i]->win);
    }
}

static void pin_hide_others(PinWin *keep) {
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i] != keep) gtk_widget_hide(g_pins[i]->win);
    }
}

static void pin_show_all(void) {
    g_pins_hidden = false;
    for (int i = 0; i < g_pin_count; i++) gtk_widget_show_all(g_pins[i]->win);
}

static int hit_ocr_word(PinWin *p, double ix, double iy) {
    if (!p->ocr_ready || p->rot_deg != 0 || p->flip_h || p->flip_v || p->thumb_mode) return -1;
    for (int i = 0; i < p->ocr_words.count; i++) {
        OcrWord *w = &p->ocr_words.words[i];
        if (ix >= w->x - 3 && ix <= w->x + w->w + 3 && iy >= w->y - 3 && iy <= w->y + w->h + 3) return i;
    }
    return -1;
}

static char *pin_get_selected_text(PinWin *p) {
    if (p->sel_start_idx < 0 || p->sel_end_idx < 0 || p->ocr_words.count == 0) return NULL;
    int a = p->sel_start_idx < p->sel_end_idx ? p->sel_start_idx : p->sel_end_idx;
    int b = p->sel_start_idx < p->sel_end_idx ? p->sel_end_idx : p->sel_start_idx;
    if (b >= p->ocr_words.count) b = p->ocr_words.count - 1;
    GString *gs = g_string_new("");
    int prev_line = -1, prev_par = -1;
    for (int i = a; i <= b; i++) {
        OcrWord *w = &p->ocr_words.words[i];
        if (i > a) {
            if (w->par_id != prev_par || w->line_id != prev_line) g_string_append_c(gs, '\n');
            else if (gs->len > 0 && (unsigned char)gs->str[gs->len - 1] < 128 &&
                     (unsigned char)w->text[0] < 128) g_string_append_c(gs, ' ');
        }
        g_string_append(gs, w->text);
        prev_par = w->par_id; prev_line = w->line_id;
    }
    char *res = strdup(gs->str);
    g_string_free(gs, TRUE);
    return res;
}

static void pin_copy_selected_text(PinWin *p) {
    char *t = pin_get_selected_text(p);
    if (t && *t) {
        clipboard_copy_text(t);
        pin_show_hud(p, "已复制选中文字");
        sholuna_notify("Sholuna 贴图划词", t);
    }
    free(t);
}

static void pin_copy_file(PinWin *p) {
    pin_ensure_saved_file(p);
    if (p->saved_path[0]) {
        clipboard_copy_file(p->saved_path);
        sholuna_notify("Sholuna 贴图防压缩复制", "已复制无损 PNG 文件路径，微信/QQ 粘贴不糊");
    }
}

static void pin_copy_image(PinWin *p) {
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) {
        clipboard_copy_image(out, g_app.cfg.png_level, 96);
        cairo_surface_destroy(out);
        sholuna_notify("Sholuna 贴图复制", "已复制无损 PNG 图像");
    }
}

static void pin_copy_smart(PinWin *p) {
    if (g_app.cfg.copy_mode == COPY_MODE_IMAGE) { pin_copy_image(p); return; }
    if (g_app.cfg.copy_mode == COPY_MODE_FILE) { pin_copy_file(p); return; }
    pin_ensure_saved_file(p);
    if (p->saved_path[0] && clipboard_copy_smart_file(p->saved_path)) {
        sholuna_notify("Sholuna 已复制贴图", "自动适配聊天防压缩 / 网页直贴");
    }
}

static void pin_scan_qr(PinWin *p) {
    char code[1024];
    bool is_bc = false;
    if (code_decode_surface(p->surf, code, sizeof(code), &is_bc)) {
        clipboard_copy_text(code);
        pin_show_hud(p, is_bc ? "条码已复制" : "二维码已复制");
        sholuna_notify(is_bc ? "Sholuna 条形码已复制" : "Sholuna 二维码已复制", code);
    } else {
        pin_show_hud(p, "未检测到二维码/条码");
    }
}

static void pin_save_dialog(PinWin *p) {
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (!out) return;
    config_ensure_dirs(&g_app.cfg);
    int ow = cairo_image_surface_get_width(out), oh = cairo_image_surface_get_height(out);
    const char *fmt = g_app.cfg.save_format[0] ? g_app.cfg.save_format : "png";
    char def_path[PATH_MAX];
    expand_filename_template(def_path, sizeof(def_path), g_app.cfg.save_dir, "Sholuna_pin_%Y%m%d_%H%M%S", ow, oh, fmt);
    char *slash = strrchr(def_path, '/');

    GtkWidget *dlg = gtk_file_chooser_dialog_new(
        "保存贴图 (PNG / JPG / WebP / AVIF / BMP / PDF)", GTK_WINDOW(p->win), GTK_FILE_CHOOSER_ACTION_SAVE,
        "取消", GTK_RESPONSE_CANCEL, "保存", GTK_RESPONSE_ACCEPT, NULL);
    gtk_file_chooser_set_do_overwrite_confirmation(GTK_FILE_CHOOSER(dlg), TRUE);
    gtk_file_chooser_set_current_folder(GTK_FILE_CHOOSER(dlg), g_app.cfg.save_dir);
    gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(dlg), slash ? slash + 1 : "pin.png");
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        char *chosen = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(dlg));
        if (chosen && image_save_surface(out, chosen, NULL, g_app.cfg.save_quality, g_app.cfg.png_level, 96)) {
            snprintf(p->saved_path, sizeof(p->saved_path), "%s", chosen);
            history_add(chosen, ow, oh, 0);
            sholuna_notify("Sholuna 已保存", chosen);
        }
        g_free(chosen);
    }
    gtk_widget_destroy(dlg);
    cairo_surface_destroy(out);
}

static void pin_quick_save(PinWin *p) {
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (!out) return;
    config_ensure_dirs(&g_app.cfg);
    make_screenshot_path(p->saved_path, sizeof(p->saved_path), g_app.cfg.save_dir, "Sholuna_pin", "png");
    if (png_save_surface(out, p->saved_path, g_app.cfg.png_level, 96)) {
        history_add(p->saved_path, cairo_image_surface_get_width(out), cairo_image_surface_get_height(out), 0);
        pin_show_hud(p, "已快速保存");
        sholuna_notify("Sholuna 快速保存", p->saved_path);
    }
    cairo_surface_destroy(out);
}

static void pin_replace_from_clipboard(PinWin *p) {
    cairo_surface_t *img = clipboard_read_image();
    if (!img) { pin_show_hud(p, "剪贴板无图像"); return; }
    pin_invalidate_disp(p);
    cairo_surface_destroy(p->surf);
    p->surf = surface_clone_preserve(img);
    if (surface_has_alpha(p->surf)) p->has_shadow = false;
    cairo_surface_destroy(img);
    p->saved_path[0] = '\0';
    p->sel_start_idx = -1; p->sel_end_idx = -1;
    p->ocr_ready = false; ocr_words_free(&p->ocr_words);
    annot_clear(&p->annots);
    pin_update_size(p);
    if (g_app.cfg.pin_auto_ocr) pin_start_ocr(p);
    pin_show_hud(p, "已替换剪贴板图像");
}

static void pin_toggle_thumb(PinWin *p) {
    if (!p->thumb_mode) {
        p->saved_zoom = p->zoom;
        gtk_window_get_position(GTK_WINDOW(p->win), &p->saved_x, &p->saved_y);
        p->thumb_mode = true;
    } else {
        p->thumb_mode = false;
        p->zoom = p->saved_zoom;
        gtk_window_move(GTK_WINDOW(p->win), p->saved_x, p->saved_y);
    }
    pin_update_size(p);
}

static void pin_hide_other_pins(PinWin *p) {
    if (g_pin_count <= 1) return;
    p->others_hidden = !p->others_hidden;
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i] == p) continue;
        if (p->others_hidden) gtk_widget_hide(g_pins[i]->win);
        else gtk_widget_show_all(g_pins[i]->win);
    }
    pin_show_hud(p, p->others_hidden ? "已隐藏其他贴图 (V 恢复)" : "已显示其他贴图");
}

static void pin_focus_next(PinWin *p) {
    if (g_pin_count <= 1) return;
    int idx = 0;
    for (int i = 0; i < g_pin_count; i++) if (g_pins[i] == p) { idx = i; break; }
    for (int step = 1; step < g_pin_count; step++) {
        PinWin *np = g_pins[(idx + step) % g_pin_count];
        if (gtk_widget_get_visible(np->win)) {
            gtk_window_present(GTK_WINDOW(np->win));
            return;
        }
    }
}

static const Color PIN_PALETTE[6] = {
    {0.93, 0.24, 0.24, 1.0},
    {0.98, 0.56, 0.14, 1.0},
    {0.98, 0.80, 0.10, 1.0},
    {0.18, 0.78, 0.35, 1.0},
    {0.13, 0.65, 0.95, 1.0},
    {1.00, 1.00, 1.00, 1.0},
};

static void pin_reposition_edit_bar(PinWin *p) {
    if (!p->edit_bar || !p->win) return;
    int wx = 0, wy = 0, wh = 0, bw = 0, bh = 74;
    gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
    gtk_window_get_size(GTK_WINDOW(p->win), NULL, &wh);
    gtk_window_get_size(GTK_WINDOW(p->edit_bar), &bw, &bh);
    int sw = 1920, sh = 1080;
    GdkDisplay *gd = gtk_widget_get_display(p->win);
    GdkWindow *pw = gtk_widget_get_window(p->win);
    if (gd && pw) {
        GdkMonitor *mon = gdk_display_get_monitor_at_window(gd, pw);
        if (mon) { GdkRectangle geo; gdk_monitor_get_geometry(mon, &geo); sw = geo.x + geo.width; sh = geo.y + geo.height; }
    }
    int by = (wy + wh + 8 + bh <= sh - 6) ? (wy + wh + 8) : (wy >= bh + 12 ? wy - bh - 8 : 6);
    int bx = wx;
    if (bx + bw > sw - 6) bx = sw - bw - 6;
    if (bx < 6) bx = 6;
    gtk_window_move(GTK_WINDOW(p->edit_bar), bx, by);
}

static void pin_sync_edit_bar_state(PinWin *p) {
    if (!p->edit_bar) return;
    for (int i = 0; i < p->edit_tool_count; i++) {
        if (!p->edit_tool_btns[i]) continue;
        GtkStyleContext *sc = gtk_widget_get_style_context(p->edit_tool_btns[i]);
        if (p->edit_tool_ids[i] >= 0 && p->edit_tool_ids[i] == (int)p->edit_tool)
            gtk_style_context_add_class(sc, "sholuna-active");
        else
            gtk_style_context_remove_class(sc, "sholuna-active");
    }
    for (int i = 0; i < 6; i++) {
        if (!p->edit_color_btns[i]) continue;
        GtkStyleContext *sc = gtk_widget_get_style_context(p->edit_color_btns[i]);
        bool match = (fabs(p->edit_color.r - PIN_PALETTE[i].r) < 0.02 &&
                      fabs(p->edit_color.g - PIN_PALETTE[i].g) < 0.02 &&
                      fabs(p->edit_color.b - PIN_PALETTE[i].b) < 0.02);
        if (match) gtk_style_context_add_class(sc, "sholuna-active");
        else gtk_style_context_remove_class(sc, "sholuna-active");
    }
    static const int THS[3] = {2, 4, 7};
    for (int i = 0; i < 3; i++) {
        if (!p->edit_thick_btns[i]) continue;
        GtkStyleContext *sc = gtk_widget_get_style_context(p->edit_thick_btns[i]);
        if (fabs(p->edit_thickness - THS[i]) < 0.8) gtk_style_context_add_class(sc, "sholuna-active");
        else gtk_style_context_remove_class(sc, "sholuna-active");
    }
    if (p->edit_dash_btn) {
        GtkStyleContext *sc = gtk_widget_get_style_context(p->edit_dash_btn);
        if (p->edit_flags & ANNOT_STYLE_DASHED) gtk_style_context_add_class(sc, "sholuna-active");
        else gtk_style_context_remove_class(sc, "sholuna-active");
    }
    if (p->edit_fill_btn) {
        GtkStyleContext *sc = gtk_widget_get_style_context(p->edit_fill_btn);
        if (p->edit_filled) gtk_style_context_add_class(sc, "sholuna-active");
        else gtk_style_context_remove_class(sc, "sholuna-active");
    }
}

static void pin_edit_tool_cb(GtkWidget *btn, gpointer data) {
    PinWin *p = (PinWin *)data;
    int t = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "tool"));
    if (t == -1) annot_undo(&p->annots);
    else if (t == -2) annot_redo(&p->annots);
    else if (t == -3) { p->edit_mode = false; p->polyline_active = false; p->sel_annot_idx = -1; pin_destroy_edit_bar(p); gtk_widget_queue_draw(p->area); return; }
    else if (t == -4) {
        p->edit_flags ^= ANNOT_STYLE_DASHED;
        if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count) p->annots.items[p->sel_annot_idx].style_flags ^= ANNOT_STYLE_DASHED;
    } else if (t == -5) {
        p->edit_filled = !p->edit_filled;
        if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count) p->annots.items[p->sel_annot_idx].filled = p->edit_filled;
    } else {
        p->edit_tool = (ToolType)t;
        p->polyline_active = false;
        p->sel_annot_idx = -1;
    }
    pin_sync_edit_bar_state(p);
    gtk_widget_queue_draw(p->area);
}

static void pin_edit_color_cb(GtkWidget *btn, gpointer data) {
    PinWin *p = (PinWin *)data;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "cidx"));
    if (idx >= 0 && idx < 6) {
        p->edit_color = PIN_PALETTE[idx];
        if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count)
            p->annots.items[p->sel_annot_idx].color = p->edit_color;
    }
    pin_sync_edit_bar_state(p);
    gtk_widget_queue_draw(p->area);
}

static void pin_edit_thick_cb(GtkWidget *btn, gpointer data) {
    PinWin *p = (PinWin *)data;
    int th = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "thick"));
    if (th > 0) {
        p->edit_thickness = (double)th;
        if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count)
            p->annots.items[p->sel_annot_idx].thickness = p->edit_thickness;
    }
    pin_sync_edit_bar_state(p);
    gtk_widget_queue_draw(p->area);
}

static void pin_toggle_edit_mode(PinWin *p) {
    p->edit_mode = !p->edit_mode;
    if (!p->edit_mode) {
        p->polyline_active = false;
        p->sel_annot_idx = -1;
        pin_destroy_edit_bar(p);
        pin_show_hud(p, "退出标注"); return;
    }
    p->rot_deg = 0; p->flip_h = false; p->flip_v = false;
    p->sel_start_idx = -1; p->sel_end_idx = -1;
    p->edit_tool = TOOL_ARROW;
    p->sel_annot_idx = -1;
    pin_update_size(p);

    GtkWidget *bar = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    theme_apply_hud_window(bar);
    gtk_window_set_keep_above(GTK_WINDOW(bar), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(bar), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(bar), TRUE);
    gtk_window_set_accept_focus(GTK_WINDOW(bar), FALSE);
    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
    gtk_style_context_add_class(gtk_widget_get_style_context(vbox), "sholuna-hud");

    GtkWidget *row1 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 3);
    const struct { const char *lbl; const char *tip; int id; } defs[] = {
        {"选", "选择/移动标注", TOOL_SELECT},
        {"框", "矩形 (Shift+1)", TOOL_RECT},
        {"圆", "椭圆 (再按 Shift+1)", TOOL_ELLIPSE},
        {"线", "直线 (Shift+2)", TOOL_LINE},
        {"折", "折线 (双击结束)", TOOL_POLYLINE},
        {"→", "箭头 (Shift+3)", TOOL_ARROW},
        {"曲→", "曲线箭头 (可拖控制点)", TOOL_CURVE_ARROW},
        {"笔", "画笔 (Shift+5)", TOOL_PEN},
        {"荧", "荧光笔 (Shift+6)", TOOL_HIGHLIGHTER},
        {"码", "马赛克 (Shift+7)", TOOL_MOSAIC},
        {"糊", "模糊 (再按 Shift+7)", TOOL_BLUR},
        {"T", "文字 (Shift+8)", TOOL_TEXT},
        {"①", "序号 (Shift+4)", TOOL_NUMBER},
        {"聚", "聚光灯 (Shift+0)", TOOL_SPOTLIGHT},
        {"镜", "放大镜 (Shift+=)", TOOL_MAGNIFIER},
        {"擦", "局部橡皮擦 (Shift+9)", TOOL_ERASER},
        {"撤销", "撤销 (Ctrl+Z)", -1},
        {"重做", "重做 (Ctrl+Y)", -2},
        {"完成", "完成并退出标注 (Space / E)", -3}
    };
    p->edit_tool_count = 0;
    for (size_t i = 0; i < sizeof(defs) / sizeof(defs[0]); i++) {
        if (i == 16) gtk_box_pack_start(GTK_BOX(row1), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 3);
        GtkWidget *b = gtk_button_new_with_label(defs[i].lbl);
        gtk_widget_set_tooltip_text(b, defs[i].tip);
        if (defs[i].id == -3) gtk_style_context_add_class(gtk_widget_get_style_context(b), "sholuna-accent");
        g_object_set_data(G_OBJECT(b), "tool", GINT_TO_POINTER(defs[i].id));
        g_signal_connect(b, "clicked", G_CALLBACK(pin_edit_tool_cb), p);
        gtk_box_pack_start(GTK_BOX(row1), b, FALSE, FALSE, 0);
        if (p->edit_tool_count < 19) {
            p->edit_tool_btns[p->edit_tool_count] = b;
            p->edit_tool_ids[p->edit_tool_count] = defs[i].id;
            p->edit_tool_count++;
        }
    }

    GtkWidget *row2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    static const char *const CNAMES[6] = {"红", "橙", "黄", "绿", "蓝", "白"};
    static const char *const CHEX[6] = {"#ED3D3D", "#FA8F24", "#FACC1A", "#2EC759", "#21A6F2", "#FFFFFF"};
    bool dk = theme_is_dark();
    for (int i = 0; i < 6; i++) {
        GtkWidget *cb = gtk_button_new_with_label(CNAMES[i]);
        const char *bh = (!dk && i == 5) ? "#94A3B8" : CHEX[i];
        char css[512];
        if (dk) {
            snprintf(css, sizeof(css),
                     "button { background-image: none; background-color: #242A38; color: #F1F5F9;"
                     " border: 1px solid rgba(255,255,255,0.14); border-bottom: 3px solid %s;"
                     " border-radius: 9px; padding: 2px 9px; min-height: 22px; }"
                     " button.sholuna-active { background-color: rgba(56,189,248,0.28); border-color: #38BDF8; border-bottom: 3px solid %s; }"
                     " button label { color: #F1F5F9; }", bh, bh);
        } else {
            snprintf(css, sizeof(css),
                     "button { background-image: none; background-color: #FFFFFF; color: #1E293B;"
                     " border: 1px solid rgba(148,163,184,0.34); border-bottom: 3px solid %s;"
                     " border-radius: 9px; padding: 2px 9px; min-height: 22px; }"
                     " button.sholuna-active { background-color: #DBEAFE; border-color: #3B82F6; border-bottom: 3px solid %s; }"
                     " button label { color: #1E293B; }", bh, bh);
        }
        GtkCssProvider *pr = gtk_css_provider_new();
        gtk_css_provider_load_from_data(pr, css, -1, NULL);
        gtk_style_context_add_provider(gtk_widget_get_style_context(cb),
                                       GTK_STYLE_PROVIDER(pr), GTK_STYLE_PROVIDER_PRIORITY_USER);
        g_object_unref(pr);
        g_object_set_data(G_OBJECT(cb), "cidx", GINT_TO_POINTER(i));
        g_signal_connect(cb, "clicked", G_CALLBACK(pin_edit_color_cb), p);
        gtk_box_pack_start(GTK_BOX(row2), cb, FALSE, FALSE, 0);
        p->edit_color_btns[i] = cb;
    }
    gtk_box_pack_start(GTK_BOX(row2), gtk_separator_new(GTK_ORIENTATION_VERTICAL), FALSE, FALSE, 4);
    static const struct { const char *lbl; int th; } ths[3] = {{"细", 2}, {"中", 4}, {"粗", 7}};
    for (int i = 0; i < 3; i++) {
        GtkWidget *tb = gtk_button_new_with_label(ths[i].lbl);
        g_object_set_data(G_OBJECT(tb), "thick", GINT_TO_POINTER(ths[i].th));
        g_signal_connect(tb, "clicked", G_CALLBACK(pin_edit_thick_cb), p);
        gtk_box_pack_start(GTK_BOX(row2), tb, FALSE, FALSE, 0);
        p->edit_thick_btns[i] = tb;
    }
    GtkWidget *bd = gtk_button_new_with_label("虚线");
    g_object_set_data(G_OBJECT(bd), "tool", GINT_TO_POINTER(-4));
    g_signal_connect(bd, "clicked", G_CALLBACK(pin_edit_tool_cb), p);
    gtk_box_pack_start(GTK_BOX(row2), bd, FALSE, FALSE, 2);
    p->edit_dash_btn = bd;
    GtkWidget *bf = gtk_button_new_with_label("填充");
    g_object_set_data(G_OBJECT(bf), "tool", GINT_TO_POINTER(-5));
    g_signal_connect(bf, "clicked", G_CALLBACK(pin_edit_tool_cb), p);
    gtk_box_pack_start(GTK_BOX(row2), bf, FALSE, FALSE, 0);
    p->edit_fill_btn = bf;

    gtk_box_pack_start(GTK_BOX(vbox), row1, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vbox), row2, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(bar), vbox);
    p->edit_bar = bar;
    pin_sync_edit_bar_state(p);
    gtk_widget_show_all(bar);
    GdkWindow *bw = gtk_widget_get_window(bar);
    if (bw) app_register_own_window(GDK_WINDOW_XID(bw));
    pin_reposition_edit_bar(p);
    pin_show_hud(p, "标注模式 (E 退出 · K 裁剪)");
}

static void round_clip_pin(cairo_t *cr, double x, double y, double w, double h, double r) {
    double rr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI * 0.5, 0);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI * 0.5);
    cairo_arc(cr, x + rr, y + h - rr, rr, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static gboolean on_pin_draw(GtkWidget *w, cairo_t *cr, gpointer data) {
    PinWin *p = (PinWin *)data;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    int sw = cairo_image_surface_get_width(p->surf), sh = cairo_image_surface_get_height(p->surf);
    int pad = pin_shadow_pad(p);
    double iw = ww - pad * 2, ih = wh - pad * 2;
    double rad = p->has_shadow && !p->thumb_mode ? 10.0 : 0.0;

    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* Layered soft drop shadow */
    if (pad > 0) {
        for (int i = 5; i >= 1; i--) {
            double exp = i * 1.7;
            double alpha = 0.045 * (6 - i) / 5.0;
            round_clip_pin(cr, pad - exp, pad - exp + 2.0, iw + exp * 2, ih + exp * 2, rad + exp);
            cairo_set_source_rgba(cr, 0, 0, 0, alpha);
            cairo_fill(cr);
        }
    }

    cairo_save(cr);
    round_clip_pin(cr, pad, pad, iw, ih, rad);
    cairo_clip(cr);

    cairo_surface_t *draw_src = pin_display_surface(p);
    if (p->thumb_mode) {
        double scale = fmin((double)(ww - 4) / sw, (double)(wh - 4) / sh);
        double dw = sw * scale, dh = sh * scale;
        cairo_translate(cr, (ww - dw) * 0.5, (wh - dh) * 0.5);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, draw_src, 0, 0);
        cairo_paint(cr);
    } else {
        cairo_translate(cr, pad + iw * 0.5, pad + ih * 0.5);
        cairo_rotate(cr, (double)p->rot_deg * M_PI / 180.0);
        cairo_scale(cr, (p->flip_h ? -1.0 : 1.0) * p->zoom, (p->flip_v ? -1.0 : 1.0) * p->zoom);
        cairo_translate(cr, -sw * 0.5, -sh * 0.5);
        cairo_set_source_surface(cr, draw_src, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), p->zoom >= 2.0 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR);
        cairo_paint(cr);

        /* Direct OCR text selection highlights */
        if (p->sel_start_idx >= 0 && p->sel_end_idx >= 0 && p->ocr_words.count > 0 && p->rot_deg == 0) {
            int a = p->sel_start_idx < p->sel_end_idx ? p->sel_start_idx : p->sel_end_idx;
            int b = p->sel_start_idx < p->sel_end_idx ? p->sel_end_idx : p->sel_start_idx;
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.40);
            for (int i = a; i <= b && i < p->ocr_words.count; i++) {
                OcrWord *ow = &p->ocr_words.words[i];
                cairo_rectangle(cr, ow->x - 1, ow->y - 1, ow->w + 2, ow->h + 2);
            }
            cairo_fill(cr);
        }
        /* In-Pin Ctrl+F OCR search highlights */
        if (p->find_count > 0 && p->ocr_words.count > 0 && p->rot_deg == 0) {
            for (int k = 0; k < p->find_count; k++) {
                int wi = p->find_matches[k];
                if (wi < 0 || wi >= p->ocr_words.count) continue;
                OcrWord *ow = &p->ocr_words.words[wi];
                if (k == p->find_idx) {
                    cairo_set_source_rgba(cr, 0.98, 0.56, 0.14, 0.52);
                    cairo_rectangle(cr, ow->x - 2, ow->y - 2, ow->w + 4, ow->h + 4);
                    cairo_fill_preserve(cr);
                    cairo_set_source_rgb(cr, 0.98, 0.45, 0.09);
                    cairo_set_line_width(cr, 1.8);
                    cairo_stroke(cr);
                } else {
                    cairo_set_source_rgba(cr, 0.98, 0.80, 0.08, 0.42);
                    cairo_rectangle(cr, ow->x - 1, ow->y - 1, ow->w + 2, ow->h + 2);
                    cairo_fill(cr);
                }
            }
        }
        if (!p->hide_marks) {
            annot_render_all(cr, draw_src, &p->annots, 0, 0);
            if (p->has_draft) annot_render_item(cr, draw_src, &p->draft, 0, 0);
            if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count)
                annot_render_selection(cr, &p->annots.items[p->sel_annot_idx], 0, 0);
        }
        if (p->cropping && p->crop_rect.w >= 4 && p->crop_rect.h >= 4) {
            cairo_save(cr);
            cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.52);
            cairo_rectangle(cr, 0, 0, sw, sh);
            cairo_rectangle(cr, p->crop_rect.x, p->crop_rect.y, p->crop_rect.w, p->crop_rect.h);
            cairo_fill(cr);
            cairo_set_source_rgb(cr, 0.13, 0.65, 0.95);
            cairo_set_line_width(cr, 2.0);
            cairo_rectangle(cr, p->crop_rect.x, p->crop_rect.y, p->crop_rect.w, p->crop_rect.h);
            cairo_stroke(cr);
            cairo_restore(cr);
        }
    }
    cairo_restore(cr);

    /* Crisp configurable border */
    round_clip_pin(cr, pad + 0.5, pad + 0.5, iw - 1.0, ih - 1.0, rad);
    double br = 0.13, bg = 0.65, bb = 0.95;
    if (g_app.cfg.pin_border_hex[0]) {
        const char *hx = g_app.cfg.pin_border_hex[0] == '#' ? g_app.cfg.pin_border_hex + 1 : g_app.cfg.pin_border_hex;
        unsigned int rv = 0, gv = 0, bv = 0;
        if (strlen(hx) >= 6 && sscanf(hx, "%2x%2x%2x", &rv, &gv, &bv) == 3) {
            br = rv / 255.0; bg = gv / 255.0; bb = bv / 255.0;
        }
    }
    int bwid = g_app.cfg.pin_border_width;
    if (p->click_through) { cairo_set_source_rgba(cr, 0.98, 0.65, 0.14, 0.85); cairo_set_line_width(cr, 1.6); cairo_stroke(cr); }
    else if (p->hovered || p->edit_mode || p->cropping) { cairo_set_source_rgba(cr, br, bg, bb, 0.95); cairo_set_line_width(cr, bwid > 1 ? bwid + 0.8 : 1.8); cairo_stroke(cr); }
    else if (bwid > 0) { cairo_set_source_rgba(cr, 0.35, 0.38, 0.44, 0.72); cairo_set_line_width(cr, (double)bwid); cairo_stroke(cr); }

    /* Live indicator badge */
    if (p->is_live) {
        bool dk = theme_is_dark();
        round_clip_pin(cr, pad + 6, pad + 6, 48, 20, 10);
        if (dk) cairo_set_source_rgba(cr, 0.08, 0.10, 0.14, 0.84);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.94);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.16 : 0.42);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        cairo_arc(cr, pad + 15, pad + 16, 3.5, 0, 2 * M_PI);
        if (p->live_paused) cairo_set_source_rgb(cr, 0.95, 0.65, 0.15);
        else cairo_set_source_rgb(cr, 0.06, 0.73, 0.51);
        cairo_fill(cr);
        if (dk) cairo_set_source_rgb(cr, 1, 1, 1);
        else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
        cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 9);
        cairo_move_to(cr, pad + 22, pad + 19);
        cairo_show_text(cr, p->live_paused ? "PAUS" : "LIVE");
    }

    if (p->snap_edges) {
        cairo_save(cr);
        cairo_set_source_rgba(cr, 0.13, 0.83, 0.93, 0.95);
        cairo_set_line_width(cr, 2.5);
        if (p->snap_edges & 1) { cairo_move_to(cr, pad + 1.0, pad); cairo_line_to(cr, pad + 1.0, pad + ih); }
        if (p->snap_edges & 2) { cairo_move_to(cr, pad + iw - 1.0, pad); cairo_line_to(cr, pad + iw - 1.0, pad + ih); }
        if (p->snap_edges & 4) { cairo_move_to(cr, pad, pad + 1.0); cairo_line_to(cr, pad + iw, pad + 1.0); }
        if (p->snap_edges & 8) { cairo_move_to(cr, pad, pad + ih - 1.0); cairo_line_to(cr, pad + iw, pad + ih - 1.0); }
        cairo_stroke(cr);
        cairo_restore(cr);
    }

    if (p->hud_text[0]) {
        bool dk = theme_is_dark();
        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 9");
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, p->hud_text, -1);
        int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
        double pw = tw + 16.0, ph = th + 8.0;
        round_clip_pin(cr, pad + 8, pad + 8, pw, ph, ph * 0.5);
        if (dk) cairo_set_source_rgba(cr, 0.08, 0.10, 0.15, 0.88);
        else cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.94);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, dk ? 1.0 : 0.58, dk ? 1.0 : 0.64, dk ? 1.0 : 0.72, dk ? 0.16 : 0.42);
        cairo_set_line_width(cr, 1.0);
        cairo_stroke(cr);
        if (dk) cairo_set_source_rgb(cr, 0.95, 0.97, 1.0);
        else cairo_set_source_rgb(cr, 0.06, 0.09, 0.16);
        cairo_move_to(cr, pad + 16, pad + 12); pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd); g_object_unref(lo);
    }
    return TRUE;
}

static void pin_to_image_coords(PinWin *p, double wx, double wy, double *ix, double *iy) {
    int pad = pin_shadow_pad(p);
    *ix = (wx - pad) / p->zoom;
    *iy = (wy - pad) / p->zoom;
}

static void on_drag_data_get(GtkWidget *w, GdkDragContext *ctx, GtkSelectionData *sel,
                             guint info, guint time_v, gpointer data) {
    (void)w; (void)ctx; (void)info; (void)time_v;
    PinWin *p = (PinWin *)data;
    pin_ensure_saved_file(p);
    if (!p->saved_path[0]) return;
    char *uri = uri_from_path(p->saved_path);
    if (!uri) return;
    gchar *uris[2] = { uri, NULL };
    gtk_selection_data_set_uris(sel, uris);
    free(uri);
}

static void on_drag_data_received(GtkWidget *w, GdkDragContext *ctx, gint x, gint y,
                                  GtkSelectionData *sel, guint info, guint time_v, gpointer data) {
    (void)w; (void)x; (void)y; (void)info; (void)data;
    gchar **uris = gtk_selection_data_get_uris(sel);
    if (uris) {
        for (int i = 0; uris[i]; i++) {
            char *p = path_from_uri(uris[i]);
            if (p) { pin_create_from_file(p); free(p); }
        }
        g_strfreev(uris);
    }
    gtk_drag_finish(ctx, TRUE, FALSE, time_v);
}

static void menu_copy_sel_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_copy_selected_text((PinWin *)d); }
static void menu_copy_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_copy_smart((PinWin *)d); }
static void menu_save_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_save_dialog((PinWin *)d); }
static void menu_edit_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_toggle_edit_mode((PinWin *)d); }
static void menu_ocr_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { ocr_run_on_surface(out); cairo_surface_destroy(out); }
}
static void menu_tr_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    int wx = 160, wy = 140; gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { translate_run_on_surface(out, wx + 20, wy + 20); cairo_surface_destroy(out); }
}
static void menu_qr_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_scan_qr((PinWin *)d); }
static void menu_shadow_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    p->has_shadow = !p->has_shadow; pin_update_size(p);
}
static void menu_live_pause_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    p->live_paused = !p->live_paused; gtk_widget_queue_draw(p->area);
}
static void menu_rot_cb(GtkMenuItem *m, gpointer d) { (void)m; PinWin *p = (PinWin *)d; p->rot_deg = (p->rot_deg + 90) % 360; pin_update_size(p); }
static void menu_fliph_cb(GtkMenuItem *m, gpointer d) { (void)m; PinWin *p = (PinWin *)d; p->flip_h = !p->flip_h; gtk_widget_queue_draw(p->area); }
static void menu_flipv_cb(GtkMenuItem *m, gpointer d) { (void)m; PinWin *p = (PinWin *)d; p->flip_v = !p->flip_v; gtk_widget_queue_draw(p->area); }
static void menu_reset_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    p->zoom = 1.0; p->opacity = 1.0; p->rot_deg = 0; p->flip_h = false; p->flip_v = false;
    p->grayscale = false; p->invert = false; p->brightness = 0; p->hide_marks = false;
    p->thumb_mode = false; p->sel_start_idx = -1; p->sel_end_idx = -1;
    pin_invalidate_disp(p);
    gtk_widget_set_opacity(p->win, 1.0); pin_update_size(p); pin_show_hud(p, "已重置原图 100%");
}
static void menu_hide_others_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_hide_others((PinWin *)d); }
static void menu_show_all_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_show_all(); }
static void menu_restore_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_restore_last(); }
static void menu_click_cb(GtkMenuItem *m, gpointer d) { (void)m; PinWin *p = (PinWin *)d; pin_set_click_through(p, !p->click_through); }
static void menu_close_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_close((PinWin *)d); }
static void menu_close_all_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_close_all(); }

static void menu_formula_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { ai_formula_run_on_surface(out); cairo_surface_destroy(out); }
}
static void menu_table_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { ai_table_run_on_surface(out); cairo_surface_destroy(out); }
}
static void menu_ai_ask_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    cairo_surface_t *out = pin_build_rendered_surface(p);
    if (out) { ai_ask_run_on_surface(out); cairo_surface_destroy(out); }
}
static void menu_crop_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    p->cropping = !p->cropping; p->crop_dragging = false; p->crop_rect = (Rect){0};
    pin_show_hud(p, p->cropping ? "拖动裁剪框，Enter 确认 / Esc 取消" : "已取消裁剪");
    gtk_widget_queue_draw(p->area);
}
static void menu_merge_h_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_merge_visible(0); }
static void menu_merge_v_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_merge_visible(1); }
static void menu_all_thumb_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_all_thumbnail(true); }
static void menu_all_expand_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_all_thumbnail(false); }
static void menu_whiteboard_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_create_whiteboard(800, 520); }
static void menu_set_group_cb(GtkMenuItem *m, gpointer d) {
    PinWin *p = (PinWin *)d;
    const char *g = (const char *)g_object_get_data(G_OBJECT(m), "gname");
    if (g && *g) { snprintf(p->group, sizeof(p->group), "%s", g); pin_show_hud(p, g); }
}
static void menu_new_group_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    GtkWidget *dlg = gtk_dialog_new_with_buttons("新建贴图分组", GTK_WINDOW(p->win), GTK_DIALOG_MODAL,
                                                 "取消", GTK_RESPONSE_CANCEL, "确定", GTK_RESPONSE_ACCEPT, NULL);
    theme_apply_dark_window(dlg);
    GtkWidget *okb = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    if (okb) gtk_style_context_add_class(gtk_widget_get_style_context(okb), "sholuna-accent");
    GtkWidget *ent = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "例如：参考图 / 代码");
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), ent, FALSE, FALSE, 8);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *g = gtk_entry_get_text(GTK_ENTRY(ent));
        if (g && *g) { snprintf(p->group, sizeof(p->group), "%s", g); pin_show_hud(p, g); }
    }
    gtk_widget_destroy(dlg);
}
static void menu_action_cb(GtkMenuItem *m, gpointer d) {
    PinWin *p = (PinWin *)d;
    int idx = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(m), "aidx"));
    pin_ensure_saved_file(p);
    if (p->saved_path[0]) {
        actions_run_on_file(idx, p->saved_path, cairo_image_surface_get_width(p->surf),
                            cairo_image_surface_get_height(p->surf));
    }
}
static void menu_anim_pause_cb(GtkMenuItem *m, gpointer d) {
    (void)m; PinWin *p = (PinWin *)d;
    p->anim_paused = !p->anim_paused;
    pin_show_hud(p, p->anim_paused ? "动图已暂停" : "动图继续播放");
}

static void pin_prompt_text_annot(PinWin *p, double ix, double iy) {
    GtkWidget *dlg = gtk_dialog_new_with_buttons(
        "添加贴图文字", GTK_WINDOW(p->win), GTK_DIALOG_MODAL,
        "取消", GTK_RESPONSE_CANCEL, "确定", GTK_RESPONSE_ACCEPT, NULL);
    theme_apply_dark_window(dlg);
    GtkWidget *okb = gtk_dialog_get_widget_for_response(GTK_DIALOG(dlg), GTK_RESPONSE_ACCEPT);
    if (okb) gtk_style_context_add_class(gtk_widget_get_style_context(okb), "sholuna-accent");
    gtk_window_set_default_size(GTK_WINDOW(dlg), 320, 120);
    GtkWidget *ent = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(ent), "输入标注文字...");
    gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(dlg))), ent, FALSE, FALSE, 8);
    gtk_widget_show_all(dlg);
    if (gtk_dialog_run(GTK_DIALOG(dlg)) == GTK_RESPONSE_ACCEPT) {
        const char *txt = gtk_entry_get_text(GTK_ENTRY(ent));
        if (txt && *txt) {
            Annotation a = {0};
            a.type = TOOL_TEXT; a.color = p->edit_color;
            a.font_size = 18; a.x1 = ix; a.y1 = iy;
            a.style_flags = ANNOT_STYLE_BOLD;
            a.text = strdup(txt);
            annot_push(&p->annots, &a);
            annot_item_free(&a);
            gtk_widget_queue_draw(p->area);
        }
    }
    gtk_widget_destroy(dlg);
}

static void menu_diff_cb(GtkMenuItem *m, gpointer d) { (void)m; (void)d; pin_diff_top_two(); }
static void menu_find_cb(GtkMenuItem *m, gpointer d) { (void)m; pin_show_find_bar(d); }

typedef struct { const char *lbl; GCallback cb; } PinMenuItemDef;
static GtkWidget *make_dark_submenu(GtkWidget *parent, const char *title, const PinMenuItemDef *defs, size_t n, PinWin *p) {
    GtkWidget *root = gtk_menu_item_new_with_label(title);
    GtkWidget *sub = gtk_menu_new();
    theme_apply_dark_menu(sub);
    for (size_t i = 0; i < n; i++) {
        if (!defs[i].lbl) { gtk_menu_shell_append(GTK_MENU_SHELL(sub), gtk_separator_menu_item_new()); continue; }
        GtkWidget *mi = gtk_menu_item_new_with_label(defs[i].lbl);
        g_signal_connect(mi, "activate", defs[i].cb, p);
        gtk_menu_shell_append(GTK_MENU_SHELL(sub), mi);
    }
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(root), sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(parent), root);
    return sub;
}

static void pin_popup_menu(PinWin *p, GdkEventButton *ev) {
    GtkWidget *menu = gtk_menu_new();
    theme_apply_dark_menu(menu);
    if (p->sel_start_idx >= 0 && p->sel_end_idx >= 0) {
        GtkWidget *ms = gtk_menu_item_new_with_label("复制选中文字 (Ctrl+C)");
        g_signal_connect(ms, "activate", G_CALLBACK(menu_copy_sel_cb), p);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), ms);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    if (p->is_live) {
        GtkWidget *ml = gtk_menu_item_new_with_label(p->live_paused ? "继续实时刷新" : "暂停实时刷新");
        g_signal_connect(ml, "activate", G_CALLBACK(menu_live_pause_cb), p);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), ml);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    if (p->is_anim) {
        GtkWidget *ma = gtk_menu_item_new_with_label(p->anim_paused ? "播放动图" : "暂停动图");
        g_signal_connect(ma, "activate", G_CALLBACK(menu_anim_pause_cb), p);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), ma);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    }
    const PinMenuItemDef top_items[] = {
        {"复制 (Ctrl+C)",           G_CALLBACK(menu_copy_cb)},
        {"保存多格式... (Ctrl+S)",  G_CALLBACK(menu_save_cb)},
        {NULL, NULL},
        {"原地标注 (Space / E)",    G_CALLBACK(menu_edit_cb)},
        {"裁剪贴图 (K)",            G_CALLBACK(menu_crop_cb)},
        {"贴图内搜索文字 (Ctrl+F)", G_CALLBACK(menu_find_cb)},
    };
    for (size_t i = 0; i < sizeof(top_items) / sizeof(top_items[0]); i++) {
        if (!top_items[i].lbl) { gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new()); continue; }
        GtkWidget *mi = gtk_menu_item_new_with_label(top_items[i].lbl);
        g_signal_connect(mi, "activate", top_items[i].cb, p);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    }

    const PinMenuItemDef ai_items[] = {
        {"OCR 提取全部文字 (Shift+C)", G_CALLBACK(menu_ocr_cb)},
        {"AI 视觉副驾",                G_CALLBACK(menu_ai_ask_cb)},
        {"AI 翻译此贴图 (Ctrl+Q)",     G_CALLBACK(menu_tr_cb)},
        {NULL, NULL},
        {"公式识别 LaTeX (∑)",         G_CALLBACK(menu_formula_cb)},
        {"表格识别 Excel/MD (⊞)",      G_CALLBACK(menu_table_cb)},
        {"识别二维码/条形码 (Q)",      G_CALLBACK(menu_qr_cb)},
    };
    make_dark_submenu(menu, "识别与 AI", ai_items, sizeof(ai_items) / sizeof(ai_items[0]), p);

    const PinMenuItemDef tf_items[] = {
        {"圆角阴影开关 (Y)",  G_CALLBACK(menu_shadow_cb)},
        {"旋转 90° (1/2)",    G_CALLBACK(menu_rot_cb)},
        {"水平翻转 (3)",      G_CALLBACK(menu_fliph_cb)},
        {"垂直翻转 (4)",      G_CALLBACK(menu_flipv_cb)},
        {"重置原图 (0)",      G_CALLBACK(menu_reset_cb)},
        {NULL, NULL},
        {"鼠标穿透开关 (X)",  G_CALLBACK(menu_click_cb)},
    };
    make_dark_submenu(menu, "图像变换与外观", tf_items, sizeof(tf_items) / sizeof(tf_items[0]), p);

    const PinMenuItemDef ws_items[] = {
        {"双贴图视觉对比 (Diff)", G_CALLBACK(menu_diff_cb)},
        {"横向合并全部可见贴图",  G_CALLBACK(menu_merge_h_cb)},
        {"纵向合并全部可见贴图",  G_CALLBACK(menu_merge_v_cb)},
        {NULL, NULL},
        {"全部转为缩略图",        G_CALLBACK(menu_all_thumb_cb)},
        {"展开全部缩略图",        G_CALLBACK(menu_all_expand_cb)},
        {"新建白板贴图",          G_CALLBACK(menu_whiteboard_cb)},
        {NULL, NULL},
        {"隐藏其他贴图 (V)",      G_CALLBACK(menu_hide_others_cb)},
        {"显示全部贴图",          G_CALLBACK(menu_show_all_cb)},
        {"还原上次关闭贴图",      G_CALLBACK(menu_restore_cb)},
    };
    make_dark_submenu(menu, "多贴图与工作区", ws_items, sizeof(ws_items) / sizeof(ws_items[0]), p);

    GtkWidget *g_root = gtk_menu_item_new_with_label("分组");
    GtkWidget *g_sub = gtk_menu_new();
    theme_apply_dark_menu(g_sub);
    const char *preset_g[3] = { "默认", "参考", "待办" };
    for (int i = 0; i < 3; i++) {
        char glbl[64];
        snprintf(glbl, sizeof(glbl), "%s%s", strcmp(p->group, preset_g[i]) == 0 ? "✓ " : "", preset_g[i]);
        GtkWidget *gi = gtk_menu_item_new_with_label(glbl);
        g_object_set_data(G_OBJECT(gi), "gname", (gpointer)preset_g[i]);
        g_signal_connect(gi, "activate", G_CALLBACK(menu_set_group_cb), p);
        gtk_menu_shell_append(GTK_MENU_SHELL(g_sub), gi);
    }
    GtkWidget *g_new = gtk_menu_item_new_with_label("+ 新建分组...");
    g_signal_connect(g_new, "activate", G_CALLBACK(menu_new_group_cb), p);
    gtk_menu_shell_append(GTK_MENU_SHELL(g_sub), g_new);
    gtk_menu_item_set_submenu(GTK_MENU_ITEM(g_root), g_sub);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), g_root);

    if (actions_count() > 0) {
        GtkWidget *a_root = gtk_menu_item_new_with_label("自定义动作");
        GtkWidget *a_sub = gtk_menu_new();
        theme_apply_dark_menu(a_sub);
        for (int i = 0; i < actions_count(); i++) {
            GtkWidget *ai = gtk_menu_item_new_with_label(actions_get(i)->name);
            g_object_set_data(G_OBJECT(ai), "aidx", GINT_TO_POINTER(i));
            g_signal_connect(ai, "activate", G_CALLBACK(menu_action_cb), p);
            gtk_menu_shell_append(GTK_MENU_SHELL(a_sub), ai);
        }
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(a_root), a_sub);
        gtk_menu_shell_append(GTK_MENU_SHELL(menu), a_root);
    }

    gtk_menu_shell_append(GTK_MENU_SHELL(menu), gtk_separator_menu_item_new());
    GtkWidget *mc = gtk_menu_item_new_with_label("关闭贴图 (Esc / Ctrl+W)");
    g_signal_connect(mc, "activate", G_CALLBACK(menu_close_cb), p);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mc);
    GtkWidget *mca = gtk_menu_item_new_with_label("关闭全部贴图");
    g_signal_connect(mca, "activate", G_CALLBACK(menu_close_all_cb), p);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mca);

    gtk_widget_show_all(menu);
    gtk_menu_popup_at_pointer(GTK_MENU(menu), (GdkEvent *)ev);
}

static gboolean on_pin_press(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w;
    PinWin *p = (PinWin *)data;
    if (ev->button == 2) {
        if (p->locked) pin_show_hud(p, "贴图已锁定 (按 L 解锁)");
        else pin_close(p);
        return TRUE;
    }
    if (ev->button == 3) { pin_popup_menu(p, ev); return TRUE; }
    if (ev->button != 1) return TRUE;

    if (ev->type == GDK_2BUTTON_PRESS && g_app.cfg.pin_dblclick_thumb && !p->edit_mode) {
        pin_toggle_thumb(p); return TRUE;
    }

    double ix, iy;
    pin_to_image_coords(p, ev->x, ev->y, &ix, &iy);
    p->last_ix = ix; p->last_iy = iy;

    if (p->cropping && !p->thumb_mode) {
        p->crop_dragging = true;
        p->crop_px = (int)ix; p->crop_py = (int)iy;
        p->crop_rect = (Rect){p->crop_px, p->crop_py, 0, 0};
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }

    if (p->edit_mode && !p->thumb_mode) {
        if (ev->type == GDK_2BUTTON_PRESS && p->edit_tool == TOOL_POLYLINE && p->polyline_active) {
            if (p->draft.pt_count >= 2) annot_push(&p->annots, &p->draft);
            annot_item_free(&p->draft); p->has_draft = false; p->polyline_active = false;
            gtk_widget_queue_draw(p->area); return TRUE;
        }
        if (p->edit_tool == TOOL_SELECT) {
            if (p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count) {
                int ah = annot_hit_handle(&p->annots.items[p->sel_annot_idx], ix, iy, 10.0);
                if (ah >= 0) { p->resizing_annot = true; p->annot_handle = ah; return TRUE; }
            }
            int hit = annot_hit_index(&p->annots, ix, iy, 10.0);
            p->sel_annot_idx = hit;
            p->moving_annot = (hit >= 0);
            gtk_widget_queue_draw(p->area);
            return TRUE;
        }
        if (p->edit_tool == TOOL_TEXT) { pin_prompt_text_annot(p, ix, iy); return TRUE; }
        if (p->edit_tool == TOOL_ERASER) {
            annot_erase_at(&p->annots, ix, iy, 12.0);
            gtk_widget_queue_draw(p->area);
            return TRUE;
        }
        if (p->edit_tool == TOOL_NUMBER) {
            Annotation a = {0}; a.type = TOOL_NUMBER; a.color = p->edit_color;
            a.thickness = p->edit_thickness; a.x1 = ix; a.y1 = iy;
            annot_push(&p->annots, &a);
            gtk_widget_queue_draw(p->area); return TRUE;
        }
        if (p->edit_tool == TOOL_POLYLINE) {
            if (!p->polyline_active) {
                annot_item_free(&p->draft); memset(&p->draft, 0, sizeof(p->draft));
                p->draft.type = TOOL_POLYLINE; p->draft.color = p->edit_color;
                p->draft.thickness = p->edit_thickness; p->draft.style_flags = p->edit_flags;
                annot_item_add_pt(&p->draft, ix, iy);
                p->has_draft = true; p->polyline_active = true;
            } else {
                annot_item_add_pt(&p->draft, ix, iy);
            }
            gtk_widget_queue_draw(p->area); return TRUE;
        }
        annot_item_free(&p->draft); memset(&p->draft, 0, sizeof(p->draft));
        p->draft.type = p->edit_tool; p->draft.color = p->edit_color;
        p->draft.thickness = p->edit_thickness;
        p->draft.style_flags = p->edit_flags; p->draft.filled = p->edit_filled;
        p->draft.strength = 3;
        p->draft.x1 = ix; p->draft.y1 = iy; p->draft.x2 = ix; p->draft.y2 = iy;
        p->draft.ctrl_x = ix; p->draft.ctrl_y = iy;
        p->draft.target_x = ix; p->draft.target_y = iy; p->draft.zoom = 2.5;
        if (p->edit_tool == TOOL_PEN || p->edit_tool == TOOL_HIGHLIGHTER)
            annot_item_add_pt(&p->draft, ix, iy);
        p->has_draft = true; p->drawing_annot = true; return TRUE;
    }

    if (ev->state & GDK_SHIFT_MASK) {
        pin_ensure_saved_file(p);
        p->shift_drag_ready = true;
        p->drag_start_rx = (int)ev->x_root; p->drag_start_ry = (int)ev->y_root;
        return TRUE;
    }

    /* Direct text selection on Pin when cursor starts on OCR word (hold Alt to drag window instead) */
    if (!(ev->state & GDK_MOD1_MASK)) {
        int wi = hit_ocr_word(p, ix, iy);
        if (wi >= 0) {
            p->selecting_text = true;
            p->sel_start_idx = wi; p->sel_end_idx = wi;
            gtk_widget_queue_draw(p->area);
            return TRUE;
        }
    }

    if (p->locked) { pin_show_hud(p, "贴图已锁定 (按 L 解锁)"); return TRUE; }
    p->sel_start_idx = -1; p->sel_end_idx = -1;
    p->dragging = true;
    p->drag_start_rx = (int)ev->x_root; p->drag_start_ry = (int)ev->y_root;
    gtk_window_get_position(GTK_WINDOW(p->win), &p->drag_win_x, &p->drag_win_y);
    gtk_widget_queue_draw(p->area);
    return TRUE;
}

static gboolean on_pin_motion(GtkWidget *w, GdkEventMotion *ev, gpointer data) {
    (void)w;
    PinWin *p = (PinWin *)data;
    double ix, iy; pin_to_image_coords(p, ev->x, ev->y, &ix, &iy);
    double dix = ix - p->last_ix, diy = iy - p->last_iy;
    p->last_ix = ix; p->last_iy = iy;

    if (p->crop_dragging) {
        int x0 = p->crop_px < (int)ix ? p->crop_px : (int)ix;
        int y0 = p->crop_py < (int)iy ? p->crop_py : (int)iy;
        int x1 = p->crop_px > (int)ix ? p->crop_px : (int)ix;
        int y1 = p->crop_py > (int)iy ? p->crop_py : (int)iy;
        p->crop_rect = (Rect){ x0, y0, x1 - x0, y1 - y0 };
        gtk_widget_queue_draw(p->area); return TRUE;
    }
    if (p->resizing_annot && p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count) {
        annot_move_handle(&p->annots.items[p->sel_annot_idx], p->annot_handle, ix, iy);
        gtk_widget_queue_draw(p->area); return TRUE;
    }
    if (p->moving_annot && p->sel_annot_idx >= 0 && p->sel_annot_idx < p->annots.count) {
        annot_translate(&p->annots.items[p->sel_annot_idx], dix, diy);
        gtk_widget_queue_draw(p->area); return TRUE;
    }

    if (p->drawing_annot && p->has_draft) {
        p->draft.x2 = ix; p->draft.y2 = iy;
        if (p->draft.type == TOOL_CURVE_ARROW) {
            double dx = ix - p->draft.x1, dy = iy - p->draft.y1;
            p->draft.ctrl_x = (p->draft.x1 + ix) * 0.5 - dy * 0.22;
            p->draft.ctrl_y = (p->draft.y1 + iy) * 0.5 + dx * 0.22;
        } else if (p->draft.type == TOOL_PEN || p->draft.type == TOOL_HIGHLIGHTER) {
            if (p->draft.pt_count == 0 ||
                hypot(ix - p->draft.pts[p->draft.pt_count - 1].x,
                      iy - p->draft.pts[p->draft.pt_count - 1].y) >= 2.0) {
                annot_item_add_pt(&p->draft, ix, iy);
            }
        }
        gtk_widget_queue_draw(p->area); return TRUE;
    }
    if (p->selecting_text) {
        int wi = hit_ocr_word(p, ix, iy);
        if (wi >= 0) { p->sel_end_idx = wi; gtk_widget_queue_draw(p->area); }
        return TRUE;
    }
    if (p->shift_drag_ready) {
        if (hypot(ev->x_root - p->drag_start_rx, ev->y_root - p->drag_start_ry) >= 5.0) {
            p->shift_drag_ready = false;
            static const GtkTargetEntry uri_target[] = { { "text/uri-list", 0, 1 } };
            GtkTargetList *tl = gtk_target_list_new(uri_target, 1);
            gtk_drag_begin_with_coordinates(p->area, tl, GDK_ACTION_COPY, 1, (GdkEvent *)ev, (gint)ev->x, (gint)ev->y);
            gtk_target_list_unref(tl);
        }
        return TRUE;
    }
    if (p->dragging) {
        int nx = p->drag_win_x + ((int)ev->x_root - p->drag_start_rx);
        int ny = p->drag_win_y + ((int)ev->y_root - p->drag_start_ry);
        uint8_t new_snap = 0;
        for (int i = 0; i < g_pin_count; i++) {
            if (g_pins[i] != p && g_pins[i]->snap_edges) {
                g_pins[i]->snap_edges = 0;
                gtk_widget_queue_draw(g_pins[i]->area);
            }
        }
        if (!(ev->state & GDK_MOD1_MASK)) {
            int pad = pin_shadow_pad(p);
            int iw = 0, ih = 0;
            pin_display_size(p, &iw, &ih);
            int lx = nx + pad, rx = nx + pad + iw, cx = lx + iw / 2;
            int ty = ny + pad, by = ny + pad + ih, cy = ty + ih / 2;
            int best_dx = 9, best_dy = 9;
            int snap_dx = 0, snap_dy = 0;
            uint8_t sx_edge = 0, sy_edge = 0;
            PinWin *px_partner = NULL, *py_partner = NULL;
            uint8_t px_pedge = 0, py_pedge = 0;

            Display *dpy = capture_xdisplay();
            int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
            int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
            int scx[2] = { 0, sw }, scy[2] = { 0, sh };
            for (int k = 0; k < 2; k++) {
                int d1 = scx[k] - lx; if (abs(d1) < best_dx) { best_dx = abs(d1); snap_dx = d1; sx_edge = 1; px_partner = NULL; }
                int d2 = scx[k] - rx; if (abs(d2) < best_dx) { best_dx = abs(d2); snap_dx = d2; sx_edge = 2; px_partner = NULL; }
                int d3 = scy[k] - ty; if (abs(d3) < best_dy) { best_dy = abs(d3); snap_dy = d3; sy_edge = 4; py_partner = NULL; }
                int d4 = scy[k] - by; if (abs(d4) < best_dy) { best_dy = abs(d4); snap_dy = d4; sy_edge = 8; py_partner = NULL; }
            }

            for (int i = 0; i < g_pin_count; i++) {
                PinWin *q = g_pins[i];
                if (q == p || !q->win || !gtk_widget_get_visible(q->win)) continue;
                int qx = 0, qy = 0; gtk_window_get_position(GTK_WINDOW(q->win), &qx, &qy);
                int qpad = pin_shadow_pad(q), qw = 0, qh = 0; pin_display_size(q, &qw, &qh);
                int ql = qx + qpad, qr = ql + qw, qc = ql + qw / 2;
                int qt = qy + qpad, qb = qt + qh, qcy = qt + qh / 2;
                int xc[5][3] = {
                    { ql - lx, 1, 1 }, { qr - lx, 1, 2 },
                    { ql - rx, 2, 1 }, { qr - rx, 2, 2 }, { qc - cx, 3, 3 }
                };
                for (int k = 0; k < 5; k++) {
                    if (abs(xc[k][0]) < best_dx) {
                        best_dx = abs(xc[k][0]); snap_dx = xc[k][0];
                        sx_edge = (uint8_t)xc[k][1]; px_partner = q; px_pedge = (uint8_t)xc[k][2];
                    }
                }
                int yc[5][3] = {
                    { qt - ty, 4, 4 }, { qb - ty, 4, 8 },
                    { qt - by, 8, 4 }, { qb - by, 8, 8 }, { qcy - cy, 12, 12 }
                };
                for (int k = 0; k < 5; k++) {
                    if (abs(yc[k][0]) < best_dy) {
                        best_dy = abs(yc[k][0]); snap_dy = yc[k][0];
                        sy_edge = (uint8_t)yc[k][1]; py_partner = q; py_pedge = (uint8_t)yc[k][2];
                    }
                }
            }
            if (best_dx <= 8) {
                nx += snap_dx; new_snap |= sx_edge;
                if (px_partner) { px_partner->snap_edges |= px_pedge; gtk_widget_queue_draw(px_partner->area); }
            }
            if (best_dy <= 8) {
                ny += snap_dy; new_snap |= sy_edge;
                if (py_partner) { py_partner->snap_edges |= py_pedge; gtk_widget_queue_draw(py_partner->area); }
            }
        }
        if (p->snap_edges != new_snap) { p->snap_edges = new_snap; gtk_widget_queue_draw(p->area); }
        gtk_window_move(GTK_WINDOW(p->win), nx, ny);
        pin_reposition_edit_bar(p);
        return TRUE;
    }
    /* Show I-beam cursor when hovering over selectable OCR text */
    GdkWindow *gw = gtk_widget_get_window(p->area);
    if (gw && !p->edit_mode) {
        const char *cname = (hit_ocr_word(p, ix, iy) >= 0) ? "text" : "default";
        GdkCursor *cur = gdk_cursor_new_from_name(gdk_window_get_display(gw), cname);
        if (cur) { gdk_window_set_cursor(gw, cur); g_object_unref(cur); }
    }
    return TRUE;
}

static gboolean on_pin_release(GtkWidget *w, GdkEventButton *ev, gpointer data) {
    (void)w; (void)ev;
    PinWin *p = (PinWin *)data;
    p->crop_dragging = false;
    p->moving_annot = false;
    p->resizing_annot = false;
    if (p->drawing_annot && p->has_draft) {
        annot_push(&p->annots, &p->draft); annot_item_free(&p->draft);
        p->has_draft = false; p->drawing_annot = false; gtk_widget_queue_draw(p->area);
    }
    if (p->selecting_text) {
        p->selecting_text = false;
        pin_show_hud(p, "按 Ctrl+C 复制选中文字");
    }
    p->dragging = false; p->shift_drag_ready = false;
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i]->snap_edges) {
            g_pins[i]->snap_edges = 0;
            gtk_widget_queue_draw(g_pins[i]->area);
        }
    }
    return TRUE;
}

static gboolean on_pin_scroll(GtkWidget *w, GdkEventScroll *ev, gpointer data) {
    (void)w; PinWin *p = (PinWin *)data;
    if (p->thumb_mode) return TRUE;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    double step = (ev->direction == GDK_SCROLL_UP) ? 1.0 : (ev->direction == GDK_SCROLL_DOWN ? -1.0 : 0.0);
    if (step == 0.0) return TRUE;
    char hud[64];
    if (ctrl) {
        p->opacity = fmax(0.20, fmin(1.0, p->opacity + step * 0.05));
        gtk_widget_set_opacity(p->win, p->opacity);
        snprintf(hud, sizeof(hud), "透明度 %.0f%%", p->opacity * 100.0);
    } else {
        if (p->locked) { pin_show_hud(p, "贴图已锁定 (按 L 解锁)"); return TRUE; }
        p->zoom = fmax(0.10, fmin(5.0, p->zoom * (step > 0 ? 1.1 : 1.0 / 1.1)));
        pin_update_size(p);
        snprintf(hud, sizeof(hud), "%.0f%%", p->zoom * 100.0);
    }
    pin_show_hud(p, hud);
    return TRUE;
}

static gboolean on_pin_key(GtkWidget *w, GdkEventKey *ev, gpointer data) {
    (void)w; PinWin *p = (PinWin *)data;
    bool ctrl = (ev->state & GDK_CONTROL_MASK) != 0;
    bool shift = (ev->state & GDK_SHIFT_MASK) != 0;
    bool alt = (ev->state & GDK_MOD1_MASK) != 0;
    guint kv = ev->keyval;

    if (p->cropping) {
        if (kv == GDK_KEY_Escape) { p->cropping = false; p->crop_rect = (Rect){0}; gtk_widget_queue_draw(p->area); return TRUE; }
        if ((kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) && p->crop_rect.w >= 8 && p->crop_rect.h >= 8) {
            cairo_surface_t *ns = surface_crop(p->surf, p->crop_rect);
            if (ns) {
                pin_invalidate_disp(p);
                cairo_surface_destroy(p->surf);
                p->surf = ns;
                p->saved_path[0] = '\0';
                annot_clear(&p->annots);
                ocr_words_free(&p->ocr_words); p->ocr_ready = false;
                p->cropping = false; p->crop_rect = (Rect){0};
                pin_update_size(p);
                if (g_app.cfg.pin_auto_ocr) pin_start_ocr(p);
                pin_show_hud(p, "已完成无损裁剪");
            }
            return TRUE;
        }
        return TRUE;
    }

    /* Close vs permanent destroy */
    if ((shift && kv == GDK_KEY_Escape) || kv == GDK_KEY_Delete || (ctrl && (kv == GDK_KEY_d || kv == GDK_KEY_D))) {
        if (p->locked) pin_show_hud(p, "贴图已锁定 (按 L 解锁)");
        else pin_destroy(p);
        return TRUE;
    }
    if (kv == GDK_KEY_Escape || (ctrl && (kv == GDK_KEY_w || kv == GDK_KEY_W))) {
        if (p->locked) pin_show_hud(p, "贴图已锁定 (按 L 解锁)");
        else pin_close(p);
        return TRUE;
    }

    /* Clipboard / save / translate / prefs */
    if (ctrl && shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) {
        if (p->sel_start_idx >= 0 && p->sel_end_idx >= 0) pin_copy_selected_text(p);
        else pin_copy_file(p);
        return TRUE;
    }
    if (ctrl && alt && (kv == GDK_KEY_c || kv == GDK_KEY_C)) { pin_copy_image(p); return TRUE; }
    if (ctrl && (kv == GDK_KEY_c || kv == GDK_KEY_C)) {
        if (p->sel_start_idx >= 0 && p->sel_end_idx >= 0) pin_copy_selected_text(p);
        else pin_copy_smart(p);
        return TRUE;
    }
    if (ctrl && shift && (kv == GDK_KEY_s || kv == GDK_KEY_S)) { pin_quick_save(p); return TRUE; }
    if (ctrl && (kv == GDK_KEY_s || kv == GDK_KEY_S)) { pin_save_dialog(p); return TRUE; }
    if (ctrl && (kv == GDK_KEY_v || kv == GDK_KEY_V)) { pin_replace_from_clipboard(p); return TRUE; }
    if (ctrl && (kv == GDK_KEY_z || kv == GDK_KEY_Z)) {
        if (shift) annot_clear(&p->annots); else annot_undo(&p->annots);
        gtk_widget_queue_draw(p->area); return TRUE;
    }
    if (ctrl && (kv == GDK_KEY_y || kv == GDK_KEY_Y)) { annot_redo(&p->annots); gtk_widget_queue_draw(p->area); return TRUE; }
    if (ctrl && (kv == GDK_KEY_q || kv == GDK_KEY_Q)) { menu_tr_cb(NULL, p); return TRUE; }
    if (ctrl && (kv == GDK_KEY_f || kv == GDK_KEY_F)) { pin_show_find_bar(p); return TRUE; }
    if (ctrl && shift && (kv == GDK_KEY_p || kv == GDK_KEY_P)) { tray_show_preferences(); return TRUE; }
    if (ctrl || alt) return FALSE;

    /* OCR / QR */
    if ((shift && (kv == GDK_KEY_C || kv == GDK_KEY_c)) || kv == GDK_KEY_o || kv == GDK_KEY_O) {
        menu_ocr_cb(NULL, p); return TRUE;
    }
    if ((shift && (kv == GDK_KEY_D || kv == GDK_KEY_d)) || kv == GDK_KEY_q || kv == GDK_KEY_Q) {
        pin_scan_qr(p); return TRUE;
    }

    /* Annotation tools via Shift+1..0 / Shift+= */
    ToolType st = TOOL_NONE;
    switch (kv) {
        case GDK_KEY_exclam:      st = (p->edit_tool == TOOL_RECT) ? TOOL_ELLIPSE : TOOL_RECT; break;
        case GDK_KEY_at:          st = TOOL_LINE; break;
        case GDK_KEY_numbersign:  st = TOOL_ARROW; break;
        case GDK_KEY_dollar:      st = TOOL_NUMBER; break;
        case GDK_KEY_percent:     st = TOOL_PEN; break;
        case GDK_KEY_asciicircum: st = TOOL_HIGHLIGHTER; break;
        case GDK_KEY_ampersand:   st = (p->edit_tool == TOOL_MOSAIC) ? TOOL_BLUR : TOOL_MOSAIC; break;
        case GDK_KEY_asterisk:    st = TOOL_TEXT; break;
        case GDK_KEY_parenleft:   st = TOOL_ERASER; break;
        case GDK_KEY_parenright:  st = TOOL_SPOTLIGHT; break;
        case GDK_KEY_plus:        st = TOOL_MAGNIFIER; break;
        default: break;
    }
    if (st != TOOL_NONE) {
        if (!p->edit_mode) pin_toggle_edit_mode(p);
        p->edit_tool = st;
        pin_sync_edit_bar_state(p);
        gtk_widget_queue_draw(p->area);
        return TRUE;
    }

    /* Pin transform & state keys */
    switch (kv) {
        case GDK_KEY_k: case GDK_KEY_K: menu_crop_cb(NULL, p); return TRUE;
        case GDK_KEY_space:
            if (p->is_anim) { p->anim_paused = !p->anim_paused; pin_show_hud(p, p->anim_paused ? "动图暂停" : "动图播放"); return TRUE; }
            pin_toggle_edit_mode(p); return TRUE;
        case GDK_KEY_e: case GDK_KEY_E: pin_toggle_edit_mode(p); return TRUE;
        case GDK_KEY_1: p->rot_deg = (p->rot_deg + 90) % 360; pin_update_size(p); pin_show_hud(p, "旋转 +90°"); return TRUE;
        case GDK_KEY_2: p->rot_deg = (p->rot_deg + 270) % 360; pin_update_size(p); pin_show_hud(p, "旋转 -90°"); return TRUE;
        case GDK_KEY_3: p->flip_h = !p->flip_h; gtk_widget_queue_draw(p->area); pin_show_hud(p, "水平翻转"); return TRUE;
        case GDK_KEY_4: p->flip_v = !p->flip_v; gtk_widget_queue_draw(p->area); pin_show_hud(p, "垂直翻转"); return TRUE;
        case GDK_KEY_5: p->grayscale = !p->grayscale; pin_invalidate_disp(p); gtk_widget_queue_draw(p->area); pin_show_hud(p, p->grayscale ? "灰度化" : "恢复彩色"); return TRUE;
        case GDK_KEY_6: p->invert = !p->invert; pin_invalidate_disp(p); gtk_widget_queue_draw(p->area); pin_show_hud(p, p->invert ? "反色" : "取消反色"); return TRUE;
        case GDK_KEY_7:
            p->brightness = p->brightness + 10 > 80 ? 80 : p->brightness + 10;
            pin_invalidate_disp(p); gtk_widget_queue_draw(p->area);
            { char b[32]; snprintf(b, sizeof(b), "亮度 %+d%%", p->brightness); pin_show_hud(p, b); }
            return TRUE;
        case GDK_KEY_8:
            p->brightness = p->brightness - 10 < -80 ? -80 : p->brightness - 10;
            pin_invalidate_disp(p); gtk_widget_queue_draw(p->area);
            { char b[32]; snprintf(b, sizeof(b), "亮度 %+d%%", p->brightness); pin_show_hud(p, b); }
            return TRUE;
        case GDK_KEY_0: menu_reset_cb(NULL, p); return TRUE;
        case GDK_KEY_r: case GDK_KEY_R: pin_toggle_thumb(p); return TRUE;
        case GDK_KEY_l: case GDK_KEY_L:
            p->locked = !p->locked; pin_show_hud(p, p->locked ? "已锁定" : "已解锁"); return TRUE;
        case GDK_KEY_h: case GDK_KEY_H:
            p->hide_marks = !p->hide_marks; gtk_widget_queue_draw(p->area);
            pin_show_hud(p, p->hide_marks ? "隐藏标注" : "显示标注"); return TRUE;
        case GDK_KEY_y: case GDK_KEY_Y:
            p->has_shadow = !p->has_shadow; pin_update_size(p);
            pin_show_hud(p, p->has_shadow ? "显示阴影" : "隐藏阴影"); return TRUE;
        case GDK_KEY_v: case GDK_KEY_V: pin_hide_other_pins(p); return TRUE;
        case GDK_KEY_Tab: pin_focus_next(p); return TRUE;
        case GDK_KEY_x: case GDK_KEY_X: pin_set_click_through(p, !p->click_through); return TRUE;
        case GDK_KEY_equal:
            if (p->locked) pin_show_hud(p, "贴图已锁定 (按 L 解锁)");
            else { p->zoom = fmin(5.0, p->zoom * 1.1); pin_update_size(p); char z[32]; snprintf(z, sizeof(z), "%.0f%%", p->zoom * 100.0); pin_show_hud(p, z); }
            return TRUE;
        case GDK_KEY_minus:
            if (p->locked) pin_show_hud(p, "贴图已锁定 (按 L 解锁)");
            else { p->zoom = fmax(0.10, p->zoom / 1.1); pin_update_size(p); char z[32]; snprintf(z, sizeof(z), "%.0f%%", p->zoom * 100.0); pin_show_hud(p, z); }
            return TRUE;
        case GDK_KEY_Up: case GDK_KEY_Down: case GDK_KEY_Left: case GDK_KEY_Right:
            if (p->locked) { pin_show_hud(p, "贴图已锁定 (按 L 解锁)"); return TRUE; }
            {
                int wx = 0, wy = 0; gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
                if (kv == GDK_KEY_Up) wy--;
                else if (kv == GDK_KEY_Down) wy++;
                else if (kv == GDK_KEY_Left) wx--;
                else if (kv == GDK_KEY_Right) wx++;
                gtk_window_move(GTK_WINDOW(p->win), wx, wy);
                pin_reposition_edit_bar(p);
            }
            return TRUE;
        default: break;
    }
    return FALSE;
}

static gboolean on_pin_enter(GtkWidget *w, GdkEventCrossing *e, gpointer d) { (void)w;(void)e; PinWin *p=d; p->hovered=true; gtk_widget_queue_draw(p->area); return FALSE; }
static gboolean on_pin_leave(GtkWidget *w, GdkEventCrossing *e, gpointer d) { (void)w;(void)e; PinWin *p=d; p->hovered=false; gtk_widget_queue_draw(p->area); return FALSE; }

/* Background TSV OCR for direct text selection on Pin */
typedef struct {
    uint64_t pin_id;
    cairo_surface_t *surf;
    OcrWordList words;
} PinOcrJob;

static gboolean pin_ocr_done_idle(gpointer d) {
    PinOcrJob *job = (PinOcrJob *)d;
    PinWin *p = find_pin_by_id(job->pin_id);
    if (p) {
        ocr_words_free(&p->ocr_words);
        p->ocr_words = job->words;
        p->ocr_ready = (p->ocr_words.count > 0);
        memset(&job->words, 0, sizeof(job->words));
        if (p->find_bar) pin_update_find_matches(p);
    } else {
        ocr_words_free(&job->words);
    }
    free(job);
    return G_SOURCE_REMOVE;
}

static gpointer pin_ocr_thread_fn(gpointer d) {
    PinOcrJob *job = (PinOcrJob *)d;
    ocr_extract_words_sync(job->surf, &job->words);
    cairo_surface_destroy(job->surf);
    job->surf = NULL;
    g_idle_add(pin_ocr_done_idle, job);
    return NULL;
}

static gboolean pin_live_tick_cb(gpointer d) {
    PinWin *p = (PinWin *)d;
    if (p->live_paused || !p->is_live) return G_SOURCE_CONTINUE;
    cairo_surface_t *s = capture_region_shm(p->live_rect.x, p->live_rect.y, p->live_rect.w, p->live_rect.h);
    if (s) {
        if (p->surf) cairo_surface_destroy(p->surf);
        p->surf = s;
        gtk_widget_queue_draw(p->area);
    }
    return G_SOURCE_CONTINUE;
}

static PinWin *create_pin_internal(cairo_surface_t *surf, int x, int y, const char *saved_path, bool enable_ocr) {
    if (!surf || g_pin_count >= MAX_PINS) return NULL;
    PinWin *p = calloc(1, sizeof(PinWin));
    if (!p) return NULL;
    p->id = g_next_pin_id++;
    p->surf = surface_clone_preserve(surf);
    if (!p->surf) { free(p); return NULL; }
    if (saved_path && *saved_path) snprintf(p->saved_path, sizeof(p->saved_path), "%s", saved_path);
    p->zoom = 1.0; p->opacity = 1.0; p->base_x = x; p->base_y = y;
    snprintf(p->group, sizeof(p->group), "默认");
    p->has_shadow = surface_has_alpha(p->surf) ? false : g_app.cfg.pin_shadow;
    p->edit_color = (Color){0.93, 0.24, 0.24, 1.0};
    p->edit_thickness = 4.0;
    p->sel_annot_idx = -1;
    p->sel_start_idx = -1; p->sel_end_idx = -1;
    annot_init(&p->annots);
    ocr_words_init(&p->ocr_words);

    p->win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(p->win), "Sholuna 贴图");
    gtk_window_set_decorated(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(p->win), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(p->win), TRUE);
    gtk_window_set_skip_pager_hint(GTK_WINDOW(p->win), TRUE);
    gtk_widget_set_app_paintable(p->win, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(p->win));
    if (vis) gtk_widget_set_visual(p->win, vis);

    p->area = gtk_drawing_area_new();
    gtk_widget_add_events(p->area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                          GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK |
                          GDK_ENTER_NOTIFY_MASK | GDK_LEAVE_NOTIFY_MASK | GDK_KEY_PRESS_MASK);
    static const GtkTargetEntry drop_targets[] = { { "text/uri-list", 0, 1 } };
    gtk_drag_dest_set(p->area, GTK_DEST_DEFAULT_ALL, drop_targets, 1, GDK_ACTION_COPY);
    gtk_container_add(GTK_CONTAINER(p->win), p->area);

    g_signal_connect(p->area, "draw", G_CALLBACK(on_pin_draw), p);
    g_signal_connect(p->area, "button-press-event", G_CALLBACK(on_pin_press), p);
    g_signal_connect(p->area, "button-release-event", G_CALLBACK(on_pin_release), p);
    g_signal_connect(p->area, "motion-notify-event", G_CALLBACK(on_pin_motion), p);
    g_signal_connect(p->area, "scroll-event", G_CALLBACK(on_pin_scroll), p);
    g_signal_connect(p->area, "enter-notify-event", G_CALLBACK(on_pin_enter), p);
    g_signal_connect(p->area, "leave-notify-event", G_CALLBACK(on_pin_leave), p);
    g_signal_connect(p->area, "drag-data-get", G_CALLBACK(on_drag_data_get), p);
    g_signal_connect(p->area, "drag-data-received", G_CALLBACK(on_drag_data_received), p);
    g_signal_connect(p->win, "key-press-event", G_CALLBACK(on_pin_key), p);

    int pad = pin_shadow_pad(p);
    int sw = cairo_image_surface_get_width(p->surf);
    int sh = cairo_image_surface_get_height(p->surf);
    gtk_window_set_default_size(GTK_WINDOW(p->win), sw + pad * 2, sh + pad * 2);
    gtk_widget_set_size_request(p->area, sw + pad * 2, sh + pad * 2);
    gtk_window_move(GTK_WINDOW(p->win), x - pad, y - pad);
    gtk_widget_show_all(p->win);

    GdkWindow *gw = gtk_widget_get_window(p->win);
    if (gw) app_register_own_window(GDK_WINDOW_XID(gw));

    g_pins[g_pin_count++] = p;
    g_pins_hidden = false;

    if (enable_ocr && g_app.cfg.pin_auto_ocr) pin_start_ocr(p);
    return p;
}

static void pin_start_ocr(PinWin *p) {
    PinOcrJob *job = calloc(1, sizeof(PinOcrJob));
    if (job) {
        job->pin_id = p->id;
        job->surf = surface_clone_rgb24(p->surf);
        GThread *th = g_thread_new("pin-ocr", pin_ocr_thread_fn, job);
        g_thread_unref(th);
    }
}

void pin_create_from_surface(cairo_surface_t *surf, int x, int y, const char *saved_path) {
    create_pin_internal(surf, x, y, saved_path, true);
}

void pin_create_live_region(Rect r) {
    cairo_surface_t *s = capture_region_shm(r.x, r.y, r.w, r.h);
    if (!s) return;
    PinWin *p = create_pin_internal(s, r.x + 24, r.y + 24, NULL, false);
    cairo_surface_destroy(s);
    if (!p) return;
    p->is_live = true;
    p->live_rect = r;
    p->live_timer = g_timeout_add(200, pin_live_tick_cb, p);
    sholuna_notify("Sholuna 动态贴图", "正在 5 FPS 实时镜像选区（右键可暂停）");
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
static gboolean pin_anim_tick_cb(gpointer d) {
    PinWin *p = (PinWin *)d;
    if (!p->is_anim || !p->anim_iter) return G_SOURCE_REMOVE;
    int delay = gdk_pixbuf_animation_iter_get_delay_time(p->anim_iter);
    if (delay < 20) delay = 50;
    if (!p->anim_paused) {
        gdk_pixbuf_animation_iter_advance(p->anim_iter, NULL);
        GdkPixbuf *pb = gdk_pixbuf_animation_iter_get_pixbuf(p->anim_iter);
        if (pb) {
            int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
            cairo_surface_t *ns = cairo_image_surface_create(
                gdk_pixbuf_get_has_alpha(pb) ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
            cairo_t *cr = cairo_create(ns);
            gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
            cairo_paint(cr);
            cairo_destroy(cr);
            pin_invalidate_disp(p);
            if (p->surf) cairo_surface_destroy(p->surf);
            p->surf = ns;
            gtk_widget_queue_draw(p->area);
        }
    }
    p->anim_timer = g_timeout_add((guint)delay, pin_anim_tick_cb, p);
    return G_SOURCE_REMOVE;
}

bool pin_create_from_gif_file(const char *path, int x, int y) {
    if (!path || !*path) return false;
    GError *err = NULL;
    GdkPixbufAnimation *anim = gdk_pixbuf_animation_new_from_file(path, &err);
    if (!anim) { if (err) g_error_free(err); return false; }
    if (gdk_pixbuf_animation_is_static_image(anim)) { g_object_unref(anim); return false; }
    GdkPixbufAnimationIter *iter = gdk_pixbuf_animation_get_iter(anim, NULL);
    GdkPixbuf *pb = gdk_pixbuf_animation_iter_get_pixbuf(iter);
    if (!pb) { g_object_unref(iter); g_object_unref(anim); return false; }
    int w = gdk_pixbuf_get_width(pb), h = gdk_pixbuf_get_height(pb);
    cairo_surface_t *s0 = cairo_image_surface_create(
        gdk_pixbuf_get_has_alpha(pb) ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(s0);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    PinWin *p = create_pin_internal(s0, x, y, path, false);
    cairo_surface_destroy(s0);
    if (!p) { g_object_unref(iter); g_object_unref(anim); return false; }
    p->is_anim = true;
    p->anim = anim;
    p->anim_iter = iter;
    int delay = gdk_pixbuf_animation_iter_get_delay_time(iter);
    if (delay < 20) delay = 50;
    p->anim_timer = g_timeout_add((guint)delay, pin_anim_tick_cb, p);
    sholuna_notify("Sholuna 动图贴图", "已载入动态图像（Space 暂停/播放）");
    return true;
}
#pragma GCC diagnostic pop

void pin_create_from_file(const char *path) {
    if (pin_create_from_gif_file(path, 140, 120)) return;
    cairo_surface_t *s = png_load_file(path);
    if (!s) return;
    pin_create_from_surface(s, 140, 120, path);
    cairo_surface_destroy(s);
}

void pin_create_whiteboard(int w, int h) {
    if (w < 120) w = 800;
    if (h < 80) h = 520;
    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(s);
    cairo_set_source_rgb(cr, 0.99, 0.99, 1.0);
    cairo_paint(cr);
    cairo_set_source_rgba(cr, 0.85, 0.88, 0.93, 0.45);
    cairo_set_line_width(cr, 1.0);
    for (int x = 24; x < w; x += 24) { cairo_move_to(cr, x + 0.5, 0); cairo_line_to(cr, x + 0.5, h); }
    for (int y = 24; y < h; y += 24) { cairo_move_to(cr, 0, y + 0.5); cairo_line_to(cr, w, y + 0.5); }
    cairo_stroke(cr);
    cairo_destroy(cr);
    PinWin *p = create_pin_internal(s, 180, 120, NULL, false);
    cairo_surface_destroy(s);
    if (p) {
        snprintf(p->group, sizeof(p->group), "白板");
        pin_toggle_edit_mode(p);
        p->edit_tool = TOOL_PEN;
        pin_sync_edit_bar_state(p);
    }
}

void pin_all_thumbnail(bool thumb) {
    for (int i = 0; i < g_pin_count; i++) {
        if (g_pins[i]->thumb_mode != thumb) pin_toggle_thumb(g_pins[i]);
    }
}

void pin_group_toggle(const char *group) {
    if (!group || !*group) return;
    bool any_vis = false;
    for (int i = 0; i < g_pin_count; i++) {
        if (strcmp(g_pins[i]->group, group) == 0 && gtk_widget_get_visible(g_pins[i]->win)) {
            any_vis = true; break;
        }
    }
    for (int i = 0; i < g_pin_count; i++) {
        if (strcmp(g_pins[i]->group, group) == 0) {
            if (any_vis) gtk_widget_hide(g_pins[i]->win);
            else gtk_widget_show_all(g_pins[i]->win);
        }
    }
}

void pin_group_close(const char *group) {
    if (!group || !*group) return;
    for (int i = g_pin_count - 1; i >= 0; i--) {
        if (strcmp(g_pins[i]->group, group) == 0 && !g_pins[i]->locked) {
            pin_close_internal(g_pins[i], true);
        }
    }
}

bool pin_merge_visible(int mode) {
    cairo_surface_t *parts[MAX_PINS];
    int n = 0, total_w = 0, total_h = 0, max_w = 0, max_h = 0;
    const int gap = 12;
    for (int i = 0; i < g_pin_count; i++) {
        if (!gtk_widget_get_visible(g_pins[i]->win)) continue;
        cairo_surface_t *r = pin_build_rendered_surface(g_pins[i]);
        if (!r) continue;
        int w = cairo_image_surface_get_width(r), h = cairo_image_surface_get_height(r);
        parts[n++] = r;
        total_w += w + (n > 1 ? gap : 0);
        total_h += h + (n > 1 ? gap : 0);
        if (w > max_w) max_w = w;
        if (h > max_h) max_h = h;
    }
    if (n < 2) {
        for (int i = 0; i < n; i++) cairo_surface_destroy(parts[i]);
        sholuna_notify("Sholuna 合并贴图", "需要至少 2 张可见贴图才能合并");
        return false;
    }
    int cw = (mode == 0) ? total_w : max_w;
    int ch = (mode == 1) ? total_h : max_h;
    cairo_surface_t *merged = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cw, ch);
    cairo_t *cr = cairo_create(merged);
    cairo_set_source_rgb(cr, 0.96, 0.97, 0.99);
    cairo_paint(cr);
    int cur = 0;
    for (int i = 0; i < n; i++) {
        int w = cairo_image_surface_get_width(parts[i]), h = cairo_image_surface_get_height(parts[i]);
        if (mode == 0) { cairo_set_source_surface(cr, parts[i], cur, (ch - h) / 2); cur += w + gap; }
        else { cairo_set_source_surface(cr, parts[i], (cw - w) / 2, cur); cur += h + gap; }
        cairo_paint(cr);
        cairo_surface_destroy(parts[i]);
    }
    cairo_destroy(cr);
    pin_create_from_surface(merged, 120, 100, NULL);
    cairo_surface_destroy(merged);
    sholuna_notify("Sholuna 合并贴图", "已生成合并后的无损新贴图");
    return true;
}

int pin_list_snapshot(PinInfo *out, int max_n) {
    int n = g_pin_count < max_n ? g_pin_count : max_n;
    for (int i = 0; i < n; i++) {
        out[i].id = g_pins[i]->id;
        out[i].w = cairo_image_surface_get_width(g_pins[i]->surf);
        out[i].h = cairo_image_surface_get_height(g_pins[i]->surf);
        snprintf(out[i].group, sizeof(out[i].group), "%s", g_pins[i]->group);
        out[i].locked = g_pins[i]->locked;
        out[i].thumb_mode = g_pins[i]->thumb_mode;
        out[i].is_live = g_pins[i]->is_live;
        out[i].is_anim = g_pins[i]->is_anim;
    }
    return n;
}

void pin_focus_by_id(uint64_t id) {
    PinWin *p = find_pin_by_id(id);
    if (p && p->win) { gtk_widget_show_all(p->win); gtk_window_present(GTK_WINDOW(p->win)); }
}

void pin_close_by_id(uint64_t id) {
    PinWin *p = find_pin_by_id(id);
    if (p && !p->locked) pin_close_internal(p, true);
}

bool pin_diff_top_two(void) {
    PinWin *pair[2] = {NULL, NULL};
    int found = 0;
    for (int i = g_pin_count - 1; i >= 0 && found < 2; i--) {
        if (g_pins[i]->win && gtk_widget_get_visible(g_pins[i]->win)) pair[found++] = g_pins[i];
    }
    if (found < 2) {
        sholuna_notify("Sholuna 视觉 Diff", "请至少保留 2 张可见贴图进行对比");
        return false;
    }
    cairo_surface_t *sa = pin_build_rendered_surface(pair[1]);
    cairo_surface_t *sb = pin_build_rendered_surface(pair[0]);
    if (!sa || !sb) {
        if (sa) cairo_surface_destroy(sa);
        if (sb) cairo_surface_destroy(sb);
        return false;
    }
    char la[32], lb[32];
    snprintf(la, sizeof(la), "贴图 #%llu", (unsigned long long)pair[1]->id);
    snprintf(lb, sizeof(lb), "贴图 #%llu", (unsigned long long)pair[0]->id);
    diff_show_surfaces(sa, sb, la, lb);
    cairo_surface_destroy(sa);
    cairo_surface_destroy(sb);
    return true;
}

int pin_export_workspace_items(const char *ws_dir, FILE *manifest_fp) {
    if (!ws_dir || !manifest_fp) return 0;
    int exported = 0;
    for (int i = 0; i < g_pin_count; i++) {
        PinWin *p = g_pins[i];
        if (!p->surf) continue;
        char img_name[64], img_path[PATH_MAX], slna_name[64] = "", slna_path[PATH_MAX];
        snprintf(img_name, sizeof(img_name), "pin_%d.png", exported);
        snprintf(img_path, sizeof(img_path), "%s/%s", ws_dir, img_name);
        if (!png_save_surface(p->surf, img_path, 2, 96)) continue;
        if (p->annots.count > 0) {
            snprintf(slna_name, sizeof(slna_name), "pin_%d.slna", exported);
            snprintf(slna_path, sizeof(slna_path), "%s/%s", ws_dir, slna_name);
            annot_save_sidecar(slna_path, &p->annots, img_name, false, 0);
        }
        int wx = p->base_x, wy = p->base_y;
        if (p->win) gtk_window_get_position(GTK_WINDOW(p->win), &wx, &wy);
        fprintf(manifest_fp,
                "[pin_%d]\nimg=%s\nslna=%s\nx=%d\ny=%d\nzoom=%.4f\nopacity=%.4f\n"
                "rot=%d\nflip_h=%d\nflip_v=%d\nshadow=%d\nlocked=%d\nthumb=%d\n"
                "gray=%d\ninvert=%d\nbright=%d\ngroup=%s\n",
                exported, img_name, slna_name, wx, wy, p->zoom, p->opacity,
                p->rot_deg, p->flip_h ? 1 : 0, p->flip_v ? 1 : 0, p->has_shadow ? 1 : 0,
                p->locked ? 1 : 0, p->thumb_mode ? 1 : 0, p->grayscale ? 1 : 0,
                p->invert ? 1 : 0, p->brightness, p->group[0] ? p->group : "默认");
        exported++;
    }
    return exported;
}

void pin_create_from_workspace_entry(const char *img_path, const char *slna_path, const PinWsMeta *m) {
    if (!img_path || !m) return;
    cairo_surface_t *s = png_load_file(img_path);
    if (!s) return;
    PinWin *p = create_pin_internal(s, m->x, m->y, NULL, false);
    cairo_surface_destroy(s);
    if (!p) return;
    p->zoom = (m->zoom >= 0.1 && m->zoom <= 5.0) ? m->zoom : 1.0;
    p->opacity = (m->opacity >= 0.2 && m->opacity <= 1.0) ? m->opacity : 1.0;
    p->rot_deg = m->rot_deg;
    p->flip_h = m->flip_h;
    p->flip_v = m->flip_v;
    p->has_shadow = m->has_shadow;
    p->locked = m->locked;
    p->grayscale = m->grayscale;
    p->invert = m->invert;
    p->brightness = m->brightness;
    snprintf(p->group, sizeof(p->group), "%s", m->group[0] ? m->group : "默认");
    if (slna_path && *slna_path) {
        annot_load_sidecar(slna_path, &p->annots, NULL, 0, NULL, NULL);
    }
    pin_invalidate_disp(p);
    pin_update_size(p);
    if (p->win) {
        gtk_widget_set_opacity(p->win, p->opacity);
        gtk_window_move(GTK_WINDOW(p->win), m->x, m->y);
    }
    if (m->thumb_mode && !p->thumb_mode) pin_toggle_thumb(p);
}

char *pin_markdown_to_pango_markup(const char *md) {
    if (!md) return strdup("");
    GString *out = g_string_new("");
    const char *p = md;
    bool in_fence = false;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[1024];
        if (len >= sizeof(line)) len = sizeof(line) - 1;
        memcpy(line, p, len); line[len] = '\0';
        if (len > 0 && line[len - 1] == '\r') line[--len] = '\0';

        if (strncmp(line, "```", 3) == 0) {
            in_fence = !in_fence;
            if (eol) p = eol + 1; else break;
            continue;
        }
        if (in_fence) {
            gchar *esc = g_markup_escape_text(line, -1);
            g_string_append_printf(out, "<tt><span background='#E8EDF5'> %s </span></tt>", esc);
            g_free(esc);
        } else if (strcmp(line, "---") == 0 || strcmp(line, "***") == 0) {
            g_string_append(out, "<span foreground='#94A3B8'>────────────────────</span>");
        } else if (strncmp(line, "### ", 4) == 0) {
            gchar *esc = g_markup_escape_text(line + 4, -1);
            g_string_append_printf(out, "<span weight='bold' size='medium'>%s</span>", esc);
            g_free(esc);
        } else if (strncmp(line, "## ", 3) == 0) {
            gchar *esc = g_markup_escape_text(line + 3, -1);
            g_string_append_printf(out, "<span weight='bold' size='large'>%s</span>", esc);
            g_free(esc);
        } else if (strncmp(line, "# ", 2) == 0) {
            gchar *esc = g_markup_escape_text(line + 2, -1);
            g_string_append_printf(out, "<span weight='bold' size='x-large'>%s</span>", esc);
            g_free(esc);
        } else {
            const char *s = line;
            if (strncmp(s, "- ", 2) == 0 || strncmp(s, "* ", 2) == 0) {
                g_string_append(out, "• "); s += 2;
            }
            while (*s) {
                if (s[0] == '*' && s[1] == '*') {
                    const char *end = strstr(s + 2, "**");
                    if (end) {
                        gchar *esc = g_markup_escape_text(s + 2, (gssize)(end - (s + 2)));
                        g_string_append_printf(out, "<b>%s</b>", esc); g_free(esc);
                        s = end + 2; continue;
                    }
                }
                if (s[0] == '~' && s[1] == '~') {
                    const char *end = strstr(s + 2, "~~");
                    if (end) {
                        gchar *esc = g_markup_escape_text(s + 2, (gssize)(end - (s + 2)));
                        g_string_append_printf(out, "<s>%s</s>", esc); g_free(esc);
                        s = end + 2; continue;
                    }
                }
                if (s[0] == '`') {
                    const char *end = strchr(s + 1, '`');
                    if (end) {
                        gchar *esc = g_markup_escape_text(s + 1, (gssize)(end - (s + 1)));
                        g_string_append_printf(out, "<tt><span background='#E8EDF5'> %s </span></tt>", esc);
                        g_free(esc); s = end + 1; continue;
                    }
                }
                if (s[0] == '*' && s[1] != '*' && s[1] != ' ' && s[1] != '\0') {
                    const char *end = strchr(s + 1, '*');
                    if (end && end > s + 1) {
                        gchar *esc = g_markup_escape_text(s + 1, (gssize)(end - (s + 1)));
                        g_string_append_printf(out, "<i>%s</i>", esc); g_free(esc);
                        s = end + 1; continue;
                    }
                }
                const char *nx = g_utf8_find_next_char(s, NULL);
                gssize clen = (nx && nx > s) ? (gssize)(nx - s) : 1;
                if (g_utf8_validate(s, clen, NULL)) {
                    gchar *ch = g_markup_escape_text(s, clen);
                    g_string_append(out, ch); g_free(ch);
                } else {
                    g_string_append_c(out, '?');
                }
                s += clen;
            }
        }
        if (eol) { g_string_append_c(out, '\n'); p = eol + 1; } else break;
    }
    char *res = strdup(out->str);
    g_string_free(out, TRUE);
    if (!pango_parse_markup(res, -1, 0, NULL, NULL, NULL, NULL)) {
        free(res);
        gchar *safe = g_markup_escape_text(md, -1);
        res = strdup(safe);
        g_free(safe);
    }
    return res;
}

static bool parse_hex_color(const char *s, double *r, double *g, double *b) {
    while (*s && isspace((unsigned char)*s)) s++;
    if (*s == '#') s++;
    if (strlen(s) < 6) return false;
    unsigned int rv = 0, gv = 0, bv = 0;
    if (sscanf(s, "%2x%2x%2x", &rv, &gv, &bv) != 3) return false;
    for (int i = 0; i < 6; i++) if (!isxdigit((unsigned char)s[i])) return false;
    const char *tail = s + 6;
    while (*tail) { if (!isspace((unsigned char)*tail)) return false; tail++; }
    *r = rv / 255.0; *g = gv / 255.0; *b = bv / 255.0;
    return true;
}

void pin_create_from_text(const char *text) {
    if (!text || !*text) return;
    double cr = 0, cg = 0, cb = 0;
    if (parse_hex_color(text, &cr, &cg, &cb)) {
        cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 220, 120);
        cairo_t *c = cairo_create(s);
        cairo_set_source_rgb(c, cr, cg, cb); cairo_paint(c);
        double lum = 0.299 * cr + 0.587 * cg + 0.114 * cb;
        cairo_set_source_rgb(c, lum > 0.55 ? 0.08 : 0.98, lum > 0.55 ? 0.08 : 0.98, lum > 0.55 ? 0.10 : 0.99);
        cairo_select_font_face(c, "Noto Sans Mono CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(c, 22);
        cairo_text_extents_t te; cairo_text_extents(c, text, &te);
        cairo_move_to(c, 110 - (te.width * 0.5 + te.x_bearing), 60 - (te.height * 0.5 + te.y_bearing));
        cairo_show_text(c, text); cairo_destroy(c);
        create_pin_internal(s, 180, 160, NULL, false);
        cairo_surface_destroy(s);
        return;
    }

    char *markup = pin_markdown_to_pango_markup(text);
    cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
    cairo_t *tc = cairo_create(tmp);
    PangoLayout *lo = pango_cairo_create_layout(tc);
    PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 13");
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_width(lo, 620 * PANGO_SCALE);
    pango_layout_set_wrap(lo, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_markup(lo, markup ? markup : text, -1);
    int tw = 0, th = 0; pango_layout_get_pixel_size(lo, &tw, &th);
    g_object_unref(lo); cairo_destroy(tc); cairo_surface_destroy(tmp);

    int cw = tw + 36; if (cw < 160) cw = 160; if (cw > 660) cw = 660;
    int ch = th + 32; if (ch < 64) ch = 64; if (ch > 820) ch = 820;

    cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_RGB24, cw, ch);
    cairo_t *c = cairo_create(s);
    cairo_set_source_rgb(c, 0.99, 0.985, 0.94); cairo_paint(c);
    cairo_set_source_rgb(c, 0.14, 0.16, 0.20);
    PangoLayout *l2 = pango_cairo_create_layout(c);
    pango_layout_set_font_description(l2, fd);
    pango_layout_set_width(l2, (cw - 36) * PANGO_SCALE);
    pango_layout_set_wrap(l2, PANGO_WRAP_WORD_CHAR);
    pango_layout_set_markup(l2, markup ? markup : text, -1);
    cairo_move_to(c, 18, 16); pango_cairo_show_layout(c, l2);
    g_object_unref(l2); pango_font_description_free(fd); cairo_destroy(c);
    free(markup);

    create_pin_internal(s, 180, 160, NULL, true);
    cairo_surface_destroy(s);
}

void pin_create_from_clipboard(void) {
    cairo_surface_t *img = clipboard_read_image();
    if (img) { pin_create_from_surface(img, 160, 140, NULL); cairo_surface_destroy(img); return; }
    char *txt = clipboard_read_text();
    if (txt) { pin_create_from_text(txt); free(txt); return; }
    sholuna_notify("Sholuna 贴图", "剪贴板为空（无图像或文字）");
}
