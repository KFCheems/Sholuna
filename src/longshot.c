#include "sholuna.h"

#include <gdk/gdkx.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <X11/extensions/XTest.h>

static void rgb_to_gray(const uint8_t *rgb, uint8_t *gray, int w, int h) {
    size_t n = (size_t)w * (size_t)h;
    for (size_t i = 0; i < n; i++) {
        const uint8_t *p = rgb + i * 3u;
        gray[i] = (uint8_t)(((unsigned)p[0] * 77u + (unsigned)p[1] * 150u + (unsigned)p[2] * 29u) >> 8);
    }
}

bool stitcher_init(ScrollStitcher *st, int w, int max_h) {
    memset(st, 0, sizeof(*st));
    if (w <= 0 || max_h <= 0) return false;
    st->w = w;
    st->max_h = max_h;
    st->cap_h = max_h < 4096 ? max_h : 4096;
    st->rgb = malloc((size_t)w * (size_t)st->cap_h * 3u);
    return st->rgb != NULL;
}

void stitcher_free(ScrollStitcher *st) {
    if (!st) return;
    free(st->rgb);
    free(st->anchor_rgb);
    free(st->anchor_gray);
    free(st->bot_static_rgb);
    memset(st, 0, sizeof(*st));
}

static bool stitcher_ensure_cap(ScrollStitcher *st, int need_h) {
    if (need_h > st->max_h) return false;
    if (need_h <= st->cap_h) return true;
    int ncap = st->cap_h * 2;
    if (ncap < need_h) ncap = need_h;
    if (ncap > st->max_h) ncap = st->max_h;
    uint8_t *nb = realloc(st->rgb, (size_t)st->w * (size_t)ncap * 3u);
    if (!nb) return false;
    st->rgb = nb;
    st->cap_h = ncap;
    return true;
}

/* Detect bounding box of actual scrolling pixel changes (ignoring blinking carets & scrollbar) */
static bool detect_diff_roi(const uint8_t *g1, const uint8_t *g2, int w, int h,
                            int *out_rx0, int *out_ry0, int *out_rx1, int *out_ry1) {
    int scan_w = (w > 120) ? (w - 18) : w;
    int *row_cnt = calloc((size_t)h, sizeof(int));
    int *col_cnt = calloc((size_t)scan_w, sizeof(int));
    if (!row_cnt || !col_cnt) { free(row_cnt); free(col_cnt); return false; }

    for (int y = 0; y < h; y++) {
        const uint8_t *r1 = g1 + (size_t)y * (size_t)w;
        const uint8_t *r2 = g2 + (size_t)y * (size_t)w;
        int rc = 0;
        for (int x = 0; x < scan_w; x++) {
            int d = (int)r1[x] - (int)r2[x];
            if (d > 6 || d < -6) {
                rc++;
                col_cnt[x]++;
            }
        }
        row_cnt[y] = rc;
    }

    int ry0 = -1, ry1 = -1, rx0 = -1, rx1 = -1;
    for (int y = 0; y < h; y++) {
        if (row_cnt[y] >= 4) { if (ry0 < 0) ry0 = y; ry1 = y; }
    }
    for (int x = 0; x < scan_w; x++) {
        if (col_cnt[x] >= 4) { if (rx0 < 0) rx0 = x; rx1 = x; }
    }
    free(row_cnt);
    free(col_cnt);

    if (ry0 < 0 || rx0 < 0) return false;
    if ((rx1 - rx0 + 1) < 32 || (ry1 - ry0 + 1) < 32) return false;

    *out_rx0 = rx0;
    *out_ry0 = ry0;
    *out_rx1 = rx1 + 1;
    *out_ry1 = ry1 + 1;
    return true;
}

static void extract_gray_roi_and_mask(const uint8_t *gray, int stride, int mx0, int my0,
                                      int mw, int mh, uint8_t *out_g, uint8_t *out_m) {
    for (int y = 0; y < mh; y++) {
        memcpy(out_g + (size_t)y * (size_t)mw,
               gray + (size_t)(my0 + y) * (size_t)stride + (size_t)mx0, (size_t)mw);
    }
    memset(out_m, 0, (size_t)mw * (size_t)mh);
    for (int y = 1; y < mh - 1; y++) {
        const uint8_t *gp = out_g + (size_t)(y - 1) * (size_t)mw;
        const uint8_t *gc = out_g + (size_t)y * (size_t)mw;
        const uint8_t *gn = out_g + (size_t)(y + 1) * (size_t)mw;
        uint8_t *mr = out_m + (size_t)y * (size_t)mw;
        for (int x = 1; x < mw - 1; x++) {
            int gx = abs((int)gc[x + 1] - (int)gc[x - 1]);
            int gy = abs((int)gn[x] - (int)gp[x]);
            if (gx >= 5 || gy >= 5) mr[x] = 255;
        }
    }
}

static void downsample_2x(const uint8_t *g_in, const uint8_t *m_in, int w, int h,
                          uint8_t *g_out, uint8_t *m_out, int *out_w, int *out_h) {
    int dw = w / 2, dh = h / 2;
    *out_w = dw; *out_h = dh;
    for (int y = 0; y < dh; y++) {
        const uint8_t *gr0 = g_in + (size_t)(y * 2) * (size_t)w;
        const uint8_t *gr1 = gr0 + w;
        const uint8_t *mr0 = m_in + (size_t)(y * 2) * (size_t)w;
        const uint8_t *mr1 = mr0 + w;
        uint8_t *gd = g_out + (size_t)y * (size_t)dw;
        uint8_t *md = m_out + (size_t)y * (size_t)dw;
        for (int x = 0; x < dw; x++) {
            int sx = x * 2;
            gd[x] = (uint8_t)(((unsigned)gr0[sx] + gr0[sx + 1] + gr1[sx] + gr1[sx + 1]) >> 2);
            /* OR-pooling preserves thin 1px text edges at coarser pyramid levels */
            md[x] = (mr0[sx] | mr0[sx + 1] | mr1[sx] | mr1[sx + 1]) ? 255 : 0;
        }
    }
}

/* Masked grayscale displacement metric on pyramid level:
 * dy > 0 means forward scroll DOWN: anchor[y + dy] matches cur[y]. */
static double match_gray_fast(const uint8_t *g1, const uint8_t *m1,
                              const uint8_t *g2, const uint8_t *m2,
                              int w, int h, int dy, int min_cmp) {
    int y0 = dy < 0 ? -dy : 0;
    int y1 = dy > 0 ? (h - dy) : h;
    if (y1 <= y0) return 1.0;

    uint64_t compared = 0, mismatch = 0;
    for (int y = y0; y < y1; y++) {
        int ay = y + dy;
        const uint8_t *r1 = g1 + (size_t)ay * (size_t)w;
        const uint8_t *rm1 = m1 + (size_t)ay * (size_t)w;
        const uint8_t *r2 = g2 + (size_t)y * (size_t)w;
        const uint8_t *rm2 = m2 + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) {
            if (rm1[x] | rm2[x]) {
                compared++;
                int d = (int)r1[x] - (int)r2[x];
                if (d > 10 || d < -10) mismatch++;
            }
        }
    }
    int ov_area = (y1 - y0) * w;
    int req = (ov_area * 2) / 100;
    if (req < min_cmp) req = min_cmp;
    if (compared < (uint64_t)req) return 1.0;
    return (double)mismatch / (double)compared;
}

/* Full 1:1 native RGB refinement on masked pixels with strict ΔRGB > 6 sensitivity */
static double match_rgb_fast(const uint8_t *rgb1, const uint8_t *rgb2, int full_w,
                             int mx0, int my0, int mw, int mh,
                             const uint8_t *m1, const uint8_t *m2, int dy) {
    int y0 = dy < 0 ? -dy : 0;
    int y1 = dy > 0 ? (mh - dy) : mh;
    if (y1 <= y0) return 1.0;

    size_t rowbytes = (size_t)full_w * 3u;
    uint64_t compared = 0, mismatch = 0;
    for (int y = y0; y < y1; y++) {
        int ay = y + dy;
        const uint8_t *rm1 = m1 + (size_t)ay * (size_t)mw;
        const uint8_t *rm2 = m2 + (size_t)y * (size_t)mw;
        const uint8_t *p1 = rgb1 + (size_t)(my0 + ay) * rowbytes + (size_t)mx0 * 3u;
        const uint8_t *p2 = rgb2 + (size_t)(my0 + y) * rowbytes + (size_t)mx0 * 3u;
        for (int x = 0; x < mw; x++) {
            if (rm1[x] | rm2[x]) {
                compared++;
                int i = x * 3;
                int dr = abs((int)p1[i] - (int)p2[i]);
                int dg = abs((int)p1[i + 1] - (int)p2[i + 1]);
                int db = abs((int)p1[i + 2] - (int)p2[i + 2]);
                if (dr > 6 || dg > 6 || db > 6) mismatch++;
            }
        }
    }
    int ov_area = (y1 - y0) * mw;
    int req = (ov_area * 2) / 100;
    if (req < 64) req = 64;
    if (compared < (uint64_t)req) return 1.0;
    return (double)mismatch / (double)compared;
}

typedef struct { int dy; double err; } DispCand;

static void insert_cand(DispCand *arr, int max_n, int dy, double err) {
    /* Merge near-duplicate shifts (sep < 2) keeping the lower error */
    for (int i = 0; i < max_n; i++) {
        if (arr[i].dy != 0 && abs(arr[i].dy - dy) < 2) {
            if (err < arr[i].err) {
                arr[i].dy = dy;
                arr[i].err = err;
                while (i > 0 && arr[i].err < arr[i - 1].err) {
                    DispCand tmp = arr[i]; arr[i] = arr[i - 1]; arr[i - 1] = tmp; i--;
                }
            }
            return;
        }
    }
    if (err >= arr[max_n - 1].err) return;
    arr[max_n - 1] = (DispCand){dy, err};
    for (int k = max_n - 1; k > 0 && arr[k].err < arr[k - 1].err; k--) {
        DispCand tmp = arr[k]; arr[k] = arr[k - 1]; arr[k - 1] = tmp;
    }
}

#define SIG_BINS 32

static void compute_row_sigs_rgb(const uint8_t *rgb, int full_w, int mx0, int my0,
                                 int mw, int mh, uint8_t *sigs) {
    size_t rowbytes = (size_t)full_w * 3u;
    for (int y = 0; y < mh; y++) {
        const uint8_t *row = rgb + (size_t)(my0 + y) * rowbytes + (size_t)mx0 * 3u;
        uint8_t *s = sigs + (size_t)y * SIG_BINS;
        for (int b = 0; b < SIG_BINS; b++) {
            int x0 = (b * mw) / SIG_BINS;
            int x1 = ((b + 1) * mw) / SIG_BINS;
            if (x1 <= x0) x1 = x0 + 1;
            uint32_t sum = 0;
            for (int x = x0; x < x1; x++) {
                int i = x * 3;
                sum += (uint32_t)(((unsigned)row[i] * 77u + (unsigned)row[i + 1] * 150u +
                                   (unsigned)row[i + 2] * 29u) >> 8);
            }
            s[b] = (uint8_t)(sum / (uint32_t)(x1 - x0));
        }
    }
}

static bool pyramid_match_dy(const uint8_t *anchor_rgb, const uint8_t *anchor_gray,
                             const uint8_t *cur_rgb, const uint8_t *cur_gray,
                             int full_w, int mx0, int my0, int mw, int mh,
                             int *out_dy, double *out_err) {
    *out_dy = 0;
    *out_err = 1.0;
    if (mw < 16 || mh < 24) return false;

    size_t sz0 = (size_t)mw * (size_t)mh;
    uint8_t *g1 = malloc(sz0), *g2 = malloc(sz0), *m1 = malloc(sz0), *m2 = malloc(sz0);
    if (!g1 || !g2 || !m1 || !m2) { free(g1); free(g2); free(m1); free(m2); return false; }

    extract_gray_roi_and_mask(anchor_gray, full_w, mx0, my0, mw, mh, g1, m1);
    extract_gray_roi_and_mask(cur_gray, full_w, mx0, my0, mw, mh, g2, m2);

    int min_d = -(mh * 75) / 100;
    int max_d = (mh * 88) / 100;

    /* Candidate Pool: union of 1:1 row-signature search (ZERO vertical blur!) + 1/2 pyramid */
    DispCand cands[24];
    for (int i = 0; i < 24; i++) cands[i] = (DispCand){0, 1e9};

    /* Source A: 1:1 exact-vertical row-signature bidirectional scan (sub-ms) */
    uint8_t *s1 = malloc((size_t)mh * SIG_BINS);
    uint8_t *s2 = malloc((size_t)mh * SIG_BINS);
    uint8_t *row_act = malloc((size_t)mh);
    if (s1 && s2 && row_act) {
        compute_row_sigs_rgb(anchor_rgb, full_w, mx0, my0, mw, mh, s1);
        compute_row_sigs_rgb(cur_rgb, full_w, mx0, my0, mw, mh, s2);
        for (int y = 0; y < mh; y++) {
            const uint8_t *mr = m2 + (size_t)y * (size_t)mw;
            int cnt = 0;
            for (int x = 0; x < mw; x++) if (mr[x]) cnt++;
            row_act[y] = (cnt >= 4) ? 1 : 0;
        }
        DispCand sig_top[16];
        for (int i = 0; i < 16; i++) sig_top[i] = (DispCand){0, 1e9};
        for (int dy = min_d; dy <= max_d; dy++) {
            if (dy == 0) continue;
            int y0 = dy < 0 ? -dy : 0;
            int y1 = dy > 0 ? (mh - dy) : mh;
            uint64_t diff = 0, active = 0;
            for (int y = y0; y < y1; y++) {
                if (!row_act[y]) continue;
                active++;
                const uint8_t *r1 = s1 + (size_t)(y + dy) * SIG_BINS;
                const uint8_t *r2 = s2 + (size_t)y * SIG_BINS;
                for (int b = 0; b < SIG_BINS; b++) {
                    diff += (uint64_t)abs((int)r1[b] - (int)r2[b]);
                }
            }
            if (active < 16) continue;
            double e = (double)diff / (double)(active * SIG_BINS);
            if (e < 20.0) insert_cand(sig_top, 16, dy, e);
        }
        for (int i = 0; i < 16; i++) {
            if (sig_top[i].dy != 0) insert_cand(cands, 24, sig_top[i].dy, sig_top[i].err);
        }
    }
    free(s1); free(s2); free(row_act);

    /* Source B: 1/2-scale masked grayscale pyramid scan (catches non-horizontal textures) */
    if (mw >= 48 && mh >= 64) {
        int mw2 = 0, mh2 = 0;
        size_t sz2 = (size_t)(mw / 2) * (size_t)(mh / 2);
        uint8_t *g1_2 = malloc(sz2), *g2_2 = malloc(sz2), *m1_2 = malloc(sz2), *m2_2 = malloc(sz2);
        if (g1_2 && g2_2 && m1_2 && m2_2) {
            downsample_2x(g1, m1, mw, mh, g1_2, m1_2, &mw2, &mh2);
            downsample_2x(g2, m2, mw, mh, g2_2, m2_2, &mw2, &mh2);
            DispCand p_top[8];
            for (int i = 0; i < 8; i++) p_top[i] = (DispCand){0, 1e9};
            int min_d2 = -(mh2 * 75) / 100;
            int max_d2 = (mh2 * 88) / 100;
            for (int dy2 = min_d2; dy2 <= max_d2; dy2++) {
                if (dy2 == 0) continue;
                double e = match_gray_fast(g1_2, m1_2, g2_2, m2_2, mw2, mh2, dy2, 32);
                if (e < 0.35) insert_cand(p_top, 8, dy2, e);
            }
            for (int i = 0; i < 8; i++) {
                if (p_top[i].dy != 0) insert_cand(cands, 24, p_top[i].dy * 2, p_top[i].err * 10.0);
            }
        }
        free(g1_2); free(g2_2); free(m1_2); free(m2_2);
    }

    /* Full 1:1 native RGB refinement over all pooled candidates (±2px around each) */
    int best_dy = 0;
    double best_err = 1.0;
    for (int i = 0; i < 24; i++) {
        if (cands[i].dy == 0) continue;
        int lo = cands[i].dy - 2;
        int hi = cands[i].dy + 2;
        if (lo < min_d) lo = min_d;
        if (hi > max_d) hi = max_d;
        for (int dy = lo; dy <= hi; dy++) {
            if (dy == 0) continue;
            double e = match_rgb_fast(anchor_rgb, cur_rgb, full_w, mx0, my0, mw, mh, m1, m2, dy);
            /* Tiny forward-scroll tie-break only on near-exact ties (< 0.002) */
            bool better = (e < best_err - 0.002) ||
                          (fabs(e - best_err) <= 0.002 &&
                           ((dy > 0 && best_dy < 0) || (e < best_err && !(dy < 0 && best_dy > 0))));
            if (better) {
                best_err = e;
                best_dy = dy;
            }
        }
    }

    free(g1); free(g2); free(m1); free(m2);
    *out_dy = best_dy;
    *out_err = best_err;
    /* Strict acceptance: forward < 0.10, backward trim < 0.04 (blocks repeating-card false matches!) */
    if (best_dy > 0) return best_err < 0.10;
    if (best_dy < 0) return best_err < 0.04;
    return false;
}

static double row_rgb_diff(const uint8_t *a, const uint8_t *b, int x0, int x1) {
    if (x1 <= x0) return 0.0;
    uint64_t sum = 0;
    for (int x = x0; x < x1; x++) {
        int i = x * 3;
        sum += (uint64_t)abs((int)a[i] - (int)b[i]);
        sum += (uint64_t)abs((int)a[i + 1] - (int)b[i + 1]);
        sum += (uint64_t)abs((int)a[i + 2] - (int)b[i + 2]);
    }
    return (double)sum / (double)((size_t)(x1 - x0) * 3u);
}

static void col_mode_rgb(const uint8_t *anchor, const uint8_t *cur, int w,
                         int x, int y0, int y1, uint8_t out_rgb[3]) {
    /* Exact-color mode over pixels unchanged between anchor and cur (favors track over thumb) */
    uint8_t palette[32][3];
    int counts[32];
    int n_pal = 0;
    size_t rowbytes = (size_t)w * 3u;

    for (int pass = 0; pass < 2; pass++) {
        n_pal = 0;
        for (int y = y0; y < y1; y++) {
            const uint8_t *pa = anchor + (size_t)y * rowbytes + (size_t)x * 3u;
            const uint8_t *pc = cur + (size_t)y * rowbytes + (size_t)x * 3u;
            if (pass == 0) {
                if (abs((int)pa[0] - (int)pc[0]) > 3 ||
                    abs((int)pa[1] - (int)pc[1]) > 3 ||
                    abs((int)pa[2] - (int)pc[2]) > 3) continue;
            }
            int found = -1;
            for (int k = 0; k < n_pal; k++) {
                if (palette[k][0] == pa[0] && palette[k][1] == pa[1] && palette[k][2] == pa[2]) {
                    found = k; break;
                }
            }
            if (found >= 0) counts[found]++;
            else if (n_pal < 32) {
                palette[n_pal][0] = pa[0]; palette[n_pal][1] = pa[1]; palette[n_pal][2] = pa[2];
                counts[n_pal] = 1;
                n_pal++;
            }
        }
        if (n_pal > 0) break;
    }
    int best = 0;
    for (int k = 1; k < n_pal; k++) {
        if (counts[k] > counts[best]) best = k;
    }
    if (n_pal > 0) {
        out_rgb[0] = palette[best][0]; out_rgb[1] = palette[best][1]; out_rgb[2] = palette[best][2];
    } else {
        const uint8_t *pa = anchor + (size_t)y0 * rowbytes + (size_t)x * 3u;
        out_rgb[0] = pa[0]; out_rgb[1] = pa[1]; out_rgb[2] = pa[2];
    }
}

/* Detect right-edge moving scrollbar columns (mismatch against forward scroll dy) */
static void detect_and_lock_scrollbar(ScrollStitcher *st, const uint8_t *cur_rgb,
                                      int my0, int my1, int dy, int min_x) {
    if (dy <= 0 || st->w <= 120) return;
    int scan_lo = st->w - 22;
    if (scan_lo < min_x) scan_lo = min_x;
    if (scan_lo >= st->w) return;
    size_t rowbytes = (size_t)st->w * 3u;

    int found_x = -1;
    for (int x = scan_lo; x < st->w; x++) {
        int bad = 0;
        for (int y = my0; y < my1 - dy; y++) {
            const uint8_t *pa = st->anchor_rgb + (size_t)(y + dy) * rowbytes + (size_t)x * 3u;
            const uint8_t *pc = cur_rgb + (size_t)y * rowbytes + (size_t)x * 3u;
            if (abs((int)pa[0] - (int)pc[0]) > 6 ||
                abs((int)pa[1] - (int)pc[1]) > 6 ||
                abs((int)pa[2] - (int)pc[2]) > 6) bad++;
        }
        if (bad >= 6) { found_x = x; break; }
    }
    if (found_x < 0) return;
    if (st->w - found_x > 24) found_x = st->w - 24;

    if (!st->sbar_locked || found_x < st->sbar_x0) {
        int old_locked = st->sbar_locked;
        int old_x0 = st->sbar_x0;
        st->sbar_locked = true;
        st->sbar_x0 = found_x;
        for (int x = st->sbar_x0; x < st->w; x++) {
            int k = x - st->sbar_x0;
            col_mode_rgb(st->anchor_rgb, cur_rgb, st->w, x, my0, my1, st->sbar_col_rgb + k * 3);
        }
        /* Re-paint from top_cut so initial top thumb is also cleaned cleanly */
        if (!old_locked || found_x < old_x0) st->sbar_fill_y = my0;
    }
}

static void fill_masked_strips(ScrollStitcher *st, int copy_x0, int need_h) {
    size_t rowbytes = (size_t)st->w * 3u;

    /* 1. Extend static left sidebar cleanly using untouched row (bot_cut - 1) from frame 0 */
    if (copy_x0 >= 8 && st->bot_cut > 0) {
        int start_y = st->sidebar_fill_y;
        if (start_y < st->bot_cut || copy_x0 != st->prev_copy_x0) {
            start_y = st->bot_cut;
            st->prev_copy_x0 = copy_x0;
        }
        const uint8_t *ref_row = st->rgb + (size_t)(st->bot_cut - 1) * rowbytes;
        for (int y = start_y; y < need_h; y++) {
            memcpy(st->rgb + (size_t)y * rowbytes, ref_row, (size_t)copy_x0 * 3u);
        }
        if (need_h > st->sidebar_fill_y) st->sidebar_fill_y = need_h;
    }

    /* 2. Fill detected right scrollbar strip with clean per-column track background color */
    if (st->sbar_locked && st->sbar_x0 < st->w) {
        int start_y = st->sbar_fill_y;
        if (start_y < st->top_cut) start_y = st->top_cut;
        int sw_strip = st->w - st->sbar_x0;
        for (int y = start_y; y < need_h; y++) {
            memcpy(st->rgb + (size_t)y * rowbytes + (size_t)st->sbar_x0 * 3u,
                   st->sbar_col_rgb, (size_t)sw_strip * 3u);
        }
        if (need_h > st->sbar_fill_y) st->sbar_fill_y = need_h;
    }
}

int stitcher_add_frame(ScrollStitcher *st, const uint8_t *rgb24, int h) {
    if (!st || !st->rgb || !rgb24 || h < 20) return -1;
    size_t rowbytes = (size_t)st->w * 3u;
    size_t frame_bytes = rowbytes * (size_t)h;
    size_t gray_bytes = (size_t)st->w * (size_t)h;

    if (st->frame_count == 0) {
        if (!stitcher_ensure_cap(st, h)) return -1;
        memcpy(st->rgb, rgb24, frame_bytes);
        st->frame_h = h;
        st->h = h;
        st->cur_y = 0;
        st->top_cut = 0;
        st->bot_cut = h;
        st->bot_static = 0;
        st->dyn_x0 = 0;
        st->dyn_x1 = st->w;
        st->anchor_rgb = malloc(frame_bytes);
        st->anchor_gray = malloc(gray_bytes);
        if (!st->anchor_rgb || !st->anchor_gray) return -1;
        memcpy(st->anchor_rgb, rgb24, frame_bytes);
        rgb_to_gray(rgb24, st->anchor_gray, st->w, h);
        st->frame_count = 1;
        st->fail_streak = 0;
        st->last_match_err = 0.0;
        return h;
    }

    if (h != st->frame_h || !st->anchor_rgb || !st->anchor_gray) return -1;

    uint8_t *cur_gray = malloc(gray_bytes);
    if (!cur_gray) return -1;
    rgb_to_gray(rgb24, cur_gray, st->w, h);

    int rx0 = 0, ry0 = 0, rx1 = st->w, ry1 = h;
    if (!detect_diff_roi(st->anchor_gray, cur_gray, st->w, h, &rx0, &ry0, &rx1, &ry1)) {
        free(cur_gray);
        return 0; /* Unchanged (or only blinking caret / scrollbar) */
    }

    /* Candidate ROI bounds: commit to st ONLY if pyramid match succeeds! */
    int cand_top = st->static_locked ? (ry0 < st->top_cut ? ry0 : st->top_cut) : ry0;
    int cand_bot = st->static_locked ? (ry1 > st->bot_cut ? ry1 : st->bot_cut) : ry1;
    int cand_x0 = st->static_locked ? (rx0 < st->dyn_x0 ? rx0 : st->dyn_x0) : rx0;
    int cand_x1 = st->static_locked ? (rx1 > st->dyn_x1 ? rx1 : st->dyn_x1) : rx1;

    /* Trim right scrollbar strip from the matching region */
    int mx0 = cand_x0;
    int mx1 = cand_x1;
    if (st->w > 120 && mx1 > st->w - 18) mx1 = st->w - 18;
    if (mx1 - mx0 > 120 && mx1 == cand_x1) mx1 -= 18;
    int my0 = cand_top, my1 = cand_bot;
    int mw = mx1 - mx0, mh = my1 - my0;

    int dy = 0;
    double err = 1.0;
    bool ok = pyramid_match_dy(st->anchor_rgb, st->anchor_gray, rgb24, cur_gray,
                               st->w, mx0, my0, mw, mh, &dy, &err);
    st->last_match_err = err;
    if (!ok || dy == 0) {
        /* CRITICAL: Never overwrite anchor_rgb/anchor_gray on failed match! */
        st->fail_streak++;
        free(cur_gray);
        return -1;
    }

    /* Commit ROI bounds safely now that match is verified */
    st->top_cut = cand_top;
    st->bot_cut = cand_bot;
    st->bot_static = h - st->bot_cut;
    st->dyn_x0 = cand_x0;
    st->dyn_x1 = cand_x1;
    st->static_locked = true;

    if (dy > 0) {
        /* Forward scroll DOWN: find minimum-error seam in middle 50% of overlap */
        int ov = mh - dy;
        int seam_y = my0 + ov / 2;
        int s_lo = my0 + ov / 4;
        int s_hi = my1 - dy - ov / 4;
        if (s_lo < my0) s_lo = my0;
        if (s_hi > my1 - dy - 1) s_hi = my1 - dy - 1;
        if (s_hi >= s_lo) {
            double best_rd = 1e9;
            for (int y = s_lo; y <= s_hi; y++) {
                double rd = row_rgb_diff(st->anchor_rgb + (size_t)(y + dy) * rowbytes,
                                         rgb24 + (size_t)y * rowbytes, mx0, mx1);
                if (rd < best_rd) { best_rd = rd; seam_y = y; }
            }
        }
        if (seam_y < st->top_cut) seam_y = st->top_cut;
        if (seam_y >= st->bot_cut) seam_y = st->bot_cut - 1;

        int canvas_y = st->cur_y + dy + seam_y;
        int copy_rows = st->bot_cut - seam_y;
        int need_h = canvas_y + copy_rows;
        if (!stitcher_ensure_cap(st, need_h)) {
            st->fail_streak++;
            free(cur_gray);
            return -1;
        }
        int copy_x0 = (st->dyn_x0 >= 8) ? st->dyn_x0 : 0;
        detect_and_lock_scrollbar(st, rgb24, st->top_cut, st->bot_cut, dy, copy_x0 + 32);
        int copy_x1 = st->sbar_locked ? st->sbar_x0 : st->w;
        if (copy_x1 <= copy_x0) { copy_x0 = 0; copy_x1 = st->w; }

        size_t copy_bytes = (size_t)(copy_x1 - copy_x0) * 3u;
        for (int r = 0; r < copy_rows; r++) {
            memcpy(st->rgb + (size_t)(canvas_y + r) * rowbytes + (size_t)copy_x0 * 3u,
                   rgb24 + (size_t)(seam_y + r) * rowbytes + (size_t)copy_x0 * 3u,
                   copy_bytes);
        }
        if (need_h > st->h) st->h = need_h;
        fill_masked_strips(st, copy_x0, st->h);

        if (st->bot_static > 0) {
            uint8_t *nb = realloc(st->bot_static_rgb, (size_t)st->bot_static * rowbytes);
            if (nb) {
                st->bot_static_rgb = nb;
                memcpy(st->bot_static_rgb, rgb24 + (size_t)st->bot_cut * rowbytes,
                       (size_t)st->bot_static * rowbytes);
            }
        }
        st->cur_y += dy;
        memcpy(st->anchor_rgb, rgb24, frame_bytes);
        memcpy(st->anchor_gray, cur_gray, gray_bytes);
        free(cur_gray);
        st->fail_streak = 0;
        st->frame_count++;
        return dy;
    }

    /* Scroll-back UP: trim canvas cleanly if within bounds */
    int next_y = st->cur_y + dy;
    if (next_y >= 0) {
        int new_h = next_y + st->bot_cut;
        if (new_h < st->bot_cut) new_h = st->bot_cut;
        st->h = new_h;
        if (st->sidebar_fill_y > new_h) st->sidebar_fill_y = new_h;
        if (st->sbar_fill_y > new_h) st->sbar_fill_y = new_h;
        st->cur_y = next_y;
        if (st->bot_static > 0) {
            uint8_t *nb = realloc(st->bot_static_rgb, (size_t)st->bot_static * rowbytes);
            if (nb) {
                st->bot_static_rgb = nb;
                memcpy(st->bot_static_rgb, rgb24 + (size_t)st->bot_cut * rowbytes,
                       (size_t)st->bot_static * rowbytes);
            }
        }
        memcpy(st->anchor_rgb, rgb24, frame_bytes);
        memcpy(st->anchor_gray, cur_gray, gray_bytes);
        free(cur_gray);
        st->fail_streak = 0;
        return -2;
    }

    free(cur_gray);
    return -1;
}

cairo_surface_t *stitcher_finalize_surface(const ScrollStitcher *st) {
    if (!st || !st->rgb || st->w <= 0 || st->h <= 0) return NULL;
    int add_bot = (st->static_locked && st->bot_static > 0 && st->bot_static_rgb) ? st->bot_static : 0;
    int total_h = st->h + add_bot;
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, st->w, total_h);
    if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(surf); return NULL; }
    cairo_surface_flush(surf);
    uint8_t *dst_base = cairo_image_surface_get_data(surf);
    int dst_stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < total_h; y++) {
        const uint8_t *src = (y < st->h)
            ? (st->rgb + (size_t)y * (size_t)st->w * 3u)
            : (st->bot_static_rgb + (size_t)(y - st->h) * (size_t)st->w * 3u);
        uint32_t *dst = (uint32_t *)(dst_base + (size_t)y * (size_t)dst_stride);
        for (int x = 0; x < st->w; x++) {
            dst[x] = 0xFF000000U | ((uint32_t)src[x * 3] << 16) |
                     ((uint32_t)src[x * 3 + 1] << 8) | src[x * 3 + 2];
        }
    }
    cairo_surface_mark_dirty(surf);
    return surf;
}

/* ---- Interactive Long Screenshot UI + Non-Overlapping Side Preview ---- */
typedef struct {
    Rect rect;
    GtkWidget *border_win;
    GtkWidget *hud_win;
    GtkWidget *preview_win;
    GtkWidget *preview_area;
    GtkWidget *lbl_info;
    GtkWidget *btn_auto;
    ScrollStitcher st;
    uint8_t *scratch_rgb;
    guint poll_timer;
    guint scroll_timer;
    bool auto_scrolling;
    int preview_h;
    int preview_max_h;
    int preview_x;
    int preview_y;
    int same_streak;
} LongShotState;

static LongShotState g_ls;

static void ls_fit_preview(void) {
    if (!g_ls.preview_win || !g_ls.preview_area || g_ls.st.w <= 0) return;
    int pw = 120;
    int total_h = g_ls.st.h + (g_ls.st.static_locked ? g_ls.st.bot_static : 0);
    if (total_h < 1) total_h = g_ls.rect.h;
    double scale = (double)(pw - 8) / (double)g_ls.st.w;
    int want_h = (int)(total_h * scale + 0.5) + 8;
    if (want_h < 80) want_h = 80;
    if (want_h > g_ls.preview_max_h) want_h = g_ls.preview_max_h;
    if (want_h != g_ls.preview_h) {
        g_ls.preview_h = want_h;
        gtk_widget_set_size_request(g_ls.preview_area, pw, want_h);
        gtk_window_resize(GTK_WINDOW(g_ls.preview_win), pw, want_h);
        Display *dpy = capture_xdisplay();
        int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
        int py = g_ls.rect.y;
        if (py + want_h > sh - 6) py = sh - want_h - 6;
        if (py < 6) py = 6;
        if (py != g_ls.preview_y) {
            g_ls.preview_y = py;
            gtk_window_move(GTK_WINDOW(g_ls.preview_win), g_ls.preview_x, py);
        }
    }
}

static void surface_to_rgb24(cairo_surface_t *surf, uint8_t *out_rgb) {
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf), h = cairo_image_surface_get_height(surf);
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    for (int y = 0; y < h; y++) {
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        uint8_t *d = out_rgb + (size_t)y * (size_t)w * 3u;
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];
            d[x * 3] = (uint8_t)((px >> 16) & 0xFFu);
            d[x * 3 + 1] = (uint8_t)((px >> 8) & 0xFFu);
            d[x * 3 + 2] = (uint8_t)(px & 0xFFu);
        }
    }
}

static void ls_update_label(bool warn_fail) {
    char buf[160];
    int total_h = g_ls.st.h + (g_ls.st.static_locked ? g_ls.st.bot_static : 0);
    if (warn_fail) {
        snprintf(buf, sizeof(buf), "⚠ 滚动过快，请微幅回滚 · %d×%d", g_ls.st.w, total_h);
    } else {
        snprintf(buf, sizeof(buf), "%d × %d px · %d 帧", g_ls.st.w, total_h, g_ls.st.frame_count);
    }
    gtk_label_set_text(GTK_LABEL(g_ls.lbl_info), buf);
    ls_fit_preview();
    if (g_ls.preview_area) gtk_widget_queue_draw(g_ls.preview_area);
}

static gboolean ls_preview_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_source_rgb(cr, 0.09, 0.10, 0.14);
    cairo_paint(cr);
    if (!g_ls.st.rgb || g_ls.st.w <= 0 || g_ls.st.h <= 0) return TRUE;

    cairo_surface_t *full = stitcher_finalize_surface(&g_ls.st);
    if (!full) return TRUE;
    int fw = cairo_image_surface_get_width(full), fh = cairo_image_surface_get_height(full);
    double scale = (double)(ww - 8) / fw;
    double drawn_h = fh * scale;
    cairo_save(cr);
    cairo_rectangle(cr, 4, 4, ww - 8, wh - 8);
    cairo_clip(cr);
    double oy = drawn_h > (wh - 8) ? (wh - 4 - drawn_h) : 4.0;
    cairo_translate(cr, 4.0, oy);
    cairo_scale(cr, scale, scale);
    cairo_set_source_surface(cr, full, 0, 0);
    cairo_paint(cr);
    cairo_restore(cr);
    cairo_surface_destroy(full);

    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.78);
    cairo_set_line_width(cr, 1.0);
    cairo_rectangle(cr, 0.5, 0.5, ww - 1.0, wh - 1.0);
    cairo_stroke(cr);
    return TRUE;
}

static void ls_cleanup(void) {
    if (g_ls.poll_timer) { g_source_remove(g_ls.poll_timer); g_ls.poll_timer = 0; }
    if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
    g_ls.auto_scrolling = false;
    GtkWidget *ws[] = { g_ls.border_win, g_ls.hud_win, g_ls.preview_win };
    for (int i = 0; i < 3; i++) {
        if (ws[i]) {
            GdkWindow *gw = gtk_widget_get_window(ws[i]);
            if (gw) app_unregister_own_window(GDK_WINDOW_XID(gw));
            gtk_widget_destroy(ws[i]);
        }
    }
    g_ls.border_win = g_ls.hud_win = g_ls.preview_win = g_ls.preview_area = NULL;
    free(g_ls.scratch_rgb);
    g_ls.scratch_rgb = NULL;
    stitcher_free(&g_ls.st);
    g_app.longshot_active = false;
    malloc_trim(0);
}

static void ls_capture_step(void) {
    cairo_surface_t *s = capture_region_shm(g_ls.rect.x, g_ls.rect.y, g_ls.rect.w, g_ls.rect.h);
    if (!s) return;
    if (cairo_image_surface_get_width(s) == g_ls.rect.w &&
        cairo_image_surface_get_height(s) == g_ls.rect.h) {
        surface_to_rgb24(s, g_ls.scratch_rgb);
        int dy = stitcher_add_frame(&g_ls.st, g_ls.scratch_rgb, g_ls.rect.h);
        if (dy > 0 || dy == -2) {
            g_ls.same_streak = 0;
            ls_update_label(false);
        } else if (dy == -1 && g_ls.st.fail_streak >= 1) {
            ls_update_label(true);
        } else if (dy == 0 && g_ls.auto_scrolling) {
            if (++g_ls.same_streak >= 4) {
                g_ls.auto_scrolling = false;
                if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
                gtk_button_set_label(GTK_BUTTON(g_ls.btn_auto), "自动滚动");
                sholuna_notify("Sholuna 长截图", "已滚动到底部，自动停止");
            }
        }
    }
    cairo_surface_destroy(s);
}

static gboolean ls_poll_cb(gpointer d) { (void)d; ls_capture_step(); return G_SOURCE_CONTINUE; }

static gboolean ls_auto_scroll_cb(gpointer d) {
    (void)d;
    if (!g_ls.auto_scrolling) return G_SOURCE_REMOVE;
    Display *dpy = capture_xdisplay();
    if (dpy) {
        int tx = (g_ls.rect.w > 120) ? (g_ls.rect.x + g_ls.rect.w - 36) : (g_ls.rect.x + g_ls.rect.w / 2);
        int ty = g_ls.rect.y + g_ls.rect.h / 2;
        int steps = g_app.cfg.scroll_steps;
        if (steps < 1) steps = 2;
        if (steps > 3) steps = 3;
        XWarpPointer(dpy, None, DefaultRootWindow(dpy), 0, 0, 0, 0, tx, ty);
        for (int i = 0; i < steps; i++) {
            XTestFakeButtonEvent(dpy, 5, True, CurrentTime);
            XTestFakeButtonEvent(dpy, 5, False, CurrentTime);
        }
        XFlush(dpy);
    }
    return G_SOURCE_CONTINUE;
}

static void ls_toggle_auto_cb(GtkButton *b, gpointer d) {
    (void)d;
    g_ls.auto_scrolling = !g_ls.auto_scrolling;
    g_ls.same_streak = 0;
    if (g_ls.auto_scrolling) {
        gtk_button_set_label(GTK_BUTTON(g_ls.btn_auto), "暂停滚动");
        if (g_ls.scroll_timer) g_source_remove(g_ls.scroll_timer);
        guint iv = g_app.cfg.scroll_interval_ms >= 200 ? (guint)g_app.cfg.scroll_interval_ms : 260;
        if (iv > 800) iv = 260;
        g_ls.scroll_timer = g_timeout_add(iv, ls_auto_scroll_cb, NULL);
    } else {
        gtk_button_set_label(GTK_BUTTON(g_ls.btn_auto), "自动滚动");
        if (g_ls.scroll_timer) { g_source_remove(g_ls.scroll_timer); g_ls.scroll_timer = 0; }
    }
}

static void ls_finish_cb(GtkButton *b, gpointer d) {
    (void)b;
    bool to_pin = GPOINTER_TO_INT(d) != 0;
    cairo_surface_t *out = stitcher_finalize_surface(&g_ls.st);
    Rect r = g_ls.rect;
    ls_cleanup();
    if (!out) return;
    if (to_pin) pin_create_from_surface(out, r.x, r.y, NULL);
    else clipboard_export_surface(out, g_app.cfg.copy_mode, g_app.cfg.upscale_2x, NULL, 0);
    cairo_surface_destroy(out);
}

static void ls_cancel_cb(GtkButton *b, gpointer d) { (void)b; (void)d; ls_cleanup(); }

static gboolean ls_key_cb(GtkWidget *w, GdkEventKey *ev, gpointer d) {
    (void)w; (void)d;
    guint kv = ev->keyval;
    if (kv == GDK_KEY_Escape) { ls_cleanup(); return TRUE; }
    if (kv == GDK_KEY_space || kv == GDK_KEY_Return || kv == GDK_KEY_KP_Enter) {
        ls_finish_cb(NULL, GINT_TO_POINTER(0)); return TRUE;
    }
    if (kv == GDK_KEY_a || kv == GDK_KEY_A) {
        ls_toggle_auto_cb(NULL, NULL); return TRUE;
    }
    return FALSE;
}

static gboolean ls_border_draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d;
    int ww = gtk_widget_get_allocated_width(w), wh = gtk_widget_get_allocated_height(w);
    cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
    cairo_set_source_rgba(cr, 0, 0, 0, 0); cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
    cairo_set_source_rgba(cr, 0.13, 0.65, 0.95, 0.95);
    cairo_set_line_width(cr, 3.0);
    cairo_rectangle(cr, 1.5, 1.5, ww - 3.0, wh - 3.0);
    cairo_stroke(cr);
    return TRUE;
}

void longshot_start(Rect r) {
    if (g_app.longshot_active || g_app.recorder_active) return;
    memset(&g_ls, 0, sizeof(g_ls));
    g_ls.rect = r;
    if (!stitcher_init(&g_ls.st, r.w, 32000)) return;
    g_ls.scratch_rgb = malloc((size_t)r.w * (size_t)r.h * 3u);
    if (!g_ls.scratch_rgb) { stitcher_free(&g_ls.st); return; }
    g_app.longshot_active = true;

    int pad = 4;
    GtkWidget *bw = gtk_window_new(GTK_WINDOW_POPUP);
    gtk_widget_set_app_paintable(bw, TRUE);
    GdkVisual *vis = gdk_screen_get_rgba_visual(gtk_widget_get_screen(bw));
    if (vis) gtk_widget_set_visual(bw, vis);
    gtk_window_set_default_size(GTK_WINDOW(bw), r.w + pad * 2, r.h + pad * 2);
    gtk_window_move(GTK_WINDOW(bw), r.x - pad, r.y - pad);
    g_signal_connect(bw, "draw", G_CALLBACK(ls_border_draw), NULL);
    gtk_widget_show_all(bw);
    GdkWindow *bgw = gtk_widget_get_window(bw);
    if (bgw) {
        cairo_region_t *empty = cairo_region_create();
        gtk_widget_input_shape_combine_region(bw, empty);
        gdk_window_input_shape_combine_region(bgw, empty, 0, 0);
        cairo_region_destroy(empty);
        app_register_own_window(GDK_WINDOW_XID(bgw));
    }
    g_ls.border_win = bw;

    /* Non-overlapping side thumbnail preview: place ONLY if it fits strictly outside rect */
    Display *dpy = capture_xdisplay();
    int sw = dpy ? DisplayWidth(dpy, DefaultScreen(dpy)) : 1920;
    int sh = dpy ? DisplayHeight(dpy, DefaultScreen(dpy)) : 1080;
    int pw = 120, gap = 14;
    int px = -1;
    if (r.x + r.w + pw + gap <= sw) px = r.x + r.w + gap;
    else if (r.x >= pw + gap) px = r.x - pw - gap;

    if (px >= 0) {
        int max_ph = r.h < 420 ? r.h : 420;
        if (max_ph < 180) max_ph = 180;
        double scale = (double)(pw - 8) / (double)(r.w > 0 ? r.w : 1);
        int ph = (int)(r.h * scale + 0.5) + 8;
        if (ph < 80) ph = 80;
        if (ph > max_ph) ph = max_ph;
        int py = r.y;
        if (py + ph > sh - 6) py = sh - ph - 6;
        if (py < 6) py = 6;
        g_ls.preview_x = px;
        g_ls.preview_y = py;
        g_ls.preview_h = ph;
        g_ls.preview_max_h = max_ph;
        GtkWidget *prw = gtk_window_new(GTK_WINDOW_POPUP);
        gtk_window_set_default_size(GTK_WINDOW(prw), pw, ph);
        gtk_window_move(GTK_WINDOW(prw), px, py);
        g_ls.preview_area = gtk_drawing_area_new();
        gtk_widget_set_size_request(g_ls.preview_area, pw, ph);
        g_signal_connect(g_ls.preview_area, "draw", G_CALLBACK(ls_preview_draw), NULL);
        gtk_container_add(GTK_CONTAINER(prw), g_ls.preview_area);
        gtk_widget_show_all(prw);
        GdkWindow *pgw = gtk_widget_get_window(prw);
        if (pgw) app_register_own_window(GDK_WINDOW_XID(pgw));
        g_ls.preview_win = prw;
    }

    /* Dark frosted control HUD strictly outside rect when space allows */
    GtkWidget *hw = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(hw), "Sholuna 长截图");
    gtk_window_set_decorated(GTK_WINDOW(hw), FALSE);
    gtk_window_set_keep_above(GTK_WINDOW(hw), TRUE);
    gtk_window_set_skip_taskbar_hint(GTK_WINDOW(hw), TRUE);
    gtk_style_context_add_class(gtk_widget_get_style_context(hw), "sholuna-hud");

    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    g_ls.lbl_info = gtk_label_new("等待滚动...");
    g_ls.btn_auto = gtk_button_new_with_label("自动滚动");
    GtkWidget *btn_done = gtk_button_new_with_label("完成并复制");
    gtk_style_context_add_class(gtk_widget_get_style_context(btn_done), "sholuna-accent");
    GtkWidget *btn_pin = gtk_button_new_with_label("贴图");
    GtkWidget *btn_cancel = gtk_button_new_with_label("取消");

    g_signal_connect(g_ls.btn_auto, "clicked", G_CALLBACK(ls_toggle_auto_cb), NULL);
    g_signal_connect(btn_done, "clicked", G_CALLBACK(ls_finish_cb), GINT_TO_POINTER(0));
    g_signal_connect(btn_pin, "clicked", G_CALLBACK(ls_finish_cb), GINT_TO_POINTER(1));
    g_signal_connect(btn_cancel, "clicked", G_CALLBACK(ls_cancel_cb), NULL);

    gtk_box_pack_start(GTK_BOX(box), g_ls.lbl_info, FALSE, FALSE, 4);
    gtk_box_pack_start(GTK_BOX(box), g_ls.btn_auto, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_done, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_pin, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), btn_cancel, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(hw), box);

    int hy = 8, hx = r.x < 10 ? 10 : r.x;
    if (r.y + r.h + 56 <= sh) hy = r.y + r.h + 10;
    else if (r.y >= 56) hy = r.y - 52;
    else { hx = 10; hy = 10; }
    gtk_widget_add_events(hw, GDK_KEY_PRESS_MASK);
    g_signal_connect(hw, "key-press-event", G_CALLBACK(ls_key_cb), NULL);
    gtk_window_move(GTK_WINDOW(hw), hx, hy);
    gtk_widget_show_all(hw);
    GdkWindow *hgw = gtk_widget_get_window(hw);
    if (hgw) app_register_own_window(GDK_WINDOW_XID(hgw));
    g_ls.hud_win = hw;

    ls_capture_step();
    g_ls.poll_timer = g_timeout_add(160, ls_poll_cb, NULL);
}
