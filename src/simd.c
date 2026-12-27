#include "sholuna.h"

#include <stdlib.h>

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
static size_t diff_count_rgb24_avx2(const uint8_t *a, const uint8_t *b, size_t pixels, int thresh) {
    if (thresh < 0) thresh = 0;
    if (thresh > 255) thresh = 255;
    size_t nbytes = pixels * 3u;
    size_t i = 0;
    size_t changed = 0;
    __m256i vthr = _mm256_set1_epi8((char)(uint8_t)thresh);
    __m256i vzero = _mm256_setzero_si256();

    /* Process 96 bytes (32 RGB pixels) at a time with fast-skip for unchanged chunks */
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

void simd_rgb24_to_gray(const uint8_t *rgb, uint8_t *gray, size_t pixels) {
    for (size_t i = 0; i < pixels; i++) {
        const uint8_t *p = rgb + i * 3u;
        gray[i] = (uint8_t)(((unsigned)p[0] * 77u + (unsigned)p[1] * 150u + (unsigned)p[2] * 29u) >> 8);
    }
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
