// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: plugin reading. Record and group layout as Fallout 3 / New Vegas write them (24-byte record and group
// headers, zlib-compressed records, XXXX for large subrecords).
#include "esm.h"

#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#define GRUP SIG('G', 'R', 'U', 'P')
#define HDR_SIZE 24

/* base object types kept for LOD */
static const uint32_t k_base_types[] = {
    SIG('S', 'T', 'A', 'T'), SIG('S', 'C', 'O', 'L'), SIG('A', 'C', 'T', 'I'), SIG('D', 'O', 'O', 'R'),
    SIG('M', 'S', 'T', 'T'), SIG('F', 'U', 'R', 'N'), SIG('C', 'O', 'N', 'T'), SIG('T', 'A', 'C', 'T'),
    SIG('L', 'I', 'G', 'H'), SIG('T', 'E', 'R', 'M'), SIG('T', 'R', 'E', 'E'), SIG('L', 'T', 'E', 'X'),
    SIG('T', 'X', 'S', 'T'), SIG('W', 'A', 'T', 'R'), SIG('P', 'W', 'A', 'T'),
};

static int is_base_type(uint32_t sig)
{
    for (size_t i = 0; i < ARRAY_LEN(k_base_types); i++)
        if (k_base_types[i] == sig) return 1;
    return 0;
}

void esm_init(Esm *e)
{
    memset(e, 0, sizeof(*e));
    u32map_init(&e->forms);
    u32map_init(&e->worlds);
    u32map_init(&e->all_refs);
}

uint32_t plugin_resolve(const Plugin *p, uint32_t local)
{
    if (local == 0) return 0;
    uint32_t idx = local >> 24;
    uint32_t low = local & 0xFFFFFFu;
    int lo;
    if ((int)idx < p->nmasters)
        lo = p->master_index[idx];
    else
        lo = p->index;
    if (lo < 0) return 0;
    return ((uint32_t)lo << 24) | low;
}

int rec_data(const Record *r, RecData *out)
{
    memset(out, 0, sizeof(*out));
    if (!(r->flags & REC_COMPRESSED)) {
        out->p = r->raw;
        out->len = r->size;
        return 1;
    }
    if (r->size < 4) return 0;
    uLongf orig = le32(r->raw);
    uint8_t *d = xmalloc(orig ? orig : 1);
    uLongf dl = orig;
    if (uncompress(d, &dl, r->raw + 4, r->size - 4) != Z_OK || dl != orig) {
        free(d);
        return 0;
    }
    out->p = d;
    out->len = (uint32_t)orig;
    out->owned = d;
    return 1;
}

void rec_data_free(RecData *d)
{
    free(d->owned);
    d->owned = NULL;
}

void sub_iter_init(SubIter *it, const RecData *d)
{
    it->p = d->p;
    it->end = d->p + d->len;
    it->big = 0;
}

int sub_next(SubIter *it, Sub *s)
{
    for (;;) {
        if (it->end - it->p < 6) return 0;
        uint32_t sig = le32(it->p);
        uint32_t len = le16(it->p + 4);
        it->p += 6;
        if (it->big) {
            len = it->big;
            it->big = 0;
        }
        if ((size_t)(it->end - it->p) < len) return 0;
        if (sig == SIG('X', 'X', 'X', 'X') && len == 4) {
            it->big = le32(it->p);
            it->p += 4;
            continue;
        }
        s->sig = sig;
        s->p = it->p;
        s->len = len;
        it->p += len;
        return 1;
    }
}

static Plugin *load_plugin(const char *data_dir, const char *name)
{
    char *path = path_join(data_dir, name);
    uint8_t *d;
    size_t n;
    if (!read_file(path, &d, &n)) {
        /* plugin names in plugins.txt may differ in case from the file */
        free(path);
        return NULL;
    }
    free(path);
    Plugin *p = xcalloc(1, sizeof(*p));
    p->name = xstrdup(name);
    p->data = d;
    p->len = n;
    return p;
}

static int parse_header(Plugin *p, StrVec *masters)
{
    if (p->len < HDR_SIZE || memcmp(p->data, "TES4", 4) != 0) return 0;
    uint32_t size = le32(p->data + 4);
    p->hdr_flags = le32(p->data + 8);
    if (HDR_SIZE + (size_t)size > p->len) return 0;
    Record r = {SIG('T', 'E', 'S', '4'), p->hdr_flags, 0, size, p->data + HDR_SIZE, p};
    RecData d;
    if (!rec_data(&r, &d)) return 0;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    while (sub_next(&it, &s)) {
        if (s.sig == SIG('M', 'A', 'S', 'T')) {
            char *m = xstrndup((const char *)s.p, s.len);
            VEC_PUSH(*masters, m);
        }
    }
    rec_data_free(&d);
    return 1;
}

static World *get_world(Esm *e, uint32_t formid)
{
    World *w = u32map_get(&e->worlds, formid);
    if (!w) {
        w = xcalloc(1, sizeof(*w));
        w->formid = formid;
        u32map_init(&w->cells);
        u32map_init(&w->refs);
        u32map_init(&w->cell_by_grid);
        u32map_set(&e->worlds, formid, w);
        VEC_PUSH(e->world_list, w);
    }
    return w;
}

static Cell *get_cell(World *w, uint32_t formid)
{
    Cell *c = u32map_get(&w->cells, formid);
    if (!c) {
        c = xcalloc(1, sizeof(*c));
        c->formid = formid;
        u32map_set(&w->cells, formid, c);
    }
    return c;
}

static void parse_cell(Cell *c, Record *r)
{
    RecData d;
    if (!rec_data(r, &d)) return;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    while (sub_next(&it, &s)) {
        if (s.sig == SIG('X', 'C', 'L', 'C') && s.len >= 8) {
            c->x = (int32_t)le32(s.p);
            c->y = (int32_t)le32(s.p + 4);
            c->has_grid = 1;
        } else if (s.sig == SIG('D', 'A', 'T', 'A') && s.len >= 1) {
            c->data_flags = s.p[0];
        } else if (s.sig == SIG('X', 'C', 'L', 'W') && s.len >= 4) {
            c->water_height = lef32(s.p);
            c->has_water_height = 1;
        }
    }
    rec_data_free(&d);
    if (c->rec != r) free(c->rec);
    c->rec = r;
}

static void parse_world(World *w, Record *r, Plugin *p)
{
    RecData d;
    if (!rec_data(r, &d)) return;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    free(w->edid);
    w->edid = NULL;
    if (w->rec != r) free(w->rec);
    w->rec = r;
    w->default_land_height = -2048;
    w->default_water_height = 0;
    w->parent = 0;
    w->parent_flags = 0;
    while (sub_next(&it, &s)) {
        switch (s.sig) {
        case SIG('E', 'D', 'I', 'D'): w->edid = xstrndup((const char *)s.p, s.len); break;
        case SIG('W', 'N', 'A', 'M'):
            if (s.len >= 4) w->parent = plugin_resolve(p, le32(s.p));
            break;
        case SIG('P', 'N', 'A', 'M'):
            if (s.len >= 2) w->parent_flags = le16(s.p);
            break;
        case SIG('D', 'A', 'T', 'A'):
            if (s.len >= 1) w->data_flags = s.p[0];
            break;
        case SIG('D', 'N', 'A', 'M'):
            if (s.len >= 8) {
                w->default_land_height = lef32(s.p);
                w->default_water_height = lef32(s.p + 4);
            }
            break;
        case SIG('N', 'A', 'M', '4'):
            if (s.len >= 4) w->lod_water_height = lef32(s.p);
            break;
        case SIG('N', 'A', 'M', '0'):
            if (s.len >= 8) {
                w->min_x = lef32(s.p);
                w->min_y = lef32(s.p + 4);
                w->has_bounds |= 1;
            }
            break;
        case SIG('N', 'A', 'M', '9'):
            if (s.len >= 8) {
                w->max_x = lef32(s.p);
                w->max_y = lef32(s.p + 4);
                w->has_bounds |= 2;
            }
            break;
        default: break;
        }
    }
    rec_data_free(&d);
}

typedef struct {
    Esm *e;
    Plugin *p;
    World *world;
    Cell *cell;
} WalkCtx;

static Record *new_record(Plugin *p, const uint8_t *h)
{
    Record *r = xmalloc(sizeof(*r));
    r->sig = le32(h);
    r->size = le32(h + 4);
    r->flags = le32(h + 8);
    r->formid = plugin_resolve(p, le32(h + 12));
    r->raw = h + HDR_SIZE;
    r->plugin = p;
    return r;
}

static void walk(WalkCtx *c, const uint8_t *p, const uint8_t *end);

static void walk_group(WalkCtx *c, const uint8_t *h, const uint8_t *end)
{
    uint32_t size = le32(h + 4);
    uint32_t label = le32(h + 8);
    int32_t type = (int32_t)le32(h + 12);
    const uint8_t *body = h + HDR_SIZE;
    const uint8_t *gend = h + size;
    if (size < HDR_SIZE || gend > end) return;
    WalkCtx sub = *c;
    switch (type) {
    case 0: /* top group: label is the record type */
        if (label == SIG('W', 'R', 'L', 'D') || is_base_type(label)) walk(&sub, body, gend);
        return;
    case 1: /* world children */
        sub.world = get_world(c->e, plugin_resolve(c->p, label));
        sub.cell = NULL;
        walk(&sub, body, gend);
        return;
    case 2:
    case 3: /* interior cells: not LOD */
        return;
    case 4:
    case 5:
        walk(&sub, body, gend);
        return;
    case 6: /* cell children */
        if (sub.world) {
            sub.cell = get_cell(sub.world, plugin_resolve(c->p, label));
            walk(&sub, body, gend);
        }
        return;
    case 8:
    case 9:
    case 10: /* persistent, temporary, visible when distant */
        walk(&sub, body, gend);
        return;
    default: return;
    }
}

static void walk(WalkCtx *c, const uint8_t *p, const uint8_t *end)
{
    while (end - p >= HDR_SIZE) {
        uint32_t sig = le32(p);
        uint32_t size = le32(p + 4);
        if (sig == GRUP) {
            if (size < HDR_SIZE || p + size > end) {
                log_warn("%s: bad group size", c->p->name);
                return;
            }
            walk_group(c, p, end);
            p += size;
            continue;
        }
        if (p + HDR_SIZE + size > end) {
            log_warn("%s: bad record size", c->p->name);
            return;
        }
        if (sig == SIG('W', 'R', 'L', 'D')) {
            Record *r = new_record(c->p, p);
            World *w = get_world(c->e, r->formid);
            parse_world(w, r, c->p);
        } else if (c->world && sig == SIG('C', 'E', 'L', 'L')) {
            Record *r = new_record(c->p, p);
            Cell *cell = get_cell(c->world, r->formid);
            parse_cell(cell, r);
            c->cell = cell;
        } else if (c->world && sig == SIG('R', 'E', 'F', 'R')) {
            Record *r = new_record(c->p, p);
            Record *old = u32map_get(&c->e->all_refs, r->formid);
            if (old) {
                /* an override: the same object, so every map that holds it sees the new data */
                *old = *r;
                free(r);
                r = old;
            }
            u32map_set(&c->world->refs, r->formid, r);
            u32map_set(&c->e->all_refs, r->formid, r);
        } else if (c->world && c->cell && sig == SIG('L', 'A', 'N', 'D')) {
            if (c->e->want_land) {
                Record *r = new_record(c->p, p);
                free(c->cell->land);
                c->cell->land = r;
            }
        } else if (!c->world && is_base_type(sig)) {
            Record *r = new_record(c->p, p);
            Record *old = u32map_get(&c->e->forms, r->formid);
            if (old) {
                *old = *r;
                free(r);
            } else {
                u32map_set(&c->e->forms, r->formid, r);
            }
        }
        p += HDR_SIZE + size;
    }
}

int esm_load(Esm *e, const char *data_dir, char **names, int count)
{
    for (int i = 0; i < count; i++) {
        Plugin *p = load_plugin(data_dir, names[i]);
        if (!p) {
            log_warn("plugin %s not found in %s", names[i], data_dir);
            return 0;
        }
        p->index = (int)e->plugins.n;
        StrVec masters = {0};
        if (!parse_header(p, &masters)) {
            log_warn("%s is not a Fallout plugin", names[i]);
            return 0;
        }
        p->nmasters = (int)masters.n;
        p->master_index = xcalloc(masters.n ? masters.n : 1, sizeof(int));
        for (size_t m = 0; m < masters.n; m++) {
            p->master_index[m] = -1;
            for (size_t k = 0; k < e->plugins.n; k++)
                if (str_ieq(e->plugins.a[k]->name, masters.a[m])) p->master_index[m] = (int)k;
            if (p->master_index[m] < 0) {
                log_warn("%s needs master %s, which is not loaded before it", p->name, masters.a[m]);
                return 0;
            }
            free(masters.a[m]);
        }
        VEC_FREE(masters);
        VEC_PUSH(e->plugins, p);
        WalkCtx c = {e, p, NULL, NULL};
        uint32_t hsize = le32(p->data + 4);
        walk(&c, p->data + HDR_SIZE + hsize, p->data + p->len);
        log_debug("loaded %s (%d masters)", p->name, p->nmasters);
    }
    return 1;
}

static uint32_t grid_key(int x, int y) { return ((uint32_t)(uint16_t)x << 16) | (uint16_t)y; }

void esm_finish(Esm *e)
{
    for (size_t i = 0; i < e->world_list.n; i++) {
        World *w = e->world_list.a[i];
        for (size_t k = 0; k < w->cells.cap; k++) {
            if (!w->cells.used[k]) continue;
            Cell *c = w->cells.vals[k];
            if (c->has_grid) u32map_set(&w->cell_by_grid, grid_key(c->x, c->y), c);
        }
    }
}

Cell *world_cell_at(World *w, int x, int y) { return u32map_get(&w->cell_by_grid, grid_key(x, y)); }

World *esm_world_by_name(Esm *e, const char *edid)
{
    for (size_t i = 0; i < e->world_list.n; i++)
        if (e->world_list.a[i]->edid && str_ieq(e->world_list.a[i]->edid, edid)) return e->world_list.a[i];
    return NULL;
}

static void free_cell(void *p)
{
    Cell *c = p;
    free(c->rec);
    free(c->land);
    free(c);
}

void esm_free(Esm *e)
{
    for (size_t i = 0; i < e->world_list.n; i++) {
        World *w = e->world_list.a[i];
        u32map_free(&w->cells, free_cell);
        u32map_free(&w->refs, NULL);
        u32map_free(&w->cell_by_grid, NULL);
        free(w->rec);
        free(w->edid);
        free(w);
    }
    VEC_FREE(e->world_list);
    u32map_free(&e->worlds, NULL);
    u32map_free(&e->forms, free);
    u32map_free(&e->all_refs, free);
    for (size_t i = 0; i < e->plugins.n; i++) {
        Plugin *p = e->plugins.a[i];
        free(p->name);
        free(p->data);
        free(p->master_index);
        free(p);
    }
    VEC_FREE(e->plugins);
}

/* ---- parsed pieces ---- */

static char *find_string(const Record *r, uint32_t sig)
{
    RecData d;
    if (!rec_data(r, &d)) return NULL;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    char *res = NULL;
    while (sub_next(&it, &s)) {
        if (s.sig == sig) {
            res = xstrndup((const char *)s.p, s.len);
            break;
        }
    }
    rec_data_free(&d);
    return res;
}

char *rec_edid(const Record *r) { return find_string(r, SIG('E', 'D', 'I', 'D')); }

char *rec_model(const Record *r)
{
    char *m = find_string(r, SIG('M', 'O', 'D', 'L'));
    if (!m) return NULL;
    char *t = str_trim(m);
    if (!*t) {
        free(m);
        return NULL;
    }
    char *g = game_path(t);
    free(m);
    return g;
}

int ref_parse(const Record *r, RefInfo *o)
{
    memset(o, 0, sizeof(*o));
    o->scale = 1.0f;
    o->flags = r->flags;
    RecData d;
    if (!rec_data(r, &d)) return 0;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    int have_data = 0;
    while (sub_next(&it, &s)) {
        switch (s.sig) {
        case SIG('N', 'A', 'M', 'E'):
            if (s.len >= 4) o->base = plugin_resolve(r->plugin, le32(s.p));
            break;
        case SIG('X', 'S', 'C', 'L'):
            if (s.len >= 4) o->scale = lef32(s.p);
            break;
        case SIG('D', 'A', 'T', 'A'):
            if (s.len >= 24) {
                for (int i = 0; i < 3; i++) {
                    o->pos[i] = lef32(s.p + i * 4);
                    o->rot[i] = lef32(s.p + 12 + i * 4);
                }
                have_data = 1;
            }
            break;
        case SIG('X', 'E', 'S', 'P'):
            if (s.len >= 5) {
                o->enable_parent = plugin_resolve(r->plugin, le32(s.p));
                o->enable_opposite = s.p[4] & 1;
            }
            break;
        default: break;
        }
    }
    rec_data_free(&d);
    return have_data && o->base;
}

int scol_parse(const Record *r, ScolInfo *o)
{
    memset(o, 0, sizeof(*o));
    RecData d;
    if (!rec_data(r, &d)) return 0;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    ScolPart *cur = NULL;
    while (sub_next(&it, &s)) {
        if (s.sig == SIG('O', 'N', 'A', 'M') && s.len >= 4) {
            ScolPart part;
            memset(&part, 0, sizeof(part));
            part.stat = plugin_resolve(r->plugin, le32(s.p));
            VEC_PUSH(o->parts, part);
            cur = &o->parts.a[o->parts.n - 1];
        } else if (s.sig == SIG('D', 'A', 'T', 'A') && cur) {
            for (uint32_t k = 0; k + 28 <= s.len; k += 28) {
                Placement pl;
                for (int i = 0; i < 3; i++) {
                    pl.pos[i] = lef32(s.p + k + i * 4);
                    pl.rot[i] = lef32(s.p + k + 12 + i * 4);
                }
                pl.scale = lef32(s.p + k + 24);
                VEC_PUSH(cur->places, pl);
            }
        }
    }
    rec_data_free(&d);
    return 1;
}

void scol_free(ScolInfo *s)
{
    for (size_t i = 0; i < s->parts.n; i++) VEC_FREE(s->parts.a[i].places);
    VEC_FREE(s->parts);
}

int tree_parse(const Record *r, TreeInfo *o)
{
    memset(o, 0, sizeof(*o));
    RecData d;
    if (!rec_data(r, &d)) return 0;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    while (sub_next(&it, &s)) {
        if ((s.sig == SIG('I', 'C', 'O', 'N') && !o->icon) || (s.sig == SIG('M', 'O', 'D', 'L') && !o->model)) {
            char *t = xstrndup((const char *)s.p, s.len);
            char *trimmed = str_trim(t);
            if (*trimmed) {
                if (s.sig == SIG('I', 'C', 'O', 'N'))
                    o->icon = game_path(trimmed);
                else
                    o->model = game_path(trimmed);
            }
            free(t);
        } else if (s.sig == SIG('B', 'N', 'A', 'M') && s.len >= 8) {
            o->bb_width = lef32(s.p);
            o->bb_height = lef32(s.p + 4);
        }
    }
    rec_data_free(&d);
    return 1;
}

int land_parse(const Record *r, LandInfo *o)
{
    memset(o, 0, sizeof(*o));
    RecData d;
    if (!rec_data(r, &d)) return 0;
    SubIter it;
    sub_iter_init(&it, &d);
    Sub s;
    LandLayer *cur = NULL;
    while (sub_next(&it, &s)) {
        switch (s.sig) {
        case SIG('V', 'H', 'G', 'T'):
            if (s.len >= 4 + 33 * 33) {
                /* each value is a delta: along the row from the previous column, and for the first column from the
                 * first column of the row before. Units of 8. */
                float row_start = lef32(s.p);
                const int8_t *v = (const int8_t *)(s.p + 4);
                for (int y = 0; y < 33; y++) {
                    row_start += v[y * 33];
                    float h = row_start;
                    o->heights[y * 33] = h * 8.0f;
                    for (int x = 1; x < 33; x++) {
                        h += v[y * 33 + x];
                        o->heights[y * 33 + x] = h * 8.0f;
                    }
                }
                o->has_heights = 1;
            }
            break;
        case SIG('V', 'C', 'L', 'R'):
            if (s.len >= 33 * 33 * 3) {
                memcpy(o->colors, s.p, 33 * 33 * 3);
                o->has_colors = 1;
            }
            break;
        case SIG('V', 'N', 'M', 'L'):
            if (s.len >= 33 * 33 * 3) {
                memcpy(o->normals, s.p, 33 * 33 * 3);
                o->has_normals = 1;
            }
            break;
        case SIG('B', 'T', 'X', 'T'):
            if (s.len >= 5 && s.p[4] < 4) o->base_tex[s.p[4]] = plugin_resolve(r->plugin, le32(s.p));
            cur = NULL;
            break;
        case SIG('A', 'T', 'X', 'T'):
            cur = NULL;
            if (s.len >= 8 && s.p[4] < 4) {
                LandLayer layer;
                memset(&layer, 0, sizeof(layer));
                layer.ltex = plugin_resolve(r->plugin, le32(s.p));
                VEC_PUSH(o->layers[s.p[4]], layer);
                cur = &o->layers[s.p[4]].a[o->layers[s.p[4]].n - 1];
            }
            break;
        case SIG('V', 'T', 'X', 'T'):
            if (cur) {
                for (uint32_t k = 0; k + 8 <= s.len; k += 8) {
                    uint16_t pos = le16(s.p + k);
                    if (pos < 17 * 17) cur->opacity[pos] = lef32(s.p + k + 4);
                }
            }
            break;
        default: break;
        }
    }
    rec_data_free(&d);
    return o->has_heights;
}

void land_free(LandInfo *l)
{
    for (int q = 0; q < 4; q++) VEC_FREE(l->layers[q]);
}
