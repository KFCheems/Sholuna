#include "sholuna.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Pure-C ISO/IEC 18004 QR Code decoder (Versions 1-10, EC L/M/Q/H, GF(256) RS ECC) */

typedef struct {
    int w, h;
    uint8_t *bin; /* 1 = dark, 0 = light */
} QrImg;

typedef struct {
    double cx, cy;
    double mod_size;
    int hits;
} Finder;

static uint8_t gf_exp[512];
static uint8_t gf_log[256];
static bool gf_ready = false;

static void gf_init(void) {
    if (gf_ready) return;
    int x = 1;
    for (int i = 0; i < 255; i++) {
        gf_exp[i] = (uint8_t)x;
        gf_log[x] = (uint8_t)i;
        x <<= 1;
        if (x & 0x100) x ^= 0x11D;
    }
    for (int i = 255; i < 512; i++) gf_exp[i] = gf_exp[i - 255];
    gf_log[0] = 0;
    gf_ready = true;
}

static inline uint8_t gf_mul(uint8_t a, uint8_t b) {
    if (!a || !b) return 0;
    return gf_exp[gf_log[a] + gf_log[b]];
}

static inline uint8_t gf_inv(uint8_t a) {
    if (!a) return 0;
    return gf_exp[255 - gf_log[a]];
}

static int rs_decode(uint8_t *msg, int n, int nsym) {
    gf_init();
    uint8_t syn[32];
    int has_err = 0;
    for (int i = 0; i < nsym; i++) {
        uint8_t s = 0;
        uint8_t root = gf_exp[i];
        for (int j = 0; j < n; j++) s = gf_mul(s, root) ^ msg[j];
        syn[i] = s;
        if (s) has_err = 1;
    }
    if (!has_err) return 0;

    /* Berlekamp-Massey algorithm */
    uint8_t C[32] = {1};
    uint8_t B[32] = {1};
    int L = 0, m = 1;
    uint8_t b = 1;
    for (int k = 0; k < nsym; k++) {
        uint8_t d = syn[k];
        for (int i = 1; i <= L; i++) d ^= gf_mul(C[i], syn[k - i]);
        if (d == 0) {
            m++;
        } else {
            uint8_t T[32];
            memcpy(T, C, sizeof(T));
            uint8_t coef = gf_mul(d, gf_inv(b));
            for (int i = 0; i + m < 32; i++) C[i + m] ^= gf_mul(coef, B[i]);
            if (2 * L <= k) {
                L = k + 1 - L;
                memcpy(B, T, sizeof(B));
                b = d;
                m = 1;
            } else {
                m++;
            }
        }
    }
    if (L > nsym / 2) return -1;

    /* Chien search */
    int err_pos[16], nerr = 0;
    for (int i = 0; i < n; i++) {
        uint8_t xinv = gf_exp[(255 - i) % 255];
        uint8_t val = C[0];
        uint8_t p = xinv;
        for (int j = 1; j <= L; j++) {
            val ^= gf_mul(C[j], p);
            p = gf_mul(p, xinv);
        }
        if (val == 0) {
            if (nerr >= 16) return -1;
            err_pos[nerr++] = n - 1 - i;
        }
    }
    if (nerr != L) return -1;

    /* Error evaluator Omega(x) = S(x)*C(x) mod x^nsym */
    uint8_t om[32] = {0};
    for (int i = 0; i < nsym; i++) {
        uint8_t v = 0;
        for (int j = 0; j <= i && j <= L; j++) v ^= gf_mul(syn[i - j], C[j]);
        om[i] = v;
    }

    /* Forney algorithm (FCR = 0) */
    for (int k = 0; k < nerr; k++) {
        int pos = err_pos[k];
        int deg = n - 1 - pos;
        uint8_t X = gf_exp[deg % 255];
        uint8_t Xinv = gf_inv(X);

        uint8_t num = 0, xp = 1;
        for (int i = 0; i < nsym; i++) {
            num ^= gf_mul(om[i], xp);
            xp = gf_mul(xp, Xinv);
        }
        uint8_t den = 0;
        for (int i = 1; i <= L; i += 2) {
            uint8_t p = 1;
            for (int t = 0; t < i - 1; t++) p = gf_mul(p, Xinv);
            den ^= gf_mul(C[i], p);
        }
        if (!den) return -1;
        uint8_t mag = gf_mul(X, gf_mul(num, gf_inv(den)));
        msg[pos] ^= mag;
    }

    /* Re-verify syndrome == 0 */
    for (int i = 0; i < nsym; i++) {
        uint8_t s = 0, root = gf_exp[i];
        for (int j = 0; j < n; j++) s = gf_mul(s, root) ^ msg[j];
        if (s != 0) return -1;
    }
    return nerr;
}

/* ISO/IEC 18004 block specs for Versions 1..10, EC L(0), M(1), Q(2), H(3) */
typedef struct {
    int ec_per_blk;
    int g1_blk, g1_data;
    int g2_blk, g2_data;
} RsSpec;

static const RsSpec RS_TABLE[10][4] = {
    /* V1 */  {{7,1,19,0,0},  {10,1,16,0,0}, {13,1,13,0,0}, {17,1,9,0,0}},
    /* V2 */  {{10,1,34,0,0}, {16,1,28,0,0}, {22,1,22,0,0}, {28,1,16,0,0}},
    /* V3 */  {{15,1,55,0,0}, {26,1,44,0,0}, {18,2,17,0,0}, {22,2,13,0,0}},
    /* V4 */  {{20,1,80,0,0}, {18,2,32,0,0}, {26,2,24,0,0}, {16,4,9,0,0}},
    /* V5 */  {{26,1,108,0,0},{24,2,43,0,0}, {18,2,15,2,16},{22,2,11,2,12}},
    /* V6 */  {{18,2,68,0,0}, {16,4,27,0,0}, {24,4,19,0,0}, {28,4,15,0,0}},
    /* V7 */  {{20,2,78,0,0}, {18,4,31,0,0}, {18,2,14,4,15},{26,4,13,1,14}},
    /* V8 */  {{24,2,97,0,0}, {22,2,38,2,39},{22,4,18,2,19},{26,4,14,2,15}},
    /* V9 */  {{30,2,116,0,0},{22,3,36,2,37},{20,4,16,4,17},{24,4,12,4,13}},
    /* V10 */ {{18,2,68,2,69},{26,4,43,1,44},{24,6,19,2,20},{28,6,15,2,16}},
};

static const int ALIGN_POS[10][3] = {
    {0,0,0}, {6,18,0}, {6,22,0}, {6,26,0}, {6,30,0},
    {6,34,0}, {6,22,38}, {6,24,42}, {6,26,46}, {6,28,50}
};
static const int ALIGN_CNT[10] = {0, 2, 2, 2, 2, 2, 3, 3, 3, 3};

static bool check_ratio_11311(const int c[5], double *out_mod) {
    int total = c[0] + c[1] + c[2] + c[3] + c[4];
    if (total < 7) return false;
    double m = (double)total / 7.0;
    double var = m * 0.52;
    if (fabs(c[0] - m) > var || fabs(c[1] - m) > var ||
        fabs(c[2] - 3.0 * m) > var * 3.0 ||
        fabs(c[3] - m) > var || fabs(c[4] - m) > var) {
        return false;
    }
    *out_mod = m;
    return true;
}

static bool cross_check_vert(const QrImg *img, int cx, int cy, double mod, double *out_cy) {
    int h = img->h;
    int c[5] = {0};
    int y = cy;
    while (y >= 0 && img->bin[y * img->w + cx]) { c[2]++; y--; }
    if (y < 0) return false;
    while (y >= 0 && !img->bin[y * img->w + cx]) { c[1]++; y--; }
    if (y < 0) return false;
    while (y >= 0 && img->bin[y * img->w + cx]) { c[0]++; y--; }
    int y0 = y + 1;
    y = cy + 1;
    while (y < h && img->bin[y * img->w + cx]) { c[2]++; y++; }
    if (y >= h) return false;
    while (y < h && !img->bin[y * img->w + cx]) { c[3]++; y++; }
    if (y >= h) return false;
    while (y < h && img->bin[y * img->w + cx]) { c[4]++; y++; }
    double vm = 0;
    if (!check_ratio_11311(c, &vm)) return false;
    if (fabs(vm - mod) > mod * 0.45) return false;
    int total = c[0] + c[1] + c[2] + c[3] + c[4];
    *out_cy = (double)y0 + total * 0.5;
    return true;
}

static void add_finder(Finder *fs, int *nf, int max_f, double cx, double cy, double m) {
    for (int i = 0; i < *nf; i++) {
        double d = hypot(fs[i].cx - cx, fs[i].cy - cy);
        if (d < fmax(fs[i].mod_size, m) * 2.5) {
            int n = fs[i].hits;
            fs[i].cx = (fs[i].cx * n + cx) / (n + 1);
            fs[i].cy = (fs[i].cy * n + cy) / (n + 1);
            fs[i].mod_size = (fs[i].mod_size * n + m) / (n + 1);
            fs[i].hits++;
            return;
        }
    }
    if (*nf < max_f) {
        fs[*nf] = (Finder){cx, cy, m, 1};
        (*nf)++;
    }
}

static int find_finders(const QrImg *img, Finder *fs, int max_f) {
    int nf = 0;
    int skip = img->h / 250;
    if (skip < 1) skip = 1;
    if (skip > 3) skip = 3;

    for (int y = 0; y < img->h; y += skip) {
        int c[5] = {0};
        int st = 0;
        const uint8_t *row = img->bin + y * img->w;
        for (int x = 0; x < img->w; x++) {
            int v = row[x];
            if (v) {
                if ((st & 1) == 1) st++;
                c[st]++;
            } else {
                if ((st & 1) == 0) {
                    if (st == 4) {
                        double m = 0;
                        if (check_ratio_11311(c, &m)) {
                            int span = c[0] + c[1] + c[2] + c[3] + c[4];
                            double cx = x - c[4] - c[3] - c[2] * 0.5;
                            double cy = y;
                            if (cross_check_vert(img, (int)cx, y, m, &cy)) {
                                add_finder(fs, &nf, max_f, cx, cy, m);
                                (void)span;
                            }
                        }
                        c[0] = c[2]; c[1] = c[3]; c[2] = c[4];
                        c[3] = 1; c[4] = 0;
                        st = 3;
                    } else {
                        st++;
                        c[st]++;
                    }
                } else {
                    c[st]++;
                }
            }
        }
    }

    /* Sort by hits descending */
    for (int i = 0; i < nf - 1; i++) {
        for (int j = i + 1; j < nf; j++) {
            if (fs[j].hits > fs[i].hits) {
                Finder t = fs[i]; fs[i] = fs[j]; fs[j] = t;
            }
        }
    }
    return nf;
}

static bool sample_bit(const QrImg *img, double fx, double fy) {
    int ix = (int)floor(fx + 0.5);
    int iy = (int)floor(fy + 0.5);
    if (ix < 0 || iy < 0 || ix >= img->w || iy >= img->h) return false;
    return img->bin[iy * img->w + ix] != 0;
}

static bool solve_8x8(double A[8][9], double x[8]) {
    for (int i = 0; i < 8; i++) {
        int piv = i;
        for (int r = i + 1; r < 8; r++) {
            if (fabs(A[r][i]) > fabs(A[piv][i])) piv = r;
        }
        if (fabs(A[piv][i]) < 1e-10) return false;
        if (piv != i) {
            for (int c = i; c < 9; c++) { double t = A[i][c]; A[i][c] = A[piv][c]; A[piv][c] = t; }
        }
        double d = A[i][i];
        for (int c = i; c < 9; c++) A[i][c] /= d;
        for (int r = 0; r < 8; r++) {
            if (r == i) continue;
            double f = A[r][i];
            for (int c = i; c < 9; c++) A[r][c] -= f * A[i][c];
        }
    }
    for (int i = 0; i < 8; i++) x[i] = A[i][8];
    return true;
}

static bool is_func_module(int r, int c, int dim, int ver) {
    /* Three finders + separators */
    if (r < 9 && c < 9) return true;
    if (r < 9 && c >= dim - 8) return true;
    if (r >= dim - 8 && c < 9) return true;
    /* Timing patterns */
    if (r == 6 || c == 6) return true;
    /* Alignment patterns */
    int ac = ALIGN_CNT[ver - 1];
    for (int i = 0; i < ac; i++) {
        for (int j = 0; j < ac; j++) {
            int ar = ALIGN_POS[ver - 1][i];
            int al = ALIGN_POS[ver - 1][j];
            if ((ar == 6 && al == 6) || (ar == 6 && al == dim - 7) || (ar == dim - 7 && al == 6)) continue;
            if (abs(r - ar) <= 2 && abs(c - al) <= 2) return true;
        }
    }
    /* Version info for ver >= 7 */
    if (ver >= 7) {
        if (r < 6 && c >= dim - 11 && c < dim - 8) return true;
        if (c < 6 && r >= dim - 11 && r < dim - 8) return true;
    }
    return false;
}

static bool mask_bit(int mask, int r, int c) {
    switch (mask) {
        case 0: return ((r + c) % 2) == 0;
        case 1: return (r % 2) == 0;
        case 2: return (c % 3) == 0;
        case 3: return ((r + c) % 3) == 0;
        case 4: return (((r / 2) + (c / 3)) % 2) == 0;
        case 5: return (((r * c) % 2) + ((r * c) % 3)) == 0;
        case 6: return ((((r * c) % 2) + ((r * c) % 3)) % 2) == 0;
        case 7: return ((((r + c) % 2) + ((r * c) % 3)) % 2) == 0;
        default: return false;
    }
}

static bool decode_format_info(const uint8_t *grid, int dim, int *out_ec, int *out_mask) {
    static const int FORMAT_CODES[32] = {
        0x5412, 0x5125, 0x5E7C, 0x5B4B, 0x45F9, 0x40CE, 0x4F97, 0x4AA0,
        0x77C4, 0x72F3, 0x7DAA, 0x789D, 0x662F, 0x6318, 0x6C41, 0x6976,
        0x1689, 0x13BE, 0x1CE7, 0x19D0, 0x0762, 0x0255, 0x0D0C, 0x083B,
        0x355F, 0x3068, 0x3F31, 0x3A06, 0x24B4, 0x2183, 0x2EDA, 0x2BED
    };
    /* Copy 1 around top-left finder */
    int f1 = 0;
    const int r1[15] = {8,8,8,8,8,8,8,8,7,5,4,3,2,1,0};
    const int c1[15] = {0,1,2,3,4,5,7,8,8,8,8,8,8,8,8};
    for (int i = 0; i < 15; i++) f1 = (f1 << 1) | grid[r1[i] * dim + c1[i]];
    /* Copy 2 around bottom-left / top-right */
    int f2 = 0;
    for (int i = 0; i < 7; i++) f2 = (f2 << 1) | grid[(dim - 1 - i) * dim + 8];
    for (int i = 7; i < 15; i++) f2 = (f2 << 1) | grid[8 * dim + (dim - 8 + (i - 7))];

    int best_idx = -1, best_dist = 4;
    for (int i = 0; i < 32; i++) {
        int d1 = __builtin_popcount((unsigned int)(f1 ^ FORMAT_CODES[i]));
        int d2 = __builtin_popcount((unsigned int)(f2 ^ FORMAT_CODES[i]));
        int d = d1 < d2 ? d1 : d2;
        if (d < best_dist) { best_dist = d; best_idx = i; }
    }
    if (best_idx < 0) return false;
    int ec_raw = (best_idx >> 3) & 3;
    /* ISO mapping: 01->L(0), 00->M(1), 11->Q(2), 10->H(3) */
    static const int EC_MAP[4] = {1, 0, 3, 2};
    *out_ec = EC_MAP[ec_raw];
    *out_mask = best_idx & 7;
    return true;
}

typedef struct {
    const uint8_t *data;
    int total_bits;
    int pos;
} BitReader;

static int br_read(BitReader *br, int nbits) {
    if (br->pos + nbits > br->total_bits) return -1;
    int v = 0;
    for (int i = 0; i < nbits; i++) {
        int byte_i = br->pos >> 3;
        int bit_i = 7 - (br->pos & 7);
        v = (v << 1) | ((br->data[byte_i] >> bit_i) & 1);
        br->pos++;
    }
    return v;
}

static bool decode_grid(const uint8_t *grid, int ver, char *out, size_t out_sz) {
    int dim = 17 + ver * 4;
    int ec = 0, mask = 0;
    if (!decode_format_info(grid, dim, &ec, &mask)) return false;

    /* Extract raw codewords in standard zigzag order */
    const RsSpec *sp = &RS_TABLE[ver - 1][ec];
    int total_cw = sp->g1_blk * (sp->g1_data + sp->ec_per_blk) +
                   sp->g2_blk * (sp->g2_data + sp->ec_per_blk);
    uint8_t raw_cw[512] = {0};
    int bit_idx = 0, total_bits = total_cw * 8;
    int upward = 1;
    for (int col = dim - 1; col > 0; col -= 2) {
        if (col == 6) col--;
        for (int step = 0; step < dim; step++) {
            int r = upward ? (dim - 1 - step) : step;
            for (int dx = 0; dx < 2; dx++) {
                int c = col - dx;
                if (is_func_module(r, c, dim, ver)) continue;
                if (bit_idx >= total_bits) break;
                int bit = grid[r * dim + c] ^ (mask_bit(mask, r, c) ? 1 : 0);
                if (bit) raw_cw[bit_idx >> 3] |= (uint8_t)(1U << (7 - (bit_idx & 7)));
                bit_idx++;
            }
        }
        upward = !upward;
    }

    /* De-interleave blocks & run RS error correction */
    int nblk = sp->g1_blk + sp->g2_blk;
    uint8_t blocks[16][256];
    int blk_data_len[16];
    for (int i = 0; i < sp->g1_blk; i++) blk_data_len[i] = sp->g1_data;
    for (int i = 0; i < sp->g2_blk; i++) blk_data_len[sp->g1_blk + i] = sp->g2_data;

    int max_data = sp->g2_blk > 0 ? sp->g2_data : sp->g1_data;
    int pos = 0;
    for (int i = 0; i < max_data; i++) {
        for (int b = 0; b < nblk; b++) {
            if (i < blk_data_len[b]) blocks[b][i] = raw_cw[pos++];
        }
    }
    for (int i = 0; i < sp->ec_per_blk; i++) {
        for (int b = 0; b < nblk; b++) {
            blocks[b][blk_data_len[b] + i] = raw_cw[pos++];
        }
    }

    uint8_t stream[512];
    int stream_len = 0;
    for (int b = 0; b < nblk; b++) {
        int tot = blk_data_len[b] + sp->ec_per_blk;
        if (rs_decode(blocks[b], tot, sp->ec_per_blk) < 0) return false;
        memcpy(stream + stream_len, blocks[b], (size_t)blk_data_len[b]);
        stream_len += blk_data_len[b];
    }

    /* Decode data segments */
    BitReader br = { stream, stream_len * 8, 0 };
    size_t op = 0;
    out[0] = '\0';
    static const char ALNUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

    while (br.pos + 4 <= br.total_bits) {
        int mode = br_read(&br, 4);
        if (mode <= 0) break;
        if (mode == 7) { /* ECI */
            int e = br_read(&br, 8);
            if (e < 0) break;
            if ((e & 0x80) == 0) {}
            else if ((e & 0xC0) == 0x80) br_read(&br, 8);
            else if ((e & 0xE0) == 0xC0) br_read(&br, 16);
            continue;
        }
        if (mode == 4) { /* Byte (UTF-8 / Latin-1) */
            int cbits = (ver <= 9) ? 8 : 16;
            int cnt = br_read(&br, cbits);
            if (cnt < 0) return false;
            for (int i = 0; i < cnt; i++) {
                int ch = br_read(&br, 8);
                if (ch < 0) return false;
                if (op + 1 < out_sz) out[op++] = (char)ch;
            }
        } else if (mode == 2) { /* Alphanumeric */
            int cbits = (ver <= 9) ? 9 : 11;
            int cnt = br_read(&br, cbits);
            if (cnt < 0) return false;
            while (cnt >= 2) {
                int v = br_read(&br, 11);
                if (v < 0) return false;
                if (op + 1 < out_sz) out[op++] = ALNUM[(v / 45) % 45];
                if (op + 1 < out_sz) out[op++] = ALNUM[v % 45];
                cnt -= 2;
            }
            if (cnt == 1) {
                int v = br_read(&br, 6);
                if (v < 0) return false;
                if (op + 1 < out_sz) out[op++] = ALNUM[v % 45];
            }
        } else if (mode == 1) { /* Numeric */
            int cbits = (ver <= 9) ? 10 : 12;
            int cnt = br_read(&br, cbits);
            if (cnt < 0) return false;
            while (cnt >= 3) {
                int v = br_read(&br, 10);
                if (v < 0) return false;
                char tmp[16];
                snprintf(tmp, sizeof(tmp), "%03d", v % 1000);
                for (int k = 0; k < 3 && op + 1 < out_sz; k++) out[op++] = tmp[k];
                cnt -= 3;
            }
            if (cnt == 2) {
                int v = br_read(&br, 7);
                if (v < 0) return false;
                char tmp[16];
                snprintf(tmp, sizeof(tmp), "%02d", v % 100);
                for (int k = 0; k < 2 && op + 1 < out_sz; k++) out[op++] = tmp[k];
            } else if (cnt == 1) {
                int v = br_read(&br, 4);
                if (v < 0) return false;
                if (op + 1 < out_sz) out[op++] = (char)('0' + (v % 10));
            }
        } else {
            break;
        }
    }
    out[op] = '\0';
    return op > 0;
}

static bool try_decode_binary(const QrImg *img, char *out, size_t out_sz) {
    Finder fs[32];
    int nf = find_finders(img, fs, 32);
    if (nf < 3) return false;

    /* Try top finder triples */
    int limit = nf < 8 ? nf : 8;
    for (int i = 0; i < limit; i++) {
        for (int j = i + 1; j < limit; j++) {
            for (int k = j + 1; k < limit; k++) {
                Finder f[3] = { fs[i], fs[j], fs[k] };
                double d01 = hypot(f[0].cx - f[1].cx, f[0].cy - f[1].cy);
                double d12 = hypot(f[1].cx - f[2].cx, f[1].cy - f[2].cy);
                double d20 = hypot(f[2].cx - f[0].cx, f[2].cy - f[0].cy);
                /* Longest side is TR-BL diagonal; opposite corner is TL */
                Finder tl, a, b;
                if (d12 >= d01 && d12 >= d20) { tl = f[0]; a = f[1]; b = f[2]; }
                else if (d20 >= d01 && d20 >= d12) { tl = f[1]; a = f[0]; b = f[2]; }
                else { tl = f[2]; a = f[0]; b = f[1]; }

                double vax = a.cx - tl.cx, vay = a.cy - tl.cy;
                double vbx = b.cx - tl.cx, vby = b.cy - tl.cy;
                double cross = vax * vby - vay * vbx;
                /* Screen coords (y down): TL->TR cross TL->BL must be positive */
                Finder tr = cross > 0 ? a : b;
                Finder bl = cross > 0 ? b : a;

                double m = (tl.mod_size + tr.mod_size + bl.mod_size) / 3.0;
                if (m < 1.5) continue;
                double dist_tr = hypot(tr.cx - tl.cx, tr.cy - tl.cy);
                double dist_bl = hypot(bl.cx - tl.cx, bl.cy - tl.cy);
                if (dist_tr < m * 10 || dist_bl < m * 10) continue;
                if (fabs(dist_tr - dist_bl) > fmax(dist_tr, dist_bl) * 0.25) continue;

                double est_dim = (dist_tr + dist_bl) / (2.0 * m) + 7.0;
                int ver = (int)floor((est_dim - 17.0) / 4.0 + 0.5);
                if (ver < 1) ver = 1;
                if (ver > 10) continue;
                int dim = 17 + ver * 4;
                double span = (double)(dim - 7);

                double br_x = tr.cx + bl.cx - tl.cx;
                double br_y = tr.cy + bl.cy - tl.cy;

                /* Homography mapping module coords (u, v) -> image coords (x, y) */
                double u[4] = { 3.5, 3.5 + span, 3.5, 3.5 + span };
                double v[4] = { 3.5, 3.5, 3.5 + span, 3.5 + span };
                double px[4] = { tl.cx, tr.cx, bl.cx, br_x };
                double py[4] = { tl.cy, tr.cy, bl.cy, br_y };
                double A[8][9];
                for (int p = 0; p < 4; p++) {
                    A[p * 2][0] = u[p]; A[p * 2][1] = v[p]; A[p * 2][2] = 1;
                    A[p * 2][3] = 0; A[p * 2][4] = 0; A[p * 2][5] = 0;
                    A[p * 2][6] = -u[p] * px[p]; A[p * 2][7] = -v[p] * px[p]; A[p * 2][8] = px[p];

                    A[p * 2 + 1][0] = 0; A[p * 2 + 1][1] = 0; A[p * 2 + 1][2] = 0;
                    A[p * 2 + 1][3] = u[p]; A[p * 2 + 1][4] = v[p]; A[p * 2 + 1][5] = 1;
                    A[p * 2 + 1][6] = -u[p] * py[p]; A[p * 2 + 1][7] = -v[p] * py[p]; A[p * 2 + 1][8] = py[p];
                }
                double hmat[8];
                if (!solve_8x8(A, hmat)) continue;

                uint8_t grid[64 * 64];
                for (int r = 0; r < dim; r++) {
                    for (int c = 0; c < dim; c++) {
                        double uu = c + 0.5, vv = r + 0.5;
                        double wq = hmat[6] * uu + hmat[7] * vv + 1.0;
                        double ix = (hmat[0] * uu + hmat[1] * vv + hmat[2]) / wq;
                        double iy = (hmat[3] * uu + hmat[4] * vv + hmat[5]) / wq;
                        grid[r * dim + c] = sample_bit(img, ix, iy) ? 1 : 0;
                    }
                }
                if (decode_grid(grid, ver, out, out_sz)) return true;
            }
        }
    }
    return false;
}

bool qr_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz) {
    if (!surf || !out || out_sz == 0) return false;
    out[0] = '\0';
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    if (w < 21 || h < 21) return false;

    const uint8_t *data = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);

    /* Grayscale + integral image for adaptive local thresholding */
    uint8_t *gray = malloc((size_t)w * (size_t)h);
    uint64_t *integ = calloc((size_t)(w + 1) * (size_t)(h + 1), sizeof(uint64_t));
    uint8_t *bin = malloc((size_t)w * (size_t)h);
    if (!gray || !integ || !bin) {
        free(gray); free(integ); free(bin);
        return false;
    }

    int iw = w + 1;
    for (int y = 0; y < h; y++) {
        const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
        uint64_t row_sum = 0;
        for (int x = 0; x < w; x++) {
            uint32_t px = row[x];
            uint32_t l = (((px >> 16) & 0xFF) * 77 + ((px >> 8) & 0xFF) * 150 + (px & 0xFF) * 29) >> 8;
            gray[y * w + x] = (uint8_t)l;
            row_sum += l;
            integ[(y + 1) * iw + (x + 1)] = integ[y * iw + (x + 1)] + row_sum;
        }
    }

    int rad = (w < h ? w : h) / 10;
    if (rad < 10) rad = 10;
    if (rad > 40) rad = 40;
    for (int y = 0; y < h; y++) {
        int y0 = y - rad; if (y0 < 0) y0 = 0;
        int y1 = y + rad + 1; if (y1 > h) y1 = h;
        for (int x = 0; x < w; x++) {
            int x0 = x - rad; if (x0 < 0) x0 = 0;
            int x1 = x + rad + 1; if (x1 > w) x1 = w;
            uint64_t sum = integ[y1 * iw + x1] - integ[y0 * iw + x1] -
                           integ[y1 * iw + x0] + integ[y0 * iw + x0];
            uint64_t cnt = (uint64_t)(y1 - y0) * (uint64_t)(x1 - x0);
            uint64_t mean = sum / cnt;
            /* Dark module if noticeably darker than neighborhood mean */
            bin[y * w + x] = ((uint64_t)gray[y * w + x] + 8ULL < mean) ? 1 : 0;
        }
    }

    QrImg img = { w, h, bin };
    bool ok = try_decode_binary(&img, out, out_sz);
    if (!ok) {
        /* Try inverted light-on-dark QR */
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) bin[i] ^= 1;
        ok = try_decode_binary(&img, out, out_sz);
    }

    free(gray);
    free(integ);
    free(bin);
    return ok;
}
