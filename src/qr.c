#include "sholuna.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Pure-C ISO/IEC 18004 QR Code decoder (Versions 1-40, EC L/M/Q/H, GF(256) RS ECC)
 * + pure-C Code 128 & EAN-13 / UPC-A 1D barcode decoder + libqrencode dlopen encoder */
#include <dlfcn.h>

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
    uint8_t syn[64];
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
    uint8_t C[64] = {1};
    uint8_t B[64] = {1};
    int L = 0, m = 1;
    uint8_t b = 1;
    for (int k = 0; k < nsym; k++) {
        uint8_t d = syn[k];
        for (int i = 1; i <= L; i++) d ^= gf_mul(C[i], syn[k - i]);
        if (d == 0) {
            m++;
        } else {
            uint8_t T[64];
            memcpy(T, C, sizeof(T));
            uint8_t coef = gf_mul(d, gf_inv(b));
            for (int i = 0; i + m < 64; i++) C[i + m] ^= gf_mul(coef, B[i]);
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
    int err_pos[32], nerr = 0;
    for (int i = 0; i < n; i++) {
        uint8_t xinv = gf_exp[(255 - i) % 255];
        uint8_t val = C[0];
        uint8_t p = xinv;
        for (int j = 1; j <= L; j++) {
            val ^= gf_mul(C[j], p);
            p = gf_mul(p, xinv);
        }
        if (val == 0) {
            if (nerr >= 32) return -1;
            err_pos[nerr++] = n - 1 - i;
        }
    }
    if (nerr != L) return -1;

    /* Error evaluator Omega(x) = S(x)*C(x) mod x^nsym */
    uint8_t om[64] = {0};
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

/* ISO/IEC 18004 block specs for ALL Versions 1..40, EC L(0), M(1), Q(2), H(3) */
typedef struct {
    int ec_per_blk;
    int g1_blk, g1_data;
    int g2_blk, g2_data;
} RsSpec;

static const RsSpec RS_TABLE[40][4] = {
    /* V1 */  {{7,1,19,0,0},   {10,1,16,0,0},  {13,1,13,0,0},  {17,1,9,0,0}},
    /* V2 */  {{10,1,34,0,0},  {16,1,28,0,0},  {22,1,22,0,0},  {28,1,16,0,0}},
    /* V3 */  {{15,1,55,0,0},  {26,1,44,0,0},  {18,2,17,0,0},  {22,2,13,0,0}},
    /* V4 */  {{20,1,80,0,0},  {18,2,32,0,0},  {26,2,24,0,0},  {16,4,9,0,0}},
    /* V5 */  {{26,1,108,0,0}, {24,2,43,0,0},  {18,2,15,2,16}, {22,2,11,2,12}},
    /* V6 */  {{18,2,68,0,0},  {16,4,27,0,0},  {24,4,19,0,0},  {28,4,15,0,0}},
    /* V7 */  {{20,2,78,0,0},  {18,4,31,0,0},  {18,2,14,4,15}, {26,4,13,1,14}},
    /* V8 */  {{24,2,97,0,0},  {22,2,38,2,39}, {22,4,18,2,19}, {26,4,14,2,15}},
    /* V9 */  {{30,2,116,0,0}, {22,3,36,2,37}, {20,4,16,4,17}, {24,4,12,4,13}},
    /* V10 */ {{18,2,68,2,69}, {26,4,43,1,44}, {24,6,19,2,20}, {28,6,15,2,16}},
    /* V11 */ {{20,4,81,0,0},  {30,1,50,4,51}, {28,4,22,4,23}, {24,3,12,8,13}},
    /* V12 */ {{24,2,92,2,93}, {22,6,36,2,37}, {26,4,20,6,21}, {28,7,14,4,15}},
    /* V13 */ {{26,4,107,0,0}, {22,8,37,1,38}, {24,8,20,4,21}, {22,12,11,4,12}},
    /* V14 */ {{30,3,115,1,116},{24,4,40,5,41},{20,11,16,5,17},{24,11,12,5,13}},
    /* V15 */ {{22,5,87,1,88}, {24,5,41,5,42}, {30,5,24,7,25}, {24,11,12,7,13}},
    /* V16 */ {{24,5,98,1,99}, {28,7,45,3,46}, {24,15,19,2,20},{30,3,15,13,16}},
    /* V17 */ {{28,1,107,5,108},{28,10,46,1,47},{28,1,22,15,23},{28,2,14,17,15}},
    /* V18 */ {{30,5,120,1,121},{26,9,43,4,44}, {28,17,22,1,23},{28,2,14,19,15}},
    /* V19 */ {{28,3,113,4,114},{26,3,44,11,45},{26,17,21,4,22},{26,9,13,16,14}},
    /* V20 */ {{28,3,107,5,108},{26,3,41,13,42},{30,15,24,5,25},{28,15,15,10,16}},
    /* V21 */ {{28,4,116,4,117},{26,17,42,0,0}, {28,17,22,6,23},{30,19,16,6,17}},
    /* V22 */ {{28,2,111,7,112},{28,17,46,0,0}, {30,7,24,16,25},{24,34,13,0,0}},
    /* V23 */ {{30,4,121,5,122},{28,4,47,14,48},{30,11,24,14,25},{30,16,15,14,16}},
    /* V24 */ {{30,6,117,4,118},{28,6,45,14,46},{30,11,24,16,25},{30,30,16,2,17}},
    /* V25 */ {{26,8,106,4,107},{28,8,47,13,48},{30,7,24,22,25},{30,22,15,13,16}},
    /* V26 */ {{28,10,114,2,115},{28,19,46,4,47},{28,28,22,6,23},{30,33,16,4,17}},
    /* V27 */ {{30,8,122,4,123},{28,22,45,3,46},{30,8,23,26,24},{30,12,15,28,16}},
    /* V28 */ {{30,3,117,10,118},{28,3,45,23,46},{30,4,24,31,25},{30,11,15,31,16}},
    /* V29 */ {{30,7,116,7,117},{28,21,45,7,46},{30,1,23,37,24},{30,19,15,26,16}},
    /* V30 */ {{30,5,115,10,116},{28,19,47,10,48},{30,15,24,25,25},{30,23,15,25,16}},
    /* V31 */ {{30,13,115,3,116},{28,2,46,29,47},{30,42,24,1,25},{30,23,15,28,16}},
    /* V32 */ {{30,17,115,0,0},  {28,10,46,23,47},{30,10,24,35,25},{30,19,15,35,16}},
    /* V33 */ {{30,17,115,1,116},{28,14,46,21,47},{30,29,24,19,25},{30,11,15,46,16}},
    /* V34 */ {{30,13,115,6,116},{28,14,46,23,47},{30,44,24,7,25},{30,59,16,1,17}},
    /* V35 */ {{30,12,121,7,122},{28,12,47,26,48},{30,39,24,14,25},{30,22,15,41,16}},
    /* V36 */ {{30,6,121,14,122},{28,6,47,34,48},{30,46,24,10,25},{30,2,15,64,16}},
    /* V37 */ {{30,17,122,4,123},{28,29,46,14,47},{30,49,24,10,25},{30,24,15,46,16}},
    /* V38 */ {{30,4,122,18,123},{28,13,46,32,47},{30,48,24,14,25},{30,42,15,32,16}},
    /* V39 */ {{30,20,117,4,118},{28,40,47,7,48},{30,43,24,22,25},{30,10,15,67,16}},
    /* V40 */ {{30,19,118,6,119},{28,18,47,31,48},{30,34,24,34,25},{30,20,15,61,16}},
};

static const int ALIGN_POS[40][7] = {
    {0}, {6,18}, {6,22}, {6,26}, {6,30}, {6,34},
    {6,22,38}, {6,24,42}, {6,26,46}, {6,28,50}, {6,30,54}, {6,32,58}, {6,34,62},
    {6,26,46,66}, {6,26,48,70}, {6,26,50,74}, {6,30,54,78}, {6,30,56,82}, {6,30,58,86}, {6,34,62,90},
    {6,28,50,72,94}, {6,26,50,74,98}, {6,30,54,78,102}, {6,28,54,80,106}, {6,32,58,84,110}, {6,30,58,86,114}, {6,34,62,90,118},
    {6,26,50,74,98,122}, {6,30,54,78,102,126}, {6,26,52,78,104,130}, {6,30,56,82,108,134}, {6,34,60,86,112,138}, {6,30,58,86,114,142}, {6,34,62,90,118,146},
    {6,30,54,78,102,126,150}, {6,24,50,76,102,128,154}, {6,28,54,80,106,132,158}, {6,32,58,84,110,136,162}, {6,26,54,82,110,138,166}, {6,30,58,86,114,142,170}
};
static const int ALIGN_CNT[40] = {
    0,2,2,2,2,2, 3,3,3,3,3,3,3, 4,4,4,4,4,4,4,
    5,5,5,5,5,5,5, 6,6,6,6,6,6,6, 7,7,7,7,7,7
};

static int decode_version_bch(const uint8_t *grid, int dim) {
    static const uint32_t VER_CODES[34] = {
        0x07C94,0x085BC,0x09A99,0x0A4D3,0x0BBF6,0x0C762,0x0D847,0x0E60D,0x0F928,0x10B78,
        0x1145D,0x12A17,0x13532,0x149A6,0x15683,0x168C9,0x177EC,0x18EC4,0x191E1,0x1AFAB,
        0x1B08E,0x1CC1A,0x1D33F,0x1ED75,0x1F250,0x209D5,0x216F0,0x228BA,0x2379F,0x24B0B,
        0x2542E,0x26A64,0x27541,0x28C69
    };
    uint32_t v1 = 0, v2 = 0;
    for (int i = 5; i >= 0; i--) {
        for (int j = 2; j >= 0; j--) v1 = (v1 << 1) | grid[i * dim + (dim - 11 + j)];
    }
    for (int j = 5; j >= 0; j--) {
        for (int i = 2; i >= 0; i--) v2 = (v2 << 1) | grid[(dim - 11 + i) * dim + j];
    }
    int best_v = -1, best_d = 4;
    for (int k = 0; k < 34; k++) {
        int d1 = __builtin_popcount(v1 ^ VER_CODES[k]);
        int d2 = __builtin_popcount(v2 ^ VER_CODES[k]);
        int d = d1 < d2 ? d1 : d2;
        if (d < best_d) { best_d = d; best_v = k + 7; }
    }
    return best_v;
}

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
    if (ver < 1 || ver > 40) return false;
    int dim = 17 + ver * 4;
    if (ver >= 7) {
        int bv = decode_version_bch(grid, dim);
        if (bv >= 7 && bv <= 40 && bv != ver) return false;
    }
    int ec = 0, mask = 0;
    if (!decode_format_info(grid, dim, &ec, &mask)) return false;

    const RsSpec *sp = &RS_TABLE[ver - 1][ec];
    int nblk = sp->g1_blk + sp->g2_blk;
    int total_cw = sp->g1_blk * (sp->g1_data + sp->ec_per_blk) +
                   sp->g2_blk * (sp->g2_data + sp->ec_per_blk);
    uint8_t *raw_cw = calloc((size_t)total_cw + 16, 1);
    uint8_t *stream = malloc((size_t)total_cw + 16);
    if (!raw_cw || !stream) { free(raw_cw); free(stream); return false; }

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

    uint8_t *blk_buf = malloc((size_t)nblk * 256);
    int *blk_data_len = malloc((size_t)nblk * sizeof(int));
    if (!blk_buf || !blk_data_len) {
        free(raw_cw); free(stream); free(blk_buf); free(blk_data_len); return false;
    }
    for (int i = 0; i < sp->g1_blk; i++) blk_data_len[i] = sp->g1_data;
    for (int i = 0; i < sp->g2_blk; i++) blk_data_len[sp->g1_blk + i] = sp->g2_data;

    int max_data = sp->g2_blk > 0 ? sp->g2_data : sp->g1_data;
    int pos = 0;
    for (int i = 0; i < max_data; i++) {
        for (int b = 0; b < nblk; b++) {
            if (i < blk_data_len[b] && pos < total_cw) blk_buf[b * 256 + i] = raw_cw[pos++];
        }
    }
    for (int i = 0; i < sp->ec_per_blk; i++) {
        for (int b = 0; b < nblk; b++) {
            if (pos < total_cw) blk_buf[b * 256 + blk_data_len[b] + i] = raw_cw[pos++];
        }
    }
    free(raw_cw);

    int stream_len = 0;
    bool rs_ok = true;
    for (int b = 0; b < nblk; b++) {
        int tot = blk_data_len[b] + sp->ec_per_blk;
        if (rs_decode(blk_buf + b * 256, tot, sp->ec_per_blk) < 0) { rs_ok = false; break; }
        memcpy(stream + stream_len, blk_buf + b * 256, (size_t)blk_data_len[b]);
        stream_len += blk_data_len[b];
    }
    free(blk_buf); free(blk_data_len);
    if (!rs_ok) { free(stream); return false; }

    /* Decode data segments */
    BitReader br = { stream, stream_len * 8, 0 };
    size_t op = 0;
    out[0] = '\0';
    static const char ALNUM[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

    while (br.pos + 4 <= br.total_bits) {
        int mode = br_read(&br, 4);
        if (mode <= 0) break;
        if (mode == 7) {
            int e = br_read(&br, 8);
            if (e < 0) break;
            if ((e & 0xC0) == 0x80) br_read(&br, 8);
            else if ((e & 0xE0) == 0xC0) br_read(&br, 16);
            continue;
        }
        if (mode == 4) {
            int cbits = (ver <= 9) ? 8 : 16;
            int cnt = br_read(&br, cbits);
            if (cnt < 0) { free(stream); return false; }
            for (int i = 0; i < cnt; i++) {
                int ch = br_read(&br, 8);
                if (ch < 0) { free(stream); return false; }
                if (op + 1 < out_sz) out[op++] = (char)ch;
            }
        } else if (mode == 2) {
            int cbits = (ver <= 9) ? 9 : (ver <= 26 ? 11 : 13);
            int cnt = br_read(&br, cbits);
            if (cnt < 0) { free(stream); return false; }
            while (cnt >= 2) {
                int v = br_read(&br, 11);
                if (v < 0) { free(stream); return false; }
                if (op + 1 < out_sz) out[op++] = ALNUM[(v / 45) % 45];
                if (op + 1 < out_sz) out[op++] = ALNUM[v % 45];
                cnt -= 2;
            }
            if (cnt == 1) {
                int v = br_read(&br, 6);
                if (v < 0) { free(stream); return false; }
                if (op + 1 < out_sz) out[op++] = ALNUM[v % 45];
            }
        } else if (mode == 1) {
            int cbits = (ver <= 9) ? 10 : (ver <= 26 ? 12 : 14);
            int cnt = br_read(&br, cbits);
            if (cnt < 0) { free(stream); return false; }
            while (cnt >= 3) {
                int v = br_read(&br, 10);
                if (v < 0) { free(stream); return false; }
                char tmp[16];
                snprintf(tmp, sizeof(tmp), "%03d", v % 1000);
                for (int k = 0; k < 3 && op + 1 < out_sz; k++) out[op++] = tmp[k];
                cnt -= 3;
            }
            if (cnt == 2) {
                int v = br_read(&br, 7);
                if (v < 0) { free(stream); return false; }
                char tmp[16];
                snprintf(tmp, sizeof(tmp), "%02d", v % 100);
                for (int k = 0; k < 2 && op + 1 < out_sz; k++) out[op++] = tmp[k];
            } else if (cnt == 1) {
                int v = br_read(&br, 4);
                if (v < 0) { free(stream); return false; }
                if (op + 1 < out_sz) out[op++] = (char)('0' + (v % 10));
            }
        } else {
            break;
        }
    }
    free(stream);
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
                if (ver > 40) continue;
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

                uint8_t *grid = malloc((size_t)dim * (size_t)dim);
                if (!grid) continue;
                for (int r = 0; r < dim; r++) {
                    for (int c = 0; c < dim; c++) {
                        double uu = c + 0.5, vv = r + 0.5;
                        double wq = hmat[6] * uu + hmat[7] * vv + 1.0;
                        double ix = (hmat[0] * uu + hmat[1] * vv + hmat[2]) / wq;
                        double iy = (hmat[3] * uu + hmat[4] * vv + hmat[5]) / wq;
                        grid[r * dim + c] = sample_bit(img, ix, iy) ? 1 : 0;
                    }
                }
                bool ok = decode_grid(grid, ver, out, out_sz);
                free(grid);
                if (ok) return true;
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
    uint8_t *bin = malloc((size_t)w * (size_t)h);
    if (!gray || !bin) { free(gray); free(bin); return false; }

    int rad = (w < h ? w : h) / 10;
    if (rad < 10) rad = 10;
    if (rad > 40) rad = 40;

    if ((uint64_t)w * (uint64_t)h <= 8000000ULL) {
        /* Fast path: 32-bit integral image + SIMD row threshold (fits 255*8M < 2^31) */
        int iw = w + 1;
        uint32_t *integ = calloc((size_t)iw * (size_t)(h + 1), sizeof(uint32_t));
        if (!integ) { free(gray); free(bin); return false; }
        for (int y = 0; y < h; y++) {
            const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
            uint8_t *g = gray + (size_t)y * (size_t)w;
            simd_bgra_to_gray(row, g, w);
            uint32_t *cur = integ + (size_t)(y + 1) * (size_t)iw;
            const uint32_t *prev = integ + (size_t)y * (size_t)iw;
            uint32_t rs = 0;
            for (int x = 0; x < w; x++) { rs += g[x]; cur[x + 1] = prev[x + 1] + rs; }
        }
        for (int y = 0; y < h; y++) {
            int y0 = y - rad; if (y0 < 0) y0 = 0;
            int y1 = y + rad + 1; if (y1 > h) y1 = h;
            simd_qr_threshold_row(gray + (size_t)y * (size_t)w,
                                  integ + (size_t)y0 * (size_t)iw,
                                  integ + (size_t)y1 * (size_t)iw,
                                  bin + (size_t)y * (size_t)w, w, rad, y0, y1, 8u);
        }
        free(integ);
    } else {
        uint64_t *integ = calloc((size_t)(w + 1) * (size_t)(h + 1), sizeof(uint64_t));
        if (!integ) { free(gray); free(bin); return false; }
        int iw = w + 1;
        for (int y = 0; y < h; y++) {
            const uint32_t *row = (const uint32_t *)(data + (size_t)y * (size_t)stride);
            uint64_t row_sum = 0;
            for (int x = 0; x < w; x++) {
                uint32_t px = row[x];
                uint32_t l = (((px >> 16) & 0xFF) * 77 + ((px >> 8) & 0xFF) * 150 + (px & 0xFF) * 29) >> 8;
                gray[(size_t)y * (size_t)w + x] = (uint8_t)l;
                row_sum += l;
                integ[(y + 1) * iw + (x + 1)] = integ[y * iw + (x + 1)] + row_sum;
            }
        }
        for (int y = 0; y < h; y++) {
            int y0 = y - rad; if (y0 < 0) y0 = 0;
            int y1 = y + rad + 1; if (y1 > h) y1 = h;
            for (int x = 0; x < w; x++) {
                int x0 = x - rad; if (x0 < 0) x0 = 0;
                int x1 = x + rad + 1; if (x1 > w) x1 = w;
                uint64_t sum = integ[y1 * iw + x1] - integ[y0 * iw + x1] -
                               integ[y1 * iw + x0] + integ[y0 * iw + x0];
                uint64_t cnt = (uint64_t)(y1 - y0) * (uint64_t)(x1 - x0);
                bin[(size_t)y * (size_t)w + x] =
                    ((uint64_t)gray[(size_t)y * (size_t)w + x] + 8ULL) * cnt < sum ? 1 : 0;
            }
        }
        free(integ);
    }

    QrImg img = { w, h, bin };
    bool ok = try_decode_binary(&img, out, out_sz);
    if (!ok) {
        /* Try inverted light-on-dark QR */
        for (size_t i = 0; i < (size_t)w * (size_t)h; i++) bin[i] ^= 1;
        ok = try_decode_binary(&img, out, out_sz);
    }

    free(gray);
    free(bin);
    return ok;
}

/* ---- Pure-C 1D Barcode Decoder: Code 128 (A/B/C) & EAN-13 / UPC-A ---- */
static const uint16_t CODE128_PAT[107] = {
    0x6CC,0x66C,0x666,0x498,0x48C,0x44C,0x4C8,0x4C4,0x464,0x648,0x644,0x624,0x59C,0x4DC,0x4CE,
    0x5CC,0x4EC,0x4E6,0x672,0x65C,0x64E,0x6E4,0x674,0x76E,0x74C,0x72C,0x726,0x764,0x734,0x732,
    0x6D8,0x6C6,0x636,0x518,0x458,0x446,0x588,0x468,0x462,0x688,0x628,0x622,0x5B8,0x58E,0x46E,
    0x5D8,0x5C6,0x476,0x776,0x68E,0x62E,0x6E8,0x6E2,0x6EE,0x758,0x746,0x716,0x768,0x762,0x71A,
    0x77A,0x642,0x78A,0x530,0x50C,0x4B0,0x486,0x42C,0x426,0x590,0x584,0x4D0,0x4C2,0x434,0x432,
    0x612,0x650,0x7BA,0x614,0x47A,0x53C,0x4BC,0x49E,0x5E4,0x4F4,0x4F2,0x7A4,0x794,0x792,0x6DE,
    0x6F6,0x7B6,0x578,0x51E,0x45E,0x5E8,0x5E2,0x7A8,0x7A2,0x5DE,0x5EE,0x75E,0x7AE,0x684,0x690,
    0x69C,0x63A /* 106 = STOP (first 11 bits; full stop is 13 modules) */
};

static int match_c128_sym(uint16_t bits11) {
    for (int i = 0; i < 106; i++) if (CODE128_PAT[i] == bits11) return i;
    return -1;
}

static bool decode_c128_scanline(const uint8_t *line, int len, char *out, size_t out_sz) {
    int runs[256], nr = 0;
    int start = 0;
    while (start < len && !line[start]) start++;
    if (start >= len) return false;
    int x = start;
    while (x < len && nr < 256) {
        uint8_t v = line[x];
        int c = 0;
        while (x < len && line[x] == v) { c++; x++; }
        runs[nr++] = c;
    }
    if (nr < 19) return false;
    /* Find Start A(103), Start B(104), Start C(105): 6 runs = 11 modules */
    for (int s = 0; s + 18 <= nr; s += 2) {
        int sum6 = 0;
        for (int k = 0; k < 6; k++) sum6 += runs[s + k];
        double mod = (double)sum6 / 11.0;
        if (mod < 0.8) continue;
        uint16_t sym_bits = 0;
        int w_acc = 0;
        for (int k = 0; k < 6; k++) {
            int wm = (int)floor((double)runs[s + k] / mod + 0.5);
            if (wm < 1 || wm > 4) { w_acc = -1; break; }
            for (int t = 0; t < wm; t++) sym_bits = (uint16_t)((sym_bits << 1) | ((k & 1) == 0 ? 1 : 0));
            w_acc += wm;
        }
        if (w_acc != 11) continue;
        int start_code = match_c128_sym(sym_bits);
        if (start_code < 103 || start_code > 105) continue;

        int vals[64], nv = 0;
        vals[nv++] = start_code;
        int pos = s + 6;
        bool found_stop = false;
        while (pos + 6 <= nr && nv < 64) {
            int tot = 0;
            for (int k = 0; k < 6; k++) tot += runs[pos + k];
            double m = (double)tot / 11.0;
            uint16_t sb = 0; int wa = 0;
            for (int k = 0; k < 6; k++) {
                int wm = (int)floor((double)runs[pos + k] / m + 0.5);
                if (wm < 1 || wm > 4) { wa = -1; break; }
                for (int t = 0; t < wm; t++) sb = (uint16_t)((sb << 1) | ((k & 1) == 0 ? 1 : 0));
                wa += wm;
            }
            if (wa == 11 && sb == 0x63A) { found_stop = true; break; }
            if (wa != 11) break;
            int cv = match_c128_sym(sb);
            if (cv < 0) break;
            vals[nv++] = cv;
            pos += 6;
        }
        if (!found_stop || nv < 3) continue;
        /* Verify Code 128 mod-103 checksum */
        int chk = vals[0];
        for (int i = 1; i < nv - 1; i++) chk += vals[i] * i;
        if ((chk % 103) != vals[nv - 1]) continue;

        int charset = (start_code == 103) ? 0 : (start_code == 104) ? 1 : 2;
        size_t op = 0;
        for (int i = 1; i < nv - 1 && op + 2 < out_sz; i++) {
            int v = vals[i];
            if (charset == 2) {
                if (v < 100) { op += (size_t)snprintf(out + op, out_sz - op, "%02d", v); }
                else if (v == 100) charset = 1;
                else if (v == 101) charset = 0;
            } else {
                if (v < 96) { out[op++] = (char)(charset == 0 ? (v < 64 ? v + 32 : v - 64) : (v + 32)); }
                else if (v == 99) charset = 2;
                else if (v == 100) charset = 1;
                else if (v == 101) charset = 0;
            }
        }
        out[op] = '\0';
        return op > 0;
    }
    return false;
}

static bool decode_ean13_scanline(const uint8_t *line, int len, char *out, size_t out_sz) {
    static const uint8_t L_PAT[10] = {0x0D,0x19,0x13,0x3D,0x23,0x31,0x2F,0x3B,0x37,0x0B};
    static const uint8_t G_PAT[10] = {0x27,0x33,0x1B,0x21,0x1D,0x39,0x05,0x11,0x09,0x17};
    static const uint8_t R_PAT[10] = {0x72,0x66,0x6C,0x42,0x5C,0x4E,0x50,0x44,0x48,0x74};
    static const uint8_t FIRST_DIG[10] = {0x00,0x0B,0x0D,0x0E,0x13,0x19,0x1C,0x15,0x16,0x1A};

    int runs[128], nr = 0;
    int x = 0;
    while (x < len && !line[x]) x++;
    while (x < len && nr < 128) {
        uint8_t v = line[x]; int c = 0;
        while (x < len && line[x] == v) { c++; x++; }
        runs[nr++] = c;
    }
    if (nr < 59) return false;
    for (int s = 0; s + 59 <= nr; s += 2) {
        int tot = 0; for (int k = 0; k < 59; k++) tot += runs[s + k];
        double mod = (double)tot / 95.0;
        if (mod < 0.8) continue;
        char dig[14] = {0}; int lg = 0; bool ok = true;
        int p = s + 3;
        for (int i = 0; i < 6 && ok; i++, p += 4) {
            uint8_t b = 0; int wa = 0;
            for (int k = 0; k < 4; k++) {
                int w = (int)floor((double)runs[p + k] / mod + 0.5);
                if (w < 1 || w > 4) { ok = false; break; }
                for (int t = 0; t < w; t++) b = (uint8_t)((b << 1) | (k & 1));
                wa += w;
            }
            if (wa != 7) { ok = false; break; }
            int d = -1, is_g = 0;
            for (int q = 0; q < 10; q++) {
                if (L_PAT[q] == b) { d = q; break; }
                if (G_PAT[q] == b) { d = q; is_g = 1; break; }
            }
            if (d < 0) { ok = false; break; }
            dig[1 + i] = (char)('0' + d);
            lg = (lg << 1) | is_g;
        }
        p += 5; /* center guard */
        for (int i = 0; i < 6 && ok; i++, p += 4) {
            uint8_t b = 0; int wa = 0;
            for (int k = 0; k < 4; k++) {
                int w = (int)floor((double)runs[p + k] / mod + 0.5);
                if (w < 1 || w > 4) { ok = false; break; }
                for (int t = 0; t < w; t++) b = (uint8_t)((b << 1) | ((k & 1) == 0 ? 1 : 0));
                wa += w;
            }
            if (wa != 7) { ok = false; break; }
            int d = -1;
            for (int q = 0; q < 10; q++) if (R_PAT[q] == b) { d = q; break; }
            if (d < 0) { ok = false; break; }
            dig[7 + i] = (char)('0' + d);
        }
        if (!ok) continue;
        int d0 = -1;
        for (int q = 0; q < 10; q++) if (FIRST_DIG[q] == lg) { d0 = q; break; }
        if (d0 < 0) continue;
        dig[0] = (char)('0' + d0);
        int sum = 0;
        for (int i = 0; i < 12; i++) sum += (dig[i] - '0') * ((i & 1) ? 3 : 1);
        int chk = (10 - (sum % 10)) % 10;
        if (chk != (dig[12] - '0')) continue;
        snprintf(out, out_sz, "%s", dig);
        return true;
    }
    return false;
}

static bool decode_code39_scanline(const uint8_t *line, int len, char *out, size_t out_sz) {
    /* Standard Code 39: 44 chars, 9 elements per char (BWBWBWBWB), 3 wide + 6 narrow.
     * Bit order MSB->LSB across the 9 elements (1 = wide, 0 = narrow). */
    static const struct { char ch; uint16_t mask; } C39[44] = {
        {'0', 0x034}, {'1', 0x121}, {'2', 0x061}, {'3', 0x160}, {'4', 0x031},
        {'5', 0x130}, {'6', 0x070}, {'7', 0x025}, {'8', 0x124}, {'9', 0x064},
        {'A', 0x109}, {'B', 0x049}, {'C', 0x148}, {'D', 0x019}, {'E', 0x118},
        {'F', 0x058}, {'G', 0x00D}, {'H', 0x10C}, {'I', 0x04C}, {'J', 0x01C},
        {'K', 0x103}, {'L', 0x043}, {'M', 0x142}, {'N', 0x013}, {'O', 0x112},
        {'P', 0x052}, {'Q', 0x007}, {'R', 0x106}, {'S', 0x046}, {'T', 0x016},
        {'U', 0x181}, {'V', 0x0C1}, {'W', 0x1C0}, {'X', 0x091}, {'Y', 0x190},
        {'Z', 0x0D0}, {'-', 0x085}, {'.', 0x184}, {' ', 0x0C4}, {'$', 0x0A8},
        {'/', 0x0A2}, {'+', 0x08A}, {'%', 0x02A}, {'*', 0x094}
    };
    int runs[512], nr = 0, x = 0;
    while (x < len && !line[x]) x++;
    while (x < len && nr < 512) {
        uint8_t v = line[x]; int c = 0;
        while (x < len && line[x] == v) { c++; x++; }
        runs[nr++] = c;
    }
    if (nr < 29) return false;
    for (int s = 0; s + 29 <= nr; s += 2) {
        char buf[128]; size_t op = 0;
        int pos = s; bool started = false, stopped = false;
        while (pos + 9 <= nr && op + 1 < sizeof(buf)) {
            int tmp[9];
            for (int k = 0; k < 9; k++) tmp[k] = runs[pos + k];
            for (int i = 0; i < 8; i++)
                for (int j = i + 1; j < 9; j++)
                    if (tmp[j] < tmp[i]) { int t = tmp[i]; tmp[i] = tmp[j]; tmp[j] = t; }
            int narrow_max = tmp[5], wide_min = tmp[6];
            if (wide_min <= narrow_max) break;
            if (wide_min < (narrow_max * 13) / 10) break;
            double thr = 0.5 * (narrow_max + wide_min);
            uint16_t mask = 0; int nw = 0;
            for (int k = 0; k < 9; k++) {
                mask = (uint16_t)(mask << 1);
                if (runs[pos + k] > thr) { mask |= 1u; nw++; }
            }
            if (nw != 3) break;
            char ch = 0;
            for (int q = 0; q < 44; q++) if (C39[q].mask == mask) { ch = C39[q].ch; break; }
            if (!ch) break;
            if (!started) {
                if (ch != '*') break;
                started = true;
            } else if (ch == '*') {
                stopped = true;
                break;
            } else {
                buf[op++] = ch;
            }
            pos += 10; /* 9 elements + 1 inter-character narrow space */
        }
        if (started && stopped && op >= 1) {
            buf[op] = '\0';
            snprintf(out, out_sz, "%s", buf);
            return true;
        }
    }
    return false;
}

static bool try_barcode_line(uint8_t *line, int len, char *out, size_t out_sz) {
    uint32_t mn = 255, mx = 0;
    for (int i = 0; i < len; i++) {
        if (line[i] < mn) mn = line[i];
        if (line[i] > mx) mx = line[i];
    }
    if (mx - mn < 32) return false;
    uint8_t thr = (uint8_t)((mn + mx) / 2);
    for (int i = 0; i < len; i++) line[i] = (line[i] < thr) ? 1 : 0;
    if (decode_c128_scanline(line, len, out, out_sz)) return true;
    if (decode_ean13_scanline(line, len, out, out_sz)) return true;
    if (decode_code39_scanline(line, len, out, out_sz)) return true;
    /* Try reversed direction (180° / 270°) */
    for (int i = 0, j = len - 1; i < j; i++, j--) { uint8_t t = line[i]; line[i] = line[j]; line[j] = t; }
    if (decode_c128_scanline(line, len, out, out_sz)) return true;
    if (decode_ean13_scanline(line, len, out, out_sz)) return true;
    if (decode_code39_scanline(line, len, out, out_sz)) return true;
    return false;
}

bool barcode_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz) {
    if (!surf || !out || out_sz == 0) return false;
    out[0] = '\0';
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf), h = cairo_image_surface_get_height(surf);
    if (w < 40 && h < 40) return false;
    if (w < 12 || h < 12) return false;
    const uint8_t *d = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    int mlen = w > h ? w : h;
    uint8_t *line = malloc((size_t)mlen);
    if (!line) return false;

    bool found = false;
    /* Horizontal scanlines (0° and 180°) */
    if (w >= 40) {
        for (int f = 1; f <= 7 && !found; f++) {
            int y = (h * f) / 8;
            const uint32_t *row = (const uint32_t *)(d + (size_t)y * (size_t)stride);
            for (int x = 0; x < w; x++) {
                uint32_t px = row[x];
                line[x] = (uint8_t)((((px >> 16) & 0xFF) * 77 + ((px >> 8) & 0xFF) * 150 + (px & 0xFF) * 29) >> 8);
            }
            if (try_barcode_line(line, w, out, out_sz)) found = true;
        }
    }
    /* Vertical scanlines (90° and 270°) */
    if (!found && h >= 40) {
        for (int f = 1; f <= 7 && !found; f++) {
            int x = (w * f) / 8;
            for (int y = 0; y < h; y++) {
                uint32_t px = *(const uint32_t *)(d + (size_t)y * (size_t)stride + (size_t)x * 4u);
                line[y] = (uint8_t)((((px >> 16) & 0xFF) * 77 + ((px >> 8) & 0xFF) * 150 + (px & 0xFF) * 29) >> 8);
            }
            if (try_barcode_line(line, h, out, out_sz)) found = true;
        }
    }
    free(line);
    return found;
}

bool code_decode_surface(cairo_surface_t *surf, char *out, size_t out_sz, bool *out_is_barcode) {
    if (out_is_barcode) *out_is_barcode = false;
    if (qr_decode_surface(surf, out, out_sz)) return true;
    if (barcode_decode_surface(surf, out, out_sz)) {
        if (out_is_barcode) *out_is_barcode = true;
        return true;
    }
    return false;
}

typedef struct { int version; int width; unsigned char *data; } QrEncObj;
typedef QrEncObj *(*qr_enc_fn)(const char *, int, int, int, int);
typedef void (*qr_enc_free_fn)(QrEncObj *);

cairo_surface_t *qr_encode_surface(const char *text, int pixel_scale) {
    if (!text || !*text) return NULL;
    if (pixel_scale < 2) pixel_scale = 6;
    void *h = dlopen("libqrencode.so.4", RTLD_LAZY);
    if (!h) return NULL;
    qr_enc_fn enc = (qr_enc_fn)dlsym(h, "QRcode_encodeString");
    qr_enc_free_fn fr = (qr_enc_free_fn)dlsym(h, "QRcode_free");
    if (!enc || !fr) { dlclose(h); return NULL; }
    QrEncObj *q = enc(text, 0, 1 /* EC_M */, 2 /* MODE_8 */, 1);
    if (!q) { dlclose(h); return NULL; }
    int quiet = 4, sz = (q->width + quiet * 2) * pixel_scale;
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, sz, sz);
    cairo_t *cr = cairo_create(surf);
    cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);
    cairo_set_source_rgb(cr, 0, 0, 0);
    for (int y = 0; y < q->width; y++) {
        for (int x = 0; x < q->width; x++) {
            if (q->data[y * q->width + x] & 1) {
                cairo_rectangle(cr, (x + quiet) * pixel_scale, (y + quiet) * pixel_scale,
                                pixel_scale, pixel_scale);
            }
        }
    }
    cairo_fill(cr);
    cairo_destroy(cr);
    fr(q);
    dlclose(h);
    return surf;
}
