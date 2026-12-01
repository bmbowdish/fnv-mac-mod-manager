// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: BSA (version 104, Fallout 3 / New Vegas) reading and the combined Data folder view.
#include "vfs.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <zlib.h>

#define BSA_INCLUDE_DIR_NAMES 0x1
#define BSA_INCLUDE_FILE_NAMES 0x2
#define BSA_COMPRESSED 0x4
#define BSA_EMBED_NAMES 0x100
#define BSA_SIZE_TOGGLE_COMPRESS 0x40000000u

void vfs_init(Vfs *v, const char *data_dir)
{
    memset(v, 0, sizeof(*v));
    v->data_dir = xstrdup(data_dir);
    strmap_init(&v->files);
}

typedef struct {
    char *name;
    uint32_t size, offset;
    int compressed;
} BsaFile;

/* Parses the archive's directory. Calls back once per file with its full game path. */
static int bsa_parse(FILE *f, uint32_t *archive_flags, void (*cb)(const BsaFile *bf, void *ud), void *ud)
{
    uint8_t hdr[36];
    if (fread(hdr, 1, 36, f) != 36) return 0;
    if (memcmp(hdr, "BSA\0", 4) != 0) return 0;
    uint32_t version = le32(hdr + 4);
    if (version != 104 && version != 103) return 0;
    uint32_t folder_off = le32(hdr + 8);
    uint32_t flags = le32(hdr + 12);
    uint32_t folder_count = le32(hdr + 16);
    uint32_t file_count = le32(hdr + 20);
    uint32_t total_folder_name_len = le32(hdr + 24);
    uint32_t total_file_name_len = le32(hdr + 28);
    *archive_flags = flags;
    if (!(flags & BSA_INCLUDE_DIR_NAMES) || !(flags & BSA_INCLUDE_FILE_NAMES)) {
        log_warn("archive without folder or file names is not supported");
        return 0;
    }
    /* folder records, then file record blocks (folder name + records), then the file name block */
    size_t dir_size = (size_t)folder_count * 16 + total_folder_name_len + folder_count +
                      (size_t)file_count * 16 + total_file_name_len;
    uint8_t *dir = xmalloc(dir_size);
    fseek(f, folder_off, SEEK_SET);
    if (fread(dir, 1, dir_size, f) != dir_size) {
        free(dir);
        return 0;
    }
    Rd r = rd_make(dir, dir_size);
    uint32_t *counts = xmalloc(sizeof(uint32_t) * (folder_count ? folder_count : 1));
    for (uint32_t i = 0; i < folder_count; i++) {
        rd_skip(&r, 8);
        counts[i] = rd_u32(&r);
        rd_skip(&r, 4);
    }
    char **folder_names = xcalloc(folder_count ? folder_count : 1, sizeof(char *));
    BsaFile *files = xcalloc(file_count ? file_count : 1, sizeof(BsaFile));
    uint32_t *file_folder = xcalloc(file_count ? file_count : 1, sizeof(uint32_t));
    uint32_t fi = 0;
    for (uint32_t i = 0; i < folder_count && !r.err; i++) {
        uint8_t nl = rd_u8(&r);
        const uint8_t *np = rd_ptr(&r, nl);
        folder_names[i] = np ? xstrndup((const char *)np, nl) : xstrdup("");
        for (uint32_t k = 0; k < counts[i] && !r.err; k++) {
            if (fi >= file_count) {
                r.err = 1;
                break;
            }
            rd_skip(&r, 8);
            uint32_t size = rd_u32(&r);
            uint32_t off = rd_u32(&r);
            files[fi].size = size & ~(BSA_SIZE_TOGGLE_COMPRESS | 0x80000000u);
            files[fi].offset = off;
            int comp = (flags & BSA_COMPRESSED) != 0;
            if (size & BSA_SIZE_TOGGLE_COMPRESS) comp = !comp;
            files[fi].compressed = comp;
            file_folder[fi] = i;
            fi++;
        }
    }
    int ok = !r.err && fi == file_count;
    for (uint32_t i = 0; ok && i < file_count; i++) {
        const char *name = (const char *)(r.p + r.pos);
        size_t rem = r.n - r.pos;
        size_t l = strnlen(name, rem);
        if (l == rem) {
            ok = 0;
            break;
        }
        r.pos += l + 1;
        char *full = xprintf("%s\\%s", folder_names[file_folder[i]], name);
        char *gp = game_path(full);
        free(full);
        files[i].name = gp;
        cb(&files[i], ud);
        free(gp);
    }
    for (uint32_t i = 0; i < folder_count; i++) free(folder_names[i]);
    free(folder_names);
    free(files);
    free(file_folder);
    free(counts);
    free(dir);
    return ok;
}

typedef struct {
    Vfs *v;
    int source;
} AddCtx;

static void free_entry(void *p)
{
    VfsEntry *e = p;
    if (!e) return;
    free(e->host);
    free(e);
}

static void add_cb(const BsaFile *bf, void *ud)
{
    AddCtx *c = ud;
    VfsEntry *e = strmap_get(&c->v->files, bf->name);
    if (!e) {
        e = xcalloc(1, sizeof(*e));
        strmap_set(&c->v->files, bf->name, e);
    }
    free(e->host);
    e->host = NULL;
    e->source = c->source;
    e->offset = bf->offset;
    e->size = bf->size;
    e->compressed = (uint8_t)bf->compressed;
}

int vfs_add_bsa(Vfs *v, const char *host_path)
{
    FILE *f = fopen(host_path, "rb");
    if (!f) return 0;
    VfsSource s = {xstrdup(host_path), 1, 0, f};
    VEC_PUSH(v->sources, s);
    AddCtx c = {v, (int)v->sources.n - 1};
    uint32_t flags = 0;
    if (!bsa_parse(f, &flags, add_cb, &c)) {
        log_warn("could not read archive %s", host_path);
        return 0;
    }
    v->sources.a[c.source].flags = flags;
    return 1;
}

static void scan_dir(Vfs *v, int source, const char *host_dir, const char *rel)
{
    DIR *d = opendir(host_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        if (de->d_name[0] == '.') continue;
        char *hp = path_join(host_dir, de->d_name);
        char *rp = rel[0] ? xprintf("%s\\%s", rel, de->d_name) : xstrdup(de->d_name);
        struct stat st;
        if (stat(hp, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                scan_dir(v, source, hp, rp);
            } else if (S_ISREG(st.st_mode)) {
                char *gp = game_path(rp);
                VfsEntry *e = strmap_get(&v->files, gp);
                if (!e) {
                    e = xcalloc(1, sizeof(*e));
                    strmap_set(&v->files, gp, e);
                } else if (!e->host && !e->under) { /* an archive has it too: kept behind the loose file */
                    e->under = xcalloc(1, sizeof(*e));
                    *e->under = *e;
                }
                free(e->host);
                e->host = xstrdup(hp);
                e->source = source;
                e->size = (uint32_t)st.st_size;
                e->compressed = 0;
                free(gp);
            }
        }
        free(hp);
        free(rp);
    }
    closedir(d);
}

void vfs_add_loose(Vfs *v)
{
    VfsSource s = {xstrdup("loose"), 0, 0, NULL};
    VEC_PUSH(v->sources, s);
    int src = (int)v->sources.n - 1;
    /* only the folders LOD reads from: the rest of Data can be very large */
    static const char *dirs[] = {"meshes", "textures", "lodsettings"};
    DIR *d = opendir(v->data_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d))) {
        for (size_t i = 0; i < ARRAY_LEN(dirs); i++) {
            if (str_ieq(de->d_name, dirs[i])) {
                char *hp = path_join(v->data_dir, de->d_name);
                scan_dir(v, src, hp, de->d_name);
                free(hp);
            }
        }
    }
    closedir(d);
}

static int read_bsa_entry(Vfs *v, VfsEntry *e, uint8_t **out, size_t *len)
{
    VfsSource *s = &v->sources.a[e->source];
    uint8_t *raw = xmalloc(e->size ? e->size : 1);
    if (fseek(s->f, e->offset, SEEK_SET) != 0 || fread(raw, 1, e->size, s->f) != e->size) {
        free(raw);
        return 0;
    }
    const uint8_t *p = raw;
    size_t n = e->size;
    if (s->flags & BSA_EMBED_NAMES) {
        if (n < 1 || (size_t)p[0] + 1 > n) {
            free(raw);
            return 0;
        }
        size_t skip = (size_t)p[0] + 1;
        p += skip;
        n -= skip;
    }
    if (e->compressed) {
        if (n < 4) {
            free(raw);
            return 0;
        }
        uLongf orig = le32(p);
        uint8_t *dst = xmalloc(orig ? orig : 1);
        uLongf dl = orig;
        if (uncompress(dst, &dl, p + 4, (uLong)(n - 4)) != Z_OK || dl != orig) {
            free(dst);
            free(raw);
            return 0;
        }
        free(raw);
        *out = dst;
        *len = orig;
        return 1;
    }
    uint8_t *dst = xmalloc(n ? n : 1);
    memcpy(dst, p, n);
    free(raw);
    *out = dst;
    *len = n;
    return 1;
}

int vfs_read(Vfs *v, const char *path, uint8_t **out, size_t *len)
{
    char *gp = game_path(path);
    VfsEntry *e = strmap_get(&v->files, gp);
    free(gp);
    if (!e) return 0;
    if (e->host) return read_file(e->host, out, len);
    return read_bsa_entry(v, e, out, len);
}

int vfs_read_archived(Vfs *v, const char *path, uint8_t **out, size_t *len)
{
    char *gp = game_path(path);
    VfsEntry *e = strmap_get(&v->files, gp);
    free(gp);
    if (!e || !e->host || !e->under) return 0;
    return read_bsa_entry(v, e->under, out, len);
}

int vfs_exists(Vfs *v, const char *path)
{
    char *gp = game_path(path);
    int r = strmap_has(&v->files, gp);
    free(gp);
    return r;
}

const char *vfs_origin(Vfs *v, const char *path)
{
    char *gp = game_path(path);
    VfsEntry *e = strmap_get(&v->files, gp);
    free(gp);
    if (!e) return "missing";
    const char *p = v->sources.a[e->source].path;
    const char *slash = strrchr(p, '/');
    return slash ? slash + 1 : p;
}

void vfs_free(Vfs *v)
{
    strmap_free(&v->files, free_entry);
    for (size_t i = 0; i < v->sources.n; i++) {
        free(v->sources.a[i].path);
        if (v->sources.a[i].f) fclose(v->sources.a[i].f);
    }
    VEC_FREE(v->sources);
    free(v->data_dir);
}

typedef struct {
    void (*cb)(const char *, uint32_t, int, void *);
    void *ud;
} ListCtx;

static void list_cb(const BsaFile *bf, void *ud)
{
    ListCtx *c = ud;
    c->cb(bf->name, bf->size, bf->compressed, c->ud);
}

int bsa_list(const char *host_path, void (*cb)(const char *, uint32_t, int, void *), void *ud)
{
    FILE *f = fopen(host_path, "rb");
    if (!f) return 0;
    ListCtx c = {cb, ud};
    uint32_t flags;
    int ok = bsa_parse(f, &flags, list_cb, &c);
    fclose(f);
    return ok;
}
