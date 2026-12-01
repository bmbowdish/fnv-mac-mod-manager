#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Braden Bowdish
# Builds a small synthetic game (plugins, an archive, loose files, LOD meshes and textures), runs fnv-lodgen on it and
# checks what it writes: file names, NIF structure (read back here, and by PyFFI when it is installed), segments,
# placement and rotation of objects, atlas colours, tree LOD files and terrain heights.
#   python3 tests/run_tests.py ./fnv-lodgen [--keep DIR]
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import fixtures as fx  # noqa: E402

FAILS = []


def check(cond, what):
    if cond:
        print('  ok   ' + what)
    else:
        print('  FAIL ' + what)
        FAILS.append(what)


# ---------------------------------------------------------------- the synthetic game

M = 0x00000000  # Test.esm load index 0
WORLD = 0x0000A000
STAT_ROCK, STAT_HOUSE, STAT_CARD, STAT_NOLOD, SCOL, TREE, LTEX, TXST, STAT_ARROW = \
    0x800, 0x801, 0x802, 0x803, 0x804, 0x805, 0x806, 0x807, 0x808
VWD, HIGH, DISABLED, DELETED, TREELOD = 0x8000, 0x10000, 0x800, 0x20, 0x40

REFS = {}


def place(cx, cy, fx_=0.5, fy=0.5, z=100.0):
    return ((cx + fx_) * 4096.0, (cy + fy) * 4096.0, z)


def build(root):
    data = os.path.join(root, 'Data')
    os.makedirs(data)
    # base objects
    bases = [
        fx.record('STAT', STAT_ROCK, [fx.edid('Rock01'), fx.modl('Landscape\\Rocks\\Rock01.NIF')], flags=VWD),
        fx.record('STAT', STAT_HOUSE, [fx.edid('House01'), fx.modl('Architecture\\House01.nif')], compress=True),
        fx.record('STAT', STAT_CARD, [fx.edid('Card01'), fx.modl('Landscape\\Trees\\Card01.nif')], flags=TREELOD),
        fx.record('STAT', STAT_NOLOD, [fx.edid('NoLod'), fx.modl('Clutter\\NoLod.nif')], flags=VWD),
        fx.record('STAT', STAT_ARROW, [fx.edid('Arrow'), fx.modl('Test\\Arrow.nif')], flags=VWD),
    ]
    scol = fx.record('SCOL', SCOL, [fx.edid('Scol01'), fx.modl('SCOL\\Test.esm\\CM00000804.NIF'),
                                    fx.sub('ONAM', struct.pack('<I', STAT_ROCK)),
                                    fx.sub('DATA', struct.pack('<7f', -500, 0, 0, 0, 0, 0, 1) +
                                           struct.pack('<7f', 500, 0, 0, 0, 0, 0, 1))], flags=VWD)
    tree = fx.record('TREE', TREE, [fx.edid('Joshua'), fx.modl('\\TreeJoshua.spt'), fx.sub('ICON', 'TreeJoshuaLeaf.dds'),
                                    fx.sub('BNAM', struct.pack('<2f', 300, 500))], flags=TREELOD)
    txst = fx.record('TXST', TXST, [fx.edid('DirtTex'), fx.sub('TX00', 'landscape\\dirt01.dds')])
    ltex = fx.record('LTEX', LTEX, [fx.edid('Dirt'), fx.sub('TNAM', struct.pack('<I', TXST))])

    # refs
    REFS.update({
        'rock': (0x9001, STAT_ROCK, place(1, 2), (0, 0, 0.5), 2.0, 0),
        'house_vwd_high': (0x9002, STAT_HOUSE, place(9, 1), (0, 0, 0), None, VWD | HIGH),
        'house_plain': (0x9003, STAT_HOUSE, place(10, 1), (0, 0, 0), None, 0),
        'rock_disabled': (0x9004, STAT_ROCK, place(2, 2), (0, 0, 0), None, DISABLED),
        'parent': (0x9006, STAT_NOLOD, place(5, 5), (0, 0, 0), None, 0),
        'card': (0x9008, STAT_CARD, place(-3, -5), (0, 0, 0), None, 0),
        'nolod': (0x9009, STAT_NOLOD, place(4, 4), (0, 0, 0), None, 0),
        'scol': (0x900A, SCOL, place(3, 3), (0, 0, 0), None, 0),
        'rock_moved': (0x900C, STAT_ROCK, place(0, 0), (0, 0, 0), None, 0),
        'rock_deleted': (0x900D, STAT_ROCK, place(6, 6), (0, 0, 0), None, 0),
        'arrow': (0x900E, STAT_ARROW, (2 * 4096 + 2048, 6 * 4096 + 2048, 0), (0, 0, math.pi / 2), None, 0),
    })

    def r(name, **kw):
        fid, base, pos, rot, scale, flags = REFS[name]
        return fx.refr(fid, base, pos, rot, scale, flags, **kw)

    persistent = [r('house_vwd_high')]
    temp_by_cell = {}

    def put(cx, cy, rec):
        temp_by_cell.setdefault((cx, cy), []).append(rec)

    put(1, 2, r('rock'))
    put(10, 1, r('house_plain'))
    put(2, 2, r('rock_disabled'))
    put(5, 5, fx.refr(0x9005, STAT_ROCK, place(5, 5, 0.25), parent=0x9006, opposite=True))  # parent on: hidden
    put(5, 5, fx.refr(0x9007, STAT_ROCK, place(5, 5, 0.75), parent=0x9006))  # parent on: shown
    put(5, 5, r('parent'))
    put(-3, -5, r('card'))
    put(4, 4, r('nolod'))
    put(3, 3, r('scol'))
    put(0, 0, r('rock_moved'))
    put(6, 6, r('rock_deleted'))
    put(2, 6, r('arrow'))
    for i, (cx, cy) in enumerate([(1, 1), (1, 1), (9, 9)]):
        put(cx, cy, fx.refr(0x9100 + i, TREE, place(cx, cy, 0.2 + 0.3 * i), (0, 0, 0.25), 1.5))

    # cells with land in 0..7 x 0..7, heights rising to the east and north
    def heights(cx, cy):
        return [[8 * ((cx * 32 + x) + (cy * 32 + y)) for x in range(33)] for y in range(33)]

    cell_ids = {}
    nid = 0xC000
    for cx in range(-4, 12):
        for cy in range(-6, 12):
            cell_ids[(cx, cy)] = nid
            nid += 2
    blocks = {}
    for (cx, cy), cid in cell_ids.items():
        children = []
        if 0 <= cx < 8 and 0 <= cy < 8:
            children.append(fx.land(cid + 1, heights(cx, cy), LTEX))
        children += temp_by_cell.get((cx, cy), [])
        recs = [fx.cell(cid, cx, cy)]
        if children:
            recs.append(fx.group(cid, 6, [fx.group(cid, 9, children)]))
        bkey = (cx // 32, cy // 32)
        skey = (cx // 8, cy // 8)
        blocks.setdefault(bkey, {}).setdefault(skey, []).extend(recs)
    world_children = [fx.record('CELL', 0xB000, [fx.sub('DATA', b'\x02')], flags=0x400),
                      fx.group(0xB000, 6, [fx.group(0xB000, 8, persistent)])]
    for bkey, subs in blocks.items():
        world_children.append(fx.group(0, 4, [fx.group(0, 5, recs) for recs in subs.values()]))
    wrld = fx.record('WRLD', WORLD, [fx.edid('TestWorld'), fx.sub('DNAM', struct.pack('<2f', -2048, 0)),
                                     fx.sub('DATA', b'\x00')])
    esm = fx.tes4([], True)
    esm += fx.group('STAT', 0, bases) + fx.group('SCOL', 0, [scol]) + fx.group('TREE', 0, [tree])
    esm += fx.group('TXST', 0, [txst]) + fx.group('LTEX', 0, [ltex])
    esm += fx.group('WRLD', 0, [wrld, fx.group(WORLD, 1, world_children)])
    with open(os.path.join(data, 'Test.esm'), 'wb') as f:
        f.write(esm)

    # Test.esp: moves rock_moved to cell (12,12), deletes rock_deleted. Master index 0 = Test.esm.
    fid, base, pos, rot, scale, flags = REFS['rock_moved']
    moved = fx.refr(fid, base, place(12, 12), rot, scale, flags)
    deleted = fx.record('REFR', REFS['rock_deleted'][0], [], flags=DELETED)
    esp = fx.tes4(['Test.esm'], False)
    esp += fx.group('WRLD', 0, [wrld, fx.group(WORLD, 1, [
        fx.group(0, 4, [fx.group(0, 5, [fx.cell(cell_ids[(6, 6)], 6, 6),
                                        fx.group(cell_ids[(6, 6)], 6, [fx.group(cell_ids[(6, 6)], 9, [deleted])])])]),
        fx.group(0, 4, [fx.group(0, 5, [fx.record('CELL', 0x0100D000, [fx.sub('DATA', b'\x02'),
                                                                   fx.sub('XCLC', struct.pack('<iiB3x', 12, 12, 0))]),
                                        fx.group(0x0100D000, 6, [fx.group(0x0100D000, 9, [moved])])])])])])
    with open(os.path.join(data, 'Test.esp'), 'wb') as f:
        f.write(esp)

    # meshes and textures: most in Test.bsa (loads with Test.esm), the rock texture also loose (wins)
    green = fx.dds_dxt1_solid(64, 64, (0, 200, 0))
    red = fx.dds_bgra(32, 32, lambda x, y: (220, 10, 10, 255))
    arch = {
        'meshes\\landscape\\rocks\\rock01_lod.nif': fx.box_mesh(50, 'textures\\landscape\\rocks\\rock01_lod.dds',
                                                                uv_repeat=2.0),
        'meshes\\architecture\\house01_lod.nif': fx.box_mesh(200, 'textures\\architecture\\house_lod.dds',
                                                             'textures\\architecture\\house_lod_n.dds', strips=True,
                                                             node_t=(0, 0, 200)),
        'meshes\\test\\arrow_lod.nif': fx.arrow_mesh('textures\\test\\arrow.dds'),
        'textures\\landscape\\rocks\\rock01_lod.dds': green,
        'textures\\architecture\\house_lod.dds': fx.dds_dxt1_solid(128, 64, (40, 40, 200)),
        'textures\\architecture\\house_lod_n.dds': fx.dds_bgra(16, 16, lambda x, y: (128, 128, 255, 77)),
        'textures\\test\\arrow.dds': fx.dds_dxt1_solid(8, 8, (250, 250, 0)),
        'textures\\trees\\billboards\\treejoshua.dds': fx.dds_bgra(64, 128, lambda x, y: (30, 160, 30, 255 if 10 < x < 54 else 0)),
        'textures\\landscape\\dirt01.dds': fx.dds_dxt1_solid(32, 32, (150, 110, 60)),
        'lodsettings\\testworld.dlodsettings': struct.pack('<iiihhhhi', 4, 32, 32, -16, -16, 15, 15, 8),
        # a block the game already has, where nothing will be: it must be replaced by an empty one
        'meshes\\landscape\\lod\\testworld\\blocks\\testworld.level8.x-16.y-16.nif': fx.box_mesh(10, 'x.dds'),
    }
    fx.write_bsa(os.path.join(data, 'Test.bsa'), arch)
    loose = os.path.join(data, 'Textures', 'Landscape', 'Rocks')
    os.makedirs(loose)
    with open(os.path.join(loose, 'Rock01_LOD.dds'), 'wb') as f:
        f.write(red)
    os.makedirs(os.path.join(data, 'meshes', 'landscape', 'trees'))
    with open(os.path.join(data, 'meshes', 'landscape', 'trees', 'card01_lod.nif'), 'wb') as f:
        f.write(fx.card_mesh('textures\\landscape\\trees\\card01lod.dds', 'textures\\landscape\\trees\\card01lod_n.dds'))
    os.makedirs(os.path.join(data, 'textures', 'landscape', 'trees'))
    with open(os.path.join(data, 'textures', 'landscape', 'trees', 'card01lod.dds'), 'wb') as f:
        f.write(fx.dds_bgra(32, 32, lambda x, y: (90, 60, 30, 255 if 8 < x < 24 else 0)))
    with open(os.path.join(root, 'plugins.txt'), 'w') as f:
        f.write('# test\nTest.esm\nTest.esp\n')
    return data


# ---------------------------------------------------------------- reading the output back

class NifReader:
    """Reads the blocks fnv-lodgen writes (NiNode, BSSegmentedTriShape/NiTriShape, BSShaderPPLightingProperty,
    BSShaderTextureSet, NiTriShapeData) and checks every block is exactly its declared size."""

    def __init__(self, data):
        self.d = data
        p = data.index(b'\n') + 1
        assert data[:p] == b'Gamebryo File Format, Version 20.2.0.7\n'
        ver, endian, user, nb, bsver = struct.unpack_from('<IBIII', data, p)
        assert (ver, user, bsver) == (0x14020007, 11, 34), (hex(ver), user, bsver)
        p += 17
        for _ in range(3):
            p += 1 + data[p]
        nt, = struct.unpack_from('<H', data, p)
        p += 2
        types = []
        for _ in range(nt):
            l, = struct.unpack_from('<I', data, p)
            types.append(data[p + 4:p + 4 + l].decode())
            p += 4 + l
        idx = struct.unpack_from('<%dH' % nb, data, p)
        p += 2 * nb
        sizes = struct.unpack_from('<%dI' % nb, data, p)
        p += 4 * nb
        ns, _ = struct.unpack_from('<II', data, p)
        p += 8
        self.strings = []
        for _ in range(ns):
            l, = struct.unpack_from('<I', data, p)
            self.strings.append(data[p + 4:p + 4 + l].decode())
            p += 4 + l
        ng, = struct.unpack_from('<I', data, p)
        p += 4 + 4 * ng
        self.blocks = []
        for i in range(nb):
            self.blocks.append((types[idx[i]], data[p:p + sizes[i]]))
            p += sizes[i]
        nroots, root = struct.unpack_from('<Ii', data, p)
        assert nroots == 1 and root == 0 and p + 8 == len(data)
        self.parsed = [self.parse(t, b) for t, b in self.blocks]

    def parse(self, t, b):
        o = {'type': t}
        p = 0
        if t in ('NiNode', 'BSMultiBoundNode', 'BSSegmentedTriShape', 'NiTriShape', 'BSShaderPPLightingProperty'):
            name, nextra, ctrl = struct.unpack_from('<iIi', b, p)
            o['name'] = self.strings[name] if name >= 0 else None
            p += 12 + 4 * nextra
        if t in ('NiNode', 'BSMultiBoundNode', 'BSSegmentedTriShape', 'NiTriShape'):
            o['flags'], = struct.unpack_from('<I', b, p)
            o['t'] = struct.unpack_from('<3f', b, p + 4)
            p += 4 + 12 + 36 + 4
            nprop, = struct.unpack_from('<I', b, p)
            o['props'] = struct.unpack_from('<%di' % nprop, b, p + 4)
            p += 4 + 4 * nprop + 4
        if t in ('NiNode', 'BSMultiBoundNode'):
            nc, = struct.unpack_from('<I', b, p)
            o['children'] = struct.unpack_from('<%di' % nc, b, p + 4)
            p += 4 + 4 * nc
            ne, = struct.unpack_from('<I', b, p)
            p += 4 + 4 * ne
            if t == 'BSMultiBoundNode':
                o['multibound'], = struct.unpack_from('<i', b, p)
                p += 4
        elif t == 'BSMultiBound':
            o['data'], = struct.unpack_from('<i', b, p)
            p += 4
        elif t == 'BSMultiBoundAABB':
            o['center'] = struct.unpack_from('<3f', b, p)
            o['extent'] = struct.unpack_from('<3f', b, p + 12)
            p += 24
        elif t in ('BSSegmentedTriShape', 'NiTriShape'):
            o['data'], skin, nmat, active, upd = struct.unpack_from('<iiIiB', b, p)
            p += 17
            if t == 'BSSegmentedTriShape':
                n, = struct.unpack_from('<I', b, p)
                p += 4
                o['segments'] = []
                for _ in range(n):
                    o['segments'].append(struct.unpack_from('<BII', b, p))
                    p += 9
        elif t == 'BSShaderPPLightingProperty':
            sf, st, f1, f2, env, clamp, ts = struct.unpack_from('<HIIIfIi', b, p)
            o.update(flags1=f1, flags2=f2, texset=ts)
            p += 26 + 16
        elif t == 'BSShaderTextureSet':
            n, = struct.unpack_from('<I', b, p)
            p += 4
            o['tex'] = []
            for _ in range(n):
                l, = struct.unpack_from('<I', b, p)
                o['tex'].append(b[p + 4:p + 4 + l].decode())
                p += 4 + l
        elif t == 'NiTriShapeData':
            gid, nv, keep, comp, hasv = struct.unpack_from('<iHBBB', b, p)
            p += 9
            o['verts'] = [struct.unpack_from('<3f', b, p + 12 * i) for i in range(nv)]
            p += 12 * nv
            flags, hasn = struct.unpack_from('<HB', b, p)
            p += 3
            o['normals'] = [struct.unpack_from('<3f', b, p + 12 * i) for i in range(nv)] if hasn else None
            p += 12 * nv if hasn else 0
            o['tangents'] = o['bitangents'] = None
            if hasn and flags & 0x1000:
                o['tangents'] = [struct.unpack_from('<3f', b, p + 12 * i) for i in range(nv)]
                p += 12 * nv
                o['bitangents'] = [struct.unpack_from('<3f', b, p + 12 * i) for i in range(nv)]
                p += 12 * nv
            o['bound'] = struct.unpack_from('<4f', b, p)
            p += 16
            hasc = b[p]
            p += 1
            p += 16 * nv if hasc else 0
            o['uv'] = [struct.unpack_from('<2f', b, p + 8 * i) for i in range(nv)] if flags & 1 else None
            p += 8 * nv if flags & 1 else 0
            cons, add = struct.unpack_from('<Hi', b, p)
            p += 6
            ntri, npts, hast = struct.unpack_from('<HIB', b, p)
            p += 7
            assert npts == ntri * 3 and hast == 1
            o['tris'] = [struct.unpack_from('<3H', b, p + 6 * i) for i in range(ntri)]
            p += 6 * ntri
            ng, = struct.unpack_from('<H', b, p)
            p += 2
        assert p == len(b), '%s: parsed %d of %d bytes' % (t, p, len(b))
        return o

    def shape(self):
        root = self.parsed[0]
        g = self.parsed[root['children'][0]]
        d = dict(self.parsed[g['data']])
        tx, ty, tz = g['t']   # an object LOD block's vertices are relative to the shape's place: given in world space
        d['local'] = d['verts']
        d['verts'] = [(x + tx, y + ty, z + tz) for x, y, z in d['verts']]
        return root, g, d, self.parsed[g['props'][0]], \
            self.parsed[self.parsed[g['props'][0]]['texset']]


def pyffi_check(path):
    try:
        import time
        if not hasattr(time, 'clock'):
            time.clock = time.perf_counter
        import warnings
        warnings.simplefilter('ignore')
        from pyffi.formats.nif import NifFormat
    except Exception:
        return None
    data = NifFormat.Data()
    with open(path, 'rb') as f:
        data.inspect(f)
        data.read(f)
    out = []
    for b in data.blocks:
        out.append(type(b).__name__)
    return data, out


def decode_dds(path):
    try:
        from PIL import Image
    except ImportError:
        return None
    im = Image.open(path)
    im.load()
    return im.convert('RGBA')


def run(tool, args, cwd):
    r = subprocess.run([tool] + args, cwd=cwd, capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def rot_engine(rx, ry, rz):
    """NiMatrix3::FromEulerAnglesXYZ, the engine's clockwise rotations, X * (Y * Z)."""
    sx, cx, sy, cy, sz, cz = math.sin(rx), math.cos(rx), math.sin(ry), math.cos(ry), math.sin(rz), math.cos(rz)
    X = [[1, 0, 0], [0, cx, sx], [0, -sx, cx]]
    Y = [[cy, 0, -sy], [0, 1, 0], [sy, 0, cy]]
    Z = [[cz, sz, 0], [-sz, cz, 0], [0, 0, 1]]

    def mul(a, b):
        return [[sum(a[i][k] * b[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mul(X, mul(Y, Z))


def main():
    tool = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else './fnv-lodgen')
    keep = None
    if '--keep' in sys.argv:
        keep = sys.argv[sys.argv.index('--keep') + 1]
    root = keep or tempfile.mkdtemp(prefix='lodgen-test-')
    if keep:
        shutil.rmtree(root, ignore_errors=True)
        os.makedirs(root)
    data = build(root)
    out = os.path.join(root, 'out')
    rc, log = run(tool, ['--data', data, '--out', out, '--plugins', os.path.join(root, 'plugins.txt'),
                         '--order', 'listed', '--ini', '/nonexistent', '--max-texture', '64', '--atlas-size', '512',
                         '--tree-atlas-size', '256', '-v'], root)
    print(log)
    check(rc == 0, 'generate exits 0')

    B = os.path.join(out, 'meshes', 'landscape', 'lod', 'testworld', 'blocks')

    def block(x, y, high=False):
        return os.path.join(B, 'testworld.level8.%sx%d.y%d.nif' % ('high.' if high else '', x, y))

    print('object LOD files')
    for (x, y) in [(0, 0), (8, 0), (-8, -8), (8, 8)]:
        check(os.path.exists(block(x, y)), 'block %d,%d written' % (x, y))
    check(os.path.exists(block(8, 0, True)), 'high block 8,0 written (High Priority LOD reference)')
    check(not os.path.exists(block(0, 0, True)), 'no high block where no reference is High Priority')
    check(os.path.exists(block(-16, -16)), 'empty block written over the game\'s own at -16,-16')
    names = sorted(os.listdir(B))
    check(all(n == n.lower() for n in names), 'file names are lower case')
    check(os.path.exists(os.path.join(out, 'textures', 'landscape', 'lod', 'testworld', 'blocks',
                                      'testworld.buildings.dds')), 'atlas written')
    check(os.path.exists(os.path.join(out, 'textures', 'landscape', 'lod', 'testworld', 'blocks',
                                      'testworld.buildings_n.dds')), 'normal atlas written')

    print('block structure')
    for path in [os.path.join(B, n) for n in names]:
        nr = NifReader(open(path, 'rb').read())
        root_, g, d, sp, ts = nr.shape()
        segs = g['segments']
        ok = g['type'] == 'BSSegmentedTriShape' and len(segs) == 64
        start = 0
        for flags, first, num in segs:
            ok &= first == start
            start += num * 3
        ok &= start == len(d['tris']) * 3
        ok &= max(max(t) for t in d['tris']) < len(d['verts'])
        ok &= ts['tex'][0].lower() == 'data\\textures\\landscape\\lod\\testworld\\blocks\\testworld.buildings.dds'
        ok &= ts['tex'][1].lower() == 'data\\textures\\landscape\\lod\\testworld\\blocks\\testworld.buildings_n.dds'
        # as the game's own blocks: a BSMultiBoundNode root whose box holds every vertex, nothing named, the
        # shape at the block's corner, a tangent space square to the normals
        ok &= root_['type'] == 'BSMultiBoundNode' and root_['name'] is None and g['name'] is None
        ok &= root_['flags'] == 0x8080E and g['flags'] == 0x8000E and sp['flags1'] == 0x2000 and sp['flags2'] == 0x4
        mb = nr.parsed[root_['multibound']]
        box = nr.parsed[mb['data']]
        ok &= mb['type'] == 'BSMultiBound' and box['type'] == 'BSMultiBoundAABB'
        for v in d['verts']:
            ok &= all(abs(v[i] - box['center'][i]) <= box['extent'][i] + 0.01 for i in range(3))
        ok &= g['t'][0] % 4096 == 0 and g['t'][1] % 4096 == 0 and g['t'][2] == 0
        if d['verts']:
            ok &= d['tangents'] is not None and d['bitangents'] is not None
            for n, t, b in zip(d['normals'], d['tangents'], d['bitangents']):
                ok &= abs(sum(n[i] * b[i] for i in range(3))) < 0.01 and abs(sum(t[i] * b[i] for i in range(3))) < 0.01
                ok &= abs(sum(b[i] * b[i] for i in range(3)) - 1) < 0.01
        ok &= (sp['flags2'] & 0x4) != 0
        check(ok, '%s: 64 segments covering %d triangles, atlas textures' % (os.path.basename(path), len(d['tris'])))
        pf = pyffi_check(path)
        if pf is not None:
            _, types = pf
            check(types[:2] == ['BSMultiBoundNode', 'BSSegmentedTriShape'], '%s read by PyFFI: %s' % (os.path.basename(path), types))

    def seg_tris(path, seg):
        nr = NifReader(open(path, 'rb').read())
        _, g, d, _, _ = nr.shape()
        f, first, num = g['segments'][seg]
        tris = d['tris'][first // 3:first // 3 + num]
        vs = sorted({i for t in tris for i in t})
        return nr, d, tris, [d['verts'][i] for i in vs]

    print('placement')
    # rock: cube of half 50, scale 2, rotated 0.5 rad, cell (1,2) -> segment 1*8+2 of block 0,0
    _, d, tris, verts = seg_tris(block(0, 0), 1 * 8 + 2)
    check(len(tris) == 12, 'rock in segment 10: 12 triangles (got %d)' % len(tris))
    R = rot_engine(0, 0, 0.5)
    P = place(1, 2)
    expect = set()
    for sx in (-50, 50):
        for sy in (-50, 50):
            for sz in (-50, 50):
                v = [sx * 2, sy * 2, sz * 2]
                w = [sum(R[i][k] * v[k] for k in range(3)) + P[i] for i in range(3)]
                expect.add(tuple(round(c, 1) for c in w))
    got = {tuple(round(c, 1) for c in v) for v in verts}
    check(got == expect, 'rock corners where the engine would put them')
    # enable parents: 0x9007 shown (cell 5,5 -> block 0,0 seg 45), 0x9005 hidden
    _, _, tris, verts = seg_tris(block(0, 0), 5 * 8 + 5)
    check(len(tris) == 12, 'enable parent: only the non-opposite child is drawn (12 triangles, got %d)' % len(tris))
    check(all(v[0] > 5.5 * 4096 for v in verts), 'enable parent: the drawn child is the one at x 5.75')
    # disabled / deleted / no LOD model / not visible when distant
    _, _, tris, _ = seg_tris(block(0, 0), 2 * 8 + 2)
    check(len(tris) == 0, 'initially disabled reference left out')
    _, _, tris, _ = seg_tris(block(0, 0), 6 * 8 + 6)
    check(len(tris) == 0, 'reference deleted by the later plugin left out')
    _, _, tris, _ = seg_tris(block(0, 0), 0)
    check(len(tris) == 0, 'moved reference no longer at its old place')
    _, _, tris, _ = seg_tris(block(8, 8), (12 - 8) * 8 + (12 - 8))
    check(len(tris) == 12, 'moved reference at its new place (cell 12,12)')
    _, _, tris, _ = seg_tris(block(8, 0), (10 - 8) * 8 + 1)
    check(len(tris) == 0, 'reference not visible when distant left out')
    # static collection: two rocks at +-500 along x around cell (3,3)
    _, _, tris, verts = seg_tris(block(0, 0), 3 * 8 + 3)
    check(len(tris) == 24, 'static collection: both parts (24 triangles, got %d)' % len(tris))
    cx = place(3, 3)[0]
    check(min(v[0] for v in verts) < cx - 400 and max(v[0] for v in verts) > cx + 400, 'static collection parts placed')
    # house: strips under a node raised 200
    _, _, tris, verts = seg_tris(block(8, 0), (9 - 8) * 8 + 1)
    check(len(tris) == 12, 'house from strips: 12 triangles (got %d)' % len(tris))
    check(abs(min(v[2] for v in verts) - 100) < 0.5 and abs(max(v[2] for v in verts) - 500) < 0.5,
          'house: child node translation applied (z 100..500)')
    _, _, tris, _ = seg_tris(block(8, 0, True), (9 - 8) * 8 + 1)
    check(len(tris) == 12, 'house in the high block')
    # card: Has Tree LOD base, double-sided: 4 triangles become 8
    _, _, tris, _ = seg_tris(block(-8, -8), (-3 + 8) * 8 + (-5 + 8))
    check(len(tris) == 8, 'double-sided card doubled (8 triangles, got %d)' % len(tris))
    # rotation direction: +90 degrees turns +X to -Y (clockwise from above), as NiMatrix3::MakeZRotation does
    _, _, tris, verts = seg_tris(block(0, 0), 2 * 8 + 6)
    tip = max(verts, key=lambda v: (v[0] - (2 * 4096 + 2048)) ** 2 + (v[1] - (6 * 4096 + 2048)) ** 2)
    check(abs(tip[0] - (2 * 4096 + 2048)) < 0.5 and abs(tip[1] - (6 * 4096 + 2048 - 100)) < 0.5,
          'positive Z rotation turns clockwise: tip at (%.1f, %.1f)' % (tip[0] - 2 * 4096 - 2048, tip[1] - 6 * 4096 - 2048))

    print('atlas')
    im = decode_dds(os.path.join(out, 'textures', 'landscape', 'lod', 'testworld', 'blocks', 'testworld.buildings.dds'))
    if im is None:
        print('  (Pillow not installed: atlas colours not checked)')
    else:
        _, d, tris, _ = seg_tris(block(0, 0), 1 * 8 + 2)
        nr = NifReader(open(block(0, 0), 'rb').read())
        _, g, d, _, _ = nr.shape()

        def sample(uv):
            x = min(im.width - 1, int(uv[0] * im.width))
            y = min(im.height - 1, int(uv[1] * im.height))
            return im.getpixel((x, y))

        f, first, num = g['segments'][1 * 8 + 2]
        tri = d['tris'][first // 3]
        cu = sum(d['uv'][i][0] for i in tri) / 3
        cv = sum(d['uv'][i][1] for i in tri) / 3
        px = sample((cu, cv))
        check(px[0] > 180 and px[1] < 60, 'rock samples the loose red texture over the archive\'s green: %s' % (px,))
        f, first, num = g['segments'][2 * 8 + 6]
        tri = d['tris'][first // 3]
        px = sample((sum(d['uv'][i][0] for i in tri) / 3, sum(d['uv'][i][1] for i in tri) / 3))
        check(px[0] > 200 and px[1] > 200 and px[2] < 60, 'arrow samples yellow: %s' % (px,))
        us = [uv[0] for uv in d['uv']]
        vs = [uv[1] for uv in d['uv']]
        check(min(us) >= 0 and max(us) <= 1 and min(vs) >= 0 and max(vs) <= 1, 'all UVs inside the atlas')

    print('tree LOD')
    T = os.path.join(out, 'meshes', 'landscape', 'lod', 'testworld', 'trees')
    tl = open(os.path.join(T, 'treetypes.lst'), 'rb').read()
    n, = struct.unpack_from('<I', tl, 0)
    check(n == 1 and len(tl) == 4 + 32, 'TreeTypes.lst: one type, 32 bytes')
    idx, w, h, u0, v0, u1, v1, z = struct.unpack_from('<i6fI', tl, 4)
    check(idx == 0 and (w, h) == (300, 500) and 0 <= u0 < u1 <= 1 and 0 <= v0 < v1 <= 1 and z == 0,
          'TreeTypes.lst entry: index 0, 300 x 500, UV (%.3f,%.3f)-(%.3f,%.3f)' % (u0, v0, u1, v1))
    dtl = os.path.join(T, 'testworld.level8.x0.y0.dtl')
    check(os.path.exists(dtl), 'DTL for block 0,0')
    if os.path.exists(dtl):
        dd = open(dtl, 'rb').read()
        ng, typ, cnt = struct.unpack_from('<III', dd, 0)
        check(ng == 1 and typ == 0 and cnt == 2 and len(dd) == 12 + 32 * cnt, 'DTL 0,0: one group of 2 trees')
        x, y, zz, rz, s, ref, a, b = struct.unpack_from('<5fIII', dd, 12)
        check(abs(rz - 0.25) < 1e-6 and abs(s - 1.5) < 1e-6 and ref in (0x9100, 0x9101) and a == 0 and b == 0,
              'DTL instance: rotation, scale, reference')
    check(os.path.exists(os.path.join(T, 'testworld.level8.x8.y8.dtl')), 'DTL for block 8,8')
    atlas = os.path.join(out, 'textures', 'landscape', 'trees', 'treedeadlod.dds')
    check(os.path.exists(atlas), 'tree billboard atlas TreeDeadLOD.dds')
    im = decode_dds(atlas)
    if im is not None:
        x = int((u0 + u1) / 2 * im.width)
        y = int((v0 + v1) / 2 * im.height)
        px = im.getpixel((x, y))
        check(px[1] > 120 and px[3] > 128, 'billboard in the atlas at its UV: %s' % (px,))

    print('terrain LOD')
    out2 = os.path.join(root, 'out-terrain')
    rc, log = run(tool, ['--data', data, '--out', out2, '--plugins', os.path.join(root, 'plugins.txt'),
                         '--order', 'listed', '--ini', '/nonexistent', '--no-objects', '--no-trees', '--terrain',
                         '--terrain-size', '64', '--terrain-quads', '16'], root)
    print(log)
    check(rc == 0, 'terrain run exits 0')
    L4 = os.path.join(out2, 'meshes', 'landscape', 'lod', 'testworld', 'testworld.level4.x0.y0.nif')
    check(os.path.exists(L4), 'chunk level 4 at 0,0')
    for lv in (8, 16, 32):
        x0 = -16 if lv == 32 else 0
        check(os.path.exists(os.path.join(out2, 'meshes', 'landscape', 'lod', 'testworld',
                                          'testworld.level%d.x%d.y%d.nif' % (lv, x0, x0))), 'chunk level %d' % lv)
    check(not os.path.exists(os.path.join(out2, 'meshes', 'landscape', 'lod', 'testworld',
                                          'testworld.level4.x8.y8.nif')), 'no chunk without land')
    check(os.path.exists(os.path.join(out2, 'textures', 'landscape', 'lod', 'testworld', 'diffuse',
                                      'testworld.n.level4.x0.y0.dds')), 'chunk diffuse texture')
    check(os.path.exists(os.path.join(out2, 'textures', 'landscape', 'lod', 'testworld', 'normals',
                                      'testworld.n.level4.x0.y0.dds')), 'chunk normal texture')
    if os.path.exists(L4):
        nr = NifReader(open(L4, 'rb').read())
        root_, g, d, sp, ts = nr.shape()
        check(g['type'] == 'NiTriShape' and (sp['flags2'] & 0x2), 'chunk: NiTriShape, LOD landscape shader flag')
        land = [v for v in d['verts'][:17 * 17]]
        err = max(abs(v[2] - (v[0] + v[1]) / 16.0) for v in land)
        check(err < 0.01, 'terrain heights follow the land (largest error %.4f)' % err)
        pf = pyffi_check(L4)
        if pf is not None:
            check(pf[1][:2] == ['NiNode', 'NiTriShape'], 'chunk read by PyFFI')
        im = decode_dds(os.path.join(out2, 'textures', 'landscape', 'lod', 'testworld', 'diffuse',
                                     'testworld.n.level4.x0.y0.dds'))
        if im is not None:
            px = im.getpixel((32, 32))
            check(abs(px[0] - 150) < 12 and abs(px[1] - 110) < 12 and abs(px[2] - 60) < 12,
                  'terrain colour from the landscape texture: %s' % (px,))

    print('inspect')
    rc, log = run(tool, ['inspect', 'nif', block(0, 0)], root)
    check(rc == 0 and 'BSSegmentedTriShape' in log, 'inspect nif')
    rc, log = run(tool, ['inspect', 'bsa', os.path.join(data, 'Test.bsa')], root)
    check(rc == 0 and 'rock01_lod.nif' in log, 'inspect bsa')
    rc, log = run(tool, ['inspect', 'dtl', dtl], root)
    check(rc == 0 and '2 trees' in log, 'inspect dtl')

    print()
    if FAILS:
        print('%d check(s) failed' % len(FAILS))
        for f in FAILS:
            print('  ' + f)
    else:
        print('all checks passed')
    if not keep:
        shutil.rmtree(root, ignore_errors=True)
    return 1 if FAILS else 0


if __name__ == '__main__':
    sys.exit(main())
