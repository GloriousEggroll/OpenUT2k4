"""UE2 (UT2004) UModel BSP parsing and triangulation."""

import numpy as np

from . import lighting


# EPolyFlags (UE2)
PF_INVISIBLE = 0x00000001
PF_MASKED = 0x00000002
PF_TRANSLUCENT = 0x00000004
PF_NOTSOLID = 0x00000008
PF_ENVIRONMENT = 0x00000010
PF_SEMISOLID = 0x00000020
PF_MODULATED = 0x00000040
PF_FAKEBACKDROP = 0x00000080
PF_TWOSIDED = 0x00000100
PF_NOSMOOTH = 0x00000800
PF_ALPHATEXTURE = 0x00001000
PF_FLAT = 0x00004000
PF_NOMERGE = 0x00010000
PF_NOZTEST = 0x00020000
PF_ADDITIVE = 0x00040000
PF_SPECIALLIT = 0x00100000
PF_WIREFRAME = 0x00200000
PF_UNLIT = 0x00400000
PF_PORTAL = 0x04000000
# UT2004 (UE2.5) uses 0x08000000 for mirrored (reflective) surfaces such as DM-Deck17's polished
# floors; they are ordinary visible, solid geometry. Anti-portals are actors in UE2.5, not poly flags.
PF_MIRRORED = 0x08000000
PF_FLAG29 = 0x20000000

POLY_FLAG_NAMES = {
    PF_INVISIBLE: 'Invisible', PF_MASKED: 'Masked', PF_TRANSLUCENT: 'Translucent',
    PF_NOTSOLID: 'NotSolid', PF_ENVIRONMENT: 'Environment', PF_SEMISOLID: 'Semisolid',
    PF_MODULATED: 'Modulated', PF_FAKEBACKDROP: 'FakeBackdrop', PF_TWOSIDED: 'TwoSided',
    PF_NOSMOOTH: 'NoSmooth', PF_ALPHATEXTURE: 'AlphaTexture', PF_FLAT: 'Flat',
    PF_NOMERGE: 'NoMerge', PF_NOZTEST: 'NoZTest', PF_ADDITIVE: 'Additive',
    PF_SPECIALLIT: 'SpecialLit', PF_WIREFRAME: 'Wireframe', PF_UNLIT: 'Unlit',
    PF_PORTAL: 'Portal', PF_MIRRORED: 'Mirrored', PF_FLAG29: 'Flag29',
}

# a zone portal is drawn unless it is also Invisible (water, lava and grate sheets are often portals)
SKIP_FLAGS = PF_INVISIBLE | PF_FAKEBACKDROP
# flags that matter for rendering; surfaces are grouped by material + these
RENDER_FLAGS = (PF_MASKED | PF_TRANSLUCENT | PF_MODULATED | PF_TWOSIDED | PF_ALPHATEXTURE
                | PF_ADDITIVE | PF_UNLIT | PF_ENVIRONMENT | PF_MIRRORED | PF_NOTSOLID)


def flag_names(flags):
    return [n for bit, n in sorted(POLY_FLAG_NAMES.items()) if flags & bit]


# Packages older than version 126 (pre-release UT2004 builds; some custom maps were saved with them)
# store 16 more bytes in every FBspNode, between ExclusiveSphereBound and iZone. They are zero in
# every map seen so far. Version 126+ (all stock maps) does not have them.
NODE_EXTRA_PRE126 = 16


class BspError(Exception):
    pass


def read_model(obj, light_bin=None):
    """Parse a Model export: vectors, points, nodes, surfs, verts; with a lighting.LightBin also the lightmaps."""
    r = obj.native_reader()
    extra = NODE_EXTRA_PRE126 if obj.pkg.version < 126 else 0
    r.box()
    r.sphere()
    nvec = r.index()
    vectors = np.frombuffer(r.bytes(12 * nvec), '<f4').reshape(nvec, 3).astype(np.float64)
    npt = r.index()
    points = np.frombuffer(r.bytes(12 * npt), '<f4').reshape(npt, 3).astype(np.float64)
    nn = r.index()
    if nn < 0 or nn > 4000000:
        raise BspError('bad node count')
    n_plane = np.empty((nn, 4))
    n_vpool = np.empty(nn, np.int64)
    n_surf = np.empty(nn, np.int64)
    n_nverts = np.empty(nn, np.int64)
    n_flags = np.empty(nn, np.int64)
    n_zone = np.empty((nn, 2), np.int64)
    n_section = np.empty(nn, np.int64)
    n_first = np.empty(nn, np.int64)
    n_next = np.empty(nn, np.int64)
    idx = r.index
    for i in range(nn):
        n_plane[i] = r.plane()
        r.u64()                 # ZoneMask
        n_flags[i] = r.u8()     # NodeFlags
        n_vpool[i] = idx()      # iVertPool
        n_surf[i] = idx()       # iSurf
        idx()
        idx()                   # iBack, iFront
        n_next[i] = idx()       # iPlane
        idx()
        idx()                   # iCollisionBound, iRenderBound
        r.plane()               # ExclusiveSphereBound
        if extra:
            r.skip(extra)       # pre-126 packages: 16 more bytes (NODE_EXTRA_PRE126)
        n_zone[i, 0] = r.u8()
        n_zone[i, 1] = r.u8()
        n_nverts[i] = r.u8()
        r.skip(8)               # iLeaf[2]
        n_section[i] = r.i32()  # iSection
        n_first[i] = r.i32()    # iFirstVertex
        r.i32()                 # iLightMap
    ns = r.index()
    if ns < 0 or ns > 4000000:
        raise BspError('bad surf count')
    surfs = []
    for _ in range(ns):
        mat = idx()
        flags = r.u32()
        pbase = idx()
        vnormal = idx()
        vtu = idx()
        vtv = idx()
        brushpoly = idx()
        actor = idx()
        plane = r.plane()
        lms = r.f32()
        surfs.append((mat, flags, pbase, vnormal, vtu, vtv, brushpoly, actor, plane, lms))
    nv = r.index()
    if nv < 0 or nv > 20000000:
        raise BspError('bad vert count')
    verts = np.empty(nv, np.int64)
    for i in range(nv):
        verts[i] = idx()
        idx()                   # iSide
    model = {
        'vectors': vectors, 'points': points,
        'node_plane': n_plane, 'node_vpool': n_vpool, 'node_surf': n_surf,
        'node_nverts': n_nverts, 'node_flags': n_flags, 'node_zone': n_zone,
        'surfs': surfs, 'verts': verts,
        'node_section': n_section, 'node_first': n_first, 'node_next': n_next, 'sections': None, 'atlases': [],
    }
    _validate(model)
    if light_bin is not None:
        r.i32()                 # NumSharedSides
        for _ in range(r.i32()):
            idx()
            r.skip(20)          # zone: actor, connectivity, visibility, last render time
        model['sections'], model['atlases'] = lighting.read_bsp_light(r, light_bin)
    return model


def _validate(m):
    """Node polygon vertices lie on the node plane; catches layout drift. A few maps have warped polygons, up to 7 % of
    their vertices (DM-Cruce-Island3), with a wrong layout nearly all are off."""
    nn = len(m['node_vpool'])
    if nn == 0:
        return
    vp, cnt = m['node_vpool'], m['node_nverts']
    if (vp < 0).any() or ((vp + cnt) > len(m['verts'])).any():
        raise BspError('node vertex pool out of range')
    if (m['node_surf'] < 0).any() or (m['node_surf'] >= len(m['surfs'])).any():
        raise BspError('node surface index out of range')
    sample = np.arange(0, nn, max(1, nn // 500))
    bad = 0
    total = 0
    pts = m['points']
    for i in sample:
        pl = m['node_plane'][i]
        for k in range(cnt[i]):
            pi = m['verts'][vp[i] + k]
            if not (0 <= pi < len(pts)):
                raise BspError('vertex index out of range')
            d = abs(pts[pi] @ pl[:3] - pl[3])
            total += 1
            if d > 2.0:
                bad += 1
    if total and bad > total * 0.25:
        raise BspError('node vertices are not on their planes (%d/%d): unsupported layout'
                       % (bad, total))


def triangulate(model, surf_material_path, texture_size_for, scale, has_sky=True, surface_size_for=None, may_blend=None):
    """Build glTF primitive dicts grouped by (material, render flags).

    surf_material_path(ref_index) -> material path string
    texture_size_for(material_path) -> (USize, VSize)
    surface_size_for(material_path) -> size of the texture it shows with the coordinates of the surface, None if there are more
    may_blend(material_path) -> whether one may see through it (such primitives tell which nodes of the tree they belong to)
    has_sky: the level has a SkyZoneInfo; without one UT2004 draws the sky surfaces like any other
    """
    pts = model['points']
    vecs = model['vectors']
    surfs = model['surfs']
    verts = model['verts']
    groups = {}
    skipped = {'invisible_or_portal': 0, 'degenerate': 0}
    mat_cache = {}
    # the polygons of one plane hang together at one node of the tree, UT2004 draws them together
    follow = model['node_next']
    head = np.arange(len(follow))
    for i in np.setdiff1d(head, follow):
        j = follow[i]
        while 0 <= j < len(follow) and head[j] != i:
            head[j] = i
            j = follow[j]
    for i in range(len(model['node_vpool'])):
        n = int(model['node_nverts'][i])
        if n < 3:
            continue
        s = surfs[model['node_surf'][i]]
        mat_ref, flags = s[0], s[1]
        if flags & (SKIP_FLAGS if has_sky else PF_INVISIBLE):
            skipped['invisible_or_portal'] += 1
            continue
        mp = mat_cache.get(mat_ref)
        if mp is None:
            mp = surf_material_path(mat_ref)
            mat_cache[mat_ref] = mp
        # a portal left untextured is a zone boundary, not a surface
        if flags & PF_PORTAL and mp in ('None', 'Engine.DefaultTexture'):
            skipped['invisible_or_portal'] += 1
            continue
        section = model['sections'][model['node_section'][i]] if model['sections'] else None
        atlas = section[1] if section else -1
        key = (mp, flags & RENDER_FLAGS, atlas)
        g = groups.get(key)
        if g is None:
            g = groups[key] = {'pos': [], 'nrm': [], 'uv': [], 'luv': [], 'idx': [], 'runs': [], 'count': 0,
                               'surfs': set(), 'flags': flags & RENDER_FLAGS}
        vp = int(model['node_vpool'][i])
        poly = pts[verts[vp:vp + n]]
        normal = vecs[s[3]] if 0 <= s[3] < len(vecs) else model['node_plane'][i][:3]
        # Newell normal of the polygon as stored
        nx = poly - np.roll(poly, -1, axis=0)
        sx = poly + np.roll(poly, -1, axis=0)
        newell = np.array([(nx[:, 1] * sx[:, 2]).sum(), (nx[:, 2] * sx[:, 0]).sum(),
                           (nx[:, 0] * sx[:, 1]).sum()])
        if np.linalg.norm(newell) < 1e-6:
            skipped['degenerate'] += 1
            continue
        base = pts[s[2]] if 0 <= s[2] < len(pts) else poly[0]
        tu = vecs[s[4]] if 0 <= s[4] < len(vecs) else np.zeros(3)
        tv = vecs[s[5]] if 0 <= s[5] < len(vecs) else np.zeros(3)
        us, vs = texture_size_for(mp)
        rel = poly - base
        uv = np.stack([(rel @ tu) / float(us), (rel @ tv) / float(vs)], 1)
        if section:
            # The render section has the texture coordinates UT2004 draws with: every polygon is shifted by whole
            # repeats, which decides what a clamped texture (most skies) shows, and the scale is that of the whole material.
            f = int(model['node_first'][i])
            stored = section[0][f:f + n, 3:5]
            if stored.shape == uv.shape:
                # They are for the texture the level was built with. If its package has another size today, UT2004 calculates
                # them again (DM-1on1-Mixer: a grating of 256 x 256 texels, now 64 x 64 with a TexScaler, four times as fine).
                finite = np.isfinite(stored)
                other = False
                if surface_size_for and surface_size_for(mp) == (us, vs) and finite.all():
                    size, was = np.ptp(uv, 0), np.ptp(stored, 0)
                    other = bool(((was > 1e-3) & (abs(size / np.maximum(was, 1e-3) - 1.0) > 0.05)).any())
                uv = uv - np.floor(uv.min(0)) if other else np.where(finite.all(1, keepdims=True), stored, uv)
        b = g['count']
        g['pos'].append(poly)
        g['nrm'].append(np.repeat(normal[None, :], n, 0))
        g['uv'].append(uv)
        if atlas >= 0:
            f = int(model['node_first'][i])
            g['luv'].append(section[0][f:f + n, 5:7])
        # Unreal-native winding: geometric normal (right-hand rule) opposite the face normal
        if newell @ normal > 0:
            fan = [(b, b + k + 1, b + k) for k in range(1, n - 1)]
        else:
            fan = [(b, b + k, b + k + 1) for k in range(1, n - 1)]
        if not g['runs'] or g['runs'][-2] != head[i]:
            g['runs'] += [int(head[i]), 3 * len(g['idx'])]
        g['idx'].extend(fan)
        g['count'] += n
        g['surfs'].add(int(model['node_surf'][i]))
    prims = []
    for (mp, fl, atlas), g in sorted(groups.items(), key=lambda kv: kv[0]):
        prims.append({
            'light_uvs': np.concatenate(g['luv']) if g['luv'] else None,
            'positions': np.concatenate(g['pos']) * scale,
            'normals': np.concatenate(g['nrm']),
            'uvs': np.concatenate(g['uv']),
            'indices': np.asarray(g['idx'], np.uint32).reshape(-1),
            'material': mp,
            'extras': {'poly_flags': fl, 'poly_flag_names': flag_names(fl),
                       'surface_count': len(g['surfs']),
                       **({'lightmap': atlas} if model['sections'] else {}),
                       **({'nodes': g['runs']} if fl & (PF_TRANSLUCENT | PF_MODULATED | PF_ADDITIVE | PF_ALPHATEXTURE)
                          or (may_blend and may_blend(mp)) else {})},
        })
    return prims, skipped
