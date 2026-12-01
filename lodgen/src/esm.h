// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: plugin (.esm/.esp) reading: load order, FormID resolution and the records LOD needs.
#ifndef LODGEN_ESM_H
#define LODGEN_ESM_H

#include "util.h"

#define SIG(a, b, c, d) ((uint32_t)(a) | ((uint32_t)(b) << 8) | ((uint32_t)(c) << 16) | ((uint32_t)(d) << 24))

/* record header flags */
#define REC_ESM 0x00000001u
#define REC_DELETED 0x00000020u
#define REC_HAS_TREE_LOD 0x00000040u
#define REC_PERSISTENT 0x00000400u
#define REC_INIT_DISABLED 0x00000800u
#define REC_VWD 0x00008000u
#define REC_HIGH_PRIORITY_LOD 0x00010000u
#define REC_COMPRESSED 0x00040000u

typedef struct Plugin {
    char *name;
    uint8_t *data;
    size_t len;
    int index;            /* load order index */
    int nmasters;
    int *master_index;    /* load order index of each master */
    uint32_t hdr_flags;
} Plugin;

typedef struct Record {
    uint32_t sig;
    uint32_t flags;
    uint32_t formid;      /* load-order (global) FormID */
    uint32_t size;        /* stored data size */
    const uint8_t *raw;   /* stored data (compressed if flags & REC_COMPRESSED) */
    Plugin *plugin;
} Record;

typedef struct {
    uint32_t sig;
    const uint8_t *p;
    uint32_t len;
} Sub;

/* Iterates subrecords of record data. */
typedef struct {
    const uint8_t *p, *end;
    uint32_t big;   /* pending XXXX size */
} SubIter;

/* Record data, decompressed when needed. Free with rec_data_free. */
typedef struct {
    const uint8_t *p;
    uint32_t len;
    uint8_t *owned;
} RecData;

int rec_data(const Record *r, RecData *out);
void rec_data_free(RecData *d);
void sub_iter_init(SubIter *it, const RecData *d);
int sub_next(SubIter *it, Sub *s);
uint32_t plugin_resolve(const Plugin *p, uint32_t local_formid);

typedef struct Cell {
    uint32_t formid;
    int32_t x, y;
    int has_grid;
    uint8_t data_flags;
    float water_height;
    int has_water_height;
    Record *rec;
    Record *land;
} Cell;

typedef struct World {
    uint32_t formid;
    Record *rec;
    char *edid;
    uint32_t parent;        /* WNAM */
    uint16_t parent_flags;  /* PNAM */
    uint8_t data_flags;     /* DATA */
    float default_land_height, default_water_height;
    float lod_water_height;
    int has_bounds;
    float min_x, min_y, max_x, max_y; /* NAM0/NAM9, world units */
    U32Map cells;           /* cell formid -> Cell* */
    U32Map cell_by_grid;    /* packed grid -> Cell* (built by esm_finish) */
    U32Map refs;            /* ref formid -> Record* (latest override) */
} World;

typedef struct {
    VEC(Plugin *) plugins;
    U32Map forms;           /* global formid -> Record* (base objects, latest override) */
    U32Map worlds;          /* world formid -> World* */
    VEC(World *) world_list;
    U32Map all_refs;        /* ref formid -> Record* across worlds (enable parents) */
    int want_land;
} Esm;

void esm_init(Esm *e);
/* Loads plugins in the given order from data_dir. Missing masters are an error. */
int esm_load(Esm *e, const char *data_dir, char **names, int count);
void esm_finish(Esm *e);
World *esm_world_by_name(Esm *e, const char *edid);
Cell *world_cell_at(World *w, int x, int y);
void esm_free(Esm *e);

/* Parsed pieces */
char *rec_edid(const Record *r);
/* MODL of a base object (malloc'd, game path) or NULL */
char *rec_model(const Record *r);

typedef struct {
    uint32_t base;
    float pos[3], rot[3];
    float scale;
    uint32_t enable_parent;
    uint8_t enable_opposite;
    uint32_t flags;
} RefInfo;
int ref_parse(const Record *r, RefInfo *out);

typedef struct {
    float pos[3], rot[3], scale;
} Placement;
typedef struct {
    uint32_t stat;
    VEC(Placement) places;
} ScolPart;
typedef struct {
    VEC(ScolPart) parts;
} ScolInfo;
int scol_parse(const Record *r, ScolInfo *out);
void scol_free(ScolInfo *s);

typedef struct {
    char *model;         /* SpeedTree file (game path, relative to trees\) */
    char *icon;          /* ICON: leaf texture name (game path) */
    float bb_width, bb_height;
} TreeInfo;
int tree_parse(const Record *r, TreeInfo *out);

/* LAND */
typedef struct {
    uint32_t ltex;       /* 0 = default */
    float opacity[17 * 17];
} LandLayer;
typedef struct {
    int has_heights, has_colors, has_normals;
    float heights[33 * 33];      /* world units, row-major [y][x] */
    uint8_t colors[33 * 33 * 3];
    int8_t normals[33 * 33 * 3];
    /* per quadrant (0 bottom left, 1 bottom right, 2 top left, 3 top right) */
    uint32_t base_tex[4];
    VEC(LandLayer) layers[4];
} LandInfo;
int land_parse(const Record *r, LandInfo *out);
void land_free(LandInfo *l);

#endif
