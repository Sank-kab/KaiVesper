/* SPDX-License-Identifier: GPL-2.0-only */
/* Compact, zero-dependency ITU-T T.81 Baseline Sequential DCT JPEG decoder
 * tailored for Switch / Switch 2 game icons (256x256 / 174x174 RGB/Grayscale). */
#include "tiny_jpeg.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t  bits[17];
    uint8_t  vals[256];
    int32_t  maxcode[18];
    int32_t  delta[18];
    uint8_t  fast_sym[256];
    uint8_t  fast_len[256];
    bool     valid;
} JpegHuff;

typedef struct {
    uint8_t id;
    uint8_t h;
    uint8_t v;
    uint8_t qsel;
    uint8_t dc_sel;
    uint8_t ac_sel;
    int32_t dc_pred;
} JpegComp;

typedef struct {
    const uint8_t* buf;
    size_t   len;
    size_t   pos;
    uint32_t bit_buf;
    int      bit_cnt;
    bool     eof;

    int      width;
    int      height;
    int      ncomp;
    int      max_h;
    int      max_v;
    int      restart_interval;

    uint16_t qtab[4][64];
    bool     qvalid[4];
    JpegHuff dc_huff[4];
    JpegHuff ac_huff[4];
    JpegComp comp[3];
} JpegDec;

static const uint8_t ZIGZAG[64] = {
     0,  1,  8, 16,  9,  2,  3, 10,
    17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34,
    27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36,
    29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46,
    53, 60, 61, 54, 47, 55, 62, 63
};

static inline uint8_t clamp_u8(int x) {
    if (x < 0) return 0;
    if (x > 255) return 255;
    return (uint8_t)x;
}

static bool build_huff(JpegHuff* h) {
    h->valid = false;
    memset(h->fast_len, 0, sizeof(h->fast_len));
    int code = 0;
    int k = 0;
    for (int l = 1; l <= 16; l++) {
        h->delta[l] = k - code;
        int cnt = h->bits[l];
        for (int i = 0; i < cnt; i++) {
            if (k >= 256) return false;
            if (code >= (1 << l)) return false;
            if (l <= 8) {
                int shift = 8 - l;
                int base = code << shift;
                int n = 1 << shift;
                if (base < 0 || base + n > 256) return false;
                for (int j = 0; j < n; j++) {
                    h->fast_sym[base + j] = h->vals[k];
                    h->fast_len[base + j] = (uint8_t)l;
                }
            }
            code++;
            k++;
        }
        h->maxcode[l] = (int32_t)code;
        code <<= 1;
    }
    h->valid = true;
    return true;
}

static void fill_bits(JpegDec* d) {
    while (d->bit_cnt <= 24) {
        uint8_t b = 0;
        if (d->pos < d->len) {
            b = d->buf[d->pos++];
            if (b == 0xFF) {
                while (d->pos < d->len && d->buf[d->pos] == 0xFF) d->pos++;
                if (d->pos >= d->len) {
                    b = 0;
                    d->eof = true;
                } else {
                    uint8_t next = d->buf[d->pos++];
                    if (next == 0x00) {
                        b = 0xFF;
                    } else {
                        /* Hit a marker (e.g. RSTm or EOI): step back so caller sees it */
                        d->pos -= 2;
                        b = 0;
                        d->eof = true;
                    }
                }
            }
        } else {
            d->eof = true;
        }
        d->bit_buf = (d->bit_buf << 8) | b;
        d->bit_cnt += 8;
    }
}

static inline int get_bits(JpegDec* d, int n) {
    if (n == 0) return 0;
    if (d->bit_cnt < n) fill_bits(d);
    d->bit_cnt -= n;
    return (int)((d->bit_buf >> d->bit_cnt) & ((1u << n) - 1u));
}

static inline int extend_sign(int v, int n) {
    if (n == 0) return 0;
    int vt = 1 << (n - 1);
    return (v < vt) ? (v - (1 << n) + 1) : v;
}

static int decode_huff(JpegDec* d, const JpegHuff* h) {
    if (d->bit_cnt < 16) fill_bits(d);
    uint8_t top8 = (uint8_t)((d->bit_buf >> (d->bit_cnt - 8)) & 0xFFu);
    uint8_t fl = h->fast_len[top8];
    if (fl) {
        d->bit_cnt -= fl;
        return h->fast_sym[top8];
    }
    int code = 0;
    for (int l = 1; l <= 16; l++) {
        if (d->bit_cnt < 1) fill_bits(d);
        d->bit_cnt--;
        code = (code << 1) | (int)((d->bit_buf >> d->bit_cnt) & 1u);
        if (code < (int)h->maxcode[l]) {
            int idx = code + h->delta[l];
            return (idx >= 0 && idx < 256) ? h->vals[idx] : -1;
        }
    }
    return -1;
}

/* Integer 8x8 IDCT (Loeffler/AAN scaled fixed-point, matches libjpeg/stb_image precision) */
static void idct_8x8(const int32_t in[64], uint8_t out[64]) {
    int32_t tmp[64];
    for (int i = 0; i < 8; i++) {
        int32_t s0 = in[i + 0], s1 = in[i + 8], s2 = in[i + 16], s3 = in[i + 24];
        int32_t s4 = in[i + 32], s5 = in[i + 40], s6 = in[i + 48], s7 = in[i + 56];
        if ((s1 | s2 | s3 | s4 | s5 | s6 | s7) == 0) {
            int32_t dc = s0 * 4;
            tmp[i + 0] = tmp[i + 8] = tmp[i + 16] = tmp[i + 24] = dc;
            tmp[i + 32] = tmp[i + 40] = tmp[i + 48] = tmp[i + 56] = dc;
            continue;
        }
        int32_t p2 = s2, p3 = s6;
        int32_t p1 = (p2 + p3) * 2217; /* 0.5411961 * 4096 */
        int32_t t2 = p1 + p3 * (-7567); /* -1.847759065 * 4096 */
        int32_t t3 = p1 + p2 * 3135;    /*  0.765366865 * 4096 */
        int32_t t0 = (s0 + s4) * 4096;
        int32_t t1 = (s0 - s4) * 4096;
        int32_t x0 = t0 + t3 + 512;
        int32_t x3 = t0 - t3 + 512;
        int32_t x1 = t1 + t2 + 512;
        int32_t x2 = t1 - t2 + 512;

        t0 = s7; t1 = s5; t2 = s3; t3 = s1;
        p3 = t0 + t2;
        int32_t p4 = t1 + t3;
        p1 = t0 + t3;
        p2 = t1 + t2;
        int32_t p5 = (p3 + p4) * 4816; /* 1.175875602 * 4096 */
        t0 *= 1223;  /* 0.298631336 * 4096 */
        t1 *= 8410;  /* 2.053119869 * 4096 */
        t2 *= 12586; /* 3.072711026 * 4096 */
        t3 *= 6149;  /* 1.501321110 * 4096 */
        p1 = p5 + p1 * (-3685); /* -0.899976223 * 4096 */
        p2 = p5 + p2 * (-10497); /* -2.562915447 * 4096 */
        p3 *= (-8034); /* -1.961570560 * 4096 */
        p4 *= (-1597); /* -0.390180644 * 4096 */
        t3 += p1 + p4;
        t2 += p2 + p3;
        t1 += p2 + p4;
        t0 += p1 + p3;

        tmp[i + 0]  = (x0 + t3) >> 10;
        tmp[i + 56] = (x0 - t3) >> 10;
        tmp[i + 8]  = (x1 + t2) >> 10;
        tmp[i + 48] = (x1 - t2) >> 10;
        tmp[i + 16] = (x2 + t1) >> 10;
        tmp[i + 40] = (x2 - t1) >> 10;
        tmp[i + 24] = (x3 + t0) >> 10;
        tmp[i + 32] = (x3 - t0) >> 10;
    }

    for (int i = 0; i < 64; i += 8) {
        int32_t s0 = tmp[i + 0], s1 = tmp[i + 1], s2 = tmp[i + 2], s3 = tmp[i + 3];
        int32_t s4 = tmp[i + 4], s5 = tmp[i + 5], s6 = tmp[i + 6], s7 = tmp[i + 7];
        int32_t p2 = s2, p3 = s6;
        int32_t p1 = (p2 + p3) * 2217;
        int32_t t2 = p1 + p3 * (-7567);
        int32_t t3 = p1 + p2 * 3135;
        int32_t t0 = (s0 + s4) * 4096;
        int32_t t1 = (s0 - s4) * 4096;
        int32_t x0 = t0 + t3 + 65536 + (128 << 17);
        int32_t x3 = t0 - t3 + 65536 + (128 << 17);
        int32_t x1 = t1 + t2 + 65536 + (128 << 17);
        int32_t x2 = t1 - t2 + 65536 + (128 << 17);

        t0 = s7; t1 = s5; t2 = s3; t3 = s1;
        p3 = t0 + t2;
        int32_t p4 = t1 + t3;
        p1 = t0 + t3;
        p2 = t1 + t2;
        int32_t p5 = (p3 + p4) * 4816;
        t0 *= 1223;
        t1 *= 8410;
        t2 *= 12586;
        t3 *= 6149;
        p1 = p5 + p1 * (-3685);
        p2 = p5 + p2 * (-10497);
        p3 *= (-8034);
        p4 *= (-1597);
        t3 += p1 + p4;
        t2 += p2 + p3;
        t1 += p2 + p4;
        t0 += p1 + p3;

        out[i + 0] = clamp_u8((x0 + t3) >> 17);
        out[i + 7] = clamp_u8((x0 - t3) >> 17);
        out[i + 1] = clamp_u8((x1 + t2) >> 17);
        out[i + 6] = clamp_u8((x1 - t2) >> 17);
        out[i + 2] = clamp_u8((x2 + t1) >> 17);
        out[i + 5] = clamp_u8((x2 - t1) >> 17);
        out[i + 3] = clamp_u8((x3 + t0) >> 17);
        out[i + 4] = clamp_u8((x3 - t0) >> 17);
    }
}

static bool decode_block(JpegDec* d, JpegComp* c, uint8_t out[64]) {
    int32_t blk[64];
    memset(blk, 0, sizeof(blk));
    const JpegHuff* dch = &d->dc_huff[c->dc_sel];
    const JpegHuff* ach = &d->ac_huff[c->ac_sel];
    const uint16_t* qt = d->qtab[c->qsel];
    if (!dch->valid || !ach->valid || !d->qvalid[c->qsel]) return false;

    int s = decode_huff(d, dch);
    if (s < 0 || s > 15) return false;
    int diff = extend_sign(get_bits(d, s), s);
    c->dc_pred += diff;
    blk[0] = c->dc_pred * (int32_t)qt[0];

    int k = 1;
    while (k < 64) {
        int rs = decode_huff(d, ach);
        if (rs < 0) return false;
        int r = rs >> 4;
        int sz = rs & 15;
        if (sz == 0) {
            if (r == 15) {
                k += 16;
                continue;
            }
            break; /* EOB */
        }
        k += r;
        if (k >= 64) break;
        int val = extend_sign(get_bits(d, sz), sz);
        blk[ZIGZAG[k]] = val * (int32_t)qt[k];
        k++;
    }
    idct_8x8(blk, out);
    return true;
}

static inline uint16_t read_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t* downsample_rgba(const uint8_t* rgb, int sw, int sh, int dw, int dh) {
    uint32_t* out = (uint32_t*)malloc((size_t)dw * (size_t)dh * sizeof(uint32_t));
    if (!out) return NULL;
    for (int y = 0; y < dh; y++) {
        int y0 = (y * sh) / dh;
        int y1 = ((y + 1) * sh) / dh;
        if (y1 <= y0) y1 = y0 + 1;
        if (y1 > sh) y1 = sh;
        for (int x = 0; x < dw; x++) {
            int x0 = (x * sw) / dw;
            int x1 = ((x + 1) * sw) / dw;
            if (x1 <= x0) x1 = x0 + 1;
            if (x1 > sw) x1 = sw;
            uint32_t sr = 0, sg = 0, sb = 0, cnt = 0;
            for (int sy = y0; sy < y1; sy++) {
                const uint8_t* row = rgb + ((size_t)sy * (size_t)sw + (size_t)x0) * 3;
                for (int sx = x0; sx < x1; sx++) {
                    sr += row[0];
                    sg += row[1];
                    sb += row[2];
                    row += 3;
                    cnt++;
                }
            }
            uint32_t r = sr / cnt;
            uint32_t g = sg / cnt;
            uint32_t b = sb / cnt;
            out[(size_t)y * (size_t)dw + (size_t)x] = (0xFFu << 24) | (b << 16) | (g << 8) | r;
        }
    }
    return out;
}

uint32_t* vesper_jpeg_decode_thumb(const uint8_t* data, size_t size, int dst_w, int dst_h) {
    if (!data || size < 16 || data[0] != 0xFF || data[1] != 0xD8 || dst_w <= 0 || dst_h <= 0) {
        return NULL;
    }

    JpegDec* d = (JpegDec*)calloc(1, sizeof(JpegDec));
    if (!d) return NULL;
    d->buf = data;
    d->len = size;
    d->pos = 2;

    bool have_sof = false;
    bool have_sos = false;

    while (d->pos + 2 <= d->len && !have_sos) {
        if (d->buf[d->pos] != 0xFF) { d->pos++; continue; }
        while (d->pos < d->len && d->buf[d->pos] == 0xFF) d->pos++;
        if (d->pos >= d->len) break;
        uint8_t marker = d->buf[d->pos++];

        if (marker == 0xD9 || marker == 0x00) break; /* EOI */
        if (marker >= 0xD0 && marker <= 0xD7) continue; /* RSTm */
        if (d->pos + 2 > d->len) break;

        uint16_t seg_len = read_be16(d->buf + d->pos);
        if (seg_len < 2 || d->pos + seg_len > d->len) { free(d); return NULL; }
        const uint8_t* seg = d->buf + d->pos + 2;
        size_t slen = (size_t)seg_len - 2;
        d->pos += seg_len;

        if (marker == 0xDB) { /* DQT */
            size_t p = 0;
            while (p < slen) {
                uint8_t pq = seg[p] >> 4;
                uint8_t tq = seg[p] & 0x0F;
                p++;
                if (tq > 3) { free(d); return NULL; }
                if (pq == 0) {
                    if (p + 64 > slen) { free(d); return NULL; }
                    for (int i = 0; i < 64; i++) d->qtab[tq][i] = seg[p++];
                } else if (pq == 1) {
                    if (p + 128 > slen) { free(d); return NULL; }
                    for (int i = 0; i < 64; i++) { d->qtab[tq][i] = read_be16(seg + p); p += 2; }
                } else {
                    free(d); return NULL;
                }
                d->qvalid[tq] = true;
            }
        } else if (marker == 0xC4) { /* DHT */
            size_t p = 0;
            while (p < slen) {
                if (p + 17 > slen) { free(d); return NULL; }
                uint8_t tc = seg[p] >> 4;
                uint8_t th = seg[p] & 0x0F;
                p++;
                if (tc > 1 || th > 3) { free(d); return NULL; }
                JpegHuff* h = tc ? &d->ac_huff[th] : &d->dc_huff[th];
                int total = 0;
                h->bits[0] = 0;
                for (int i = 1; i <= 16; i++) { h->bits[i] = seg[p++]; total += h->bits[i]; }
                if (total > 256 || p + (size_t)total > slen) { free(d); return NULL; }
                memcpy(h->vals, seg + p, (size_t)total);
                p += (size_t)total;
                if (!build_huff(h)) { free(d); return NULL; }
            }
        } else if (marker == 0xDD) { /* DRI */
            if (slen >= 2) d->restart_interval = read_be16(seg);
        } else if (marker == 0xC0 || marker == 0xC1) { /* SOF0 Baseline / SOF1 Extended Sequential */
            if (slen < 6) { free(d); return NULL; }
            if (seg[0] != 8) { free(d); return NULL; }
            d->height = read_be16(seg + 1);
            d->width = read_be16(seg + 3);
            d->ncomp = seg[5];
            if (d->width <= 0 || d->height <= 0 || d->width > 2048 || d->height > 2048 ||
                (d->ncomp != 1 && d->ncomp != 3) || slen < (size_t)(6 + d->ncomp * 3)) {
                free(d); return NULL;
            }
            d->max_h = 1;
            d->max_v = 1;
            for (int i = 0; i < d->ncomp; i++) {
                d->comp[i].id   = seg[6 + i * 3 + 0];
                d->comp[i].h    = seg[6 + i * 3 + 1] >> 4;
                d->comp[i].v    = seg[6 + i * 3 + 1] & 0x0F;
                d->comp[i].qsel = seg[6 + i * 3 + 2];
                if (d->comp[i].h < 1 || d->comp[i].h > 2 || d->comp[i].v < 1 || d->comp[i].v > 2 ||
                    d->comp[i].qsel > 3) {
                    free(d); return NULL;
                }
                if (d->comp[i].h > d->max_h) d->max_h = d->comp[i].h;
                if (d->comp[i].v > d->max_v) d->max_v = d->comp[i].v;
            }
            have_sof = true;
        } else if (marker == 0xC2) { /* Progressive JPEG not supported */
            free(d);
            return NULL;
        } else if (marker == 0xDA) { /* SOS */
            if (!have_sof || slen < 1) { free(d); return NULL; }
            int ns = seg[0];
            if (ns != d->ncomp || slen < (size_t)(1 + ns * 2 + 3)) { free(d); return NULL; }
            for (int i = 0; i < ns; i++) {
                uint8_t cid = seg[1 + i * 2];
                uint8_t td  = seg[1 + i * 2 + 1] >> 4;
                uint8_t ta  = seg[1 + i * 2 + 1] & 0x0F;
                if (td > 3 || ta > 3) { free(d); return NULL; }
                bool matched = false;
                for (int c = 0; c < d->ncomp; c++) {
                    if (d->comp[c].id == cid) {
                        d->comp[c].dc_sel = td;
                        d->comp[c].ac_sel = ta;
                        matched = true;
                        break;
                    }
                }
                if (!matched) { free(d); return NULL; }
            }
            have_sos = true;
        }
    }

    if (!have_sof || !have_sos) { free(d); return NULL; }

    uint8_t* rgb = (uint8_t*)malloc((size_t)d->width * (size_t)d->height * 3);
    if (!rgb) { free(d); return NULL; }

    int mcu_w = d->max_h * 8;
    int mcu_h = d->max_v * 8;
    int mcus_x = (d->width + mcu_w - 1) / mcu_w;
    int mcus_y = (d->height + mcu_h - 1) / mcu_h;
    int mcu_cnt = 0;

    uint8_t cbuf[3][256]; /* up to 2x2 blocks of 8x8 = 16x16 per component */
    bool ok = true;

    for (int my = 0; my < mcus_y && ok; my++) {
        for (int mx = 0; mx < mcus_x && ok; mx++) {
            if (d->restart_interval > 0 && mcu_cnt > 0 && (mcu_cnt % d->restart_interval) == 0) {
                d->bit_cnt = 0;
                d->bit_buf = 0;
                d->eof = false;
                while (d->pos + 1 < d->len && d->buf[d->pos] != 0xFF) d->pos++;
                while (d->pos < d->len && d->buf[d->pos] == 0xFF) d->pos++;
                if (d->pos < d->len && d->buf[d->pos] >= 0xD0 && d->buf[d->pos] <= 0xD7) d->pos++;
                for (int c = 0; c < d->ncomp; c++) d->comp[c].dc_pred = 0;
            }

            for (int c = 0; c < d->ncomp && ok; c++) {
                JpegComp* comp = &d->comp[c];
                int cw = comp->h * 8;
                for (int bv = 0; bv < comp->v && ok; bv++) {
                    for (int bh = 0; bh < comp->h && ok; bh++) {
                        uint8_t blk[64];
                        if (!decode_block(d, comp, blk)) { ok = false; break; }
                        for (int r = 0; r < 8; r++) {
                            memcpy(cbuf[c] + (bv * 8 + r) * cw + bh * 8, blk + r * 8, 8);
                        }
                    }
                }
            }
            if (!ok) break;

            int base_x = mx * mcu_w;
            int base_y = my * mcu_h;
            for (int py = 0; py < mcu_h; py++) {
                int y = base_y + py;
                if (y >= d->height) break;
                uint8_t* dst_row = rgb + ((size_t)y * (size_t)d->width + (size_t)base_x) * 3;
                for (int px = 0; px < mcu_w; px++) {
                    int x = base_x + px;
                    if (x >= d->width) break;
                    if (d->ncomp == 1) {
                        int sx = (px * d->comp[0].h) / d->max_h;
                        int sy = (py * d->comp[0].v) / d->max_v;
                        uint8_t yv = cbuf[0][sy * (d->comp[0].h * 8) + sx];
                        dst_row[0] = yv;
                        dst_row[1] = yv;
                        dst_row[2] = yv;
                    } else {
                        int yx = (px * d->comp[0].h) / d->max_h;
                        int yy = (py * d->comp[0].v) / d->max_v;
                        int bx = (px * d->comp[1].h) / d->max_h;
                        int by = (py * d->comp[1].v) / d->max_v;
                        int rx = (px * d->comp[2].h) / d->max_h;
                        int ry = (py * d->comp[2].v) / d->max_v;

                        int Y  = (int)cbuf[0][yy * (d->comp[0].h * 8) + yx];
                        int Cb = (int)cbuf[1][by * (d->comp[1].h * 8) + bx] - 128;
                        int Cr = (int)cbuf[2][ry * (d->comp[2].h * 8) + rx] - 128;

                        int r = Y + ((359 * Cr + 128) >> 8);
                        int g = Y - ((88 * Cb + 183 * Cr + 128) >> 8);
                        int b = Y + ((454 * Cb + 128) >> 8);
                        dst_row[0] = clamp_u8(r);
                        dst_row[1] = clamp_u8(g);
                        dst_row[2] = clamp_u8(b);
                    }
                    dst_row += 3;
                }
            }
            mcu_cnt++;
        }
    }

    uint32_t* thumb = ok ? downsample_rgba(rgb, d->width, d->height, dst_w, dst_h) : NULL;
    free(rgb);
    free(d);
    return thumb;
}

uint32_t* vesper_jpeg_load_file_thumb(const char* path, int dst_w, int dst_h) {
    if (!path || !path[0]) return NULL;
    FILE* f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz <= 16 || sz > (2 * 1024 * 1024)) { fclose(f); return NULL; }
    rewind(f);
    uint8_t* buf = (uint8_t*)malloc((size_t)sz);
    if (!buf) { fclose(f); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    uint32_t* thumb = (got == (size_t)sz) ? vesper_jpeg_decode_thumb(buf, got, dst_w, dst_h) : NULL;
    free(buf);
    return thumb;
}
