// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: tree LOD for TREE records (SpeedTree), in the files BGSDistantTreeBlock reads:
//   Meshes\Landscape\LOD\<world>\Trees\TreeTypes.lst
//       uint32 count, then per type 32 bytes: int32 index, float width, height, u left, v top, u right, v bottom, 0
//   Meshes\Landscape\LOD\<world>\Trees\<world>.Level<L>.X<x>.Y<y>.DTL
//       uint32 groups, then per group: uint32 type, uint32 count, count x 32 bytes:
//       float x, y, z, z rotation, scale; uint32 reference FormID; 8 bytes the game fills in
//   Textures\Landscape\Trees\TreeDeadLOD.dds (TreeSwampLOD.dds for worlds whose name starts with DLC4): the billboards
// The atlas is one file for every world, so all worlds' trees are put in it together.
#include "lodgen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

int ref_enabled(Esm *e, const RefInfo *ri, int depth);

typedef struct {
    uint32_t base;
    char *icon;
    float w, h;
    PackRect rect;
    Image *img;
    float u0, v0, u1, v1;
} TreeType;

typedef struct {
    float x, y, z, rz, scale;
    uint32_t id;
    int type;   /* world-local type index */
    int cell_x, cell_y;
} TreeInst;

static int write_atlas(Ctx *c, TreeType *types, int n, const char *name)
{
    if (!n) return 1;
    int size = c->cfg->tree_atlas_size;
    PackRect *r = xmalloc(sizeof(PackRect) * n);
    int ok = 0, shrink;
    for (shrink = 0; shrink < 10 && !ok; shrink++) {
        for (int i = 0; i < n; i++) {
            int w = types[i].img ? types[i].img->w : 16, h = types[i].img ? types[i].img->h : 16;
            while (w > 512 || h > 512) w /= 2, h /= 2;
            r[i].w = MAX(4, w >> shrink) + 4;
            r[i].h = MAX(4, h >> shrink) + 4;
        }
        ok = pack_rects(r, n, size, size);
    }
    if (!ok) {
        log_warn("tree billboards do not fit %dx%d", size, size);
        free(r);
        return 0;
    }
    Image atlas = img_new(size, size);
    img_fill(&atlas, 0, 0, 0, 0);
    for (int i = 0; i < n; i++) {
        int iw = r[i].w - 4, ih = r[i].h - 4;
        if (types[i].img) {
            Image s = img_resize(types[i].img, iw, ih);
            /* two transparent pixels around each billboard keep neighbours from bleeding in */
            img_blit(&atlas, &s, r[i].x + 2, r[i].y + 2);
            img_free(&s);
        }
        types[i].u0 = (float)(r[i].x + 2) / size;
        types[i].v0 = (float)(r[i].y + 2) / size;
        types[i].u1 = (float)(r[i].x + 2 + iw) / size;
        types[i].v1 = (float)(r[i].y + 2 + ih) / size;
    }
    Buf b = {0};
    dds_encode(&atlas, c->cfg->dds_format == DDS_BGRA ? DDS_BGRA : DDS_DXT5, 0, &b);
    char *p = xprintf("textures\\landscape\\trees\\%s", name);
    str_lower(p);
    ok = ctx_write(c, p, b.data, b.len);
    free(p);
    buf_free(&b);
    img_free(&atlas);
    free(r);
    return ok;
}

static int cmp_u32(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return (x > y) - (x < y);
}

int gen_trees_all(Ctx *c, World **worlds, const LodSettings *ls, int nworlds);

int gen_trees_all(Ctx *c, World **worlds, const LodSettings *ls, int nworlds)
{
    Esm *e = c->esm;
    /* two atlases: worlds starting with DLC4 use the swamp one */
    for (int atlas_kind = 0; atlas_kind < 2; atlas_kind++) {
        const char *atlas_name = atlas_kind ? "TreeSwampLOD.dds" : "TreeDeadLOD.dds";
        VEC(uint32_t) bases = {0};
        VEC(TreeInst) *insts = xcalloc((size_t)nworlds, sizeof(*insts));
        for (int wi = 0; wi < nworlds; wi++) {
            World *w = worlds[wi];
            int swamp = str_istartswith(w->edid, "DLC4");
            if (swamp != atlas_kind) continue;
            for (size_t i = 0; i < w->refs.cap; i++) {
                if (!w->refs.used[i]) continue;
                Record *r = w->refs.vals[i];
                RefInfo ri;
                if (!ref_parse(r, &ri) || !ref_enabled(e, &ri, 0)) continue;
                Record *base = u32map_get(&e->forms, ri.base);
                if (!base || base->sig != SIG('T', 'R', 'E', 'E') || (base->flags & REC_DELETED)) continue;
                TreeInst t = {ri.pos[0], ri.pos[1], ri.pos[2], ri.rot[2], ri.scale, r->formid, -1, 0, 0};
                t.type = (int)ri.base; /* resolved below */
                t.cell_x = (int)floorf(t.x / 4096.0f);
                t.cell_y = (int)floorf(t.y / 4096.0f);
                VEC_PUSH(insts[wi], t);
                VEC_PUSH(bases, ri.base);
            }
        }
        if (!bases.n) {
            VEC_FREE(bases);
            for (int wi = 0; wi < nworlds; wi++) VEC_FREE(insts[wi]);
            free(insts);
            continue;
        }
        qsort(bases.a, bases.n, sizeof(uint32_t), cmp_u32);
        size_t nu = 0;
        for (size_t i = 0; i < bases.n; i++)
            if (!nu || bases.a[nu - 1] != bases.a[i]) bases.a[nu++] = bases.a[i];
        bases.n = nu;
        TreeType *types = xcalloc(nu, sizeof(TreeType));
        int ntypes = 0;
        U32Map type_of;
        u32map_init(&type_of);
        for (size_t i = 0; i < nu; i++) {
            Record *br = u32map_get(&e->forms, bases.a[i]);
            TreeInfo ti;
            if (!tree_parse(br, &ti)) continue;
            if (ti.bb_width <= 0 || ti.bb_height <= 0 || (!ti.icon && !ti.model)) {
                free(ti.icon);
                free(ti.model);
                continue;
            }
            /* the billboard: Textures\Trees\Billboards\<SpeedTree name>.dds, else the tree's ICON image */
            StrVec cand = {0};
            if (ti.model) {
                const char *base_name = strrchr(ti.model, '\\');
                base_name = base_name ? base_name + 1 : ti.model;
                size_t bl = strlen(base_name);
                if (bl > 4 && str_iendswith(base_name, ".spt")) bl -= 4;
                char *stem = xstrndup(base_name, bl);
                VEC_PUSH(cand, xprintf("textures\\trees\\billboards\\%s.dds", stem));
                free(stem);
            }
            if (ti.icon) {
                const char *ic = ti.icon;
                if (strncmp(ic, "textures\\", 9) == 0) ic += 9;
                VEC_PUSH(cand, xprintf("textures\\trees\\billboards\\%s", ic));
                VEC_PUSH(cand, xprintf("textures\\trees\\%s", ic));
                VEC_PUSH(cand, xprintf("textures\\%s", ic));
            }
            char *tp = NULL;
            for (size_t k = 0; k < cand.n; k++) {
                if (!tp && vfs_exists(c->vfs, cand.a[k]))
                    tp = cand.a[k];
                else
                    free(cand.a[k]);
            }
            if (!tp) tp = xprintf("textures\\trees\\billboards\\%s", ti.icon ? ti.icon : "?");
            VEC_FREE(cand);
            free(ti.icon);
            free(ti.model);
            TreeType *tt = &types[ntypes];
            tt->base = bases.a[i];
            tt->icon = tp;
            tt->w = ti.bb_width;
            tt->h = ti.bb_height;
            tt->img = ctx_image(c, tp);
            if (!tt->img) log_warn("tree billboard %s is missing", tp);
            u32map_set(&type_of, bases.a[i], (void *)(intptr_t)(ntypes + 1));
            ntypes++;
        }
        log_info("tree LOD (%s): %d tree types", atlas_name, ntypes);
        if (ntypes) write_atlas(c, types, ntypes, atlas_name);
        for (int wi = 0; wi < nworlds; wi++) {
            World *w = worlds[wi];
            if (!insts[wi].n) continue;
            /* this world's types, in the order of the atlas */
            int *local = xmalloc(sizeof(int) * ntypes);
            int nlocal = 0;
            for (int t = 0; t < ntypes; t++) local[t] = -1;
            for (size_t k = 0; k < insts[wi].n; k++) {
                intptr_t ti = (intptr_t)u32map_get(&type_of, (uint32_t)insts[wi].a[k].type);
                insts[wi].a[k].type = ti ? (int)ti - 1 : -1;
                if (ti && local[ti - 1] < 0) local[ti - 1] = 0;
            }
            Buf lst = {0};
            buf_u32(&lst, 0);
            for (int t = 0; t < ntypes; t++) {
                if (local[t] < 0) continue;
                local[t] = nlocal++;
                buf_i32(&lst, local[t]);
                buf_f32(&lst, types[t].w);
                buf_f32(&lst, types[t].h);
                buf_f32(&lst, types[t].u0);
                buf_f32(&lst, types[t].v0);
                buf_f32(&lst, types[t].u1);
                buf_f32(&lst, types[t].v1);
                buf_u32(&lst, 0);
            }
            put_u32_at(&lst, 0, (uint32_t)nlocal);
            char *p = xprintf("meshes\\landscape\\lod\\%s\\trees\\treetypes.lst", w->edid);
            str_lower(p);
            ctx_write(c, p, lst.data, lst.len);
            free(p);
            buf_free(&lst);
            /* blocks */
            const LodSettings *s = &ls[wi];
            int L = c->cfg->tree_level ? c->cfg->tree_level : s->block_level;
            U32Map seen;
            u32map_init(&seen);
            int nfiles = 0;
            for (size_t k = 0; k < insts[wi].n; k++) {
                TreeInst *ti = &insts[wi].a[k];
                if (ti->type < 0) continue;
                int bx = s->min_x + floor_div(ti->cell_x - s->min_x, L) * L;
                int by = s->min_y + floor_div(ti->cell_y - s->min_y, L) * L;
                uint32_t key = ((uint32_t)(uint16_t)bx << 16) | (uint16_t)by;
                if (u32map_has(&seen, key)) continue;
                u32map_set(&seen, key, (void *)1);
                Buf d = {0};
                buf_u32(&d, 0);
                uint32_t ngroups = 0;
                for (int t = 0; t < ntypes; t++) {
                    if (local[t] < 0) continue;
                    size_t count_pos = 0;
                    uint32_t count = 0;
                    for (size_t m = 0; m < insts[wi].n; m++) {
                        TreeInst *o = &insts[wi].a[m];
                        if (o->type != t) continue;
                        int ox = s->min_x + floor_div(o->cell_x - s->min_x, L) * L;
                        int oy = s->min_y + floor_div(o->cell_y - s->min_y, L) * L;
                        if (ox != bx || oy != by) continue;
                        if (!count) {
                            buf_u32(&d, (uint32_t)local[t]);
                            count_pos = d.len;
                            buf_u32(&d, 0);
                            ngroups++;
                        }
                        buf_f32(&d, o->x);
                        buf_f32(&d, o->y);
                        buf_f32(&d, o->z);
                        buf_f32(&d, o->rz);
                        buf_f32(&d, o->scale);
                        buf_u32(&d, o->id);
                        buf_u32(&d, 0);
                        buf_u32(&d, 0);
                        count++;
                    }
                    if (count) put_u32_at(&d, count_pos, count);
                }
                put_u32_at(&d, 0, ngroups);
                char *dp = xprintf("meshes\\landscape\\lod\\%s\\trees\\%s.level%d.x%d.y%d.dtl", w->edid, w->edid, L, bx, by);
                str_lower(dp);
                ctx_write(c, dp, d.data, d.len);
                nfiles++;
                free(dp);
                buf_free(&d);
            }
            u32map_free(&seen, NULL);
            log_info("  %s: %zu trees in %d tree blocks", w->edid, insts[wi].n, nfiles);
            free(local);
        }
        for (int t = 0; t < ntypes; t++) free(types[t].icon);
        free(types);
        u32map_free(&type_of, NULL);
        VEC_FREE(bases);
        for (int wi = 0; wi < nworlds; wi++) VEC_FREE(insts[wi]);
        free(insts);
    }
    return 1;
}

int gen_trees(Ctx *c, World *w, const LodSettings *ls) { return gen_trees_all(c, &w, ls, 1); }
