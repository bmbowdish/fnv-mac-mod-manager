// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: NIF (Gamebryo 20.2.0.7) reading of the geometry LOD needs, and writing of LOD blocks.
#ifndef LODGEN_NIF_H
#define LODGEN_NIF_H

#include "util.h"

/* One drawable piece of a model, already moved into the model's space (node transforms applied). */
typedef struct {
    int nverts;
    Vec3 *pos;
    Vec3 *nrm;          /* may be NULL */
    float *uv;          /* 2 per vertex, may be NULL */
    uint8_t *col;       /* RGBA per vertex, may be NULL */
    int ntris;
    uint32_t *tri;
    char *tex_diffuse;  /* game path, may be NULL */
    char *tex_normal;   /* game path, may be NULL */
    int alpha_test, alpha_blend;
    uint8_t alpha_ref;
    int double_sided;
    float uv_off[2], uv_scale[2];
    char *name;
} NifShape;

typedef struct {
    VEC(NifShape) shapes;
    uint32_t version, user, bsver;
} NifMesh;

/* Reads every visible triangle shape of a NIF (FO3/FNV 20.2.0.7 user 11 BS 34, and Skyrim LE BS 83 sources).
 * Returns 1 on success; err gets a reason on failure. */
int nif_read_mesh(const uint8_t *data, size_t len, NifMesh *out, char *err, size_t errlen);
void nif_mesh_free(NifMesh *m);
/* Prints the block structure (inspect command). */
int nif_dump(const uint8_t *data, size_t len, FILE *f);

/* ---- writing ---- */

typedef struct {
    /* geometry, world space */
    int nverts;
    const Vec3 *pos;
    const Vec3 *nrm;        /* may be NULL */
    const float *uv;        /* may be NULL */
    const uint8_t *col;     /* may be NULL */
    int ntris;
    const uint16_t *tri;
    /* segments (BSSegmentedTriShape); nsegments == 0 writes a plain NiTriShape */
    int nsegments;
    const uint32_t *seg_first_tri;
    const uint32_t *seg_num_tris;
    /* shader */
    const char *tex[6];     /* texture set slots, NULL for empty */
    uint32_t shader_flags1, shader_flags2;
    const char *name;
    /* An object LOD block as the game's own are (and as BGSDistantObjectBlock expects: it asks the root for its
       multi-bound): the root a BSMultiBoundNode with a world-space box, the shape placed at the block's origin with
       its vertices relative to it, nothing named. Set on the first shape; origin is the block's corner. */
    int lod_block;
    Vec3 origin;
} NifOutShape;

/* Writes root NiNode named root_name with the shapes as children. Returns a malloc'd buffer. */
int nif_write_lod(const char *root_name, const NifOutShape *shapes, int nshapes, Buf *out);

#endif
