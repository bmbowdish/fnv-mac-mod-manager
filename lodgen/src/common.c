// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: LOD settings files, cached meshes and textures, output, rectangle packing.
#include "lodgen.h"

#include <stdlib.h>
#include <string.h>

/* Data\LODSettings\<world>.DLODSettings, read by BGSTerrainManager's constructor in this order:
 * int32 minimum level, int32 maximum level, int32 root level, int16 min cell X, min cell Y, max cell X, max cell Y,
 * int32 block level. */
int lodsettings_read(Ctx *c, const char *world, LodSettings *out)
{
    memset(out, 0, sizeof(*out));
    char *path = xprintf("lodsettings\\%s.dlodsettings", world);
    uint8_t *d;
    size_t n;
    int ok = vfs_read(c->vfs, path, &d, &n);
    free(path);
    if (!ok) return 0;
    if (n < 24) {
        free(d);
        return 0;
    }
    out->min_level = (int32_t)le32(d);
    out->max_level = (int32_t)le32(d + 4);
    out->root_level = (int32_t)le32(d + 8);
    out->min_x = (int16_t)le16(d + 12);
    out->min_y = (int16_t)le16(d + 14);
    out->max_x = (int16_t)le16(d + 16);
    out->max_y = (int16_t)le16(d + 18);
    out->block_level = (int32_t)le32(d + 20);
    out->found = 1;
    free(d);
    return 1;
}

int lodsettings_write(Ctx *c, const char *world, const LodSettings *s)
{
    Buf b = {0};
    buf_i32(&b, s->min_level);
    buf_i32(&b, s->max_level);
    buf_i32(&b, s->root_level);
    buf_u16(&b, (uint16_t)s->min_x);
    buf_u16(&b, (uint16_t)s->min_y);
    buf_u16(&b, (uint16_t)s->max_x);
    buf_u16(&b, (uint16_t)s->max_y);
    buf_i32(&b, s->block_level);
    char *path = xprintf("lodsettings\\%s.dlodsettings", world);
    int ok = ctx_write(c, path, b.data, b.len);
    free(path);
    buf_free(&b);
    return ok;
}

void lodsettings_default(World *w, LodSettings *out)
{
    memset(out, 0, sizeof(*out));
    int have = 0;
    int minx = 0, miny = 0, maxx = 0, maxy = 0;
    for (size_t i = 0; i < w->cells.cap; i++) {
        if (!w->cells.used[i]) continue;
        Cell *cell = w->cells.vals[i];
        if (!cell->has_grid) continue;
        if (!have) {
            minx = maxx = cell->x;
            miny = maxy = cell->y;
            have = 1;
        }
        minx = MIN(minx, cell->x), maxx = MAX(maxx, cell->x);
        miny = MIN(miny, cell->y), maxy = MAX(maxy, cell->y);
    }
    if (!have) minx = miny = -16, maxx = maxy = 15;
    int span = MAX(maxx - minx + 1, maxy - miny + 1);
    int root = 32;
    while (root < span) root *= 2;
    out->min_level = 4;
    out->max_level = 32;
    out->root_level = root;
    out->block_level = 8;
    /* the tree starts at the minimum cell; aligning it to the block size keeps blocks on round coordinates */
    out->min_x = (int16_t)(floor_div(minx, 8) * 8);
    out->min_y = (int16_t)(floor_div(miny, 8) * 8);
    if (out->min_x + root <= maxx || out->min_y + root <= maxy) out->root_level = root * 2;
    out->max_x = (int16_t)maxx;
    out->max_y = (int16_t)maxy;
}

static void free_mesh(void *p)
{
    NifMesh *m = p;
    if (!m) return;
    nif_mesh_free(m);
    free(m);
}

static void free_image(void *p)
{
    Image *im = p;
    if (!im) return;
    img_free(im);
    free(im);
}

NifMesh *ctx_mesh(Ctx *c, const char *path)
{
    char *gp = game_path(path);
    if (strmap_has(&c->mesh_cache, gp)) {
        NifMesh *m = strmap_get(&c->mesh_cache, gp);
        free(gp);
        return m;
    }
    uint8_t *d;
    size_t n;
    NifMesh *m = NULL;
    if (vfs_read(c->vfs, gp, &d, &n)) {
        m = xcalloc(1, sizeof(*m));
        char err[256];
        if (!nif_read_mesh(d, n, m, err, sizeof(err))) {
            log_warn("%s: %s", gp, err);
            free(m);
            m = NULL;
        }
        free(d);
    }
    strmap_set(&c->mesh_cache, gp, m);
    free(gp);
    return m;
}

Image *ctx_image(Ctx *c, const char *path)
{
    char *gp = game_path(path);
    if (strmap_has(&c->image_cache, gp)) {
        Image *im = strmap_get(&c->image_cache, gp);
        free(gp);
        return im;
    }
    uint8_t *d;
    size_t n;
    Image *im = NULL;
    if (vfs_read(c->vfs, gp, &d, &n)) {
        im = xcalloc(1, sizeof(*im));
        char err[256];
        if (!dds_decode(d, n, im, err, sizeof(err))) {
            log_warn("%s: %s", gp, err);
            free(im);
            im = NULL;
        }
        free(d);
    }
    strmap_set(&c->image_cache, gp, im);
    free(gp);
    return im;
}

Image *ctx_image_archived(Ctx *c, const char *path)
{
    char *key = xprintf("archived:%s", path);
    char *gp = game_path(key);
    free(key);
    if (strmap_has(&c->image_cache, gp)) {
        Image *im = strmap_get(&c->image_cache, gp);
        free(gp);
        return im;
    }
    uint8_t *d;
    size_t n;
    Image *im = NULL;
    if (vfs_read_archived(c->vfs, path, &d, &n)) {
        im = xcalloc(1, sizeof(*im));
        char err[256];
        if (!dds_decode(d, n, im, err, sizeof(err))) {
            free(im);
            im = NULL;
        }
        free(d);
    }
    strmap_set(&c->image_cache, gp, im);
    free(gp);
    return im;
}

int ctx_write(Ctx *c, const char *gamepath, const void *data, size_t len)
{
    c->files_written++;
    if (c->cfg->dry_run) {
        log_debug("would write %s (%zu bytes)", gamepath, len);
        return 1;
    }
    char *hp = host_path(c->cfg->out_dir, gamepath);
    int ok = write_file(hp, data, len);
    if (!ok) log_warn("could not write %s", hp);
    free(hp);
    return ok;
}

void ctx_free(Ctx *c)
{
    strmap_free(&c->mesh_cache, free_mesh);
    strmap_free(&c->image_cache, free_image);
}

char *lod_model_for(Ctx *c, const char *model)
{
    if (!model || !*model) return NULL;
    char *g = game_path(model);
    const char *rel = g;
    if (strncmp(rel, "meshes\\", 7) == 0) rel += 7;
    size_t l = strlen(rel);
    if (l < 4 || strcmp(rel + l - 4, ".nif") != 0) {
        free(g);
        return NULL;
    }
    char *stem = xstrndup(rel, l - 4);
    char *lod = xprintf("meshes\\%s_lod.nif", stem);
    free(stem);
    free(g);
    if (!vfs_exists(c->vfs, lod)) {
        free(lod);
        return NULL;
    }
    return lod;
}

/* ---- packing ---- */

static const PackRect *g_sort_rects;
static int cmp_height(const void *a, const void *b)
{
    const PackRect *ra = &g_sort_rects[*(const int *)a], *rb = &g_sort_rects[*(const int *)b];
    if (ra->h != rb->h) return rb->h - ra->h;
    if (ra->w != rb->w) return rb->w - ra->w;
    return *(const int *)a - *(const int *)b;
}

int pack_rects(PackRect *r, int n, int area_w, int area_h)
{
    int *order = xmalloc(sizeof(int) * (n ? n : 1));
    for (int i = 0; i < n; i++) order[i] = i;
    g_sort_rects = r;
    qsort(order, (size_t)n, sizeof(int), cmp_height);
    int x = 0, y = 0, shelf_h = 0, ok = 1;
    for (int k = 0; k < n; k++) {
        PackRect *p = &r[order[k]];
        if (p->w > area_w || p->h > area_h) {
            ok = 0;
            break;
        }
        if (x + p->w > area_w) {
            y += shelf_h;
            x = 0;
            shelf_h = 0;
        }
        if (y + p->h > area_h) {
            ok = 0;
            break;
        }
        p->x = x;
        p->y = y;
        x += p->w;
        shelf_h = MAX(shelf_h, p->h);
    }
    free(order);
    return ok;
}
