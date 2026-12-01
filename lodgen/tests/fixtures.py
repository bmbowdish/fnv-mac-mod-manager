# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Braden Bowdish
# Writers for the synthetic test data: plugins, BSA archives (version 104), NIF meshes (20.2.0.7, user 11, BS 34)
# and DDS textures. Written from the file formats, separately from the tool's C code, so the tests check one
# against the other.
import os
import struct
import zlib


def sig(s):
    return s.encode('ascii')


# ---------------------------------------------------------------- plugins

def sub(t, data):
    if isinstance(data, str):
        data = data.encode('cp1252') + b'\0'
    if len(data) > 0xFFFF:
        return struct.pack('<4sHI', b'XXXX', 4, len(data)) + struct.pack('<4sH', sig(t), 0) + data
    return struct.pack('<4sH', sig(t), len(data)) + data


def record(t, formid, subs, flags=0, compress=False):
    data = b''.join(subs)
    if compress:
        flags |= 0x40000
        data = struct.pack('<I', len(data)) + zlib.compress(data)
    return struct.pack('<4sIIIIHH', sig(t), len(data), flags, formid, 0, 15, 0) + data


def group(label, gtype, contents):
    body = b''.join(contents)
    if isinstance(label, str):
        lab = sig(label)
    else:
        lab = struct.pack('<I', label)
    return struct.pack('<4sI4siHHI', b'GRUP', 24 + len(body), lab, gtype, 0, 0, 0) + body


def tes4(masters, esm):
    subs = [sub('HEDR', struct.pack('<fII', 1.34, 0, 0x800)), sub('CNAM', 'tests')]
    for m in masters:
        subs.append(sub('MAST', m))
        subs.append(sub('DATA', b'\0' * 8))
    return record('TES4', 0, subs, flags=1 if esm else 0)


def edid(s):
    return sub('EDID', s)


def modl(s):
    return sub('MODL', s)


def refr(formid, base, pos, rot=(0, 0, 0), scale=None, flags=0, parent=None, opposite=False):
    subs = [sub('NAME', struct.pack('<I', base))]
    if scale is not None:
        subs.append(sub('XSCL', struct.pack('<f', scale)))
    if parent is not None:
        subs.append(sub('XESP', struct.pack('<IB3x', parent, 1 if opposite else 0)))
    subs.append(sub('DATA', struct.pack('<6f', *pos, *rot)))
    return record('REFR', formid, subs, flags=flags)


def cell(formid, x, y, flags=0):
    return record('CELL', formid, [sub('DATA', bytes([0x02])), sub('XCLC', struct.pack('<iiB3x', x, y, 0))],
                  flags=flags)


def land(formid, heights, base_ltex=0, colors=None, layer=None):
    """heights: 33x33 list of world-unit heights (multiples of 8), row y from south."""
    vals = [[int(round(heights[y][x] / 8)) for x in range(33)] for y in range(33)]
    offset = float(vals[0][0])
    data = bytearray()
    prev_row_first = vals[0][0]
    for y in range(33):
        for x in range(33):
            if x == 0:
                d = vals[y][0] - (prev_row_first if y else vals[0][0])
                prev_row_first = vals[y][0]
            else:
                d = vals[y][x] - vals[y][x - 1]
            assert -128 <= d <= 127
            data.append(d & 0xFF)
    vhgt = struct.pack('<f', offset) + bytes(data) + b'\0\0\0'
    subs = [sub('DATA', struct.pack('<I', 0x1F)), sub('VHGT', vhgt)]
    if colors is not None:
        subs.append(sub('VCLR', bytes(colors)))
    for q in range(4):
        subs.append(sub('BTXT', struct.pack('<IBBh', base_ltex, q, 0, -1)))
        if layer is not None:
            ltex, opacity = layer
            subs.append(sub('ATXT', struct.pack('<IBBh', ltex, q, 0, 0)))
            subs.append(sub('VTXT', b''.join(struct.pack('<HHf', i, 0, opacity) for i in range(17 * 17))))
    return record('LAND', formid, subs, compress=True)


# ---------------------------------------------------------------- BSA

def tes_hash(path, is_folder=False):
    path = path.lower().replace('/', '\\')
    if is_folder:
        root, ext = path, ''
    else:
        root, ext = os.path.splitext(path)
    h = 0
    if root:
        h = ord(root[-1]) | ((ord(root[-2]) if len(root) > 2 else 0) << 8) | (len(root) << 16) | (ord(root[0]) << 24)
    h |= {'.kf': 0x80, '.nif': 0x8000, '.dds': 0x8080, '.wav': 0x80000000}.get(ext, 0)
    h2 = 0
    for ch in root[1:-2]:
        h2 = (h2 * 0x1003F + ord(ch)) & 0xFFFFFFFF
    h3 = 0
    for ch in ext:
        h3 = (h3 * 0x1003F + ord(ch)) & 0xFFFFFFFF
    h2 = (h2 + h3) & 0xFFFFFFFF
    return (h2 << 32) | h


def write_bsa(path, files, compress=True):
    """files: {game path: bytes}. Version 104 with folder and file names, compressed by default."""
    folders = {}
    for p, data in files.items():
        p = p.lower().replace('/', '\\')
        d, n = p.rsplit('\\', 1)
        folders.setdefault(d, []).append((n, data))
    flist = sorted(folders.items(), key=lambda kv: tes_hash(kv[0], True))
    for d, fl in flist:
        fl.sort(key=lambda f: tes_hash(f[0]))
    nfiles = sum(len(fl) for _, fl in flist)
    total_folder_names = sum(len(d) + 1 for d, _ in flist)
    total_file_names = sum(len(n) + 1 for _, fl in flist for n, _ in fl)
    flags = 0x1 | 0x2 | (0x4 if compress else 0)
    header_size = 36
    folder_rec_size = 16 * len(flist)
    file_rec_block = sum(1 + len(d) + 1 + 16 * len(fl) for d, fl in flist)
    data_start = header_size + folder_rec_size + file_rec_block + total_file_names
    out = bytearray(struct.pack('<4sIIIIIIIHH', b'BSA\0', 104, 36, flags, len(flist), nfiles,
                                total_folder_names, total_file_names, 0x3, 0))
    blobs = []
    offset = data_start
    file_records = bytearray()
    names = bytearray()
    folder_records = bytearray()
    for d, fl in flist:
        folder_records += struct.pack('<QII', tes_hash(d, True), len(fl),
                                      header_size + folder_rec_size + len(file_records) + total_file_names)
        file_records += bytes([len(d) + 1]) + d.encode() + b'\0'
        for n, data in fl:
            if compress:
                stored = struct.pack('<I', len(data)) + zlib.compress(data)
            else:
                stored = data
            file_records += struct.pack('<QII', tes_hash(n), len(stored), offset)
            names += n.encode() + b'\0'
            blobs.append(stored)
            offset += len(stored)
    out += folder_records + file_records + names
    assert len(out) == data_start
    for b in blobs:
        out += b
    with open(path, 'wb') as f:
        f.write(out)


# ---------------------------------------------------------------- NIF

class Nif:
    """Minimal NIF 20.2.0.7 (Fallout 3 / New Vegas) writer."""

    def __init__(self):
        self.blocks = []   # (type, bytes or callable)
        self.strings = []

    def string(self, s):
        if s is None:
            return -1
        if s not in self.strings:
            self.strings.append(s)
        return self.strings.index(s)

    def add(self, t):
        self.blocks.append([t, b''])
        return len(self.blocks) - 1

    def set(self, idx, data):
        self.blocks[idx][1] = data

    def objnet(self, name):
        return struct.pack('<iIi', self.string(name), 0, -1)

    def av(self, flags=0x8000E, t=(0, 0, 0), rot=None, scale=1.0, props=()):
        rot = rot or [[1, 0, 0], [0, 1, 0], [0, 0, 1]]
        b = struct.pack('<I3f', flags, *t)
        for r in rot:
            b += struct.pack('<3f', *r)
        b += struct.pack('<fI', scale, len(props)) + b''.join(struct.pack('<i', p) for p in props)
        return b + struct.pack('<i', -1)

    def node(self, idx, name, children, t=(0, 0, 0), rot=None, scale=1.0, props=(), flags=0x8000E):
        self.set(idx, self.objnet(name) + self.av(flags, t, rot, scale, props) +
                 struct.pack('<I', len(children)) + b''.join(struct.pack('<i', c) for c in children) +
                 struct.pack('<I', 0))

    def geom(self, idx, name, data, props, t=(0, 0, 0), rot=None, scale=1.0, flags=0x8000E):
        self.set(idx, self.objnet(name) + self.av(flags, t, rot, scale, props) +
                 struct.pack('<iiIiB', data, -1, 0, -1, 0))

    def geom_data(self, verts, normals, uvs, colors=None):
        b = struct.pack('<iHBBB', 0, len(verts), 0, 0, 1)
        for v in verts:
            b += struct.pack('<3f', *v)
        b += struct.pack('<H', 1 if uvs else 0)
        b += struct.pack('<B', 1 if normals else 0)
        for n in normals or []:
            b += struct.pack('<3f', *n)
        cx = sum(v[0] for v in verts) / len(verts)
        cy = sum(v[1] for v in verts) / len(verts)
        cz = sum(v[2] for v in verts) / len(verts)
        r = max(((v[0] - cx) ** 2 + (v[1] - cy) ** 2 + (v[2] - cz) ** 2) ** 0.5 for v in verts)
        b += struct.pack('<4f', cx, cy, cz, r)
        b += struct.pack('<B', 1 if colors else 0)
        for c in colors or []:
            b += struct.pack('<4f', *c)
        for uv in uvs or []:
            b += struct.pack('<2f', *uv)
        return b + struct.pack('<Hi', 0, -1)

    def tri_shape_data(self, idx, verts, normals, uvs, tris, colors=None):
        b = self.geom_data(verts, normals, uvs, colors)
        b += struct.pack('<HIB', len(tris), len(tris) * 3, 1)
        for t in tris:
            b += struct.pack('<3H', *t)
        self.set(idx, b + struct.pack('<H', 0))

    def tri_strips_data(self, idx, verts, normals, uvs, strips):
        ntris = sum(max(0, len(s) - 2) for s in strips)
        b = self.geom_data(verts, normals, uvs)
        b += struct.pack('<HH', ntris, len(strips)) + b''.join(struct.pack('<H', len(s)) for s in strips)
        b += struct.pack('<B', 1) + b''.join(struct.pack('<%dH' % len(s), *s) for s in strips)
        self.set(idx, b)

    def shader_pp(self, idx, texset, flags1=0x82000000, flags2=1):
        self.set(idx, self.objnet(None) + struct.pack('<HIIIfIi', 1, 1, flags1, flags2, 1.0, 3, texset) +
                 struct.pack('<fiff', 0, 0, 4, 1))

    def texset(self, idx, textures):
        textures = list(textures) + [''] * (6 - len(textures))
        self.set(idx, struct.pack('<I', 6) + b''.join(struct.pack('<I', len(t)) + t.encode() for t in textures))

    def alpha(self, idx, flags=0x12EC, threshold=128):
        self.set(idx, self.objnet(None) + struct.pack('<HB', flags, threshold))

    def stencil(self, idx, draw_both=True):
        flags = 0x0D80 if draw_both else 0x0580
        self.set(idx, self.objnet(None) + struct.pack('<HII', flags, 0, 0xFFFFFFFF))

    def material(self, idx):
        self.set(idx, self.objnet(None) + struct.pack('<9f', 1, 1, 1, 0, 0, 0, 10, 1, 1))

    def bytes(self):
        types = []
        for t, _ in self.blocks:
            if t not in types:
                types.append(t)
        out = b'Gamebryo File Format, Version 20.2.0.7\n'
        out += struct.pack('<IBII', 0x14020007, 1, 11, len(self.blocks))
        out += struct.pack('<I', 34)
        for s in ('tests', '', ''):
            out += bytes([len(s) + 1]) + s.encode() + b'\0'
        out += struct.pack('<H', len(types)) + b''.join(struct.pack('<I', len(t)) + t.encode() for t in types)
        out += b''.join(struct.pack('<H', types.index(t)) for t, _ in self.blocks)
        out += b''.join(struct.pack('<I', len(d)) for _, d in self.blocks)
        out += struct.pack('<II', len(self.strings), max([len(s) for s in self.strings] + [0]))
        out += b''.join(struct.pack('<I', len(s)) + s.encode() for s in self.strings)
        out += struct.pack('<I', 0)
        out += b''.join(d for _, d in self.blocks)
        return out + struct.pack('<Ii', 1, 0)


def box_mesh(half, texture, normal=None, uv_repeat=1.0, strips=False, node_t=(0, 0, 0)):
    """A box centred on the origin, one shape, optionally under a translated child node."""
    n = Nif()
    root = n.add('BSFadeNode')
    child = n.add('NiNode')
    g = n.add('NiTriStrips' if strips else 'NiTriShape')
    mat = n.add('NiMaterialProperty')
    sp = n.add('BSShaderPPLightingProperty')
    ts = n.add('BSShaderTextureSet')
    d = n.add('NiTriStripsData' if strips else 'NiTriShapeData')
    n.node(root, 'Scene Root', [child])
    n.node(child, 'Box', [g], t=node_t)
    n.geom(g, 'Box:0', d, [mat, sp])
    n.material(mat)
    n.shader_pp(sp, ts)
    n.texset(ts, [texture, normal or ''])
    h = half
    faces = [((0, 0, 1), [(-h, -h, h), (h, -h, h), (h, h, h), (-h, h, h)]),
             ((0, 0, -1), [(-h, h, -h), (h, h, -h), (h, -h, -h), (-h, -h, -h)]),
             ((1, 0, 0), [(h, -h, -h), (h, h, -h), (h, h, h), (h, -h, h)]),
             ((-1, 0, 0), [(-h, h, -h), (-h, -h, -h), (-h, -h, h), (-h, h, h)]),
             ((0, 1, 0), [(h, h, -h), (-h, h, -h), (-h, h, h), (h, h, h)]),
             ((0, -1, 0), [(-h, -h, -h), (h, -h, -h), (h, -h, h), (-h, -h, h)])]
    verts, norms, uvs, tris, strip_list = [], [], [], [], []
    for nrm, quad in faces:
        b = len(verts)
        verts += quad
        norms += [nrm] * 4
        uvs += [(0, 1), (uv_repeat, 1), (uv_repeat, 0), (0, 0)]
        tris += [(b, b + 1, b + 2), (b, b + 2, b + 3)]
        strip_list.append([b + 1, b + 2, b, b + 3])
    if strips:
        n.tri_strips_data(d, verts, norms, uvs, strip_list)
    else:
        n.tri_shape_data(d, verts, norms, uvs, tris)
    return n.bytes()


def arrow_mesh(texture):
    """One triangle pointing along +X (tip at x=100), to check rotation direction."""
    n = Nif()
    root = n.add('BSFadeNode')
    g = n.add('NiTriShape')
    sp = n.add('BSShaderPPLightingProperty')
    ts = n.add('BSShaderTextureSet')
    d = n.add('NiTriShapeData')
    n.node(root, 'Arrow', [g])
    n.geom(g, 'Arrow:0', d, [sp])
    n.shader_pp(sp, ts)
    n.texset(ts, [texture])
    n.tri_shape_data(d, [(100, 0, 0), (0, 20, 0), (0, -20, 0)], [(0, 0, 1)] * 3, [(1, 0.5), (0, 0), (0, 1)],
                     [(0, 1, 2)])
    return n.bytes()


def card_mesh(texture, normal):
    """An alpha-tested, double-sided cross of two quads (like tree LOD)."""
    n = Nif()
    root = n.add('BSFadeNode')
    g = n.add('NiTriStrips')
    al = n.add('NiAlphaProperty')
    sp = n.add('BSShaderPPLightingProperty')
    ts = n.add('BSShaderTextureSet')
    st = n.add('NiStencilProperty')
    d = n.add('NiTriStripsData')
    n.node(root, 'Card', [g])
    n.geom(g, 'Card:0', d, [al, sp, st])
    n.alpha(al)
    n.shader_pp(sp, ts, flags1=0x82000101)
    n.texset(ts, [texture, normal])
    n.stencil(st, True)
    verts = [(-50, 0, 0), (50, 0, 0), (50, 0, 200), (-50, 0, 200), (0, -50, 0), (0, 50, 0), (0, 50, 200), (0, -50, 200)]
    uvs = [(0, 1), (1, 1), (1, 0), (0, 0)] * 2
    norms = [(0, -1, 0)] * 4 + [(1, 0, 0)] * 4
    n.tri_strips_data(d, verts, norms, uvs, [[1, 2, 0, 3], [5, 6, 4, 7]])
    return n.bytes()


# ---------------------------------------------------------------- DDS

def dds_bgra(w, h, pixels):
    """pixels: function(x, y) -> (r, g, b, a). Uncompressed 32-bit, one mip."""
    hdr = struct.pack('<4sIIIIIII44x', b'DDS ', 124, 0x100F, h, w, w * 4, 0, 1)
    hdr += struct.pack('<II4sIIIII', 32, 0x41, b'\0\0\0\0', 32, 0xFF0000, 0xFF00, 0xFF, 0xFF000000)
    hdr += struct.pack('<I16x', 0x1000)
    body = bytearray()
    for y in range(h):
        for x in range(w):
            r, g, b, a = pixels(x, y)
            body += bytes((b, g, r, a))
    return hdr + bytes(body)


def dds_dxt1_solid(w, h, rgb):
    """DXT1, every block one colour."""
    r, g, b = rgb
    c = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
    blocks = ((w + 3) // 4) * ((h + 3) // 4)
    hdr = struct.pack('<4sIIIIIII44x', b'DDS ', 124, 0x81007, h, w, blocks * 8, 0, 1)
    hdr += struct.pack('<II4s20x', 32, 0x4, b'DXT1')
    hdr += struct.pack('<I16x', 0x1000)
    # c0 == c1 would mean 3-colour mode; make c0 > c1 by one step where possible and use index 0 only
    c1 = c - 1 if c > 0 else 0
    return hdr + struct.pack('<HHI', c, c1, 0) * blocks
