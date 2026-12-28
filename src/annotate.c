#include "sholuna.h"

#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

void annot_init(AnnotList *list) {
    memset(list, 0, sizeof(*list));
    list->next_number = 1;
}

void annot_item_free(Annotation *a) {
    free(a->pts); a->pts = NULL; a->pt_count = 0; a->pt_cap = 0;
    free(a->text); a->text = NULL;
}

void annot_clear(AnnotList *list) {
    for (int i = 0; i < list->count; i++) annot_item_free(&list->items[i]);
    for (int i = 0; i < list->redo_count; i++) annot_item_free(&list->redo_items[i]);
    list->count = 0;
    list->redo_count = 0;
    list->next_number = 1;
}

static Annotation annot_item_clone(const Annotation *src) {
    Annotation dst = *src;
    dst.pts = NULL;
    dst.pt_cap = 0;
    dst.text = NULL;
    if (src->pt_count > 0 && src->pts) {
        dst.pts = malloc((size_t)src->pt_count * sizeof(Pt));
        if (dst.pts) {
            memcpy(dst.pts, src->pts, (size_t)src->pt_count * sizeof(Pt));
            dst.pt_cap = src->pt_count;
        } else {
            dst.pt_count = 0;
        }
    }
    if (src->text) dst.text = strdup(src->text);
    return dst;
}

void annot_item_add_pt(Annotation *a, double x, double y) {
    if (a->pt_count >= a->pt_cap) {
        int ncap = a->pt_cap ? a->pt_cap * 2 : 32;
        Pt *np = realloc(a->pts, (size_t)ncap * sizeof(Pt));
        if (!np) return;
        a->pts = np;
        a->pt_cap = ncap;
    }
    a->pts[a->pt_count].x = x;
    a->pts[a->pt_count].y = y;
    a->pt_count++;
}

bool annot_push(AnnotList *list, const Annotation *a) {
    if (list->count >= MAX_ANNOTATIONS) return false;
    for (int i = 0; i < list->redo_count; i++) annot_item_free(&list->redo_items[i]);
    list->redo_count = 0;
    list->items[list->count] = annot_item_clone(a);
    if (a->type == TOOL_NUMBER) {
        if (a->number <= 0) list->items[list->count].number = list->next_number;
        list->next_number = list->items[list->count].number + 1;
    }
    list->count++;
    return true;
}

bool annot_undo(AnnotList *list) {
    if (list->count <= 0) return false;
    Annotation a = list->items[--list->count];
    if (a.type == TOOL_NUMBER && a.number > 0) list->next_number = a.number;
    if (list->redo_count < MAX_ANNOTATIONS) list->redo_items[list->redo_count++] = a;
    else annot_item_free(&a);
    return true;
}

bool annot_redo(AnnotList *list) {
    if (list->redo_count <= 0 || list->count >= MAX_ANNOTATIONS) return false;
    Annotation a = list->redo_items[--list->redo_count];
    if (a.type == TOOL_NUMBER && a.number >= list->next_number) list->next_number = a.number + 1;
    list->items[list->count++] = a;
    return true;
}

static double dist_point_seg(double px, double py, double x1, double y1, double x2, double y2) {
    double dx = x2 - x1, dy = y2 - y1;
    double len2 = dx * dx + dy * dy;
    if (len2 < 1e-6) return hypot(px - x1, py - y1);
    double t = ((px - x1) * dx + (py - y1) * dy) / len2;
    if (t < 0.0) t = 0.0;
    if (t > 1.0) t = 1.0;
    return hypot(px - (x1 + t * dx), py - (y1 + t * dy));
}

static void build_text_font_desc(const Annotation *a, char *out, size_t sz) {
    int fs = a->font_size > 0 ? a->font_size : 18;
    const char *fam = (a->font_family[0]) ? a->font_family : "Noto Sans CJK SC";
    bool bold = (a->style_flags & ANNOT_STYLE_BOLD) != 0;
    bool italic = (a->style_flags & ANNOT_STYLE_ITALIC) != 0;
    /* Backward compatibility: default zero flags render bold like earlier versions */
    if (a->style_flags == 0 && !a->font_family[0]) bold = true;
    snprintf(out, sz, "%s %s%s%d", fam,
             bold ? "Bold " : "",
             italic ? "Italic " : "",
             fs);
}

static void measure_text_extents(const Annotation *a, double *out_w, double *out_h) {
    double w = 48.0, h = 24.0;
    if (a && a->text && *a->text) {
        cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
        cairo_t *tcr = cairo_create(tmp);
        PangoLayout *layout = pango_cairo_create_layout(tcr);
        char fdesc_str[96];
        build_text_font_desc(a, fdesc_str, sizeof(fdesc_str));
        PangoFontDescription *fd = pango_font_description_from_string(fdesc_str);
        pango_layout_set_font_description(layout, fd);
        pango_layout_set_text(layout, a->text, -1);
        int pw = 0, ph = 0;
        pango_layout_get_pixel_size(layout, &pw, &ph);
        w = fmax(24.0, (double)pw);
        h = fmax(20.0, (double)ph);
        pango_font_description_free(fd);
        g_object_unref(layout);
        cairo_destroy(tcr);
        cairo_surface_destroy(tmp);
    }
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
}

void annot_get_bounds(const Annotation *a, double *x1, double *y1, double *x2, double *y2) {
    if (!a) {
        if (x1) *x1 = 0;
        if (y1) *y1 = 0;
        if (x2) *x2 = 0;
        if (y2) *y2 = 0;
        return;
    }
    double th = a->thickness > 0.5 ? a->thickness : 3.0;
    double bx1 = fmin(a->x1, a->x2), by1 = fmin(a->y1, a->y2);
    double bx2 = fmax(a->x1, a->x2), by2 = fmax(a->y1, a->y2);

    switch (a->type) {
        case TOOL_TEXT: {
            double tw = 0.0, th_px = 0.0;
            measure_text_extents(a, &tw, &th_px);
            bx1 = a->x1; by1 = a->y1;
            bx2 = a->x1 + tw; by2 = a->y1 + th_px;
            break;
        }
        case TOOL_PEN:
        case TOOL_HIGHLIGHTER:
        case TOOL_POLYLINE:
            if (a->type == TOOL_HIGHLIGHTER && (a->style_flags & ANNOT_STYLE_RECT_HL)) break;
            if (a->pt_count > 0 && a->pts) {
                double pad = (a->type == TOOL_HIGHLIGHTER) ? (6.0 + th * 1.25) : (th * 0.5 + 2.0);
                bx1 = bx2 = a->pts[0].x;
                by1 = by2 = a->pts[0].y;
                for (int i = 1; i < a->pt_count; i++) {
                    if (a->pts[i].x < bx1) bx1 = a->pts[i].x;
                    if (a->pts[i].x > bx2) bx2 = a->pts[i].x;
                    if (a->pts[i].y < by1) by1 = a->pts[i].y;
                    if (a->pts[i].y > by2) by2 = a->pts[i].y;
                }
                bx1 -= pad; by1 -= pad; bx2 += pad; by2 += pad;
            }
            break;
        case TOOL_CURVE_ARROW: {
            double pad = th + 8.0;
            bx1 = fmin(a->x1, fmin(a->x2, a->ctrl_x)) - pad;
            by1 = fmin(a->y1, fmin(a->y2, a->ctrl_y)) - pad;
            bx2 = fmax(a->x1, fmax(a->x2, a->ctrl_x)) + pad;
            by2 = fmax(a->y1, fmax(a->y2, a->ctrl_y)) + pad;
            break;
        }
        case TOOL_MOSAIC:
        case TOOL_BLUR:
            if (a->pt_count > 1 && a->pts) {
                double half = (a->type == TOOL_BLUR) ? (10.0 + th * 3.0) : (8.0 + th * 2.5);
                bx1 = bx2 = a->pts[0].x;
                by1 = by2 = a->pts[0].y;
                for (int i = 1; i < a->pt_count; i++) {
                    if (a->pts[i].x < bx1) bx1 = a->pts[i].x;
                    if (a->pts[i].x > bx2) bx2 = a->pts[i].x;
                    if (a->pts[i].y < by1) by1 = a->pts[i].y;
                    if (a->pts[i].y > by2) by2 = a->pts[i].y;
                }
                bx1 -= half; by1 -= half; bx2 += half; by2 += half;
            }
            break;
        case TOOL_NUMBER: {
            double rad = 11.0 + th * 1.2;
            bx1 = a->x1 - rad; by1 = a->y1 - rad;
            bx2 = a->x1 + rad; by2 = a->y1 + rad;
            break;
        }
        case TOOL_MAGNIFIER: {
            double rad = fmax(34.0, th * 10.0 + 28.0);
            bx1 = fmin(a->target_x - 6.0, a->x2 - rad);
            by1 = fmin(a->target_y - 6.0, a->y2 - rad);
            bx2 = fmax(a->target_x + 6.0, a->x2 + rad);
            by2 = fmax(a->target_y + 6.0, a->y2 + rad);
            break;
        }
        default:
            break;
    }

    if (x1) *x1 = bx1;
    if (y1) *y1 = by1;
    if (x2) *x2 = bx2;
    if (y2) *y2 = by2;
}

static bool annot_hit(const Annotation *a, double x, double y, double radius) {
    double minx = fmin(a->x1, a->x2), maxx = fmax(a->x1, a->x2);
    double miny = fmin(a->y1, a->y2), maxy = fmax(a->y1, a->y2);
    double pad = fmax(radius, a->thickness + 6.0);

    switch (a->type) {
        case TOOL_RECT:
        case TOOL_ELLIPSE:
        case TOOL_MOSAIC:
        case TOOL_BLUR:
        case TOOL_SPOTLIGHT:
            if (a->pt_count > 1 && (a->type == TOOL_MOSAIC || a->type == TOOL_BLUR)) {
                for (int i = 1; i < a->pt_count; i++) {
                    if (dist_point_seg(x, y, a->pts[i - 1].x, a->pts[i - 1].y,
                                       a->pts[i].x, a->pts[i].y) <= pad + a->thickness * 2.0) return true;
                }
                return false;
            }
            if (a->filled || a->type == TOOL_MOSAIC || a->type == TOOL_BLUR || a->type == TOOL_SPOTLIGHT) {
                return (x >= minx - pad && x <= maxx + pad && y >= miny - pad && y <= maxy + pad);
            }
            return (dist_point_seg(x, y, minx, miny, maxx, miny) <= pad ||
                    dist_point_seg(x, y, maxx, miny, maxx, maxy) <= pad ||
                    dist_point_seg(x, y, maxx, maxy, minx, maxy) <= pad ||
                    dist_point_seg(x, y, minx, maxy, minx, miny) <= pad);
        case TOOL_MAGNIFIER: {
            double rad = fmax(34.0, a->thickness * 10.0 + 28.0);
            return hypot(x - a->x2, y - a->y2) <= rad + pad ||
                   hypot(x - a->target_x, y - a->target_y) <= 18.0;
        }
        case TOOL_LINE:
        case TOOL_ARROW:
            return dist_point_seg(x, y, a->x1, a->y1, a->x2, a->y2) <= pad + 4.0;
        case TOOL_CURVE_ARROW: {
            double px = a->x1, py = a->y1;
            for (int s = 1; s <= 12; s++) {
                double t = (double)s / 12.0, u = 1.0 - t;
                double nx = u * u * a->x1 + 2.0 * u * t * a->ctrl_x + t * t * a->x2;
                double ny = u * u * a->y1 + 2.0 * u * t * a->ctrl_y + t * t * a->y2;
                if (dist_point_seg(x, y, px, py, nx, ny) <= pad + 4.0) return true;
                px = nx; py = ny;
            }
            return false;
        }
        case TOOL_POLYLINE:
        case TOOL_PEN:
        case TOOL_HIGHLIGHTER:
            if (a->type == TOOL_HIGHLIGHTER && (a->style_flags & ANNOT_STYLE_RECT_HL)) {
                return (x >= minx - pad && x <= maxx + pad && y >= miny - pad && y <= maxy + pad);
            }
            for (int i = 1; i < a->pt_count; i++) {
                if (dist_point_seg(x, y, a->pts[i - 1].x, a->pts[i - 1].y,
                                   a->pts[i].x, a->pts[i].y) <= pad + (a->type == TOOL_HIGHLIGHTER ? 10.0 : 0.0)) return true;
            }
            return (a->pt_count == 1 && hypot(x - a->pts[0].x, y - a->pts[0].y) <= pad);
        case TOOL_NUMBER:
            return hypot(x - a->x1, y - a->y1) <= fmax(16.0, a->thickness * 3.0) + pad;
        case TOOL_TEXT: {
            double tx1, ty1, tx2, ty2;
            annot_get_bounds(a, &tx1, &ty1, &tx2, &ty2);
            return (x >= tx1 - pad && x <= tx2 + pad &&
                    y >= ty1 - pad && y <= ty2 + pad);
        }
        default:
            return false;
    }
}

int annot_hit_index(const AnnotList *list, double x, double y, double radius) {
    for (int i = list->count - 1; i >= 0; i--) {
        if (annot_hit(&list->items[i], x, y, radius)) return i;
    }
    return -1;
}

int annot_hit_handle(const Annotation *a, double x, double y, double radius) {
    if (!a) return -1;
    double r = fmax(8.0, radius);
    switch (a->type) {
        case TOOL_LINE:
        case TOOL_ARROW:
            if (hypot(x - a->x1, y - a->y1) <= r) return 0;
            if (hypot(x - a->x2, y - a->y2) <= r) return 1;
            return -1;
        case TOOL_CURVE_ARROW:
            if (hypot(x - a->x1, y - a->y1) <= r) return 0;
            if (hypot(x - a->x2, y - a->y2) <= r) return 1;
            if (hypot(x - a->ctrl_x, y - a->ctrl_y) <= r + 2.0) return 2;
            return -1;
        case TOOL_MAGNIFIER:
            if (hypot(x - a->target_x, y - a->target_y) <= r + 2.0) return 0;
            if (hypot(x - a->x2, y - a->y2) <= r + 4.0) return 1;
            return -1;
        case TOOL_MOSAIC:
        case TOOL_BLUR:
            if (a->pt_count > 1) return -1;
            /* fallthrough */
        case TOOL_RECT:
        case TOOL_ELLIPSE:
        case TOOL_SPOTLIGHT: {
            double minx = fmin(a->x1, a->x2), maxx = fmax(a->x1, a->x2);
            double miny = fmin(a->y1, a->y2), maxy = fmax(a->y1, a->y2);
            if (hypot(x - minx, y - miny) <= r) return 0;
            if (hypot(x - maxx, y - miny) <= r) return 1;
            if (hypot(x - maxx, y - maxy) <= r) return 2;
            if (hypot(x - minx, y - maxy) <= r) return 3;
            return -1;
        }
        default:
            return -1;
    }
}

void annot_move_handle(Annotation *a, int handle, double x, double y) {
    if (!a || handle < 0) return;
    switch (a->type) {
        case TOOL_LINE:
        case TOOL_ARROW:
            if (handle == 0) { a->x1 = x; a->y1 = y; }
            else if (handle == 1) { a->x2 = x; a->y2 = y; }
            break;
        case TOOL_CURVE_ARROW:
            if (handle == 0) { a->x1 = x; a->y1 = y; }
            else if (handle == 1) { a->x2 = x; a->y2 = y; }
            else if (handle == 2) { a->ctrl_x = x; a->ctrl_y = y; }
            break;
        case TOOL_MAGNIFIER:
            if (handle == 0) { a->target_x = x; a->target_y = y; }
            else if (handle == 1) { a->x2 = x; a->y2 = y; }
            break;
        case TOOL_MOSAIC:
        case TOOL_BLUR:
            if (a->pt_count > 1) break;
            /* fallthrough */
        case TOOL_RECT:
        case TOOL_ELLIPSE:
        case TOOL_SPOTLIGHT: {
            double minx = fmin(a->x1, a->x2), maxx = fmax(a->x1, a->x2);
            double miny = fmin(a->y1, a->y2), maxy = fmax(a->y1, a->y2);
            if (handle == 0) { a->x1 = x; a->y1 = y; a->x2 = maxx; a->y2 = maxy; }
            else if (handle == 1) { a->x1 = minx; a->y1 = y; a->x2 = x; a->y2 = maxy; }
            else if (handle == 2) { a->x1 = minx; a->y1 = miny; a->x2 = x; a->y2 = y; }
            else if (handle == 3) { a->x1 = x; a->y1 = miny; a->x2 = maxx; a->y2 = y; }
            break;
        }
        default:
            break;
    }
}

void annot_render_selection(cairo_t *cr, const Annotation *a, double ox, double oy) {
    if (!a) return;
    cairo_save(cr);
    double bx1, by1, bx2, by2;
    annot_get_bounds(a, &bx1, &by1, &bx2, &by2);
    double pad = 4.0;
    double rx = bx1 - ox - pad, ry = by1 - oy - pad;
    double rw = (bx2 - bx1) + pad * 2.0, rh = (by2 - by1) + pad * 2.0;

    static const double dash[2] = {5.0, 3.5};
    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.92);
    cairo_set_line_width(cr, 1.4);
    cairo_set_dash(cr, dash, 2, 0.0);
    cairo_rectangle(cr, rx, ry, rw, rh);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0.0);

    Pt handles[4];
    int nh = 0;
    switch (a->type) {
        case TOOL_LINE:
        case TOOL_ARROW:
            handles[0] = (Pt){a->x1 - ox, a->y1 - oy};
            handles[1] = (Pt){a->x2 - ox, a->y2 - oy};
            nh = 2;
            break;
        case TOOL_CURVE_ARROW:
            handles[0] = (Pt){a->x1 - ox, a->y1 - oy};
            handles[1] = (Pt){a->x2 - ox, a->y2 - oy};
            handles[2] = (Pt){a->ctrl_x - ox, a->ctrl_y - oy};
            nh = 3;
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.45);
            cairo_set_line_width(cr, 1.0);
            cairo_move_to(cr, handles[0].x, handles[0].y);
            cairo_line_to(cr, handles[2].x, handles[2].y);
            cairo_line_to(cr, handles[1].x, handles[1].y);
            cairo_stroke(cr);
            break;
        case TOOL_MAGNIFIER:
            handles[0] = (Pt){a->target_x - ox, a->target_y - oy};
            handles[1] = (Pt){a->x2 - ox, a->y2 - oy};
            nh = 2;
            break;
        case TOOL_MOSAIC:
        case TOOL_BLUR:
            if (a->pt_count > 1) break;
            /* fallthrough */
        case TOOL_RECT:
        case TOOL_ELLIPSE:
        case TOOL_SPOTLIGHT: {
            double minx = fmin(a->x1, a->x2) - ox, maxx = fmax(a->x1, a->x2) - ox;
            double miny = fmin(a->y1, a->y2) - oy, maxy = fmax(a->y1, a->y2) - oy;
            handles[0] = (Pt){minx, miny};
            handles[1] = (Pt){maxx, miny};
            handles[2] = (Pt){maxx, maxy};
            handles[3] = (Pt){minx, maxy};
            nh = 4;
            break;
        }
        default:
            break;
    }

    for (int i = 0; i < nh; i++) {
        cairo_arc(cr, handles[i].x, handles[i].y, 4.5, 0, 2.0 * M_PI);
        cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 1.0);
        cairo_set_line_width(cr, 1.6);
        cairo_stroke(cr);
    }
    cairo_restore(cr);
}

bool annot_delete_at(AnnotList *list, int idx) {
    if (!list || idx < 0 || idx >= list->count) return false;
    Annotation a = list->items[idx];
    memmove(&list->items[idx], &list->items[idx + 1],
            (size_t)(list->count - idx - 1) * sizeof(Annotation));
    list->count--;
    if (list->redo_count < MAX_ANNOTATIONS) list->redo_items[list->redo_count++] = a;
    else annot_item_free(&a);
    return true;
}

void annot_translate(Annotation *a, double dx, double dy) {
    if (!a) return;
    a->x1 += dx; a->y1 += dy;
    a->x2 += dx; a->y2 += dy;
    a->ctrl_x += dx; a->ctrl_y += dy;
    a->target_x += dx; a->target_y += dy;
    for (int i = 0; i < a->pt_count; i++) {
        a->pts[i].x += dx;
        a->pts[i].y += dy;
    }
}

/* True partial eraser: splits freehand Pen/Highlighter strokes at erased points! */
bool annot_erase_at(AnnotList *list, double x, double y, double radius) {
    if (!list) return false;
    int idx = annot_hit_index(list, x, y, radius);
    if (idx < 0) return false;
    Annotation *a = &list->items[idx];
    bool is_freehand = (a->type == TOOL_PEN ||
                        (a->type == TOOL_HIGHLIGHTER && !(a->style_flags & ANNOT_STYLE_RECT_HL)));
    if (is_freehand && a->pt_count >= 4) {
        double er = fmax(radius, a->thickness * 1.5 + 8.0);
        Annotation orig = annot_item_clone(a);
        annot_delete_at(list, idx);

        int i = 0, added = 0;
        while (i < orig.pt_count) {
            while (i < orig.pt_count && hypot(orig.pts[i].x - x, orig.pts[i].y - y) <= er) i++;
            int start = i;
            while (i < orig.pt_count && hypot(orig.pts[i].x - x, orig.pts[i].y - y) > er) i++;
            int len = i - start;
            if (len >= 2 && list->count < MAX_ANNOTATIONS) {
                Annotation seg = orig;
                seg.pts = NULL; seg.pt_count = 0; seg.pt_cap = 0; seg.text = NULL;
                for (int k = start; k < i; k++) annot_item_add_pt(&seg, orig.pts[k].x, orig.pts[k].y);
                /* Insert directly without wiping redo history of the original deleted stroke */
                memmove(&list->items[idx + added + 1], &list->items[idx + added],
                        (size_t)(list->count - (idx + added)) * sizeof(Annotation));
                list->items[idx + added] = seg;
                list->count++;
                added++;
            }
        }
        annot_item_free(&orig);
        return true;
    }
    return annot_delete_at(list, idx);
}

/* Build ONE block-averaged mosaic tile directly in a Cairo RGB24 buffer. */
static cairo_surface_t *build_mosaic_tile(cairo_surface_t *base, int x0, int y0, int w, int h,
                                          int block) {
    if (!base || w <= 0 || h <= 0) return NULL;
    if (block < 4) block = 8;
    cairo_surface_flush(base);
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    const uint8_t *data = cairo_image_surface_get_data(base);
    int stride = cairo_image_surface_get_stride(base);

    int x1 = x0 + w > bw ? bw : x0 + w;
    int y1 = y0 + h > bh ? bh : y0 + h;
    if (x1 <= x0 || y1 <= y0) return NULL;
    int tw = x1 - x0, th = y1 - y0;

    cairo_surface_t *tile = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
    if (cairo_surface_status(tile) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(tile);
        return NULL;
    }
    cairo_surface_flush(tile);
    uint8_t *tdata = cairo_image_surface_get_data(tile);
    int tstride = cairo_image_surface_get_stride(tile);

    for (int by = y0; by < y1; by += block) {
        int cell_h = (by + block > y1) ? (y1 - by) : block;
        for (int bx = x0; bx < x1; bx += block) {
            int cell_w = (bx + block > x1) ? (x1 - bx) : block;
            uint32_t sum_r = 0, sum_g = 0, sum_b = 0, cnt = 0;
            for (int sy = by; sy < by + cell_h; sy++) {
                const uint32_t *row = (const uint32_t *)(data + (size_t)sy * (size_t)stride);
                for (int sx = bx; sx < bx + cell_w; sx++) {
                    uint32_t px = row[sx];
                    sum_r += (px >> 16) & 0xFF;
                    sum_g += (px >> 8) & 0xFF;
                    sum_b += px & 0xFF;
                    cnt++;
                }
            }
            if (!cnt) continue;
            uint32_t px = 0xFF000000U | ((sum_r / cnt) << 16) | ((sum_g / cnt) << 8) | (sum_b / cnt);
            for (int sy = by; sy < by + cell_h; sy++) {
                uint32_t *trow = (uint32_t *)(tdata + (size_t)(sy - y0) * (size_t)tstride);
                uint32_t *dstp = trow + (bx - x0);
                for (int sx = 0; sx < cell_w; sx++) dstp[sx] = px;
            }
        }
    }
    cairo_surface_mark_dirty(tile);
    return tile;
}

static void render_mosaic_rect(cairo_t *cr, cairo_surface_t *base, int rx, int ry, int rw, int rh,
                               int block, double ox, double oy) {
    if (!base || rw <= 0 || rh <= 0) return;
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    int x0 = rx < 0 ? 0 : rx, y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > bw ? bw : rx + rw;
    int y1 = ry + rh > bh ? bh : ry + rh;
    if (x1 <= x0 || y1 <= y0) return;
    cairo_surface_t *tile = build_mosaic_tile(base, x0, y0, x1 - x0, y1 - y0, block);
    if (!tile) return;
    cairo_set_source_surface(cr, tile, x0 - ox, y0 - oy);
    cairo_rectangle(cr, x0 - ox, y0 - oy, x1 - x0, y1 - y0);
    cairo_fill(cr);
    cairo_surface_destroy(tile);
}

/* Row-major AVX2 box blur (Q16 reciprocal, zero per-pixel division). */
static void box_blur_pass_h(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    simd_box_blur_h_rgb(src, dst, w, h, rad);
}

static void box_blur_pass_v(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    simd_box_blur_v_rgb(src, dst, w, h, rad);
}

/* Build ONE AVX2 box-blurred tile directly in a Cairo RGB24 buffer. */
static cairo_surface_t *build_blur_tile(cairo_surface_t *base, int x0, int y0, int w, int h,
                                        int radius) {
    if (!base || w <= 0 || h <= 0) return NULL;
    if (radius < 2) radius = 6;
    if (radius > 20) radius = 20;
    cairo_surface_flush(base);
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    int x1 = x0 + w > bw ? bw : x0 + w;
    int y1 = y0 + h > bh ? bh : y0 + h;
    if (x1 <= x0 || y1 <= y0) return NULL;
    int tw = x1 - x0, th = y1 - y0;

    size_t sz = (size_t)tw * (size_t)th * 3u;
    uint8_t *buf_a = malloc(sz), *buf_b = malloc(sz);
    if (!buf_a || !buf_b) { free(buf_a); free(buf_b); return NULL; }

    const uint8_t *sdata = cairo_image_surface_get_data(base);
    int sstride = cairo_image_surface_get_stride(base);
    for (int y = 0; y < th; y++) {
        const uint32_t *srow = (const uint32_t *)(sdata + (size_t)(y0 + y) * (size_t)sstride);
        simd_bgra_to_rgb24(srow + x0, buf_a + (size_t)y * (size_t)tw * 3u, tw);
    }
    for (int p = 0; p < 3; p++) {
        box_blur_pass_h(buf_a, buf_b, tw, th, radius);
        box_blur_pass_v(buf_b, buf_a, tw, th, radius);
    }

    cairo_surface_t *tile = cairo_image_surface_create(CAIRO_FORMAT_RGB24, tw, th);
    if (cairo_surface_status(tile) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(tile);
        free(buf_a); free(buf_b);
        return NULL;
    }
    cairo_surface_flush(tile);
    uint8_t *tdata = cairo_image_surface_get_data(tile);
    int tstride = cairo_image_surface_get_stride(tile);
    for (int y = 0; y < th; y++) {
        const uint8_t *srow = buf_a + (size_t)y * (size_t)tw * 3u;
        uint32_t *trow = (uint32_t *)(tdata + (size_t)y * (size_t)tstride);
        for (int x = 0; x < tw; x++) {
            trow[x] = 0xFF000000U | ((uint32_t)srow[x * 3] << 16) |
                      ((uint32_t)srow[x * 3 + 1] << 8) | srow[x * 3 + 2];
        }
    }
    cairo_surface_mark_dirty(tile);
    free(buf_a); free(buf_b);
    return tile;
}

static void render_blur_rect(cairo_t *cr, cairo_surface_t *base, int rx, int ry, int rw, int rh,
                             int radius, double ox, double oy) {
    if (!base || rw <= 0 || rh <= 0) return;
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    int x0 = rx < 0 ? 0 : rx, y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > bw ? bw : rx + rw;
    int y1 = ry + rh > bh ? bh : ry + rh;
    if (x1 <= x0 || y1 <= y0) return;
    cairo_surface_t *tile = build_blur_tile(base, x0, y0, x1 - x0, y1 - y0, radius);
    if (!tile) return;
    cairo_set_source_surface(cr, tile, x0 - ox, y0 - oy);
    cairo_rectangle(cr, x0 - ox, y0 - oy, x1 - x0, y1 - y0);
    cairo_fill(cr);
    cairo_surface_destroy(tile);
}

static void stroke_smooth_pts(cairo_t *cr, const Pt *pts, int n, double ox, double oy);

/* One tile + one round-capped alpha mask per whole brush stroke (100x-500x faster). */
static void render_brush_tile(cairo_t *cr, cairo_surface_t *base, const Pt *pts, int n,
                              int half, bool is_blur, int param, double ox, double oy) {
    if (!base || !pts || n <= 0 || half <= 0) return;
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    double minx = pts[0].x, maxx = pts[0].x, miny = pts[0].y, maxy = pts[0].y;
    for (int i = 1; i < n; i++) {
        if (pts[i].x < minx) minx = pts[i].x;
        if (pts[i].x > maxx) maxx = pts[i].x;
        if (pts[i].y < miny) miny = pts[i].y;
        if (pts[i].y > maxy) maxy = pts[i].y;
    }
    int x0 = (int)floor(minx) - half - 2, y0 = (int)floor(miny) - half - 2;
    int x1 = (int)ceil(maxx) + half + 2, y1 = (int)ceil(maxy) + half + 2;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > bw) x1 = bw;
    if (y1 > bh) y1 = bh;
    if (x1 <= x0 || y1 <= y0) return;

    cairo_surface_t *tile = is_blur
        ? build_blur_tile(base, x0, y0, x1 - x0, y1 - y0, param)
        : build_mosaic_tile(base, x0, y0, x1 - x0, y1 - y0, param);
    if (!tile) return;

    cairo_push_group_with_content(cr, CAIRO_CONTENT_ALPHA);
    cairo_set_source_rgba(cr, 1, 1, 1, 1);
    cairo_set_line_width(cr, (double)half * 2.0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    stroke_smooth_pts(cr, pts, n, ox, oy);
    cairo_pattern_t *mask = cairo_pop_group(cr);

    cairo_set_source_surface(cr, tile, x0 - ox, y0 - oy);
    cairo_mask(cr, mask);
    cairo_pattern_destroy(mask);
    cairo_surface_destroy(tile);
}

static void add_spotlight_shape(cairo_t *cr, const Annotation *a, double ox, double oy) {
    double rx = fmin(a->x1, a->x2) - ox, ry = fmin(a->y1, a->y2) - oy;
    double rw = fabs(a->x2 - a->x1), rh = fabs(a->y2 - a->y1);
    if (rw < 2.0 || rh < 2.0) return;
    if (a->filled) {
        cairo_save(cr);
        cairo_translate(cr, rx + rw * 0.5, ry + rh * 0.5);
        cairo_scale(cr, rw * 0.5, rh * 0.5);
        cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI);
        cairo_restore(cr);
    } else {
        cairo_rectangle(cr, rx, ry, rw, rh);
    }
}

static void add_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    double rr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI * 0.5, 0);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI * 0.5);
    cairo_arc(cr, x + rr, y + h - rr, rr, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

static void stroke_smooth_pts(cairo_t *cr, const Pt *pts, int n, double ox, double oy) {
    if (n <= 0 || !pts) return;
    double x0 = pts[0].x - ox, y0 = pts[0].y - oy;
    cairo_move_to(cr, x0, y0);
    if (n == 1) {
        cairo_line_to(cr, x0 + 0.2, y0);
    } else if (n == 2) {
        cairo_line_to(cr, pts[1].x - ox, pts[1].y - oy);
    } else {
        double prev_x = x0, prev_y = y0;
        for (int i = 1; i < n - 1; i++) {
            double q1x = pts[i].x - ox, q1y = pts[i].y - oy;
            double q2x = 0.5 * (pts[i].x + pts[i + 1].x) - ox;
            double q2y = 0.5 * (pts[i].y + pts[i + 1].y) - oy;
            /* Exact quadratic (prev, Q1, Q2) -> cubic Bézier */
            double c1x = prev_x + (2.0 / 3.0) * (q1x - prev_x);
            double c1y = prev_y + (2.0 / 3.0) * (q1y - prev_y);
            double c2x = q2x + (2.0 / 3.0) * (q1x - q2x);
            double c2y = q2y + (2.0 / 3.0) * (q1y - q2y);
            cairo_curve_to(cr, c1x, c1y, c2x, c2y, q2x, q2y);
            prev_x = q2x; prev_y = q2y;
        }
        double ex = pts[n - 1].x - ox, ey = pts[n - 1].y - oy;
        cairo_line_to(cr, ex, ey);
    }
    cairo_stroke(cr);
}

static void apply_dash_if(cairo_t *cr, const Annotation *a, double th) {
    if (a->style_flags & ANNOT_STYLE_DASHED) {
        double dash[2] = { fmax(6.0, th * 2.8), fmax(4.0, th * 1.8) };
        cairo_set_dash(cr, dash, 2, 0.0);
    } else {
        cairo_set_dash(cr, NULL, 0, 0.0);
    }
}

static void draw_arrowhead(cairo_t *cr, double tip_x, double tip_y, double dir_x, double dir_y, double th) {
    double px = -dir_y, py = dir_x;
    double hl = 10.0 + th * 3.2;
    double hw = 5.0 + th * 1.8;
    double bx = tip_x - dir_x * hl, by = tip_y - dir_y * hl;
    cairo_move_to(cr, tip_x, tip_y);
    cairo_line_to(cr, bx + px * hw, by + py * hw);
    cairo_line_to(cr, bx - px * hw, by - py * hw);
    cairo_close_path(cr);
    cairo_fill(cr);
}

void annot_render_item(cairo_t *cr, cairo_surface_t *base_surf, const Annotation *a,
                       double ox, double oy) {
    cairo_save(cr);
    double x1 = a->x1 - ox, y1 = a->y1 - oy;
    double x2 = a->x2 - ox, y2 = a->y2 - oy;
    double th = a->thickness > 0.5 ? a->thickness : 3.0;
    int strength = (a->strength >= 1 && a->strength <= 5) ? a->strength : 3;

    switch (a->type) {
        case TOOL_RECT: {
            double rx = fmin(x1, x2), ry = fmin(y1, y2);
            double rw = fabs(x2 - x1), rh = fabs(y2 - y1);
            if (rw < 1.0 && rh < 1.0) break;
            double cr_rad = (rw >= 12.0 && rh >= 12.0) ? 2.5 : 0.0;
            apply_dash_if(cr, a, th);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.22);
            cairo_set_line_width(cr, th + 1.0);
            if (cr_rad > 0.0) add_round_rect(cr, rx + 1.0, ry + 1.5, rw, rh, cr_rad);
            else cairo_rectangle(cr, rx + 1.0, ry + 1.5, rw, rh);
            cairo_stroke(cr);

            if (cr_rad > 0.0) add_round_rect(cr, rx, ry, rw, rh, cr_rad);
            else cairo_rectangle(cr, rx, ry, rw, rh);
            if (a->filled) {
                cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 0.24);
                cairo_fill_preserve(cr);
            }
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_stroke(cr);
            break;
        }
        case TOOL_ELLIPSE: {
            double cx = (x1 + x2) * 0.5, cy = (y1 + y2) * 0.5;
            double rx = fabs(x2 - x1) * 0.5, ry = fabs(y2 - y1) * 0.5;
            if (rx < 1.0 || ry < 1.0) break;
            apply_dash_if(cr, a, th);
            cairo_save(cr);
            cairo_translate(cr, cx + 1.0, cy + 1.5);
            cairo_scale(cr, rx, ry);
            cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI);
            cairo_restore(cr);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.22);
            cairo_set_line_width(cr, th + 1.0);
            cairo_stroke(cr);

            cairo_save(cr);
            cairo_translate(cr, cx, cy);
            cairo_scale(cr, rx, ry);
            cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI);
            cairo_restore(cr);
            if (a->filled) {
                cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 0.24);
                cairo_fill_preserve(cr);
            }
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_stroke(cr);
            break;
        }
        case TOOL_LINE:
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            apply_dash_if(cr, a, th);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.22);
            cairo_set_line_width(cr, th + 1.0);
            cairo_move_to(cr, x1 + 1.0, y1 + 1.5);
            cairo_line_to(cr, x2 + 1.0, y2 + 1.5);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_move_to(cr, x1, y1);
            cairo_line_to(cr, x2, y2);
            cairo_stroke(cr);
            break;
        case TOOL_POLYLINE:
            if (a->pt_count < 2) break;
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            apply_dash_if(cr, a, th);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.22);
            cairo_set_line_width(cr, th + 1.0);
            cairo_move_to(cr, a->pts[0].x - ox + 1.0, a->pts[0].y - oy + 1.5);
            for (int i = 1; i < a->pt_count; i++) cairo_line_to(cr, a->pts[i].x - ox + 1.0, a->pts[i].y - oy + 1.5);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_move_to(cr, a->pts[0].x - ox, a->pts[0].y - oy);
            for (int i = 1; i < a->pt_count; i++) cairo_line_to(cr, a->pts[i].x - ox, a->pts[i].y - oy);
            cairo_stroke(cr);
            if (a->style_flags & ANNOT_STYLE_DOUBLE_ARROW) {
                cairo_set_dash(cr, NULL, 0, 0.0);
                Pt p0 = a->pts[a->pt_count - 2], p1 = a->pts[a->pt_count - 1];
                double d = hypot(p1.x - p0.x, p1.y - p0.y);
                if (d > 2.0) draw_arrowhead(cr, p1.x - ox, p1.y - oy, (p1.x - p0.x) / d, (p1.y - p0.y) / d, th);
            }
            break;
        case TOOL_CURVE_ARROW: {
            double cx = a->ctrl_x - ox, cy = a->ctrl_y - oy;
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            apply_dash_if(cr, a, th);
            double c1x = x1 + (2.0 / 3.0) * (cx - x1), c1y = y1 + (2.0 / 3.0) * (cy - y1);
            double c2x = x2 + (2.0 / 3.0) * (cx - x2), c2y = y2 + (2.0 / 3.0) * (cy - y2);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.24);
            cairo_set_line_width(cr, th + 1.0);
            cairo_move_to(cr, x1 + 1.0, y1 + 1.5);
            cairo_curve_to(cr, c1x + 1.0, c1y + 1.5, c2x + 1.0, c2y + 1.5, x2 + 1.0, y2 + 1.5);
            cairo_stroke(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_move_to(cr, x1, y1);
            cairo_curve_to(cr, c1x, c1y, c2x, c2y, x2, y2);
            cairo_stroke(cr);
            cairo_set_dash(cr, NULL, 0, 0.0);
            double tx = x2 - cx, ty = y2 - cy, tl = hypot(tx, ty);
            if (tl > 1.0) draw_arrowhead(cr, x2, y2, tx / tl, ty / tl, th);
            if (a->style_flags & ANNOT_STYLE_DOUBLE_ARROW) {
                double sx = x1 - cx, sy = y1 - cy, sl = hypot(sx, sy);
                if (sl > 1.0) draw_arrowhead(cr, x1, y1, sx / sl, sy / sl, th);
            }
            break;
        }
        case TOOL_ARROW: {
            double dx = x2 - x1, dy = y2 - y1;
            double len = hypot(dx, dy);
            if (len < 3.0) break;
            double ux = dx / len, uy = dy / len;
            if ((a->style_flags & (ANNOT_STYLE_DASHED | ANNOT_STYLE_DOUBLE_ARROW)) != 0) {
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                apply_dash_if(cr, a, th);
                cairo_set_source_rgba(cr, 0, 0, 0, 0.24);
                cairo_set_line_width(cr, th + 1.0);
                cairo_move_to(cr, x1 + 1.0, y1 + 1.5);
                cairo_line_to(cr, x2 + 1.0, y2 + 1.5);
                cairo_stroke(cr);
                cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
                cairo_set_line_width(cr, th);
                cairo_move_to(cr, x1, y1);
                cairo_line_to(cr, x2, y2);
                cairo_stroke(cr);
                cairo_set_dash(cr, NULL, 0, 0.0);
                draw_arrowhead(cr, x2, y2, ux, uy, th);
                if (a->style_flags & ANNOT_STYLE_DOUBLE_ARROW) {
                    draw_arrowhead(cr, x1, y1, -ux, -uy, th);
                }
                break;
            }
            double px = -uy, py = ux;
            double head_len = fmin(len * 0.65, 10.0 + th * 3.8);
            double head_w = 5.0 + th * 2.1, neck_w = 1.4 + th * 0.7, tail_w = 0.6 + th * 0.2;
            double bx = x2 - ux * head_len, by = y2 - uy * head_len;
            cairo_set_source_rgba(cr, 0, 0, 0, 0.24);
            cairo_move_to(cr, x1 + 1.0 + px * tail_w, y1 + 1.5 + py * tail_w);
            cairo_line_to(cr, bx + 1.0 + px * neck_w, by + 1.5 + py * neck_w);
            cairo_line_to(cr, bx + 1.0 + px * head_w, by + 1.5 + py * head_w);
            cairo_line_to(cr, x2 + 1.0, y2 + 1.5);
            cairo_line_to(cr, bx + 1.0 - px * head_w, by + 1.5 - py * head_w);
            cairo_line_to(cr, bx + 1.0 - px * neck_w, by + 1.5 - py * neck_w);
            cairo_line_to(cr, x1 + 1.0 - px * tail_w, y1 + 1.5 - py * tail_w);
            cairo_close_path(cr);
            cairo_fill(cr);

            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_move_to(cr, x1 + px * tail_w, y1 + py * tail_w);
            cairo_line_to(cr, bx + px * neck_w, by + py * neck_w);
            cairo_line_to(cr, bx + px * head_w, by + py * head_w);
            cairo_line_to(cr, x2, y2);
            cairo_line_to(cr, bx - px * head_w, by - py * head_w);
            cairo_line_to(cr, bx - px * neck_w, by - py * neck_w);
            cairo_line_to(cr, x1 - px * tail_w, y1 - py * tail_w);
            cairo_close_path(cr);
            cairo_fill(cr);
            break;
        }
        case TOOL_PEN:
            if (a->pt_count <= 0) break;
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
            cairo_set_line_width(cr, th);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            stroke_smooth_pts(cr, a->pts, a->pt_count, ox, oy);
            break;
        case TOOL_HIGHLIGHTER:
            if (a->style_flags & ANNOT_STYLE_RECT_HL) {
                cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 0.34);
                add_round_rect(cr, fmin(x1, x2), fmin(y1, y2), fabs(x2 - x1), fabs(y2 - y1), 3.0);
                cairo_fill(cr);
                break;
            }
            if (a->pt_count <= 0) break;
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 0.35);
            cairo_set_line_width(cr, 12.0 + th * 2.5);
            cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
            cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
            stroke_smooth_pts(cr, a->pts, a->pt_count, ox, oy);
            break;
        case TOOL_TEXT:
            if (!a->text || !*a->text) break;
            {
                PangoLayout *layout = pango_cairo_create_layout(cr);
                char fdesc_str[96];
                build_text_font_desc(a, fdesc_str, sizeof(fdesc_str));
                PangoFontDescription *fd = pango_font_description_from_string(fdesc_str);
                pango_layout_set_font_description(layout, fd);
                pango_layout_set_text(layout, a->text, -1);
                int pw = 0, ph = 0;
                pango_layout_get_pixel_size(layout, &pw, &ph);
                if (a->style_flags & ANNOT_STYLE_TEXT_BG) {
                    double bga = a->bg_color.a > 0.05 ? a->bg_color.a : 0.80;
                    cairo_set_source_rgba(cr, a->bg_color.r, a->bg_color.g, a->bg_color.b, bga);
                    add_round_rect(cr, x1 - 6.0, y1 - 3.0, pw + 12.0, ph + 6.0, 5.0);
                    cairo_fill(cr);
                }
                if (a->style_flags & ANNOT_STYLE_OUTLINE) {
                    cairo_save(cr);
                    cairo_move_to(cr, x1, y1);
                    pango_cairo_layout_path(cr, layout);
                    double lum = 0.299 * a->color.r + 0.587 * a->color.g + 0.114 * a->color.b;
                    cairo_set_source_rgba(cr, lum > 0.5 ? 0.05 : 1.0, lum > 0.5 ? 0.05 : 1.0,
                                          lum > 0.5 ? 0.08 : 1.0, 0.92);
                    cairo_set_line_width(cr, 3.2);
                    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                    cairo_stroke_preserve(cr);
                    cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
                    cairo_fill(cr);
                    cairo_restore(cr);
                } else {
                    cairo_move_to(cr, x1 + 1.0, y1 + 1.5);
                    cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
                    pango_cairo_show_layout(cr, layout);
                    cairo_move_to(cr, x1, y1);
                    cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
                    pango_cairo_show_layout(cr, layout);
                }
                pango_font_description_free(fd);
                g_object_unref(layout);
            }
            break;
        case TOOL_MOSAIC: {
            int blk = (int)(4.0 + strength * 3.0 + th * 0.6);
            if (a->pt_count > 1) {
                int half = (int)(8.0 + th * 2.5);
                render_brush_tile(cr, base_surf, a->pts, a->pt_count, half, false, blk, ox, oy);
            } else {
                render_mosaic_rect(cr, base_surf, (int)fmin(a->x1, a->x2),
                                   (int)fmin(a->y1, a->y2), (int)fabs(a->x2 - a->x1),
                                   (int)fabs(a->y2 - a->y1), blk, ox, oy);
            }
            break;
        }
        case TOOL_BLUR: {
            int rad = 2 + strength * 3 + (int)(th * 0.4);
            if (a->pt_count > 1) {
                int half = (int)(10.0 + th * 3.0);
                render_brush_tile(cr, base_surf, a->pts, a->pt_count, half, true, rad, ox, oy);
            } else {
                render_blur_rect(cr, base_surf, (int)fmin(a->x1, a->x2),
                                   (int)fmin(a->y1, a->y2), (int)fabs(a->x2 - a->x1),
                                   (int)fabs(a->y2 - a->y1), rad, ox, oy);
            }
            break;
        }
        case TOOL_SPOTLIGHT:
            /* Individual outline preview; unified dim veil rendered in annot_render_all */
            add_spotlight_shape(cr, a, ox, oy);
            cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.95);
            cairo_set_line_width(cr, 2.0);
            cairo_stroke(cr);
            break;
        case TOOL_MAGNIFIER: {
            if (!base_surf) break;
            double tx = a->target_x - ox, ty = a->target_y - oy;
            double z = a->zoom > 1.2 ? a->zoom : 2.5;
            double rad = fmax(34.0, th * 10.0 + 28.0);

            /* Focal marker & leader line */
            cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
            cairo_set_line_width(cr, 3.0);
            cairo_move_to(cr, tx, ty);
            cairo_line_to(cr, x2, y2);
            cairo_stroke(cr);

            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 0.95);
            cairo_set_line_width(cr, 1.8);
            cairo_move_to(cr, tx, ty);
            cairo_line_to(cr, x2, y2);
            cairo_stroke(cr);

            cairo_arc(cr, tx, ty, 5.0, 0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 1.0);
            cairo_set_line_width(cr, 1.6);
            cairo_stroke(cr);

            /* Drop shadow behind lens */
            cairo_arc(cr, x2, y2 + 2.5, rad + 2.5, 0, 2.0 * M_PI);
            cairo_set_source_rgba(cr, 0, 0, 0, 0.38);
            cairo_fill(cr);

            /* Magnified lens content */
            cairo_save(cr);
            if (!a->filled) {
                cairo_arc(cr, x2, y2, rad, 0, 2.0 * M_PI);
            } else {
                cairo_rectangle(cr, x2 - rad, y2 - rad, rad * 2.0, rad * 2.0);
            }
            cairo_clip(cr);
            cairo_translate(cr, x2, y2);
            cairo_scale(cr, z, z);
            cairo_set_source_surface(cr, base_surf, -a->target_x, -a->target_y);
            cairo_pattern_set_filter(cairo_get_source(cr),
                                     z >= 2.5 ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR);
            cairo_paint(cr);
            cairo_restore(cr);

            /* Crisp dual border */
            if (!a->filled) {
                cairo_arc(cr, x2, y2, rad, 0, 2.0 * M_PI);
            } else {
                cairo_rectangle(cr, x2 - rad, y2 - rad, rad * 2.0, rad * 2.0);
            }
            cairo_set_source_rgba(cr, 1, 1, 1, 0.95);
            cairo_set_line_width(cr, 3.5);
            cairo_stroke_preserve(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 1.0);
            cairo_set_line_width(cr, 1.6);
            cairo_stroke(cr);
            break;
        }
        case TOOL_NUMBER: {
            double rad = 11.0 + th * 1.2;
            cairo_set_source_rgba(cr, 0, 0, 0, 0.30);
            cairo_arc(cr, x1 + 1.0, y1 + 1.5, rad + 1.0, 0, 2.0 * M_PI);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, 1.0);
            cairo_arc(cr, x1, y1, rad, 0, 2.0 * M_PI);
            cairo_fill_preserve(cr);
            cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.95);
            cairo_set_line_width(cr, 1.8);
            cairo_stroke(cr);
            char num[16];
            snprintf(num, sizeof(num), "%d", a->number > 0 ? a->number : 1);
            cairo_select_font_face(cr, "Noto Sans CJK SC", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, rad * 1.15);
            cairo_text_extents_t te;
            cairo_text_extents(cr, num, &te);
            cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
            cairo_move_to(cr, x1 - (te.width * 0.5 + te.x_bearing),
                          y1 - (te.height * 0.5 + te.y_bearing));
            cairo_show_text(cr, num);
            break;
        }
        default:
            break;
    }
    cairo_restore(cr);
}

void annot_render_all(cairo_t *cr, cairo_surface_t *base_surf, const AnnotList *list,
                      double ox, double oy) {
    /* Pass 1: unified spotlight veil if any spotlight annotations exist */
    int spots = 0;
    for (int i = 0; i < list->count; i++) {
        if (list->items[i].type == TOOL_SPOTLIGHT) spots++;
    }
    if (spots > 0 && base_surf) {
        cairo_save(cr);
        cairo_set_fill_rule(cr, CAIRO_FILL_RULE_EVEN_ODD);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.58);
        int bw = cairo_image_surface_get_width(base_surf);
        int bh = cairo_image_surface_get_height(base_surf);
        cairo_rectangle(cr, -ox, -oy, bw, bh);
        for (int i = 0; i < list->count; i++) {
            if (list->items[i].type == TOOL_SPOTLIGHT) {
                add_spotlight_shape(cr, &list->items[i], ox, oy);
            }
        }
        cairo_fill(cr);
        cairo_restore(cr);
    }

    /* Pass 2: render all annotations */
    for (int i = 0; i < list->count; i++) {
        annot_render_item(cr, base_surf, &list->items[i], ox, oy);
    }
}

cairo_surface_t *annot_bake_ex(cairo_surface_t *base_surf, Rect crop, const AnnotList *list,
                               bool beautify) {
    cairo_surface_t *out = surface_crop(base_surf, crop);
    if (!out) return NULL;
    if (list && list->count > 0) {
        cairo_t *cr = cairo_create(out);
        annot_render_all(cr, base_surf, list, (double)crop.x, (double)crop.y);
        cairo_destroy(cr);
        cairo_surface_flush(out);
    }
    if (beautify) {
        cairo_surface_t *b = surface_apply_beautify_ex(
            out, g_app.cfg.beautify_preset, g_app.cfg.beautify_radius,
            g_app.cfg.beautify_shadow, g_app.cfg.beautify_padding,
            g_app.cfg.watermark_text[0] ? g_app.cfg.watermark_text : NULL);
        cairo_surface_destroy(out);
        return b;
    }
    return out;
}

cairo_surface_t *annot_bake(cairo_surface_t *base_surf, Rect crop, const AnnotList *list) {
    return annot_bake_ex(base_surf, crop, list, false);
}

/* ---- Non-Destructive .slna Sidecar Project Persistence ---- */
static void sidecar_esc_text(GString *gs, const char *s) {
    if (!s) return;
    for (; *s; s++) {
        if (*s == '\\') g_string_append(gs, "\\\\");
        else if (*s == '\n') g_string_append(gs, "\\n");
        else if (*s == '\r') g_string_append(gs, "\\r");
        else if (*s == '\t') g_string_append(gs, "\\t");
        else g_string_append_c(gs, *s);
    }
}

static char *sidecar_unesc_text(const char *s) {
    if (!s) return strdup("");
    GString *gs = g_string_new("");
    for (; *s; s++) {
        if (*s == '\\' && s[1]) {
            s++;
            if (*s == 'n') g_string_append_c(gs, '\n');
            else if (*s == 'r') g_string_append_c(gs, '\r');
            else if (*s == 't') g_string_append_c(gs, '\t');
            else g_string_append_c(gs, *s);
        } else {
            g_string_append_c(gs, *s);
        }
    }
    char *r = strdup(gs->str);
    g_string_free(gs, TRUE);
    return r;
}

bool annot_save_sidecar(const char *slna_path, const AnnotList *list, const char *raw_img_path,
                        bool beautify, int beautify_preset) {
    if (!slna_path || !list) return false;
    FILE *fp = fopen(slna_path, "w");
    if (!fp) return false;
    fprintf(fp, "SLNA1\nraw=%s\nbeautify=%d\npreset=%d\nnext_num=%d\ncount=%d\n",
            raw_img_path ? raw_img_path : "",
            beautify ? 1 : 0, beautify_preset, list->next_number, list->count);
    for (int i = 0; i < list->count; i++) {
        const Annotation *a = &list->items[i];
        GString *txt = g_string_new("");
        sidecar_esc_text(txt, a->text);
        fprintf(fp, "[item]\ntype=%d\nx1=%.3f\ny1=%.3f\nx2=%.3f\ny2=%.3f\ncx=%.3f\ncy=%.3f\n"
                    "color=%.4f,%.4f,%.4f,%.4f\nthick=%.3f\nfilled=%d\nnum=%d\nfs=%d\n"
                    "flags=%u\nstr=%d\nfam=%s\ntext=%s\npts=",
                (int)a->type, a->x1, a->y1, a->x2, a->y2, a->ctrl_x, a->ctrl_y,
                a->color.r, a->color.g, a->color.b, a->color.a,
                a->thickness, a->filled ? 1 : 0, a->number, a->font_size,
                a->style_flags, a->strength, a->font_family, txt->str);
        g_string_free(txt, TRUE);
        for (int p = 0; p < a->pt_count; p++) {
            if (p > 0) fputc(';', fp);
            fprintf(fp, "%.2f,%.2f", a->pts[p].x, a->pts[p].y);
        }
        fputc('\n', fp);
    }
    fclose(fp);
    return true;
}

bool annot_load_sidecar(const char *slna_path, AnnotList *list, char *raw_img_out, size_t raw_sz,
                        bool *beautify, int *beautify_preset) {
    if (!slna_path || !list) return false;
    if (raw_img_out && raw_sz > 0) raw_img_out[0] = '\0';
    if (beautify) *beautify = false;
    if (beautify_preset) *beautify_preset = 0;
    FILE *fp = fopen(slna_path, "r");
    if (!fp) return false;
    annot_init(list);

    char *line = NULL; size_t lcap = 0;
    ssize_t llen;
    Annotation cur; memset(&cur, 0, sizeof(cur));
    bool in_item = false;
    while ((llen = getline(&line, &lcap, fp)) >= 0) {
        while (llen > 0 && (line[llen - 1] == '\n' || line[llen - 1] == '\r')) line[--llen] = '\0';
        if (strcmp(line, "[item]") == 0) {
            if (in_item && list->count < MAX_ANNOTATIONS) {
                list->items[list->count++] = cur;
            } else if (in_item) {
                annot_item_free(&cur);
            }
            memset(&cur, 0, sizeof(cur));
            in_item = true;
            continue;
        }
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line, *v = eq + 1;
        if (!in_item) {
            if (strcmp(k, "raw") == 0 && raw_img_out && raw_sz > 0) snprintf(raw_img_out, raw_sz, "%s", v);
            else if (strcmp(k, "beautify") == 0 && beautify) *beautify = atoi(v) != 0;
            else if (strcmp(k, "preset") == 0 && beautify_preset) *beautify_preset = atoi(v);
            else if (strcmp(k, "next_num") == 0) list->next_number = atoi(v);
        } else {
            if (strcmp(k, "type") == 0) cur.type = (ToolType)atoi(v);
            else if (strcmp(k, "x1") == 0) cur.x1 = atof(v);
            else if (strcmp(k, "y1") == 0) cur.y1 = atof(v);
            else if (strcmp(k, "x2") == 0) cur.x2 = atof(v);
            else if (strcmp(k, "y2") == 0) cur.y2 = atof(v);
            else if (strcmp(k, "cx") == 0) cur.ctrl_x = atof(v);
            else if (strcmp(k, "cy") == 0) cur.ctrl_y = atof(v);
            else if (strcmp(k, "color") == 0) sscanf(v, "%lf,%lf,%lf,%lf", &cur.color.r, &cur.color.g, &cur.color.b, &cur.color.a);
            else if (strcmp(k, "thick") == 0) cur.thickness = atof(v);
            else if (strcmp(k, "filled") == 0) cur.filled = atoi(v) != 0;
            else if (strcmp(k, "num") == 0) cur.number = atoi(v);
            else if (strcmp(k, "fs") == 0) cur.font_size = atoi(v);
            else if (strcmp(k, "flags") == 0) cur.style_flags = (uint32_t)strtoul(v, NULL, 10);
            else if (strcmp(k, "str") == 0) cur.strength = atoi(v);
            else if (strcmp(k, "fam") == 0) snprintf(cur.font_family, sizeof(cur.font_family), "%s", v);
            else if (strcmp(k, "text") == 0) { free(cur.text); cur.text = (*v) ? sidecar_unesc_text(v) : NULL; }
            else if (strcmp(k, "pts") == 0 && *v) {
                const char *p = v;
                while (*p) {
                    double px = 0, py = 0;
                    if (sscanf(p, "%lf,%lf", &px, &py) == 2) annot_item_add_pt(&cur, px, py);
                    const char *sc = strchr(p, ';');
                    if (!sc) break;
                    p = sc + 1;
                }
            }
        }
    }
    if (in_item && list->count < MAX_ANNOTATIONS) list->items[list->count++] = cur;
    else if (in_item) annot_item_free(&cur);
    free(line);
    fclose(fp);
    return true;
}

static void project_paths_for_image(const char *image_path, char *raw_out, size_t rsz,
                                    char *slna_out, size_t ssz) {
    char dir[PATH_MAX - 300];
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(dir, sizeof(dir), "%s/sholuna/projects", xdg);
    else if (home && *home) snprintf(dir, sizeof(dir), "%s/.local/share/sholuna/projects", home);
    else snprintf(dir, sizeof(dir), "/tmp/sholuna-projects");
    g_mkdir_with_parents(dir, 0755);

    const char *base = strrchr(image_path, '/'); base = base ? base + 1 : image_path;
    char safe[256]; snprintf(safe, sizeof(safe), "%s", base);
    if (raw_out && rsz > 0) snprintf(raw_out, rsz, "%s/%s.raw.png", dir, safe);
    if (slna_out && ssz > 0) snprintf(slna_out, ssz, "%s/%s.slna", dir, safe);
}

bool annot_save_project_for_image(const char *image_path, cairo_surface_t *raw_crop,
                                  const AnnotList *list, bool beautify, int beautify_preset) {
    if (!image_path || !*image_path || !raw_crop || !list || list->count == 0) return false;
    char raw_p[PATH_MAX], slna_p[PATH_MAX];
    project_paths_for_image(image_path, raw_p, sizeof(raw_p), slna_p, sizeof(slna_p));
    if (!png_save_surface(raw_crop, raw_p, 1, 96)) return false;
    return annot_save_sidecar(slna_p, list, raw_p, beautify, beautify_preset);
}

bool annot_has_project_for_image(const char *image_path) {
    if (!image_path || !*image_path) return false;
    char raw_p[PATH_MAX], slna_p[PATH_MAX];
    project_paths_for_image(image_path, raw_p, sizeof(raw_p), slna_p, sizeof(slna_p));
    return g_file_test(slna_p, G_FILE_TEST_EXISTS) && g_file_test(raw_p, G_FILE_TEST_EXISTS);
}

bool annot_load_project_for_image(const char *image_path, cairo_surface_t **out_raw,
                                  AnnotList *list, bool *beautify, int *beautify_preset) {
    if (!image_path || !*image_path || !out_raw || !list) return false;
    *out_raw = NULL;
    char raw_p[PATH_MAX], slna_p[PATH_MAX], stored_raw[PATH_MAX];
    project_paths_for_image(image_path, raw_p, sizeof(raw_p), slna_p, sizeof(slna_p));
    if (!annot_load_sidecar(slna_p, list, stored_raw, sizeof(stored_raw), beautify, beautify_preset))
        return false;
    const char *rp = (stored_raw[0] && g_file_test(stored_raw, G_FILE_TEST_EXISTS)) ? stored_raw : raw_p;
    *out_raw = png_load_file(rp);
    if (!*out_raw) { annot_clear(list); return false; }
    return true;
}
