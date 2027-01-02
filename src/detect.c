#include "sholuna.h"

#include <atspi/atspi.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define MAX_PANES 256
#define MAX_TOP_WINS 4
#define MAX_SPLIT_LINES 24

typedef struct {
    Rect rect;
    int z_group;
} Pane;

static inline int ch_max_diff(uint32_t a, uint32_t b) {
    int dr = abs((int)((a >> 16) & 0xFFu) - (int)((b >> 16) & 0xFFu));
    int dg = abs((int)((a >> 8) & 0xFFu) - (int)((b >> 8) & 0xFFu));
    int db = abs((int)(a & 0xFFu) - (int)(b & 0xFFu));
    int m = dr > dg ? dr : dg;
    return m > db ? m : db;
}

static inline int rgb_max_diff_ref(uint32_t px, int br, int bg, int bb) {
    int dr = abs((int)((px >> 16) & 0xFFu) - br);
    int dg = abs((int)((px >> 8) & 0xFFu) - bg);
    int db = abs((int)(px & 0xFFu) - bb);
    int m = dr > dg ? dr : dg;
    return m > db ? m : db;
}

static inline uint32_t get_px(const uint8_t *data, int stride, int x, int y) {
    return *(const uint32_t *)(data + (size_t)y * (size_t)stride + (size_t)x * 4u);
}

/* One reusable 5-bit color histogram shared by every pane (no per-pane 900 KB calloc) */
typedef struct {
    uint32_t hist_cnt[32768];
    uint64_t hist_r[32768];
    uint64_t hist_g[32768];
    uint64_t hist_b[32768];
    uint16_t touched[32768];
    int ntouched;
} DetectScratch;

static void detect_scratch_reset(DetectScratch *sc) {
    for (int i = 0; i < sc->ntouched; i++) {
        int b = (int)sc->touched[i];
        sc->hist_cnt[b] = 0;
        sc->hist_r[b] = 0;
        sc->hist_g[b] = 0;
        sc->hist_b[b] = 0;
    }
    sc->ntouched = 0;
}

static void push_visual_rect(WinRectList *list, Rect r, Rect clip, Rect win_rect, int z_group) {
    if (!list || list->count >= MAX_WIN_RECTS) return;
    int x1 = r.x < clip.x ? clip.x : r.x;
    int y1 = r.y < clip.y ? clip.y : r.y;
    int x2 = (r.x + r.w) > (clip.x + clip.w) ? (clip.x + clip.w) : (r.x + r.w);
    int y2 = (r.y + r.h) > (clip.y + clip.h) ? (clip.y + clip.h) : (r.y + r.h);
    int rw = x2 - x1, rh = y2 - y1;
    if (rw < 18 || rh < 16) return;

    int64_t area = (int64_t)rw * (int64_t)rh;
    int64_t warea = (int64_t)win_rect.w * (int64_t)win_rect.h;
    if (warea > 0 && area > (warea * 96) / 100) return;

    for (int i = 0; i < list->count; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->z_group != z_group) continue;
        if (abs(e->rect.x - x1) <= 4 && abs(e->rect.y - y1) <= 4 &&
            abs(e->rect.w - rw) <= 4 && abs(e->rect.h - rh) <= 4) {
            return;
        }
    }
    list->items[list->count].rect = (Rect){x1, y1, rw, rh};
    list->items[list->count].z_group = z_group;
    list->items[list->count].is_child = true;
    list->count++;
}

static int cluster_lines(const bool *flags, int start, int end, int *out_pos, int max_out) {
    int n = 0;
    int i = start;
    while (i < end && n < max_out) {
        if (!flags[i]) { i++; continue; }
        int j = i;
        while (j + 1 < end && (flags[j + 1] || (j + 2 < end && flags[j + 2]) ||
                               (j + 3 < end && flags[j + 3]) || (j + 4 < end && flags[j + 4]))) {
            if (j - i > 10 && !flags[j + 1]) break;
            j++;
        }
        /* Advance strictly to last true flag in this cluster */
        int last = j;
        while (last > i && !flags[last]) last--;
        out_pos[n++] = (i + last) / 2;
        i = last + 5;
    }
    return n;
}

static void record_pane(Pane *panes, int *pane_count, Rect r, int z_group) {
    if (*pane_count >= MAX_PANES) return;
    panes[*pane_count].rect = r;
    panes[*pane_count].z_group = z_group;
    (*pane_count)++;
}

/* Pass A: Color-aware recursive XY-Cut structural panel splitter (depth <= 3) */
static void xy_split_pane(const uint8_t *data, int stride, Rect r, Rect win_rect, int z_group,
                          int depth, WinRectList *list, Pane *leaves, int *leaf_count) {
    if (depth >= 3 || r.w < 120 || r.h < 72) {
        record_pane(leaves, leaf_count, r, z_group);
        return;
    }

    int x0 = r.x, y0 = r.y, x1 = r.x + r.w, y1 = r.y + r.h;
    int h = r.h, w = r.w;
    int y_step = h > 400 ? 2 : 1;
    int x_step = w > 500 ? 2 : 1;
    int y_samples = (h - 4 + y_step - 1) / y_step;
    int x_samples = (w - 4 + x_step - 1) / x_step;
    if (y_samples < 12 || x_samples < 12) {
        record_pane(leaves, leaf_count, r, z_group);
        return;
    }

    bool *vflags = calloc((size_t)w, sizeof(bool));
    bool *hflags = calloc((size_t)h, sizeof(bool));
    if (!vflags || !hflags) {
        free(vflags); free(hflags);
        record_pane(leaves, leaf_count, r, z_group);
        return;
    }

    /* Detect vertical divider columns: row-major accumulation (one sequential pass) */
    {
        int *v_edge = calloc((size_t)w, sizeof(int));
        int *v_band = calloc((size_t)w, sizeof(int));
        if (!v_edge || !v_band) {
            free(v_edge); free(v_band);
            free(vflags); free(hflags);
            record_pane(leaves, leaf_count, r, z_group);
            return;
        }
        for (int gy = y0 + 2; gy < y1 - 2; gy += y_step) {
            for (int lx = 24; lx < w - 24; lx++) {
                int gx = x0 + lx;
                uint32_t pl = get_px(data, stride, gx - 1, gy);
                uint32_t pr = get_px(data, stride, gx, gy);
                if (ch_max_diff(pl, pr) >= 10) v_edge[lx]++;
                if (gx >= x0 + 3 && gx + 2 < x1) {
                    uint32_t bl = get_px(data, stride, gx - 3, gy);
                    uint32_t br = get_px(data, stride, gx + 2, gy);
                    if (ch_max_diff(bl, br) >= 8) v_band[lx]++;
                }
            }
        }
        for (int lx = 24; lx < w - 24; lx++) {
            if (v_edge[lx] * 100 >= y_samples * 68 || v_band[lx] * 100 >= y_samples * 75)
                vflags[lx] = true;
        }
        free(v_edge); free(v_band);
    }

    /* Detect horizontal divider rows */
    for (int ly = 20; ly < h - 20; ly++) {
        int gy = y0 + ly;
        int edge_cnt = 0, band_cnt = 0;
        for (int gx = x0 + 2; gx < x1 - 2; gx += x_step) {
            uint32_t pt = get_px(data, stride, gx, gy - 1);
            uint32_t pb = get_px(data, stride, gx, gy);
            if (ch_max_diff(pt, pb) >= 10) edge_cnt++;
            if (gy >= y0 + 3 && gy + 2 < y1) {
                uint32_t bt = get_px(data, stride, gx, gy - 3);
                uint32_t bb = get_px(data, stride, gx, gy + 2);
                if (ch_max_diff(bt, bb) >= 8) band_cnt++;
            }
        }
        if (edge_cnt * 100 >= x_samples * 68 || band_cnt * 100 >= x_samples * 75) {
            hflags[ly] = true;
        }
    }

    int vsplits[MAX_SPLIT_LINES], hsplits[MAX_SPLIT_LINES];
    int nv = cluster_lines(vflags, 24, w - 24, vsplits, MAX_SPLIT_LINES);
    int nh = cluster_lines(hflags, 20, h - 20, hsplits, MAX_SPLIT_LINES);
    free(vflags); free(hflags);

    if (nv == 0 && nh == 0) {
        record_pane(leaves, leaf_count, r, z_group);
        return;
    }

    /* Prefer cutting along the axis with strongest/cleanest layout split first */
    int cuts[MAX_SPLIT_LINES + 2];
    int ncuts = 0;
    bool cut_vert = false;
    if (nv > 0 && nh > 0) {
        /* If height > width or both exist at depth 0, prefer horizontal header or vertical sidebar */
        cut_vert = (nv <= nh && r.w >= r.h);
        if (depth == 0 && nv == 1 && nh >= 1) cut_vert = true;
    } else {
        cut_vert = (nv > 0);
    }

    bool made_sub = false;
    cuts[ncuts++] = 0;
    if (cut_vert) {
        for (int i = 0; i < nv; i++) {
            if (vsplits[i] - cuts[ncuts - 1] >= 56 && w - vsplits[i] >= 56) {
                cuts[ncuts++] = vsplits[i];
            }
        }
        cuts[ncuts++] = w;
        if (ncuts >= 3) {
            made_sub = true;
            for (int i = 0; i < ncuts - 1; i++) {
                Rect sub = { x0 + cuts[i], y0, cuts[i + 1] - cuts[i], h };
                if (sub.w >= 56 && sub.h >= 32) {
                    push_visual_rect(list, sub, r, win_rect, z_group);
                    xy_split_pane(data, stride, sub, win_rect, z_group, depth + 1,
                                  list, leaves, leaf_count);
                }
            }
        }
    } else {
        for (int i = 0; i < nh; i++) {
            if (hsplits[i] - cuts[ncuts - 1] >= 32 && h - hsplits[i] >= 32) {
                cuts[ncuts++] = hsplits[i];
            }
        }
        cuts[ncuts++] = h;
        if (ncuts >= 3) {
            made_sub = true;
            for (int i = 0; i < ncuts - 1; i++) {
                Rect sub = { x0, y0 + cuts[i], w, cuts[i + 1] - cuts[i] };
                if (sub.w >= 56 && sub.h >= 32) {
                    push_visual_rect(list, sub, r, win_rect, z_group);
                    xy_split_pane(data, stride, sub, win_rect, z_group, depth + 1,
                                  list, leaves, leaf_count);
                }
            }
        }
    }

    if (!made_sub) record_pane(leaves, leaf_count, r, z_group);
}

/* Pass B: Geometric H/V segment extraction + direction-aware rounded-corner pairing (radius 0..28px) */
typedef struct { int y, x0, x1; } HSeg;
typedef struct { int x, y0, y1; } VSeg;

static int uf_find(int *p, int x) {
    while (p[x] != x) { p[x] = p[p[x]]; x = p[x]; }
    return x;
}

static void uf_union(int *p, int a, int b) {
    int ra = uf_find(p, a), rb = uf_find(p, b);
    if (ra != rb) p[rb] = ra;
}

static void detect_edge_boxes_in_pane(const uint8_t *data, int stride, Rect pane, Rect win_rect,
                                      int z_group, WinRectList *list, const int *owner,
                                      int ow, int oh) {
    /* Inset 2px so pane dividers don't fuse sibling cards into one bounding box */
    int x0 = pane.x + 2, y0 = pane.y + 2;
    int x1 = pane.x + pane.w - 2, y1 = pane.y + pane.h - 2;
    int w = x1 - x0, h = y1 - y0;
    if (w < 24 || h < 20) return;

    int seg_cap = 3072;
    HSeg *hsegs = malloc((size_t)seg_cap * sizeof(HSeg));
    VSeg *vsegs = malloc((size_t)seg_cap * sizeof(VSeg));
    if (!hsegs || !vsegs) { free(hsegs); free(vsegs); return; }
    int nh = 0, nv = 0;

    /* Extract straight horizontal edge segments (Gy >= 9, len >= 16px) */
    for (int gy = y0 + 1; gy < y1 && nh < seg_cap; gy++) {
        int oy = gy >> 1;
        if (oy >= oh) continue;
        int run = 0;
        for (int gx = x0; gx <= x1; gx++) {
            bool is_edge = false;
            if (gx < x1) {
                int ox = gx >> 1;
                if (ox < ow && owner[(size_t)oy * (size_t)ow + (size_t)ox] == z_group) {
                    is_edge = (ch_max_diff(get_px(data, stride, gx, gy),
                                           get_px(data, stride, gx, gy - 1)) >= 9);
                }
            }
            if (is_edge) {
                run++;
            } else {
                if (run >= 16 && nh < seg_cap) {
                    hsegs[nh++] = (HSeg){ gy, gx - run, gx - 1 };
                }
                run = 0;
            }
        }
    }

    /* Extract straight vertical edge segments row-major: one sequential cache-friendly pass */
    {
        int *v_run = calloc((size_t)w, sizeof(int));
        int *v_start = calloc((size_t)w, sizeof(int));
        if (!v_run || !v_start) {
            free(v_run); free(v_start);
            free(hsegs); free(vsegs);
            return;
        }
        for (int gy = y0; gy <= y1; gy++) {
            int oy = gy >> 1;
            bool row_ok = (gy < y1 && oy < oh);
            const int *orow = row_ok ? owner + (size_t)oy * (size_t)ow : NULL;
            for (int gx = x0 + 1; gx < x1; gx++) {
                int lx = gx - x0 - 1;
                bool is_edge = false;
                if (row_ok) {
                    int ox = gx >> 1;
                    if (ox < ow && orow[ox] == z_group) {
                        is_edge = (ch_max_diff(get_px(data, stride, gx, gy),
                                               get_px(data, stride, gx - 1, gy)) >= 9);
                    }
                }
                if (is_edge) {
                    if (v_run[lx] == 0) v_start[lx] = gy;
                    v_run[lx]++;
                } else if (v_run[lx] > 0) {
                    if (v_run[lx] >= 10 && nv < seg_cap)
                        vsegs[nv++] = (VSeg){ gx, v_start[lx], v_start[lx] + v_run[lx] - 1 };
                    v_run[lx] = 0;
                }
            }
        }
        for (int lx = 0; lx < w - 1; lx++) {
            if (v_run[lx] >= 10 && nv < seg_cap)
                vsegs[nv++] = (VSeg){ x0 + 1 + lx, v_start[lx], v_start[lx] + v_run[lx] - 1 };
        }
        free(v_run); free(v_start);
    }

    int total = nh + nv;
    if (total < 4) { free(hsegs); free(vsegs); return; }

    /* Direction-aware L-corner pairing handles sharp AND rounded cards (radius 0..28px)
     * without bridging separate stacked cards or leaking through interior text! */
    int *par = malloc((size_t)total * sizeof(int));
    int *comp_h = calloc((size_t)total, sizeof(int));
    int *comp_v = calloc((size_t)total, sizeof(int));
    int *minx = malloc((size_t)total * sizeof(int));
    int *maxx = malloc((size_t)total * sizeof(int));
    int *miny = malloc((size_t)total * sizeof(int));
    int *maxy = malloc((size_t)total * sizeof(int));
    if (!par || !comp_h || !comp_v || !minx || !maxx || !miny || !maxy) {
        free(hsegs); free(vsegs); free(par); free(comp_h); free(comp_v);
        free(minx); free(maxx); free(miny); free(maxy);
        return;
    }
    for (int i = 0; i < total; i++) {
        par[i] = i;
        minx[i] = INT_MAX; maxx[i] = -1;
        miny[i] = INT_MAX; maxy[i] = -1;
    }

    const int R_MAX = 28;
    const int TOL = 4;
    /* Spatial buckets over VSeg.x: each HSeg only tests verticals near its two ends */
    int nb = (w >> 5) + 4;
    int *vhead = malloc((size_t)nb * sizeof(int));
    int *vnext = nv > 0 ? malloc((size_t)nv * sizeof(int)) : NULL;
    if (!vhead || (nv > 0 && !vnext)) { free(vhead); free(vnext); vhead = NULL; vnext = NULL; }
    if (vhead && (nv == 0 || vnext)) {
    for (int b = 0; b < nb; b++) vhead[b] = -1;
    for (int vi = 0; vi < nv; vi++) {
        int b = (vsegs[vi].x - x0) >> 5;
        if (b < 0) b = 0;
        if (b >= nb) b = nb - 1;
        vnext[vi] = vhead[b];
        vhead[b] = vi;
    }
    for (int hi = 0; hi < nh; hi++) {
        HSeg hs = hsegs[hi];
        int blo = (hs.x0 - R_MAX - x0) >> 5;
        int bmid = (hs.x0 + TOL - x0) >> 5;    /* last bucket that can hold a left corner */
        int bstart = (hs.x1 - TOL - x0) >> 5;  /* first bucket that can hold a right corner */
        int bhi = (hs.x1 + R_MAX - x0) >> 5;
        if (blo < 0) blo = 0;
        if (bhi >= nb) bhi = nb - 1;
        for (int b = blo; b <= bhi; b++) {
            if (b > bmid && b < bstart) continue;
            for (int vi = vhead[b]; vi >= 0; vi = vnext[vi]) {
                VSeg vs = vsegs[vi];
                /* Quick bbox reject */
                if (vs.x < hs.x0 - R_MAX || vs.x > hs.x1 + R_MAX) continue;
                if (hs.y < vs.y0 - R_MAX || hs.y > vs.y1 + R_MAX) continue;

                int dy_top = vs.y0 - hs.y;   /* >= -TOL && <= R_MAX: H is top border above V */
                int dy_bot = hs.y - vs.y1;   /* >= -TOL && <= R_MAX: H is bottom border below V */
                int dx_left = hs.x0 - vs.x;  /* >= -TOL && <= R_MAX: V is left border of H */
                int dx_right = vs.x - hs.x1; /* >= -TOL && <= R_MAX: V is right border of H */

                bool top_ok = (dy_top >= -TOL && dy_top <= R_MAX);
                bool bot_ok = (dy_bot >= -TOL && dy_bot <= R_MAX);
                bool left_ok = (dx_left >= -TOL && dx_left <= R_MAX);
                bool right_ok = (dx_right >= -TOL && dx_right <= R_MAX);

                bool corner = (top_ok && left_ok) || (top_ok && right_ok) ||
                              (bot_ok && left_ok) || (bot_ok && right_ok);
                if (!corner) continue;

                /* Verify matching rounded-corner arc symmetry when radius > 5px */
                int dx = left_ok ? dx_left : dx_right;
                int dy = top_ok ? dy_top : dy_bot;
                if (dx > 5 && dy > 5 && abs(dx - dy) > 10) continue;

                uf_union(par, hi, nh + vi);
            }
        }
    }
    }
    free(vhead);
    free(vnext);

    for (int hi = 0; hi < nh; hi++) {
        int r = uf_find(par, hi);
        comp_h[r]++;
        if (hsegs[hi].x0 < minx[r]) minx[r] = hsegs[hi].x0;
        if (hsegs[hi].x1 > maxx[r]) maxx[r] = hsegs[hi].x1;
        if (hsegs[hi].y < miny[r]) miny[r] = hsegs[hi].y;
        if (hsegs[hi].y > maxy[r]) maxy[r] = hsegs[hi].y;
    }
    for (int vi = 0; vi < nv; vi++) {
        int r = uf_find(par, nh + vi);
        comp_v[r]++;
        if (vsegs[vi].x < minx[r]) minx[r] = vsegs[vi].x;
        if (vsegs[vi].x > maxx[r]) maxx[r] = vsegs[vi].x;
        if (vsegs[vi].y0 < miny[r]) miny[r] = vsegs[vi].y0;
        if (vsegs[vi].y1 > maxy[r]) maxy[r] = vsegs[vi].y1;
    }

    int64_t parea = (int64_t)w * (int64_t)h;
    for (int i = 0; i < total; i++) {
        if (par[i] != i) continue;
        /* Require at least 2 horizontal AND 2 vertical border segments (closed card/input/bubble!) */
        if (comp_h[i] < 2 || comp_v[i] < 2) continue;
        int bw = maxx[i] - minx[i] + 1;
        int bh = maxy[i] - miny[i] + 1;
        if (bw < 22 || bh < 18) continue;
        if ((int64_t)bw * (int64_t)bh > (parea * 95) / 100) continue;
        Rect box = { minx[i], miny[i], bw, bh };
        push_visual_rect(list, box, pane, win_rect, z_group);
    }

    free(hsegs); free(vsegs); free(par); free(comp_h); free(comp_v);
    free(minx); free(maxx); free(miny); free(maxy);
}

/* Pass C: Local-background-contrast filled element detector (2x downsampled + 1:1 edge snap) */
static void detect_filled_elements_in_pane(const uint8_t *data, int stride, Rect pane, Rect win_rect,
                                           int z_group, WinRectList *list, const int *owner,
                                           int ow, int oh, DetectScratch *sc) {
    if (!sc) return;
    int x0 = pane.x + 2, y0 = pane.y + 2;
    int x1 = pane.x + pane.w - 2, y1 = pane.y + pane.h - 2;
    int hw = (x1 - x0) / 2, hh = (y1 - y0) / 2;
    if (hw < 12 || hh < 10) return;
    size_t hn = (size_t)hw * (size_t)hh;
    if (hn > (size_t)960 * 540) return;

    if (sc->ntouched != 0) detect_scratch_reset(sc);
    uint32_t *hist_cnt = sc->hist_cnt;
    uint64_t *hist_r = sc->hist_r;
    uint64_t *hist_g = sc->hist_g;
    uint64_t *hist_b = sc->hist_b;
    uint8_t *raw = calloc(hn, 1);
    uint8_t *fg = calloc(hn, 1);
    uint8_t *vis = calloc(hn, 1);
    int *qx = malloc(hn * sizeof(int));
    int *qy = malloc(hn * sizeof(int));
    if (!raw || !fg || !vis || !qx || !qy) {
        free(raw); free(fg); free(vis); free(qx); free(qy);
        return;
    }

    int best_bin = 0, best_cnt = 0;
    for (int hy = 0; hy < hh; hy++) {
        int gy = y0 + hy * 2;
        int oy = gy >> 1;
        if (oy >= oh) continue;
        for (int hx = 0; hx < hw; hx++) {
            int gx = x0 + hx * 2;
            int ox = gx >> 1;
            if (ox >= ow || owner[(size_t)oy * (size_t)ow + (size_t)ox] != z_group) continue;
            uint32_t px = get_px(data, stride, gx, gy);
            int r = (int)((px >> 16) & 0xFFu);
            int g = (int)((px >> 8) & 0xFFu);
            int b = (int)(px & 0xFFu);
            int bin = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            if (hist_cnt[bin] == 0 && sc->ntouched < 32768)
                sc->touched[sc->ntouched++] = (uint16_t)bin;
            hist_cnt[bin]++;
            hist_r[bin] += (uint64_t)r;
            hist_g[bin] += (uint64_t)g;
            hist_b[bin] += (uint64_t)b;
            if ((int)hist_cnt[bin] > best_cnt) { best_cnt = (int)hist_cnt[bin]; best_bin = bin; }
        }
    }
    if (best_cnt == 0) {
        detect_scratch_reset(sc);
        free(raw); free(fg); free(vis); free(qx); free(qy);
        return;
    }

    int bgr = (int)(hist_r[best_bin] / (uint64_t)best_cnt);
    int bgg = (int)(hist_g[best_bin] / (uint64_t)best_cnt);
    int bgb = (int)(hist_b[best_bin] / (uint64_t)best_cnt);
    detect_scratch_reset(sc);

    for (int hy = 0; hy < hh; hy++) {
        int gy = y0 + hy * 2;
        int oy = gy >> 1;
        if (oy >= oh) continue;
        for (int hx = 0; hx < hw; hx++) {
            int gx = x0 + hx * 2;
            int ox = gx >> 1;
            if (ox >= ow || owner[(size_t)oy * (size_t)ow + (size_t)ox] != z_group) continue;
            uint32_t px = get_px(data, stride, gx, gy);
            if (rgb_max_diff_ref(px, bgr, bgg, bgb) >= 7) {
                raw[(size_t)hy * (size_t)hw + (size_t)hx] = 1;
            }
        }
    }

    /* Tiny horizontal closing (bridge gaps <= 3 half-res px = 6px full-res) */
    memcpy(fg, raw, hn);
    for (int hy = 0; hy < hh; hy++) {
        uint8_t *rrow = raw + (size_t)hy * (size_t)hw;
        uint8_t *frow = fg + (size_t)hy * (size_t)hw;
        int last_on = -10;
        for (int hx = 0; hx < hw; hx++) {
            if (rrow[hx]) {
                if (hx - last_on > 1 && hx - last_on <= 4) {
                    for (int k = last_on + 1; k < hx; k++) frow[k] = 1;
                }
                last_on = hx;
            }
        }
    }

    int64_t pane_area = (int64_t)(x1 - x0) * (int64_t)(y1 - y0);
    for (int sy = 0; sy < hh; sy++) {
        for (int sx = 0; sx < hw; sx++) {
            size_t si = (size_t)sy * (size_t)hw + (size_t)sx;
            if (!fg[si] || vis[si]) continue;
            vis[si] = 1;
            size_t head = 0, tail = 0;
            qx[tail] = sx; qy[tail] = sy; tail++;
            int minx = sx, maxx = sx, miny = sy, maxy = sy;
            int raw_cnt = 0;

            while (head < tail) {
                int cx = qx[head], cy = qy[head]; head++;
                size_t ci = (size_t)cy * (size_t)hw + (size_t)cx;
                if (raw[ci]) raw_cnt++;
                if (cx < minx) minx = cx;
                if (cx > maxx) maxx = cx;
                if (cy < miny) miny = cy;
                if (cy > maxy) maxy = cy;
                static const int DX[4] = {1, -1, 0, 0};
                static const int DY[4] = {0, 0, 1, -1};
                for (int k = 0; k < 4; k++) {
                    int nx = cx + DX[k], ny = cy + DY[k];
                    if (nx < 0 || ny < 0 || nx >= hw || ny >= hh) continue;
                    size_t ni = (size_t)ny * (size_t)hw + (size_t)nx;
                    if (fg[ni] && !vis[ni]) {
                        vis[ni] = 1;
                        qx[tail] = nx; qy[tail] = ny; tail++;
                    }
                }
            }

            int hbw = maxx - minx + 1, hbh = maxy - miny + 1;
            int fbw = hbw * 2, fbh = hbh * 2;
            double fill_ratio = (double)raw_cnt / (double)(hbw * hbh);
            int64_t farea = (int64_t)fbw * (int64_t)fbh;

            /* High raw fill ratio (>= 0.36) cleanly separates solid bubbles/buttons/cards from sparse text */
            if (fbw >= 22 && fbh >= 18 && fill_ratio >= 0.36 && farea <= (pane_area * 92) / 100) {
                int fx0 = x0 + minx * 2, fy0 = y0 + miny * 2;
                int fx1 = x0 + (maxx + 1) * 2 - 1, fy1 = y0 + (maxy + 1) * 2 - 1;
                if (fx1 >= x1) fx1 = x1 - 1;
                if (fy1 >= y1) fy1 = y1 - 1;

                /* Refine all 4 edges at 1:1 full resolution (±3px scan against bg color) */
                int rx0 = fx0, rx1 = fx1, ry0 = fy0, ry1 = fy1;
                for (int d = -3; d <= 3; d++) {
                    int cx = fx0 + d;
                    if (cx < x0 || cx > fx1) continue;
                    bool hit = false;
                    for (int y = fy0; y <= fy1; y += 2) {
                        if (rgb_max_diff_ref(get_px(data, stride, cx, y), bgr, bgg, bgb) >= 7) { hit = true; break; }
                    }
                    if (hit) { rx0 = cx; break; }
                }
                for (int d = 3; d >= -3; d--) {
                    int cx = fx1 + d;
                    if (cx < rx0 || cx >= x1) continue;
                    bool hit = false;
                    for (int y = fy0; y <= fy1; y += 2) {
                        if (rgb_max_diff_ref(get_px(data, stride, cx, y), bgr, bgg, bgb) >= 7) { hit = true; break; }
                    }
                    if (hit) { rx1 = cx; break; }
                }
                for (int d = -3; d <= 3; d++) {
                    int cy = fy0 + d;
                    if (cy < y0 || cy > fy1) continue;
                    bool hit = false;
                    for (int x = rx0; x <= rx1; x += 2) {
                        if (rgb_max_diff_ref(get_px(data, stride, x, cy), bgr, bgg, bgb) >= 7) { hit = true; break; }
                    }
                    if (hit) { ry0 = cy; break; }
                }
                for (int d = 3; d >= -3; d--) {
                    int cy = fy1 + d;
                    if (cy < ry0 || cy >= y1) continue;
                    bool hit = false;
                    for (int x = rx0; x <= rx1; x += 2) {
                        if (rgb_max_diff_ref(get_px(data, stride, x, cy), bgr, bgg, bgb) >= 7) { hit = true; break; }
                    }
                    if (hit) { ry1 = cy; break; }
                }

                Rect box = { rx0, ry0, rx1 - rx0 + 1, ry1 - ry0 + 1 };
                push_visual_rect(list, box, pane, win_rect, z_group);
            }
        }
    }

    free(raw); free(fg); free(vis); free(qx); free(qy);
}

/* Pass D: compact borderless icon/button clusters inside narrow toolbars/headers */
static void detect_toolbar_icons_in_strip(const uint8_t *data, int stride, Rect strip,
                                          Rect win_rect, int z_group, WinRectList *list) {
    if (strip.h > 64 || strip.w < 96 || list->count >= MAX_WIN_RECTS - 8) return;
    int w = strip.w, h = strip.h;
    /* Find dominant background color along top/bottom row of strip */
    uint32_t bg = get_px(data, stride, strip.x + 2, strip.y + 2);
    int bgr = (int)((bg >> 16) & 0xFFu), bgg = (int)((bg >> 8) & 0xFFu), bgb = (int)(bg & 0xFFu);

    int *col_ink = calloc((size_t)w, sizeof(int));
    if (!col_ink) return;
    for (int x = 0; x < w; x++) {
        int ink = 0;
        for (int y = 4; y < h - 4; y++) {
            if (rgb_max_diff_ref(get_px(data, stride, strip.x + x, strip.y + y), bgr, bgg, bgb) >= 18)
                ink++;
        }
        col_ink[x] = ink;
    }

    int x = 0;
    while (x < w && list->count < MAX_WIN_RECTS - 4) {
        while (x < w && col_ink[x] < 2) x++;
        if (x >= w) break;
        int sx = x;
        int gap = 0;
        while (x < w) {
            if (col_ink[x] >= 2) { gap = 0; x++; }
            else if (++gap <= 3) x++;
            else break;
        }
        int ex = x - gap;
        int cw = ex - sx;
        if (cw >= 12 && cw <= 56) {
            int y0 = h, y1 = -1;
            for (int cy = 2; cy < h - 2; cy++) {
                for (int cx = sx; cx < ex; cx++) {
                    if (rgb_max_diff_ref(get_px(data, stride, strip.x + cx, strip.y + cy),
                                         bgr, bgg, bgb) >= 18) {
                        if (cy < y0) y0 = cy;
                        if (cy > y1) y1 = cy;
                        break;
                    }
                }
            }
            if (y1 >= y0 && (y1 - y0 + 1) >= 10 && (y1 - y0 + 1) <= 48) {
                int pad = 4;
                Rect box = {
                    strip.x + sx - pad, strip.y + y0 - pad,
                    cw + pad * 2, (y1 - y0 + 1) + pad * 2
                };
                push_visual_rect(list, box, strip, win_rect, z_group);
            }
        }
    }
    free(col_ink);
}

typedef struct {
    WinRectList *list;
    gint64 deadline_us;
    int nodes_visited;
    int added;
} AtspiCtx;

static bool atspi_role_useful(AtspiRole role) {
    switch (role) {
        case ATSPI_ROLE_PUSH_BUTTON:
        case ATSPI_ROLE_TOGGLE_BUTTON:
        case ATSPI_ROLE_MENU_ITEM:
        case ATSPI_ROLE_CHECK_MENU_ITEM:
        case ATSPI_ROLE_RADIO_MENU_ITEM:
        case ATSPI_ROLE_CHECK_BOX:
        case ATSPI_ROLE_RADIO_BUTTON:
        case ATSPI_ROLE_PAGE_TAB:
        case ATSPI_ROLE_ENTRY:
        case ATSPI_ROLE_PASSWORD_TEXT:
        case ATSPI_ROLE_ICON:
        case ATSPI_ROLE_TOOL_BAR:
        case ATSPI_ROLE_LINK:
        case ATSPI_ROLE_COMBO_BOX:
        case ATSPI_ROLE_SLIDER:
        case ATSPI_ROLE_LIST_ITEM:
        case ATSPI_ROLE_SCROLL_PANE:
        case ATSPI_ROLE_MENU_BAR:
        case ATSPI_ROLE_STATUS_BAR:
        case ATSPI_ROLE_TEXT:
        case ATSPI_ROLE_IMAGE:
        case ATSPI_ROLE_TABLE_CELL:
        case ATSPI_ROLE_TREE_ITEM:
        case ATSPI_ROLE_GROUPING:
        case ATSPI_ROLE_SECTION:
        case ATSPI_ROLE_DOCUMENT_WEB:
            return true;
        default:
            return false;
    }
}

static const WinRectEntry *find_top_entry_for_rect(const WinRectList *list, Rect r,
                                                   int *out_zgroup, Rect *out_client) {
    int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    const WinRectEntry *best = NULL;
    int best_z = INT_MAX;
    for (int i = 0; i < list->count; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->is_child || e->z_group == INT_MAX) continue;
        if (cx >= e->rect.x && cx < e->rect.x + e->rect.w &&
            cy >= e->rect.y && cy < e->rect.y + e->rect.h) {
            if (e->z_group < best_z) { best_z = e->z_group; best = e; }
        }
    }
    if (!best) return NULL;
    if (out_zgroup) *out_zgroup = best_z;
    if (out_client) {
        Rect cl = {
            best->rect.x + best->frame_l,
            best->rect.y + best->frame_t,
            best->rect.w - best->frame_l - best->frame_r,
            best->rect.h - best->frame_t - best->frame_b
        };
        if (cl.w < 32 || cl.h < 32) cl = best->rect;
        *out_client = cl;
    }
    return best;
}

static void atspi_walk(AtspiAccessible *acc, int depth, AtspiCtx *ctx) {
    if (!acc || depth > 6 || ctx->nodes_visited >= 350 || ctx->list->count >= MAX_WIN_RECTS - 16) return;
    if (g_get_monotonic_time() >= ctx->deadline_us) return;
    ctx->nodes_visited++;

    AtspiStateSet *ss = atspi_accessible_get_state_set(acc);
    if (ss) {
        gboolean showing = atspi_state_set_contains(ss, ATSPI_STATE_SHOWING);
        g_object_unref(ss);
        if (!showing) return;
    }

    GError *err = NULL;
    AtspiRole role = atspi_accessible_get_role(acc, &err);
    if (err) { g_error_free(err); return; }

    if (depth >= 2 && atspi_role_useful(role)) {
        AtspiComponent *comp = atspi_accessible_get_component_iface(acc);
        if (comp) {
            AtspiRect *ext = atspi_component_get_extents(comp, ATSPI_COORD_TYPE_SCREEN, &err);
            if (!err && ext && ext->width >= 14 && ext->height >= 14 &&
                ext->width <= 1920 && ext->height <= 1080) {
                Rect r = { ext->x, ext->y, ext->width, ext->height };
                int zg = INT_MAX;
                Rect client = {0};
                if (find_top_entry_for_rect(ctx->list, r, &zg, &client)) {
                    /* Clamp to owning top-level client area (exclude SSD frame/titlebar) */
                    int x0 = r.x > client.x ? r.x : client.x;
                    int y0 = r.y > client.y ? r.y : client.y;
                    int x1 = (r.x + r.w) < (client.x + client.w) ? (r.x + r.w) : (client.x + client.w);
                    int y1 = (r.y + r.h) < (client.y + client.h) ? (r.y + r.h) : (client.y + client.h);
                    int cw = x1 - x0, ch = y1 - y0;
                    int orig_w = r.w, orig_h = r.h;
                    if (cw < 14 || ch < 14) goto after_atspi_add;
                    if (orig_w > 0 && orig_h > 0 &&
                        (int64_t)cw * (int64_t)ch > ((int64_t)orig_w * (int64_t)orig_h * 95) / 100)
                        goto after_atspi_add;
                    r = (Rect){ x0, y0, cw, ch };
                    bool dup = false;
                    for (int i = 0; i < ctx->list->count; i++) {
                        Rect e = ctx->list->items[i].rect;
                        if (ctx->list->items[i].z_group == zg &&
                            abs(e.x - r.x) <= 3 && abs(e.y - r.y) <= 3 &&
                            abs(e.w - r.w) <= 3 && abs(e.h - r.h) <= 3) {
                            dup = true; break;
                        }
                    }
                    if (!dup) {
                        WinRectEntry ent = { r, zg, true, 0, 0, 0, 0 };
                        ctx->list->items[ctx->list->count++] = ent;
                        ctx->added++;
                    }
                }
after_atspi_add:;
            }
            if (err) { g_error_free(err); err = NULL; }
            g_free(ext);
            g_object_unref(comp);
        }
    }

    gint n = atspi_accessible_get_child_count(acc, &err);
    if (err) { g_error_free(err); return; }
    if (n > 40) n = 40;
    for (gint i = 0; i < n; i++) {
        if (g_get_monotonic_time() >= ctx->deadline_us || ctx->nodes_visited >= 350) break;
        AtspiAccessible *ch = atspi_accessible_get_child_at_index(acc, i, &err);
        if (err) { g_error_free(err); err = NULL; continue; }
        if (ch) {
            atspi_walk(ch, depth + 1, ctx);
            g_object_unref(ch);
        }
    }
}

int detect_atspi_regions(WinRectList *list) {
    if (!list || g_app.headless_mode) return 0;
    static bool s_inited = false;
    static bool s_ok = false;
    if (!s_inited) {
        s_inited = true;
        int rc = atspi_init();
        s_ok = (rc == 0 || rc == 1);
    }
    if (!s_ok) return 0;
    AtspiAccessible *desk = atspi_get_desktop(0);
    if (!desk) { s_ok = false; return 0; }
    AtspiCtx ctx = { list, g_get_monotonic_time() + 12000, 0, 0 };
    GError *err = NULL;
    gint apps = atspi_accessible_get_child_count(desk, &err);
    if (!err) {
        if (apps > 24) apps = 24;
        for (gint i = 0; i < apps && g_get_monotonic_time() < ctx.deadline_us; i++) {
            AtspiAccessible *app = atspi_accessible_get_child_at_index(desk, i, &err);
            if (err) { g_error_free(err); err = NULL; continue; }
            if (app) {
                atspi_walk(app, 1, &ctx);
                g_object_unref(app);
            }
        }
    } else {
        g_error_free(err);
        s_ok = false;  /* Permanent disable when AT-SPI is broken */
    }
    g_object_unref(desk);
    return ctx.added;
}

void detect_ui_regions_on_surface(cairo_surface_t *surf, WinRectList *list) {
    if (!surf || !list) return;
    cairo_surface_flush(surf);
    int sw = cairo_image_surface_get_width(surf);
    int sh = cairo_image_surface_get_height(surf);
    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    if (sw < 32 || sh < 32 || !data) return;

    /* Collect top-level visible windows ordered by z_group ascending */
    typedef struct { Rect rect; Rect client; int z_group; } TopWin;
    TopWin tops[MAX_TOP_WINS];
    int ntop = 0;
    for (int i = 0; i < list->count; i++) {
        const WinRectEntry *e = &list->items[i];
        if (e->is_child || e->z_group == INT_MAX) continue;
        if (e->rect.w < 48 || e->rect.h < 32) continue;
        /* Insert sorted by z_group */
        int pos = ntop;
        while (pos > 0 && tops[pos - 1].z_group > e->z_group) {
            if (pos < MAX_TOP_WINS) tops[pos] = tops[pos - 1];
            pos--;
        }
        if (pos < MAX_TOP_WINS) {
            tops[pos].rect = e->rect;
            Rect cl = {
                e->rect.x + e->frame_l,
                e->rect.y + e->frame_t,
                e->rect.w - e->frame_l - e->frame_r,
                e->rect.h - e->frame_t - e->frame_b
            };
            if (cl.w < 48 || cl.h < 32) cl = e->rect;
            tops[pos].client = cl;
            tops[pos].z_group = e->z_group;
            if (ntop < MAX_TOP_WINS) ntop++;
        }
    }
    if (ntop == 0) return;

    /* Build fast 2x-downsampled Z-order owner map so occluded windows are skipped */
    int ow = (sw + 1) / 2, oh = (sh + 1) / 2;
    int *owner = malloc((size_t)ow * (size_t)oh * sizeof(int));
    if (!owner) return;
    DetectScratch *sc = calloc(1, sizeof(DetectScratch));
    if (!sc) { free(owner); return; }
    for (size_t i = 0; i < (size_t)ow * (size_t)oh; i++) owner[i] = -1;

    int vis_count[MAX_TOP_WINS] = {0};
    for (int t = 0; t < ntop; t++) {
        Rect r = tops[t].rect;
        int ox0 = r.x < 0 ? 0 : r.x / 2;
        int oy0 = r.y < 0 ? 0 : r.y / 2;
        int ox1 = (r.x + r.w + 1) / 2; if (ox1 > ow) ox1 = ow;
        int oy1 = (r.y + r.h + 1) / 2; if (oy1 > oh) oy1 = oh;
        for (int oy = oy0; oy < oy1; oy++) {
            int *row = owner + (size_t)oy * (size_t)ow;
            for (int ox = ox0; ox < ox1; ox++) {
                if (row[ox] < 0) {
                    row[ox] = tops[t].z_group;
                    vis_count[t]++;
                }
            }
        }
    }

    Pane leaves[MAX_PANES];
    for (int t = 0; t < ntop && list->count < MAX_WIN_RECTS - 16; t++) {
        if (vis_count[t] < 120) continue; /* Fully or nearly occluded */
        Rect wr = tops[t].rect;
        if (wr.x < 0) { wr.w += wr.x; wr.x = 0; }
        if (wr.y < 0) { wr.h += wr.y; wr.y = 0; }
        if (wr.x + wr.w > sw) wr.w = sw - wr.x;
        if (wr.y + wr.h > sh) wr.h = sh - wr.y;
        if (wr.w < 48 || wr.h < 32) continue;

        Rect cl = tops[t].client;
        if (cl.x < 0) { cl.w += cl.x; cl.x = 0; }
        if (cl.y < 0) { cl.h += cl.y; cl.y = 0; }
        if (cl.x + cl.w > sw) cl.w = sw - cl.x;
        if (cl.y + cl.h > sh) cl.h = sh - cl.y;
        if (cl.w < 48 || cl.h < 32) cl = wr;

        int nleaf = 0;
        xy_split_pane(data, stride, cl, wr, tops[t].z_group, 0, list, leaves, &nleaf);
        if (nleaf == 0) record_pane(leaves, &nleaf, cl, tops[t].z_group);

        for (int p = 0; p < nleaf && list->count < MAX_WIN_RECTS - 16; p++) {
            detect_edge_boxes_in_pane(data, stride, leaves[p].rect, wr, tops[t].z_group,
                                      list, owner, ow, oh);
            detect_filled_elements_in_pane(data, stride, leaves[p].rect, wr, tops[t].z_group,
                                           list, owner, ow, oh, sc);
            detect_toolbar_icons_in_strip(data, stride, leaves[p].rect, wr, tops[t].z_group, list);
        }
    }

    free(owner);
    free(sc);
}
