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

static void measure_text_extents(const Annotation *a, double *out_w, double *out_h) {
    double w = 48.0, h = 24.0;
    if (a && a->text && *a->text) {
        int fs = a->font_size > 0 ? a->font_size : 18;
        cairo_surface_t *tmp = cairo_image_surface_create(CAIRO_FORMAT_RGB24, 1, 1);
        cairo_t *tcr = cairo_create(tmp);
        PangoLayout *layout = pango_cairo_create_layout(tcr);
        char fdesc_str[64];
        snprintf(fdesc_str, sizeof(fdesc_str), "Noto Sans CJK SC Bold %d", fs);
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
        case TOOL_PEN:
        case TOOL_HIGHLIGHTER:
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
    a->target_x += dx; a->target_y += dy;
    for (int i = 0; i < a->pt_count; i++) {
        a->pts[i].x += dx;
        a->pts[i].y += dy;
    }
}

bool annot_erase_at(AnnotList *list, double x, double y, double radius) {
    int idx = annot_hit_index(list, x, y, radius);
    if (idx < 0) return false;
    return annot_delete_at(list, idx);
}

static void render_mosaic_rect(cairo_t *cr, cairo_surface_t *base, int rx, int ry, int rw, int rh,
                               int block, double ox, double oy) {
    if (!base || rw <= 0 || rh <= 0) return;
    if (block < 4) block = 8;
    cairo_surface_flush(base);
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    const uint8_t *data = cairo_image_surface_get_data(base);
    int stride = cairo_image_surface_get_stride(base);

    int x0 = rx < 0 ? 0 : rx, y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > bw ? bw : rx + rw;
    int y1 = ry + rh > bh ? bh : ry + rh;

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
            cairo_set_source_rgb(cr,
                                 (double)sum_r / (cnt * 255.0),
                                 (double)sum_g / (cnt * 255.0),
                                 (double)sum_b / (cnt * 255.0));
            cairo_rectangle(cr, bx - ox, by - oy, cell_w, cell_h);
            cairo_fill(cr);
        }
    }
}

static void box_blur_pass_h(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    int win = rad * 2 + 1;
    for (int y = 0; y < h; y++) {
        const uint8_t *srow = src + (size_t)y * (size_t)w * 3;
        uint8_t *drow = dst + (size_t)y * (size_t)w * 3;
        int sr = 0, sg = 0, sb = 0;
        for (int i = -rad; i <= rad; i++) {
            int ix = i < 0 ? 0 : (i >= w ? w - 1 : i);
            sr += srow[ix * 3]; sg += srow[ix * 3 + 1]; sb += srow[ix * 3 + 2];
        }
        for (int x = 0; x < w; x++) {
            drow[x * 3] = (uint8_t)(sr / win);
            drow[x * 3 + 1] = (uint8_t)(sg / win);
            drow[x * 3 + 2] = (uint8_t)(sb / win);
            int il = x - rad; if (il < 0) il = 0;
            int ir = x + rad + 1; if (ir >= w) ir = w - 1;
            sr += srow[ir * 3] - srow[il * 3];
            sg += srow[ir * 3 + 1] - srow[il * 3 + 1];
            sb += srow[ir * 3 + 2] - srow[il * 3 + 2];
        }
    }
}

static void box_blur_pass_v(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    int win = rad * 2 + 1;
    size_t rowbytes = (size_t)w * 3;
    for (int x = 0; x < w; x++) {
        int sr = 0, sg = 0, sb = 0;
        for (int i = -rad; i <= rad; i++) {
            int iy = i < 0 ? 0 : (i >= h ? h - 1 : i);
            const uint8_t *p = src + (size_t)iy * rowbytes + (size_t)x * 3;
            sr += p[0]; sg += p[1]; sb += p[2];
        }
        for (int y = 0; y < h; y++) {
            uint8_t *d = dst + (size_t)y * rowbytes + (size_t)x * 3;
            d[0] = (uint8_t)(sr / win);
            d[1] = (uint8_t)(sg / win);
            d[2] = (uint8_t)(sb / win);
            int it = y - rad; if (it < 0) it = 0;
            int ib = y + rad + 1; if (ib >= h) ib = h - 1;
            const uint8_t *pt = src + (size_t)it * rowbytes + (size_t)x * 3;
            const uint8_t *pb = src + (size_t)ib * rowbytes + (size_t)x * 3;
            sr += pb[0] - pt[0]; sg += pb[1] - pt[1]; sb += pb[2] - pt[2];
        }
    }
}

static void render_blur_rect(cairo_t *cr, cairo_surface_t *base, int rx, int ry, int rw, int rh,
                             int radius, double ox, double oy) {
    if (!base || rw <= 0 || rh <= 0) return;
    if (radius < 2) radius = 6;
    if (radius > 20) radius = 20;
    cairo_surface_flush(base);
    int bw = cairo_image_surface_get_width(base);
    int bh = cairo_image_surface_get_height(base);
    int x0 = rx < 0 ? 0 : rx, y0 = ry < 0 ? 0 : ry;
    int x1 = rx + rw > bw ? bw : rx + rw;
    int y1 = ry + rh > bh ? bh : ry + rh;
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0) return;

    size_t sz = (size_t)w * (size_t)h * 3;
    uint8_t *buf_a = malloc(sz), *buf_b = malloc(sz);
    cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_RGB24, w, h);
    if (!buf_a || !buf_b || cairo_surface_status(out) != CAIRO_STATUS_SUCCESS) {
        free(buf_a); free(buf_b); cairo_surface_destroy(out);
        return;
    }

    const uint8_t *sdata = cairo_image_surface_get_data(base);
    int sstride = cairo_image_surface_get_stride(base);
    for (int y = 0; y < h; y++) {
        const uint32_t *srow = (const uint32_t *)(sdata + (size_t)(y0 + y) * (size_t)sstride);
        uint8_t *drow = buf_a + (size_t)y * (size_t)w * 3;
        for (int x = 0; x < w; x++) {
            uint32_t px = srow[x0 + x];
            drow[x * 3] = (uint8_t)((px >> 16) & 0xFF);
            drow[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFF);
            drow[x * 3 + 2] = (uint8_t)(px & 0xFF);
        }
    }
    for (int p = 0; p < 3; p++) {
        box_blur_pass_h(buf_a, buf_b, w, h, radius);
        box_blur_pass_v(buf_b, buf_a, w, h, radius);
    }

    cairo_surface_flush(out);
    uint8_t *odata = cairo_image_surface_get_data(out);
    int ostride = cairo_image_surface_get_stride(out);
    for (int y = 0; y < h; y++) {
        const uint8_t *srow = buf_a + (size_t)y * (size_t)w * 3;
        uint32_t *orow = (uint32_t *)(odata + (size_t)y * (size_t)ostride);
        for (int x = 0; x < w; x++) {
            orow[x] = 0xFF000000U | ((uint32_t)srow[x * 3] << 16) |
                      ((uint32_t)srow[x * 3 + 1] << 8) | srow[x * 3 + 2];
        }
    }
    cairo_surface_mark_dirty(out);
    cairo_set_source_surface(cr, out, x0 - ox, y0 - oy);
    cairo_rectangle(cr, x0 - ox, y0 - oy, w, h);
    cairo_fill(cr);
    cairo_surface_destroy(out);
    free(buf_a); free(buf_b);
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

void annot_render_item(cairo_t *cr, cairo_surface_t *base_surf, const Annotation *a,
                       double ox, double oy) {
    cairo_save(cr);
    double x1 = a->x1 - ox, y1 = a->y1 - oy;
    double x2 = a->x2 - ox, y2 = a->y2 - oy;
    double th = a->thickness > 0.5 ? a->thickness : 3.0;

    switch (a->type) {
        case TOOL_RECT: {
            double rx = fmin(x1, x2), ry = fmin(y1, y2);
            double rw = fabs(x2 - x1), rh = fabs(y2 - y1);
            if (rw < 1.0 && rh < 1.0) break;
            double cr_rad = (rw >= 12.0 && rh >= 12.0) ? 2.5 : 0.0;
            /* Subtle drop shadow for contrast on light & dark UIs */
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
        case TOOL_ARROW: {
            double dx = x2 - x1, dy = y2 - y1;
            double len = hypot(dx, dy);
            if (len < 3.0) break;
            double ux = dx / len, uy = dy / len, px = -uy, py = ux;
            double head_len = fmin(len * 0.65, 10.0 + th * 3.8);
            double head_w = 5.0 + th * 2.1, neck_w = 1.4 + th * 0.7, tail_w = 0.6 + th * 0.2;
            double bx = x2 - ux * head_len, by = y2 - uy * head_len;
            /* Subtle drop shadow */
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
                int fs = a->font_size > 0 ? a->font_size : 18;
                PangoLayout *layout = pango_cairo_create_layout(cr);
                char fdesc_str[64];
                snprintf(fdesc_str, sizeof(fdesc_str), "Noto Sans CJK SC Bold %d", fs);
                PangoFontDescription *fd = pango_font_description_from_string(fdesc_str);
                pango_layout_set_font_description(layout, fd);
                pango_layout_set_text(layout, a->text, -1);
                cairo_move_to(cr, x1 + 1.0, y1 + 1.5);
                cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
                pango_cairo_show_layout(cr, layout);
                cairo_move_to(cr, x1, y1);
                cairo_set_source_rgba(cr, a->color.r, a->color.g, a->color.b, a->color.a);
                pango_cairo_show_layout(cr, layout);
                pango_font_description_free(fd);
                g_object_unref(layout);
            }
            break;
        case TOOL_MOSAIC: {
            int blk = (int)(6.0 + th * 1.6);
            if (a->pt_count > 1) {
                int half = (int)(8.0 + th * 2.5);
                for (int i = 0; i < a->pt_count; i++) {
                    render_mosaic_rect(cr, base_surf, (int)a->pts[i].x - half,
                                       (int)a->pts[i].y - half, half * 2, half * 2, blk, ox, oy);
                }
            } else {
                render_mosaic_rect(cr, base_surf, (int)fmin(a->x1, a->x2),
                                   (int)fmin(a->y1, a->y2), (int)fabs(a->x2 - a->x1),
                                   (int)fabs(a->y2 - a->y1), blk, ox, oy);
            }
            break;
        }
        case TOOL_BLUR: {
            int rad = (int)(4.0 + th * 1.5);
            if (a->pt_count > 1) {
                int half = (int)(10.0 + th * 3.0);
                for (int i = 0; i < a->pt_count; i += 2) {
                    render_blur_rect(cr, base_surf, (int)a->pts[i].x - half,
                                     (int)a->pts[i].y - half, half * 2, half * 2, rad, ox, oy);
                }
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
        cairo_surface_t *b = surface_apply_beautify(
            out, g_app.cfg.beautify_radius, g_app.cfg.beautify_shadow,
            g_app.cfg.beautify_transparent);
        cairo_surface_destroy(out);
        return b;
    }
    return out;
}

cairo_surface_t *annot_bake(cairo_surface_t *base_surf, Rect crop, const AnnotList *list) {
    return annot_bake_ex(base_surf, crop, list, false);
}
