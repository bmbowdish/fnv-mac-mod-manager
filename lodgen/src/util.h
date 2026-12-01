// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: memory, logging, buffers, paths, hash maps and transform math shared by the rest of the tool.
#ifndef LODGEN_UTIL_H
#define LODGEN_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define CLAMP(v, lo, hi) ((v) < (lo) ? (lo) : ((v) > (hi) ? (hi) : (v)))

/* ---- memory ---- */
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xprintf(const char *fmt, ...);

/* growable array of anything: VEC(T) v = {0}; VEC_PUSH(v, x); */
#define VEC(T) struct { T *a; size_t n, cap; }
typedef VEC(char *) StrVec;
#define VEC_RESERVE(v, want)                                                   \
    do {                                                                       \
        if ((want) > (v).cap) {                                                \
            size_t nc__ = (v).cap ? (v).cap * 2 : 16;                          \
            while (nc__ < (want)) nc__ *= 2;                                   \
            (v).a = xrealloc((v).a, nc__ * sizeof(*(v).a));                    \
            (v).cap = nc__;                                                    \
        }                                                                      \
    } while (0)
#define VEC_PUSH(v, x)                                                         \
    do {                                                                       \
        VEC_RESERVE(v, (v).n + 1);                                             \
        (v).a[(v).n++] = (x);                                                  \
    } while (0)
#define VEC_FREE(v)                                                            \
    do {                                                                       \
        free((v).a);                                                           \
        (v).a = NULL;                                                          \
        (v).n = (v).cap = 0;                                                   \
    } while (0)

/* ---- logging ---- */
extern int g_verbose;
void log_info(const char *fmt, ...);
void log_warn(const char *fmt, ...);
void log_debug(const char *fmt, ...);
void die(const char *fmt, ...);

/* ---- byte buffer (writer) ---- */
typedef struct {
    uint8_t *data;
    size_t len, cap;
} Buf;
void buf_reserve(Buf *b, size_t extra);
void buf_put(Buf *b, const void *p, size_t n);
void buf_u8(Buf *b, uint8_t v);
void buf_u16(Buf *b, uint16_t v);
void buf_u32(Buf *b, uint32_t v);
void buf_i32(Buf *b, int32_t v);
void buf_f32(Buf *b, float v);
void buf_zero(Buf *b, size_t n);
void buf_free(Buf *b);
void put_u32_at(Buf *b, size_t off, uint32_t v);

/* ---- byte reader ---- */
typedef struct {
    const uint8_t *p;
    size_t n, pos;
    int err;
} Rd;
static inline Rd rd_make(const void *p, size_t n) { Rd r = {(const uint8_t *)p, n, 0, 0}; return r; }
int rd_avail(Rd *r, size_t n);
uint8_t rd_u8(Rd *r);
uint16_t rd_u16(Rd *r);
uint32_t rd_u32(Rd *r);
int32_t rd_i32(Rd *r);
int16_t rd_i16(Rd *r);
float rd_f32(Rd *r);
void rd_bytes(Rd *r, void *dst, size_t n);
const uint8_t *rd_ptr(Rd *r, size_t n);
void rd_skip(Rd *r, size_t n);

static inline uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static inline float lef32(const uint8_t *p) { union { uint32_t u; float f; } v; v.u = le32(p); return v.f; }

/* ---- files and paths ---- */
int read_file(const char *path, uint8_t **out, size_t *len);
int write_file(const char *path, const void *data, size_t len);
int mkdir_p(const char *path);
int file_exists(const char *path);
int dir_exists(const char *path);
char *path_join(const char *a, const char *b);
/* Game-style path: lowercase, backslashes, no leading "data\" or slash. Returns new string. */
char *game_path(const char *p);
/* Converts a game path (backslashes) to a host path relative to a root. */
char *host_path(const char *root, const char *gamepath);
void str_lower(char *s);
int str_ieq(const char *a, const char *b);
int str_iendswith(const char *s, const char *suffix);
int str_istartswith(const char *s, const char *prefix);
char *str_trim(char *s);

/* ---- string-keyed hash map (keys copied) ---- */
typedef struct {
    char **keys;
    void **vals;
    size_t cap, n;
} StrMap;
void strmap_init(StrMap *m);
void *strmap_get(const StrMap *m, const char *key);
int strmap_has(const StrMap *m, const char *key);
void strmap_set(StrMap *m, const char *key, void *val);
void strmap_free(StrMap *m, void (*free_val)(void *));

/* ---- u32-keyed hash map ---- */
typedef struct {
    uint32_t *keys;
    void **vals;
    uint8_t *used;
    size_t cap, n;
} U32Map;
void u32map_init(U32Map *m);
void *u32map_get(const U32Map *m, uint32_t key);
int u32map_has(const U32Map *m, uint32_t key);
void u32map_set(U32Map *m, uint32_t key, void *val);
void u32map_free(U32Map *m, void (*free_val)(void *));

/* ---- math ---- */
typedef struct { float x, y, z; } Vec3;
/* Gamebryo NiMatrix3: m[r][c], v' = M * v (row dot vector). */
typedef struct { float m[3][3]; } Mat3;
typedef struct { Mat3 r; Vec3 t; float s; } Xform;
Mat3 mat3_identity(void);
Mat3 mat3_mul(const Mat3 *a, const Mat3 *b);
Vec3 mat3_apply(const Mat3 *m, Vec3 v);
Xform xform_identity(void);
/* parent * child */
Xform xform_compose(const Xform *parent, const Xform *child);
Vec3 xform_point(const Xform *x, Vec3 v);
Vec3 xform_dir(const Xform *x, Vec3 v);
/* Rotation a reference gets from its DATA angles (radians), as NiMatrix3::FromEulerAnglesXYZ builds it. */
Mat3 mat3_from_euler_xyz(float rx, float ry, float rz);
Vec3 vec3_norm(Vec3 v);

#endif
