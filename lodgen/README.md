# fnv-lodgen

A native distant-LOD generator for Fallout: New Vegas, for the Mac port. It reads the game's `Data` folder and load
order and writes the files the game's own LOD loaders read: object LOD, tree LOD and (experimental) terrain LOD.
No Windows tools, Wine or xEdit are involved.

## Build and run

```
make                 # ./fnv-lodgen (Xcode command line tools; needs only zlib)
make test            # synthetic-data tests (Python 3; PyFFI and Pillow are used when installed)

./fnv-lodgen --data "/path/to/Fallout New Vegas/Data" --out lod-output
```

Install `lod-output` as a mod (or copy it into `Data`). Loose files have to win over the archives, as for any LOD mod.

By default the active plugins come from the port's
`~/Library/Application Support/fnv-recomp/FalloutNV/plugins.txt`, ordered as the game orders them (masters first,
then by file date); `--order listed` keeps the order plugins.txt lists them in. Archives are the `SArchiveList` of
the port's `Fallout.ini` (or the game's defaults) plus every archive named after an active plugin.

LOD is made for every worldspace the game has LOD settings for (`Data\LODSettings\<world>.DLODSettings`), or for the
worlds named with `--world`. `fnv-lodgen --help` lists every option.

## What it makes

| Kind | Files | Made from |
|---|---|---|
| Object LOD | `Meshes\Landscape\LOD\<world>\Blocks\<world>.Level<L>.X<x>.Y<y>.NIF` (near ring) and `...Level<L>.High.X<x>.Y<y>.NIF` (far ring), `Textures\Landscape\LOD\<world>\Blocks\<world>.Buildings.dds` and `_n.dds` | References whose reference or base is Visible When Distant (or whose base has Has Tree LOD) and whose model has a `<model>_lod.nif`; static collections without their own LOD model are built from their parts |
| Tree LOD | `Meshes\Landscape\LOD\<world>\Trees\TreeTypes.lst`, `...\Trees\<world>.Level<L>.X<x>.Y<y>.DTL`, `Textures\Landscape\Trees\TreeDeadLOD.dds` | TREE (SpeedTree) references and their billboards (`Textures\Trees\Billboards\<tree>.dds`) |
| Terrain LOD (`--terrain`) | `Meshes\Landscape\LOD\<world>\<world>.Level<L>.X<x>.Y<y>.NIF`, `Textures\Landscape\LOD\<world>\Diffuse\` and `Normals\<world>.n.Level<L>.X<x>.Y<y>.dds` | LAND heights, layers and vertex colours |

Each object block is laid out as the game's own are: a `BSMultiBoundNode` root with a world-space box
(`BSMultiBound`, `BSMultiBoundAABB`), nothing named, and under it one `BSSegmentedTriShape` placed at the block's corner
with its vertices relative to it, a tangent space, no vertex colours, the shader flags 0x2000 / 0x4 and the atlas
named from `Data\Textures\...`. The root has to be a `BSMultiBoundNode`: the game asks every loaded block for its
multi-bound and stops on a plain `NiNode`. The shape has one segment per cell (segment = (cell x − block x) × L + (cell
y − block y)), which the game needs to hide the LOD of loaded cells. Near-ring blocks hold every LOD object; far-ring
(`.High.`) blocks hold the references flagged High Priority LOD (`--high-all` puts everything in both). Where the game
already has a block and nothing is left there, an empty block replaces it.

Most FNV LOD comes from statics with `_lod.nif` models (FNVLODGen Resources is one source of them); TREE records are
rare in FNV, and FNV ships no tree billboards of its own.

`fnv-lodgen inspect nif|dds|bsa|dlod|dtl|treetypes <file>` prints those files; `inspect worlds <Data>` lists the
worldspaces with their LOD settings, and `inspect extract <game path> --data <Data> --out <file>` copies a file out of
the archives (for comparing with the game's own LOD).

## How the formats were worked out

File names, the DLODSettings layout, the DTL and TreeTypes.lst layouts, the block structure (root node, child 0 a
segmented shape with a shader property), the segment order, the near/far (`.High.`) choice and the rotation
convention of references all come from the game's own code as the FNV decompilation (`decomp/`, CC0) shows it:
`BGSTerrainManager`, `BGSTerrainNode`, `BGSDistantObjectBlock`, `BGSDistantTreeBlock`, `BGSTerrainChunk`,
`BSSegmentedTriShape` and `NiMatrix3`. NIF block layouts follow the NifTools `nif.xml` description (BSD) and plugin
record layouts the xEdit definitions (MPL-2.0); both were read as documentation, no code or data was copied from
them. Nothing from FNVLODGen / xLODGen was used. The tests build their own data and use no game or mod files.

## Checked in the game

Object LOD for WastelandNV, made from the game's own files, was put in place of the game's and looked at from the air
over Novac on the Mac port beside the game's own LOD: the same pylons, towers, roads, buildings and rocks, lit the
same. Without the tangent space the far roads and rocks came out too bright; without the `BSMultiBoundNode` root the
game stopped while loading. The first block compared (`Level4.X16.Y-36`) has the game's vertex and triangle counts and
the same size of geometry data.

With FNVLODGen Resources installed as well (its plugin turned on), the same run finds 31,384 LOD objects where the
game's files alone give 17,551, and the view matched a LOD set pre-made with FNVLODGen from the same spots.

Textures: the atlas is made from the LOD textures the game would load, so a loose retexture of one is used (12 of
the 141 in that run). Most of the game's LOD textures are 64 or 128 pixels, and the atlas is no sharper than they
are. A loose "colour" texture that is in fact a normal map (one retexture pack ships one) is passed over for the
archives' copy, with a warning.

## Not yet checked against the game

The tests check the files against the formats, but these need a run of the game (or a comparison with the game's
own LOD files via `inspect`) to settle:

- The tree block level: the game asks `BGSTerrainManager::GetTreeLevel()`, whose value the decompilation does not
  show; DTLs are written at the object block level (`--tree-level` changes it).
- Shader flags of the terrain chunks (those of object blocks are the game's own).
- Terrain: the orientation of the chunk textures, the space of the normal maps, and water LOD (not made).
- Settings for worlds the game has none for are a guess (levels 4–32, blocks of 8); `--write-settings` writes them.

## License

GPL-3.0-or-later, like the rest of this project.
