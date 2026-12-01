// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: NIF reading and writing. Block layouts for version 20.2.0.7 as the engine's own NiStream loaders read them
// (Fallout 3 / New Vegas: user version 11, Bethesda stream version 34; Skyrim LE sources: 12 / 83).
#include "nif.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define NIF_VER_20207 0x14020007u

typedef struct {
    uint32_t version, user, bsver;
    uint32_t nblocks;
    char **types;      /* per type */
    uint16_t ntypes;
    uint16_t *type_of; /* per block */
    uint32_t *size;    /* per block */
    size_t *offset;    /* per block */
    char **strings;
    uint32_t nstrings;
    uint32_t nroots;
    int32_t *roots;
    const uint8_t *data;
    size_t len;
} NifFile;

static void niffile_free(NifFile *f)
{
    for (uint16_t i = 0; i < f->ntypes; i++) free(f->types[i]);
    free(f->types);
    free(f->type_of);
    free(f->size);
    free(f->offset);
    for (uint32_t i = 0; i < f->nstrings; i++) free(f->strings[i]);
    free(f->strings);
    free(f->roots);
    memset(f, 0, sizeof(*f));
}

static char *rd_sized_string(Rd *r)
{
    uint32_t l = rd_u32(r);
    if (l > 0x100000 || !rd_avail(r, l)) {
        r->err = 1;
        return xstrdup("");
    }
    const uint8_t *p = rd_ptr(r, l);
    return xstrndup((const char *)p, l);
}

static int niffile_parse(NifFile *f, const uint8_t *data, size_t len, char *err, size_t errlen)
{
    memset(f, 0, sizeof(*f));
    f->data = data;
    f->len = len;
    const uint8_t *nl = memchr(data, '\n', len < 128 ? len : 128);
    if (!nl || memcmp(data, "Gamebryo File Format", 20) != 0) {
        snprintf(err, errlen, "not a Gamebryo 20.x file");
        return 0;
    }
    Rd r = rd_make(data, len);
    r.pos = (size_t)(nl - data) + 1;
    f->version = rd_u32(&r);
    if (f->version != NIF_VER_20207) {
        snprintf(err, errlen, "version 0x%08x is not supported (20.2.0.7 only)", f->version);
        return 0;
    }
    rd_u8(&r); /* endian */
    f->user = rd_u32(&r);
    f->nblocks = rd_u32(&r);
    if (f->user >= 3) {
        f->bsver = rd_u32(&r);
        rd_skip(&r, rd_u8(&r)); /* author */
        if (f->bsver < 131) rd_skip(&r, rd_u8(&r)); /* process script */
        rd_skip(&r, rd_u8(&r));                     /* export script */
        if (f->bsver >= 103) rd_skip(&r, rd_u8(&r)); /* max filepath */
    }
    if (f->nblocks > 1000000) {
        snprintf(err, errlen, "bad block count");
        return 0;
    }
    f->ntypes = rd_u16(&r);
    f->types = xcalloc(f->ntypes ? f->ntypes : 1, sizeof(char *));
    for (uint16_t i = 0; i < f->ntypes; i++) f->types[i] = rd_sized_string(&r);
    f->type_of = xcalloc(f->nblocks ? f->nblocks : 1, sizeof(uint16_t));
    for (uint32_t i = 0; i < f->nblocks; i++) f->type_of[i] = rd_u16(&r) & 0x7FFF;
    f->size = xcalloc(f->nblocks ? f->nblocks : 1, sizeof(uint32_t));
    for (uint32_t i = 0; i < f->nblocks; i++) f->size[i] = rd_u32(&r);
    f->nstrings = rd_u32(&r);
    if (f->nstrings > 1000000) {
        snprintf(err, errlen, "bad string count");
        return 0;
    }
    rd_u32(&r); /* max string length */
    f->strings = xcalloc(f->nstrings ? f->nstrings : 1, sizeof(char *));
    for (uint32_t i = 0; i < f->nstrings; i++) f->strings[i] = rd_sized_string(&r);
    uint32_t ngroups = rd_u32(&r);
    rd_skip(&r, (size_t)ngroups * 4);
    if (r.err) {
        snprintf(err, errlen, "truncated header");
        return 0;
    }
    f->offset = xcalloc(f->nblocks ? f->nblocks : 1, sizeof(size_t));
    for (uint32_t i = 0; i < f->nblocks; i++) {
        if (f->type_of[i] >= f->ntypes) {
            snprintf(err, errlen, "bad block type index");
            return 0;
        }
        f->offset[i] = r.pos;
        rd_skip(&r, f->size[i]);
    }
    if (r.err) {
        snprintf(err, errlen, "truncated blocks");
        return 0;
    }
    f->nroots = rd_u32(&r);
    if (r.err || f->nroots > f->nblocks + 1) f->nroots = 0;
    f->roots = xcalloc(f->nroots ? f->nroots : 1, sizeof(int32_t));
    for (uint32_t i = 0; i < f->nroots; i++) f->roots[i] = rd_i32(&r);
    if (r.err) f->nroots = 0;
    return 1;
}

static const char *nif_string(const NifFile *f, int32_t idx)
{
    if (idx < 0 || (uint32_t)idx >= f->nstrings) return NULL;
    return f->strings[idx];
}

/* ---- parsed blocks ---- */

enum { B_OTHER, B_NODE, B_GEOM, B_DATA, B_SHADER_PP, B_SHADER_NOLIGHT, B_SHADER_SK, B_TEXSET, B_ALPHA, B_STENCIL };

typedef struct {
    int kind;
    const char *type;
    const char *name;
    uint32_t avflags;
    Xform xf;
    int32_t *children;
    uint32_t nchildren;
    int32_t *props;
    uint32_t nprops;
    int32_t data, skin, shader, alpha; /* geometry */
    int is_strips, is_switch, switch_index, is_lod_node;
    /* data */
    int nverts;
    Vec3 *pos, *nrm;
    float *uv;
    uint8_t *col;
    int ntris;
    uint32_t *tri;
    /* shader */
    int32_t texset;
    uint32_t sflags1, sflags2;
    float uv_off[2], uv_scale[2];
    char *nolight_file;
    /* texture set */
    char **tex;
    uint32_t ntex;
    /* alpha / stencil */
    uint16_t pflags;
    uint8_t threshold;
} Blk;

static void read_objnet(Rd *r, const NifFile *f, Blk *b, int sk_lighting)
{
    if (sk_lighting && f->bsver >= 83) rd_u32(r); /* shader type */
    b->name = nif_string(f, rd_i32(r));
    uint32_t nextra = rd_u32(r);
    if (nextra > 100000) {
        r->err = 1;
        return;
    }
    rd_skip(r, (size_t)nextra * 4);
    rd_i32(r); /* controller */
}

static void read_av(Rd *r, const NifFile *f, Blk *b)
{
    b->avflags = f->bsver > 26 ? rd_u32(r) : rd_u16(r);
    b->xf.t.x = rd_f32(r);
    b->xf.t.y = rd_f32(r);
    b->xf.t.z = rd_f32(r);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) b->xf.r.m[i][j] = rd_f32(r);
    b->xf.s = rd_f32(r);
    if (f->bsver <= 34) {
        b->nprops = rd_u32(r);
        if (b->nprops > 10000) {
            r->err = 1;
            return;
        }
        b->props = xcalloc(b->nprops ? b->nprops : 1, sizeof(int32_t));
        for (uint32_t i = 0; i < b->nprops; i++) b->props[i] = rd_i32(r);
    }
    rd_i32(r); /* collision */
}

static void read_geom_data(Rd *r, const NifFile *f, Blk *b, int strips)
{
    rd_i32(r); /* group id */
    int nv = rd_u16(r);
    rd_u8(r); /* keep flags */
    rd_u8(r); /* compress flags */
    b->nverts = nv;
    if (rd_u8(r)) {
        b->pos = xmalloc(sizeof(Vec3) * (nv ? nv : 1));
        for (int i = 0; i < nv; i++) {
            b->pos[i].x = rd_f32(r);
            b->pos[i].y = rd_f32(r);
            b->pos[i].z = rd_f32(r);
        }
    }
    uint16_t bsflags = rd_u16(r);
    if (f->bsver > 34) rd_u32(r); /* material crc */
    if (rd_u8(r)) {
        b->nrm = xmalloc(sizeof(Vec3) * (nv ? nv : 1));
        for (int i = 0; i < nv; i++) {
            b->nrm[i].x = rd_f32(r);
            b->nrm[i].y = rd_f32(r);
            b->nrm[i].z = rd_f32(r);
        }
        if (bsflags & 0x1000) rd_skip(r, (size_t)nv * 24); /* tangents, bitangents */
    }
    rd_skip(r, 16); /* bound */
    if (rd_u8(r)) {
        b->col = xmalloc((size_t)nv * 4 + 1);
        for (int i = 0; i < nv * 4; i++) {
            float c = rd_f32(r);
            b->col[i] = (uint8_t)CLAMP((int)lrintf(c * 255.0f), 0, 255);
        }
    }
    int nuv = bsflags & 1;
    if (nuv) {
        b->uv = xmalloc(sizeof(float) * 2 * (nv ? nv : 1));
        for (int i = 0; i < nv * 2; i++) b->uv[i] = rd_f32(r);
    }
    rd_u16(r); /* consistency */
    rd_i32(r); /* additional data */
    int ntri = rd_u16(r);
    if (!strips) {
        uint32_t npoints = rd_u32(r);
        (void)npoints;
        int has = rd_u8(r);
        if (has) {
            b->tri = xmalloc(sizeof(uint32_t) * 3 * (ntri ? ntri : 1));
            for (int i = 0; i < ntri * 3; i++) b->tri[i] = rd_u16(r);
            b->ntris = ntri;
        }
        uint16_t ngroups = rd_u16(r);
        for (uint16_t g = 0; g < ngroups && !r->err; g++) rd_skip(r, (size_t)rd_u16(r) * 2);
    } else {
        uint16_t nstrips = rd_u16(r);
        uint16_t *lens = xcalloc(nstrips ? nstrips : 1, sizeof(uint16_t));
        size_t total = 0;
        for (uint16_t s = 0; s < nstrips; s++) {
            lens[s] = rd_u16(r);
            total += lens[s];
        }
        if (rd_u8(r)) {
            b->tri = xmalloc(sizeof(uint32_t) * 3 * (total ? total : 1));
            int nt = 0;
            for (uint16_t s = 0; s < nstrips && !r->err; s++) {
                uint16_t a = 0, bb = 0;
                for (uint16_t k = 0; k < lens[s]; k++) {
                    uint16_t c = rd_u16(r);
                    if (k >= 2 && a != bb && bb != c && a != c) {
                        /* every second triangle of a strip turns the other way */
                        if (k & 1) {
                            b->tri[nt * 3] = a, b->tri[nt * 3 + 1] = c, b->tri[nt * 3 + 2] = bb;
                        } else {
                            b->tri[nt * 3] = a, b->tri[nt * 3 + 1] = bb, b->tri[nt * 3 + 2] = c;
                        }
                        nt++;
                    }
                    a = bb;
                    bb = c;
                }
            }
            b->ntris = nt;
        }
        free(lens);
    }
    for (int i = 0; i < b->ntris * 3; i++)
        if (b->tri[i] >= (uint32_t)nv) {
            r->err = 1;
            break;
        }
}

static void parse_block(const NifFile *f, uint32_t i, Blk *b)
{
    memset(b, 0, sizeof(*b));
    b->xf = xform_identity();
    b->data = b->skin = b->shader = b->alpha = b->texset = -1;
    b->uv_scale[0] = b->uv_scale[1] = 1;
    const char *t = f->types[f->type_of[i]];
    b->type = t;
    Rd r = rd_make(f->data + f->offset[i], f->size[i]);
    if (!strcmp(t, "NiNode") || !strcmp(t, "BSFadeNode") || !strcmp(t, "BSMultiBoundNode") ||
        !strcmp(t, "BSOrderedNode") || !strcmp(t, "BSTreeNode") || !strcmp(t, "BSLeafAnimNode") ||
        !strcmp(t, "NiBillboardNode") || !strcmp(t, "NiSwitchNode") || !strcmp(t, "NiLODNode") ||
        !strcmp(t, "BSValueNode") || !strcmp(t, "BSBlastNode") || !strcmp(t, "BSDamageStage") ||
        !strcmp(t, "BSDebrisNode") || !strcmp(t, "BSMasterParticleSystem") || !strcmp(t, "RootCollisionNode")) {
        b->kind = B_NODE;
        read_objnet(&r, f, b, 0);
        read_av(&r, f, b);
        b->nchildren = rd_u32(&r);
        if (b->nchildren > 100000) {
            b->kind = B_OTHER;
            return;
        }
        b->children = xcalloc(b->nchildren ? b->nchildren : 1, sizeof(int32_t));
        for (uint32_t k = 0; k < b->nchildren; k++) b->children[k] = rd_i32(&r);
        if (f->bsver < 130) rd_skip(&r, (size_t)rd_u32(&r) * 4); /* effects */
        if (!strcmp(t, "NiSwitchNode")) {
            b->is_switch = 1;
            rd_u16(&r);
            b->switch_index = (int)rd_u32(&r);
        }
        if (!strcmp(t, "NiLODNode")) b->is_lod_node = 1;
        if (!strcmp(t, "RootCollisionNode")) b->avflags |= 1;
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "NiTriShape") || !strcmp(t, "NiTriStrips") || !strcmp(t, "BSSegmentedTriShape") ||
               !strcmp(t, "BSLODTriShape")) {
        b->kind = B_GEOM;
        b->is_strips = !strcmp(t, "NiTriStrips");
        read_objnet(&r, f, b, 0);
        read_av(&r, f, b);
        b->data = rd_i32(&r);
        b->skin = rd_i32(&r);
        uint32_t nmat = rd_u32(&r);
        if (nmat > 1000) {
            b->kind = B_OTHER;
            return;
        }
        rd_skip(&r, (size_t)nmat * 8);
        rd_i32(&r); /* active material */
        rd_u8(&r);  /* material needs update */
        if (f->bsver > 34) {
            b->shader = rd_i32(&r);
            b->alpha = rd_i32(&r);
        }
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "NiTriShapeData") || !strcmp(t, "NiTriStripsData")) {
        b->kind = B_DATA;
        read_geom_data(&r, f, b, !strcmp(t, "NiTriStripsData"));
        if (r.err) {
            log_debug("NIF: could not read %s %u", t, i);
            b->kind = B_OTHER;
        }
    } else if (!strcmp(t, "BSShaderPPLightingProperty") || !strcmp(t, "Lighting30ShaderProperty")) {
        b->kind = B_SHADER_PP;
        read_objnet(&r, f, b, 0);
        rd_u16(&r); /* shade flags */
        rd_u32(&r); /* shader type */
        b->sflags1 = rd_u32(&r);
        b->sflags2 = rd_u32(&r);
        rd_f32(&r); /* env map scale */
        rd_u32(&r); /* clamp */
        b->texset = rd_i32(&r);
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "BSShaderNoLightingProperty")) {
        b->kind = B_SHADER_NOLIGHT;
        read_objnet(&r, f, b, 0);
        rd_u16(&r);
        rd_u32(&r);
        b->sflags1 = rd_u32(&r);
        b->sflags2 = rd_u32(&r);
        rd_f32(&r);
        rd_u32(&r);
        b->nolight_file = rd_sized_string(&r);
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "BSLightingShaderProperty")) {
        b->kind = B_SHADER_SK;
        read_objnet(&r, f, b, 1);
        b->sflags1 = rd_u32(&r);
        b->sflags2 = rd_u32(&r);
        b->uv_off[0] = rd_f32(&r);
        b->uv_off[1] = rd_f32(&r);
        b->uv_scale[0] = rd_f32(&r);
        b->uv_scale[1] = rd_f32(&r);
        b->texset = rd_i32(&r);
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "BSShaderTextureSet")) {
        b->kind = B_TEXSET;
        b->ntex = rd_u32(&r);
        if (b->ntex > 64) {
            b->kind = B_OTHER;
            return;
        }
        b->tex = xcalloc(b->ntex ? b->ntex : 1, sizeof(char *));
        for (uint32_t k = 0; k < b->ntex; k++) b->tex[k] = rd_sized_string(&r);
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "NiAlphaProperty")) {
        b->kind = B_ALPHA;
        read_objnet(&r, f, b, 0);
        b->pflags = rd_u16(&r);
        b->threshold = rd_u8(&r);
        if (r.err) b->kind = B_OTHER;
    } else if (!strcmp(t, "NiStencilProperty")) {
        b->kind = B_STENCIL;
        read_objnet(&r, f, b, 0);
        b->pflags = rd_u16(&r);
        if (r.err) b->kind = B_OTHER;
    }
}

static void blk_free(Blk *b)
{
    free(b->children);
    free(b->props);
    free(b->pos);
    free(b->nrm);
    free(b->uv);
    free(b->col);
    free(b->tri);
    free(b->nolight_file);
    for (uint32_t k = 0; k < b->ntex; k++) free(b->tex[k]);
    free(b->tex);
}

static char *tex_path(const char *t)
{
    if (!t || !*t) return NULL;
    char *g = game_path(t);
    if (strncmp(g, "textures\\", 9) != 0) {
        char *h = xprintf("textures\\%s", g);
        free(g);
        g = h;
    }
    return g;
}

typedef struct {
    const NifFile *f;
    Blk *b;
    NifMesh *out;
    int depth;
} Walk;

static int valid_ref(const NifFile *f, int32_t r) { return r >= 0 && (uint32_t)r < f->nblocks; }

static void apply_property(Walk *w, int32_t ref, NifShape *s)
{
    if (!valid_ref(w->f, ref)) return;
    Blk *p = &w->b[ref];
    switch (p->kind) {
    case B_SHADER_PP:
    case B_SHADER_SK:
        if (valid_ref(w->f, p->texset) && w->b[p->texset].kind == B_TEXSET) {
            Blk *ts = &w->b[p->texset];
            if (ts->ntex > 0 && !s->tex_diffuse) s->tex_diffuse = tex_path(ts->tex[0]);
            if (ts->ntex > 1 && !s->tex_normal) s->tex_normal = tex_path(ts->tex[1]);
        }
        if (p->kind == B_SHADER_SK) {
            s->uv_off[0] = p->uv_off[0];
            s->uv_off[1] = p->uv_off[1];
            s->uv_scale[0] = p->uv_scale[0];
            s->uv_scale[1] = p->uv_scale[1];
            if (p->sflags2 & 0x10) s->double_sided = 1; /* SLSF2 double sided */
        }
        break;
    case B_SHADER_NOLIGHT:
        if (!s->tex_diffuse) s->tex_diffuse = tex_path(p->nolight_file);
        break;
    case B_ALPHA:
        s->alpha_blend = p->pflags & 1;
        s->alpha_test = (p->pflags >> 9) & 1;
        s->alpha_ref = p->threshold;
        break;
    case B_STENCIL:
        if (((p->pflags >> 10) & 3) == 3) s->double_sided = 1;
        break;
    default: break;
    }
}

static void walk_node(Walk *w, int32_t idx, const Xform *parent, int32_t *inherited, int ninherited)
{
    if (!valid_ref(w->f, idx) || w->depth > 64) return;
    Blk *b = &w->b[idx];
    if (b->avflags & 1) return; /* hidden */
    Xform xf = xform_compose(parent, &b->xf);
    if (b->kind == B_NODE) {
        if (b->name && (str_istartswith(b->name, "EditorMarker") || str_istartswith(b->name, "marker"))) return;
        /* properties on nodes apply to everything below them (Fallout 3 streams) */
        int32_t *props = xmalloc(sizeof(int32_t) * (ninherited + b->nprops + 1));
        if (ninherited) memcpy(props, inherited, sizeof(int32_t) * ninherited);
        if (b->nprops) memcpy(props + ninherited, b->props, sizeof(int32_t) * b->nprops);
        int np = ninherited + (int)b->nprops;
        w->depth++;
        if (b->is_switch) {
            if (b->switch_index >= 0 && (uint32_t)b->switch_index < b->nchildren)
                walk_node(w, b->children[b->switch_index], &xf, props, np);
        } else if (b->is_lod_node) {
            if (b->nchildren) walk_node(w, b->children[0], &xf, props, np);
        } else {
            for (uint32_t k = 0; k < b->nchildren; k++) walk_node(w, b->children[k], &xf, props, np);
        }
        w->depth--;
        free(props);
        return;
    }
    if (b->kind != B_GEOM) return;
    if (valid_ref(w->f, b->skin)) return; /* skinned meshes are not LOD material */
    if (!valid_ref(w->f, b->data) || w->b[b->data].kind != B_DATA) return;
    Blk *d = &w->b[b->data];
    if (!d->pos || d->ntris == 0) return;
    NifShape s;
    memset(&s, 0, sizeof(s));
    s.uv_scale[0] = s.uv_scale[1] = 1;
    s.name = b->name ? xstrdup(b->name) : NULL;
    for (int k = 0; k < ninherited; k++) apply_property(w, inherited[k], &s);
    for (uint32_t k = 0; k < b->nprops; k++) apply_property(w, b->props[k], &s);
    apply_property(w, b->shader, &s);
    apply_property(w, b->alpha, &s);
    s.nverts = d->nverts;
    s.pos = xmalloc(sizeof(Vec3) * s.nverts);
    for (int k = 0; k < s.nverts; k++) s.pos[k] = xform_point(&xf, d->pos[k]);
    if (d->nrm) {
        s.nrm = xmalloc(sizeof(Vec3) * s.nverts);
        for (int k = 0; k < s.nverts; k++) s.nrm[k] = xform_dir(&xf, d->nrm[k]);
    }
    if (d->uv) {
        s.uv = xmalloc(sizeof(float) * 2 * s.nverts);
        memcpy(s.uv, d->uv, sizeof(float) * 2 * s.nverts);
    }
    if (d->col) {
        s.col = xmalloc((size_t)s.nverts * 4);
        memcpy(s.col, d->col, (size_t)s.nverts * 4);
    }
    s.ntris = d->ntris;
    s.tri = xmalloc(sizeof(uint32_t) * 3 * s.ntris);
    memcpy(s.tri, d->tri, sizeof(uint32_t) * 3 * s.ntris);
    VEC_PUSH(w->out->shapes, s);
}

int nif_read_mesh(const uint8_t *data, size_t len, NifMesh *out, char *err, size_t errlen)
{
    memset(out, 0, sizeof(*out));
    NifFile f;
    if (!niffile_parse(&f, data, len, err, errlen)) {
        niffile_free(&f);
        return 0;
    }
    out->version = f.version;
    out->user = f.user;
    out->bsver = f.bsver;
    if (f.bsver >= 100) {
        snprintf(err, errlen, "Bethesda stream %u (Skyrim SE or later) is not supported", f.bsver);
        niffile_free(&f);
        return 0;
    }
    Blk *b = xcalloc(f.nblocks ? f.nblocks : 1, sizeof(Blk));
    for (uint32_t i = 0; i < f.nblocks; i++) parse_block(&f, i, &b[i]);
    Walk w = {&f, b, out, 0};
    Xform id = xform_identity();
    if (f.nroots) {
        for (uint32_t i = 0; i < f.nroots; i++) walk_node(&w, f.roots[i], &id, NULL, 0);
    } else if (f.nblocks) {
        walk_node(&w, 0, &id, NULL, 0);
    }
    for (uint32_t i = 0; i < f.nblocks; i++) blk_free(&b[i]);
    free(b);
    niffile_free(&f);
    return 1;
}

void nif_mesh_free(NifMesh *m)
{
    for (size_t i = 0; i < m->shapes.n; i++) {
        NifShape *s = &m->shapes.a[i];
        free(s->pos);
        free(s->nrm);
        free(s->uv);
        free(s->col);
        free(s->tri);
        free(s->tex_diffuse);
        free(s->tex_normal);
        free(s->name);
    }
    VEC_FREE(m->shapes);
}

int nif_dump(const uint8_t *data, size_t len, FILE *out)
{
    NifFile f;
    char err[256];
    if (!niffile_parse(&f, data, len, err, sizeof(err))) {
        fprintf(out, "unreadable: %s\n", err);
        niffile_free(&f);
        return 0;
    }
    fprintf(out, "version 0x%08x user %u bs %u, %u blocks, %u strings, roots:", f.version, f.user, f.bsver, f.nblocks,
            f.nstrings);
    for (uint32_t i = 0; i < f.nroots; i++) fprintf(out, " %d", f.roots[i]);
    fputc('\n', out);
    for (uint32_t i = 0; i < f.nblocks; i++) {
        Blk b;
        parse_block(&f, i, &b);
        fprintf(out, "[%u] %s (%u bytes)", i, f.types[f.type_of[i]], f.size[i]);
        if (b.name) fprintf(out, " \"%s\"", b.name);
        switch (b.kind) {
        case B_NODE:
        case B_GEOM:
            fprintf(out, " flags 0x%x t (%.2f %.2f %.2f) s %.3f", b.avflags, b.xf.t.x, b.xf.t.y, b.xf.t.z, b.xf.s);
            if (b.kind == B_NODE) {
                fprintf(out, " children");
                for (uint32_t k = 0; k < b.nchildren; k++) fprintf(out, " %d", b.children[k]);
            } else {
                fprintf(out, " data %d skin %d", b.data, b.skin);
            }
            if (b.nprops) {
                fprintf(out, " props");
                for (uint32_t k = 0; k < b.nprops; k++) fprintf(out, " %d", b.props[k]);
            }
            if (b.shader >= 0) fprintf(out, " shader %d", b.shader);
            if (b.alpha >= 0) fprintf(out, " alpha %d", b.alpha);
            break;
        case B_DATA: fprintf(out, " %d verts %d tris%s%s%s", b.nverts, b.ntris, b.nrm ? " normals" : "", b.uv ? " uv" : "", b.col ? " colors" : ""); break;
        case B_SHADER_PP:
        case B_SHADER_SK:
        case B_SHADER_NOLIGHT:
            fprintf(out, " flags 0x%08x 0x%08x texset %d", b.sflags1, b.sflags2, b.texset);
            if (b.nolight_file) fprintf(out, " file \"%s\"", b.nolight_file);
            break;
        case B_TEXSET:
            for (uint32_t k = 0; k < b.ntex; k++)
                if (b.tex[k][0]) fprintf(out, " [%u]\"%s\"", k, b.tex[k]);
            break;
        case B_ALPHA: fprintf(out, " flags 0x%04x threshold %u", b.pflags, b.threshold); break;
        case B_STENCIL: fprintf(out, " flags 0x%04x", b.pflags); break;
        default:
            if (f.size[i] == 0) break;
            break;
        }
        fputc('\n', out);
        blk_free(&b);
    }
    niffile_free(&f);
    return 1;
}

/* ---- writing ---- */

typedef struct {
    StrVec strings;
    VEC(const char *) types;
    VEC(uint16_t) type_of;
    VEC(Buf) blocks;
} NifW;

static int32_t w_string(NifW *w, const char *s)
{
    if (!s) return -1;
    for (size_t i = 0; i < w->strings.n; i++)
        if (!strcmp(w->strings.a[i], s)) return (int32_t)i;
    VEC_PUSH(w->strings, xstrdup(s));
    return (int32_t)w->strings.n - 1;
}

static Buf *w_block(NifW *w, const char *type)
{
    uint16_t ti = 0xFFFF;
    for (size_t i = 0; i < w->types.n; i++)
        if (!strcmp(w->types.a[i], type)) ti = (uint16_t)i;
    if (ti == 0xFFFF) {
        VEC_PUSH(w->types, type);
        ti = (uint16_t)(w->types.n - 1);
    }
    VEC_PUSH(w->type_of, ti);
    Buf b = {0};
    VEC_PUSH(w->blocks, b);
    return &w->blocks.a[w->blocks.n - 1];
}

static void w_sized(Buf *b, const char *s)
{
    size_t l = s ? strlen(s) : 0;
    buf_u32(b, (uint32_t)l);
    buf_put(b, s, l);
}

static void w_export_string(Buf *b, const char *s)
{
    size_t l = strlen(s) + 1;
    buf_u8(b, (uint8_t)l);
    buf_put(b, s, l);
}

static void w_objnet(NifW *w, Buf *b, const char *name)
{
    buf_i32(b, w_string(w, name));
    buf_u32(b, 0);  /* extra data */
    buf_i32(b, -1); /* controller */
}

static void w_av_at(Buf *b, uint32_t flags, const int32_t *props, int nprops, Vec3 t);
static void w_av(Buf *b, uint32_t flags, const int32_t *props, int nprops)
{
    Vec3 zero = {0, 0, 0};
    w_av_at(b, flags, props, nprops, zero);
}

static void w_av_at(Buf *b, uint32_t flags, const int32_t *props, int nprops, Vec3 t)
{
    buf_u32(b, flags);
    buf_f32(b, t.x), buf_f32(b, t.y), buf_f32(b, t.z);
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) buf_f32(b, i == j ? 1.0f : 0.0f);
    buf_f32(b, 1.0f);
    buf_u32(b, (uint32_t)nprops);
    for (int i = 0; i < nprops; i++) buf_i32(b, props[i]);
    buf_i32(b, -1); /* collision */
}

static void bound_of(const Vec3 *p, int n, float out[4])
{
    if (n <= 0) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    Vec3 mn = p[0], mx = p[0];
    for (int i = 1; i < n; i++) {
        mn.x = MIN(mn.x, p[i].x), mn.y = MIN(mn.y, p[i].y), mn.z = MIN(mn.z, p[i].z);
        mx.x = MAX(mx.x, p[i].x), mx.y = MAX(mx.y, p[i].y), mx.z = MAX(mx.z, p[i].z);
    }
    double cx = (mn.x + (double)mx.x) / 2, cy = (mn.y + (double)mx.y) / 2, cz = (mn.z + (double)mx.z) / 2;
    double r2 = 0;
    for (int i = 0; i < n; i++) {
        double dx = p[i].x - cx, dy = p[i].y - cy, dz = p[i].z - cz;
        double d = dx * dx + dy * dy + dz * dz;
        if (d > r2) r2 = d;
    }
    out[0] = (float)cx, out[1] = (float)cy, out[2] = (float)cz;
    out[3] = (float)sqrt(r2) * 1.0001f + 0.001f;
}

int nif_write_lod(const char *root_name, const NifOutShape *shapes, int nshapes, Buf *out)
{
    NifW w;
    memset(&w, 0, sizeof(w));
    for (int i = 0; i < nshapes; i++)
        if (shapes[i].nverts > 65535 || shapes[i].ntris > 65535) return 0;

    /* block order: 0 root, then per shape: geometry, shader, texture set, data; for an object LOD block the
       root's multi-bound and its box come last */
    int lod = nshapes > 0 && shapes[0].lod_block;
    Buf *root = w_block(&w, lod ? "BSMultiBoundNode" : "NiNode");
    w_objnet(&w, root, lod ? NULL : root_name);
    w_av(root, lod ? 0x8080E : 0xE, NULL, 0);
    buf_u32(root, (uint32_t)nshapes);
    for (int i = 0; i < nshapes; i++) buf_i32(root, 1 + i * 4);
    buf_u32(root, 0); /* effects */
    if (lod) buf_i32(root, 1 + nshapes * 4); /* multi bound */

    for (int i = 0; i < nshapes; i++) {
        const NifOutShape *s = &shapes[i];
        int32_t base = 1 + i * 4;
        Buf *g = w_block(&w, s->nsegments ? "BSSegmentedTriShape" : "NiTriShape");
        w_objnet(&w, g, lod ? NULL : s->name);
        int32_t prop = base + 1;
        Vec3 org = {0, 0, 0};
        if (lod) org = shapes[0].origin;
        w_av_at(g, lod ? 0x8000E : 0xE, &prop, 1, org);
        buf_i32(g, base + 3); /* data */
        buf_i32(g, -1);       /* skin */
        buf_u32(g, 0);        /* materials */
        buf_i32(g, -1);       /* active material */
        buf_u8(g, 0);         /* material needs update */
        if (s->nsegments) {
            buf_u32(g, (uint32_t)s->nsegments);
            for (int k = 0; k < s->nsegments; k++) {
                buf_u8(g, 0);
                buf_u32(g, s->seg_first_tri[k] * 3);
                buf_u32(g, s->seg_num_tris[k]);
            }
        }

        Buf *sp = w_block(&w, "BSShaderPPLightingProperty");
        w_objnet(&w, sp, NULL);
        buf_u16(sp, 1);  /* shade flags: smooth */
        buf_u32(sp, 1);  /* shader type: default lighting */
        buf_u32(sp, s->shader_flags1);
        buf_u32(sp, s->shader_flags2);
        buf_f32(sp, 1.0f);   /* environment map scale */
        buf_u32(sp, 3);      /* clamp: wrap S wrap T */
        buf_i32(sp, base + 2);
        buf_f32(sp, 0.0f);   /* refraction strength */
        buf_i32(sp, 0);      /* refraction fire period */
        buf_f32(sp, 4.0f);   /* parallax max passes */
        buf_f32(sp, 1.0f);   /* parallax scale */

        Buf *ts = w_block(&w, "BSShaderTextureSet");
        buf_u32(ts, 6);
        for (int k = 0; k < 6; k++) w_sized(ts, s->tex[k]);

        Buf *d = w_block(&w, "NiTriShapeData");
        buf_i32(d, 0);
        buf_u16(d, (uint16_t)s->nverts);
        buf_u8(d, 0);
        buf_u8(d, 0);
        buf_u8(d, 1);
        Vec3 *local = malloc(sizeof(Vec3) * (size_t)(s->nverts ? s->nverts : 1));
        for (int k = 0; k < s->nverts; k++) {
            local[k].x = s->pos[k].x - org.x, local[k].y = s->pos[k].y - org.y, local[k].z = s->pos[k].z - org.z;
            buf_f32(d, local[k].x);
            buf_f32(d, local[k].y);
            buf_f32(d, local[k].z);
        }
        /* An object LOD block carries a tangent space, as the game's own do (its shader lights with the atlas's
           normal map). Measured on the game's blocks: "bitangents" hold the direction u grows in, made square
           to the normal, and "tangents" are normal x bitangent. */
        int tspace = lod && s->uv && s->nrm;
        buf_u16(d, (uint16_t)((s->uv ? 1 : 0) | (tspace ? 0x1000 : 0))); /* BS data flags: one UV set, tangents */
        buf_u8(d, s->nrm ? 1 : 0);
        if (s->nrm)
            for (int k = 0; k < s->nverts; k++) {
                buf_f32(d, s->nrm[k].x);
                buf_f32(d, s->nrm[k].y);
                buf_f32(d, s->nrm[k].z);
            }
        if (tspace) {
            Vec3 *su = calloc((size_t)(s->nverts ? s->nverts : 1), sizeof(Vec3));
            for (int t = 0; t < s->ntris; t++) {
                int a = s->tri[t * 3], b2 = s->tri[t * 3 + 1], c = s->tri[t * 3 + 2];
                double e1x = local[b2].x - local[a].x, e1y = local[b2].y - local[a].y, e1z = local[b2].z - local[a].z;
                double e2x = local[c].x - local[a].x, e2y = local[c].y - local[a].y, e2z = local[c].z - local[a].z;
                double du1 = s->uv[b2 * 2] - s->uv[a * 2], dv1 = s->uv[b2 * 2 + 1] - s->uv[a * 2 + 1];
                double du2 = s->uv[c * 2] - s->uv[a * 2], dv2 = s->uv[c * 2 + 1] - s->uv[a * 2 + 1];
                double den = du1 * dv2 - du2 * dv1;
                if (fabs(den) < 1e-14) continue;
                double r = 1.0 / den;
                float sx = (float)((e1x * dv2 - e2x * dv1) * r), sy = (float)((e1y * dv2 - e2y * dv1) * r),
                      sz = (float)((e1z * dv2 - e2z * dv1) * r);
                int idx[3] = {a, b2, c};
                for (int q = 0; q < 3; q++) su[idx[q]].x += sx, su[idx[q]].y += sy, su[idx[q]].z += sz;
            }
            Vec3 *bit = malloc(sizeof(Vec3) * (size_t)(s->nverts ? s->nverts : 1));
            for (int k = 0; k < s->nverts; k++) {
                Vec3 n = s->nrm[k], u = su[k];
                double dn = u.x * n.x + u.y * n.y + u.z * n.z;
                double bx = u.x - n.x * dn, by = u.y - n.y * dn, bz = u.z - n.z * dn;
                double l = sqrt(bx * bx + by * by + bz * bz);
                if (l < 1e-9) { /* no usable direction: any one square to the normal */
                    double ax = fabs(n.x) < 0.9 ? 1 : 0, ay = ax ? 0 : 1;
                    bx = ay * n.z, by = -ax * n.z, bz = ax * n.y - ay * n.x;
                    l = sqrt(bx * bx + by * by + bz * bz);
                    if (l < 1e-9) bx = 1, by = 0, bz = 0, l = 1;
                }
                bit[k].x = (float)(bx / l), bit[k].y = (float)(by / l), bit[k].z = (float)(bz / l);
            }
            for (int k = 0; k < s->nverts; k++) { /* tangents: normal x bitangent */
                Vec3 n = s->nrm[k], b3 = bit[k];
                buf_f32(d, n.y * b3.z - n.z * b3.y);
                buf_f32(d, n.z * b3.x - n.x * b3.z);
                buf_f32(d, n.x * b3.y - n.y * b3.x);
            }
            for (int k = 0; k < s->nverts; k++) buf_f32(d, bit[k].x), buf_f32(d, bit[k].y), buf_f32(d, bit[k].z);
            free(su);
            free(bit);
        }
        float bound[4];
        bound_of(local, s->nverts, bound);
        free(local);
        for (int k = 0; k < 4; k++) buf_f32(d, bound[k]);
        buf_u8(d, s->col ? 1 : 0);
        if (s->col)
            for (int k = 0; k < s->nverts * 4; k++) buf_f32(d, s->col[k] / 255.0f);
        if (s->uv)
            for (int k = 0; k < s->nverts * 2; k++) buf_f32(d, s->uv[k]);
        buf_u16(d, 0x4000); /* consistency: static */
        buf_i32(d, -1);     /* additional data */
        buf_u16(d, (uint16_t)s->ntris);
        buf_u32(d, (uint32_t)s->ntris * 3);
        buf_u8(d, 1);
        for (int k = 0; k < s->ntris * 3; k++) buf_u16(d, s->tri[k]);
        buf_u16(d, 0); /* match groups */
    }

    if (lod) { /* the root's box: centre and half-size of everything in the block, in world space */
        Vec3 mn = {0, 0, 0}, mx = {0, 0, 0};
        int any = 0;
        for (int i = 0; i < nshapes; i++)
            for (int k = 0; k < shapes[i].nverts; k++) {
                Vec3 p = shapes[i].pos[k];
                if (!any) mn = mx = p, any = 1;
                mn.x = MIN(mn.x, p.x), mn.y = MIN(mn.y, p.y), mn.z = MIN(mn.z, p.z);
                mx.x = MAX(mx.x, p.x), mx.y = MAX(mx.y, p.y), mx.z = MAX(mx.z, p.z);
            }
        if (!any) mn = mx = shapes[0].origin;
        Buf *mb = w_block(&w, "BSMultiBound");
        buf_i32(mb, 2 + nshapes * 4);
        Buf *bx = w_block(&w, "BSMultiBoundAABB");
        buf_f32(bx, (mn.x + mx.x) / 2), buf_f32(bx, (mn.y + mx.y) / 2), buf_f32(bx, (mn.z + mx.z) / 2);
        buf_f32(bx, (mx.x - mn.x) / 2), buf_f32(bx, (mx.y - mn.y) / 2), buf_f32(bx, (mx.z - mn.z) / 2);
    }

    Buf *o = out;
    memset(o, 0, sizeof(*o));
    const char *hdr = "Gamebryo File Format, Version 20.2.0.7\n";
    buf_put(o, hdr, strlen(hdr));
    buf_u32(o, NIF_VER_20207);
    buf_u8(o, 1);
    buf_u32(o, 11);
    buf_u32(o, (uint32_t)w.blocks.n);
    buf_u32(o, 34);
    w_export_string(o, "fnv-lodgen");
    w_export_string(o, "");
    w_export_string(o, "");
    buf_u16(o, (uint16_t)w.types.n);
    for (size_t i = 0; i < w.types.n; i++) w_sized(o, w.types.a[i]);
    for (size_t i = 0; i < w.blocks.n; i++) buf_u16(o, w.type_of.a[i]);
    for (size_t i = 0; i < w.blocks.n; i++) buf_u32(o, (uint32_t)w.blocks.a[i].len);
    buf_u32(o, (uint32_t)w.strings.n);
    uint32_t maxlen = 0;
    for (size_t i = 0; i < w.strings.n; i++) maxlen = MAX(maxlen, (uint32_t)strlen(w.strings.a[i]));
    buf_u32(o, maxlen);
    for (size_t i = 0; i < w.strings.n; i++) w_sized(o, w.strings.a[i]);
    buf_u32(o, 0); /* groups */
    for (size_t i = 0; i < w.blocks.n; i++) buf_put(o, w.blocks.a[i].data, w.blocks.a[i].len);
    buf_u32(o, 1); /* roots */
    buf_i32(o, 0);

    for (size_t i = 0; i < w.blocks.n; i++) buf_free(&w.blocks.a[i]);
    VEC_FREE(w.blocks);
    for (size_t i = 0; i < w.strings.n; i++) free(w.strings.a[i]);
    VEC_FREE(w.strings);
    VEC_FREE(w.types);
    VEC_FREE(w.type_of);
    return 1;
}
