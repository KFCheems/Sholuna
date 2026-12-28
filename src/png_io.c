#include "sholuna.h"

#include <cairo-pdf.h>
#include <cairo-svg.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <png.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline uint8_t clamp_u8(double v) {
    if (v <= 0.0) return 0;
    if (v >= 255.0) return 255;
    return (uint8_t)(v + 0.5);
}

bool surface_has_alpha(cairo_surface_t *surf) {
    if (!surf) return false;
    return cairo_image_surface_get_format(surf) == CAIRO_FORMAT_ARGB32;
}

cairo_surface_t *surface_crop(cairo_surface_t *src, Rect r) {
    if (!src) return NULL;
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    if (r.x < 0) { r.w += r.x; r.x = 0; }
    if (r.y < 0) { r.h += r.y; r.y = 0; }
    if (r.x + r.w > sw) r.w = sw - r.x;
    if (r.y + r.h > sh) r.h = sh - r.y;
    if (r.w <= 0 || r.h <= 0) return NULL;

    cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_RGB24, r.w, r.h);
    if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(dst);
        return NULL;
    }
    cairo_t *cr = cairo_create(dst);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgb(cr, 1.0, 1.0, 1.0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_surface(cr, src, -r.x, -r.y);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    return dst;
}

cairo_surface_t *surface_clone_rgb24(cairo_surface_t *src) {
    if (!src) return NULL;
    Rect full = {0, 0, cairo_image_surface_get_width(src), cairo_image_surface_get_height(src)};
    return surface_crop(src, full);
}

cairo_surface_t *surface_clone_preserve(cairo_surface_t *src) {
    if (!src) return NULL;
    if (!surface_has_alpha(src)) return surface_clone_rgb24(src);
    int w = cairo_image_surface_get_width(src);
    int h = cairo_image_surface_get_height(src);
    cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
    if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(dst);
        return NULL;
    }
    cairo_t *cr = cairo_create(dst);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    return dst;
}

static double lanczos3(double x) {
    if (x == 0.0) return 1.0;
    double ax = fabs(x);
    if (ax >= 3.0) return 0.0;
    double px = M_PI * x;
    return (sin(px) / px) * (sin(px / 3.0) / (px / 3.0));
}

static inline uint8_t clamp_i32_u8(int32_t v) {
    if (v <= 0) return 0;
    if (v >= 255) return 255;
    return (uint8_t)v;
}

typedef struct {
    const uint8_t *sdata;
    int sstride, sw, sh, dw, dh;
    float *tmp;
    uint8_t *mid;
    uint8_t *ddata;
    int dstride;
    float ke[6], ko[6];
    int y0, y1;
} UpscaleTask;

static void upscale_h_strip(const UpscaleTask *t) {
    int sw = t->sw, dw = t->dw, sstride = t->sstride;
    const float *ke = t->ke, *ko = t->ko;
    for (int y = t->y0; y < t->y1; y++) {
        const uint32_t *row = (const uint32_t *)(t->sdata + (size_t)y * (size_t)sstride);
        float *trow = t->tmp + (size_t)y * (size_t)dw * 3u;
        for (int sx = 0; sx < sw; sx++) {
            float re = 0, ge = 0, be = 0, ro = 0, go = 0, bo = 0;
            for (int j = 0; j < 6; j++) {
                int ix = sx + (j - 2);
                if (ix < 0) ix = 0; else if (ix >= sw) ix = sw - 1;
                uint32_t px = row[ix];
                float pr = (float)((px >> 16) & 0xFFu);
                float pg = (float)((px >> 8) & 0xFFu);
                float pb = (float)(px & 0xFFu);
                re += pr * ke[j]; ge += pg * ke[j]; be += pb * ke[j];
                ro += pr * ko[j]; go += pg * ko[j]; bo += pb * ko[j];
            }
            size_t i0 = (size_t)(sx * 2) * 3u;
            trow[i0] = re; trow[i0 + 1] = ge; trow[i0 + 2] = be;
            trow[i0 + 3] = ro; trow[i0 + 4] = go; trow[i0 + 5] = bo;
        }
    }
}

#if defined(__x86_64__) && defined(__GNUC__)
__attribute__((target("avx2")))
static void upscale_v_row_avx2(const float *rows[6], uint8_t *m0, uint8_t *m1,
                               int len, const float ke[6], const float ko[6]) {
    __m256 vke0 = _mm256_set1_ps(ke[0]), vke1 = _mm256_set1_ps(ke[1]);
    __m256 vke2 = _mm256_set1_ps(ke[2]), vke3 = _mm256_set1_ps(ke[3]);
    __m256 vke4 = _mm256_set1_ps(ke[4]), vke5 = _mm256_set1_ps(ke[5]);
    __m256 vko0 = _mm256_set1_ps(ko[0]), vko1 = _mm256_set1_ps(ko[1]);
    __m256 vko2 = _mm256_set1_ps(ko[2]), vko3 = _mm256_set1_ps(ko[3]);
    __m256 vko4 = _mm256_set1_ps(ko[4]), vko5 = _mm256_set1_ps(ko[5]);
    __m256 vzero = _mm256_setzero_ps();
    __m256 v255 = _mm256_set1_ps(255.0f);
    __m256 vhalf = _mm256_set1_ps(0.5f);
    int i = 0;
    for (; i + 8 <= len; i += 8) {
        __m256 r0 = _mm256_loadu_ps(rows[0] + i);
        __m256 r1 = _mm256_loadu_ps(rows[1] + i);
        __m256 r2 = _mm256_loadu_ps(rows[2] + i);
        __m256 r3 = _mm256_loadu_ps(rows[3] + i);
        __m256 r4 = _mm256_loadu_ps(rows[4] + i);
        __m256 r5 = _mm256_loadu_ps(rows[5] + i);

        __m256 ae = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(r0, vke0), _mm256_mul_ps(r1, vke1)),
                                  _mm256_add_ps(_mm256_mul_ps(r2, vke2), _mm256_mul_ps(r3, vke3)));
        ae = _mm256_add_ps(ae, _mm256_add_ps(_mm256_mul_ps(r4, vke4), _mm256_mul_ps(r5, vke5)));
        ae = _mm256_add_ps(_mm256_min_ps(_mm256_max_ps(ae, vzero), v255), vhalf);
        __m256i ie = _mm256_cvttps_epi32(ae);
        __m256i pe16 = _mm256_packus_epi32(ie, ie);
        __m128i pe8 = _mm_packus_epi16(
            _mm_unpacklo_epi64(_mm256_castsi256_si128(pe16), _mm256_extracti128_si256(pe16, 1)),
            _mm_setzero_si128());
        _mm_storel_epi64((__m128i *)(m0 + i), pe8);

        __m256 ao = _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(r0, vko0), _mm256_mul_ps(r1, vko1)),
                                  _mm256_add_ps(_mm256_mul_ps(r2, vko2), _mm256_mul_ps(r3, vko3)));
        ao = _mm256_add_ps(ao, _mm256_add_ps(_mm256_mul_ps(r4, vko4), _mm256_mul_ps(r5, vko5)));
        ao = _mm256_add_ps(_mm256_min_ps(_mm256_max_ps(ao, vzero), v255), vhalf);
        __m256i io = _mm256_cvttps_epi32(ao);
        __m256i po16 = _mm256_packus_epi32(io, io);
        __m128i po8 = _mm_packus_epi16(
            _mm_unpacklo_epi64(_mm256_castsi256_si128(po16), _mm256_extracti128_si256(po16, 1)),
            _mm_setzero_si128());
        _mm_storel_epi64((__m128i *)(m1 + i), po8);
    }
    for (; i < len; i++) {
        float ve = rows[0][i] * ke[0] + rows[1][i] * ke[1] + rows[2][i] * ke[2] +
                   rows[3][i] * ke[3] + rows[4][i] * ke[4] + rows[5][i] * ke[5];
        float vo = rows[0][i] * ko[0] + rows[1][i] * ko[1] + rows[2][i] * ko[2] +
                   rows[3][i] * ko[3] + rows[4][i] * ko[4] + rows[5][i] * ko[5];
        m0[i] = clamp_u8(ve);
        m1[i] = clamp_u8(vo);
    }
}
#endif

static void upscale_v_strip(const UpscaleTask *t) {
    int sh = t->sh, dw = t->dw, len = dw * 3;
    const float *ke = t->ke, *ko = t->ko;
#if defined(__x86_64__) && defined(__GNUC__)
    bool use_avx2 = (len >= 8 && simd_has_avx2());
#else
    bool use_avx2 = false;
#endif
    for (int sy = t->y0; sy < t->y1; sy++) {
        uint8_t *m0 = t->mid + (size_t)(sy * 2) * (size_t)len;
        uint8_t *m1 = m0 + len;
        const float *rows[6];
        for (int j = 0; j < 6; j++) {
            int iy = sy + (j - 2);
            if (iy < 0) iy = 0; else if (iy >= sh) iy = sh - 1;
            rows[j] = t->tmp + (size_t)iy * (size_t)len;
        }
#if defined(__x86_64__) && defined(__GNUC__)
        if (use_avx2) { upscale_v_row_avx2(rows, m0, m1, len, ke, ko); continue; }
#endif
        for (int i = 0; i < len; i++) {
            float ve = rows[0][i] * ke[0] + rows[1][i] * ke[1] + rows[2][i] * ke[2] +
                       rows[3][i] * ke[3] + rows[4][i] * ke[4] + rows[5][i] * ke[5];
            float vo = rows[0][i] * ko[0] + rows[1][i] * ko[1] + rows[2][i] * ko[2] +
                       rows[3][i] * ko[3] + rows[4][i] * ko[4] + rows[5][i] * ko[5];
            m0[i] = clamp_u8(ve);
            m1[i] = clamp_u8(vo);
        }
    }
}

static void upscale_unsharp_strip(const UpscaleTask *t) {
    int dw = t->dw, dh = t->dh, rowlen = dw * 3;
    for (int y = t->y0; y < t->y1; y++) {
        uint32_t *drow = (uint32_t *)(t->ddata + (size_t)y * (size_t)t->dstride);
        int ym = y > 0 ? y - 1 : 0;
        int yp = y + 1 < dh ? y + 1 : dh - 1;
        const uint8_t *r_m = t->mid + (size_t)ym * (size_t)rowlen;
        const uint8_t *r_c = t->mid + (size_t)y  * (size_t)rowlen;
        const uint8_t *r_p = t->mid + (size_t)yp * (size_t)rowlen;
        for (int x = 0; x < dw; x++) {
            int xm = x > 0 ? x - 1 : 0;
            int xp = x + 1 < dw ? x + 1 : dw - 1;
            size_t im = (size_t)xm * 3u, ic = (size_t)x * 3u, ip = (size_t)xp * 3u;
            /* Fixed-point unsharp mask (amount ≈ 5/16 = 0.3125 vs 0.30, zero FP div) */
            int32_t cr = r_c[ic], cg = r_c[ic + 1], cb = r_c[ic + 2];
            int32_t br = r_m[im] + 2 * r_m[ic] + r_m[ip] + 2 * r_c[im] + 4 * cr + 2 * r_c[ip] +
                         r_p[im] + 2 * r_p[ic] + r_p[ip];
            int32_t bg = r_m[im + 1] + 2 * r_m[ic + 1] + r_m[ip + 1] + 2 * r_c[im + 1] + 4 * cg + 2 * r_c[ip + 1] +
                         r_p[im + 1] + 2 * r_p[ic + 1] + r_p[ip + 1];
            int32_t bb = r_m[im + 2] + 2 * r_m[ic + 2] + r_m[ip + 2] + 2 * r_c[im + 2] + 4 * cb + 2 * r_c[ip + 2] +
                         r_p[im + 2] + 2 * r_p[ic + 2] + r_p[ip + 2];
            int32_t c16r = cr << 4, c16g = cg << 4, c16b = cb << 4;
            uint32_t or_ = clamp_i32_u8((c16r + (((c16r - br) * 5) >> 4) + 8) >> 4);
            uint32_t og_ = clamp_i32_u8((c16g + (((c16g - bg) * 5) >> 4) + 8) >> 4);
            uint32_t ob_ = clamp_i32_u8((c16b + (((c16b - bb) * 5) >> 4) + 8) >> 4);
            drow[x] = 0xFF000000U | (or_ << 16) | (og_ << 8) | ob_;
        }
    }
}

static void *upscale_h_thread(void *p) { upscale_h_strip((const UpscaleTask *)p); return NULL; }
static void *upscale_v_thread(void *p) { upscale_v_strip((const UpscaleTask *)p); return NULL; }
static void *upscale_u_thread(void *p) { upscale_unsharp_strip((const UpscaleTask *)p); return NULL; }

static void run_strip_parallel(void *(*fn)(void *), void (*direct)(const UpscaleTask *),
                               UpscaleTask *base, int total_rows, int nth) {
    if (nth <= 1 || total_rows < 32) {
        base->y0 = 0; base->y1 = total_rows;
        direct(base);
        return;
    }
    UpscaleTask tasks[8];
    pthread_t tids[8];
    int chunk = (total_rows + nth - 1) / nth;
    int launched = 0;
    for (int i = 0; i < nth; i++) {
        int y0 = i * chunk;
        int y1 = y0 + chunk;
        if (y0 >= total_rows) break;
        if (y1 > total_rows) y1 = total_rows;
        tasks[i] = *base;
        tasks[i].y0 = y0;
        tasks[i].y1 = y1;
        if (pthread_create(&tids[i], NULL, fn, &tasks[i]) == 0) {
            launched++;
        } else {
            direct(&tasks[i]);
        }
    }
    for (int i = 0; i < launched; i++) pthread_join(tids[i], NULL);
}

cairo_surface_t *surface_upscale_2x_crisp(cairo_surface_t *src) {
    if (!src) return NULL;
    cairo_surface_flush(src);
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    int dw = sw * 2;
    int dh = sh * 2;
    if (sw <= 0 || sh <= 0) return NULL;

    if (surface_has_alpha(src)) {
        cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dw, dh);
        cairo_t *cr = cairo_create(dst);
        cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
        cairo_scale(cr, 2.0, 2.0);
        cairo_set_source_surface(cr, src, 0, 0);
        cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
        cairo_paint(cr);
        cairo_destroy(cr);
        cairo_surface_flush(dst);
        return dst;
    }

    float *tmp = malloc((size_t)dw * (size_t)sh * 3u * sizeof(float));
    uint8_t *mid = malloc((size_t)dw * (size_t)dh * 3u);
    cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_RGB24, dw, dh);
    if (!tmp || !mid || cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
        free(tmp); free(mid); cairo_surface_destroy(dst);
        return NULL;
    }

    double k_even[6], k_odd[6], sum_e = 0.0, sum_o = 0.0;
    for (int j = 0; j < 6; j++) {
        int off = j - 2;
        k_even[j] = lanczos3((double)off + 0.25);
        k_odd[j]  = lanczos3((double)off - 0.25);
        sum_e += k_even[j];
        sum_o += k_odd[j];
    }

    UpscaleTask base = {0};
    base.sdata = cairo_image_surface_get_data(src);
    base.sstride = cairo_image_surface_get_stride(src);
    base.sw = sw; base.sh = sh; base.dw = dw; base.dh = dh;
    base.tmp = tmp; base.mid = mid;
    cairo_surface_flush(dst);
    base.ddata = cairo_image_surface_get_data(dst);
    base.dstride = cairo_image_surface_get_stride(dst);
    for (int j = 0; j < 6; j++) {
        base.ke[j] = (float)(k_even[j] / sum_e);
        base.ko[j] = (float)(k_odd[j] / sum_o);
    }

    int nth = 1;
    if ((int64_t)sw * (int64_t)sh >= 65536) {
        long nc = sysconf(_SC_NPROCESSORS_ONLN);
        if (nc < 2) nc = 2;
        if (nc > 8) nc = 8;
        nth = (int)nc;
    }

    run_strip_parallel(upscale_h_thread, upscale_h_strip, &base, sh, nth);
    run_strip_parallel(upscale_v_thread, upscale_v_strip, &base, sh, nth);
    free(tmp);
    run_strip_parallel(upscale_u_thread, upscale_unsharp_strip, &base, dh, nth);
    free(mid);
    cairo_surface_mark_dirty(dst);
    return dst;
}

static void box_blur_alpha_h(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    simd_box_blur_h_u8(src, dst, w, h, rad);
}

static void box_blur_alpha_v(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    simd_box_blur_v_u8(src, dst, w, h, rad);
}

static void round_rect_clip(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r <= 0.5) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    double rr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rr, y + rr, rr, -M_PI * 0.5, 0);
    cairo_arc(cr, x + w - rr, y + h - rr, rr, 0, M_PI * 0.5);
    cairo_arc(cr, x + rr, y + h - rr, rr, M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rr, y + rr, rr, M_PI, M_PI * 1.5);
    cairo_close_path(cr);
}

const char *beautify_preset_name(int preset) {
    switch (preset) {
        case BEAUTIFY_TRANSPARENT:  return "透明阴影";
        case BEAUTIFY_AURORA:       return "极光蓝紫";
        case BEAUTIFY_SUNSET:       return "落日暖橙";
        case BEAUTIFY_MINT:         return "薄荷青绿";
        case BEAUTIFY_OBSIDIAN:     return "曜石深灰";
        case BEAUTIFY_SAKURA:       return "樱花粉紫";
        case BEAUTIFY_WHITE_CARD:   return "极简白卡";
        case BEAUTIFY_MACOS_MOCKUP: return "窗口套壳";
        default:                    return "透明阴影";
    }
}

cairo_surface_t *surface_apply_shape_mask(cairo_surface_t *src, SelShape shape, int radius,
                                          const Pt *poly_pts, int poly_count) {
    if (!src) return NULL;
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    if (sw <= 0 || sh <= 0) return NULL;
    if (shape == SEL_SHAPE_RECT) return surface_clone_preserve(src);

    cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sw, sh);
    cairo_t *cr = cairo_create(dst);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    if (shape == SEL_SHAPE_ROUND_RECT) {
        round_rect_clip(cr, 0, 0, sw, sh, radius > 0 ? radius : 16);
    } else if (shape == SEL_SHAPE_ELLIPSE) {
        cairo_save(cr);
        cairo_translate(cr, sw * 0.5, sh * 0.5);
        cairo_scale(cr, sw * 0.5, sh * 0.5);
        cairo_arc(cr, 0, 0, 1.0, 0, 2.0 * M_PI);
        cairo_restore(cr);
    } else if (shape == SEL_SHAPE_FREEHAND && poly_pts && poly_count >= 3) {
        cairo_move_to(cr, poly_pts[0].x, poly_pts[0].y);
        for (int i = 1; i < poly_count; i++) cairo_line_to(cr, poly_pts[i].x, poly_pts[i].y);
        cairo_close_path(cr);
    } else {
        cairo_rectangle(cr, 0, 0, sw, sh);
    }
    cairo_clip(cr);
    cairo_set_source_surface(cr, src, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    cairo_surface_flush(dst);
    return dst;
}

cairo_surface_t *surface_apply_beautify_ex(cairo_surface_t *src, int preset, int radius,
                                           int shadow_blur, int padding, const char *watermark) {
    if (!src) return NULL;
    int sw = cairo_image_surface_get_width(src);
    int sh = cairo_image_surface_get_height(src);
    if (radius < 0) radius = 0;
    if (shadow_blur < 0) shadow_blur = 0;
    if (padding < 0) padding = 0;
    if (padding > 120) padding = 120;

    bool is_trans = (preset == BEAUTIFY_TRANSPARENT);
    bool is_mockup = (preset == BEAUTIFY_MACOS_MOCKUP);
    int title_h = is_mockup ? 32 : 0;
    int pad = is_trans ? (shadow_blur > 0 ? shadow_blur + 8 : 0)
                       : (padding > shadow_blur + 8 ? padding : shadow_blur + 12);
    int card_w = sw;
    int card_h = sh + title_h;
    int dw = card_w + pad * 2;
    int dh = card_h + pad * 2;

    cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, dw, dh);
    if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(dst);
        return NULL;
    }
    cairo_t *cr = cairo_create(dst);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    if (is_trans) {
        cairo_set_source_rgba(cr, 0, 0, 0, 0);
        cairo_paint(cr);
    } else {
        cairo_pattern_t *bg = cairo_pattern_create_linear(0, 0, dw, dh);
        switch (preset) {
            case BEAUTIFY_AURORA:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.22, 0.36, 0.88);
                cairo_pattern_add_color_stop_rgb(bg, 0.5, 0.45, 0.28, 0.85);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.14, 0.68, 0.88);
                break;
            case BEAUTIFY_SUNSET:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.99, 0.54, 0.30);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.90, 0.24, 0.45);
                break;
            case BEAUTIFY_MINT:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.72, 0.96, 0.88);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.26, 0.76, 0.82);
                break;
            case BEAUTIFY_OBSIDIAN:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.10, 0.12, 0.17);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.22, 0.25, 0.33);
                break;
            case BEAUTIFY_SAKURA:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.98, 0.82, 0.90);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.76, 0.70, 0.96);
                break;
            case BEAUTIFY_WHITE_CARD:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.96, 0.97, 0.99);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.90, 0.92, 0.96);
                break;
            case BEAUTIFY_MACOS_MOCKUP:
            default:
                cairo_pattern_add_color_stop_rgb(bg, 0.0, 0.84, 0.88, 0.96);
                cairo_pattern_add_color_stop_rgb(bg, 1.0, 0.74, 0.80, 0.92);
                break;
        }
        cairo_set_source(cr, bg);
        cairo_paint(cr);
        cairo_pattern_destroy(bg);
    }
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    /* 3-pass separable Gaussian drop shadow */
    if (shadow_blur > 0) {
        cairo_surface_t *mask = cairo_image_surface_create(CAIRO_FORMAT_A8, dw, dh);
        cairo_t *mc = cairo_create(mask);
        cairo_set_source_rgba(mc, 0, 0, 0, 0);
        cairo_set_operator(mc, CAIRO_OPERATOR_SOURCE);
        cairo_paint(mc);
        cairo_set_source_rgba(mc, 0, 0, 0, is_mockup ? 0.50 : 0.46);
        round_rect_clip(mc, pad, pad + shadow_blur / 3.5, card_w, card_h, (double)radius);
        cairo_fill(mc);
        cairo_destroy(mc);
        cairo_surface_flush(mask);

        int mstride = cairo_image_surface_get_stride(mask);
        uint8_t *mdata = cairo_image_surface_get_data(mask);
        uint8_t *a1 = malloc((size_t)dw * (size_t)dh);
        uint8_t *a2 = malloc((size_t)dw * (size_t)dh);
        if (a1 && a2) {
            for (int y = 0; y < dh; y++) {
                memcpy(a1 + (size_t)y * (size_t)dw, mdata + (size_t)y * (size_t)mstride, (size_t)dw);
            }
            int br = shadow_blur / 3;
            if (br < 2) br = 2;
            for (int pass = 0; pass < 3; pass++) {
                box_blur_alpha_h(a1, a2, dw, dh, br);
                box_blur_alpha_v(a2, a1, dw, dh, br);
            }
            for (int y = 0; y < dh; y++) {
                memcpy(mdata + (size_t)y * (size_t)mstride, a1 + (size_t)y * (size_t)dw, (size_t)dw);
            }
            cairo_surface_mark_dirty(mask);
            cairo_set_source_rgba(cr, 0, 0, 0, 1.0);
            cairo_mask_surface(cr, mask, 0, 0);
        }
        free(a1); free(a2);
        cairo_surface_destroy(mask);
    }

    /* Rounded-rectangle clipped card (+ optional macOS-style window title bar) */
    cairo_save(cr);
    round_rect_clip(cr, pad, pad, card_w, card_h, (double)radius);
    cairo_clip(cr);

    if (is_mockup) {
        cairo_set_source_rgb(cr, 0.16, 0.18, 0.23);
        cairo_rectangle(cr, pad, pad, card_w, title_h);
        cairo_fill(cr);
        /* Traffic-light dots */
        static const double dcols[3][3] = {
            {0.99, 0.37, 0.34}, {0.99, 0.74, 0.18}, {0.16, 0.79, 0.25}
        };
        for (int i = 0; i < 3; i++) {
            cairo_set_source_rgb(cr, dcols[i][0], dcols[i][1], dcols[i][2]);
            cairo_arc(cr, pad + 18 + i * 20, pad + title_h * 0.5, 5.5, 0, 2.0 * M_PI);
            cairo_fill(cr);
        }
        cairo_set_source_rgba(cr, 1, 1, 1, 0.08);
        cairo_set_line_width(cr, 1.0);
        cairo_move_to(cr, pad, pad + title_h - 0.5);
        cairo_line_to(cr, pad + card_w, pad + title_h - 0.5);
        cairo_stroke(cr);
    }

    cairo_set_source_surface(cr, src, pad, pad + title_h);
    cairo_paint(cr);
    cairo_restore(cr);

    /* Subtle inner highlight border */
    round_rect_clip(cr, pad + 0.5, pad + 0.5, card_w - 1.0, card_h - 1.0, (double)radius);
    cairo_set_source_rgba(cr, 1, 1, 1, is_mockup ? 0.22 : 0.32);
    cairo_set_line_width(cr, 1.0);
    cairo_stroke(cr);

    /* Optional subtle corner watermark */
    if (watermark && *watermark) {
        PangoLayout *lo = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Noto Sans CJK SC 12");
        pango_layout_set_font_description(lo, fd);
        pango_layout_set_text(lo, watermark, -1);
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(lo, &tw, &th);
        int wx = dw - tw - (is_trans ? 12 : 16);
        int wy = dh - th - (is_trans ? 10 : 12);
        cairo_move_to(cr, wx + 1, wy + 1);
        cairo_set_source_rgba(cr, 0, 0, 0, 0.35);
        pango_cairo_show_layout(cr, lo);
        cairo_move_to(cr, wx, wy);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.58);
        pango_cairo_show_layout(cr, lo);
        pango_font_description_free(fd);
        g_object_unref(lo);
    }

    cairo_destroy(cr);
    cairo_surface_flush(dst);
    return dst;
}

cairo_surface_t *surface_apply_beautify(cairo_surface_t *src, int radius, int shadow_blur,
                                        bool transparent_bg) {
    int preset = transparent_bg ? BEAUTIFY_TRANSPARENT : BEAUTIFY_WHITE_CARD;
    return surface_apply_beautify_ex(src, preset, radius, shadow_blur,
                                     shadow_blur > 0 ? shadow_blur + 12 : 18, NULL);
}

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    bool oom;
} MemWriter;

static void png_mem_write_cb(png_structp png_ptr, png_bytep data, png_size_t length) {
    MemWriter *mw = (MemWriter *)png_get_io_ptr(png_ptr);
    if (mw->oom) return;
    if (mw->len + length > mw->cap) {
        size_t ncap = mw->cap ? mw->cap * 2 : 65536;
        while (ncap < mw->len + length) ncap *= 2;
        uint8_t *nb = realloc(mw->buf, ncap);
        if (!nb) {
            mw->oom = true;
            png_error(png_ptr, "out of memory");
            return;
        }
        mw->buf = nb;
        mw->cap = ncap;
    }
    memcpy(mw->buf + mw->len, data, length);
    mw->len += length;
}

static void png_mem_flush_cb(png_structp png_ptr) { (void)png_ptr; }

static bool write_png_common(png_structp png_ptr, png_infop info_ptr,
                             cairo_surface_t *surf, int compression_level, int dpi) {
    if (compression_level < 0) compression_level = 0;
    if (compression_level > 9) compression_level = 9;
    if (dpi <= 0) dpi = 96;

    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    bool rgba = surface_has_alpha(surf);
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);

    int ch = rgba ? 4 : 3;
    uint8_t *row_out = malloc((size_t)w * (size_t)ch);
    if (!row_out) return false;

    png_set_compression_level(png_ptr, compression_level);
    if (compression_level == 0) png_set_filter(png_ptr, 0, PNG_FILTER_NONE);
    else if (compression_level <= 3) png_set_filter(png_ptr, 0, PNG_FILTER_SUB);
    else png_set_filter(png_ptr, 0, PNG_FILTER_SUB | PNG_FILTER_UP);
    png_set_IHDR(png_ptr, info_ptr, (png_uint_32)w, (png_uint_32)h, 8,
                 rgba ? PNG_COLOR_TYPE_RGBA : PNG_COLOR_TYPE_RGB,
                 PNG_INTERLACE_NONE,
                 PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_set_sRGB(png_ptr, info_ptr, PNG_sRGB_INTENT_PERCEPTUAL);
    png_uint_32 ppm = (png_uint_32)((double)dpi / 0.0254 + 0.5);
    png_set_pHYs(png_ptr, info_ptr, ppm, ppm, PNG_RESOLUTION_METER);
    png_write_info(png_ptr, info_ptr);

    for (int y = 0; y < h; y++) {
        const uint32_t *src = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        if (rgba) simd_bgra_unpremul_rgba(src, row_out, w);
        else simd_bgra_to_rgb24(src, row_out, w);
        png_write_row(png_ptr, row_out);
    }

    png_write_end(png_ptr, NULL);
    free(row_out);
    return true;
}

bool png_save_surface(cairo_surface_t *surf, const char *path, int compression_level, int dpi) {
    if (!surf || !path || !*path) return false;
    char tmp_path[PATH_MAX + 16];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path);
    FILE *fp = fopen(tmp_path, "wb");
    if (!fp) return false;

    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) { fclose(fp); unlink(tmp_path); return false; }
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) { png_destroy_write_struct(&png_ptr, NULL); fclose(fp); unlink(tmp_path); return false; }
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        fclose(fp); unlink(tmp_path); return false;
    }

    png_init_io(png_ptr, fp);
    bool ok = write_png_common(png_ptr, info_ptr, surf, compression_level, dpi);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if (fflush(fp) != 0 || fclose(fp) != 0 || !ok) { unlink(tmp_path); return false; }
    if (rename(tmp_path, path) != 0) { unlink(tmp_path); return false; }
    return true;
}

uint8_t *png_encode_memory(cairo_surface_t *surf, int compression_level, int dpi, size_t *out_len) {
    if (!surf || !out_len) return NULL;
    *out_len = 0;

    png_structp png_ptr = png_create_write_struct(PNG_LIBPNG_VER_STRING, NULL, NULL, NULL);
    if (!png_ptr) return NULL;
    png_infop info_ptr = png_create_info_struct(png_ptr);
    if (!info_ptr) { png_destroy_write_struct(&png_ptr, NULL); return NULL; }

    MemWriter mw = {NULL, 0, 0, false};
    if (setjmp(png_jmpbuf(png_ptr))) {
        png_destroy_write_struct(&png_ptr, &info_ptr);
        free(mw.buf);
        return NULL;
    }
    png_set_write_fn(png_ptr, &mw, png_mem_write_cb, png_mem_flush_cb);
    bool ok = write_png_common(png_ptr, info_ptr, surf, compression_level, dpi);
    png_destroy_write_struct(&png_ptr, &info_ptr);
    if (!ok || mw.oom) { free(mw.buf); return NULL; }
    *out_len = mw.len;
    return mw.buf;
}

cairo_surface_t *png_load_file(const char *path) {
    if (!path || !*path) return NULL;
    GError *err = NULL;
    GdkPixbuf *pb = gdk_pixbuf_new_from_file(path, &err);
    if (!pb) { if (err) g_error_free(err); return NULL; }
    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    bool alpha = gdk_pixbuf_get_has_alpha(pb);
    cairo_surface_t *surf = cairo_image_surface_create(
        alpha ? CAIRO_FORMAT_ARGB32 : CAIRO_FORMAT_RGB24, w, h);
    cairo_t *cr = cairo_create(surf);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    gdk_cairo_set_source_pixbuf(cr, pb, 0, 0);
    cairo_paint(cr);
    cairo_destroy(cr);
    g_object_unref(pb);
    cairo_surface_flush(surf);
    return surf;
}

static const char *detect_fmt_from_ext(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "png";
    if (strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0) return "jpg";
    if (strcasecmp(dot, ".webp") == 0) return "webp";
    if (strcasecmp(dot, ".avif") == 0) return "avif";
    if (strcasecmp(dot, ".bmp") == 0) return "bmp";
    if (strcasecmp(dot, ".pdf") == 0) return "pdf";
    if (strcasecmp(dot, ".svg") == 0) return "svg";
    return "png";
}

bool image_save_svg_annotated(cairo_surface_t *base_surf, const AnnotList *list, const char *path) {
    if (!base_surf || !path || !*path) return false;
    int w = cairo_image_surface_get_width(base_surf);
    int h = cairo_image_surface_get_height(base_surf);
    if (w <= 0 || h <= 0) return false;
    cairo_surface_t *svg = cairo_svg_surface_create(path, (double)w, (double)h);
    if (cairo_surface_status(svg) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(svg);
        return false;
    }
    cairo_t *cr = cairo_create(svg);
    cairo_set_source_surface(cr, base_surf, 0, 0);
    cairo_paint(cr);
    if (list && list->count > 0) {
        annot_render_all(cr, base_surf, list, 0.0, 0.0);
    }
    cairo_destroy(cr);
    cairo_status_t st = cairo_surface_status(svg);
    cairo_surface_finish(svg);
    cairo_surface_destroy(svg);
    return st == CAIRO_STATUS_SUCCESS;
}

bool image_save_multipage_pdf(cairo_surface_t **pages, int count, const char *path, int dpi) {
    if (!pages || count <= 0 || !path || !*path) return false;
    if (dpi <= 0) dpi = 96;
    double scale = 72.0 / (double)dpi;
    int w0 = cairo_image_surface_get_width(pages[0]);
    int h0 = cairo_image_surface_get_height(pages[0]);
    cairo_surface_t *pdf = cairo_pdf_surface_create(path, w0 * scale, h0 * scale);
    if (cairo_surface_status(pdf) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(pdf);
        return false;
    }
    cairo_t *cr = cairo_create(pdf);
    for (int i = 0; i < count; i++) {
        if (!pages[i]) continue;
        int w = cairo_image_surface_get_width(pages[i]);
        int h = cairo_image_surface_get_height(pages[i]);
        cairo_pdf_surface_set_size(pdf, w * scale, h * scale);
        cairo_save(cr);
        cairo_scale(cr, scale, scale);
        cairo_set_source_surface(cr, pages[i], 0, 0);
        cairo_paint(cr);
        cairo_restore(cr);
        cairo_show_page(cr);
    }
    cairo_destroy(cr);
    cairo_status_t st = cairo_surface_status(pdf);
    cairo_surface_finish(pdf);
    cairo_surface_destroy(pdf);
    return st == CAIRO_STATUS_SUCCESS;
}

bool image_save_surface(cairo_surface_t *surf, const char *path, const char *fmt,
                        int quality, int png_level, int dpi) {
    if (!surf || !path || !*path) return false;
    if (!fmt || !*fmt) fmt = detect_fmt_from_ext(path);
    if (dpi <= 0) dpi = 96;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;

    if (strcasecmp(fmt, "png") == 0) {
        return png_save_surface(surf, path, png_level, dpi);
    }
    if (strcasecmp(fmt, "pdf") == 0) {
        cairo_surface_t *pages[1] = { surf };
        return image_save_multipage_pdf(pages, 1, path, dpi);
    }
    if (strcasecmp(fmt, "svg") == 0) {
        return image_save_svg_annotated(surf, NULL, path);
    }

    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    bool is_jpg = (strcasecmp(fmt, "jpg") == 0 || strcasecmp(fmt, "jpeg") == 0);
    cairo_surface_t *src = is_jpg ? surface_clone_rgb24(surf) : surface_clone_preserve(surf);
    if (!src) return false;
    cairo_surface_flush(src);

    GdkPixbuf *pb = gdk_pixbuf_get_from_surface(src, 0, 0, w, h);
    cairo_surface_destroy(src);
    if (!pb) return false;

    GError *err = NULL;
    char qbuf[16];
    snprintf(qbuf, sizeof(qbuf), "%d", quality);
    gboolean ok = FALSE;
    if (is_jpg) {
        ok = gdk_pixbuf_save(pb, path, "jpeg", &err, "quality", qbuf, NULL);
    } else if (strcasecmp(fmt, "webp") == 0) {
        ok = gdk_pixbuf_save(pb, path, "webp", &err, "quality", qbuf, NULL);
    } else if (strcasecmp(fmt, "avif") == 0) {
        ok = gdk_pixbuf_save(pb, path, "avif", &err, "quality", qbuf, NULL);
    } else if (strcasecmp(fmt, "bmp") == 0) {
        ok = gdk_pixbuf_save(pb, path, "bmp", &err, NULL);
    } else {
        ok = gdk_pixbuf_save(pb, path, "png", &err, NULL);
    }
    if (err) g_error_free(err);
    g_object_unref(pb);
    return ok ? true : false;
}

void expand_filename_template(char *buf, size_t sz, const char *dir, const char *tpl,
                              int w, int h, const char *ext) {
    if (!tpl || !*tpl) tpl = "Sholuna_%Y%m%d_%H%M%S";
    if (!ext || !*ext) ext = "png";
    time_t now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    char stem[256];
    size_t sp = 0;
    for (const char *p = tpl; *p && sp + 24 < sizeof(stem); p++) {
        if (*p == '%' && p[1]) {
            p++;
            switch (*p) {
                case 'Y': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%04d", tm_buf.tm_year + 1900); break;
                case 'm': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%02d", tm_buf.tm_mon + 1); break;
                case 'd': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%02d", tm_buf.tm_mday); break;
                case 'H': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%02d", tm_buf.tm_hour); break;
                case 'M': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%02d", tm_buf.tm_min); break;
                case 'S': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%02d", tm_buf.tm_sec); break;
                case 'W': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%d", w); break;
                case 'h': sp += (size_t)snprintf(stem + sp, sizeof(stem) - sp, "%d", h); break;
                case '%': stem[sp++] = '%'; break;
                default:  stem[sp++] = *p; break;
            }
        } else if (*p == '/' || *p == '\\') {
            stem[sp++] = '_';
        } else {
            stem[sp++] = *p;
        }
    }
    stem[sp] = '\0';
    if (!stem[0]) snprintf(stem, sizeof(stem), "Sholuna");
    snprintf(buf, sz, "%s/%s.%s", dir, stem, ext);
    struct stat st;
    if (stat(buf, &st) == 0) {
        for (int i = 1; i < 1000; i++) {
            snprintf(buf, sz, "%s/%s_%d.%s", dir, stem, i, ext);
            if (stat(buf, &st) != 0) break;
        }
    }
}

void make_screenshot_path(char *buf, size_t sz, const char *dir, const char *prefix, const char *ext) {
    if ((!prefix || strcmp(prefix, "Sholuna") == 0) && g_app.cfg.filename_tpl[0]) {
        expand_filename_template(buf, sz, dir, g_app.cfg.filename_tpl, 0, 0, ext);
        return;
    }
    time_t now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    char ts[32];
    strftime(ts, sizeof(ts), "%Y%m%d_%H%M%S", &tm_buf);
    snprintf(buf, sz, "%s/%s_%s.%s", dir, prefix, ts, ext);
    struct stat st;
    if (stat(buf, &st) == 0) {
        for (int i = 1; i < 1000; i++) {
            snprintf(buf, sz, "%s/%s_%s_%d.%s", dir, prefix, ts, i, ext);
            if (stat(buf, &st) != 0) break;
        }
    }
}

void format_size_human(int64_t bytes, char *buf, size_t sz) {
    if (bytes < 1024) {
        snprintf(buf, sz, "%lld B", (long long)bytes);
    } else if (bytes < 1024 * 1024) {
        snprintf(buf, sz, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(buf, sz, "%.2f MB", (double)bytes / (1024.0 * 1024.0));
    }
}
