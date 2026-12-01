// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: RGBA images, DDS reading (DXT1/3/5, ATI2, uncompressed) and writing (DXT1/DXT5/BGRA with mipmaps).
#ifndef LODGEN_IMAGE_H
#define LODGEN_IMAGE_H

#include "util.h"

typedef struct {
    int w, h;
    uint8_t *px; /* RGBA, row 0 at the top */
} Image;

Image img_new(int w, int h);
void img_free(Image *im);
Image img_copy(const Image *src);
void img_fill(Image *im, uint8_t r, uint8_t g, uint8_t b, uint8_t a);
/* Resizes with a box filter when shrinking and bilinear filtering when growing. */
Image img_resize(const Image *src, int w, int h);
/* Halves the image (one mip step), each side at least 1. */
Image img_half(const Image *src);
void img_blit(Image *dst, const Image *src, int x, int y);
/* Bilinear sample with wrapping, u/v in texture space (0..1 covers the image once). Output RGBA floats 0..255. */
void img_sample_wrap(const Image *im, float u, float v, float out[4]);
int img_has_alpha(const Image *im);

/* Decodes the top mip of a DDS. */
int dds_decode(const uint8_t *data, size_t len, Image *out, char *err, size_t errlen);
/* Reads the size and format of a DDS without decoding it. */
int dds_info(const uint8_t *data, size_t len, int *w, int *h, char fourcc[5], int *mips);

enum { DDS_DXT1, DDS_DXT5, DDS_BGRA };
/* Encodes with a full mip chain. */
void dds_encode(const Image *im, int format, int mips, Buf *out);

#endif
