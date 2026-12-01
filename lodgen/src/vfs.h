// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: the game's Data folder as one file system: BSA archives (version 104) in load order, loose files over them.
#ifndef LODGEN_VFS_H
#define LODGEN_VFS_H

#include "util.h"

typedef struct VfsEntry {
    int source;       /* index into Vfs.sources */
    uint32_t offset;  /* BSA: data offset; loose: unused */
    uint32_t size;    /* BSA: stored size (with embedded name, compressed size) */
    uint8_t compressed;
    char *host;       /* loose: host path */
    struct VfsEntry *under; /* loose: the archives' copy this file stands in front of, if there is one */
} VfsEntry;

typedef struct {
    char *path;
    int is_bsa;
    uint32_t flags;   /* BSA archive flags */
    FILE *f;
} VfsSource;

typedef struct {
    char *data_dir;
    VEC(VfsSource) sources;
    StrMap files;     /* game path -> VfsEntry* */
} Vfs;

void vfs_init(Vfs *v, const char *data_dir);
/* Adds an archive; files in it replace those from archives added before. Returns 0 if it can't be read. */
int vfs_add_bsa(Vfs *v, const char *host_path);
/* Indexes the loose files under data_dir (they win over every archive). */
void vfs_add_loose(Vfs *v);
/* Reads a file by game path (any case, either slash). Returns 1 and a malloc'd buffer, or 0. */
int vfs_read(Vfs *v, const char *path, uint8_t **out, size_t *len);
int vfs_exists(Vfs *v, const char *path);
/* Reads the archives' copy of a file a loose file replaces. Returns 0 when the file is not replaced. */
int vfs_read_archived(Vfs *v, const char *path, uint8_t **out, size_t *len);
/* Describes where a file comes from ("loose" or the archive name), for messages. */
const char *vfs_origin(Vfs *v, const char *path);
void vfs_free(Vfs *v);

/* BSA listing for the inspect command. */
int bsa_list(const char *host_path, void (*cb)(const char *name, uint32_t size, int compressed, void *ud), void *ud);

#endif
