#include "sholuna.h"

#include <stdlib.h>
#include <string.h>

static uint32_t g_unpremul_lut[256];
static bool g_unpremul_ready = false;

static void ensure_unpremul_lut(void) {
    if (g_unpremul_ready) return;
    g_unpremul_lut[0] = 0;
    for (int a = 1; a < 255; a++) {
        g_unpremul_lut[a] = (255u << 16) / (uint32_t)a;
    }
    g_unpremul_lut[255] = 65536u;
    g_unpremul_ready = true;
}

static inline uint32_t div_rcp_q16(int win) {
    if (win <= 1) return 65536u;
    return (65536u + (uint32_t)(win - 1)) / (uint32_t)win;
}

static inline uint8_t clamp_u8_u32(uint32_t v) {
    return v > 255u ? 255u : (uint8_t)v;
}

#if defined(__x86_64__) && defined(__GNUC__)
#include <immintrin.h>

bool simd_has_avx2(void) {
    static int s_cached = -1;
    if (s_cached < 0) s_cached = __builtin_cpu_supports("avx2") ? 1 : 0;
    return s_cached == 1;
}

__attribute__((target("avx2")))
static uint64_t row_sad_u8_avx2(const uint8_t *a, const uint8_t *b, int len) {
    int i = 0;
    __m256i acc = _mm256_setzero_si256();
    for (; i + 32 <= len; i += 32) {
        __m256i va = _mm256_loadu_si256((const __m256i *)(a + i));
        __m256i vb = _mm256_loadu_si256((const __m256i *)(b + i));
        acc = _mm256_add_epi64(acc, _mm256_sad_epu8(va, vb));
    }
    uint64_t lanes[4];
    _mm256_storeu_si256((__m256i *)lanes, acc);
    uint64_t sum = lanes[0] + lanes[1] + lanes[2] + lanes[3];
    for (; i < len; i++) {
        int d = (int)a[i] - (int)b[i];
        sum += (uint64_t)(d < 0 ? -d : d);
    }
    return sum;
}

__attribute__((target("avx2")))
static void rgb24_to_gray_avx2(const uint8_t *rgb, uint8_t *gray, size_t pixels) {
    const __m128i mr = _mm_setr_epi8(0, -1, 3, -1, 6, -1, 9, -1, 12, -1, -1, -1, -1, -1, -1, -1);
    const __m128i mg = _mm_setr_epi8(1, -1, 4, -1, 7, -1, 10, -1, 13, -1, -1, -1, -1, -1, -1, -1);
    const __m128i mb = _mm_setr_epi8(2, -1, 5, -1, 8, -1, 11, -1, 14, -1, -1, -1, -1, -1, -1, -1);
    const __m128i mr2 = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 0, -1, 3, -1, 6, -1);
    const __m128i mg2 = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 1, -1, 4, -1, 7, -1);
    const __m128i mb2 = _mm_setr_epi8(-1, -1, -1, -1, -1, -1, -1, -1, -1, -1, 2, -1, 5, -1, 8, -1);
    const __m128i w77 = _mm_set1_epi16(77);
    const __m128i w150 = _mm_set1_epi16(150);
    const __m128i w29 = _mm_set1_epi16(29);

    size_t i = 0;
    for (; i + 8 <= pixels; i += 8) {
        const uint8_t *p = rgb + i * 3u;
        __m128i c0 = _mm_loadu_si128((const __m128i *)p);         /* bytes 0..15 (5 px + R5) */
        __m128i c1 = _mm_loadl_epi64((const __m128i *)(p + 15));  /* bytes 15..22 */
        /* Put byte 23 cleanly: pixel 7 B is at p[23] */
        c1 = _mm_insert_epi8(c1, (int)p[23], 8);

        __m128i vr = _mm_or_si128(_mm_shuffle_epi8(c0, mr), _mm_shuffle_epi8(c1, mr2));
        __m128i vg = _mm_or_si128(_mm_shuffle_epi8(c0, mg), _mm_shuffle_epi8(c1, mg2));
        __m128i vb = _mm_or_si128(_mm_shuffle_epi8(c0, mb), _mm_shuffle_epi8(c1, mb2));

        __m128i sum = _mm_add_epi16(_mm_add_epi16(_mm_mullo_epi16(vr, w77),
                                                  _mm_mullo_epi16(vg, w150)),
                                    _mm_mullo_epi16(vb, w29));
        sum = _mm_srli_epi16(sum, 8);
        __m128i out = _mm_packus_epi16(sum, sum);
        _mm_storel_epi64((__m128i *)(gray + i), out);
    }
    for (; i < pixels; i++) {
        const uint8_t *p = rgb + i * 3u;
        gray[i] = (uint8_t)(((unsigned)p[0] * 77u + (unsigned)p[1] * 150u + (unsigned)p[2] * 29u) >> 8);
    }
}

__attribute__((target("avx2")))
static void bgrx_to_rgb24_opaque_avx2(const uint8_t *src, uint8_t *dst, int w, int h,
                                      int src_stride, int dst_stride) {
    const __m256i amask = _mm256_set1_epi32((int)0xFF000000u);
    for (int y = 0; y < h; y++) {
        const uint32_t *sr = (const uint32_t *)(src + (size_t)y * (size_t)src_stride);
        uint32_t *dr = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride);
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            __m256i v = _mm256_loadu_si256((const __m256i *)(sr + x));
            _mm256_storeu_si256((__m256i *)(dr + x), _mm256_or_si256(v, amask));
        }
        for (; x < w; x++) dr[x] = sr[x] | 0xFF000000u;
    }
}

__attribute__((target("avx2")))
static void bgra_to_rgb24_avx2(const uint32_t *src, uint8_t *dst, int w) {
    const __m128i shuf = _mm_setr_epi8(2, 1, 0, 6, 5, 4, 10, 9, 8, 14, 13, 12, -1, -1, -1, -1);
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(src + x));
        __m128i lo = _mm_shuffle_epi8(_mm256_castsi256_si128(v), shuf);
        __m128i hi = _mm_shuffle_epi8(_mm256_extracti128_si256(v, 1), shuf);
        uint8_t *d = dst + (size_t)x * 3u;
        _mm_storeu_si128((__m128i *)d, lo);
        _mm_storel_epi64((__m128i *)(d + 12), hi);
        int tail = _mm_extract_epi32(hi, 2);
        memcpy(d + 20, &tail, 4);
    }
    for (; x < w; x++) {
        uint32_t px = src[x];
        uint8_t *d = dst + (size_t)x * 3u;
        d[0] = (uint8_t)((px >> 16) & 0xFFu);
        d[1] = (uint8_t)((px >> 8) & 0xFFu);
        d[2] = (uint8_t)(px & 0xFFu);
    }
}

__attribute__((target("avx2")))
static void bgra_to_gray_avx2(const uint32_t *src, uint8_t *dst, int w) {
    const __m256i mff = _mm256_set1_epi32(0xFF);
    const __m256i w77 = _mm256_set1_epi32(77);
    const __m256i w150 = _mm256_set1_epi32(150);
    const __m256i w29 = _mm256_set1_epi32(29);
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(src + x));
        __m256i b = _mm256_and_si256(v, mff);
        __m256i g = _mm256_and_si256(_mm256_srli_epi32(v, 8), mff);
        __m256i r = _mm256_and_si256(_mm256_srli_epi32(v, 16), mff);
        __m256i sum = _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(r, w77),
                                                        _mm256_mullo_epi32(g, w150)),
                                       _mm256_mullo_epi32(b, w29));
        sum = _mm256_srli_epi32(sum, 8);
        __m256i p16 = _mm256_packus_epi32(sum, sum);
        __m128i lo = _mm256_castsi256_si128(p16);
        __m128i hi = _mm256_extracti128_si256(p16, 1);
        __m128i p8 = _mm_packus_epi16(_mm_unpacklo_epi64(lo, hi), _mm_setzero_si128());
        _mm_storel_epi64((__m128i *)(dst + x), p8);
    }
    for (; x < w; x++) {
        uint32_t px = src[x];
        dst[x] = (uint8_t)((((px >> 16) & 0xFFu) * 77u + ((px >> 8) & 0xFFu) * 150u +
                            (px & 0xFFu) * 29u) >> 8);
    }
}

__attribute__((target("avx2")))
static void bgra_unpremul_rgba_avx2(const uint32_t *src, uint8_t *dst, int w) {
    ensure_unpremul_lut();
    const __m256i amask = _mm256_set1_epi32((int)0xFF000000u);
    const __m256i shuf = _mm256_setr_epi8(
        2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15,
        2, 1, 0, 3, 6, 5, 4, 7, 10, 9, 8, 11, 14, 13, 12, 15);
    int x = 0;
    for (; x + 8 <= w; x += 8) {
        __m256i v = _mm256_loadu_si256((const __m256i *)(src + x));
        if (_mm256_testc_si256(v, amask)) {
            _mm256_storeu_si256((__m256i *)(dst + (size_t)x * 4u), _mm256_shuffle_epi8(v, shuf));
        } else if (_mm256_testz_si256(v, amask)) {
            _mm256_storeu_si256((__m256i *)(dst + (size_t)x * 4u), _mm256_setzero_si256());
        } else {
            for (int k = 0; k < 8; k++) {
                uint32_t px = src[x + k];
                uint32_t a = (px >> 24) & 0xFFu;
                uint8_t *d = dst + (size_t)(x + k) * 4u;
                if (a == 255u) {
                    d[0] = (uint8_t)((px >> 16) & 0xFFu);
                    d[1] = (uint8_t)((px >> 8) & 0xFFu);
                    d[2] = (uint8_t)(px & 0xFFu);
                    d[3] = 255u;
                } else if (a == 0u) {
                    d[0] = d[1] = d[2] = d[3] = 0;
                } else {
                    uint32_t inv = g_unpremul_lut[a];
                    uint32_t r = (((px >> 16) & 0xFFu) * inv + 32768u) >> 16;
                    uint32_t g = (((px >> 8) & 0xFFu) * inv + 32768u) >> 16;
                    uint32_t b = ((px & 0xFFu) * inv + 32768u) >> 16;
                    d[0] = clamp_u8_u32(r);
                    d[1] = clamp_u8_u32(g);
                    d[2] = clamp_u8_u32(b);
                    d[3] = (uint8_t)a;
                }
            }
        }
    }
    for (; x < w; x++) {
        uint32_t px = src[x];
        uint32_t a = (px >> 24) & 0xFFu;
        uint8_t *d = dst + (size_t)x * 4u;
        if (a == 255u) {
            d[0] = (uint8_t)((px >> 16) & 0xFFu);
            d[1] = (uint8_t)((px >> 8) & 0xFFu);
            d[2] = (uint8_t)(px & 0xFFu);
            d[3] = 255u;
        } else if (a == 0u) {
            d[0] = d[1] = d[2] = d[3] = 0;
        } else {
            uint32_t inv = g_unpremul_lut[a];
            uint32_t r = (((px >> 16) & 0xFFu) * inv + 32768u) >> 16;
            uint32_t g = (((px >> 8) & 0xFFu) * inv + 32768u) >> 16;
            uint32_t b = ((px & 0xFFu) * inv + 32768u) >> 16;
            d[0] = clamp_u8_u32(r);
            d[1] = clamp_u8_u32(g);
            d[2] = clamp_u8_u32(b);
            d[3] = (uint8_t)a;
        }
    }
}

__attribute__((target("avx2")))
static void darken_rgb24_avx2(const uint8_t *src, uint8_t *dst, int w, int h,
                              int src_stride, int dst_stride,
                              uint8_t bg_r, uint8_t bg_g, uint8_t bg_b, int alpha_256) {
    int inv = 256 - alpha_256;
    __m256i vinv = _mm256_set1_epi16((short)inv);
    __m256i vzero = _mm256_setzero_si256();
    __m256i vbg = _mm256_setr_epi16(
        (short)(bg_b * alpha_256), (short)(bg_g * alpha_256), (short)(bg_r * alpha_256), 0,
        (short)(bg_b * alpha_256), (short)(bg_g * alpha_256), (short)(bg_r * alpha_256), 0,
        (short)(bg_b * alpha_256), (short)(bg_g * alpha_256), (short)(bg_r * alpha_256), 0,
        (short)(bg_b * alpha_256), (short)(bg_g * alpha_256), (short)(bg_r * alpha_256), 0);
    __m256i amask = _mm256_set1_epi32((int)0xFF000000u);

    for (int y = 0; y < h; y++) {
        const uint32_t *sr = (const uint32_t *)(src + (size_t)y * (size_t)src_stride);
        uint32_t *dr = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride);
        int x = 0;
        for (; x + 8 <= w; x += 8) {
            __m256i v = _mm256_loadu_si256((const __m256i *)(sr + x));
            __m256i lo = _mm256_unpacklo_epi8(v, vzero);
            __m256i hi = _mm256_unpackhi_epi8(v, vzero);
            lo = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(lo, vinv), vbg), 8);
            hi = _mm256_srli_epi16(_mm256_add_epi16(_mm256_mullo_epi16(hi, vinv), vbg), 8);
            __m256i out = _mm256_or_si256(_mm256_packus_epi16(lo, hi), amask);
            _mm256_storeu_si256((__m256i *)(dr + x), out);
        }
        for (; x < w; x++) {
            uint32_t px = sr[x];
            uint32_t r = ((((px >> 16) & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_r * alpha_256)) >> 8;
            uint32_t g = ((((px >> 8) & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_g * alpha_256)) >> 8;
            uint32_t b = (((px & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_b * alpha_256)) >> 8;
            dr[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

__attribute__((target("avx2")))
static void box_blur_v_row_step_avx2(int32_t *col_sum, const uint8_t *r_add,
                                     const uint8_t *r_sub, uint8_t *dst,
                                     int len, uint32_t mul) {
    __m256i vmul = _mm256_set1_epi32((int)mul);
    int i = 0;
    for (; i + 8 <= len; i += 8) {
        __m256i s = _mm256_loadu_si256((const __m256i *)(col_sum + i));
        __m256i prod = _mm256_srli_epi32(_mm256_mullo_epi32(s, vmul), 16);
        __m256i p16 = _mm256_packus_epi32(prod, prod);
        __m128i p8 = _mm_packus_epi16(
            _mm_unpacklo_epi64(_mm256_castsi256_si128(p16),
                               _mm256_extracti128_si256(p16, 1)),
            _mm_setzero_si128());
        _mm_storel_epi64((__m128i *)(dst + i), p8);

        if (r_add) {
            __m256i va = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(r_add + i)));
            __m256i vs = _mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(r_sub + i)));
            s = _mm256_add_epi32(s, _mm256_sub_epi32(va, vs));
            _mm256_storeu_si256((__m256i *)(col_sum + i), s);
        }
    }
    for (; i < len; i++) {
        dst[i] = clamp_u8_u32(((uint32_t)col_sum[i] * mul) >> 16);
        if (r_add) col_sum[i] += (int32_t)r_add[i] - (int32_t)r_sub[i];
    }
}

__attribute__((target("avx2")))
static void extract_edge_mask_row_avx2(const uint8_t *gp, const uint8_t *gc,
                                       const uint8_t *gn, uint8_t *mask,
                                       int w, int thresh) {
    if (w <= 0) return;
    mask[0] = 0;
    if (w == 1) return;
    mask[w - 1] = 0;
    uint8_t tm1 = thresh > 0 ? (uint8_t)(thresh - 1) : 0;
    __m256i vt = _mm256_set1_epi8((char)tm1);
    __m256i vz = _mm256_setzero_si256();
    int x = 1;
    for (; x + 32 <= w - 1; x += 32) {
        __m256i l = _mm256_loadu_si256((const __m256i *)(gc + x - 1));
        __m256i r = _mm256_loadu_si256((const __m256i *)(gc + x + 1));
        __m256i t = _mm256_loadu_si256((const __m256i *)(gp + x));
        __m256i b = _mm256_loadu_si256((const __m256i *)(gn + x));
        __m256i gx = _mm256_or_si256(_mm256_subs_epu8(r, l), _mm256_subs_epu8(l, r));
        __m256i gy = _mm256_or_si256(_mm256_subs_epu8(b, t), _mm256_subs_epu8(t, b));
        __m256i mx = _mm256_max_epu8(gx, gy);
        __m256i out = thresh <= 0
            ? _mm256_set1_epi8((char)0xFF)
            : _mm256_andnot_si256(_mm256_cmpeq_epi8(_mm256_subs_epu8(mx, vt), vz),
                                  _mm256_set1_epi8((char)0xFF));
        _mm256_storeu_si256((__m256i *)(mask + x), out);
    }
    for (; x < w - 1; x++) {
        int gx = abs((int)gc[x + 1] - (int)gc[x - 1]);
        int gy = abs((int)gn[x] - (int)gp[x]);
        mask[x] = (gx >= thresh || gy >= thresh) ? 255 : 0;
    }
}

__attribute__((target("avx2")))
static void match_gray_masked_avx2(const uint8_t *g1, const uint8_t *m1,
                                   const uint8_t *g2, const uint8_t *m2,
                                   int len, int thresh,
                                   uint64_t *out_compared, uint64_t *out_mismatch) {
    uint64_t cmp_tot = 0, mis_tot = 0;
    __m256i vz = _mm256_setzero_si256();
    __m256i vt = _mm256_set1_epi8((char)(uint8_t)thresh);
    int x = 0;
    for (; x + 32 <= len; x += 32) {
        __m256i vm = _mm256_or_si256(_mm256_loadu_si256((const __m256i *)(m1 + x)),
                                     _mm256_loadu_si256((const __m256i *)(m2 + x)));
        uint32_t cm = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(vm, vz));
        if (!cm) continue;
        __m256i v1 = _mm256_loadu_si256((const __m256i *)(g1 + x));
        __m256i v2 = _mm256_loadu_si256((const __m256i *)(g2 + x));
        __m256i ad = _mm256_or_si256(_mm256_subs_epu8(v1, v2), _mm256_subs_epu8(v2, v1));
        uint32_t dm = (uint32_t)~_mm256_movemask_epi8(
            _mm256_cmpeq_epi8(_mm256_subs_epu8(ad, vt), vz));
        cmp_tot += (uint64_t)__builtin_popcount(cm);
        mis_tot += (uint64_t)__builtin_popcount(cm & dm);
    }
    for (; x < len; x++) {
        if (m1[x] | m2[x]) {
            cmp_tot++;
            int d = (int)g1[x] - (int)g2[x];
            if (d > thresh || d < -thresh) mis_tot++;
        }
    }
    *out_compared += cmp_tot;
    *out_mismatch += mis_tot;
}

__attribute__((target("avx2")))
static size_t diff_row_bgra_avx2(const uint32_t *a, const uint32_t *b, uint32_t *heat_out,
                                 int w, int thresh, int *out_first_x, int *out_last_x) {
    if (thresh < 0) thresh = 0;
    if (thresh > 255) thresh = 255;
    __m256i vthr = _mm256_set1_epi8((char)(uint8_t)thresh);
    __m256i vrgb = _mm256_set1_epi32(0x00FFFFFF);
    __m256i vzero = _mm256_setzero_si256();
    size_t changed = 0;
    int fx = w, lx = -1;
    int x = 0;

    for (; x + 8 <= w; x += 8) {
        __m256i va = _mm256_and_si256(_mm256_loadu_si256((const __m256i *)(a + x)), vrgb);
        __m256i vb = _mm256_and_si256(_mm256_loadu_si256((const __m256i *)(b + x)), vrgb);
        __m256i ad = _mm256_or_si256(_mm256_subs_epu8(va, vb), _mm256_subs_epu8(vb, va));
        __m256i over = _mm256_subs_epu8(ad, vthr);
        if (_mm256_testz_si256(over, over)) {
            if (heat_out) {
                __m256i mff = _mm256_set1_epi32(0xFF);
                __m256i r = _mm256_and_si256(_mm256_srli_epi32(vb, 16), mff);
                __m256i g = _mm256_and_si256(_mm256_srli_epi32(vb, 8), mff);
                __m256i bl = _mm256_and_si256(vb, mff);
                __m256i lum = _mm256_srli_epi32(
                    _mm256_add_epi32(_mm256_add_epi32(_mm256_mullo_epi32(r, _mm256_set1_epi32(77)),
                                                      _mm256_mullo_epi32(g, _mm256_set1_epi32(150))),
                                     _mm256_mullo_epi32(bl, _mm256_set1_epi32(29))), 8);
                /* lum / 3 via (lum * 21846) >> 16 */
                __m256i dim = _mm256_add_epi32(
                    _mm256_srli_epi32(_mm256_mullo_epi32(lum, _mm256_set1_epi32(21846)), 16),
                    _mm256_set1_epi32(24));
                __m256i px = _mm256_or_si256(
                    _mm256_or_si256(_mm256_set1_epi32((int)0xFF000000u),
                                    _mm256_slli_epi32(dim, 16)),
                    _mm256_or_si256(_mm256_slli_epi32(dim, 8),
                                    _mm256_add_epi32(dim, _mm256_set1_epi32(8))));
                _mm256_storeu_si256((__m256i *)(heat_out + x), px);
            }
            continue;
        }
        (void)vzero;
        for (int k = 0; k < 8; k++) {
            int cx = x + k;
            uint32_t pa = a[cx], pb = b[cx];
            int dr = abs((int)((pa >> 16) & 0xFFu) - (int)((pb >> 16) & 0xFFu));
            int dg = abs((int)((pa >> 8) & 0xFFu) - (int)((pb >> 8) & 0xFFu));
            int db = abs((int)(pa & 0xFFu) - (int)(pb & 0xFFu));
            int mx = dr > dg ? dr : dg;
            if (db > mx) mx = db;
            if (mx > thresh) {
                changed++;
                if (cx < fx) fx = cx;
                if (cx > lx) lx = cx;
                if (heat_out) {
                    int ti = mx - thresh;
                    if (ti > 48) ti = 48;
                    uint32_t g = (uint32_t)((176 * (48 - ti) + 45 * ti) * 1366) >> 16;
                    uint32_t bl = (uint32_t)((32 * (48 - ti) + 85 * ti) * 1366) >> 16;
                    heat_out[cx] = 0xFF000000u | (255u << 16) | (g << 8) | bl;
                }
            } else if (heat_out) {
                uint32_t lum = (((pb >> 16) & 0xFFu) * 77u + ((pb >> 8) & 0xFFu) * 150u +
                                (pb & 0xFFu) * 29u) >> 8;
                uint32_t dim = lum / 3u + 24u;
                heat_out[cx] = 0xFF000000u | (dim << 16) | (dim << 8) | (dim + 8u);
            }
        }
    }
    for (; x < w; x++) {
        uint32_t pa = a[x], pb = b[x];
        int dr = abs((int)((pa >> 16) & 0xFFu) - (int)((pb >> 16) & 0xFFu));
        int dg = abs((int)((pa >> 8) & 0xFFu) - (int)((pb >> 8) & 0xFFu));
        int db = abs((int)(pa & 0xFFu) - (int)(pb & 0xFFu));
        int mx = dr > dg ? dr : dg;
        if (db > mx) mx = db;
        if (mx > thresh) {
            changed++;
            if (x < fx) fx = x;
            if (x > lx) lx = x;
            if (heat_out) {
                int ti = mx - thresh;
                if (ti > 48) ti = 48;
                uint32_t g = (uint32_t)((176 * (48 - ti) + 45 * ti) * 1366) >> 16;
                uint32_t bl = (uint32_t)((32 * (48 - ti) + 85 * ti) * 1366) >> 16;
                heat_out[x] = 0xFF000000u | (255u << 16) | (g << 8) | bl;
            }
        } else if (heat_out) {
            uint32_t lum = (((pb >> 16) & 0xFFu) * 77u + ((pb >> 8) & 0xFFu) * 150u +
                            (pb & 0xFFu) * 29u) >> 8;
            uint32_t dim = lum / 3u + 24u;
            heat_out[x] = 0xFF000000u | (dim << 16) | (dim << 8) | (dim + 8u);
        }
    }
    if (out_first_x && fx < *out_first_x) *out_first_x = fx;
    if (out_last_x && lx > *out_last_x) *out_last_x = lx;
    return changed;
}

__attribute__((target("avx2")))
static size_t diff_count_rgb24_avx2(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh) {
    if (thresh < 0) thresh = 0;
    if (thresh > 255) thresh = 255;
    size_t nbytes = pixels * 3u;
    size_t i = 0;
    size_t changed = 0;
    __m256i vthr = _mm256_set1_epi8((char)(uint8_t)thresh);
    __m256i vzero = _mm256_setzero_si256();

    while (i + 96 <= nbytes) {
        __m256i a0 = _mm256_loadu_si256((const __m256i *)(a + i));
        __m256i b0 = _mm256_loadu_si256((const __m256i *)(b + i));
        __m256i d0 = _mm256_subs_epu8(_mm256_or_si256(_mm256_subs_epu8(a0, b0), _mm256_subs_epu8(b0, a0)), vthr);

        __m256i a1 = _mm256_loadu_si256((const __m256i *)(a + i + 32));
        __m256i b1 = _mm256_loadu_si256((const __m256i *)(b + i + 32));
        __m256i d1 = _mm256_subs_epu8(_mm256_or_si256(_mm256_subs_epu8(a1, b1), _mm256_subs_epu8(b1, a1)), vthr);

        __m256i a2 = _mm256_loadu_si256((const __m256i *)(a + i + 64));
        __m256i b2 = _mm256_loadu_si256((const __m256i *)(b + i + 64));
        __m256i d2 = _mm256_subs_epu8(_mm256_or_si256(_mm256_subs_epu8(a2, b2), _mm256_subs_epu8(b2, a2)), vthr);

        __m256i any = _mm256_or_si256(_mm256_or_si256(d0, d1), d2);
        if (!_mm256_testz_si256(any, any)) {
            uint32_t m0 = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(d0, vzero));
            uint32_t m1 = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(d1, vzero));
            uint32_t m2 = (uint32_t)~_mm256_movemask_epi8(_mm256_cmpeq_epi8(d2, vzero));
            if (m0 | m1 | m2) {
                for (size_t p = 0; p < 32; p++) {
                    size_t off = i + p * 3u;
                    int dr = abs((int)a[off] - (int)b[off]);
                    int dg = abs((int)a[off + 1] - (int)b[off + 1]);
                    int db = abs((int)a[off + 2] - (int)b[off + 2]);
                    if (dr > thresh || dg > thresh || db > thresh) changed++;
                }
            }
        }
        i += 96;
    }
    for (size_t p = i / 3u; p < pixels; p++) {
        size_t off = p * 3u;
        int dr = abs((int)a[off] - (int)b[off]);
        int dg = abs((int)a[off + 1] - (int)b[off + 1]);
        int db = abs((int)a[off + 2] - (int)b[off + 2]);
        if (dr > thresh || dg > thresh || db > thresh) changed++;
    }
    return changed;
}

__attribute__((target("avx2")))
static void qr_threshold_row_avx2(const uint8_t *gray_row, const uint32_t *integ_top,
                                  const uint32_t *integ_bot, uint8_t *bin_row,
                                  int w, int rad, int y0, int y1, uint32_t bias) {
    uint32_t yh = (uint32_t)(y1 - y0);
    int x = 0;
    int x_mid_end = w - rad - 1;
    if (x_mid_end < rad) x_mid_end = rad;

    for (; x < rad && x < w; x++) {
        int x0 = 0;
        int x1 = x + rad + 1; if (x1 > w) x1 = w;
        uint32_t sum = integ_bot[x1] - integ_top[x1] - integ_bot[x0] + integ_top[x0];
        uint32_t cnt = yh * (uint32_t)(x1 - x0);
        bin_row[x] = (((uint32_t)gray_row[x] + bias) * cnt < sum) ? 1 : 0;
    }
    if (x < x_mid_end) {
        uint32_t cnt = yh * (uint32_t)(rad * 2 + 1);
        __m256i vcnt = _mm256_set1_epi32((int)cnt);
        __m256i vbias = _mm256_set1_epi32((int)bias);
        for (; x + 8 <= x_mid_end; x += 8) {
            int xl = x - rad;
            int xr = x + rad + 1;
            __m256i bt = _mm256_loadu_si256((const __m256i *)(integ_bot + xr));
            __m256i tp = _mm256_loadu_si256((const __m256i *)(integ_top + xr));
            __m256i bl = _mm256_loadu_si256((const __m256i *)(integ_bot + xl));
            __m256i tl = _mm256_loadu_si256((const __m256i *)(integ_top + xl));
            __m256i sum = _mm256_add_epi32(_mm256_sub_epi32(bt, tp), _mm256_sub_epi32(tl, bl));
            __m256i gv = _mm256_add_epi32(_mm256_cvtepu8_epi32(_mm_loadl_epi64((const __m128i *)(gray_row + x))), vbias);
            __m256i lhs = _mm256_mullo_epi32(gv, vcnt);
            /* All sums and lhs fit well inside positive int32 for w*h <= 8M and rad <= 40 */
            __m256i lt = _mm256_cmpgt_epi32(sum, lhs);
            __m256i ones = _mm256_and_si256(lt, _mm256_set1_epi32(1));
            __m256i p16 = _mm256_packus_epi32(ones, ones);
            __m128i p8 = _mm_packus_epi16(
                _mm_unpacklo_epi64(_mm256_castsi256_si128(p16),
                                   _mm256_extracti128_si256(p16, 1)),
                _mm_setzero_si128());
            _mm_storel_epi64((__m128i *)(bin_row + x), p8);
        }
        for (; x < x_mid_end; x++) {
            int xl = x - rad;
            int xr = x + rad + 1;
            uint32_t sum = integ_bot[xr] - integ_top[xr] - integ_bot[xl] + integ_top[xl];
            bin_row[x] = (((uint32_t)gray_row[x] + bias) * cnt < sum) ? 1 : 0;
        }
    }
    for (; x < w; x++) {
        int x0 = x - rad; if (x0 < 0) x0 = 0;
        int x1 = x + rad + 1; if (x1 > w) x1 = w;
        uint32_t sum = integ_bot[x1] - integ_top[x1] - integ_bot[x0] + integ_top[x0];
        uint32_t cnt = yh * (uint32_t)(x1 - x0);
        bin_row[x] = (((uint32_t)gray_row[x] + bias) * cnt < sum) ? 1 : 0;
    }
}
#else
bool simd_has_avx2(void) { return false; }
#endif

uint64_t simd_row_sad_u8_scalar(const uint8_t *a, const uint8_t *b, int len) {
    uint64_t sum = 0;
    for (int i = 0; i < len; i++) {
        int d = (int)a[i] - (int)b[i];
        sum += (uint64_t)(d < 0 ? -d : d);
    }
    return sum;
}

uint64_t simd_row_sad_u8(const uint8_t *a, const uint8_t *b, int len) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (len >= 32 && simd_has_avx2()) return row_sad_u8_avx2(a, b, len);
#endif
    return simd_row_sad_u8_scalar(a, b, len);
}

void simd_rgb24_to_gray_scalar(const uint8_t *rgb, uint8_t *gray, size_t pixels) {
    for (size_t i = 0; i < pixels; i++) {
        const uint8_t *p = rgb + i * 3u;
        gray[i] = (uint8_t)(((unsigned)p[0] * 77u + (unsigned)p[1] * 150u + (unsigned)p[2] * 29u) >> 8);
    }
}

void simd_rgb24_to_gray(const uint8_t *rgb, uint8_t *gray, size_t pixels) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (pixels >= 16 && simd_has_avx2()) { rgb24_to_gray_avx2(rgb, gray, pixels); return; }
#endif
    simd_rgb24_to_gray_scalar(rgb, gray, pixels);
}

void simd_bgrx_to_rgb24_opaque(const uint8_t *src, uint8_t *dst, int w, int h,
                               int src_stride, int dst_stride) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && simd_has_avx2()) {
        bgrx_to_rgb24_opaque_avx2(src, dst, w, h, src_stride, dst_stride);
        return;
    }
#endif
    for (int y = 0; y < h; y++) {
        const uint32_t *sr = (const uint32_t *)(src + (size_t)y * (size_t)src_stride);
        uint32_t *dr = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride);
        for (int x = 0; x < w; x++) dr[x] = sr[x] | 0xFF000000u;
    }
}

void simd_bgra_to_rgb24(const uint32_t *src, uint8_t *dst, int w) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && simd_has_avx2()) { bgra_to_rgb24_avx2(src, dst, w); return; }
#endif
    for (int x = 0; x < w; x++) {
        uint32_t px = src[x];
        uint8_t *d = dst + (size_t)x * 3u;
        d[0] = (uint8_t)((px >> 16) & 0xFFu);
        d[1] = (uint8_t)((px >> 8) & 0xFFu);
        d[2] = (uint8_t)(px & 0xFFu);
    }
}

void simd_bgra_to_gray(const uint32_t *src, uint8_t *dst, int w) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && simd_has_avx2()) { bgra_to_gray_avx2(src, dst, w); return; }
#endif
    for (int x = 0; x < w; x++) {
        uint32_t px = src[x];
        dst[x] = (uint8_t)((((px >> 16) & 0xFFu) * 77u + ((px >> 8) & 0xFFu) * 150u +
                            (px & 0xFFu) * 29u) >> 8);
    }
}

void simd_bgra_unpremul_rgba(const uint32_t *src, uint8_t *dst, int w) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && simd_has_avx2()) { bgra_unpremul_rgba_avx2(src, dst, w); return; }
#endif
    ensure_unpremul_lut();
    for (int x = 0; x < w; x++) {
        uint32_t px = src[x];
        uint32_t a = (px >> 24) & 0xFFu;
        uint8_t *d = dst + (size_t)x * 4u;
        if (a == 255u) {
            d[0] = (uint8_t)((px >> 16) & 0xFFu);
            d[1] = (uint8_t)((px >> 8) & 0xFFu);
            d[2] = (uint8_t)(px & 0xFFu);
            d[3] = 255u;
        } else if (a == 0u) {
            d[0] = d[1] = d[2] = d[3] = 0;
        } else {
            uint32_t inv = g_unpremul_lut[a];
            d[0] = clamp_u8_u32((((px >> 16) & 0xFFu) * inv + 32768u) >> 16);
            d[1] = clamp_u8_u32((((px >> 8) & 0xFFu) * inv + 32768u) >> 16);
            d[2] = clamp_u8_u32(((px & 0xFFu) * inv + 32768u) >> 16);
            d[3] = (uint8_t)a;
        }
    }
}

void simd_darken_rgb24(const uint8_t *src, uint8_t *dst, int w, int h,
                       int src_stride, int dst_stride,
                       uint8_t bg_r, uint8_t bg_g, uint8_t bg_b, int alpha_256) {
    if (alpha_256 < 0) alpha_256 = 0;
    if (alpha_256 > 256) alpha_256 = 256;
    if (alpha_256 == 0) {
        simd_bgrx_to_rgb24_opaque(src, dst, w, h, src_stride, dst_stride);
        return;
    }
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && alpha_256 < 256 && simd_has_avx2()) {
        darken_rgb24_avx2(src, dst, w, h, src_stride, dst_stride, bg_r, bg_g, bg_b, alpha_256);
        return;
    }
#endif
    int inv = 256 - alpha_256;
    for (int y = 0; y < h; y++) {
        const uint32_t *sr = (const uint32_t *)(src + (size_t)y * (size_t)src_stride);
        uint32_t *dr = (uint32_t *)(dst + (size_t)y * (size_t)dst_stride);
        for (int x = 0; x < w; x++) {
            uint32_t px = sr[x];
            uint32_t r = ((((px >> 16) & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_r * alpha_256)) >> 8;
            uint32_t g = ((((px >> 8) & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_g * alpha_256)) >> 8;
            uint32_t b = (((px & 0xFFu) * (uint32_t)inv) + (uint32_t)(bg_b * alpha_256)) >> 8;
            dr[x] = 0xFF000000u | (r << 16) | (g << 8) | b;
        }
    }
}

void simd_box_blur_h_u8(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { memcpy(dst, src, (size_t)w * (size_t)h); return; }
    int win = rad * 2 + 1;
    uint32_t mul = div_rcp_q16(win);
    for (int y = 0; y < h; y++) {
        const uint8_t *sr = src + (size_t)y * (size_t)w;
        uint8_t *dr = dst + (size_t)y * (size_t)w;
        int32_t sum = 0;
        for (int i = -rad; i <= rad; i++) {
            int ix = i < 0 ? 0 : (i >= w ? w - 1 : i);
            sum += sr[ix];
        }
        for (int x = 0; x < w; x++) {
            dr[x] = clamp_u8_u32(((uint32_t)sum * mul) >> 16);
            int il = x - rad; if (il < 0) il = 0;
            int ir = x + rad + 1; if (ir >= w) ir = w - 1;
            sum += (int32_t)sr[ir] - (int32_t)sr[il];
        }
    }
}

void simd_box_blur_v_u8(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { memcpy(dst, src, (size_t)w * (size_t)h); return; }
    int win = rad * 2 + 1;
    uint32_t mul = div_rcp_q16(win);
    int32_t *col_sum = calloc((size_t)w, sizeof(int32_t));
    if (!col_sum) return;

    for (int i = -rad; i <= rad; i++) {
        int iy = i < 0 ? 0 : (i >= h ? h - 1 : i);
        const uint8_t *sr = src + (size_t)iy * (size_t)w;
        for (int x = 0; x < w; x++) col_sum[x] += sr[x];
    }
#if defined(__x86_64__) && defined(__GNUC__)
    bool use_avx2 = (w >= 8 && simd_has_avx2());
#else
    bool use_avx2 = false;
#endif
    for (int y = 0; y < h; y++) {
        int it = y - rad; if (it < 0) it = 0;
        int ib = y + rad + 1; if (ib >= h) ib = h - 1;
        uint8_t *dr = dst + (size_t)y * (size_t)w;
        const uint8_t *r_sub = (y + 1 < h) ? (src + (size_t)it * (size_t)w) : NULL;
        const uint8_t *r_add = (y + 1 < h) ? (src + (size_t)ib * (size_t)w) : NULL;
#if defined(__x86_64__) && defined(__GNUC__)
        if (use_avx2) {
            box_blur_v_row_step_avx2(col_sum, r_add, r_sub, dr, w, mul);
            continue;
        }
#endif
        for (int x = 0; x < w; x++) {
            dr[x] = clamp_u8_u32(((uint32_t)col_sum[x] * mul) >> 16);
            if (r_add) col_sum[x] += (int32_t)r_add[x] - (int32_t)r_sub[x];
        }
    }
    free(col_sum);
}

void simd_box_blur_h_rgb(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { memcpy(dst, src, (size_t)w * (size_t)h * 3u); return; }
    int win = rad * 2 + 1;
    uint32_t mul = div_rcp_q16(win);
    size_t rowbytes = (size_t)w * 3u;
    for (int y = 0; y < h; y++) {
        const uint8_t *sr = src + (size_t)y * rowbytes;
        uint8_t *dr = dst + (size_t)y * rowbytes;
        int32_t s0 = 0, s1 = 0, s2 = 0;
        for (int i = -rad; i <= rad; i++) {
            int ix = i < 0 ? 0 : (i >= w ? w - 1 : i);
            s0 += sr[ix * 3]; s1 += sr[ix * 3 + 1]; s2 += sr[ix * 3 + 2];
        }
        for (int x = 0; x < w; x++) {
            dr[x * 3]     = clamp_u8_u32(((uint32_t)s0 * mul) >> 16);
            dr[x * 3 + 1] = clamp_u8_u32(((uint32_t)s1 * mul) >> 16);
            dr[x * 3 + 2] = clamp_u8_u32(((uint32_t)s2 * mul) >> 16);
            int il = x - rad; if (il < 0) il = 0;
            int ir = x + rad + 1; if (ir >= w) ir = w - 1;
            s0 += (int32_t)sr[ir * 3]     - (int32_t)sr[il * 3];
            s1 += (int32_t)sr[ir * 3 + 1] - (int32_t)sr[il * 3 + 1];
            s2 += (int32_t)sr[ir * 3 + 2] - (int32_t)sr[il * 3 + 2];
        }
    }
}

void simd_box_blur_v_rgb(const uint8_t *src, uint8_t *dst, int w, int h, int rad) {
    if (w <= 0 || h <= 0) return;
    if (rad <= 0) { memcpy(dst, src, (size_t)w * (size_t)h * 3u); return; }
    int win = rad * 2 + 1;
    uint32_t mul = div_rcp_q16(win);
    int len = w * 3;
    int32_t *col_sum = calloc((size_t)len, sizeof(int32_t));
    if (!col_sum) return;

    for (int i = -rad; i <= rad; i++) {
        int iy = i < 0 ? 0 : (i >= h ? h - 1 : i);
        const uint8_t *sr = src + (size_t)iy * (size_t)len;
        for (int k = 0; k < len; k++) col_sum[k] += sr[k];
    }
#if defined(__x86_64__) && defined(__GNUC__)
    bool use_avx2 = (len >= 8 && simd_has_avx2());
#else
    bool use_avx2 = false;
#endif
    for (int y = 0; y < h; y++) {
        int it = y - rad; if (it < 0) it = 0;
        int ib = y + rad + 1; if (ib >= h) ib = h - 1;
        uint8_t *dr = dst + (size_t)y * (size_t)len;
        const uint8_t *r_sub = (y + 1 < h) ? (src + (size_t)it * (size_t)len) : NULL;
        const uint8_t *r_add = (y + 1 < h) ? (src + (size_t)ib * (size_t)len) : NULL;
#if defined(__x86_64__) && defined(__GNUC__)
        if (use_avx2) {
            box_blur_v_row_step_avx2(col_sum, r_add, r_sub, dr, len, mul);
            continue;
        }
#endif
        for (int k = 0; k < len; k++) {
            dr[k] = clamp_u8_u32(((uint32_t)col_sum[k] * mul) >> 16);
            if (r_add) col_sum[k] += (int32_t)r_add[k] - (int32_t)r_sub[k];
        }
    }
    free(col_sum);
}

void simd_extract_edge_mask_row(const uint8_t *gp, const uint8_t *gc, const uint8_t *gn,
                                uint8_t *mask, int w, int thresh) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 34 && simd_has_avx2()) {
        extract_edge_mask_row_avx2(gp, gc, gn, mask, w, thresh);
        return;
    }
#endif
    if (w <= 0) return;
    mask[0] = 0;
    if (w > 1) mask[w - 1] = 0;
    for (int x = 1; x < w - 1; x++) {
        int gx = abs((int)gc[x + 1] - (int)gc[x - 1]);
        int gy = abs((int)gn[x] - (int)gp[x]);
        mask[x] = (gx >= thresh || gy >= thresh) ? 255 : 0;
    }
}

void simd_match_gray_masked(const uint8_t *g1, const uint8_t *m1,
                            const uint8_t *g2, const uint8_t *m2,
                            int len, int thresh,
                            uint64_t *out_compared, uint64_t *out_mismatch) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (len >= 32 && simd_has_avx2()) {
        match_gray_masked_avx2(g1, m1, g2, m2, len, thresh, out_compared, out_mismatch);
        return;
    }
#endif
    uint64_t cmp_tot = 0, mis_tot = 0;
    for (int x = 0; x < len; x++) {
        if (m1[x] | m2[x]) {
            cmp_tot++;
            int d = (int)g1[x] - (int)g2[x];
            if (d > thresh || d < -thresh) mis_tot++;
        }
    }
    *out_compared += cmp_tot;
    *out_mismatch += mis_tot;
}

size_t simd_diff_row_bgra(const uint32_t *a, const uint32_t *b, uint32_t *heat_out,
                          int w, int thresh, int *out_first_x, int *out_last_x) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= 8 && simd_has_avx2()) {
        return diff_row_bgra_avx2(a, b, heat_out, w, thresh, out_first_x, out_last_x);
    }
#endif
    size_t changed = 0;
    int fx = w, lx = -1;
    for (int x = 0; x < w; x++) {
        uint32_t pa = a[x], pb = b[x];
        int dr = abs((int)((pa >> 16) & 0xFFu) - (int)((pb >> 16) & 0xFFu));
        int dg = abs((int)((pa >> 8) & 0xFFu) - (int)((pb >> 8) & 0xFFu));
        int db = abs((int)(pa & 0xFFu) - (int)(pb & 0xFFu));
        int mx = dr > dg ? dr : dg;
        if (db > mx) mx = db;
        if (mx > thresh) {
            changed++;
            if (x < fx) fx = x;
            if (x > lx) lx = x;
            if (heat_out) {
                int ti = mx - thresh;
                if (ti > 48) ti = 48;
                uint32_t g = (uint32_t)((176 * (48 - ti) + 45 * ti) * 1366) >> 16;
                uint32_t bl = (uint32_t)((32 * (48 - ti) + 85 * ti) * 1366) >> 16;
                heat_out[x] = 0xFF000000u | (255u << 16) | (g << 8) | bl;
            }
        } else if (heat_out) {
            uint32_t lum = (((pb >> 16) & 0xFFu) * 77u + ((pb >> 8) & 0xFFu) * 150u +
                            (pb & 0xFFu) * 29u) >> 8;
            uint32_t dim = lum / 3u + 24u;
            heat_out[x] = 0xFF000000u | (dim << 16) | (dim << 8) | (dim + 8u);
        }
    }
    if (out_first_x && fx < *out_first_x) *out_first_x = fx;
    if (out_last_x && lx > *out_last_x) *out_last_x = lx;
    return changed;
}

size_t simd_diff_count_rgb24_scalar(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh) {
    size_t changed = 0;
    for (size_t p = 0; p < pixels; p++) {
        size_t off = p * 3u;
        int dr = abs((int)a[off] - (int)b[off]);
        int dg = abs((int)a[off + 1] - (int)b[off + 1]);
        int db = abs((int)a[off + 2] - (int)b[off + 2]);
        if (dr > thresh || dg > thresh || db > thresh) changed++;
    }
    return changed;
}

size_t simd_diff_count_rgb24(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (pixels >= 32 && simd_has_avx2()) return diff_count_rgb24_avx2(a, b, pixels, thresh);
#endif
    return simd_diff_count_rgb24_scalar(a, b, pixels, thresh);
}

void simd_qr_threshold_row(const uint8_t *gray_row, const uint32_t *integ_top,
                           const uint32_t *integ_bot, uint8_t *bin_row,
                           int w, int rad, int y0, int y1, uint32_t bias) {
#if defined(__x86_64__) && defined(__GNUC__)
    if (w >= rad * 2 + 10 && simd_has_avx2()) {
        qr_threshold_row_avx2(gray_row, integ_top, integ_bot, bin_row, w, rad, y0, y1, bias);
        return;
    }
#endif
    uint32_t yh = (uint32_t)(y1 - y0);
    for (int x = 0; x < w; x++) {
        int x0 = x - rad; if (x0 < 0) x0 = 0;
        int x1 = x + rad + 1; if (x1 > w) x1 = w;
        uint32_t sum = integ_bot[x1] - integ_top[x1] - integ_bot[x0] + integ_top[x0];
        uint32_t cnt = yh * (uint32_t)(x1 - x0);
        bin_row[x] = (((uint32_t)gray_row[x] + bias) * cnt < sum) ? 1 : 0;
    }
}
