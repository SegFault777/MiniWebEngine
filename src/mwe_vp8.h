/* SPDX-License-Identifier: GPL-3.0-only */
/* Lossy WebP: a VP8 key frame (RFC 6386) decoder, plus the ALPH chunk, plus fancy chroma upsampling.
 * Included by mwe_img.h (uses its types and mw_vp8l). Intra-only: WebP lossy images are always one key frame.
 * Structure: bool-decoder -> frame header -> per macroblock: modes (first partition), coefficients (token partition),
 * prediction + inverse transform into the frame planes -> loop filter over the whole frame -> YUV to RGB. */
#include "mwe_vp8tab.h"

typedef struct { const mu8 *p, *e; unsigned value; int range, bits; } MVb;   /* RFC 6386 section 7 boolean decoder */
static void mv_init(MVb *b, const mu8 *p, int n) {
    b->p = p; b->e = p + n; b->range = 255; b->bits = 0; b->value = 0;
    b->value = (b->p < b->e ? (unsigned)*b->p++ << 8 : 0);
    b->value |= (b->p < b->e ? *b->p++ : 0);
}
static int mv_bit(MVb *b, int prob) {
    unsigned split = 1 + (((unsigned)(b->range - 1) * (unsigned)prob) >> 8), big = split << 8;
    int r;
    if (b->value >= big) { r = 1; b->range -= (int)split; b->value -= big; }
    else { r = 0; b->range = (int)split; }
    while (b->range < 128) {
        b->value <<= 1; b->range <<= 1;
        if (++b->bits == 8) { b->bits = 0; if (b->p < b->e) b->value |= *b->p++; }
    }
    return r;
}
static int mv_val(MVb *b, int n) { int v = 0; while (n-- > 0) v = (v << 1) | mv_bit(b, 128); return v; }
static int mv_sval(MVb *b, int n) { int v = mv_val(b, n); return mv_bit(b, 128) ? -v : v; }

static const mu8 mv_bands[17] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0 };
static const mu8 mv_zig[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const mu8 mv_cat3[] = { 173, 148, 140, 0 }, mv_cat4[] = { 176, 155, 140, 135, 0 }, mv_cat5[] = { 180, 157, 141, 134, 130, 0 },
                 mv_cat6[] = { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129, 0 };
static const mu8 *const mv_cat[4] = { mv_cat3, mv_cat4, mv_cat5, mv_cat6 };
static const signed char mv_i4tree[18] = { 0, 1, -1, 2, -2, 3, 4, 6, -3, 5, -4, -5, -6, 7, -7, 8, -8, -9 };   /* B_DC=0 B_TM=1 B_VE=2 B_HE=3 B_RD=4 B_VR=5 B_LD=6 B_VL=7 B_HD=8 B_HU=9 */

typedef struct { int ydc, yac, y2dc, y2ac, uvdc, uvac; } MVq;
typedef struct { mu8 limit, ilevel, hev, inner; } MVf;
typedef struct {
    MVb br;
    int W, H, mbw, mbh;
    int use_seg, upd_map, abs_delta, qs[4], fs[4], segp[3];
    int simple, level, sharp, use_lfd, ref_d[4], mode_d[4], ftype;
    int skip_on, skip_p, nparts;
    MVb part[8];
    MVq dq[4];
    mu8 coef[4][8][3][11];
    mu8 *Y, *U, *V; int ys, us;
    MVf *fi;
    mu8 *topnz, *topmode;     /* per MB column: 9 contexts / 4 intra modes */
    mu8 leftnz[9], leftmode[4];
} MV;

static int mv_clip(int v, int hi) { return v < 0 ? 0 : v > hi ? hi : v; }
static mu8 mv_c8(int v) { return (mu8)(v < 0 ? 0 : v > 255 ? 255 : v); }

/* ---- coefficients ---- */
static int mv_large(MVb *b, const mu8 *p) {
    int v;
    if (!mv_bit(b, p[3])) { if (!mv_bit(b, p[4])) v = 2; else v = 3 + mv_bit(b, p[5]); }
    else if (!mv_bit(b, p[6])) {
        if (!mv_bit(b, p[7])) v = 5 + mv_bit(b, 159);
        else { v = 7 + 2 * mv_bit(b, 165); v += mv_bit(b, 145); }
    } else {
        int b1 = mv_bit(b, p[8]), b0 = mv_bit(b, p[9 + b1]), cat = 2 * b1 + b0;
        const mu8 *t;
        v = 0;
        for (t = mv_cat[cat]; *t; t++) v += v + mv_bit(b, *t);
        v += 3 + (8 << cat);
    }
    return v;
}
/* returns the index after the last non-zero coefficient (>= first); dq: dc/ac factors */
static int mv_coeffs(MVb *b, const mu8 (*P)[3][11], int ctx, const int *dq, int n, short *out) {
    const mu8 *p = P[mv_bands[n]][ctx];
    for (; n < 16; n++) {
        if (!mv_bit(b, p[0])) return n;
        while (!mv_bit(b, p[1])) {
            p = P[mv_bands[++n]][0];
            if (n == 16) return 16;
        }
        {
            const mu8 (*pc)[11] = P[mv_bands[n + 1]];
            int v;
            if (!mv_bit(b, p[2])) { v = 1; p = pc[1]; }
            else { v = mv_large(b, p); p = pc[2]; }
            if (mv_bit(b, 128)) v = -v;
            out[mv_zig[n]] = (short)(v * dq[n > 0]);
        }
    }
    return 16;
}

/* ---- inverse transforms ---- */
static int mv_mul1(int a) { return ((a * 20091) >> 16) + a; }
static int mv_mul2(int a) { return (a * 35468) >> 16; }
static void mv_idct(const short *in, mu8 *dst, int bps) {
    int C[16], *tmp = C, i;
    for (i = 0; i < 4; i++) {
        int a = in[0] + in[8], b = in[0] - in[8], c = mv_mul2(in[4]) - mv_mul1(in[12]), d = mv_mul1(in[4]) + mv_mul2(in[12]);
        tmp[0] = a + d; tmp[1] = b + c; tmp[2] = b - c; tmp[3] = a - d;
        tmp += 4; in++;
    }
    tmp = C;
    for (i = 0; i < 4; i++) {
        int dc = tmp[0] + 4, a = dc + tmp[8], b = dc - tmp[8], c = mv_mul2(tmp[4]) - mv_mul1(tmp[12]), d = mv_mul1(tmp[4]) + mv_mul2(tmp[12]);
        dst[0] = mv_c8(dst[0] + ((a + d) >> 3)); dst[1] = mv_c8(dst[1] + ((b + c) >> 3));
        dst[2] = mv_c8(dst[2] + ((b - c) >> 3)); dst[3] = mv_c8(dst[3] + ((a - d) >> 3));
        tmp++; dst += bps;
    }
}
static void mv_idct_dc(const short *in, mu8 *dst, int bps) {
    int dc = in[0] + 4, x, y;
    for (y = 0; y < 4; y++) for (x = 0; x < 4; x++) dst[y * bps + x] = mv_c8(dst[y * bps + x] + (dc >> 3));
}
static void mv_wht(const short *in, short *dst) {
    int tmp[16], i;
    for (i = 0; i < 4; i++) {
        int a0 = in[0 + i] + in[12 + i], a1 = in[4 + i] + in[8 + i], a2 = in[4 + i] - in[8 + i], a3 = in[0 + i] - in[12 + i];
        tmp[0 + i] = a0 + a1; tmp[8 + i] = a0 - a1; tmp[4 + i] = a3 + a2; tmp[12 + i] = a3 - a2;
    }
    for (i = 0; i < 4; i++) {
        int dc = tmp[0 + i * 4] + 3, a0 = dc + tmp[3 + i * 4], a1 = tmp[1 + i * 4] + tmp[2 + i * 4], a2 = tmp[1 + i * 4] - tmp[2 + i * 4], a3 = dc - tmp[3 + i * 4];
        dst[0] = (short)((a0 + a1) >> 3); dst[16] = (short)((a3 + a2) >> 3); dst[32] = (short)((a0 - a1) >> 3); dst[48] = (short)((a3 - a2) >> 3);
        dst += 64;
    }
}

/* ---- intra prediction in a 32-byte-stride work buffer (neighbours at -1 / -BPS, exactly as the format specifies) ---- */
#define MV_BPS 32
#define MV_AVG3(a, b, c) (mu8)(((a) + 2 * (b) + (c) + 2) >> 2)
#define MV_AVG2(a, b) (mu8)(((a) + (b) + 1) >> 1)
static void mv_fill(mu8 *dst, int size, int v) { int y; for (y = 0; y < size; y++) { int x; for (x = 0; x < size; x++) dst[y * MV_BPS + x] = (mu8)v; } }
static void mv_pred_tm(mu8 *dst, int size) {
    int x, y;
    for (y = 0; y < size; y++) for (x = 0; x < size; x++) dst[y * MV_BPS + x] = mv_c8(dst[x - MV_BPS] + dst[y * MV_BPS - 1] - dst[-MV_BPS - 1]);
}
static void mv_pred_vh(mu8 *dst, int size, int vert) {
    int x, y;
    for (y = 0; y < size; y++) for (x = 0; x < size; x++) dst[y * MV_BPS + x] = vert ? dst[x - MV_BPS] : dst[y * MV_BPS - 1];
}
static void mv_pred_dc(mu8 *dst, int size, int has_top, int has_left) {
    int s = 0, i, sh = size == 16 ? 4 : 3, v;
    if (has_top) { for (i = 0; i < size; i++) s += dst[i - MV_BPS]; }
    if (has_left) { for (i = 0; i < size; i++) s += dst[i * MV_BPS - 1]; }
    if (has_top && has_left) v = (s + size) >> (sh + 1);
    else if (has_top || has_left) v = (s + (size >> 1)) >> sh;
    else v = 128;
    mv_fill(dst, size, v);
}
#define DST(x, y) dst[(x) + (y) * MV_BPS]
static void mv_pred4(mu8 *dst, int mode) {
    const mu8 *top = dst - MV_BPS;
    int I = dst[-1], J = dst[-1 + MV_BPS], K = dst[-1 + 2 * MV_BPS], L = dst[-1 + 3 * MV_BPS], X = dst[-1 - MV_BPS];
    int A = top[0], B = top[1], C = top[2], D = top[3], E = top[4], F = top[5], G = top[6], H = top[7], x, y;
    switch (mode) {
    case 0: { int dc = 4; for (x = 0; x < 4; x++) dc += top[x] + dst[-1 + x * MV_BPS]; dc >>= 3; for (y = 0; y < 4; y++) for (x = 0; x < 4; x++) DST(x, y) = (mu8)dc; break; }
    case 1: mv_pred_tm(dst, 4); break;
    case 2: { mu8 v[4]; v[0] = MV_AVG3(X, A, B); v[1] = MV_AVG3(A, B, C); v[2] = MV_AVG3(B, C, D); v[3] = MV_AVG3(C, D, E);
              for (y = 0; y < 4; y++) { for (x = 0; x < 4; x++) DST(x, y) = v[x]; }
              break; }
    case 3: { mu8 v[4]; v[0] = MV_AVG3(X, I, J); v[1] = MV_AVG3(I, J, K); v[2] = MV_AVG3(J, K, L); v[3] = MV_AVG3(K, L, L);
              for (y = 0; y < 4; y++) { for (x = 0; x < 4; x++) DST(x, y) = v[y]; }
              break; }
    case 4: DST(0, 3) = MV_AVG3(J, K, L); DST(1, 3) = DST(0, 2) = MV_AVG3(I, J, K); DST(2, 3) = DST(1, 2) = DST(0, 1) = MV_AVG3(X, I, J);
            DST(3, 3) = DST(2, 2) = DST(1, 1) = DST(0, 0) = MV_AVG3(A, X, I); DST(3, 2) = DST(2, 1) = DST(1, 0) = MV_AVG3(B, A, X);
            DST(3, 1) = DST(2, 0) = MV_AVG3(C, B, A); DST(3, 0) = MV_AVG3(D, C, B); break;
    case 5: DST(0, 0) = DST(1, 2) = MV_AVG2(X, A); DST(1, 0) = DST(2, 2) = MV_AVG2(A, B); DST(2, 0) = DST(3, 2) = MV_AVG2(B, C); DST(3, 0) = MV_AVG2(C, D);
            DST(0, 3) = MV_AVG3(K, J, I); DST(0, 2) = MV_AVG3(J, I, X); DST(0, 1) = DST(1, 3) = MV_AVG3(I, X, A);
            DST(1, 1) = DST(2, 3) = MV_AVG3(X, A, B); DST(2, 1) = DST(3, 3) = MV_AVG3(A, B, C); DST(3, 1) = MV_AVG3(B, C, D); break;
    case 6: DST(0, 0) = MV_AVG3(A, B, C); DST(1, 0) = DST(0, 1) = MV_AVG3(B, C, D); DST(2, 0) = DST(1, 1) = DST(0, 2) = MV_AVG3(C, D, E);
            DST(3, 0) = DST(2, 1) = DST(1, 2) = DST(0, 3) = MV_AVG3(D, E, F); DST(3, 1) = DST(2, 2) = DST(1, 3) = MV_AVG3(E, F, G);
            DST(3, 2) = DST(2, 3) = MV_AVG3(F, G, H); DST(3, 3) = MV_AVG3(G, H, H); break;
    case 7: DST(0, 0) = MV_AVG2(A, B); DST(1, 0) = DST(0, 2) = MV_AVG2(B, C); DST(2, 0) = DST(1, 2) = MV_AVG2(C, D); DST(3, 0) = DST(2, 2) = MV_AVG2(D, E);
            DST(0, 1) = MV_AVG3(A, B, C); DST(1, 1) = DST(0, 3) = MV_AVG3(B, C, D); DST(2, 1) = DST(1, 3) = MV_AVG3(C, D, E);
            DST(3, 1) = DST(2, 3) = MV_AVG3(D, E, F); DST(3, 2) = MV_AVG3(E, F, G); DST(3, 3) = MV_AVG3(F, G, H); break;
    case 8: DST(0, 0) = DST(2, 1) = MV_AVG2(I, X); DST(0, 1) = DST(2, 2) = MV_AVG2(J, I); DST(0, 2) = DST(2, 3) = MV_AVG2(K, J); DST(0, 3) = MV_AVG2(L, K);
            DST(3, 0) = MV_AVG3(A, B, C); DST(2, 0) = MV_AVG3(X, A, B); DST(1, 0) = DST(3, 1) = MV_AVG3(I, X, A);
            DST(1, 1) = DST(3, 2) = MV_AVG3(J, I, X); DST(1, 2) = DST(3, 3) = MV_AVG3(K, J, I); DST(1, 3) = MV_AVG3(L, K, J); break;
    default:
            DST(0, 0) = MV_AVG2(I, J); DST(2, 0) = DST(0, 1) = MV_AVG2(J, K); DST(2, 1) = DST(0, 2) = MV_AVG2(K, L); DST(1, 0) = MV_AVG3(I, J, K);
            DST(3, 0) = DST(1, 1) = MV_AVG3(J, K, L); DST(3, 1) = DST(1, 2) = MV_AVG3(K, L, L);
            DST(3, 2) = DST(2, 2) = DST(0, 3) = DST(1, 3) = DST(2, 3) = DST(3, 3) = (mu8)L; break;
    }
}
#undef DST

/* ---- loop filter ---- */
static int mv_sc1(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }          /* [-1020,1020] -> [-128,127] */
static int mv_sc2(int v) { return v < -16 ? -16 : v > 15 ? 15 : v; }              /* [-112,112] -> [-16,15] */
static int mv_ab(int v) { return v < 0 ? -v : v; }
static void mv_f2(mu8 *p, int s) { int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], a = 3 * (q0 - p0) + mv_sc1(p1 - q1), a1 = mv_sc2((a + 4) >> 3), a2 = mv_sc2((a + 3) >> 3); p[-s] = mv_c8(p0 + a2); p[0] = mv_c8(q0 - a1); }
static void mv_f4(mu8 *p, int s) { int p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], a = 3 * (q0 - p0), a1 = mv_sc2((a + 4) >> 3), a2 = mv_sc2((a + 3) >> 3), a3 = (a1 + 1) >> 1;
    p[-2 * s] = mv_c8(p1 + a3); p[-s] = mv_c8(p0 + a2); p[0] = mv_c8(q0 - a1); p[s] = mv_c8(q1 - a3); }
static void mv_f6(mu8 *p, int s) { int p2 = p[-3 * s], p1 = p[-2 * s], p0 = p[-s], q0 = p[0], q1 = p[s], q2 = p[2 * s], a = mv_sc1(3 * (q0 - p0) + mv_sc1(p1 - q1)),
    a1 = (27 * a + 63) >> 7, a2 = (18 * a + 63) >> 7, a3 = (9 * a + 63) >> 7;
    p[-3 * s] = mv_c8(p2 + a3); p[-2 * s] = mv_c8(p1 + a2); p[-s] = mv_c8(p0 + a1); p[0] = mv_c8(q0 - a1); p[s] = mv_c8(q1 - a2); p[2 * s] = mv_c8(q2 - a3); }
static int mv_hev(const mu8 *p, int s, int t) { return mv_ab(p[-2 * s] - p[-s]) > t || mv_ab(p[s] - p[0]) > t; }
static int mv_need(const mu8 *p, int s, int t) { return 4 * mv_ab(p[-s] - p[0]) + mv_ab(p[-2 * s] - p[s]) <= t; }
static int mv_need2(const mu8 *p, int s, int t, int it) {
    if (4 * mv_ab(p[-s] - p[0]) + mv_ab(p[-2 * s] - p[s]) > t) return 0;
    return mv_ab(p[-4 * s] - p[-3 * s]) <= it && mv_ab(p[-3 * s] - p[-2 * s]) <= it && mv_ab(p[-2 * s] - p[-s]) <= it &&
           mv_ab(p[3 * s] - p[2 * s]) <= it && mv_ab(p[2 * s] - p[s]) <= it && mv_ab(p[s] - p[0]) <= it;
}
static void mv_loop26(mu8 *p, int hs, int vs, int size, int thresh, int it, int hev) {   /* macroblock edges */
    int t2 = 2 * thresh + 1;
    while (size-- > 0) { if (mv_need2(p, hs, t2, it)) { if (mv_hev(p, hs, hev)) mv_f2(p, hs); else mv_f6(p, hs); } p += vs; }
}
static void mv_loop24(mu8 *p, int hs, int vs, int size, int thresh, int it, int hev) {   /* inner edges */
    int t2 = 2 * thresh + 1;
    while (size-- > 0) { if (mv_need2(p, hs, t2, it)) { if (mv_hev(p, hs, hev)) mv_f2(p, hs); else mv_f4(p, hs); } p += vs; }
}
static void mv_simple(mu8 *p, int hs, int vs, int thresh) {
    int t2 = 2 * thresh + 1, i;
    for (i = 0; i < 16; i++) if (mv_need(p + i * vs, hs, t2)) mv_f2(p + i * vs, hs);
}
static void mv_filter_frame(MV *m) {
    int mx, my, k;
    if (!m->ftype) return;
    for (my = 0; my < m->mbh; my++) for (mx = 0; mx < m->mbw; mx++) {
        MVf *f = &m->fi[my * m->mbw + mx];
        mu8 *y = m->Y + my * 16 * m->ys + mx * 16, *u = m->U + my * 8 * m->us + mx * 8, *v = m->V + my * 8 * m->us + mx * 8;
        int limit = f->limit, il = f->ilevel, hv = f->hev;
        if (!limit) continue;
        if (m->ftype == 1) {
            if (mx > 0) mv_simple(y, 1, m->ys, limit + 4);
            if (f->inner) for (k = 1; k <= 3; k++) mv_simple(y + 4 * k, 1, m->ys, limit);
            if (my > 0) mv_simple(y, m->ys, 1, limit + 4);
            if (f->inner) for (k = 1; k <= 3; k++) mv_simple(y + 4 * k * m->ys, m->ys, 1, limit);
        } else {
            if (mx > 0) { mv_loop26(y, 1, m->ys, 16, limit + 4, il, hv); mv_loop26(u, 1, m->us, 8, limit + 4, il, hv); mv_loop26(v, 1, m->us, 8, limit + 4, il, hv); }
            if (f->inner) {
                for (k = 1; k <= 3; k++) mv_loop24(y + 4 * k, 1, m->ys, 16, limit, il, hv);
                mv_loop24(u + 4, 1, m->us, 8, limit, il, hv); mv_loop24(v + 4, 1, m->us, 8, limit, il, hv);
            }
            if (my > 0) { mv_loop26(y, m->ys, 1, 16, limit + 4, il, hv); mv_loop26(u, m->us, 1, 8, limit + 4, il, hv); mv_loop26(v, m->us, 1, 8, limit + 4, il, hv); }
            if (f->inner) {
                for (k = 1; k <= 3; k++) mv_loop24(y + 4 * k * m->ys, m->ys, 1, 16, limit, il, hv);
                mv_loop24(u + 4 * m->us, m->us, 1, 8, limit, il, hv); mv_loop24(v + 4 * m->us, m->us, 1, 8, limit, il, hv);
            }
        }
    }
}

/* ---- ALPH chunk: raw or VP8L-coded (headerless, alpha in the green channel), with optional prediction filters ---- */
static int mv_alpha(const mu8 *d, int n, mu8 *out, int W, int H) {
    int comp = d[0] & 3, filt = d[0] >> 2 & 3, x, y;
    if (n < 2) return 0;
    if (comp == 0) { if (n - 1 < W * H) return 0; for (x = 0; x < W * H; x++) out[x] = d[1 + x]; }
    else if (comp == 1) {
        unsigned *tmp = (unsigned *)MI_ALLOC((long long)W * H * 4);
        int ha = 0, ok;
        if (!tmp) return 0;
        ok = mw_vp8l_x(d + 1, n - 1, tmp, W, H, &ha, 0);
        if (ok) for (x = 0; x < W * H; x++) out[x] = (mu8)(tmp[x] >> 8);
        MI_FREE(tmp);
        if (!ok) return 0;
    } else return 0;
    if (filt) {
        for (y = 0; y < H; y++) for (x = 0; x < W; x++) {
            int i = y * W + x, pr;
            if (filt == 1) pr = x > 0 ? out[i - 1] : y > 0 ? out[i - W] : 0;
            else if (filt == 2) pr = y > 0 ? out[i - W] : x > 0 ? out[i - 1] : 0;
            else if (y == 0) pr = x > 0 ? out[i - 1] : 0;
            else if (x == 0) pr = out[i - W];
            else { int g = out[i - 1] + out[i - W] - out[i - W - 1]; pr = g < 0 ? 0 : g > 255 ? 255 : g; }
            out[i] = (mu8)(out[i] + pr);
        }
    }
    return 1;
}

/* ---- the frame ---- */
static int mv_decode(const mu8 *d, int n, unsigned *out, int W, int H, const mu8 *alpha, int alen) {
    MV *m;
    MVf sf[4][2];
    int tag, fpsz, i, t, b, c, p, mx, my, ok = 0, ps;
    const mu8 *pp;
    if (n < 10 || (d[0] & 1)) return 0;
    tag = d[0] | d[1] << 8 | d[2] << 16; fpsz = tag >> 5;
    if (d[3] != 0x9d || d[4] != 0x01 || d[5] != 0x2a) return 0;
    if (((d[6] | d[7] << 8) & 0x3fff) != W || ((d[8] | d[9] << 8) & 0x3fff) != H) return 0;
    if (fpsz > n - 10) return 0;
    m = (MV *)MI_ALLOC(sizeof(MV));
    if (!m) return 0;
    m->W = W; m->H = H; m->mbw = (W + 15) >> 4; m->mbh = (H + 15) >> 4;
    m->ys = m->mbw * 16; m->us = m->mbw * 8;
    m->Y = (mu8 *)MI_ALLOC((long long)m->ys * m->mbh * 16); m->U = (mu8 *)MI_ALLOC((long long)m->us * m->mbh * 8); m->V = (mu8 *)MI_ALLOC((long long)m->us * m->mbh * 8);
    m->fi = (MVf *)MI_ALLOC((long long)m->mbw * m->mbh * sizeof(MVf)); m->topnz = (mu8 *)MI_ALLOC((long long)m->mbw * 9); m->topmode = (mu8 *)MI_ALLOC((long long)m->mbw * 4);
    if (!m->Y || !m->U || !m->V || !m->fi || !m->topnz || !m->topmode) goto done;
    mv_init(&m->br, d + 10, fpsz);
    mv_bit(&m->br, 128); mv_bit(&m->br, 128);                                   /* colour space, clamping type */
    m->use_seg = mv_bit(&m->br, 128); m->upd_map = 0; m->abs_delta = 0;
    for (i = 0; i < 3; i++) m->segp[i] = 255;
    if (m->use_seg) {
        m->upd_map = mv_bit(&m->br, 128);
        if (mv_bit(&m->br, 128)) {
            m->abs_delta = mv_bit(&m->br, 128);
            for (i = 0; i < 4; i++) m->qs[i] = mv_bit(&m->br, 128) ? mv_sval(&m->br, 7) : 0;
            for (i = 0; i < 4; i++) m->fs[i] = mv_bit(&m->br, 128) ? mv_sval(&m->br, 6) : 0;
        }
        if (m->upd_map) for (i = 0; i < 3; i++) m->segp[i] = mv_bit(&m->br, 128) ? mv_val(&m->br, 8) : 255;
    }
    m->simple = mv_bit(&m->br, 128); m->level = mv_val(&m->br, 6); m->sharp = mv_val(&m->br, 3); m->use_lfd = mv_bit(&m->br, 128);
    if (m->use_lfd && mv_bit(&m->br, 128)) {
        for (i = 0; i < 4; i++) if (mv_bit(&m->br, 128)) m->ref_d[i] = mv_sval(&m->br, 6);
        for (i = 0; i < 4; i++) if (mv_bit(&m->br, 128)) m->mode_d[i] = mv_sval(&m->br, 6);
    }
    m->ftype = m->level == 0 ? 0 : m->simple ? 1 : 2;
    /* token partitions */
    m->nparts = 1 << mv_val(&m->br, 2);
    pp = d + 10 + fpsz; ps = n - 10 - fpsz;
    if (ps < 3 * (m->nparts - 1)) goto done;
    {
        const mu8 *sz = pp, *data = pp + 3 * (m->nparts - 1);
        int left = ps - 3 * (m->nparts - 1);
        for (i = 0; i < m->nparts; i++) {
            int l = i < m->nparts - 1 ? sz[3 * i] | sz[3 * i + 1] << 8 | sz[3 * i + 2] << 16 : left;
            if (l > left) l = left;
            mv_init(&m->part[i], data, l);
            data += l; left -= l;
        }
    }
    /* quantizers */
    {
        int base = mv_val(&m->br, 7), dy1dc = mv_bit(&m->br, 128) ? mv_sval(&m->br, 4) : 0, dy2dc = mv_bit(&m->br, 128) ? mv_sval(&m->br, 4) : 0,
            dy2ac = mv_bit(&m->br, 128) ? mv_sval(&m->br, 4) : 0, duvdc = mv_bit(&m->br, 128) ? mv_sval(&m->br, 4) : 0, duvac = mv_bit(&m->br, 128) ? mv_sval(&m->br, 4) : 0;
        for (i = 0; i < 4; i++) {
            int q;
            if (m->use_seg) { q = m->qs[i]; if (!m->abs_delta) q += base; }
            else { if (i > 0) { m->dq[i] = m->dq[0]; continue; } q = base; }
            m->dq[i].ydc = mv_dc[mv_clip(q + dy1dc, 127)]; m->dq[i].yac = mv_ac[mv_clip(q, 127)];
            m->dq[i].y2dc = mv_dc[mv_clip(q + dy2dc, 127)] * 2; m->dq[i].y2ac = (mv_ac[mv_clip(q + dy2ac, 127)] * 101581) >> 16;
            if (m->dq[i].y2ac < 8) m->dq[i].y2ac = 8;
            m->dq[i].uvdc = mv_dc[mv_clip(q + duvdc, 117)]; m->dq[i].uvac = mv_ac[mv_clip(q + duvac, 127)];
        }
    }
    mv_bit(&m->br, 128);                                                       /* refresh entropy probs (ignored) */
    for (t = 0; t < 4; t++) for (b = 0; b < 8; b++) for (c = 0; c < 3; c++) for (p = 0; p < 11; p++) {
        int k = ((t * 8 + b) * 3 + c) * 11 + p;
        m->coef[t][b][c][p] = mv_bit(&m->br, mv_coefup[k]) ? (mu8)mv_val(&m->br, 8) : mv_coef0[k];
    }
    m->skip_on = mv_bit(&m->br, 128); m->skip_p = m->skip_on ? mv_val(&m->br, 8) : 0;
    /* per-segment filter strengths */
    {
        int s, i4;
        for (s = 0; s < 4; s++) for (i4 = 0; i4 < 2; i4++) {
            int base = m->use_seg ? (m->abs_delta ? m->fs[s] : m->level + m->fs[s]) : m->level, lv = base, il;
            sf[s][i4].limit = sf[s][i4].ilevel = sf[s][i4].hev = 0; sf[s][i4].inner = (mu8)i4;
            if (!m->ftype) continue;
            if (m->use_lfd) { lv += m->ref_d[0]; if (i4) lv += m->mode_d[0]; }
            lv = mv_clip(lv, 63);
            if (lv > 0) {
                il = lv;
                if (m->sharp > 0) { il >>= m->sharp > 4 ? 2 : 1; if (il > 9 - m->sharp) il = 9 - m->sharp; }
                if (il < 1) il = 1;
                sf[s][i4].ilevel = (mu8)il; sf[s][i4].limit = (mu8)(2 * lv + il); sf[s][i4].hev = (mu8)(lv >= 40 ? 2 : lv >= 15 ? 1 : 0);
            }
        }
    }
        {
            mu8 wb[MV_BPS * 40];
            for (i = 0; i < m->mbw * 9; i++) m->topnz[i] = 0;
            for (i = 0; i < m->mbw * 4; i++) m->topmode[i] = 0;
            for (my = 0; my < m->mbh; my++) {
                MVb *tb = &m->part[my & (m->nparts - 1)];
                for (i = 0; i < 9; i++) m->leftnz[i] = 0;
                for (i = 0; i < 4; i++) m->leftmode[i] = 0;
                for (mx = 0; mx < m->mbw; mx++) {
                    int seg = 0, skip = 0, i4x4, ymode = 0, uvmode, imodes[16], k, x, y;
                    short co[384];
                    int nz[25];
                    (void)c;
                    mu8 *top = m->topmode + mx * 4;
                    mu8 *Yd = wb + MV_BPS + 8, *Ud = wb + MV_BPS * 18 + 8, *Vd = Ud + 16;
                    if (m->upd_map) seg = !mv_bit(&m->br, m->segp[0]) ? mv_bit(&m->br, m->segp[1]) : mv_bit(&m->br, m->segp[2]) + 2;
                    if (m->skip_on) skip = mv_bit(&m->br, m->skip_p);
                    i4x4 = !mv_bit(&m->br, 145);
                    if (!i4x4) {
                        ymode = mv_bit(&m->br, 156) ? (mv_bit(&m->br, 128) ? 1 : 3) : (mv_bit(&m->br, 163) ? 2 : 0);
                        for (i = 0; i < 4; i++) { top[i] = (mu8)ymode; m->leftmode[i] = (mu8)ymode; }
                    } else {
                        for (y = 0; y < 4; y++) {
                            int lm = m->leftmode[y];
                            for (x = 0; x < 4; x++) {
                                const mu8 *pr = mv_bmode + (top[x] * 10 + lm) * 9;
                                int q = mv_i4tree[mv_bit(&m->br, pr[0])];
                                while (q > 0) q = mv_i4tree[2 * q + mv_bit(&m->br, pr[q])];
                                lm = -q; top[x] = (mu8)lm; imodes[y * 4 + x] = lm;
                            }
                            m->leftmode[y] = (mu8)lm;
                        }
                    }
                    uvmode = !mv_bit(&m->br, 142) ? 0 : !mv_bit(&m->br, 114) ? 2 : mv_bit(&m->br, 183) ? 1 : 3;
                    /* residuals */
                    for (i = 0; i < 384; i++) co[i] = 0;
                    for (i = 0; i < 25; i++) nz[i] = 0;
                    {
                        mu8 *tn = m->topnz + mx * 9, *ln = m->leftnz;
                        int nonzero = 0;
                        if (!skip) {
                            const MVq *q = &m->dq[seg];
                            int dqy1[2], dqy2[2], dquv[2], first;
                            dqy1[0] = q->ydc; dqy1[1] = q->yac; dqy2[0] = q->y2dc; dqy2[1] = q->y2ac; dquv[0] = q->uvdc; dquv[1] = q->uvac;
                            if (!i4x4) {
                                short dc[16];
                                int nzd;
                                for (i = 0; i < 16; i++) dc[i] = 0;
                                nzd = mv_coeffs(tb, m->coef[1], tn[8] + ln[8], dqy2, 0, dc);
                                tn[8] = ln[8] = nzd > 0;
                                if (nzd > 1) mv_wht(dc, co);
                                else { int dc0 = (dc[0] + 3) >> 3; for (i = 0; i < 16; i++) co[i * 16] = (short)dc0; }
                                if (nzd) nonzero = 1;
                                first = 1;
                            } else first = 0;
                            for (y = 0; y < 4; y++) for (x = 0; x < 4; x++) {
                                int r = mv_coeffs(tb, m->coef[first ? 0 : 3], tn[x] + ln[y], dqy1, first, co + (y * 4 + x) * 16);
                                tn[x] = ln[y] = r > first; nz[y * 4 + x] = r;
                                if (r > first) nonzero = 1;
                            }
                            for (c = 0; c < 2; c++) for (y = 0; y < 2; y++) for (x = 0; x < 2; x++) {
                                int r = mv_coeffs(tb, m->coef[2], tn[4 + c * 2 + x] + ln[4 + c * 2 + y], dquv, 0, co + 256 + (c * 4 + y * 2 + x) * 16);
                                tn[4 + c * 2 + x] = ln[4 + c * 2 + y] = r > 0; nz[16 + c * 4 + y * 2 + x] = r;
                                if (r > 0) nonzero = 1;
                            }
                        } else {
                            for (i = 0; i < 8; i++) { tn[i] = 0; ln[i] = 0; }
                            if (!i4x4) tn[8] = ln[8] = 0;
                        }
                        if (m->ftype) {
                            MVf *f = &m->fi[my * m->mbw + mx];
                            *f = sf[seg][i4x4];
                            f->inner = (mu8)(i4x4 || nonzero);
                        }
                    }
                    /* neighbours in the work buffer */
                    for (i = 0; i < MV_BPS * 40; i++) wb[i] = 0;
                    if (my > 0) {
                        for (i = 0; i < 16; i++) Yd[-MV_BPS + i] = m->Y[(my * 16 - 1) * m->ys + mx * 16 + i];
                        for (i = 0; i < 8; i++) { Ud[-MV_BPS + i] = m->U[(my * 8 - 1) * m->us + mx * 8 + i]; Vd[-MV_BPS + i] = m->V[(my * 8 - 1) * m->us + mx * 8 + i]; }
                        if (mx > 0) { Yd[-MV_BPS - 1] = m->Y[(my * 16 - 1) * m->ys + mx * 16 - 1]; Ud[-MV_BPS - 1] = m->U[(my * 8 - 1) * m->us + mx * 8 - 1]; Vd[-MV_BPS - 1] = m->V[(my * 8 - 1) * m->us + mx * 8 - 1]; }
                        else { Yd[-MV_BPS - 1] = Ud[-MV_BPS - 1] = Vd[-MV_BPS - 1] = 129; }
                        if (mx < m->mbw - 1) for (i = 0; i < 4; i++) Yd[-MV_BPS + 16 + i] = m->Y[(my * 16 - 1) * m->ys + mx * 16 + 16 + i];
                        else for (i = 0; i < 4; i++) Yd[-MV_BPS + 16 + i] = Yd[-MV_BPS + 15];
                    } else {
                        for (i = -1; i < 20; i++) Yd[-MV_BPS + i] = 127;
                        for (i = -1; i < 8; i++) { Ud[-MV_BPS + i] = 127; Vd[-MV_BPS + i] = 127; }
                    }
                    if (mx > 0) {
                        for (i = 0; i < 16; i++) Yd[i * MV_BPS - 1] = m->Y[(my * 16 + i) * m->ys + mx * 16 - 1];
                        for (i = 0; i < 8; i++) { Ud[i * MV_BPS - 1] = m->U[(my * 8 + i) * m->us + mx * 8 - 1]; Vd[i * MV_BPS - 1] = m->V[(my * 8 + i) * m->us + mx * 8 - 1]; }
                    } else {
                        for (i = 0; i < 16; i++) Yd[i * MV_BPS - 1] = 129;
                        for (i = 0; i < 8; i++) { Ud[i * MV_BPS - 1] = 129; Vd[i * MV_BPS - 1] = 129; }
                    }
                    for (k = 1; k < 4; k++) for (i = 0; i < 4; i++) Yd[(4 * k - 1) * MV_BPS + 16 + i] = Yd[-MV_BPS + 16 + i];   /* top-right of the lower subblock rows */
                    /* predict + residual */
                    if (!i4x4) {
                        int md = ymode;
                        if (md == 0) mv_pred_dc(Yd, 16, my > 0, mx > 0);
                        else if (md == 1) mv_pred_tm(Yd, 16); else if (md == 2) mv_pred_vh(Yd, 16, 1); else mv_pred_vh(Yd, 16, 0);
                        for (k = 0; k < 16; k++) {
                            mu8 *dst = Yd + (k >> 2) * 4 * MV_BPS + (k & 3) * 4;
                            if (nz[k] > 1) mv_idct(co + k * 16, dst, MV_BPS); else if (co[k * 16]) mv_idct_dc(co + k * 16, dst, MV_BPS);
                        }
                    } else {
                        for (k = 0; k < 16; k++) {
                            mu8 *dst = Yd + (k >> 2) * 4 * MV_BPS + (k & 3) * 4;
                            mv_pred4(dst, imodes[k]);
                            if (nz[k] > 1) mv_idct(co + k * 16, dst, MV_BPS); else if (co[k * 16]) mv_idct_dc(co + k * 16, dst, MV_BPS);
                        }
                    }
                    for (c = 0; c < 2; c++) {
                        mu8 *pd = c ? Vd : Ud;
                        if (uvmode == 0) mv_pred_dc(pd, 8, my > 0, mx > 0);
                        else if (uvmode == 1) mv_pred_tm(pd, 8); else if (uvmode == 2) mv_pred_vh(pd, 8, 1); else mv_pred_vh(pd, 8, 0);
                        for (k = 0; k < 4; k++) {
                            mu8 *dst = pd + (k >> 1) * 4 * MV_BPS + (k & 1) * 4;
                            short *cf = co + 256 + (c * 4 + k) * 16;
                            if (nz[16 + c * 4 + k] > 1) mv_idct(cf, dst, MV_BPS); else if (cf[0]) mv_idct_dc(cf, dst, MV_BPS);
                        }
                    }
                    for (y = 0; y < 16; y++) for (x = 0; x < 16; x++) m->Y[(my * 16 + y) * m->ys + mx * 16 + x] = Yd[y * MV_BPS + x];
                    for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) { m->U[(my * 8 + y) * m->us + mx * 8 + x] = Ud[y * MV_BPS + x]; m->V[(my * 8 + y) * m->us + mx * 8 + x] = Vd[y * MV_BPS + x]; }
                }
            }
        }
    mv_filter_frame(m);
    ok = 1;
    /* YUV -> RGB with fancy upsampling of the chroma planes */
    {
        int cw = (W + 1) >> 1, ch = (H + 1) >> 1, y, x;
        mu8 *a = 0;
        if (alpha && alen > 0) {
            a = (mu8 *)MI_ALLOC((long long)W * H);
            if (a) { if (!mv_alpha(alpha, alen, a, W, H)) { MI_FREE(a); a = 0; } }
        }
        for (y = 0; y < H; y++) {
            int cy = (y + 1) >> 1;                                              /* chroma row nearest below for odd rows, own for even rows */
            int top = y & 1 ? (y - 1) >> 1 : (y ? (y >> 1) - 1 : 0), cur = y & 1 ? (y + 1) >> 1 : y >> 1;
            int bottom_row = !(y & 1) && y > 0, k;
            (void)cy;
            if (cur >= ch) cur = ch - 1;
            if (top >= ch) top = ch - 1;
            for (x = 0; x < W; x++) {
                int cx = x >> 1, nx = (x & 1) ? cx + 1 : cx - 1;
                int ul, vl, ut, vt, utl, vtl, ux, vx;
                int Yv = m->Y[y * m->ys + x], Rr, Gg, Bb;
                if (nx < 0) nx = 0;
                if (nx >= cw) nx = cw - 1;
                (void)k;
                /* 4 chroma samples: this column / neighbour column on the near row (weight 3) and on the far row (weight 1), bilinear 9-3-3-1 */
                {
                    int near_r = bottom_row ? cur : (y == 0 ? 0 : top), far_r = bottom_row ? top : cur;
                    if (y == 0) { near_r = 0; far_r = 0; }
                    ul = m->U[near_r * m->us + cx]; vl = m->V[near_r * m->us + cx];
                    ut = m->U[near_r * m->us + nx]; vt = m->V[near_r * m->us + nx];
                    utl = m->U[far_r * m->us + cx]; vtl = m->V[far_r * m->us + cx];
                    ux = m->U[far_r * m->us + nx]; vx = m->V[far_r * m->us + nx];
                }
                {
                    int U = (9 * ul + 3 * ut + 3 * utl + ux + 8) >> 4, V = (9 * vl + 3 * vt + 3 * vtl + vx + 8) >> 4;
                    int yy = (Yv * 19077) >> 8;
                    Rr = yy + ((V * 26149) >> 8) - 14234; Gg = yy - ((U * 6419) >> 8) - ((V * 13320) >> 8) + 8708; Bb = yy + ((U * 33050) >> 8) - 17685;
                    Rr = Rr < 0 ? 0 : Rr > 16383 ? 255 : Rr >> 6; Gg = Gg < 0 ? 0 : Gg > 16383 ? 255 : Gg >> 6; Bb = Bb < 0 ? 0 : Bb > 16383 ? 255 : Bb >> 6;
                    out[y * W + x] = ((unsigned)(a ? a[y * W + x] : 255) << 24) | ((unsigned)Rr << 16) | ((unsigned)Gg << 8) | (unsigned)Bb;
                }
            }
        }
        MI_FREE(a);
    }
done:
    MI_FREE(m->Y); MI_FREE(m->U); MI_FREE(m->V); MI_FREE(m->fi); MI_FREE(m->topnz); MI_FREE(m->topmode); MI_FREE(m);
    return ok;
}
