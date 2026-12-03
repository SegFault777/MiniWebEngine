/* SPDX-License-Identifier: GPL-3.0-only */
/* MiniWebEngine v0.7 image decoders (no dependencies): PNG (all colour types and bit depths, Adam7),
 * JPEG (baseline and extended sequential Huffman, 8-bit, grey/YCbCr, restart markers), GIF (first frame,
 * transparency, interlace) and BMP (1/4/8/24/32-bit uncompressed). Not supported: progressive JPEG,
 * arithmetic-coded JPEG, CMYK, RLE bitmaps, animation (the first GIF / WebP frame is shown), lossy WebP (VP8), AVIF.
 * v0.13: lossless WebP (VP8L, incl. alpha and the first frame of animations) is decoded bit-exactly.
 * Output pixels are 0xAARRGGBB (not premultiplied). Every size field of the input is range-checked;
 * decoding fails (returns 0) instead of reading or writing out of bounds. */
#ifndef MWE_IMG_H
#define MWE_IMG_H

typedef unsigned char mu8;
#define MI_MAXDIM 8192

static int mi_be32(const mu8 *p) { return (int)(((unsigned)p[0] << 24) | ((unsigned)p[1] << 16) | ((unsigned)p[2] << 8) | p[3]); }
static int mi_le16(const mu8 *p) { return p[0] | (p[1] << 8); }
static int mi_le32(const mu8 *p) { return (int)((unsigned)p[0] | ((unsigned)p[1] << 8) | ((unsigned)p[2] << 16) | ((unsigned)p[3] << 24)); }

/* ---------------------------------------------------------------- inflate (RFC 1951) */
typedef struct { const mu8 *s; int sn, si; unsigned tag; int bc; mu8 *d; int dn, di; int err; } MInf;
typedef struct { unsigned short cnt[16], sym[288]; } MTree;

static int mi_bit(MInf *z) {
    int b;
    if (!z->bc--) {
        if (z->si >= z->sn) { z->err = 1; z->bc = 0; return 0; }
        z->tag = z->s[z->si++]; z->bc = 7;
    }
    b = (int)(z->tag & 1); z->tag >>= 1; return b;
}
static unsigned mi_bits(MInf *z, int n) { unsigned v = 0; int i; for (i = 0; i < n; i++) v |= (unsigned)mi_bit(z) << i; return v; }
static void mi_tree(MTree *t, const mu8 *len, int num) {
    unsigned short off[16]; int i; unsigned sum = 0;
    for (i = 0; i < 16; i++) t->cnt[i] = 0;
    for (i = 0; i < num; i++) t->cnt[len[i]]++;
    t->cnt[0] = 0;
    for (i = 0; i < 16; i++) { off[i] = (unsigned short)sum; sum += t->cnt[i]; }
    for (i = 0; i < num; i++) if (len[i]) t->sym[off[len[i]]++] = (unsigned short)i;
}
static int mi_sym(MInf *z, const MTree *t) {
    int sum = 0, cur = 0, len = 0;
    do {
        cur = 2 * cur + mi_bit(z); ++len;
        if (len > 15) { z->err = 1; return 0; }
        sum += t->cnt[len]; cur -= t->cnt[len];
    } while (cur >= 0);
    return t->sym[sum + cur];
}
static const unsigned short mi_lbase[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
static const mu8 mi_lext[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
static const unsigned short mi_dbase[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
static const mu8 mi_dext[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
static int mi_inflate_codes(MInf *z, const MTree *lt, const MTree *dt) {
    for (;;) {
        int s = mi_sym(z, lt), len, dist, i;
        if (z->err) return 0;
        if (s < 256) { if (z->di >= z->dn) return 0; z->d[z->di++] = (mu8)s; continue; }
        if (s == 256) return 1;
        s -= 257; if (s >= 29) return 0;
        len = mi_lbase[s] + (int)mi_bits(z, mi_lext[s]);
        s = mi_sym(z, dt); if (z->err || s >= 30) return 0;
        dist = mi_dbase[s] + (int)mi_bits(z, mi_dext[s]);
        if (dist > z->di || z->di + len > z->dn) return 0;
        for (i = 0; i < len; i++) { z->d[z->di] = z->d[z->di - dist]; z->di++; }
        if (z->err) return 0;
    }
}
/* zlib stream -> d[0..dn); returns the number of bytes produced, or -1 */
static int mi_zlib(const mu8 *s, int sn, mu8 *d, int dn) {
    static MTree fl, fd, lt, dt;
    static int fixed_ready;
    MInf z; int last;
    if (sn < 2 || (s[0] & 15) != 8 || ((s[0] << 8) | s[1]) % 31 || (s[1] & 32)) return -1;
    z.s = s + 2; z.sn = sn - 2; z.si = 0; z.tag = 0; z.bc = 0; z.d = d; z.dn = dn; z.di = 0; z.err = 0;
    if (!fixed_ready) {
        mu8 l[288]; int i;
        for (i = 0; i < 144; i++) l[i] = 8;
        for (; i < 256; i++) l[i] = 9;
        for (; i < 280; i++) l[i] = 7;
        for (; i < 288; i++) l[i] = 8;
        mi_tree(&fl, l, 288);
        for (i = 0; i < 30; i++) l[i] = 5;
        mi_tree(&fd, l, 30);
        fixed_ready = 1;
    }
    do {
        int type;
        last = mi_bit(&z); type = (int)mi_bits(&z, 2);
        if (z.err) return -1;
        if (type == 0) {
            int len, i;
            z.bc = 0;
            if (z.si + 4 > z.sn) return -1;
            len = z.s[z.si] | (z.s[z.si + 1] << 8);
            if ((len ^ (z.s[z.si + 2] | (z.s[z.si + 3] << 8))) != 0xFFFF) return -1;
            z.si += 4;
            if (z.si + len > z.sn || z.di + len > z.dn) return -1;
            for (i = 0; i < len; i++) z.d[z.di++] = z.s[z.si++];
        } else if (type == 1) {
            if (!mi_inflate_codes(&z, &fl, &fd)) return -1;
        } else if (type == 2) {
            static const mu8 order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
            mu8 l[320]; int hlit = (int)mi_bits(&z, 5) + 257, hdist = (int)mi_bits(&z, 5) + 1, hclen = (int)mi_bits(&z, 4) + 4, i, n;
            MTree ct;
            for (i = 0; i < 19; i++) l[i] = 0;
            for (i = 0; i < hclen; i++) l[order[i]] = (mu8)mi_bits(&z, 3);
            mi_tree(&ct, l, 19);
            if (hlit > 286 || hdist > 30) return -1;
            for (n = 0; n < hlit + hdist;) {
                int s2 = mi_sym(&z, &ct), rep, v = 0;
                if (z.err) return -1;
                if (s2 < 16) { l[n++] = (mu8)s2; continue; }
                if (s2 == 16) { if (!n) return -1; v = l[n - 1]; rep = 3 + (int)mi_bits(&z, 2); }
                else if (s2 == 17) rep = 3 + (int)mi_bits(&z, 3);
                else rep = 11 + (int)mi_bits(&z, 7);
                if (n + rep > hlit + hdist) return -1;
                while (rep--) l[n++] = (mu8)v;
            }
            mi_tree(&lt, l, hlit); mi_tree(&dt, l + hlit, hdist);
            if (!mi_inflate_codes(&z, &lt, &dt)) return -1;
        } else return -1;
        if (z.err) return -1;
    } while (!last);
    return z.di;
}

/* ---------------------------------------------------------------- scratch + PNG */
#ifndef MI_ALLOC                                   /* standalone use (tests/img): plain calloc/free */
#include <stdlib.h>
#define MI_ALLOC(n) calloc(1, (n))
#define MI_FREE(p) free(p)
#endif
#define MI_SCRATCH (24 << 20)                      /* largest scratch one decode may ask for */
static mu8 *mi_scr;                                /* allocated by the decoder that needs it, released by mi_decode() */

static int mi_paeth(int a, int b, int c) {
    int p = a + b - c, pa = p > a ? p - a : a - p, pb = p > b ? p - b : b - p, pc = p > c ? p - c : c - p;
    return (pa <= pb && pa <= pc) ? a : (pb <= pc ? b : c);
}
/* undo the PNG filter of one scanline in place; prev may be NULL (all zero) */
static int mi_unfilter(mu8 *cur, const mu8 *prev, int stride, int bpp, int ft) {
    int i;
    for (i = 0; i < stride; i++) {
        int a = i >= bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0, c = (prev && i >= bpp) ? prev[i - bpp] : 0, x = cur[i];
        switch (ft) {
        case 0: break;
        case 1: x += a; break;
        case 2: x += b; break;
        case 3: x += (a + b) >> 1; break;
        case 4: x += mi_paeth(a, b, c); break;
        default: return 0;
        }
        cur[i] = (mu8)x;
    }
    return 1;
}
static int mi_png_hdr(const mu8 *d, int n, int *w, int *h, int *depth, int *ct, int *il) {
    static const mu8 sig[8] = { 137,80,78,71,13,10,26,10 };
    int i;
    if (n < 33) return 0;
    for (i = 0; i < 8; i++) if (d[i] != sig[i]) return 0;
    if (mi_be32(d + 8) != 13 || d[12] != 'I' || d[13] != 'H' || d[14] != 'D' || d[15] != 'R') return 0;
    *w = mi_be32(d + 16); *h = mi_be32(d + 20); *depth = d[24]; *ct = d[25]; *il = d[28];
    if (*w <= 0 || *h <= 0 || *w > MI_MAXDIM || *h > MI_MAXDIM || d[26] != 0 || d[27] != 0 || *il > 1) return 0;
    switch (*ct) {
    case 0: if (*depth != 1 && *depth != 2 && *depth != 4 && *depth != 8 && *depth != 16) return 0; break;
    case 3: if (*depth != 1 && *depth != 2 && *depth != 4 && *depth != 8) return 0; break;
    case 2: case 4: case 6: if (*depth != 8 && *depth != 16) return 0; break;
    default: return 0;
    }
    return 1;
}
static int mi_png(const mu8 *d, int n, unsigned *out, int W, int H) {
    int w, h, depth, ct, il, chan, bitspp, bpp, pos = 8, comp = 0, rawsz, i, plte_n = 0, have_key = 0, key[3] = { 0, 0, 0 };
    unsigned pal[256];
    mu8 *raw, *cbuf;
    if (!mi_png_hdr(d, n, &w, &h, &depth, &ct, &il) || w != W || h != H) return 0;
    chan = ct == 0 ? 1 : ct == 2 ? 3 : ct == 3 ? 1 : ct == 4 ? 2 : 4;
    bitspp = chan * depth; bpp = (bitspp + 7) / 8;
    { long long sz = 0; int pass;   /* raw size = sum of passes (each row has a filter byte) */
      if (!il) sz = (long long)h * (1 + ((long long)w * bitspp + 7) / 8);
      else for (pass = 0; pass < 7; pass++) {
          static const mu8 xs[7] = { 0,4,0,2,0,1,0 }, ys[7] = { 0,0,4,0,2,0,1 }, dx[7] = { 8,8,4,4,2,2,1 }, dy[7] = { 8,8,8,4,4,2,2 };
          int pw = (w - xs[pass] + dx[pass] - 1) / dx[pass], ph = (h - ys[pass] + dy[pass] - 1) / dy[pass];
          if (pw > 0 && ph > 0) sz += (long long)ph * (1 + ((long long)pw * bitspp + 7) / 8);
      }
      if (sz <= 0 || sz + n + 64 > MI_SCRATCH) return 0;
      rawsz = (int)sz; }
    mi_scr = (mu8 *)MI_ALLOC((long long)rawsz + n + 64);
    if (!mi_scr) return 0;
    raw = mi_scr; cbuf = mi_scr + rawsz;          /* compressed IDAT bytes are gathered after the raw area */
    for (i = 0; i < 256; i++) pal[i] = 0xFF000000u;
    while (pos + 12 <= n) {
        int len = mi_be32(d + pos); const mu8 *tp = d + pos + 4, *cd = d + pos + 8;
        if (len < 0 || pos + 12 + len > n) return 0;
        if (tp[0] == 'I' && tp[1] == 'D' && tp[2] == 'A' && tp[3] == 'T') { if ((long long)comp + len > n) return 0; for (i = 0; i < len; i++) cbuf[comp + i] = cd[i]; comp += len; }
        else if (tp[0] == 'P' && tp[1] == 'L' && tp[2] == 'T' && tp[3] == 'E') {
            plte_n = len / 3; if (plte_n > 256) plte_n = 256;
            for (i = 0; i < plte_n; i++) pal[i] = 0xFF000000u | ((unsigned)cd[i * 3] << 16) | ((unsigned)cd[i * 3 + 1] << 8) | cd[i * 3 + 2];
        } else if (tp[0] == 't' && tp[1] == 'R' && tp[2] == 'N' && tp[3] == 'S') {
            if (ct == 3) { for (i = 0; i < len && i < 256; i++) pal[i] = (pal[i] & 0x00FFFFFFu) | ((unsigned)cd[i] << 24); }
            else if (ct == 0 && len >= 2) { have_key = 1; key[0] = (cd[0] << 8) | cd[1]; }
            else if (ct == 2 && len >= 6) { have_key = 1; key[0] = (cd[0] << 8) | cd[1]; key[1] = (cd[2] << 8) | cd[3]; key[2] = (cd[4] << 8) | cd[5]; }
        } else if (tp[0] == 'I' && tp[1] == 'E' && tp[2] == 'N' && tp[3] == 'D') break;
        pos += 12 + len;
    }
    if (!comp || mi_zlib(cbuf, comp, raw, rawsz) != rawsz) return 0;
    if (ct == 3 && !plte_n) return 0;
    {   /* walk the passes, unfilter, expand to ARGB */
        int pass, npass = il ? 7 : 1, off = 0;
        static const mu8 xs[7] = { 0,4,0,2,0,1,0 }, ys[7] = { 0,0,4,0,2,0,1 }, dx[7] = { 8,8,4,4,2,2,1 }, dy[7] = { 8,8,8,4,4,2,2 };
        for (pass = 0; pass < npass; pass++) {
            int pw = il ? (w - xs[pass] + dx[pass] - 1) / dx[pass] : w, ph = il ? (h - ys[pass] + dy[pass] - 1) / dy[pass] : h, stride, y, x;
            if (pw <= 0 || ph <= 0) continue;
            stride = (pw * bitspp + 7) / 8;
            for (y = 0; y < ph; y++) {
                mu8 *row = raw + off + (long long)y * (stride + 1);
                const mu8 *prev = y ? row - (stride + 1) + 1 : 0;
                if (!mi_unfilter(row + 1, prev, stride, bpp, row[0])) return 0;
            }
            for (y = 0; y < ph; y++) {
                const mu8 *r = raw + off + (long long)y * (stride + 1) + 1;
                int oy = il ? ys[pass] + y * dy[pass] : y;
                for (x = 0; x < pw; x++) {
                    int ox = il ? xs[pass] + x * dx[pass] : x; unsigned px;
                    int v, rr, gg, bb, aa = 255;
                    if (ct == 3 || ct == 0) {
                        int bit = x * depth;
                        if (depth == 16) v = (r[x * 2] << 8) | r[x * 2 + 1];
                        else v = (r[bit >> 3] >> (8 - depth - (bit & 7))) & ((1 << depth) - 1);
                        if (ct == 3) px = pal[v];
                        else {
                            int g8 = depth == 16 ? v >> 8 : depth == 8 ? v : depth == 4 ? v * 17 : depth == 2 ? v * 85 : v * 255;
                            px = 0xFF000000u | ((unsigned)g8 << 16) | ((unsigned)g8 << 8) | (unsigned)g8;
                            if (have_key && v == key[0]) px = 0;
                        }
                    } else if (ct == 4) {
                        if (depth == 8) { rr = r[x * 2]; aa = r[x * 2 + 1]; } else { rr = r[x * 4]; aa = r[x * 4 + 2]; }
                        px = ((unsigned)aa << 24) | ((unsigned)rr << 16) | ((unsigned)rr << 8) | (unsigned)rr;
                    } else {
                        int st = depth == 8 ? 1 : 2, k = chan * st;
                        rr = r[x * k]; gg = r[x * k + st]; bb = r[x * k + 2 * st];
                        if (ct == 6) aa = r[x * k + 3 * st];
                        px = ((unsigned)aa << 24) | ((unsigned)rr << 16) | ((unsigned)gg << 8) | (unsigned)bb;
                        if (ct == 2 && have_key) {
                            int r16 = depth == 8 ? r[x * k] : (r[x * k] << 8) | r[x * k + 1], g16 = depth == 8 ? r[x * k + 1] : (r[x * k + 2] << 8) | r[x * k + 3], b16 = depth == 8 ? r[x * k + 2] : (r[x * k + 4] << 8) | r[x * k + 5];
                            if (r16 == key[0] && g16 == key[1] && b16 == key[2]) px = 0;
                        }
                    }
                    out[(long long)oy * w + ox] = px;
                }
            }
            off += ph * (stride + 1);
        }
    }
    return 1;
}

/* ---------------------------------------------------------------- BMP */
static int mi_bmp_hdr(const mu8 *d, int n, int *w, int *h) {
    int hs, bpp, comp;
    if (n < 30 || d[0] != 'B' || d[1] != 'M') return 0;
    hs = mi_le32(d + 14);
    if (hs < 40 || n < 14 + hs) return 0;
    *w = mi_le32(d + 18); *h = mi_le32(d + 22); bpp = mi_le16(d + 28); comp = mi_le32(d + 30);
    if (*h < 0) *h = -*h;
    if (*w <= 0 || *h <= 0 || *w > MI_MAXDIM || *h > MI_MAXDIM) return 0;
    if (comp != 0 && !(comp == 3 && (bpp == 32 || bpp == 16))) return 0;
    return bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32;
}
static int mi_bmp(const mu8 *d, int n, unsigned *out, int W, int H) {
    int w, h, bpp, hs, off, topdown, ncol, stride, x, y, comp;
    unsigned pal[256];
    if (!mi_bmp_hdr(d, n, &w, &h) || w != W || h != H) return 0;
    hs = mi_le32(d + 14); off = mi_le32(d + 10); bpp = mi_le16(d + 28); comp = mi_le32(d + 30);
    topdown = mi_le32(d + 22) < 0;
    ncol = mi_le32(d + 46); if (bpp <= 8 && (ncol <= 0 || ncol > (1 << bpp))) ncol = 1 << bpp;
    if (bpp <= 8) {
        int p0 = 14 + hs, i;
        if (comp == 3) p0 += 12;
        if (p0 + ncol * 4 > n) return 0;
        for (i = 0; i < 256; i++) pal[i] = 0xFF000000u;
        for (i = 0; i < ncol; i++) pal[i] = 0xFF000000u | ((unsigned)d[p0 + i * 4 + 2] << 16) | ((unsigned)d[p0 + i * 4 + 1] << 8) | d[p0 + i * 4];
    }
    stride = (int)(((long long)w * bpp + 31) / 32 * 4);
    if (off < 14 + hs || (long long)off + (long long)stride * h > n) return 0;
    for (y = 0; y < h; y++) {
        const mu8 *r = d + off + (long long)(topdown ? y : h - 1 - y) * stride;
        for (x = 0; x < w; x++) {
            unsigned px;
            if (bpp == 24) px = 0xFF000000u | ((unsigned)r[x * 3 + 2] << 16) | ((unsigned)r[x * 3 + 1] << 8) | r[x * 3];
            else if (bpp == 32) px = 0xFF000000u | ((unsigned)r[x * 4 + 2] << 16) | ((unsigned)r[x * 4 + 1] << 8) | r[x * 4];
            else { int bit = x * bpp; px = pal[(r[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1)]; }
            out[(long long)y * w + x] = px;
        }
    }
    return 1;
}

/* ---------------------------------------------------------------- GIF (v0.14: animation) */
static int mi_gif_hdr(const mu8 *d, int n, int *w, int *h) {
    if (n < 13 || d[0] != 'G' || d[1] != 'I' || d[2] != 'F' || d[3] != '8') return 0;
    *w = mi_le16(d + 6); *h = mi_le16(d + 8);
    return *w > 0 && *h > 0 && *w <= MI_MAXDIM && *h <= MI_MAXDIM;
}
static int memcmp_mi(const mu8 *a, const char *b, int n);
/* number of image frames (a cheap walk over the blocks, nothing is decompressed) */
static int mi_gif_nframes(const mu8 *d, int n) {
    int pos = 13, nf = 0, w, h, sz;
    if (!mi_gif_hdr(d, n, &w, &h)) return 0;
    if (d[10] & 0x80) pos += (2 << (d[10] & 7)) * 3;
    while (pos < n) {
        int b = d[pos++];
        if (b == 0x3B) break;
        if (b == 0x21) { pos++; while (pos < n && (sz = d[pos++]) != 0) pos += sz; continue; }
        if (b != 0x2C || pos + 9 > n) break;
        { int fl = d[pos + 8]; pos += 9; if (fl & 0x80) pos += (2 << (fl & 7)) * 3; pos++; }
        while (pos < n && (sz = d[pos++]) != 0) pos += sz;
        nf++;
    }
    return nf;
}
/* Decodes up to maxf frames into out (maxf canvases of W*H pixels, each frame is the whole composited canvas as it is shown).
 * delay[f] = milliseconds (GIFs with 0/1 centiseconds get 100 ms, like browsers), *plays = number of plays (0 = forever; no loop extension = 1).
 * Returns the number of frames decoded (0 = failure; a damaged later frame ends the animation there). */
static int mi_gif_ex(const mu8 *d, int n, unsigned *out, int W, int H, int maxf, int *delay, int *plays) {
    unsigned gpal[256], lpal[256], *pal, *snap = 0; int w, h, pos = 13, i, trans = -1, disp = 0, dly = 0, f = 0;
    int px0 = 0, py0 = 0, pw0 = 0, ph0 = 0, pdisp = 0;                 /* the previous frame's rectangle and disposal */
    if (!mi_gif_hdr(d, n, &w, &h) || w != W || h != H || maxf < 1) return 0;
    if (plays) *plays = 1;
    for (i = 0; i < 256; i++) gpal[i] = 0xFF000000u;
    if (d[10] & 0x80) {
        int cn = 2 << (d[10] & 7);
        if (pos + cn * 3 > n) return 0;
        for (i = 0; i < cn; i++) gpal[i] = 0xFF000000u | ((unsigned)d[pos + i * 3] << 16) | ((unsigned)d[pos + i * 3 + 1] << 8) | d[pos + i * 3 + 2];
        pos += cn * 3;
    }
    while (pos < n) {
        int b = d[pos++];
        if (b == 0x3B) break;
        if (b == 0x21) {                               /* extension */
            int lab, sz;
            if (pos >= n) break;
            lab = d[pos++];
            if (lab == 0xF9 && pos + 5 < n && d[pos] >= 4) {
                trans = (d[pos + 1] & 1) ? d[pos + 4] : -1; disp = (d[pos + 1] >> 2) & 7; dly = (d[pos + 2] | (d[pos + 3] << 8)) * 10;
            } else if (lab == 0xFF && pos + 16 < n && d[pos] == 11 && !memcmp_mi(d + pos + 1, "NETSCAPE2.0", 11) && d[pos + 12] == 3 && d[pos + 13] == 1 && plays) {
                int lc = d[pos + 14] | (d[pos + 15] << 8);
                *plays = lc == 0 ? 0 : lc + 1;
            }
            while (pos < n && (sz = d[pos++]) != 0) pos += sz;
            continue;
        }
        if (b != 0x2C) break;
        {   /* image descriptor */
            int fx, fy, fw, fh, flags, minc, clear, eoi, nxt, csz, mask, prev, avail, nb, ipass = 0, row = 0, col = 0, done = 0;
            static unsigned short prefix[4096]; static mu8 suffix[4096], stk[4097];
            mu8 blk[256]; int bl = 0, bi = 0, sp, first = 0;
            unsigned *cur;
            if (f >= maxf) break;
            cur = out + (long long)f * W * H;
            if (pos + 9 > n) break;
            fx = mi_le16(d + pos); fy = mi_le16(d + pos + 2); fw = mi_le16(d + pos + 4); fh = mi_le16(d + pos + 6); flags = d[pos + 8]; pos += 9;
            if (fw <= 0 || fh <= 0 || fx + fw > w || fy + fh > h) { if (snap) MI_FREE(snap); return f; }
            if (f == 0) { for (i = 0; i < w * h; i++) cur[i] = 0; }
            else {                                       /* start from the previous canvas, then undo the previous frame as it asked */
                const unsigned *pv = cur - (long long)W * H;
                for (i = 0; i < w * h; i++) cur[i] = pv[i];
                if (pdisp == 2) { int yy, xx; for (yy = py0; yy < py0 + ph0; yy++) for (xx = px0; xx < px0 + pw0; xx++) cur[(long long)yy * w + xx] = 0; }
                else if (pdisp == 3 && snap) for (i = 0; i < w * h; i++) cur[i] = snap[i];
            }
            if (disp == 3 && maxf > 1) {                 /* this frame is to be undone later: remember the canvas before it */
                if (!snap) snap = (unsigned *)MI_ALLOC((long long)w * h * 4);
                if (snap) for (i = 0; i < w * h; i++) snap[i] = cur[i];
            }
            pal = gpal;
            if (flags & 0x80) {
                int cn = 2 << (flags & 7);
                if (pos + cn * 3 > n) { if (snap) MI_FREE(snap); return f; }
                for (i = 0; i < 256; i++) lpal[i] = 0xFF000000u;
                for (i = 0; i < cn; i++) lpal[i] = 0xFF000000u | ((unsigned)d[pos + i * 3] << 16) | ((unsigned)d[pos + i * 3 + 1] << 8) | d[pos + i * 3 + 2];
                pos += cn * 3; pal = lpal;
            }
#define GIFBAD { if (snap) MI_FREE(snap); return f; }
            if (pos >= n) GIFBAD
            minc = d[pos++]; if (minc < 2 || minc > 8) GIFBAD
            clear = 1 << minc; eoi = clear + 1; nxt = clear + 2; csz = minc + 1; mask = (1 << csz) - 1; prev = -1; avail = 0; nb = 0;
            for (i = 0; i < clear; i++) { prefix[i] = 0; suffix[i] = (mu8)i; }
            while (!done) {
                int code;
                while (nb < csz) {
                    if (bi >= bl) { if (pos >= n) GIFBAD bl = d[pos++]; bi = 0; if (!bl) { done = 1; break; } if (pos + bl > n) GIFBAD for (i = 0; i < bl; i++) blk[i] = d[pos + i]; pos += bl; }
                    avail |= blk[bi++] << nb; nb += 8;
                }
                if (done) break;
                code = avail & mask; avail >>= csz; nb -= csz;
                if (code == clear) { nxt = clear + 2; csz = minc + 1; mask = (1 << csz) - 1; prev = -1; continue; }
                if (code == eoi) break;
                if (prev < 0) { first = code; if (code >= clear) GIFBAD prev = code; sp = 0; stk[sp++] = (mu8)code; }
                else {
                    int cu = code; sp = 0;
                    if (code >= nxt) { if (code > nxt) GIFBAD stk[sp++] = (mu8)first; cu = prev; }
                    while (cu >= clear) { if (sp >= 4096) GIFBAD stk[sp++] = suffix[cu]; cu = prefix[cu]; }
                    stk[sp++] = (mu8)cu; first = cu;
                    if (nxt < 4096) { prefix[nxt] = (unsigned short)prev; suffix[nxt] = (mu8)first; nxt++; if (nxt > mask && csz < 12) { csz++; mask = (1 << csz) - 1; } }
                    prev = code;
                }
                while (sp > 0) {
                    int idx = stk[--sp], oy;
                    if (row < fh) {
                        oy = row;
                        if (flags & 0x40) oy = ipass == 0 ? row * 8 : ipass == 1 ? 4 + row * 8 : ipass == 2 ? 2 + row * 4 : 1 + row * 2;
                        if (oy < fh && idx != trans) cur[(long long)(fy + oy) * w + fx + col] = pal[idx];
                    }
                    if (++col >= fw) {
                        col = 0; row++;
                        if (flags & 0x40) {
                            int lim = ipass == 0 ? (fh + 7) / 8 : ipass == 1 ? (fh + 3) / 8 : ipass == 2 ? (fh + 1) / 4 : fh / 2;
                            if (row >= lim && ipass < 3) { ipass++; row = 0; }
                        }
                    }
                }
            }
#undef GIFBAD
            if (delay) delay[f] = dly <= 10 ? 100 : dly;
            f++;
            px0 = fx; py0 = fy; pw0 = fw; ph0 = fh; pdisp = disp;
            trans = -1; disp = 0; dly = 0;               /* a graphic control extension only applies to the next frame */
            if (!done) { int sz; while (pos < n && (sz = d[pos++]) != 0) pos += sz; }      /* an early end-of-information code: skip the rest of the sub-blocks */
        }
    }
    if (snap) MI_FREE(snap);
    return f;
}
static int mi_gif(const mu8 *d, int n, unsigned *out, int W, int H) { return mi_gif_ex(d, n, out, W, H, 1, 0, 0) > 0; }

/* ---------------------------------------------------------------- JPEG (baseline / extended sequential) */
typedef struct { mu8 bits[17]; mu8 val[256]; int mincode[17], maxcode[18], valptr[17]; int ok; } MHuff;
typedef struct { const mu8 *p; int n, i; unsigned buf; int cnt; int eof; } MJBits;
static void mi_hbuild(MHuff *h) {
    int code = 0, k = 0, l;
    for (l = 1; l <= 16; l++) {
        h->valptr[l] = k; h->mincode[l] = code;
        code += h->bits[l]; k += h->bits[l];
        h->maxcode[l] = h->bits[l] ? code - 1 : -1;
        code <<= 1;
    }
    h->maxcode[17] = 0x7FFFFFFF; h->ok = 1;
}
static int mi_jbit(MJBits *b) {
    if (!b->cnt) {
        int c;
        if (b->i >= b->n) { b->eof = 1; return 0; }
        c = b->p[b->i++];
        if (c == 0xFF) {
            int c2 = b->i < b->n ? b->p[b->i] : 0xD9;
            if (c2 == 0) b->i++;
            else { b->i--; b->eof = 1; return 0; }     /* marker: stop feeding bits */
        }
        b->buf = (unsigned)c; b->cnt = 8;
    }
    b->cnt--; return (int)((b->buf >> b->cnt) & 1);
}
static int mi_jdec(MJBits *b, const MHuff *h) {
    int code = 0, l;
    for (l = 1; l <= 16; l++) {
        code = (code << 1) | mi_jbit(b);
        if (b->eof) return -1;
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l] && code >= h->mincode[l]) return h->val[h->valptr[l] + code - h->mincode[l]];
    }
    return -1;
}
static int mi_jrecv(MJBits *b, int s) { int v = 0; while (s--) v = (v << 1) | mi_jbit(b); return v; }
static int mi_jext(int v, int s) { return (s && v < (1 << (s - 1))) ? v - (1 << s) + 1 : v; }
static const mu8 mi_zz[64] = { 0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };
static void mi_idct(const int *in, mu8 *out, int stride) {
    static float c[8][8]; static int init;
    float tmp[64]; int x, y, u, v;
    if (!init) {
        for (x = 0; x < 8; x++) for (u = 0; u < 8; u++) {
            /* cos((2x+1) u pi / 16) via a small table-free recurrence is overkill; use a polynomial-free closed form */
            static const float ct[16] = { 1.0f, 0.98078528f, 0.92387953f, 0.83146961f, 0.70710678f, 0.55557023f, 0.38268343f, 0.19509032f, 0.0f, -0.19509032f, -0.38268343f, -0.55557023f, -0.70710678f, -0.83146961f, -0.92387953f, -0.98078528f };
            int k = ((2 * x + 1) * u) % 32, sgn = 1; float cv;
            if (k >= 16) { k = 32 - k; }
            /* cos(k*pi/16) for k in 0..16 */
            if (k > 8) { k = 16 - k; sgn = -1; }
            cv = ct[k] * (float)sgn;
            c[x][u] = (u == 0 ? 0.35355339f : 0.5f) * cv;
        }
        init = 1;
    }
    for (y = 0; y < 8; y++) for (x = 0; x < 8; x++) { float s = 0; for (u = 0; u < 8; u++) s += c[x][u] * (float)in[y * 8 + u]; tmp[y * 8 + x] = s; }
    for (x = 0; x < 8; x++) for (y = 0; y < 8; y++) {
        float s = 0; int iv;
        for (v = 0; v < 8; v++) s += c[y][v] * tmp[v * 8 + x];
        iv = (int)(s + 128.5f); if (s + 128.5f < 0) iv = 0;
        out[y * stride + x] = (mu8)(iv < 0 ? 0 : iv > 255 ? 255 : iv);
    }
}
typedef struct { int id, h, v, tq, td, ta, pred, pw, ph, bw, bh; mu8 *pl; short *co; } MJComp;   /* bw, bh: blocks of a non-interleaved scan; co: coefficients (progressive) */
static MHuff mj_hdc[4], mj_hac[4];
static int mj_qt[4][64];
static int mi_jpg_hdr(const mu8 *d, int n, int *w, int *h, int *prog) {
    int i = 2;
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8) return 0;
    *prog = 0;
    while (i + 4 <= n) {
        int m, len;
        if (d[i] != 0xFF) { i++; continue; }
        m = d[i + 1];
        if (m == 0xFF) { i++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { i += 2; continue; }
        len = (d[i + 2] << 8) | d[i + 3];
        if (m >= 0xC0 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            if (i + 9 > n) return 0;
            *h = (d[i + 5] << 8) | d[i + 6]; *w = (d[i + 7] << 8) | d[i + 8];
            *prog = (m == 0xC2) ? 1 : (m == 0xC0 || m == 0xC1) ? 0 : 2;
            return *w > 0 && *h > 0 && *w <= MI_MAXDIM && *h <= MI_MAXDIM;
        }
        i += 2 + len;
    }
    return 0;
}
static void mi_jpg_emit(MJComp *cp, int nc, int hmax, int vmax, int w, int h, int adobe, unsigned *out) {
    int k;
    {   /* upsample (nearest) + colour convert */
        int x, y;
        for (y = 0; y < h; y++) for (x = 0; x < w; x++) {
            int comp[3];
            for (k = 0; k < nc; k++) {
                if (cp[k].h == hmax && cp[k].v == vmax) comp[k] = cp[k].pl[(long long)y * cp[k].pw + x];
                else {   /* chroma is subsampled: bilinear ("fancy") upsampling, like libjpeg */
                    float fx = ((float)x + 0.5f) * (float)cp[k].h / (float)hmax - 0.5f, fy = ((float)y + 0.5f) * (float)cp[k].v / (float)vmax - 0.5f, wx, wy;
                    int x0 = (int)fx, y0 = (int)fy, x1, y1, cw = (w * cp[k].h + hmax - 1) / hmax, ch = (h * cp[k].v + vmax - 1) / vmax;
                    if (fx < 0) { x0 = 0; fx = 0; }
                    if (fy < 0) { y0 = 0; fy = 0; }
                    wx = fx - (float)x0; wy = fy - (float)y0; x1 = x0 + 1; y1 = y0 + 1;
                    if (x0 >= cw) x0 = cw - 1;
                    if (x1 >= cw) x1 = cw - 1;
                    if (y0 >= ch) y0 = ch - 1;
                    if (y1 >= ch) y1 = ch - 1;
                    comp[k] = (int)((1 - wy) * ((1 - wx) * (float)cp[k].pl[(long long)y0 * cp[k].pw + x0] + wx * (float)cp[k].pl[(long long)y0 * cp[k].pw + x1]) +
                                    wy * ((1 - wx) * (float)cp[k].pl[(long long)y1 * cp[k].pw + x0] + wx * (float)cp[k].pl[(long long)y1 * cp[k].pw + x1]) + 0.5f);
                }
            }
            if (nc == 1) out[(long long)y * w + x] = 0xFF000000u | ((unsigned)comp[0] << 16) | ((unsigned)comp[0] << 8) | (unsigned)comp[0];
            else {
                float Y = (float)comp[0], cb = (float)comp[1] - 128.0f, cr = (float)comp[2] - 128.0f;
                int r, g, bl;
                if (adobe == 0) { r = comp[0]; g = comp[1]; bl = comp[2]; }     /* Adobe transform 0: plain RGB */
                else { r = (int)(Y + 1.402f * cr + 0.5f); g = (int)(Y - 0.344136f * cb - 0.714136f * cr + 0.5f); bl = (int)(Y + 1.772f * cb + 0.5f); }
                r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; bl = bl < 0 ? 0 : bl > 255 ? 255 : bl;
                out[(long long)y * w + x] = 0xFF000000u | ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)bl;
            }
        }
    }
}

/* Progressive JPEG (v0.14): coefficients of all blocks are kept (short, natural order) while the scans arrive (spectral selection + successive
 * approximation, as in libjpeg's jdphuff.c); dequantisation and the IDCT run once at the end. Memory: 3 bytes per component sample (MI_SCRATCH). */
/* one block of one scan: 0 ok, 1 data ended (marker or end of file: keep what we have), -1 corrupt */
static int mi_jblk(MJBits *b, MJComp *c, short *blk, int ss, int se, int ah, int al, int *eobrun) {
    int k, rs, s, r;
    if (ss == 0) {
        if (!ah) {
            int t = mi_jdec(b, &mj_hdc[c->td]);
            if (t < 0) return b->eof ? 1 : -1;
            if (t > 11) return -1;
            c->pred += mi_jext(mi_jrecv(b, t), t);
            blk[0] = (short)((long long)c->pred * (1 << al));
        } else if (mi_jbit(b)) blk[0] = (short)(blk[0] | (1 << al));
        return b->eof ? 1 : 0;
    }
    if (!ah) {                                            /* AC, first pass */
        if (*eobrun > 0) { (*eobrun)--; return 0; }
        for (k = ss; k <= se; k++) {
            rs = mi_jdec(b, &mj_hac[c->ta]);
            if (rs < 0) return b->eof ? 1 : -1;
            s = rs & 15; r = rs >> 4;
            if (s) { k += r; if (k > se) return -1; blk[mi_zz[k]] = (short)(mi_jext(mi_jrecv(b, s), s) * (1 << al)); }
            else if (r == 15) k += 15;
            else { *eobrun = (1 << r) - 1; if (r) *eobrun += mi_jrecv(b, r); break; }
        }
    } else {                                              /* AC, refinement pass */
        int p1 = 1 << al, m1 = -(1 << al);
        k = ss;
        if (*eobrun == 0) {
            for (; k <= se; k++) {
                rs = mi_jdec(b, &mj_hac[c->ta]);
                if (rs < 0) return b->eof ? 1 : -1;
                s = rs & 15; r = rs >> 4;
                if (s) { if (s != 1) return -1; s = mi_jbit(b) ? p1 : m1; }
                else if (r != 15) { *eobrun = 1 << r; if (r) *eobrun += mi_jrecv(b, r); break; }
                do {
                    short *q = &blk[mi_zz[k]];
                    if (*q) { if (mi_jbit(b) && !(*q & p1)) *q = (short)(*q >= 0 ? *q + p1 : *q + m1); }
                    else if (--r < 0) break;
                    k++;
                } while (k <= se);
                if (s && k <= se) blk[mi_zz[k]] = (short)s;
            }
        }
        if (*eobrun > 0) {
            for (; k <= se; k++) { short *q = &blk[mi_zz[k]]; if (*q && mi_jbit(b) && !(*q & p1)) *q = (short)(*q >= 0 ? *q + p1 : *q + m1); }
            (*eobrun)--;
        }
    }
    return b->eof ? 1 : 0;
}
/* a whole scan over the components sc[0..ns-1]; returns like mi_jblk */
static int mi_jprog_scan(MJBits *b, MJComp *cp, int ns, const int *sc, int ss, int se, int ah, int al, int ri, int mcux, int mcuy) {
    int eobrun = 0, rst = 0, m, k, r, row, col, bxn, byn;
    long long total;
    for (k = 0; k < ns; k++) cp[sc[k]].pred = 0;
    if (ns == 1) { bxn = cp[sc[0]].bw; byn = cp[sc[0]].bh; } else { bxn = mcux; byn = mcuy; }
    total = (long long)bxn * byn;
    for (m = 0; m < total; m++) {
        if (ri && rst == ri) {                            /* restart: realign, skip the RSTn marker */
            int n = b->n;
            b->cnt = 0; b->eof = 0;
            while (b->i + 1 < n && !(b->p[b->i] == 0xFF && b->p[b->i + 1] >= 0xD0 && b->p[b->i + 1] <= 0xD7)) b->i++;
            if (b->i + 1 >= n) return 1;
            b->i += 2; rst = 0; eobrun = 0;
            for (k = 0; k < ns; k++) cp[sc[k]].pred = 0;
        }
        if (ns == 1) {
            MJComp *c = &cp[sc[0]];
            r = mi_jblk(b, c, c->co + ((long long)(m / bxn) * (c->pw >> 3) + m % bxn) * 64, ss, se, ah, al, &eobrun);
            if (r) return r;
        } else {
            int mx = m % mcux, my = m / mcux;
            for (k = 0; k < ns; k++) {
                MJComp *c = &cp[sc[k]];
                for (row = 0; row < c->v; row++) for (col = 0; col < c->h; col++) {
                    r = mi_jblk(b, c, c->co + ((long long)(my * c->v + row) * (c->pw >> 3) + mx * c->h + col) * 64, ss, se, ah, al, &eobrun);
                    if (r) return r;
                }
            }
        }
        rst++;
    }
    return 0;
}
/* dequantise + IDCT every block into the component planes */
static void mi_jprog_idct(MJComp *cp, int nc) {
    int k, bx, by, z;
    for (k = 0; k < nc; k++) {
        int nbx = cp[k].pw >> 3, nby = cp[k].ph >> 3;
        for (by = 0; by < nby; by++) for (bx = 0; bx < nbx; bx++) {
            const short *src = cp[k].co + ((long long)by * nbx + bx) * 64;
            int blk[64];
            for (z = 0; z < 64; z++) blk[z] = src[z] * mj_qt[cp[k].tq][z];
            mi_idct(blk, cp[k].pl + (long long)by * 8 * cp[k].pw + (long long)bx * 8, cp[k].pw);
        }
    }
}
static int mi_jpg(const mu8 *d, int n, unsigned *out, int W, int H) {
    MJComp cp[4]; int nc = 0, i = 2, w = 0, h = 0, prog, ri = 0, hmax = 1, vmax = 1, adobe = -1, mcux = 1, mcuy = 1, mx, my, c, k, pm = 0, sof = 0, scans = 0;
    long long used = 0;
    if (!mi_jpg_hdr(d, n, &w, &h, &prog) || w != W || h != H || prog == 2) return 0;
    for (k = 0; k < 4; k++) { mj_hdc[k].ok = mj_hac[k].ok = 0; for (c = 0; c < 64; c++) mj_qt[k][c] = 1; }
    for (;;) {
        int m, len;
        while (i < n && d[i] != 0xFF) i++;
        while (i < n && d[i] == 0xFF) i++;
        if (i >= n) { if (pm && scans) goto prog_done; return 0; }      /* progressive: a cut-off file still shows what arrived */
        m = d[i++];
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;
        if (m == 0xD9) { if (pm && scans) goto prog_done; return 0; }
        if (i + 2 > n) return 0;
        len = (d[i] << 8) | d[i + 1];
        if (len < 2 || i + len > n) return 0;
        if (m == 0xDB) {
            int p = i + 2;
            while (p < i + len) {
                int pq = d[p] >> 4, tq = d[p] & 15;
                if (tq > 3) return 0;
                p++;
                for (k = 0; k < 64; k++) {
                    if (pq) { if (p + 2 > i + len) return 0; mj_qt[tq][mi_zz[k]] = (d[p] << 8) | d[p + 1]; p += 2; }
                    else { if (p + 1 > i + len) return 0; mj_qt[tq][mi_zz[k]] = d[p]; p++; }
                }
            }
        } else if (m == 0xC4) {
            int p = i + 2;
            while (p + 17 <= i + len) {
                int tc = d[p] >> 4, th = d[p] & 15, total = 0; MHuff *hf;
                if (th > 3 || tc > 1) return 0;
                hf = tc ? &mj_hac[th] : &mj_hdc[th];
                for (k = 1; k <= 16; k++) { hf->bits[k] = d[p + k]; total += d[p + k]; }
                p += 17;
                if (total > 256 || p + total > i + len) return 0;
                for (k = 0; k < total; k++) hf->val[k] = d[p + k];
                p += total; mi_hbuild(hf);
            }
        } else if (m == 0xDD) { if (len < 4) return 0; ri = (d[i + 2] << 8) | d[i + 3]; }
        else if (m == 0xEE && len >= 14 && d[i + 2] == 'A' && d[i + 3] == 'd' && d[i + 4] == 'o') adobe = d[i + 13];
        else if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            int p = i + 2;
            if (sof || len < 8) return 0;
            sof = 1; pm = m == 0xC2;
            if (d[p] != 8) return 0;
            nc = d[p + 5]; p += 6;
            if ((nc != 1 && nc != 3) || len < 8 + nc * 3) return 0;
            for (k = 0; k < nc; k++) {
                cp[k].id = d[p]; cp[k].h = d[p + 1] >> 4; cp[k].v = d[p + 1] & 15; cp[k].tq = d[p + 2] & 3; p += 3;
                if (cp[k].h < 1 || cp[k].h > 4 || cp[k].v < 1 || cp[k].v > 4) return 0;
                if (cp[k].h > hmax) hmax = cp[k].h;
                if (cp[k].v > vmax) vmax = cp[k].v;
            }
            if (pm) {                                       /* progressive: coefficient buffer + planes, allocated once */
                long long cs = 0, ps = 0;
                mcux = (w + 8 * hmax - 1) / (8 * hmax); mcuy = (h + 8 * vmax - 1) / (8 * vmax);
                for (k = 0; k < nc; k++) {
                    int cw = (w * cp[k].h + hmax - 1) / hmax, ch = (h * cp[k].v + vmax - 1) / vmax;
                    cp[k].pw = mcux * cp[k].h * 8; cp[k].ph = mcuy * cp[k].v * 8; cp[k].pred = 0;
                    cp[k].bw = (cw + 7) / 8; cp[k].bh = (ch + 7) / 8;
                    cs += (long long)cp[k].pw * cp[k].ph * 2; ps += (long long)cp[k].pw * cp[k].ph;
                }
                if (cs + ps > MI_SCRATCH) return 0;
                mi_scr = (mu8 *)MI_ALLOC(cs + ps);
                if (!mi_scr) return 0;
                for (k = 0, used = 0; k < nc; k++) { long long cn = (long long)cp[k].pw * cp[k].ph; cp[k].co = (short *)(mi_scr + used * 2); cp[k].pl = mi_scr + cs + used; used += cn; }
                for (used = 0; used < cs; used++) mi_scr[used] = 0;      /* the coefficients start at zero */
            }
        } else if (m == 0xDA && pm) {
            int ns = d[i + 2], p = i + 3, sc[4], ss, se, ah, al, r;
            MJBits b;
            if (!nc || ns < 1 || ns > nc || len < 6 + 2 * ns) return 0;
            for (k = 0; k < ns; k++) {
                for (c = 0; c < nc; c++) if (cp[c].id == d[p]) break;
                if (c == nc) return 0;
                for (r = 0; r < k; r++) if (sc[r] == c) return 0;
                sc[k] = c; cp[c].td = d[p + 1] >> 4; cp[c].ta = d[p + 1] & 15; p += 2;
                if (cp[c].td > 3 || cp[c].ta > 3) return 0;
            }
            ss = d[p]; se = d[p + 1]; ah = d[p + 2] >> 4; al = d[p + 2] & 15;
            if (ss > se || se > 63 || ah > 13 || al > 13 || (ss == 0 && se != 0) || (ss > 0 && ns != 1)) return 0;
            if (ss == 0 && !ah && !mj_hdc[cp[sc[0]].td].ok) return 0;
            if (ss == 0 && !ah) for (k = 1; k < ns; k++) if (!mj_hdc[cp[sc[k]].td].ok) return 0;
            if (ss > 0 && !mj_hac[cp[sc[0]].ta].ok) return 0;
            b.p = d; b.n = n; b.i = i + len; b.cnt = 0; b.eof = 0;
            r = mi_jprog_scan(&b, cp, ns, sc, ss, se, ah, al, ri, mcux, mcuy);
            if (r < 0) return 0;
            scans++;
            i = b.i;                                        /* on to the next real marker (not a stuffed FF00, not RSTn) */
            while (i + 1 < n && !(d[i] == 0xFF && d[i + 1] != 0 && d[i + 1] != 0xFF && !(d[i + 1] >= 0xD0 && d[i + 1] <= 0xD7))) i++;
            continue;
        } else if (m == 0xDA) {
            int ns = d[i + 2], p = i + 3; MJBits b; int rst = 0, row, col;
            if (!nc || ns != nc) return 0;                 /* single interleaved scan only */
            for (k = 0; k < ns; k++) {
                for (c = 0; c < nc; c++) if (cp[c].id == d[p]) break;
                if (c == nc) return 0;
                cp[c].td = d[p + 1] >> 4; cp[c].ta = d[p + 1] & 15; p += 2;
                if (cp[c].td > 3 || cp[c].ta > 3 || !mj_hdc[cp[c].td].ok || !mj_hac[cp[c].ta].ok) return 0;
            }
            mcux = (w + 8 * hmax - 1) / (8 * hmax); mcuy = (h + 8 * vmax - 1) / (8 * vmax);
            for (k = 0; k < nc; k++) {
                cp[k].pw = mcux * cp[k].h * 8; cp[k].ph = mcuy * cp[k].v * 8; cp[k].pred = 0;
                if (used + (long long)cp[k].pw * cp[k].ph > MI_SCRATCH) return 0;
                used += (long long)cp[k].pw * cp[k].ph;
            }
            mi_scr = (mu8 *)MI_ALLOC(used);
            if (!mi_scr) return 0;
            for (used = 0, k = 0; k < nc; k++) { cp[k].pl = mi_scr + used; used += (long long)cp[k].pw * cp[k].ph; }
            b.p = d; b.n = n; b.i = i + len; b.cnt = 0; b.eof = 0;
            for (my = 0; my < mcuy; my++) for (mx = 0; mx < mcux; mx++) {
                if (ri && rst == ri) {                      /* restart: realign, skip the RSTn marker */
                    b.cnt = 0; b.eof = 0;
                    while (b.i + 1 < n && !(d[b.i] == 0xFF && d[b.i + 1] >= 0xD0 && d[b.i + 1] <= 0xD7)) b.i++;
                    b.i += 2; rst = 0;
                    for (k = 0; k < nc; k++) cp[k].pred = 0;
                }
                for (k = 0; k < nc; k++) for (row = 0; row < cp[k].v; row++) for (col = 0; col < cp[k].h; col++) {
                    int blk[64], t, s, z, v;
                    for (z = 0; z < 64; z++) blk[z] = 0;
                    t = mi_jdec(&b, &mj_hdc[cp[k].td]);
                    if (t < 0 || t > 11) return 0;
                    cp[k].pred += mi_jext(mi_jrecv(&b, t), t);
                    blk[0] = cp[k].pred * mj_qt[cp[k].tq][0];
                    for (z = 1; z < 64;) {
                        int rs = mi_jdec(&b, &mj_hac[cp[k].ta]);
                        if (rs < 0) return 0;
                        s = rs & 15; v = rs >> 4;
                        if (!s) { if (v == 15) { z += 16; continue; } break; }
                        z += v; if (z > 63) return 0;
                        blk[mi_zz[z]] = mi_jext(mi_jrecv(&b, s), s) * mj_qt[cp[k].tq][mi_zz[z]];
                        z++;
                    }
                    if (b.eof && b.i >= n) return 0;
                    mi_idct(blk, cp[k].pl + (long long)(my * cp[k].v + row) * 8 * cp[k].pw + (long long)(mx * cp[k].h + col) * 8, cp[k].pw);
                }
                rst++;
            }
            mi_jpg_emit(cp, nc, hmax, vmax, w, h, adobe, out);
            return 1;
        }
        i += len;
    }
prog_done:
    mi_jprog_idct(cp, nc);
    mi_jpg_emit(cp, nc, hmax, vmax, w, h, adobe, out);
    return 1;
}

/* ---------------------------------------------------------------- front end */
/* 1 PNG, 2 JPEG, 3 GIF, 4 BMP; 0 = unknown/unsupported. Fills *w,*h. */
static int memcmp_mi(const mu8 *a, const char *b, int n) { int i; for (i = 0; i < n; i++) if (a[i] != (mu8)b[i]) return 1; return 0; }
/* ---------------------------------------------------------------- WebP (v0.13): lossless VP8L, RIFF container, alpha, first frame of animations */
typedef struct { const mu8 *d; int n, pos, bits, eos; unsigned long long v; } MWb;      /* LSB-first bit reader */
static void mw_fill(MWb *b) { while (b->bits <= 56) { if (b->pos < b->n) b->v |= (unsigned long long)b->d[b->pos++] << b->bits; else if (b->bits == 0 && b->pos >= b->n) { b->eos = 1; } b->bits += 8; if (b->pos >= b->n && b->bits > 56) break; } }
static unsigned mw_get(MWb *b, int k) {
    unsigned r;
    if (k == 0) return 0;
    if (b->bits < k) mw_fill(b);
    r = (unsigned)(b->v & ((1ULL << k) - 1));
    b->v >>= k; b->bits -= k;
    if (b->bits < 0) { b->eos = 1; b->bits = 0; }
    return r;
}
typedef struct { unsigned short *sym; unsigned short cnt[16], look[256]; int n, single, ok; } MHuf;
/* canonical Huffman code from code lengths; codes are read MSB-first of the code, packed LSB-first like deflate */
static int mw_huf(MHuf *h, const mu8 *len, int n, unsigned short *symbuf) {
    int i, l, nz = 0, last = 0, left = 1;
    unsigned short offs[16];
    unsigned code = 0;
    h->sym = symbuf; h->n = n; h->single = 0; h->ok = 0;
    for (l = 0; l < 16; l++) h->cnt[l] = 0;
    for (i = 0; i < n; i++) if (len[i]) { h->cnt[len[i]]++; nz++; last = i; }
    for (i = 0; i < 256; i++) h->look[i] = 0;
    if (nz == 0) return 0;
    if (nz == 1) { h->single = 1; h->sym[0] = (unsigned short)last; h->ok = 1; return 1; }   /* a single symbol takes 0 bits */
    for (l = 1; l < 16; l++) { left <<= 1; left -= h->cnt[l]; if (left < 0) return 0; }
    if (left != 0) return 0;                                                                   /* must be complete */
    offs[1] = 0;
    for (l = 1; l < 15; l++) offs[l + 1] = (unsigned short)(offs[l] + h->cnt[l]);
    for (i = 0; i < n; i++) if (len[i]) h->sym[offs[len[i]]++] = (unsigned short)i;
    code = 0;
    {   /* 8-bit lookup for codes up to 8 bits long */
        unsigned c[16]; int base[16], k;
        code = 0; k = 0;
        for (l = 1; l < 16; l++) { c[l] = code; base[l] = k; code = (code + h->cnt[l]) << 1; k += h->cnt[l]; }
        for (l = 1; l <= 8; l++) {
            int j;
            for (j = 0; j < h->cnt[l]; j++) {
                unsigned cd = c[l] + (unsigned)j, r = 0, t;
                int q;
                for (q = 0; q < l; q++) r |= ((cd >> q) & 1u) << (l - 1 - q);
                for (t = r; t < 256; t += 1u << l) h->look[t] = (unsigned short)((h->sym[base[l] + j] << 4) | l);
            }
        }
    }
    h->ok = 1;
    return 1;
}
static int mw_sym(MWb *b, const MHuf *h) {
    int l, first = 0, index = 0, code = 0;
    unsigned e;
    if (h->single) return h->sym[0];
    if (b->bits < 15) mw_fill(b);
    e = h->look[b->v & 255];
    if (e) { l = e & 15; b->v >>= l; b->bits -= l; return e >> 4; }
    for (l = 1; l < 16; l++) {
        code |= (int)(b->v & 1); b->v >>= 1; b->bits--;
        if (code - h->cnt[l] < first) return h->sym[index + (code - first)];
        index += h->cnt[l]; first += h->cnt[l]; first <<= 1; code <<= 1;
    }
    b->eos = 1;
    return 0;
}
static const mu8 mw_clo[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
static const signed char mw_dm[120][2] = {
    {0,1},{1,0},{1,1},{-1,1},{0,2},{2,0},{1,2},{-1,2},{2,1},{-2,1},{2,2},{-2,2},{0,3},{3,0},{1,3},{-1,3},{3,1},{-3,1},{2,3},{-2,3},
    {3,2},{-3,2},{0,4},{4,0},{1,4},{-1,4},{4,1},{-4,1},{3,3},{-3,3},{2,4},{-2,4},{4,2},{-4,2},{0,5},{3,4},{-3,4},{4,3},{-4,3},{5,0},
    {1,5},{-1,5},{5,1},{-5,1},{2,5},{-2,5},{5,2},{-5,2},{4,4},{-4,4},{3,5},{-3,5},{5,3},{-5,3},{0,6},{6,0},{1,6},{-1,6},{6,1},{-6,1},
    {2,6},{-2,6},{6,2},{-6,2},{4,5},{-4,5},{5,4},{-5,4},{3,6},{-3,6},{6,3},{-6,3},{0,7},{7,0},{1,7},{-1,7},{5,5},{-5,5},{7,1},{-7,1},
    {4,6},{-4,6},{6,4},{-6,4},{2,7},{-2,7},{7,2},{-7,2},{3,7},{-3,7},{7,3},{-7,3},{5,6},{-5,6},{6,5},{-6,5},{8,0},{4,7},{-4,7},{7,4},
    {-7,4},{8,1},{8,2},{6,6},{-6,6},{8,3},{5,7},{-5,7},{7,5},{-7,5},{8,4},{6,7},{-6,7},{7,6},{-7,6},{8,5},{7,7},{-7,7},{8,6},{8,7} };

/* read one prefix code (simple or normal); alphabet size n; symbuf must hold n entries */
static int mw_readcode(MWb *b, MHuf *h, int n, unsigned short *symbuf, mu8 *len) {
    int i;
    for (i = 0; i < n; i++) len[i] = 0;
    if (mw_get(b, 1)) {                               /* simple code: 1 or 2 symbols of length 1 */
        int ns = (int)mw_get(b, 1) + 1, first8 = (int)mw_get(b, 1);
        int s0 = (int)mw_get(b, first8 ? 8 : 1);
        if (s0 >= n) return 0;
        len[s0] = 1;
        if (ns == 2) { int s1 = (int)mw_get(b, 8); if (s1 >= n) return 0; len[s1] = 1; }
        if (ns == 1) { h->sym = symbuf; h->n = n; h->single = 1; h->sym[0] = (unsigned short)s0; h->ok = 1; for (i = 0; i < 16; i++) h->cnt[i] = 0; for (i = 0; i < 256; i++) h->look[i] = 0; return 1; }
        return mw_huf(h, len, n, symbuf);
    } else {
        mu8 cl[19];
        unsigned short cs[19];
        MHuf ch;
        int ncl = (int)mw_get(b, 4) + 4, maxsym, sym = 0, prev = 8;
        for (i = 0; i < 19; i++) cl[i] = 0;
        if (ncl > 19) return 0;
        for (i = 0; i < ncl; i++) cl[mw_clo[i]] = (mu8)mw_get(b, 3);
        if (!mw_huf(&ch, cl, 19, cs)) return 0;
        if (mw_get(b, 1)) { int nb = 2 + 2 * (int)mw_get(b, 3); maxsym = 2 + (int)mw_get(b, nb); }
        else maxsym = n;
        if (maxsym > n) return 0;
        while (sym < n) {
            int c;
            if (maxsym-- == 0) break;
            c = mw_sym(b, &ch);
            if (b->eos) return 0;
            if (c < 16) { len[sym++] = (mu8)c; if (c) prev = c; }
            else {
                int rep, val = 0;
                if (c == 16) { rep = 3 + (int)mw_get(b, 2); val = prev; }
                else if (c == 17) rep = 3 + (int)mw_get(b, 3);
                else rep = 11 + (int)mw_get(b, 7);
                if (sym + rep > n) return 0;
                while (rep--) len[sym++] = (mu8)val;
            }
        }
        return mw_huf(h, len, n, symbuf);
    }
}
typedef struct { MHuf h[5]; } MGrp;
static int mw_prefix(int sym, MWb *b) {                 /* length / distance prefix coding */
    int eb, off;
    if (sym < 4) return sym + 1;
    eb = (sym - 2) >> 1; off = (2 + (sym & 1)) << eb;
    return off + (int)mw_get(b, eb) + 1;
}
static unsigned mw_hash(unsigned c, int bits) { return (c * 0x1e35a7bdu) >> (32 - bits); }
/* an entropy-coded image of xs*ys pixels into out; level0: the main image (meta prefix codes allowed) */
static int mw_image(MWb *b, int xs, int ys, int level0, unsigned *out) {
    int cbits = 0, mbits = 0, ngrp = 1, i, g, x = 0, y = 0, mxs = 0, tot = xs * ys, pos = 0, ok = 0;
    unsigned *meta = 0, *cache = 0;
    MGrp *grp = 0;
    unsigned short *symmem = 0;
    mu8 *lenbuf = 0;
    int gsz[5], cache_n;
    if (mw_get(b, 1)) { cbits = (int)mw_get(b, 4); if (cbits < 1 || cbits > 11) return 0; }
    if (level0 && mw_get(b, 1)) {
        int mys, mx, my, maxg = 0;
        mbits = (int)mw_get(b, 3) + 2;
        mxs = (xs + (1 << mbits) - 1) >> mbits; mys = (ys + (1 << mbits) - 1) >> mbits;
        meta = (unsigned *)MI_ALLOC((long long)mxs * mys * 4);
        if (!meta) return 0;
        if (!mw_image(b, mxs, mys, 0, meta)) { MI_FREE(meta); return 0; }
        for (my = 0; my < mys; my++) for (mx = 0; mx < mxs; mx++) { unsigned gi = (meta[my * mxs + mx] >> 8) & 0xffff; if ((int)gi > maxg) maxg = (int)gi; }
        ngrp = maxg + 1;
        if (ngrp > 1024) { MI_FREE(meta); return 0; }
    }
    cache_n = cbits ? 1 << cbits : 0;
    gsz[0] = 256 + 24 + cache_n; gsz[1] = gsz[2] = gsz[3] = 256; gsz[4] = 40;
    grp = (MGrp *)MI_ALLOC((long long)ngrp * sizeof(MGrp));
    symmem = (unsigned short *)MI_ALLOC((long long)ngrp * (gsz[0] + 256 * 3 + 40) * 2);
    lenbuf = (mu8 *)MI_ALLOC(gsz[0]);
    if (cbits) cache = (unsigned *)MI_ALLOC((long long)cache_n * 4);
    if (!grp || !symmem || !lenbuf || (cbits && !cache)) goto done;
    {
        unsigned short *sp = symmem;
        for (g = 0; g < ngrp; g++) for (i = 0; i < 5; i++) {
            if (!mw_readcode(b, &grp[g].h[i], gsz[i], sp, lenbuf) || b->eos) goto done;
            sp += gsz[i];
        }
    }
    {
        MGrp *cur = mbits ? &grp[(meta[0] >> 8) & 0xffff] : &grp[0];
        while (pos < tot) {
            int s;
            s = mw_sym(b, &cur->h[0]);
            if (b->eos) goto done;
            if (s < 256) {
                unsigned r = (unsigned)mw_sym(b, &cur->h[1]), bl = (unsigned)mw_sym(b, &cur->h[2]), a = (unsigned)mw_sym(b, &cur->h[3]);
                unsigned px = (a << 24) | (r << 16) | ((unsigned)s << 8) | bl;
                out[pos++] = px;
                if (cbits) cache[mw_hash(px, cbits)] = px;
                if (++x == xs) { x = 0; y++; }
            } else if (s < 280) {
                int len = mw_prefix(s - 256, b), ds = mw_sym(b, &cur->h[4]), dc, dist, k;
                dc = mw_prefix(ds, b);
                if (dc > 120) dist = dc - 120;
                else { dist = mw_dm[dc - 1][0] + mw_dm[dc - 1][1] * xs; if (dist < 1) dist = 1; }
                if (b->eos || dist > pos || pos + len > tot) goto done;
                for (k = 0; k < len; k++) {
                    unsigned px = out[pos - dist];
                    out[pos++] = px;
                    if (cbits) cache[mw_hash(px, cbits)] = px;
                    if (++x == xs) { x = 0; y++; }
                    if (mbits && k + 1 < len && ((x & ((1 << mbits) - 1)) == 0)) { /* group may change in the middle of a copy: only matters for the next symbol */ }
                }
            } else {
                int ci = s - 280;
                unsigned px;
                if (!cbits || ci >= cache_n) goto done;
                px = cache[ci];
                out[pos++] = px;
                cache[mw_hash(px, cbits)] = px;
                if (++x == xs) { x = 0; y++; }
            }
            if (mbits && x < xs && y < ys) cur = &grp[(meta[(y >> mbits) * mxs + (x >> mbits)] >> 8) & 0xffff];
        }
        ok = 1;
    }
done:
    MI_FREE(grp); MI_FREE(symmem); MI_FREE(lenbuf); MI_FREE(cache); MI_FREE(meta);
    return ok;
}
static int mw_clip(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }
static unsigned mw_avg2(unsigned a, unsigned b) { return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b); }
static unsigned mw_pred(int mode, unsigned L, unsigned T, unsigned TR, unsigned TL) {
    switch (mode) {
    case 0: return 0xff000000u;
    case 1: return L;
    case 2: return T;
    case 3: return TR;
    case 4: return TL;
    case 5: return mw_avg2(mw_avg2(L, TR), T);
    case 6: return mw_avg2(L, TL);
    case 7: return mw_avg2(L, T);
    case 8: return mw_avg2(TL, T);
    case 9: return mw_avg2(T, TR);
    case 10: return mw_avg2(mw_avg2(L, TL), mw_avg2(T, TR));
    case 11: {
        int pl = 0, pt = 0, c;
        for (c = 0; c < 32; c += 8) {
            int l = (int)(L >> c & 255), t = (int)(T >> c & 255), tl = (int)(TL >> c & 255), p = l + t - tl;
            pl += p > l ? p - l : l - p; pt += p > t ? p - t : t - p;
        }
        return pl < pt ? L : T; }
    case 12: {
        unsigned r = 0; int c;
        for (c = 0; c < 32; c += 8) r |= (unsigned)mw_clip((int)(L >> c & 255) + (int)(T >> c & 255) - (int)(TL >> c & 255)) << c;
        return r; }
    case 13: {
        unsigned a = mw_avg2(L, T), r = 0; int c;
        for (c = 0; c < 32; c += 8) { int av = (int)(a >> c & 255), tl = (int)(TL >> c & 255); r |= (unsigned)mw_clip(av + (av - tl) / 2) << c; }
        return r; }
    }
    return 0xff000000u;
}
static unsigned mw_addpx(unsigned a, unsigned b) { return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) | (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu); }
/* VP8L image stream: 5-byte header already checked; decodes W*H into out (0xAARRGGBB) */
static int mw_vp8l_x(const mu8 *d, int n, unsigned *out, int W, int H, int *hasalpha, int hdr) {
    MWb b;
    int type[4], tbits[4], twd[4], tpk[4], nt = 0, xs = W, t, ok = 0, x, y, wbits = 0, ctsz = 0;
    unsigned *tdata[4] = {0, 0, 0, 0}, *ctab = 0, *packed = 0, used = 0;
    b.d = d; b.n = n; b.pos = 0; b.bits = 0; b.eos = 0; b.v = 0;
    if (hdr) {
        if (n < 5 || d[0] != 0x2f) return 0;
        b.pos = 1;
        if ((int)mw_get(&b, 14) + 1 != W || (int)mw_get(&b, 14) + 1 != H) return 0;
        *hasalpha = (int)mw_get(&b, 1);
        if (mw_get(&b, 3) != 0) return 0;
    } else { b.pos = 0; *hasalpha = 1; }
    while (mw_get(&b, 1)) {
        int tt = (int)mw_get(&b, 2);
        if (nt >= 4 || (used >> tt & 1)) goto done;
        used |= 1u << tt; type[nt] = tt; tbits[nt] = 0; twd[nt] = xs; tpk[nt] = wbits != 0;   /* xs: the width this transform sees (smaller after colour indexing) */
        if (tt == 0 || tt == 1) {
            int bits = (int)mw_get(&b, 3) + 2, bw = (xs + (1 << bits) - 1) >> bits, bh = (H + (1 << bits) - 1) >> bits;
            tbits[nt] = bits;
            tdata[nt] = (unsigned *)MI_ALLOC((long long)bw * bh * 4);
            if (!tdata[nt] || !mw_image(&b, bw, bh, 0, tdata[nt])) goto done;
        } else if (tt == 3) {
            int k;
            ctsz = (int)mw_get(&b, 8) + 1;
            ctab = (unsigned *)MI_ALLOC(256 * 4);
            if (!ctab || !mw_image(&b, ctsz, 1, 0, ctab)) goto done;
            for (k = 1; k < ctsz; k++) ctab[k] = mw_addpx(ctab[k], ctab[k - 1]);
            wbits = ctsz <= 2 ? 3 : ctsz <= 4 ? 2 : ctsz <= 16 ? 1 : 0;
            xs = (W + (1 << wbits) - 1) >> wbits;
            tbits[nt] = wbits;
        }
        nt++;
    }
    if (wbits) { packed = (unsigned *)MI_ALLOC((long long)xs * H * 4); if (!packed) goto done; if (!mw_image(&b, xs, H, 1, packed)) goto done; }
    else if (!mw_image(&b, xs, H, 1, out)) goto done;
    /* inverse transforms, last one first */
    for (t = nt - 1; t >= 0; t--) {
        if (type[t] == 3) {
            const unsigned *src = wbits ? packed : out;
            int bpp = 8 >> wbits, mask = (1 << bpp) - 1;
            for (y = H - 1; y >= 0; y--) for (x = W - 1; x >= 0; x--) {
                unsigned pk = src[y * xs + (x >> wbits)];
                int idx = wbits ? (int)(pk >> 8 >> ((x & ((1 << wbits) - 1)) * bpp)) & mask : (int)(pk >> 8 & 255);
                out[y * W + x] = idx < ctsz ? ctab[idx] : 0;
            }
        } else {
            unsigned *buf = tpk[t] ? packed : out;   /* transforms read after colour indexing work on the packed image */
            int tw = twd[t], bits = tbits[t], bw = (tw + (1 << bits) - 1) >> bits;
            if (type[t] == 2) {
                for (x = 0; x < tw * H; x++) { unsigned p = buf[x], g = p >> 8 & 255; buf[x] = (p & 0xff00ff00u) | ((((p >> 16 & 255) + g) & 255) << 16) | (((p & 255) + g) & 255); }
            } else if (type[t] == 1) {
                for (y = 0; y < H; y++) for (x = 0; x < tw; x++) {
                    unsigned e = tdata[t][(y >> bits) * bw + (x >> bits)], p = buf[y * tw + x];
                    int gr = (signed char)(e & 255), gb = (signed char)(e >> 8 & 255), rb = (signed char)(e >> 16 & 255);   /* green_to_red in B, green_to_blue in G, red_to_blue in R */
                    int green = (int)(p >> 8 & 255), red = (int)(p >> 16 & 255), blue = (int)(p & 255);
                    red = (red + ((gr * (signed char)green) >> 5)) & 255;
                    blue = (blue + ((gb * (signed char)green) >> 5)) & 255;
                    blue = (blue + ((rb * (signed char)red) >> 5)) & 255;
                    buf[y * tw + x] = (p & 0xff00ff00u) | ((unsigned)red << 16) | (unsigned)blue;
                }
            } else {
                for (y = 0; y < H; y++) for (x = 0; x < tw; x++) {
                    unsigned pr;
                    int i = y * tw + x;
                    if (y == 0 && x == 0) pr = 0xff000000u;
                    else if (y == 0) pr = buf[i - 1];
                    else if (x == 0) pr = buf[i - tw];
                    else pr = mw_pred((int)(tdata[t][(y >> bits) * bw + (x >> bits)] >> 8 & 15), buf[i - 1], buf[i - tw], buf[i - tw + 1], buf[i - tw - 1]);
                    buf[i] = mw_addpx(buf[i], pr);
                }
            }
        }
    }
    ok = 1;
done:
    for (t = 0; t < 4; t++) MI_FREE(tdata[t]);
    MI_FREE(ctab); MI_FREE(packed);
    return ok;
}
static int mw_vp8l(const mu8 *d, int n, unsigned *out, int W, int H, int *hasalpha) { return mw_vp8l_x(d, n, out, W, H, hasalpha, 1); }
#include "mwe_vp8.h"
/* RIFF container: finds the main image. kind: 1 lossless VP8L, 2 lossy VP8. Fills the chunk position and canvas size; alpha chunk for lossy. */
typedef struct { int kind, w, h, off, len, aoff, alen, fx, fy, canvas_w, canvas_h, hasalpha; } MWi;
static int mw_scan(const mu8 *d, int n, MWi *wi) {
    int p = 12, vp8x = 0;
    if (n < 20 || d[0] != 'R' || d[1] != 'I' || d[2] != 'F' || d[3] != 'F' || d[8] != 'W' || d[9] != 'E' || d[10] != 'B' || d[11] != 'P') return 0;
    wi->kind = 0; wi->aoff = wi->alen = 0; wi->fx = wi->fy = 0; wi->canvas_w = wi->canvas_h = 0; wi->hasalpha = 0;
    while (p + 8 <= n) {
        int sz = mi_le32(d + p + 4), body = p + 8;
        if (sz < 0 || body + sz > n) { if (sz < 0 || body > n) return 0; sz = n - body; }
        if (!memcmp_mi(d + p, "VP8X", 4) && sz >= 10) { vp8x = 1; wi->hasalpha = d[body] >> 4 & 1; wi->canvas_w = ((int)d[body + 4] | (int)d[body + 5] << 8 | (int)d[body + 6] << 16) + 1; wi->canvas_h = ((int)d[body + 7] | (int)d[body + 8] << 8 | (int)d[body + 9] << 16) + 1; }
        else if (!memcmp_mi(d + p, "ALPH", 4)) { wi->aoff = body; wi->alen = sz; }
        else if (!memcmp_mi(d + p, "VP8L", 4) && sz >= 5 && d[body] == 0x2f) {
            wi->kind = 1; wi->off = body; wi->len = sz;
            wi->w = (d[body + 1] | (d[body + 2] & 0x3f) << 8) + 1;
            wi->h = ((d[body + 2] >> 6) | d[body + 3] << 2 | (d[body + 4] & 0xf) << 10) + 1;
            return 1;
        } else if (!memcmp_mi(d + p, "VP8 ", 4) && sz >= 10) {
            wi->kind = 2; wi->off = body; wi->len = sz;
            wi->w = (d[body + 6] | d[body + 7] << 8) & 0x3fff; wi->h = (d[body + 8] | d[body + 9] << 8) & 0x3fff;
            return wi->w > 0 && wi->h > 0;
        } else if (!memcmp_mi(d + p, "ANMF", 4) && sz >= 24) {   /* animation: the first frame, placed on the canvas */
            wi->fx = 2 * ((int)d[body] | (int)d[body + 1] << 8 | (int)d[body + 2] << 16);
            wi->fy = 2 * ((int)d[body + 3] | (int)d[body + 4] << 8 | (int)d[body + 5] << 16);
            {   /* its image chunks follow the 16-byte frame header */
                int q = body + 16, qe = body + sz;
                wi->aoff = wi->alen = 0;
                while (q + 8 <= qe) {
                    int s2 = mi_le32(d + q + 4), b2 = q + 8;
                    if (s2 < 0 || b2 + s2 > qe) return 0;
                    if (!memcmp_mi(d + q, "ALPH", 4)) { wi->aoff = b2; wi->alen = s2; }
                    else if (!memcmp_mi(d + q, "VP8L", 4) && s2 >= 5 && d[b2] == 0x2f) { wi->kind = 1; wi->off = b2; wi->len = s2; wi->w = (d[b2 + 1] | (d[b2 + 2] & 0x3f) << 8) + 1; wi->h = ((d[b2 + 2] >> 6) | d[b2 + 3] << 2 | (d[b2 + 4] & 0xf) << 10) + 1; return 1; }
                    else if (!memcmp_mi(d + q, "VP8 ", 4) && s2 >= 10) { wi->kind = 2; wi->off = b2; wi->len = s2; wi->w = (d[b2 + 6] | d[b2 + 7] << 8) & 0x3fff; wi->h = (d[b2 + 8] | d[b2 + 9] << 8) & 0x3fff; return wi->w > 0 && wi->h > 0; }
                    q = b2 + s2 + (s2 & 1);
                }
            }
            return 0;
        }
        p = body + sz + (sz & 1);
    }
    (void)vp8x;
    return 0;
}
static int mi_webp_ok(const MWi *wi) { return wi->kind == 1 || wi->kind == 2; }   /* 1 lossless (VP8L), 2 lossy (VP8) */
static int mi_webp_dims(const mu8 *d, int n, int *w, int *h) {
    MWi wi;
    if (!mw_scan(d, n, &wi) || !mi_webp_ok(&wi)) return 0;
    *w = wi.canvas_w > 0 ? wi.canvas_w : wi.w; *h = wi.canvas_h > 0 ? wi.canvas_h : wi.h;
    return *w > 0 && *h > 0 && *w <= MI_MAXDIM && *h <= MI_MAXDIM;
}
static int mi_webp(const mu8 *d, int n, unsigned *out, int W, int H);
static int mi_probe(const mu8 *d, int n, int *w, int *h) {
    int dummy, dd, ct, il, prog;
    if (n >= 8 && d[0] == 137 && d[1] == 'P') return mi_png_hdr(d, n, w, h, &dd, &ct, &il) ? 1 : 0;
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8) { if (!mi_jpg_hdr(d, n, w, h, &prog) || prog == 2) return 0; return 2; }
    if (n >= 6 && d[0] == 'G' && d[1] == 'I' && d[2] == 'F') return mi_gif_hdr(d, n, w, h) ? 3 : 0;
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return mi_bmp_hdr(d, n, w, h) ? 4 : 0;
    if (n >= 12 && d[0] == 'R' && d[1] == 'I' && d[2] == 'F' && d[3] == 'F') return mi_webp_dims(d, n, w, h) ? 5 : 0;
    (void)dummy;
    return 0;
}
static int mi_webp(const mu8 *d, int n, unsigned *out, int W, int H) {
    MWi wi;
    int ha = 1, ok = 0, k, x, y;
    if (!mw_scan(d, n, &wi) || !mi_webp_ok(&wi)) return 0;
    if (wi.kind == 1) {
        if (wi.w == W && wi.h == H && !wi.fx && !wi.fy) {
            ok = mw_vp8l(d + wi.off, wi.len, out, W, H, &ha);
            if (ok && !ha) for (k = 0; k < W * H; k++) out[k] |= 0xff000000u;
            return ok;
        } else {                                        /* a frame inside a larger canvas (animation: first frame) */
            unsigned *tmp = (unsigned *)MI_ALLOC((long long)wi.w * wi.h * 4);
            if (!tmp) return 0;
            ok = mw_vp8l(d + wi.off, wi.len, tmp, wi.w, wi.h, &ha);
            if (ok) {
                for (k = 0; k < W * H; k++) out[k] = 0;
                for (y = 0; y < wi.h; y++) for (x = 0; x < wi.w; x++) {
                    int ox = x + wi.fx, oy = y + wi.fy;
                    if (ox < W && oy < H) out[oy * W + ox] = ha ? tmp[y * wi.w + x] : tmp[y * wi.w + x] | 0xff000000u;
                }
            }
            MI_FREE(tmp);
            return ok;
        }
    }
    /* lossy VP8 (+ optional ALPH chunk) */
    {
        const mu8 *al = wi.aoff ? d + wi.aoff : 0;
        int alen = wi.aoff ? wi.alen : 0;
        if (wi.w == W && wi.h == H && !wi.fx && !wi.fy) return mv_decode(d + wi.off, wi.len, out, W, H, al, alen);
        {
            unsigned *tmp = (unsigned *)MI_ALLOC((long long)wi.w * wi.h * 4);
            if (!tmp) return 0;
            ok = mv_decode(d + wi.off, wi.len, tmp, wi.w, wi.h, al, alen);
            if (ok) {
                for (k = 0; k < W * H; k++) out[k] = 0;
                for (y = 0; y < wi.h; y++) for (x = 0; x < wi.w; x++) { int ox = x + wi.fx, oy = y + wi.fy; if (ox < W && oy < H) out[oy * W + ox] = tmp[y * wi.w + x]; }
            }
            MI_FREE(tmp);
            return ok;
        }
    }
}
/* ---- animated WebP (v0.14): ANMF frames composited like libwebp's WebPAnimDecoder (transparent background, keyframe rule, non-premultiplied blend) ---- */
typedef struct { int kind, off, len, aoff, alen, fx, fy, w, h, dur, blend, dispose, alpha; } MWf;
/* walks the chunks: counts ANMF frames (fills fr[] for the first maxf when fr is given); *plays from ANIM (0 = forever) */
static int mw_frames(const mu8 *d, int n, MWf *fr, int maxf, int *plays) {
    int p = 12, cnt = 0;
    if (n < 20 || memcmp_mi(d, "RIFF", 4) || memcmp_mi(d + 8, "WEBP", 4)) return 0;
    if (plays) *plays = 0;
    while (p + 8 <= n) {
        int sz = mi_le32(d + p + 4), body = p + 8;
        if (sz < 0 || body > n) return cnt;
        if (body + sz > n) sz = n - body;
        if (!memcmp_mi(d + p, "ANIM", 4) && sz >= 6) { if (plays) *plays = d[body + 4] | (d[body + 5] << 8); }
        else if (!memcmp_mi(d + p, "ANMF", 4) && sz >= 24) {
            MWf f; int q = body + 16, qe = body + sz, found = 0;
            f.fx = 2 * ((int)d[body] | (int)d[body + 1] << 8 | (int)d[body + 2] << 16);
            f.fy = 2 * ((int)d[body + 3] | (int)d[body + 4] << 8 | (int)d[body + 5] << 16);
            f.w = ((int)d[body + 6] | (int)d[body + 7] << 8 | (int)d[body + 8] << 16) + 1;
            f.h = ((int)d[body + 9] | (int)d[body + 10] << 8 | (int)d[body + 11] << 16) + 1;
            f.dur = (int)d[body + 12] | (int)d[body + 13] << 8 | (int)d[body + 14] << 16;
            f.dispose = d[body + 15] & 1; f.blend = (d[body + 15] >> 1) & 1;     /* blend 1 = do not blend */
            f.aoff = f.alen = 0; f.alpha = 0; f.kind = 0; f.off = f.len = 0;
            while (q + 8 <= qe && !found) {
                int s2 = mi_le32(d + q + 4), b2 = q + 8;
                if (s2 < 0 || b2 + s2 > qe) break;
                if (!memcmp_mi(d + q, "ALPH", 4)) { f.aoff = b2; f.alen = s2; f.alpha = 1; }
                else if (!memcmp_mi(d + q, "VP8L", 4) && s2 >= 5 && d[b2] == 0x2f) { f.kind = 1; f.off = b2; f.len = s2; f.alpha = (d[b2 + 4] >> 4) & 1; found = 1; }
                else if (!memcmp_mi(d + q, "VP8 ", 4) && s2 >= 10) { f.kind = 2; f.off = b2; f.len = s2; found = 1; }
                q = b2 + s2 + (s2 & 1);
            }
            if (!found) return cnt;
            if (fr && cnt < maxf) fr[cnt] = f;
            cnt++;
        }
        p = body + sz + (sz & 1);
    }
    return cnt;
}
static int mi_webp_nframes(const mu8 *d, int n) { return mw_frames(d, n, 0, 0, 0); }
static unsigned mw_blend(unsigned src, unsigned dst) {   /* libwebp BlendPixelNonPremult */
    unsigned sa = src >> 24, da, dfa, ba, scale, r, g, b;
    if (sa == 0) return dst;
    da = dst >> 24; dfa = (da * (256 - sa)) >> 8; ba = sa + dfa; scale = (1u << 24) / ba;
    r = (((src >> 16 & 255) * sa + (dst >> 16 & 255) * dfa) * scale) >> 24;
    g = (((src >> 8 & 255) * sa + (dst >> 8 & 255) * dfa) * scale) >> 24;
    b = (((src & 255) * sa + (dst & 255) * dfa) * scale) >> 24;
    return ba << 24 | (r & 255) << 16 | (g & 255) << 8 | (b & 255);
}
static int mi_webp_anim(const mu8 *d, int n, unsigned *out, int W, int H, int maxf, int *delay, int *plays) {
    MWi wi; MWf *fr; int nf, f, k, x, y, prevkey = 0, ok = 0;
    if (!mw_scan(d, n, &wi) || wi.canvas_w != W || wi.canvas_h != H) return 0;
    nf = mw_frames(d, n, 0, 0, 0);
    if (nf < 1) return 0;
    if (nf > maxf) nf = maxf;
    fr = (MWf *)MI_ALLOC((long long)nf * sizeof(MWf));
    if (!fr) return 0;
    mw_frames(d, n, fr, nf, plays);
    for (f = 0; f < nf; f++) {
        MWf *c = &fr[f], *pv = f ? &fr[f - 1] : 0;
        unsigned *cur = out + (long long)f * W * H, *tmp;
        int key, ha = 1, good;
        if (c->fx + c->w > W || c->fy + c->h > H || c->w < 1 || c->h < 1) break;
        tmp = (unsigned *)MI_ALLOC((long long)c->w * c->h * 4);
        if (!tmp) break;
        if (c->kind == 1) { int iw = (d[c->off + 1] | (d[c->off + 2] & 0x3f) << 8) + 1, ih = ((d[c->off + 2] >> 6) | d[c->off + 3] << 2 | (d[c->off + 4] & 0xf) << 10) + 1; good = iw == c->w && ih == c->h && mw_vp8l(d + c->off, c->len, tmp, c->w, c->h, &ha); if (good && !ha) { for (k = 0; k < c->w * c->h; k++) tmp[k] |= 0xff000000u; } }
        else { int iw = (d[c->off + 6] | d[c->off + 7] << 8) & 0x3fff, ih = (d[c->off + 8] | d[c->off + 9] << 8) & 0x3fff; good = iw == c->w && ih == c->h && mv_decode(d + c->off, c->len, tmp, c->w, c->h, c->aoff ? d + c->aoff : 0, c->aoff ? c->alen : 0); }
        if (!good) { MI_FREE(tmp); break; }
        if (c->kind == 1) c->alpha = ha;
        /* libwebp IsKeyFrame */
        if (f == 0) key = 1;
        else if ((!c->alpha || c->blend) && c->w == W && c->h == H) key = 1;
        else key = pv->dispose && ((pv->w == W && pv->h == H) || prevkey);
        if (key) for (k = 0; k < W * H; k++) cur[k] = 0;
        else {
            const unsigned *pc = cur - (long long)W * H;
            for (k = 0; k < W * H; k++) cur[k] = pc[k];
            if (pv->dispose) for (y = pv->fy; y < pv->fy + pv->h; y++) for (x = pv->fx; x < pv->fx + pv->w; x++) cur[(long long)y * W + x] = 0;
        }
        for (y = 0; y < c->h; y++) for (x = 0; x < c->w; x++) {
            unsigned sp = tmp[(long long)y * c->w + x], *dp = &cur[(long long)(c->fy + y) * W + c->fx + x];
            *dp = (!key && !c->blend && (sp >> 24) != 255) ? mw_blend(sp, *dp) : sp;
        }
        MI_FREE(tmp);
        if (delay) delay[f] = c->dur <= 10 ? 100 : c->dur;
        prevkey = key; ok = f + 1;
    }
    MI_FREE(fr);
    return ok;
}
static int mi_decode(int fmt, const mu8 *d, int n, unsigned *out, int w, int h) {
    int r = 0;
    mi_scr = 0;
    switch (fmt) {
    case 1: r = mi_png(d, n, out, w, h); break;
    case 2: r = mi_jpg(d, n, out, w, h); break;
    case 3: r = mi_gif(d, n, out, w, h); break;
    case 4: r = mi_bmp(d, n, out, w, h); break;
    case 5: r = mi_webp(d, n, out, w, h); break;
    }
    if (mi_scr) { MI_FREE(mi_scr); mi_scr = 0; }
    return r;
}
#endif
