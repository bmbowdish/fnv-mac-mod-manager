// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: memory, logging, buffers, paths, hash maps and transform math.
#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

int g_verbose = 0;

void *xmalloc(size_t n)
{
    void *p = malloc(n ? n : 1);
    if (!p) die("out of memory (%zu bytes)", n);
    return p;
}

void *xcalloc(size_t n, size_t sz)
{
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) die("out of memory (%zu x %zu bytes)", n, sz);
    return p;
}

void *xrealloc(void *p, size_t n)
{
    void *q = realloc(p, n ? n : 1);
    if (!q) die("out of memory (%zu bytes)", n);
    return q;
}

char *xstrdup(const char *s)
{
    size_t n = strlen(s);
    char *d = xmalloc(n + 1);
    memcpy(d, s, n + 1);
    return d;
}

char *xstrndup(const char *s, size_t n)
{
    size_t l = 0;
    while (l < n && s[l]) l++;
    char *d = xmalloc(l + 1);
    memcpy(d, s, l);
    d[l] = 0;
    return d;
}

char *xprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    char *s = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(s, (size_t)n + 1, fmt, ap);
    va_end(ap);
    return s;
}

/* ---- logging ---- */

static void vlog(const char *tag, const char *fmt, va_list ap)
{
    if (tag) fputs(tag, stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}

void log_info(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog(NULL, fmt, ap);
    va_end(ap);
}

void log_warn(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog("warning: ", fmt, ap);
    va_end(ap);
}

void log_debug(const char *fmt, ...)
{
    if (!g_verbose) return;
    va_list ap;
    va_start(ap, fmt);
    vlog("  ", fmt, ap);
    va_end(ap);
}

void die(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vlog("error: ", fmt, ap);
    va_end(ap);
    exit(1);
}

/* ---- Buf ---- */

void buf_reserve(Buf *b, size_t extra)
{
    if (b->len + extra <= b->cap) return;
    size_t nc = b->cap ? b->cap * 2 : 256;
    while (nc < b->len + extra) nc *= 2;
    b->data = xrealloc(b->data, nc);
    b->cap = nc;
}

void buf_put(Buf *b, const void *p, size_t n)
{
    buf_reserve(b, n);
    if (n) memcpy(b->data + b->len, p, n);
    b->len += n;
}

void buf_u8(Buf *b, uint8_t v) { buf_put(b, &v, 1); }

void buf_u16(Buf *b, uint16_t v)
{
    uint8_t t[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
    buf_put(b, t, 2);
}

void buf_u32(Buf *b, uint32_t v)
{
    uint8_t t[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
    buf_put(b, t, 4);
}

void buf_i32(Buf *b, int32_t v) { buf_u32(b, (uint32_t)v); }

void buf_f32(Buf *b, float v)
{
    union { float f; uint32_t u; } x;
    x.f = v;
    buf_u32(b, x.u);
}

void buf_zero(Buf *b, size_t n)
{
    buf_reserve(b, n);
    memset(b->data + b->len, 0, n);
    b->len += n;
}

void buf_free(Buf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = b->cap = 0;
}

void put_u32_at(Buf *b, size_t off, uint32_t v)
{
    b->data[off] = (uint8_t)v;
    b->data[off + 1] = (uint8_t)(v >> 8);
    b->data[off + 2] = (uint8_t)(v >> 16);
    b->data[off + 3] = (uint8_t)(v >> 24);
}

/* ---- Rd ---- */

int rd_avail(Rd *r, size_t n)
{
    if (r->err || r->pos + n > r->n) {
        r->err = 1;
        return 0;
    }
    return 1;
}

uint8_t rd_u8(Rd *r)
{
    if (!rd_avail(r, 1)) return 0;
    return r->p[r->pos++];
}

uint16_t rd_u16(Rd *r)
{
    if (!rd_avail(r, 2)) return 0;
    uint16_t v = le16(r->p + r->pos);
    r->pos += 2;
    return v;
}

uint32_t rd_u32(Rd *r)
{
    if (!rd_avail(r, 4)) return 0;
    uint32_t v = le32(r->p + r->pos);
    r->pos += 4;
    return v;
}

int32_t rd_i32(Rd *r) { return (int32_t)rd_u32(r); }
int16_t rd_i16(Rd *r) { return (int16_t)rd_u16(r); }

float rd_f32(Rd *r)
{
    if (!rd_avail(r, 4)) return 0;
    float v = lef32(r->p + r->pos);
    r->pos += 4;
    return v;
}

void rd_bytes(Rd *r, void *dst, size_t n)
{
    if (!rd_avail(r, n)) {
        memset(dst, 0, n);
        return;
    }
    memcpy(dst, r->p + r->pos, n);
    r->pos += n;
}

const uint8_t *rd_ptr(Rd *r, size_t n)
{
    if (!rd_avail(r, n)) return NULL;
    const uint8_t *p = r->p + r->pos;
    r->pos += n;
    return p;
}

void rd_skip(Rd *r, size_t n)
{
    if (!rd_avail(r, n)) return;
    r->pos += n;
}

/* ---- files ---- */

int read_file(const char *path, uint8_t **out, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return 0;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return 0;
    }
    fseek(f, 0, SEEK_SET);
    uint8_t *d = xmalloc((size_t)sz + 1);
    size_t got = fread(d, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        free(d);
        return 0;
    }
    d[sz] = 0;
    *out = d;
    *len = (size_t)sz;
    return 1;
}

int write_file(const char *path, const void *data, size_t len)
{
    char *dir = xstrdup(path);
    char *slash = strrchr(dir, '/');
    if (slash) {
        *slash = 0;
        if (*dir) mkdir_p(dir);
    }
    free(dir);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t put = fwrite(data, 1, len, f);
    int ok = (put == len);
    if (fclose(f) != 0) ok = 0;
    return ok;
}

int mkdir_p(const char *path)
{
    char *p = xstrdup(path);
    for (char *s = p + 1; *s; s++) {
        if (*s == '/') {
            *s = 0;
            mkdir(p, 0755);
            *s = '/';
        }
    }
    int r = mkdir(p, 0755);
    int ok = (r == 0 || errno == EEXIST);
    free(p);
    return ok;
}

int file_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

int dir_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

char *path_join(const char *a, const char *b)
{
    size_t la = strlen(a);
    if (la && a[la - 1] == '/') return xprintf("%s%s", a, b);
    return xprintf("%s/%s", a, b);
}

void str_lower(char *s)
{
    for (; *s; s++) *s = (char)tolower((unsigned char)*s);
}

int str_ieq(const char *a, const char *b)
{
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++, b++;
    }
    return *a == *b;
}

int str_iendswith(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lx = strlen(suffix);
    if (lx > ls) return 0;
    return str_ieq(s + ls - lx, suffix);
}

int str_istartswith(const char *s, const char *prefix)
{
    while (*prefix) {
        if (tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return 0;
        s++, prefix++;
    }
    return 1;
}

char *str_trim(char *s)
{
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) s[--n] = 0;
    return s;
}

char *game_path(const char *p)
{
    char *s = xstrdup(p);
    for (char *c = s; *c; c++) {
        if (*c == '/') *c = '\\';
        *c = (char)tolower((unsigned char)*c);
    }
    /* collapse doubled separators */
    char *w = s;
    for (char *r = s; *r; r++) {
        if (*r == '\\' && w > s && w[-1] == '\\') continue;
        *w++ = *r;
    }
    *w = 0;
    char *start = s;
    while (*start == '\\') start++;
    if (strncmp(start, "data\\", 5) == 0) start += 5;
    if (start != s) memmove(s, start, strlen(start) + 1);
    return s;
}

char *host_path(const char *root, const char *gp)
{
    char *rel = xstrdup(gp);
    for (char *c = rel; *c; c++)
        if (*c == '\\') *c = '/';
    char *r = path_join(root, rel);
    free(rel);
    return r;
}

/* ---- StrMap ---- */

static uint64_t hash_str(const char *s)
{
    uint64_t h = 1469598103934665603ULL;
    for (; *s; s++) {
        h ^= (uint8_t)*s;
        h *= 1099511628211ULL;
    }
    return h;
}

void strmap_init(StrMap *m) { memset(m, 0, sizeof(*m)); }

static size_t strmap_slot(const StrMap *m, const char *key)
{
    size_t mask = m->cap - 1;
    size_t i = (size_t)hash_str(key) & mask;
    while (m->keys[i] && strcmp(m->keys[i], key) != 0) i = (i + 1) & mask;
    return i;
}

static void strmap_grow(StrMap *m)
{
    size_t oc = m->cap;
    char **ok = m->keys;
    void **ov = m->vals;
    m->cap = oc ? oc * 2 : 64;
    m->keys = xcalloc(m->cap, sizeof(char *));
    m->vals = xcalloc(m->cap, sizeof(void *));
    for (size_t i = 0; i < oc; i++) {
        if (!ok[i]) continue;
        size_t s = strmap_slot(m, ok[i]);
        m->keys[s] = ok[i];
        m->vals[s] = ov[i];
    }
    free(ok);
    free(ov);
}

void *strmap_get(const StrMap *m, const char *key)
{
    if (!m->cap) return NULL;
    size_t s = strmap_slot(m, key);
    return m->keys[s] ? m->vals[s] : NULL;
}

int strmap_has(const StrMap *m, const char *key)
{
    if (!m->cap) return 0;
    return m->keys[strmap_slot(m, key)] != NULL;
}

void strmap_set(StrMap *m, const char *key, void *val)
{
    if ((m->n + 1) * 2 > m->cap) strmap_grow(m);
    size_t s = strmap_slot(m, key);
    if (!m->keys[s]) {
        m->keys[s] = xstrdup(key);
        m->n++;
    }
    m->vals[s] = val;
}

void strmap_free(StrMap *m, void (*free_val)(void *))
{
    for (size_t i = 0; i < m->cap; i++) {
        if (!m->keys[i]) continue;
        free(m->keys[i]);
        if (free_val) free_val(m->vals[i]);
    }
    free(m->keys);
    free(m->vals);
    memset(m, 0, sizeof(*m));
}

/* ---- U32Map ---- */

static size_t hash_u32(uint32_t k)
{
    uint64_t x = k * 0x9E3779B97F4A7C15ULL;
    return (size_t)(x >> 17);
}

void u32map_init(U32Map *m) { memset(m, 0, sizeof(*m)); }

static size_t u32map_slot(const U32Map *m, uint32_t key)
{
    size_t mask = m->cap - 1;
    size_t i = hash_u32(key) & mask;
    while (m->used[i] && m->keys[i] != key) i = (i + 1) & mask;
    return i;
}

static void u32map_grow(U32Map *m)
{
    size_t oc = m->cap;
    uint32_t *ok = m->keys;
    void **ov = m->vals;
    uint8_t *ou = m->used;
    m->cap = oc ? oc * 2 : 64;
    m->keys = xcalloc(m->cap, sizeof(uint32_t));
    m->vals = xcalloc(m->cap, sizeof(void *));
    m->used = xcalloc(m->cap, 1);
    for (size_t i = 0; i < oc; i++) {
        if (!ou[i]) continue;
        size_t s = u32map_slot(m, ok[i]);
        m->keys[s] = ok[i];
        m->vals[s] = ov[i];
        m->used[s] = 1;
    }
    free(ok);
    free(ov);
    free(ou);
}

void *u32map_get(const U32Map *m, uint32_t key)
{
    if (!m->cap) return NULL;
    size_t s = u32map_slot(m, key);
    return m->used[s] ? m->vals[s] : NULL;
}

int u32map_has(const U32Map *m, uint32_t key)
{
    if (!m->cap) return 0;
    return m->used[u32map_slot(m, key)];
}

void u32map_set(U32Map *m, uint32_t key, void *val)
{
    if ((m->n + 1) * 2 > m->cap) u32map_grow(m);
    size_t s = u32map_slot(m, key);
    if (!m->used[s]) {
        m->used[s] = 1;
        m->keys[s] = key;
        m->n++;
    }
    m->vals[s] = val;
}

void u32map_free(U32Map *m, void (*free_val)(void *))
{
    if (free_val)
        for (size_t i = 0; i < m->cap; i++)
            if (m->used[i]) free_val(m->vals[i]);
    free(m->keys);
    free(m->vals);
    free(m->used);
    memset(m, 0, sizeof(*m));
}

/* ---- math ---- */

Mat3 mat3_identity(void)
{
    Mat3 m = {{{1, 0, 0}, {0, 1, 0}, {0, 0, 1}}};
    return m;
}

Mat3 mat3_mul(const Mat3 *a, const Mat3 *b)
{
    Mat3 r;
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++)
            r.m[i][j] = a->m[i][0] * b->m[0][j] + a->m[i][1] * b->m[1][j] + a->m[i][2] * b->m[2][j];
    return r;
}

Vec3 mat3_apply(const Mat3 *m, Vec3 v)
{
    Vec3 r = {m->m[0][0] * v.x + m->m[0][1] * v.y + m->m[0][2] * v.z,
              m->m[1][0] * v.x + m->m[1][1] * v.y + m->m[1][2] * v.z,
              m->m[2][0] * v.x + m->m[2][1] * v.y + m->m[2][2] * v.z};
    return r;
}

Xform xform_identity(void)
{
    Xform x;
    x.r = mat3_identity();
    x.t.x = x.t.y = x.t.z = 0;
    x.s = 1;
    return x;
}

/* NiTransform composition: world = parent.R * (child.R * v * child.s + child.t) * parent.s + parent.t */
Xform xform_compose(const Xform *p, const Xform *c)
{
    Xform r;
    r.r = mat3_mul(&p->r, &c->r);
    r.s = p->s * c->s;
    Vec3 t = mat3_apply(&p->r, c->t);
    r.t.x = t.x * p->s + p->t.x;
    r.t.y = t.y * p->s + p->t.y;
    r.t.z = t.z * p->s + p->t.z;
    return r;
}

Vec3 xform_point(const Xform *x, Vec3 v)
{
    Vec3 r = mat3_apply(&x->r, v);
    r.x = r.x * x->s + x->t.x;
    r.y = r.y * x->s + x->t.y;
    r.z = r.z * x->s + x->t.z;
    return r;
}

Vec3 xform_dir(const Xform *x, Vec3 v) { return vec3_norm(mat3_apply(&x->r, v)); }

/* The engine's rotation matrices (NiMatrix3::MakeXRotation etc.) turn clockwise for positive angles, and
 * FromEulerAnglesXYZ multiplies them as X * (Y * Z). */
Mat3 mat3_from_euler_xyz(float rx, float ry, float rz)
{
    float sx = sinf(rx), cx = cosf(rx), sy = sinf(ry), cy = cosf(ry), sz = sinf(rz), cz = cosf(rz);
    Mat3 X = {{{1, 0, 0}, {0, cx, sx}, {0, -sx, cx}}};
    Mat3 Y = {{{cy, 0, -sy}, {0, 1, 0}, {sy, 0, cy}}};
    Mat3 Z = {{{cz, sz, 0}, {-sz, cz, 0}, {0, 0, 1}}};
    Mat3 yz = mat3_mul(&Y, &Z);
    return mat3_mul(&X, &yz);
}

Vec3 vec3_norm(Vec3 v)
{
    float l = sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
    if (l > 1e-12f) {
        v.x /= l, v.y /= l, v.z /= l;
    } else {
        v.x = 0, v.y = 0, v.z = 1;
    }
    return v;
}
