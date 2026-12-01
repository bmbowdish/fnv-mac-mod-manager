// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: settings and the pieces shared by the object, tree and terrain generators.
#ifndef LODGEN_LODGEN_H
#define LODGEN_LODGEN_H

#include "esm.h"
#include "image.h"
#include "nif.h"
#include "util.h"
#include "vfs.h"

typedef struct {
    const char *data_dir;
    const char *out_dir;
    StrVec worlds;          /* editor IDs; empty = every world with LOD settings or references */
    int do_objects, do_trees, do_terrain;
    int require_vwd;        /* only references or bases flagged Visible When Distant */
    int high_all;           /* put every LOD object in the .High. blocks too */
    int double_sided;       /* duplicate faces of double-sided sources */
    int atlas_size;         /* objects atlas side, pixels */
    int max_tex;            /* largest side a source texture keeps in the atlas */
    int max_repeat;         /* how many times a tiling texture may repeat inside its atlas cell */
    int tree_atlas_size;
    int terrain_tex;        /* terrain diffuse/normal size per chunk */
    int terrain_quads;      /* terrain mesh quads per chunk side */
    int dds_format;         /* DDS_DXT1/DDS_DXT5/DDS_BGRA for diffuse */
    int block_level;        /* 0 = from DLODSettings, else forced */
    int tree_level;         /* 0 = block level */
    int write_settings;     /* write LODSettings\<world>.DLODSettings when the game has none */
    int dry_run;
} Config;

/* The quadtree a world's LOD is laid out on (Data\LODSettings\<world>.DLODSettings). */
typedef struct {
    int found;              /* read from the game's files */
    int32_t min_level, max_level, root_level, block_level;
    int16_t min_x, min_y, max_x, max_y;
} LodSettings;

typedef struct {
    Config *cfg;
    Vfs *vfs;
    Esm *esm;
    StrMap mesh_cache;      /* game path -> NifMesh* (NULL entry: unreadable) */
    StrMap image_cache;     /* game path -> Image* */
    int files_written;
} Ctx;

int lodsettings_read(Ctx *c, const char *world, LodSettings *out);
void lodsettings_default(World *w, LodSettings *out);
int lodsettings_write(Ctx *c, const char *world, const LodSettings *s);

NifMesh *ctx_mesh(Ctx *c, const char *path);
/* Loads and decodes a texture; NULL when missing. Cached. */
Image *ctx_image(Ctx *c, const char *path);
/* The archives' copy of a texture a loose file replaces (NULL when it is not replaced or can't be read). */
Image *ctx_image_archived(Ctx *c, const char *path);
int ctx_write(Ctx *c, const char *gamepath, const void *data, size_t len);
void ctx_free(Ctx *c);

/* "meshes\x\y.nif" -> "meshes\x\y_lod.nif" for a base object's model; NULL when the model has none. */
char *lod_model_for(Ctx *c, const char *model);

int gen_objects(Ctx *c, World *w, const LodSettings *ls);
int gen_trees(Ctx *c, World *w, const LodSettings *ls);
int gen_terrain(Ctx *c, World *w, const LodSettings *ls);

/* Packs rectangles into a w x h area (shelves). Returns 1 when all fit. */
typedef struct {
    int w, h;   /* in */
    int x, y;   /* out */
} PackRect;
int pack_rects(PackRect *r, int n, int area_w, int area_h);

static inline int floor_div(int a, int b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); }

#endif
