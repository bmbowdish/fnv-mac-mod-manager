// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: images and DDS. The block compressor is a straightforward principal-axis fit, good enough for LOD.
#include "image.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

Image img_new(int w, int h)
{
    Image im = {w, h, xcalloc((size_t)w * h, 4)};
    return im;
}

void img_free(Image *im)
{
    free(im->px);
    im->px = NULL;
    im->w = im->h = 0;
}

Image img_copy(const Image *src)
{
    Image im = img_new(src->w, src->h);
    memcpy(im.px, src->px, (size_t)src->w * src->h * 4);
    return im;
}

void img_fill(Image *im, uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    for (size_t i = 0; i < (size_t)im->w * im->h; i++) {
        im->px[i * 4] = r, im->px[i * 4 + 1] = g, im->px[i * 4 + 2] = b, im->px[i * 4 + 3] = a;
    }
}

static void sample_clamp(const Image *im, float x, float y, float out[4])
{
    /* x, y in pixel units, pixel centers at +0.5 */
    x -= 0.5f, y -= 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = CLAMP(x0, 0, im->w - 1), x1 = CLAMP(x1, 0, im->w - 1);
    y0 = CLAMP(y0, 0, im->h - 1), y1 = CLAMP(y1, 0, im->h - 1);
    const uint8_t *a = im->px + ((size_t)y0 * im->w + x0) * 4, *b = im->px + ((size_t)y0 * im->w + x1) * 4;
    const uint8_t *c = im->px + ((size_t)y1 * im->w + x0) * 4, *d = im->px + ((size_t)y1 * im->w + x1) * 4;
    for (int k = 0; k < 4; k++)
        out[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
}

void img_sample_wrap(const Image *im, float u, float v, float out[4])
{
    float x = u * im->w - 0.5f, y = v * im->h - 0.5f;
    int x0 = (int)floorf(x), y0 = (int)floorf(y);
    float fx = x - x0, fy = y - y0;
    int x1 = x0 + 1, y1 = y0 + 1;
    x0 = ((x0 % im->w) + im->w) % im->w, x1 = ((x1 % im->w) + im->w) % im->w;
    y0 = ((y0 % im->h) + im->h) % im->h, y1 = ((y1 % im->h) + im->h) % im->h;
    const uint8_t *a = im->px + ((size_t)y0 * im->w + x0) * 4, *b = im->px + ((size_t)y0 * im->w + x1) * 4;
    const uint8_t *c = im->px + ((size_t)y1 * im->w + x0) * 4, *d = im->px + ((size_t)y1 * im->w + x1) * 4;
    for (int k = 0; k < 4; k++)
        out[k] = (a[k] * (1 - fx) + b[k] * fx) * (1 - fy) + (c[k] * (1 - fx) + d[k] * fx) * fy;
}

Image img_resize(const Image *src, int w, int h)
{
    Image dst = img_new(w, h);
    float sx = (float)src->w / w, sy = (float)src->h / h;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float acc[4] = {0, 0, 0, 0};
            if (sx > 1.0f || sy > 1.0f) {
                /* box filter over the source footprint */
                float x0 = x * sx, x1 = (x + 1) * sx, y0 = y * sy, y1 = (y + 1) * sy;
                float wsum = 0;
                for (int yy = (int)y0; yy < (int)ceilf(y1) && yy < src->h; yy++) {
                    float wy = MIN(y1, yy + 1.0f) - MAX(y0, (float)yy);
                    if (wy <= 0) continue;
                    for (int xx = (int)x0; xx < (int)ceilf(x1) && xx < src->w; xx++) {
                        float wx = MIN(x1, xx + 1.0f) - MAX(x0, (float)xx);
                        if (wx <= 0) continue;
                        const uint8_t *p = src->px + ((size_t)yy * src->w + xx) * 4;
                        float wgt = wx * wy;
                        for (int k = 0; k < 4; k++) acc[k] += p[k] * wgt;
                        wsum += wgt;
                    }
                }
                if (wsum > 0)
                    for (int k = 0; k < 4; k++) acc[k] /= wsum;
            } else {
                sample_clamp(src, (x + 0.5f) * sx, (y + 0.5f) * sy, acc);
            }
            uint8_t *o = dst.px + ((size_t)y * w + x) * 4;
            for (int k = 0; k < 4; k++) o[k] = (uint8_t)CLAMP((int)lrintf(acc[k]), 0, 255);
        }
    }
    return dst;
}

Image img_half(const Image *src)
{
    int w = MAX(1, src->w / 2), h = MAX(1, src->h / 2);
    if (w * 2 == src->w && h * 2 == src->h) {
        Image dst = img_new(w, h);
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                const uint8_t *a = src->px + ((size_t)(y * 2) * src->w + x * 2) * 4;
                const uint8_t *c = a + (size_t)src->w * 4;
                uint8_t *o = dst.px + ((size_t)y * w + x) * 4;
                for (int k = 0; k < 4; k++) o[k] = (uint8_t)((a[k] + a[k + 4] + c[k] + c[k + 4] + 2) / 4);
            }
        return dst;
    }
    return img_resize(src, w, h);
}

void img_blit(Image *dst, const Image *src, int x, int y)
{
    for (int r = 0; r < src->h; r++) {
        int dy = y + r;
        if (dy < 0 || dy >= dst->h) continue;
        for (int c = 0; c < src->w; c++) {
            int dx = x + c;
            if (dx < 0 || dx >= dst->w) continue;
            memcpy(dst->px + ((size_t)dy * dst->w + dx) * 4, src->px + ((size_t)r * src->w + c) * 4, 4);
        }
    }
}

int img_has_alpha(const Image *im)
{
    for (size_t i = 0; i < (size_t)im->w * im->h; i++)
        if (im->px[i * 4 + 3] < 255) return 1;
    return 0;
}

/* ---- DDS ---- */

#define DDPF_ALPHAPIXELS 0x1
#define DDPF_ALPHA 0x2
#define DDPF_FOURCC 0x4
#define DDPF_RGB 0x40
#define DDPF_LUMINANCE 0x20000

static void rgb565(uint16_t c, uint8_t out[3])
{
    int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
    out[0] = (uint8_t)((r << 3) | (r >> 2));
    out[1] = (uint8_t)((g << 2) | (g >> 4));
    out[2] = (uint8_t)((b << 3) | (b >> 2));
}

static void decode_color_block(const uint8_t *blk, uint8_t out[16][4], int force4)
{
    uint16_t c0 = le16(blk), c1 = le16(blk + 2);
    uint8_t pal[4][4];
    rgb565(c0, pal[0]);
    rgb565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    if (c0 > c1 || force4) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k] + 1) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k] + 1) / 3);
        }
        pal[2][3] = pal[3][3] = 255;
    } else {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
            pal[3][k] = 0;
        }
        pal[2][3] = 255;
        pal[3][3] = 0;
    }
    uint32_t idx = le32(blk + 4);
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[(idx >> (2 * i)) & 3], 4);
}

static void decode_alpha_block(const uint8_t *blk, uint8_t out[16])
{
    uint8_t a0 = blk[0], a1 = blk[1];
    uint8_t pal[8];
    pal[0] = a0, pal[1] = a1;
    if (a0 > a1) {
        for (int i = 1; i < 7; i++) pal[i + 1] = (uint8_t)(((7 - i) * a0 + i * a1 + 3) / 7);
    } else {
        for (int i = 1; i < 5; i++) pal[i + 1] = (uint8_t)(((5 - i) * a0 + i * a1 + 2) / 5);
        pal[6] = 0, pal[7] = 255;
    }
    uint64_t bits = 0;
    for (int i = 0; i < 6; i++) bits |= (uint64_t)blk[2 + i] << (8 * i);
    for (int i = 0; i < 16; i++) out[i] = pal[(bits >> (3 * i)) & 7];
}

static int mask_shift(uint32_t mask, int *bits)
{
    int s = 0;
    *bits = 0;
    if (!mask) return 0;
    while (!(mask & 1)) mask >>= 1, s++;
    while (mask & 1) mask >>= 1, (*bits)++;
    return s;
}

static uint8_t extract(uint32_t v, uint32_t mask)
{
    if (!mask) return 0;
    int bits, s = mask_shift(mask, &bits);
    uint32_t x = (v & mask) >> s;
    uint32_t maxv = (bits >= 32) ? 0xFFFFFFFFu : ((1u << bits) - 1);
    return (uint8_t)((x * 255u + maxv / 2) / maxv);
}

int dds_info(const uint8_t *d, size_t len, int *w, int *h, char fourcc[5], int *mips)
{
    if (len < 128 || memcmp(d, "DDS ", 4) != 0) return 0;
    *h = (int)le32(d + 12);
    *w = (int)le32(d + 16);
    *mips = (int)le32(d + 28);
    uint32_t pf_flags = le32(d + 80);
    if (pf_flags & DDPF_FOURCC) {
        memcpy(fourcc, d + 84, 4);
        fourcc[4] = 0;
    } else {
        snprintf(fourcc, 5, "%u", le32(d + 88));
    }
    return 1;
}

int dds_decode(const uint8_t *d, size_t len, Image *out, char *err, size_t errlen)
{
    if (len < 128 || memcmp(d, "DDS ", 4) != 0) {
        snprintf(err, errlen, "not a DDS file");
        return 0;
    }
    int h = (int)le32(d + 12), w = (int)le32(d + 16);
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
        snprintf(err, errlen, "bad size %dx%d", w, h);
        return 0;
    }
    uint32_t pf_flags = le32(d + 80);
    const uint8_t *p = d + 128;
    size_t avail = len - 128;
    Image im = img_new(w, h);
    if (pf_flags & DDPF_FOURCC) {
        char fc[5];
        memcpy(fc, d + 84, 4);
        fc[4] = 0;
        int kind = -1;
        if (!memcmp(fc, "DXT1", 4)) kind = 1;
        else if (!memcmp(fc, "DXT2", 4) || !memcmp(fc, "DXT3", 4)) kind = 3;
        else if (!memcmp(fc, "DXT4", 4) || !memcmp(fc, "DXT5", 4)) kind = 5;
        else if (!memcmp(fc, "ATI2", 4) || !memcmp(fc, "BC5U", 4)) kind = 6;
        else if (!memcmp(fc, "ATI1", 4) || !memcmp(fc, "BC4U", 4)) kind = 7;
        if (kind < 0) {
            snprintf(err, errlen, "unsupported format %s", fc);
            img_free(&im);
            return 0;
        }
        int bsize = (kind == 1 || kind == 7) ? 8 : 16;
        int bw = (w + 3) / 4, bh = (h + 3) / 4;
        if ((size_t)bw * bh * bsize > avail) {
            snprintf(err, errlen, "truncated");
            img_free(&im);
            return 0;
        }
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                const uint8_t *blk = p + ((size_t)by * bw + bx) * bsize;
                uint8_t px[16][4];
                if (kind == 1) {
                    decode_color_block(blk, px, 0);
                } else if (kind == 3) {
                    decode_color_block(blk + 8, px, 1);
                    for (int i = 0; i < 16; i++) {
                        int a = (blk[i / 2] >> ((i & 1) * 4)) & 15;
                        px[i][3] = (uint8_t)(a * 17);
                    }
                } else if (kind == 5) {
                    decode_color_block(blk + 8, px, 1);
                    uint8_t a[16];
                    decode_alpha_block(blk, a);
                    for (int i = 0; i < 16; i++) px[i][3] = a[i];
                } else if (kind == 6) {
                    uint8_t r[16], g[16];
                    decode_alpha_block(blk, r);
                    decode_alpha_block(blk + 8, g);
                    for (int i = 0; i < 16; i++) {
                        float nx = r[i] / 127.5f - 1, ny = g[i] / 127.5f - 1;
                        float nz = sqrtf(MAX(0.0f, 1 - nx * nx - ny * ny));
                        px[i][0] = r[i], px[i][1] = g[i];
                        px[i][2] = (uint8_t)CLAMP((int)lrintf((nz + 1) * 127.5f), 0, 255);
                        px[i][3] = 255;
                    }
                } else {
                    uint8_t r[16];
                    decode_alpha_block(blk, r);
                    for (int i = 0; i < 16; i++) px[i][0] = px[i][1] = px[i][2] = r[i], px[i][3] = 255;
                }
                for (int i = 0; i < 16; i++) {
                    int x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
                    if (x < w && y < h) memcpy(im.px + ((size_t)y * w + x) * 4, px[i], 4);
                }
            }
    } else {
        uint32_t bpp = le32(d + 88);
        uint32_t rm = le32(d + 92), gm = le32(d + 96), bm = le32(d + 100), am = le32(d + 104);
        if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) {
            snprintf(err, errlen, "unsupported bit count %u", bpp);
            img_free(&im);
            return 0;
        }
        size_t bytes = bpp / 8;
        if ((size_t)w * h * bytes > avail) {
            snprintf(err, errlen, "truncated");
            img_free(&im);
            return 0;
        }
        int lum = (pf_flags & DDPF_LUMINANCE) != 0;
        int alpha_only = (pf_flags & DDPF_ALPHA) && !(pf_flags & (DDPF_RGB | DDPF_LUMINANCE));
        int has_a = (pf_flags & (DDPF_ALPHAPIXELS | DDPF_ALPHA)) && am;
        for (size_t i = 0; i < (size_t)w * h; i++) {
            uint32_t v = 0;
            for (size_t k = 0; k < bytes; k++) v |= (uint32_t)p[i * bytes + k] << (8 * k);
            uint8_t *o = im.px + i * 4;
            if (alpha_only) {
                o[0] = o[1] = o[2] = 255;
                o[3] = extract(v, am);
            } else if (lum) {
                o[0] = o[1] = o[2] = extract(v, rm);
                o[3] = has_a ? extract(v, am) : 255;
            } else {
                o[0] = extract(v, rm);
                o[1] = extract(v, gm);
                o[2] = extract(v, bm);
                o[3] = has_a ? extract(v, am) : 255;
            }
        }
    }
    *out = im;
    return 1;
}

/* ---- encoding ---- */

static uint16_t to565(const float c[3])
{
    int r = CLAMP((int)lrintf(c[0] * 31.0f / 255.0f), 0, 31);
    int g = CLAMP((int)lrintf(c[1] * 63.0f / 255.0f), 0, 63);
    int b = CLAMP((int)lrintf(c[2] * 31.0f / 255.0f), 0, 31);
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void encode_color_block(const uint8_t px[16][4], int allow_transparent, uint8_t out[8])
{
    int transparent = 0;
    float mean[3] = {0, 0, 0};
    int n = 0;
    for (int i = 0; i < 16; i++) {
        if (allow_transparent && px[i][3] < 128) {
            transparent = 1;
            continue;
        }
        for (int k = 0; k < 3; k++) mean[k] += px[i][k];
        n++;
    }
    if (n == 0) {
        /* all transparent: 3-colour mode, every index 3 */
        out[0] = 0, out[1] = 0, out[2] = 0, out[3] = 0;
        out[4] = out[5] = out[6] = out[7] = 0xFF;
        return;
    }
    for (int k = 0; k < 3; k++) mean[k] /= n;
    float cov[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; i++) {
        if (allow_transparent && px[i][3] < 128) continue;
        float d[3] = {px[i][0] - mean[0], px[i][1] - mean[1], px[i][2] - mean[2]};
        cov[0] += d[0] * d[0], cov[1] += d[0] * d[1], cov[2] += d[0] * d[2];
        cov[3] += d[1] * d[1], cov[4] += d[1] * d[2], cov[5] += d[2] * d[2];
    }
    float axis[3] = {1, 1, 1};
    for (int it = 0; it < 8; it++) {
        float x = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        float y = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        float z = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        float l = sqrtf(x * x + y * y + z * z);
        if (l < 1e-6f) break;
        axis[0] = x / l, axis[1] = y / l, axis[2] = z / l;
    }
    float tmin = 1e30f, tmax = -1e30f;
    for (int i = 0; i < 16; i++) {
        if (allow_transparent && px[i][3] < 128) continue;
        float t = (px[i][0] - mean[0]) * axis[0] + (px[i][1] - mean[1]) * axis[1] + (px[i][2] - mean[2]) * axis[2];
        tmin = MIN(tmin, t), tmax = MAX(tmax, t);
    }
    float inset = (tmax - tmin) / 16.0f;
    tmin += inset, tmax -= inset;
    float e0[3], e1[3];
    for (int k = 0; k < 3; k++) {
        e0[k] = mean[k] + axis[k] * tmax;
        e1[k] = mean[k] + axis[k] * tmin;
    }
    uint16_t c0 = to565(e0), c1 = to565(e1);
    int four = !transparent;
    if (four) {
        if (c0 < c1) {
            uint16_t t = c0;
            c0 = c1, c1 = t;
        }
    } else {
        if (c0 > c1) {
            uint16_t t = c0;
            c0 = c1, c1 = t;
        }
    }
    out[0] = (uint8_t)c0, out[1] = (uint8_t)(c0 >> 8), out[2] = (uint8_t)c1, out[3] = (uint8_t)(c1 >> 8);
    uint8_t pal[4][4];
    rgb565(c0, pal[0]);
    rgb565(c1, pal[1]);
    int npal;
    if (four && c0 != c1) {
        for (int k = 0; k < 3; k++) {
            pal[2][k] = (uint8_t)((2 * pal[0][k] + pal[1][k] + 1) / 3);
            pal[3][k] = (uint8_t)((pal[0][k] + 2 * pal[1][k] + 1) / 3);
        }
        npal = 4;
    } else if (four) {
        npal = 1;
    } else {
        for (int k = 0; k < 3; k++) pal[2][k] = (uint8_t)((pal[0][k] + pal[1][k]) / 2);
        npal = 3;
    }
    uint32_t idx = 0;
    for (int i = 0; i < 16; i++) {
        int best = 0;
        if (!four && px[i][3] < 128) {
            best = 3;
        } else {
            int bd = 1 << 30;
            for (int k = 0; k < npal; k++) {
                int dr = px[i][0] - pal[k][0], dg = px[i][1] - pal[k][1], db = px[i][2] - pal[k][2];
                int dd = dr * dr * 3 + dg * dg * 4 + db * db * 2;
                if (dd < bd) bd = dd, best = k;
            }
        }
        idx |= (uint32_t)best << (2 * i);
    }
    out[4] = (uint8_t)idx, out[5] = (uint8_t)(idx >> 8), out[6] = (uint8_t)(idx >> 16), out[7] = (uint8_t)(idx >> 24);
}

static void encode_alpha_block(const uint8_t px[16][4], uint8_t out[8])
{
    uint8_t mn = 255, mx = 0;
    for (int i = 0; i < 16; i++) mn = MIN(mn, px[i][3]), mx = MAX(mx, px[i][3]);
    out[0] = mx, out[1] = mn;
    uint8_t pal[8];
    pal[0] = mx, pal[1] = mn;
    for (int i = 1; i < 7; i++) pal[i + 1] = (uint8_t)(((7 - i) * mx + i * mn + 3) / 7);
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++) {
        int best = 0, bd = 1 << 30;
        if (mx != mn) {
            for (int k = 0; k < 8; k++) {
                int dd = abs(px[i][3] - pal[k]);
                if (dd < bd) bd = dd, best = k;
            }
        }
        bits |= (uint64_t)best << (3 * i);
    }
    for (int i = 0; i < 6; i++) out[2 + i] = (uint8_t)(bits >> (8 * i));
}

static void write_header(Buf *o, int w, int h, int mips, int format)
{
    buf_put(o, "DDS ", 4);
    buf_u32(o, 124);
    uint32_t flags = 0x1 | 0x2 | 0x4 | 0x1000; /* caps height width pixelformat */
    if (mips > 1) flags |= 0x20000;
    uint32_t pitch;
    if (format == DDS_BGRA) {
        flags |= 0x8;
        pitch = (uint32_t)w * 4;
    } else {
        flags |= 0x80000;
        pitch = (uint32_t)(MAX(1, (w + 3) / 4) * MAX(1, (h + 3) / 4) * (format == DDS_DXT1 ? 8 : 16));
    }
    buf_u32(o, flags);
    buf_u32(o, (uint32_t)h);
    buf_u32(o, (uint32_t)w);
    buf_u32(o, pitch);
    buf_u32(o, 0);
    buf_u32(o, (uint32_t)mips);
    buf_zero(o, 44);
    buf_u32(o, 32);
    if (format == DDS_BGRA) {
        buf_u32(o, DDPF_RGB | DDPF_ALPHAPIXELS);
        buf_u32(o, 0);
        buf_u32(o, 32);
        buf_u32(o, 0x00FF0000);
        buf_u32(o, 0x0000FF00);
        buf_u32(o, 0x000000FF);
        buf_u32(o, 0xFF000000);
    } else {
        buf_u32(o, DDPF_FOURCC);
        buf_put(o, format == DDS_DXT1 ? "DXT1" : "DXT5", 4);
        buf_zero(o, 20);
    }
    uint32_t caps = 0x1000;
    if (mips > 1) caps |= 0x8 | 0x400000;
    buf_u32(o, caps);
    buf_zero(o, 16);
}

static void encode_level(const Image *im, int format, Buf *o)
{
    if (format == DDS_BGRA) {
        for (size_t i = 0; i < (size_t)im->w * im->h; i++) {
            const uint8_t *p = im->px + i * 4;
            uint8_t t[4] = {p[2], p[1], p[0], p[3]};
            buf_put(o, t, 4);
        }
        return;
    }
    int bw = (im->w + 3) / 4, bh = (im->h + 3) / 4;
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw; bx++) {
            uint8_t px[16][4];
            for (int i = 0; i < 16; i++) {
                int x = MIN(bx * 4 + (i & 3), im->w - 1), y = MIN(by * 4 + (i >> 2), im->h - 1);
                memcpy(px[i], im->px + ((size_t)y * im->w + x) * 4, 4);
            }
            uint8_t blk[16];
            if (format == DDS_DXT1) {
                encode_color_block(px, 1, blk);
                buf_put(o, blk, 8);
            } else {
                encode_alpha_block(px, blk);
                encode_color_block(px, 0, blk + 8);
                buf_put(o, blk, 16);
            }
        }
}

void dds_encode(const Image *im, int format, int mips, Buf *out)
{
    int maxmips = 1;
    for (int w = im->w, h = im->h; w > 1 || h > 1; w = MAX(1, w / 2), h = MAX(1, h / 2)) maxmips++;
    if (mips <= 0 || mips > maxmips) mips = maxmips;
    write_header(out, im->w, im->h, mips, format);
    Image cur = img_copy(im);
    for (int m = 0; m < mips; m++) {
        encode_level(&cur, format, out);
        if (m + 1 < mips) {
            Image nx = img_half(&cur);
            img_free(&cur);
            cur = nx;
        }
    }
    img_free(&cur);
}
