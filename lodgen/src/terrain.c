// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: terrain LOD, one chunk per quadtree node from the minimum to the maximum level, in the files
// BGSTerrainChunk loads:
//   Meshes\Landscape\LOD\<world>\<world>.Level<L>.X<x>.Y<y>.NIF   (root node, child 0 the land shape)
//   Textures\Landscape\LOD\<world>\Diffuse\<world>.n.Level<L>.X<x>.Y<y>.dds
//   Textures\Landscape\LOD\<world>\Normals\<world>.n.Level<L>.X<x>.Y<y>.dds
// Heights come from LAND (VHGT), colours from each landscape texture's average colour blended by the LAND layers and
// tinted by the vertex colours. Water LOD (the chunk's second and third children) is not made.
#include "lodgen.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    Ctx *c;
    World *w;
    U32Map land;      /* grid key -> LandInfo* (NULL: no land) */
    U32Map ltex_col;  /* ltex formid -> float[3]* */
    float default_col[3];
} Terr;

static uint32_t gkey(int x, int y) { return ((uint32_t)(uint16_t)x << 16) | (uint16_t)y; }

static LandInfo *land_at(Terr *t, int cx, int cy)
{
    uint32_t k = gkey(cx, cy);
    if (u32map_has(&t->land, k)) return u32map_get(&t->land, k);
    LandInfo *li = NULL;
    Cell *cell = world_cell_at(t->w, cx, cy);
    if (cell && cell->land && !(cell->land->flags & REC_DELETED)) {
        li = xcalloc(1, sizeof(*li));
        if (!land_parse(cell->land, li)) {
            land_free(li);
            free(li);
            li = NULL;
        }
    }
    u32map_set(&t->land, k, li);
    return li;
}

static const float *ltex_color(Terr *t, uint32_t ltex)
{
    if (!ltex) return t->default_col;
    float *col = u32map_get(&t->ltex_col, ltex);
    if (col) return col;
    col = xmalloc(sizeof(float) * 3);
    memcpy(col, t->default_col, sizeof(float) * 3);
    Esm *e = t->c->esm;
    Record *lr = u32map_get(&e->forms, ltex);
    char *tex = NULL;
    if (lr) {
        RecData d;
        if (rec_data(lr, &d)) {
            SubIter it;
            sub_iter_init(&it, &d);
            Sub s;
            uint32_t txst = 0;
            while (sub_next(&it, &s)) {
                if (s.sig == SIG('T', 'N', 'A', 'M') && s.len >= 4) txst = plugin_resolve(lr->plugin, le32(s.p));
                if (s.sig == SIG('I', 'C', 'O', 'N') && !tex) tex = xstrndup((const char *)s.p, s.len);
            }
            rec_data_free(&d);
            Record *tr = txst ? u32map_get(&e->forms, txst) : NULL;
            if (tr && rec_data(tr, &d)) {
                sub_iter_init(&it, &d);
                while (sub_next(&it, &s))
                    if (s.sig == SIG('T', 'X', '0', '0')) {
                        free(tex);
                        tex = xstrndup((const char *)s.p, s.len);
                    }
                rec_data_free(&d);
            }
        }
    }
    if (tex) {
        char *g = game_path(tex);
        char *p = strncmp(g, "textures\\", 9) == 0 ? xstrdup(g) : xprintf("textures\\%s", g);
        if (strncmp(p, "textures\\landscape\\", 19) != 0 && !vfs_exists(t->c->vfs, p)) {
            /* LTEX ICON paths are relative to textures\landscape\ */
            char *q = xprintf("textures\\landscape\\%s", g);
            free(p);
            p = q;
        }
        Image *im = ctx_image(t->c, p);
        if (im) {
            double acc[3] = {0, 0, 0};
            size_t n = (size_t)im->w * im->h;
            for (size_t i = 0; i < n; i++)
                for (int k = 0; k < 3; k++) acc[k] += im->px[i * 4 + k];
            for (int k = 0; k < 3; k++) col[k] = (float)(acc[k] / n);
        } else {
            log_debug("landscape texture %s missing", p);
        }
        free(p);
        free(g);
        free(tex);
    }
    u32map_set(&t->ltex_col, ltex, col);
    return col;
}

static float height_at(Terr *t, float wx, float wy)
{
    int cx = (int)floorf(wx / 4096.0f), cy = (int)floorf(wy / 4096.0f);
    LandInfo *li = land_at(t, cx, cy);
    if (!li) return t->w->default_land_height;
    float lx = (wx - cx * 4096.0f) / 128.0f, ly = (wy - cy * 4096.0f) / 128.0f;
    int x0 = CLAMP((int)floorf(lx), 0, 31), y0 = CLAMP((int)floorf(ly), 0, 31);
    float fx = CLAMP(lx - x0, 0.0f, 1.0f), fy = CLAMP(ly - y0, 0.0f, 1.0f);
    const float *h = li->heights;
    float a = h[y0 * 33 + x0], b = h[y0 * 33 + x0 + 1], c = h[(y0 + 1) * 33 + x0], d = h[(y0 + 1) * 33 + x0 + 1];
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy;
}

static void color_at(Terr *t, float wx, float wy, float out[3])
{
    int cx = (int)floorf(wx / 4096.0f), cy = (int)floorf(wy / 4096.0f);
    LandInfo *li = land_at(t, cx, cy);
    if (!li) {
        memcpy(out, t->default_col, sizeof(float) * 3);
        return;
    }
    float lx = CLAMP((wx - cx * 4096.0f) / 128.0f, 0.0f, 32.0f), ly = CLAMP((wy - cy * 4096.0f) / 128.0f, 0.0f, 32.0f);
    int qx = lx >= 16 ? 1 : 0, qy = ly >= 16 ? 1 : 0;
    int q = qy * 2 + qx; /* 0 SW, 1 SE, 2 NW, 3 NE */
    float gx = lx - qx * 16, gy = ly - qy * 16;
    const float *base = ltex_color(t, li->base_tex[q]);
    float col[3] = {base[0], base[1], base[2]};
    int ix = CLAMP((int)floorf(gx), 0, 15), iy = CLAMP((int)floorf(gy), 0, 15);
    float fx = gx - ix, fy = gy - iy;
    for (size_t l = 0; l < li->layers[q].n; l++) {
        const LandLayer *layer = &li->layers[q].a[l];
        const float *o = layer->opacity;
        float a = o[iy * 17 + ix], b = o[iy * 17 + ix + 1], c = o[(iy + 1) * 17 + ix], d = o[(iy + 1) * 17 + ix + 1];
        float op = CLAMP((a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy, 0.0f, 1.0f);
        if (op <= 0) continue;
        const float *lc = ltex_color(t, layer->ltex);
        for (int k = 0; k < 3; k++) col[k] = col[k] * (1 - op) + lc[k] * op;
    }
    if (li->has_colors) {
        int vx = CLAMP((int)lrintf(lx), 0, 32), vy = CLAMP((int)lrintf(ly), 0, 32);
        const uint8_t *vc = li->colors + (vy * 33 + vx) * 3;
        for (int k = 0; k < 3; k++) col[k] *= vc[k] / 255.0f;
    }
    memcpy(out, col, sizeof(col));
}

static Vec3 normal_at(Terr *t, float wx, float wy, float step)
{
    float hx = height_at(t, wx + step, wy) - height_at(t, wx - step, wy);
    float hy = height_at(t, wx, wy + step) - height_at(t, wx, wy - step);
    Vec3 n = {-hx / (2 * step), -hy / (2 * step), 1};
    return vec3_norm(n);
}

static int chunk_has_land(Terr *t, int x0, int y0, int L)
{
    for (int y = y0; y < y0 + L; y++)
        for (int x = x0; x < x0 + L; x++) {
            Cell *cell = world_cell_at(t->w, x, y);
            if (cell && cell->land) return 1;
        }
    return 0;
}

static void write_chunk(Terr *t, int L, int x0, int y0)
{
    Config *cfg = t->c->cfg;
    const char *ws = t->w->edid;
    int N = cfg->terrain_quads;
    float size = L * 4096.0f, ox = x0 * 4096.0f, oy = y0 * 4096.0f, step = size / N;
    int nv = (N + 1) * (N + 1);
    int nskirt = 4 * N;
    int total_v = nv + nskirt * 2;
    Vec3 *pos = xmalloc(sizeof(Vec3) * total_v), *nrm = xmalloc(sizeof(Vec3) * total_v);
    float *uv = xmalloc(sizeof(float) * 2 * total_v);
    for (int j = 0; j <= N; j++)
        for (int i = 0; i <= N; i++) {
            int k = j * (N + 1) + i;
            float wx = ox + i * step, wy = oy + j * step;
            pos[k].x = wx, pos[k].y = wy, pos[k].z = height_at(t, wx, wy);
            nrm[k] = normal_at(t, wx, wy, MAX(64.0f, step / 2));
            uv[k * 2] = (float)i / N;
            uv[k * 2 + 1] = 1.0f - (float)j / N;
        }
    int ntri = N * N * 2 + nskirt * 2;
    uint16_t *tri = xmalloc(sizeof(uint16_t) * 3 * ntri);
    int tn = 0;
    for (int j = 0; j < N; j++)
        for (int i = 0; i < N; i++) {
            uint16_t a = (uint16_t)(j * (N + 1) + i), b = (uint16_t)(a + 1), c = (uint16_t)(a + N + 1), d = (uint16_t)(c + 1);
            tri[tn++] = a, tri[tn++] = b, tri[tn++] = d;
            tri[tn++] = a, tri[tn++] = d, tri[tn++] = c;
        }
    /* skirts hang down from the edge to hide gaps between chunks of different levels */
    float drop = 64.0f * L;
    int vi = nv;
    int edges[4][2] = {{0, 1}, {N, N + 1}, {N * (N + 1) + N, -1}, {N * (N + 1), -(N + 1)}};
    for (int e = 0; e < 4; e++) {
        for (int s = 0; s < N; s++) {
            int ia = edges[e][0] + edges[e][1] * s, ib = ia + edges[e][1];
            int top[2] = {ia, ib};
            int bot[2];
            for (int k = 0; k < 2; k++) {
                pos[vi] = pos[top[k]];
                pos[vi].z -= drop;
                nrm[vi] = nrm[top[k]];
                uv[vi * 2] = uv[top[k] * 2];
                uv[vi * 2 + 1] = uv[top[k] * 2 + 1];
                bot[k] = vi++;
            }
            /* the land faces up (counter-clockwise from above); the skirt faces out */
            tri[tn++] = (uint16_t)top[1], tri[tn++] = (uint16_t)top[0], tri[tn++] = (uint16_t)bot[0];
            tri[tn++] = (uint16_t)top[1], tri[tn++] = (uint16_t)bot[0], tri[tn++] = (uint16_t)bot[1];
        }
    }
    char *dname = xprintf("textures\\landscape\\lod\\%s\\diffuse\\%s.n.level%d.x%d.y%d.dds", ws, ws, L, x0, y0);
    char *nname = xprintf("textures\\landscape\\lod\\%s\\normals\\%s.n.level%d.x%d.y%d.dds", ws, ws, L, x0, y0);
    char *mname = xprintf("meshes\\landscape\\lod\\%s\\%s.level%d.x%d.y%d.nif", ws, ws, L, x0, y0);
    char *name = xprintf("%s.Level%d.X%d.Y%d", ws, L, x0, y0);
    str_lower(dname), str_lower(nname), str_lower(mname);
    NifOutShape sh;
    memset(&sh, 0, sizeof(sh));
    sh.nverts = vi;
    sh.pos = pos;
    sh.nrm = nrm;
    sh.uv = uv;
    sh.ntris = tn / 3;
    sh.tri = tri;
    sh.tex[0] = dname;
    sh.tex[1] = nname;
    sh.shader_flags1 = 0x82000000u;
    sh.shader_flags2 = 0x1u | 0x2u; /* ZBuffer write, LOD landscape */
    sh.name = name;
    Buf b;
    if (nif_write_lod(name, &sh, 1, &b)) {
        ctx_write(t->c, mname, b.data, b.len);
        buf_free(&b);
    }
    int T = cfg->terrain_tex;
    Image dimg = img_new(T, T), nimg = img_new(T, T);
    for (int ty = 0; ty < T; ty++)
        for (int tx = 0; tx < T; tx++) {
            float wx = ox + (tx + 0.5f) / T * size, wy = oy + (1.0f - (ty + 0.5f) / T) * size;
            float col[3];
            color_at(t, wx, wy, col);
            uint8_t *p = dimg.px + ((size_t)ty * T + tx) * 4;
            for (int k = 0; k < 3; k++) p[k] = (uint8_t)CLAMP((int)lrintf(col[k]), 0, 255);
            p[3] = 255;
            Vec3 n = normal_at(t, wx, wy, MAX(32.0f, size / T / 2));
            uint8_t *q = nimg.px + ((size_t)ty * T + tx) * 4;
            q[0] = (uint8_t)CLAMP((int)lrintf(n.x * 127.5f + 127.5f), 0, 255);
            q[1] = (uint8_t)CLAMP((int)lrintf(n.y * 127.5f + 127.5f), 0, 255);
            q[2] = (uint8_t)CLAMP((int)lrintf(n.z * 127.5f + 127.5f), 0, 255);
            q[3] = 255;
        }
    dds_encode(&dimg, cfg->dds_format == DDS_BGRA ? DDS_BGRA : DDS_DXT1, 0, &b);
    ctx_write(t->c, dname, b.data, b.len);
    buf_free(&b);
    dds_encode(&nimg, cfg->dds_format == DDS_BGRA ? DDS_BGRA : DDS_DXT1, 0, &b);
    ctx_write(t->c, nname, b.data, b.len);
    buf_free(&b);
    img_free(&dimg);
    img_free(&nimg);
    free(pos), free(nrm), free(uv), free(tri);
    free(dname), free(nname), free(mname), free(name);
}

static void free_land(void *p)
{
    LandInfo *li = p;
    if (!li) return;
    land_free(li);
    free(li);
}

int gen_terrain(Ctx *c, World *w, const LodSettings *ls)
{
    if (c->cfg->terrain_quads < 2 || (c->cfg->terrain_quads + 1) * (c->cfg->terrain_quads + 1) + 8 * c->cfg->terrain_quads > 65535) {
        log_warn("terrain quads per chunk must be 2..240");
        return 0;
    }
    Terr t;
    memset(&t, 0, sizeof(t));
    t.c = c;
    t.w = w;
    u32map_init(&t.land);
    u32map_init(&t.ltex_col);
    t.default_col[0] = 120, t.default_col[1] = 104, t.default_col[2] = 84;
    int chunks = 0;
    for (int L = MAX(1, ls->min_level); L <= ls->max_level && L <= ls->root_level; L *= 2) {
        for (int y = ls->min_y; y < ls->min_y + ls->root_level; y += L)
            for (int x = ls->min_x; x < ls->min_x + ls->root_level; x += L) {
                if (!chunk_has_land(&t, x, y, L)) continue;
                write_chunk(&t, L, x, y);
                chunks++;
            }
        /* landscape data of finished levels is still needed by the coarser ones: keep the cache */
    }
    log_info("  %d terrain chunks", chunks);
    u32map_free(&t.land, free_land);
    u32map_free(&t.ltex_col, free);
    return 1;
}
