// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Braden Bowdish
// fnv-lodgen: command line. Generates distant LOD (objects, trees, terrain) for Fallout: New Vegas from the game's
// Data folder and load order, and inspects LOD files.
#include "lodgen.h"

#include <dirent.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

int gen_trees_all(Ctx *c, World **worlds, const LodSettings *ls, int nworlds);

#define VERSION "0.1.0"

static void usage(void)
{
    fputs(
        "fnv-lodgen " VERSION " - distant LOD for Fallout: New Vegas\n"
        "\n"
        "usage: fnv-lodgen [generate] --data <Data folder> [options]\n"
        "       fnv-lodgen inspect <what> <file> [--data <Data folder>]\n"
        "\n"
        "generate options:\n"
        "  --data DIR          the game's Data folder (required)\n"
        "  --out DIR           where to write the LOD files (default: ./fnv-lodgen-output); install it as a mod\n"
        "  --plugins FILE      plugins.txt with the active plugins (default: the port's\n"
        "                      ~/Library/Application Support/fnv-recomp/FalloutNV/plugins.txt)\n"
        "  --order listed      load plugins in the order plugins.txt lists them (default: like the game, masters\n"
        "                      first, then by file date)\n"
        "  --ini FILE          Fallout.ini to take SArchiveList from (default: the port's My Games/FalloutNV)\n"
        "  --world NAME        a worldspace editor ID (repeatable; default: every world the game has LOD settings for)\n"
        "  --objects / --no-objects   object LOD (default on)\n"
        "  --trees / --no-trees       tree LOD for TREE records (default on)\n"
        "  --terrain / --no-terrain   terrain LOD (default off; experimental)\n"
        "  --all-refs          use LOD models for every reference, not only visible-when-distant ones\n"
        "  --high-all          also put objects without High Priority LOD in the far (.High.) blocks\n"
        "  --single-sided      don't duplicate faces of double-sided sources\n"
        "  --atlas-size N      object LOD atlas side in pixels (default 8192)\n"
        "  --max-texture N     largest side a source texture keeps in the atlas (default 512)\n"
        "  --max-repeat N      times a tiling texture may repeat in its atlas cell (default 4)\n"
        "  --tree-atlas-size N tree billboard atlas side (default 2048)\n"
        "  --terrain-size N    terrain texture side per chunk (default 256)\n"
        "  --terrain-quads N   terrain mesh quads per chunk side (default 32)\n"
        "  --format dxt|bgra   texture compression (default dxt)\n"
        "  --block-level N     object block size in cells (default: the world's LOD settings, else 8)\n"
        "  --tree-level N      tree block size in cells (default: the block size)\n"
        "  --write-settings    write LODSettings\\<world>.DLODSettings for worlds the game has none for\n"
        "  --dry-run           read and plan, write nothing\n"
        "  -v                  more messages\n"
        "\n"
        "inspect: nif FILE | dds FILE | bsa FILE | dlod FILE | dtl FILE | treetypes FILE |\n"
        "         worlds --data DIR | extract GAMEPATH --data DIR [--out FILE]\n",
        stdout);
}

/* ---- load order ---- */

typedef struct {
    char *name;
    int esm;
    time_t mtime;
    int listed;
} PluginFile;

static int cmp_plugin(const void *a, const void *b)
{
    const PluginFile *x = a, *y = b;
    if (x->esm != y->esm) return y->esm - x->esm;
    if (x->mtime != y->mtime) return x->mtime < y->mtime ? -1 : 1;
    return x->listed - y->listed;
}

static int plugin_is_master(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    uint8_t h[12];
    int ok = fread(h, 1, 12, f) == 12 && !memcmp(h, "TES4", 4) && (le32(h + 8) & REC_ESM);
    fclose(f);
    return ok;
}

/* finds a file in dir case-insensitively; returns its real name or NULL */
static char *find_ci(const char *dir, const char *name)
{
    DIR *d = opendir(dir);
    if (!d) return NULL;
    struct dirent *de;
    char *res = NULL;
    while ((de = readdir(d)))
        if (str_ieq(de->d_name, name)) {
            res = xstrdup(de->d_name);
            break;
        }
    closedir(d);
    return res;
}

static StrVec load_order(const char *data, const char *plugins_txt, int listed_order)
{
    StrVec names = {0};
    char *fnv = find_ci(data, "FalloutNV.esm");
    if (fnv) VEC_PUSH(names, fnv);
    uint8_t *txt;
    size_t n;
    if (plugins_txt && read_file(plugins_txt, &txt, &n)) {
        char *s = (char *)txt;
        for (char *line = strtok(s, "\r\n"); line; line = strtok(NULL, "\r\n")) {
            char *t = str_trim(line);
            if (*t == '*') t++;
            if (!*t || *t == '#') continue;
            char *real = find_ci(data, t);
            if (!real) {
                log_warn("plugins.txt lists %s, which is not in Data", t);
                continue;
            }
            int dup = 0;
            for (size_t i = 0; i < names.n; i++)
                if (str_ieq(names.a[i], real)) dup = 1;
            if (dup)
                free(real);
            else
                VEC_PUSH(names, real);
        }
        free(txt);
    } else {
        log_warn("no plugins.txt%s%s: using every .esm in Data", plugins_txt ? " at " : "", plugins_txt ? plugins_txt : "");
        DIR *d = opendir(data);
        struct dirent *de;
        while (d && (de = readdir(d))) {
            if (!str_iendswith(de->d_name, ".esm") || str_ieq(de->d_name, "FalloutNV.esm")) continue;
            VEC_PUSH(names, xstrdup(de->d_name));
        }
        if (d) closedir(d);
    }
    if (listed_order) return names;
    PluginFile *pf = xcalloc(names.n ? names.n : 1, sizeof(PluginFile));
    for (size_t i = 0; i < names.n; i++) {
        char *p = path_join(data, names.a[i]);
        struct stat st;
        pf[i].name = names.a[i];
        pf[i].esm = plugin_is_master(p) || str_iendswith(names.a[i], ".esm");
        pf[i].mtime = stat(p, &st) == 0 ? st.st_mtime : 0;
        pf[i].listed = (int)i;
        free(p);
    }
    qsort(pf, names.n, sizeof(PluginFile), cmp_plugin);
    for (size_t i = 0; i < names.n; i++) names.a[i] = pf[i].name;
    free(pf);
    /* FalloutNV.esm is always first */
    for (size_t i = 1; i < names.n; i++)
        if (str_ieq(names.a[i], "FalloutNV.esm")) {
            char *t = names.a[i];
            memmove(names.a + 1, names.a, i * sizeof(char *));
            names.a[0] = t;
        }
    return names;
}

static StrVec archive_list(const char *ini)
{
    StrVec list = {0};
    uint8_t *txt;
    size_t n;
    if (ini && read_file(ini, &txt, &n)) {
        char *s = (char *)txt;
        for (char *line = strtok(s, "\r\n"); line; line = strtok(NULL, "\r\n")) {
            char *t = str_trim(line);
            if (!str_istartswith(t, "SArchiveList")) continue;
            char *eq = strchr(t, '=');
            if (!eq) continue;
            for (char *item = strtok(eq + 1, ","); item; item = strtok(NULL, ",")) {
                char *it = str_trim(item);
                if (*it) VEC_PUSH(list, xstrdup(it));
            }
            break;
        }
        free(txt);
    }
    if (!list.n) {
        static const char *defaults[] = {"Fallout - Textures.bsa", "Fallout - Textures2.bsa", "Fallout - Meshes.bsa",
                                         "Fallout - Voices1.bsa", "Fallout - Sound.bsa",     "Fallout - Misc.bsa"};
        for (size_t i = 0; i < ARRAY_LEN(defaults); i++) VEC_PUSH(list, xstrdup(defaults[i]));
    }
    return list;
}

static void setup_vfs(Vfs *v, const char *data, const StrVec *plugins, const char *ini)
{
    StrVec arch = archive_list(ini);
    StrVec added = {0};
    for (size_t i = 0; i < arch.n; i++) {
        char *real = find_ci(data, arch.a[i]);
        if (!real) continue;
        char *p = path_join(data, real);
        if (vfs_add_bsa(v, p)) VEC_PUSH(added, xstrdup(real));
        free(p);
        free(real);
    }
    /* archives named after a plugin load with it */
    for (size_t i = 0; i < plugins->n; i++) {
        const char *pl = plugins->a[i];
        size_t bl = strlen(pl) - 4;
        DIR *d = opendir(data);
        struct dirent *de;
        StrVec mine = {0};
        while (d && (de = readdir(d))) {
            if (!str_iendswith(de->d_name, ".bsa")) continue;
            if (strlen(de->d_name) < bl + 4) continue;
            char *pre = xstrndup(pl, bl);
            int match = str_istartswith(de->d_name, pre) &&
                        (de->d_name[bl] == '.' || (de->d_name[bl] == ' ' && de->d_name[bl + 1] == '-'));
            free(pre);
            if (!match) continue;
            int dup = 0;
            for (size_t k = 0; k < added.n; k++)
                if (str_ieq(added.a[k], de->d_name)) dup = 1;
            if (!dup) VEC_PUSH(mine, xstrdup(de->d_name));
        }
        if (d) closedir(d);
        for (size_t k = 0; k < mine.n; k++) {
            char *p = path_join(data, mine.a[k]);
            if (vfs_add_bsa(v, p)) VEC_PUSH(added, mine.a[k]);
            else free(mine.a[k]);
            free(p);
        }
        VEC_FREE(mine);
    }
    vfs_add_loose(v);
    log_info("%zu archives, %zu files", added.n, v->files.n);
    for (size_t i = 0; i < added.n; i++) {
        log_debug("archive %s", added.a[i]);
        free(added.a[i]);
    }
    VEC_FREE(added);
    for (size_t i = 0; i < arch.n; i++) free(arch.a[i]);
    VEC_FREE(arch);
}

static char *home_path(const char *rel)
{
    const char *h = getenv("HOME");
    return h ? path_join(h, rel) : NULL;
}

/* ---- inspect ---- */

static void list_cb(const char *name, uint32_t size, int compressed, void *ud)
{
    (void)ud;
    printf("%10u %s %s\n", size, compressed ? "z" : " ", name);
}

static int inspect(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    const char *what = argv[0], *file = argv[1];
    const char *data = NULL, *out = NULL;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--data") && i + 1 < argc) data = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) out = argv[++i];
    }
    if (!strcmp(what, "worlds") || !strcmp(what, "extract")) {
        if (!strcmp(what, "worlds")) data = file;
        if (!data) die("--data is required");
        char *pt = home_path("Library/Application Support/fnv-recomp/FalloutNV/plugins.txt");
        StrVec order = load_order(data, pt, 0);
        free(pt);
        Vfs v;
        vfs_init(&v, data);
        char *ini = home_path("Library/Application Support/fnv-recomp/My Games/FalloutNV/Fallout.ini");
        setup_vfs(&v, data, &order, ini);
        free(ini);
        if (!strcmp(what, "extract")) {
            uint8_t *d;
            size_t n;
            if (!vfs_read(&v, file, &d, &n)) die("%s is not in Data or its archives", file);
            if (out) {
                if (!write_file(out, d, n)) die("cannot write %s", out);
                printf("%s (from %s), %zu bytes -> %s\n", file, vfs_origin(&v, file), n, out);
            } else {
                fwrite(d, 1, n, stdout);
            }
            free(d);
            vfs_free(&v);
            return 0;
        }
        Esm e;
        esm_init(&e);
        if (!esm_load(&e, data, order.a, (int)order.n)) die("could not load the plugins");
        esm_finish(&e);
        Config cfg;
        memset(&cfg, 0, sizeof(cfg));
        Ctx c = {&cfg, &v, &e, {0}, {0}, 0};
        strmap_init(&c.mesh_cache);
        strmap_init(&c.image_cache);
        for (size_t i = 0; i < e.world_list.n; i++) {
            World *w = e.world_list.a[i];
            if (!w->edid) continue;
            LodSettings ls;
            int has = lodsettings_read(&c, w->edid, &ls);
            printf("%-28s %08X cells %-5zu refs %-6zu", w->edid, w->formid, w->cells.n, w->refs.n);
            if (has)
                printf(" LOD levels %d..%d root %d block %d, cells (%d,%d)-(%d,%d)", ls.min_level, ls.max_level,
                       ls.root_level, ls.block_level, ls.min_x, ls.min_y, ls.max_x, ls.max_y);
            if (w->parent) printf(" parent %08X flags 0x%x", w->parent, w->parent_flags);
            putchar('\n');
        }
        ctx_free(&c);
        esm_free(&e);
        vfs_free(&v);
        return 0;
    }
    if (!strcmp(what, "bsa")) return bsa_list(file, list_cb, NULL) ? 0 : 1;
    uint8_t *d;
    size_t n;
    if (!read_file(file, &d, &n)) die("cannot read %s", file);
    int rc = 0;
    if (!strcmp(what, "nif")) {
        rc = nif_dump(d, n, stdout) ? 0 : 1;
        NifMesh m;
        char err[256];
        if (nif_read_mesh(d, n, &m, err, sizeof(err))) {
            for (size_t i = 0; i < m.shapes.n; i++) {
                NifShape *s = &m.shapes.a[i];
                printf("shape \"%s\": %d vertices, %d triangles, diffuse %s, normal %s%s%s\n", s->name ? s->name : "",
                       s->nverts, s->ntris, s->tex_diffuse ? s->tex_diffuse : "-", s->tex_normal ? s->tex_normal : "-",
                       s->alpha_test ? ", alpha test" : "", s->double_sided ? ", double sided" : "");
            }
            nif_mesh_free(&m);
        }
    } else if (!strcmp(what, "dds")) {
        int w, h, mips;
        char fc[5];
        if (!dds_info(d, n, &w, &h, fc, &mips)) die("not a DDS");
        printf("%dx%d %s, %d mips\n", w, h, fc, mips);
    } else if (!strcmp(what, "dlod")) {
        if (n < 24) die("too short");
        printf("minimum level %d, maximum level %d, root level %d, cells (%d,%d)-(%d,%d), block level %d\n",
               (int32_t)le32(d), (int32_t)le32(d + 4), (int32_t)le32(d + 8), (int16_t)le16(d + 12),
               (int16_t)le16(d + 14), (int16_t)le16(d + 16), (int16_t)le16(d + 18), (int32_t)le32(d + 20));
    } else if (!strcmp(what, "treetypes")) {
        Rd r = rd_make(d, n);
        uint32_t cnt = rd_u32(&r);
        printf("%u types\n", cnt);
        for (uint32_t i = 0; i < cnt && !r.err; i++) {
            int32_t idx = rd_i32(&r);
            float w = rd_f32(&r), h = rd_f32(&r), u0 = rd_f32(&r), v0 = rd_f32(&r), u1 = rd_f32(&r), v1 = rd_f32(&r);
            uint32_t z = rd_u32(&r);
            printf("  %d: %.1f x %.1f  uv (%.4f,%.4f)-(%.4f,%.4f) %u\n", idx, w, h, u0, v0, u1, v1, z);
        }
    } else if (!strcmp(what, "dtl")) {
        Rd r = rd_make(d, n);
        uint32_t ng = rd_u32(&r);
        printf("%u groups\n", ng);
        for (uint32_t g = 0; g < ng && !r.err; g++) {
            uint32_t type = rd_u32(&r), cnt = rd_u32(&r);
            printf(" type %u: %u trees\n", type, cnt);
            for (uint32_t i = 0; i < cnt && !r.err; i++) {
                float x = rd_f32(&r), y = rd_f32(&r), z = rd_f32(&r), rz = rd_f32(&r), s = rd_f32(&r);
                uint32_t id = rd_u32(&r);
                rd_skip(&r, 8);
                if (i < 8) printf("   (%.1f %.1f %.1f) rot %.3f scale %.2f ref %08X\n", x, y, z, rz, s, id);
            }
        }
        if (r.err) rc = 1;
    } else {
        usage();
        rc = 2;
    }
    free(d);
    return rc;
}

/* ---- generate ---- */

static int parse_int(const char *s, int lo, int hi, const char *what)
{
    char *end;
    long v = strtol(s, &end, 10);
    if (*end || v < lo || v > hi) die("%s must be %d..%d", what, lo, hi);
    return (int)v;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage();
        return 2;
    }
    int ai = 1;
    if (!strcmp(argv[1], "inspect")) return inspect(argc - 2, argv + 2);
    if (!strcmp(argv[1], "generate")) ai = 2;
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        usage();
        return 0;
    }

    Config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.out_dir = "fnv-lodgen-output";
    cfg.do_objects = 1;
    cfg.do_trees = 1;
    cfg.require_vwd = 1;
    cfg.double_sided = 1;
    cfg.atlas_size = 8192;
    cfg.max_tex = 512;
    cfg.max_repeat = 4;
    cfg.tree_atlas_size = 2048;
    cfg.terrain_tex = 256;
    cfg.terrain_quads = 32;
    cfg.dds_format = DDS_DXT1;
    const char *plugins_txt = NULL, *ini = NULL;
    int listed = 0;
    for (int i = ai; i < argc; i++) {
        const char *a = argv[i];
        const char *next = i + 1 < argc ? argv[i + 1] : NULL;
#define NEED() (next ? (void)(i++) : die("%s needs a value", a))
        if (!strcmp(a, "--data")) NEED(), cfg.data_dir = next;
        else if (!strcmp(a, "--out")) NEED(), cfg.out_dir = next;
        else if (!strcmp(a, "--plugins")) NEED(), plugins_txt = next;
        else if (!strcmp(a, "--ini")) NEED(), ini = next;
        else if (!strcmp(a, "--order")) {
            NEED();
            if (!strcmp(next, "listed")) listed = 1;
            else if (!strcmp(next, "date")) listed = 0;
            else die("--order is listed or date");
        } else if (!strcmp(a, "--world")) {
            NEED();
            VEC_PUSH(cfg.worlds, xstrdup(next));
        }
        else if (!strcmp(a, "--objects")) cfg.do_objects = 1;
        else if (!strcmp(a, "--no-objects")) cfg.do_objects = 0;
        else if (!strcmp(a, "--trees")) cfg.do_trees = 1;
        else if (!strcmp(a, "--no-trees")) cfg.do_trees = 0;
        else if (!strcmp(a, "--terrain")) cfg.do_terrain = 1;
        else if (!strcmp(a, "--no-terrain")) cfg.do_terrain = 0;
        else if (!strcmp(a, "--all-refs")) cfg.require_vwd = 0;
        else if (!strcmp(a, "--high-all")) cfg.high_all = 1;
        else if (!strcmp(a, "--single-sided")) cfg.double_sided = 0;
        else if (!strcmp(a, "--atlas-size")) NEED(), cfg.atlas_size = parse_int(next, 256, 8192, a);
        else if (!strcmp(a, "--max-texture")) NEED(), cfg.max_tex = parse_int(next, 8, 2048, a);
        else if (!strcmp(a, "--max-repeat")) NEED(), cfg.max_repeat = parse_int(next, 1, 16, a);
        else if (!strcmp(a, "--tree-atlas-size")) NEED(), cfg.tree_atlas_size = parse_int(next, 256, 8192, a);
        else if (!strcmp(a, "--terrain-size")) NEED(), cfg.terrain_tex = parse_int(next, 16, 4096, a);
        else if (!strcmp(a, "--terrain-quads")) NEED(), cfg.terrain_quads = parse_int(next, 2, 240, a);
        else if (!strcmp(a, "--block-level")) NEED(), cfg.block_level = parse_int(next, 1, 1024, a);
        else if (!strcmp(a, "--tree-level")) NEED(), cfg.tree_level = parse_int(next, 1, 1024, a);
        else if (!strcmp(a, "--format")) {
            NEED();
            if (!strcmp(next, "dxt")) cfg.dds_format = DDS_DXT1;
            else if (!strcmp(next, "bgra")) cfg.dds_format = DDS_BGRA;
            else die("--format is dxt or bgra");
        } else if (!strcmp(a, "--write-settings")) cfg.write_settings = 1;
        else if (!strcmp(a, "--dry-run")) cfg.dry_run = 1;
        else if (!strcmp(a, "-v")) g_verbose = 1;
        else if (!strcmp(a, "-h") || !strcmp(a, "--help")) {
            usage();
            return 0;
        } else die("unknown option %s (try --help)", a);
#undef NEED
    }
    if (!cfg.data_dir) die("--data is required (the game's Data folder)");
    if (!dir_exists(cfg.data_dir)) die("%s is not a folder", cfg.data_dir);

    char *default_pt = home_path("Library/Application Support/fnv-recomp/FalloutNV/plugins.txt");
    if (!plugins_txt && default_pt && file_exists(default_pt)) plugins_txt = default_pt;
    char *default_ini = home_path("Library/Application Support/fnv-recomp/My Games/FalloutNV/Fallout.ini");
    if (!ini && default_ini && file_exists(default_ini)) ini = default_ini;

    StrVec order = load_order(cfg.data_dir, plugins_txt, listed);
    if (!order.n) die("no plugins to load");
    log_info("load order (%zu plugins):", order.n);
    for (size_t i = 0; i < order.n; i++) log_info("  %02zX %s", i, order.a[i]);

    Vfs vfs;
    vfs_init(&vfs, cfg.data_dir);
    setup_vfs(&vfs, cfg.data_dir, &order, ini);

    Esm esm;
    esm_init(&esm);
    esm.want_land = cfg.do_terrain;
    if (!esm_load(&esm, cfg.data_dir, order.a, (int)order.n)) die("could not load the plugins");
    esm_finish(&esm);

    Ctx c;
    memset(&c, 0, sizeof(c));
    c.cfg = &cfg;
    c.vfs = &vfs;
    c.esm = &esm;
    strmap_init(&c.mesh_cache);
    strmap_init(&c.image_cache);

    /* worlds */
    VEC(World *) worlds = {0};
    VEC(LodSettings) settings = {0};
    for (size_t i = 0; i < esm.world_list.n; i++) {
        World *w = esm.world_list.a[i];
        if (!w->edid || !w->rec) continue;
        int wanted = 0;
        for (size_t k = 0; k < cfg.worlds.n; k++)
            if (str_ieq(cfg.worlds.a[k], w->edid)) wanted = 1;
        LodSettings ls;
        int has = lodsettings_read(&c, w->edid, &ls);
        if (cfg.worlds.n ? !wanted : !has) continue;
        if (w->parent && (w->parent_flags & 0x2)) {
            log_info("%s uses its parent's LOD; skipped", w->edid);
            continue;
        }
        if (!has) {
            lodsettings_default(w, &ls);
            log_info("%s: no LOD settings in the game; using levels %d..%d, root %d at (%d,%d)", w->edid, ls.min_level,
                     ls.max_level, ls.root_level, ls.min_x, ls.min_y);
            if (cfg.write_settings) lodsettings_write(&c, w->edid, &ls);
        }
        if (cfg.block_level) ls.block_level = cfg.block_level;
        if (ls.block_level <= 0) ls.block_level = 8;
        VEC_PUSH(worlds, w);
        VEC_PUSH(settings, ls);
    }
    for (size_t k = 0; k < cfg.worlds.n; k++)
        if (!esm_world_by_name(&esm, cfg.worlds.a[k])) log_warn("no worldspace %s in the load order", cfg.worlds.a[k]);
    if (!worlds.n) die("no worldspaces to generate LOD for");

    int ok = 1;
    for (size_t i = 0; i < worlds.n; i++) {
        World *w = worlds.a[i];
        LodSettings *ls = &settings.a[i];
        log_info("%s: levels %d..%d, root %d at (%d,%d), blocks of %d cells", w->edid, ls->min_level, ls->max_level,
                 ls->root_level, ls->min_x, ls->min_y, ls->block_level);
        if (cfg.do_objects) ok &= gen_objects(&c, w, ls);
        if (cfg.do_terrain) ok &= gen_terrain(&c, w, ls);
    }
    if (cfg.do_trees) ok &= gen_trees_all(&c, worlds.a, settings.a, (int)worlds.n);
    log_info("%s %d files%s%s", cfg.dry_run ? "would write" : "wrote", c.files_written, cfg.dry_run ? "" : " to ",
             cfg.dry_run ? "" : cfg.out_dir);

    VEC_FREE(worlds);
    VEC_FREE(settings);
    ctx_free(&c);
    esm_free(&esm);
    vfs_free(&vfs);
    for (size_t i = 0; i < order.n; i++) free(order.a[i]);
    VEC_FREE(order);
    for (size_t i = 0; i < cfg.worlds.n; i++) free(cfg.worlds.a[i]);
    VEC_FREE(cfg.worlds);
    free(default_pt);
    free(default_ini);
    return ok ? 0 : 1;
}
