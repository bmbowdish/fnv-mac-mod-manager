// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: object LOD. References whose base object has a <model>_lod.nif are merged, per block of cells, into one
// BSSegmentedTriShape (one segment per cell, so the game can hide the LOD of loaded cells) textured from one atlas per
// world, written where BGSDistantObjectBlock loads them:
//   Meshes\Landscape\LOD\<world>\Blocks\<world>.Level<L>.X<x>.Y<y>.NIF        near ring: every LOD object
//   Meshes\Landscape\LOD\<world>\Blocks\<world>.Level<L>.High.X<x>.Y<y>.NIF   far ring: High Priority LOD objects
//   Textures\Landscape\LOD\<world>\Blocks\<world>.Buildings.dds / Buildings_n.dds
#include "lodgen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define GUTTER 4

typedef struct {
    int entry;          /* atlas entry */
    float su, sv;       /* whole-number shift that moves the shape's UVs to start in [0,1) */
    int span_u, span_v; /* repeats the shape needs */
} ShapeUV;

typedef struct {
    NifMesh *mesh;
    ShapeUV *uv;
    float radius;       /* model-space bound radius */
} MeshInfo;

typedef struct {
    MeshInfo *mi;
    Xform xf;
    int high;
    int cell_x, cell_y;
    float radius;
    uint32_t refid;
} Inst;

typedef struct {
    char *diffuse, *normal;
    int span_u, span_v;
    int tiles_u, tiles_v;
    int inner_w, inner_h; /* size of the tiled image in the atlas */
    PackRect rect;        /* with gutter */
} Entry;

typedef struct {
    Ctx *c;
    World *w;
    const LodSettings *ls;
    StrMap meshes;        /* lod path -> MeshInfo* */
    StrMap entry_index;   /* diffuse path -> index+1 */
    VEC(Entry) entries;
    VEC(Inst) insts;
    int atlas_w, atlas_h;
    int any_alpha, any_color;
} ObjGen;

int ref_enabled(Esm *e, const RefInfo *ri, int depth);

int ref_enabled(Esm *e, const RefInfo *ri, int depth)
{
    if (ri->flags & (REC_DELETED | REC_INIT_DISABLED)) return 0;
    if (!ri->enable_parent || depth > 8) return 1;
    Record *pr = u32map_get(&e->all_refs, ri->enable_parent);
    if (!pr) return 1;
    RefInfo pi;
    int parent_on;
    if (ref_parse(pr, &pi))
        parent_on = ref_enabled(e, &pi, depth + 1);
    else
        parent_on = !(pr->flags & (REC_DELETED | REC_INIT_DISABLED));
    return ri->enable_opposite ? !parent_on : parent_on;
}

static int entry_for(ObjGen *g, const char *diffuse, const char *normal)
{
    const char *key = diffuse ? diffuse : "<none>";
    intptr_t idx = (intptr_t)strmap_get(&g->entry_index, key);
    if (idx) return (int)idx - 1;
    Entry e;
    memset(&e, 0, sizeof(e));
    e.diffuse = diffuse ? xstrdup(diffuse) : NULL;
    if (normal) {
        e.normal = xstrdup(normal);
    } else if (diffuse && str_iendswith(diffuse, ".dds")) {
        char *stem = xstrndup(diffuse, strlen(diffuse) - 4);
        e.normal = xprintf("%s_n.dds", stem);
        free(stem);
    }
    e.span_u = e.span_v = 1;
    VEC_PUSH(g->entries, e);
    strmap_set(&g->entry_index, key, (void *)(intptr_t)g->entries.n);
    return (int)g->entries.n - 1;
}

static MeshInfo *mesh_info(ObjGen *g, const char *lodpath)
{
    if (strmap_has(&g->meshes, lodpath)) return strmap_get(&g->meshes, lodpath);
    NifMesh *m = ctx_mesh(g->c, lodpath);
    MeshInfo *mi = NULL;
    if (m && m->shapes.n) {
        mi = xcalloc(1, sizeof(*mi));
        mi->mesh = m;
        mi->uv = xcalloc(m->shapes.n, sizeof(ShapeUV));
        float r2 = 0;
        for (size_t s = 0; s < m->shapes.n; s++) {
            NifShape *sh = &m->shapes.a[s];
            ShapeUV *su = &mi->uv[s];
            su->entry = entry_for(g, sh->tex_diffuse, sh->tex_normal);
            if (sh->alpha_test || sh->alpha_blend) g->any_alpha = 1;
            if (sh->col) g->any_color = 1;
            for (int k = 0; k < sh->nverts; k++) {
                float d = sh->pos[k].x * sh->pos[k].x + sh->pos[k].y * sh->pos[k].y + sh->pos[k].z * sh->pos[k].z;
                if (d > r2) r2 = d;
            }
            float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
            if (sh->uv) {
                for (int k = 0; k < sh->nverts; k++) {
                    float u = sh->uv[k * 2] * sh->uv_scale[0] + sh->uv_off[0];
                    float v = sh->uv[k * 2 + 1] * sh->uv_scale[1] + sh->uv_off[1];
                    umin = MIN(umin, u), umax = MAX(umax, u), vmin = MIN(vmin, v), vmax = MAX(vmax, v);
                }
            } else {
                umin = vmin = 0, umax = vmax = 1;
            }
            /* a tiny overshoot past a whole number is rounding, not a repeat */
            su->su = -floorf(umin + 1e-3f);
            su->sv = -floorf(vmin + 1e-3f);
            su->span_u = MAX(1, (int)ceilf(umax + su->su - 1e-3f));
            su->span_v = MAX(1, (int)ceilf(vmax + su->sv - 1e-3f));
            Entry *e = &g->entries.a[su->entry];
            e->span_u = MAX(e->span_u, su->span_u);
            e->span_v = MAX(e->span_v, su->span_v);
        }
        mi->radius = sqrtf(r2);
    }
    strmap_set(&g->meshes, lodpath, mi);
    return mi;
}

static void add_instance(ObjGen *g, const char *lodpath, const Xform *xf, int high, uint32_t refid)
{
    MeshInfo *mi = mesh_info(g, lodpath);
    if (!mi) return;
    Inst in;
    in.mi = mi;
    in.xf = *xf;
    in.high = high;
    in.radius = mi->radius * xf->s;
    in.refid = refid;
    in.cell_x = (int)floorf(xf->t.x / 4096.0f);
    in.cell_y = (int)floorf(xf->t.y / 4096.0f);
    VEC_PUSH(g->insts, in);
}

static Xform placement_xform(const float pos[3], const float rot[3], float scale)
{
    Xform x;
    x.r = mat3_from_euler_xyz(rot[0], rot[1], rot[2]);
    x.t.x = pos[0], x.t.y = pos[1], x.t.z = pos[2];
    x.s = scale > 0 ? scale : 1.0f;
    return x;
}

static void collect(ObjGen *g)
{
    Esm *e = g->c->esm;
    int skipped_no_lod = 0, skipped_vwd = 0;
    for (size_t i = 0; i < g->w->refs.cap; i++) {
        if (!g->w->refs.used[i]) continue;
        Record *r = g->w->refs.vals[i];
        RefInfo ri;
        if (!ref_parse(r, &ri)) continue;
        if (!ref_enabled(e, &ri, 0)) continue;
        Record *base = u32map_get(&e->forms, ri.base);
        if (!base) continue;
        if (base->sig == SIG('T', 'R', 'E', 'E') || base->sig == SIG('L', 'T', 'E', 'X') ||
            base->sig == SIG('T', 'X', 'S', 'T') || base->sig == SIG('W', 'A', 'T', 'R'))
            continue;
        if (base->flags & REC_DELETED) continue;
        /* visible when distant on the reference or its base; "Has Tree LOD" bases are LOD objects too */
        int vwd = (ri.flags & REC_VWD) || (base->flags & (REC_VWD | REC_HAS_TREE_LOD));
        if (g->c->cfg->require_vwd && !vwd) {
            skipped_vwd++;
            continue;
        }
        int high = (ri.flags & REC_HIGH_PRIORITY_LOD) != 0;
        Xform xf = placement_xform(ri.pos, ri.rot, ri.scale);
        char *model = rec_model(base);
        char *lod = lod_model_for(g->c, model);
        free(model);
        if (lod) {
            add_instance(g, lod, &xf, high, r->formid);
            free(lod);
            continue;
        }
        if (base->sig == SIG('S', 'C', 'O', 'L')) {
            /* a collection without its own LOD model: the LOD models of its parts, where they are placed */
            ScolInfo si;
            int added = 0;
            if (scol_parse(base, &si)) {
                for (size_t p = 0; p < si.parts.n; p++) {
                    Record *part = u32map_get(&e->forms, si.parts.a[p].stat);
                    if (!part) continue;
                    char *pm = rec_model(part);
                    char *plod = lod_model_for(g->c, pm);
                    free(pm);
                    if (!plod) continue;
                    for (size_t k = 0; k < si.parts.a[p].places.n; k++) {
                        Placement *pl = &si.parts.a[p].places.a[k];
                        Xform local = placement_xform(pl->pos, pl->rot, pl->scale);
                        Xform world = xform_compose(&xf, &local);
                        add_instance(g, plod, &world, high, r->formid);
                        added++;
                    }
                    free(plod);
                }
                scol_free(&si);
            }
            if (added) continue;
        }
        if (vwd) skipped_no_lod++;
    }
    log_info("  %zu LOD objects (%d visible-when-distant references have no LOD model%s)", g->insts.n, skipped_no_lod,
             g->c->cfg->require_vwd ? "" : "");
    if (skipped_vwd) log_debug("  %d references skipped: not visible when distant", skipped_vwd);
}

/* ---- atlas ---- */

static Image tile_image(const Image *src, int tu, int tv, int w, int h)
{
    /* the texture repeated tu x tv times, scaled to w x h */
    Image big = img_new(src->w * tu, src->h * tv);
    for (int y = 0; y < tv; y++)
        for (int x = 0; x < tu; x++) img_blit(&big, src, x * src->w, y * src->h);
    if (big.w == w && big.h == h) return big;
    Image r = img_resize(&big, w, h);
    img_free(&big);
    return r;
}

/* Copies img into the atlas at (x, y) with a wrapping border of GUTTER pixels. */
static void blit_gutter(Image *atlas, const Image *img, int x, int y, int gutter)
{
    for (int r = -gutter; r < img->h + gutter; r++) {
        int sy = ((r % img->h) + img->h) % img->h;
        int dy = y + gutter + r;
        if (dy < 0 || dy >= atlas->h) continue;
        for (int c = -gutter; c < img->w + gutter; c++) {
            int sx = ((c % img->w) + img->w) % img->w;
            int dx = x + gutter + c;
            if (dx < 0 || dx >= atlas->w) continue;
            memcpy(atlas->px + ((size_t)dy * atlas->w + dx) * 4, img->px + ((size_t)sy * img->w + sx) * 4, 4);
        }
    }
}

/* A colour texture that is really a normal map: nearly all of it the flat blue of one (some retexture packs ship
   a normal map under a LOD colour texture's name, which the game's own pre-made atlas hides). */
static int looks_like_normal_map(const Image *im)
{
    if (!im || im->w < 4 || im->h < 4) return 0;
    long n = 0, flat = 0;
    for (int y = 0; y < im->h; y += MAX(1, im->h / 32))
        for (int x = 0; x < im->w; x += MAX(1, im->w / 32)) {
            const uint8_t *p = im->px + ((size_t)y * im->w + x) * 4;
            n++;
            if (p[2] > 200 && abs((int)p[0] - 128) < 48 && abs((int)p[1] - 128) < 48) flat++;
        }
    return n > 0 && flat * 100 >= n * 90;
}

/* The colour texture of an atlas entry: the file the game would use, unless a loose one is a normal map by
   mistake and the archives have the real one. */
static Image *entry_diffuse(ObjGen *g, const Entry *e)
{
    if (!e->diffuse) return NULL;
    Image *im = ctx_image(g->c, e->diffuse);
    if (im && looks_like_normal_map(im)) {
        Image *under = ctx_image_archived(g->c, e->diffuse);
        if (under && !looks_like_normal_map(under)) {
            static StrMap said;
            if (!strmap_has(&said, e->diffuse)) {
                strmap_set(&said, e->diffuse, (void *)1);
                log_warn("%s (loose) is a normal map, not a colour texture: the game's own is used instead",
                         e->diffuse);
            }
            return under;
        }
    }
    return im;
}

static int build_atlas(ObjGen *g)
{
    Config *cfg = g->c->cfg;
    int n = (int)g->entries.n;
    if (!n) return 1;
    /* base sizes: the source texture, no larger than max_tex, times the repeats it needs */
    int *bw = xmalloc(sizeof(int) * n), *bh = xmalloc(sizeof(int) * n);
    for (int i = 0; i < n; i++) {
        Entry *e = &g->entries.a[i];
        Image *im = entry_diffuse(g, e);
        if (e->diffuse && !im) log_warn("texture %s is missing; its LOD is drawn grey", e->diffuse);
        if (e->diffuse && im)
            log_debug("  atlas source %s (%dx%d, from %s)", e->diffuse, im->w, im->h, vfs_origin(g->c->vfs, e->diffuse));
        int w = im ? im->w : 16, h = im ? im->h : 16;
        while (w > cfg->max_tex || h > cfg->max_tex) w = MAX(1, w / 2), h = MAX(1, h / 2);
        e->tiles_u = MIN(e->span_u, cfg->max_repeat);
        e->tiles_v = MIN(e->span_v, cfg->max_repeat);
        bw[i] = w * e->tiles_u;
        bh[i] = h * e->tiles_v;
        /* a repeated texture shares the space of one: keep each repeat at most max_tex/2 */
        while ((bw[i] > cfg->max_tex * 2 || bh[i] > cfg->max_tex * 2) && bw[i] > 8 && bh[i] > 8)
            bw[i] /= 2, bh[i] /= 2;
    }
    int shrink = 0, ok = 0;
    PackRect *rects = xmalloc(sizeof(PackRect) * n);
    int side = cfg->atlas_size;
    for (; shrink < 12 && !ok; shrink++) {
        for (int i = 0; i < n; i++) {
            Entry *e = &g->entries.a[i];
            e->inner_w = MAX(4, bw[i] >> shrink);
            e->inner_h = MAX(4, bh[i] >> shrink);
            rects[i].w = e->inner_w + 2 * GUTTER;
            rects[i].h = e->inner_h + 2 * GUTTER;
        }
        /* the smallest square that holds everything at this size */
        for (side = 256; side <= cfg->atlas_size && !ok; side *= 2) ok = pack_rects(rects, n, side, side);
        side /= 2;
    }
    if (!ok) {
        log_warn("textures do not fit a %dx%d atlas", cfg->atlas_size, cfg->atlas_size);
        free(rects), free(bw), free(bh);
        return 0;
    }
    if (shrink > 1) log_info("  atlas: textures scaled down %dx to fit", 1 << (shrink - 1));
    /* the smallest height that holds everything, as a power of two */
    int used_h = 0;
    for (int i = 0; i < n; i++) used_h = MAX(used_h, rects[i].y + rects[i].h);
    int ah = 64;
    while (ah < used_h) ah *= 2;
    g->atlas_w = side;
    g->atlas_h = MIN(ah, side);
    for (int i = 0; i < n; i++) g->entries.a[i].rect = rects[i];
    free(rects), free(bw), free(bh);
    return 1;
}

static int write_atlas(ObjGen *g)
{
    const char *ws = g->w->edid;
    Image diff = img_new(g->atlas_w, g->atlas_h), norm = img_new(g->atlas_w, g->atlas_h);
    img_fill(&diff, 128, 128, 128, 255);
    img_fill(&norm, 128, 128, 255, 0);
    for (size_t i = 0; i < g->entries.n; i++) {
        Entry *e = &g->entries.a[i];
        Image *src = entry_diffuse(g, e);
        Image tile;
        if (src) {
            tile = tile_image(src, e->tiles_u, e->tiles_v, e->inner_w, e->inner_h);
        } else {
            tile = img_new(e->inner_w, e->inner_h);
            img_fill(&tile, 128, 128, 128, 255);
        }
        blit_gutter(&diff, &tile, e->rect.x, e->rect.y, GUTTER);
        img_free(&tile);
        Image *nsrc = e->normal ? ctx_image(g->c, e->normal) : NULL;
        if (nsrc) {
            tile = tile_image(nsrc, e->tiles_u, e->tiles_v, e->inner_w, e->inner_h);
        } else {
            tile = img_new(e->inner_w, e->inner_h);
            img_fill(&tile, 128, 128, 255, 0);
        }
        blit_gutter(&norm, &tile, e->rect.x, e->rect.y, GUTTER);
        img_free(&tile);
    }
    int fmt = g->c->cfg->dds_format;
    if (fmt == DDS_DXT1 && img_has_alpha(&diff)) fmt = DDS_DXT5;
    Buf b = {0};
    dds_encode(&diff, fmt, 0, &b);
    char *p = xprintf("textures\\landscape\\lod\\%s\\blocks\\%s.buildings.dds", ws, ws);
    str_lower(p);
    int ok = ctx_write(g->c, p, b.data, b.len);
    free(p);
    buf_free(&b);
    dds_encode(&norm, g->c->cfg->dds_format == DDS_BGRA ? DDS_BGRA : DDS_DXT5, 0, &b);
    p = xprintf("textures\\landscape\\lod\\%s\\blocks\\%s.buildings_n.dds", ws, ws);
    str_lower(p);
    ok &= ctx_write(g->c, p, b.data, b.len);
    free(p);
    buf_free(&b);
    img_free(&diff);
    img_free(&norm);
    return ok;
}

/* ---- blocks ---- */

typedef struct {
    VEC(Vec3) pos;
    VEC(Vec3) nrm;
    VEC(float) uv;
    VEC(uint8_t) col;
    VEC(uint16_t) tri;
} Geo;

static void geo_free(Geo *g)
{
    VEC_FREE(g->pos);
    VEC_FREE(g->nrm);
    VEC_FREE(g->uv);
    VEC_FREE(g->col);
    VEC_FREE(g->tri);
}

static size_t inst_cost_verts(const Inst *in, int dbl)
{
    size_t n = 0;
    for (size_t s = 0; s < in->mi->mesh->shapes.n; s++) {
        const NifShape *sh = &in->mi->mesh->shapes.a[s];
        n += (size_t)sh->nverts * ((dbl && sh->double_sided) ? 2 : 1);
    }
    return n;
}

static size_t inst_cost_tris(const Inst *in, int dbl)
{
    size_t n = 0;
    for (size_t s = 0; s < in->mi->mesh->shapes.n; s++) {
        const NifShape *sh = &in->mi->mesh->shapes.a[s];
        n += (size_t)sh->ntris * ((dbl && sh->double_sided) ? 2 : 1);
    }
    return n;
}

static void emit_instance(ObjGen *g, Geo *geo, const Inst *in, int dbl)
{
    for (size_t s = 0; s < in->mi->mesh->shapes.n; s++) {
        const NifShape *sh = &in->mi->mesh->shapes.a[s];
        const ShapeUV *su = &in->mi->uv[s];
        const Entry *e = &g->entries.a[su->entry];
        int passes = (dbl && sh->double_sided) ? 2 : 1;
        /* normals: from the source, else from the faces */
        Vec3 *fn = NULL;
        if (!sh->nrm) {
            fn = xcalloc((size_t)sh->nverts, sizeof(Vec3));
            for (int t = 0; t < sh->ntris; t++) {
                Vec3 a = sh->pos[sh->tri[t * 3]], b = sh->pos[sh->tri[t * 3 + 1]], c = sh->pos[sh->tri[t * 3 + 2]];
                Vec3 u = {b.x - a.x, b.y - a.y, b.z - a.z}, v = {c.x - a.x, c.y - a.y, c.z - a.z};
                Vec3 n = {u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
                for (int k = 0; k < 3; k++) {
                    Vec3 *d = &fn[sh->tri[t * 3 + k]];
                    d->x += n.x, d->y += n.y, d->z += n.z;
                }
            }
            for (int k = 0; k < sh->nverts; k++) fn[k] = vec3_norm(fn[k]);
        }
        float x0 = (float)(e->rect.x + GUTTER) / g->atlas_w, y0 = (float)(e->rect.y + GUTTER) / g->atlas_h;
        float sx = (float)e->inner_w / g->atlas_w, sy = (float)e->inner_h / g->atlas_h;
        for (int pass = 0; pass < passes; pass++) {
            size_t base = geo->pos.n;
            for (int k = 0; k < sh->nverts; k++) {
                Vec3 p = xform_point(&in->xf, sh->pos[k]);
                Vec3 nn = xform_dir(&in->xf, sh->nrm ? sh->nrm[k] : fn[k]);
                if (pass) nn.x = -nn.x, nn.y = -nn.y, nn.z = -nn.z;
                VEC_PUSH(geo->pos, p);
                VEC_PUSH(geo->nrm, nn);
                float u = 0, v = 0;
                if (sh->uv) {
                    u = sh->uv[k * 2] * sh->uv_scale[0] + sh->uv_off[0] + su->su;
                    v = sh->uv[k * 2 + 1] * sh->uv_scale[1] + sh->uv_off[1] + su->sv;
                }
                u = CLAMP(u, 0.0f, (float)e->tiles_u) / e->tiles_u;
                v = CLAMP(v, 0.0f, (float)e->tiles_v) / e->tiles_v;
                VEC_PUSH(geo->uv, x0 + u * sx);
                VEC_PUSH(geo->uv, y0 + v * sy);
                if (g->any_color) {
                    for (int ch = 0; ch < 4; ch++) VEC_PUSH(geo->col, sh->col ? sh->col[k * 4 + ch] : (uint8_t)255);
                }
            }
            for (int t = 0; t < sh->ntris; t++) {
                uint32_t a = sh->tri[t * 3], b = sh->tri[t * 3 + 1], c = sh->tri[t * 3 + 2];
                if (pass) {
                    uint32_t tmp = b;
                    b = c, c = tmp;
                }
                VEC_PUSH(geo->tri, (uint16_t)(base + a));
                VEC_PUSH(geo->tri, (uint16_t)(base + b));
                VEC_PUSH(geo->tri, (uint16_t)(base + c));
            }
        }
        free(fn);
    }
}

static int cmp_radius_desc(const void *a, const void *b)
{
    float ra = (*(Inst *const *)a)->radius, rb = (*(Inst *const *)b)->radius;
    return (ra < rb) - (ra > rb);
}

/* Writes one block file. members: the instances in it. Returns 1 if something was written. */
static int write_block(ObjGen *g, int bx, int by, Inst **members, size_t nm, int high)
{
    const LodSettings *ls = g->ls;
    int L = ls->block_level;
    int dbl = g->c->cfg->double_sided;
    const char *ws = g->w->edid;
    char *path = high ? xprintf("meshes\\landscape\\lod\\%s\\blocks\\%s.level%d.high.x%d.y%d.nif", ws, ws, L, bx, by)
                      : xprintf("meshes\\landscape\\lod\\%s\\blocks\\%s.level%d.x%d.y%d.nif", ws, ws, L, bx, by);
    str_lower(path);
    /* keep within the 16-bit vertex and triangle counts: the biggest objects first, then as many as fit */
    Inst **sel = xmalloc(sizeof(Inst *) * (nm ? nm : 1));
    if (nm) memcpy(sel, members, sizeof(Inst *) * nm);
    qsort(sel, nm, sizeof(Inst *), cmp_radius_desc);
    size_t vcount = 0, tcount = 0, kept = 0, dropped = 0;
    for (size_t i = 0; i < nm; i++) {
        size_t v = inst_cost_verts(sel[i], dbl), t = inst_cost_tris(sel[i], dbl);
        if (vcount + v > 65535 || tcount + t > 65535) {
            dropped++;
            continue;
        }
        vcount += v, tcount += t;
        sel[kept++] = sel[i];
    }
    if (dropped)
        log_warn("block %d,%d%s: %zu of %zu objects left out (65535 vertex/triangle limit of one shape)", bx, by,
                 high ? " (high)" : "", dropped, nm);
    /* segments: one per cell, index = (cell x - block x) * L + (cell y - block y) */
    int nseg = L * L;
    Geo geo;
    memset(&geo, 0, sizeof(geo));
    uint32_t *seg_first = xcalloc((size_t)nseg, sizeof(uint32_t)), *seg_num = xcalloc((size_t)nseg, sizeof(uint32_t));
    for (int s = 0; s < nseg; s++) {
        seg_first[s] = (uint32_t)(geo.tri.n / 3);
        for (size_t i = 0; i < kept; i++) {
            Inst *in = sel[i];
            int seg = (in->cell_x - bx) * L + (in->cell_y - by);
            if (seg != s) continue;
            emit_instance(g, &geo, in, dbl);
        }
        seg_num[s] = (uint32_t)(geo.tri.n / 3) - seg_first[s];
    }
    int wrote = 0;
    if (geo.tri.n == 0) {
        /* nothing here; if the game already has a block at this place, replace it with an empty one */
        if (vfs_exists(g->c->vfs, path)) {
            Vec3 p[3] = {{bx * 4096.0f, by * 4096.0f, -30000.0f}, {bx * 4096.0f, by * 4096.0f, -30000.0f}, {bx * 4096.0f, by * 4096.0f, -30000.0f}};
            for (int k = 0; k < 3; k++) VEC_PUSH(geo.pos, p[k]);
            for (int k = 0; k < 3; k++) {
                Vec3 up = {0, 0, 1};
                VEC_PUSH(geo.nrm, up);
                VEC_PUSH(geo.uv, 0.0f);
                VEC_PUSH(geo.uv, 0.0f);
                if (g->any_color)
                    for (int ch = 0; ch < 4; ch++) VEC_PUSH(geo.col, (uint8_t)255);
                VEC_PUSH(geo.tri, (uint16_t)k);
            }
            seg_num[0] = 1;
            for (int s = 1; s < nseg; s++) seg_first[s] = 1;
        } else {
            goto done;
        }
    }
    {
        /* the paths as the game's own blocks give them, from the Data folder */
        char *dtex = xprintf("Data\\Textures\\Landscape\\LOD\\%s\\Blocks\\%s.Buildings.dds", ws, ws);
        char *ntex = xprintf("Data\\Textures\\Landscape\\LOD\\%s\\Blocks\\%s.Buildings_n.dds", ws, ws);
        char *name = xprintf("%s.Level%d.%sX%d.Y%d", ws, L, high ? "High." : "", bx, by);
        NifOutShape sh;
        memset(&sh, 0, sizeof(sh));
        sh.nverts = (int)geo.pos.n;
        sh.pos = geo.pos.a;
        sh.nrm = geo.nrm.a;
        sh.uv = geo.uv.a;
        sh.col = NULL; /* the game's blocks carry no vertex colours */
        sh.ntris = (int)(geo.tri.n / 3);
        sh.tri = geo.tri.a;
        sh.nsegments = nseg;
        sh.seg_first_tri = seg_first;
        sh.seg_num_tris = seg_num;
        sh.tex[0] = dtex;
        sh.tex[1] = ntex;
        /* the flags of the game's own blocks (it sets the LOD ones itself when it loads a block) */
        sh.shader_flags1 = 0x2000u;
        sh.shader_flags2 = 0x4u;
        sh.lod_block = 1;
        sh.origin.x = (float)bx * 4096.0f, sh.origin.y = (float)by * 4096.0f, sh.origin.z = 0;
        sh.name = name;
        Buf out;
        if (nif_write_lod(name, &sh, 1, &out)) {
            wrote = ctx_write(g->c, path, out.data, out.len);
            buf_free(&out);
        }
        free(dtex);
        free(ntex);
        free(name);
    }
done:
    geo_free(&geo);
    free(seg_first);
    free(seg_num);
    free(sel);
    free(path);
    return wrote;
}

static uint32_t block_key(int x, int y) { return ((uint32_t)(uint16_t)x << 16) | (uint16_t)y; }

typedef VEC(Inst *) InstList;

static void free_mesh_info(void *p)
{
    MeshInfo *mi = p;
    if (!mi) return;
    free(mi->uv);
    free(mi);
}

static void free_instlist(void *p)
{
    InstList *l = p;
    VEC_FREE(*l);
    free(l);
}

int gen_objects(Ctx *c, World *w, const LodSettings *ls)
{
    ObjGen g;
    memset(&g, 0, sizeof(g));
    g.c = c;
    g.w = w;
    g.ls = ls;
    strmap_init(&g.meshes);
    strmap_init(&g.entry_index);
    collect(&g);
    int ok = 1;
    if (g.insts.n) {
        ok = build_atlas(&g);
        if (ok) {
            log_info("  atlas %dx%d, %zu textures", g.atlas_w, g.atlas_h, g.entries.n);
            ok = write_atlas(&g);
        }
    }
    if (ok) {
        int L = ls->block_level;
        U32Map blocks;
        u32map_init(&blocks);
        StrVec order = {0};
        for (size_t i = 0; i < g.insts.n; i++) {
            Inst *in = &g.insts.a[i];
            int bx = ls->min_x + floor_div(in->cell_x - ls->min_x, L) * L;
            int by = ls->min_y + floor_div(in->cell_y - ls->min_y, L) * L;
            uint32_t k = block_key(bx, by);
            InstList *l = u32map_get(&blocks, k);
            if (!l) {
                l = xcalloc(1, sizeof(*l));
                u32map_set(&blocks, k, l);
                VEC_PUSH(order, xprintf("%d %d", bx, by));
            }
            VEC_PUSH(*l, in);
        }
        /* blocks the game already has where nothing is left get emptied too */
        if (ls->found) {
            for (int bx = ls->min_x; bx < ls->min_x + ls->root_level; bx += L)
                for (int by = ls->min_y; by < ls->min_y + ls->root_level; by += L) {
                    if (u32map_has(&blocks, block_key(bx, by))) continue;
                    InstList *l = xcalloc(1, sizeof(*l));
                    u32map_set(&blocks, block_key(bx, by), l);
                    VEC_PUSH(order, xprintf("%d %d", bx, by));
                }
        }
        int nblocks = 0;
        for (size_t i = 0; i < order.n; i++) {
            int bx, by;
            sscanf(order.a[i], "%d %d", &bx, &by);
            InstList *l = u32map_get(&blocks, block_key(bx, by));
            nblocks += write_block(&g, bx, by, l->a, l->n, 0);
            InstList high = {0};
            for (size_t k = 0; k < l->n; k++)
                if (l->a[k]->high || c->cfg->high_all) VEC_PUSH(high, l->a[k]);
            nblocks += write_block(&g, bx, by, high.a, high.n, 1);
            VEC_FREE(high);
            free(order.a[i]);
        }
        VEC_FREE(order);
        u32map_free(&blocks, free_instlist);
        log_info("  %d block files", nblocks);
    }
    strmap_free(&g.meshes, free_mesh_info);
    strmap_free(&g.entry_index, NULL);
    for (size_t i = 0; i < g.entries.n; i++) {
        free(g.entries.a[i].diffuse);
        free(g.entries.a[i].normal);
    }
    VEC_FREE(g.entries);
    VEC_FREE(g.insts);
    return ok;
}
