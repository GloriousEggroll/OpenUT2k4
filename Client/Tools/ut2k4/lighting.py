"""The baked light UnrealEd stored in a UT2004 map.

* BSP: the end of the level's Model holds render sections (vertices with lightmap coordinates) and DXT
  compressed 512x512 lightmap atlases. The texels contain the zone's ambient light.
* Static meshes: a StaticMeshInstance per lit actor holds one colour per mesh vertex, without ambient light.
* Terrain: TerrainInfo ends with one colour per height map vertex.

UE2 multiplies 8 bit gamma values: pixel = texture * (2 * light + ambient), clamped. The factor was measured with
the retail renderer's lighting only view.
"""

import math

import numpy as np

from .archive import ReadError
from .package import ObjRef
from .staticmesh import read_static_mesh

FORMATS = {3: ('DXT1', 8), 7: ('DXT3', 16), 8: ('DXT5', 16)}


class LightBin:
    """lighting.bin: 'ALT1', then 4 byte aligned blobs the map refers to by file offset."""

    def __init__(self):
        self.data = bytearray(b'ALT1')

    def add(self, blob):
        self.data += b'\0' * (-len(self.data) % 4)
        at = len(self.data)
        self.data += blob
        return at


def light_hsv(hue, sat, brightness):
    """Colour of a UE2 hue / saturation / brightness triple (1 = the texture at full brightness). The brightness
    curve was fitted to lightmap texels no light reaches, which hold half the zone's ambient light."""
    if hue < 86:
        c = ((85 - hue) / 85.0, hue / 85.0, 0.0)
    elif hue < 171:
        c = (0.0, (170 - hue) / 85.0, (hue - 85) / 85.0)
    else:
        c = ((hue - 170) / 85.0, 0.0, (255 - hue) / 84.0)
    b = brightness * 1.4 / 255.0
    b = min(max(b * 0.7 / (0.01 + math.sqrt(b)), 0.0), 1.0)
    return [(x + sat / 255.0 * (1.0 - x)) * b for x in c]


def _count(r, min_bytes):
    n = r.index()
    if n < 0 or n * min_bytes > r.remaining():
        raise ReadError('bad count %d' % n)
    return n


def read_bsp_light(r, light_bin):
    """r stands after the zones of a Model. Returns (sections, atlases): sections are (vertices (N,10): position,
    texture uv, lightmap uv, normal; atlas index or -1 for surfaces drawn without light)."""
    r.index()                                   # Polys
    r.skip(_count(r, 25) * 25)                  # Bounds
    r.skip(_count(r, 4) * 4)                    # LeafHulls
    for _ in range(_count(r, 11)):              # Leaves
        r.index()
        r.index()
        r.index()
        r.u64()
    for _ in range(_count(r, 1)):               # Lights
        r.index()
    r.i32()                                     # RootOutside
    r.i32()                                     # Linked
    sections = []
    for _ in range(_count(r, 18)):
        n = _count(r, 40)
        v = np.frombuffer(r.bytes(n * 40), '<f4').reshape(n, 10)
        r.i32()                                 # Revision
        r.index()                               # Material
        r.i32()                                 # NumNodes
        r.u32()                                 # PolyFlags
        sections.append((v, r.i32()))
    for _ in range(_count(r, 64)):              # LightMaps (surface rectangles and light visibility bitmaps)
        for _k in range(7):
            r.index()
        r.skip(64 + 36)
        for _k in range(_count(r, 29)):
            r.index()
            r.skip(_count(r, 1) + 28)
        r.index()
        r.i32()
    atlases = []
    for _ in range(_count(r, 20)):              # LightMapTextures
        r.index()
        r.skip(_count(r, 4) * 4)
        r.u64()
        r.i32()
        mips = []
        for _k in range(2):
            r.i32()                             # lazy array: file offset after the data
            mips.append(r.bytes(_count(r, 1)))
        fmt = FORMATS.get(r.u8())
        w, h = r.i32(), r.i32()
        r.i32()
        a = {'format': fmt[0] if fmt else None, 'width': w, 'height': h, 'mips': []}
        for k, data in enumerate(mips):
            mw, mh = max(1, w >> k), max(1, h >> k)
            if not fmt or len(data) != ((mw + 3) // 4) * ((mh + 3) // 4) * fmt[1]:
                break
            a['mips'].append([light_bin.add(data), len(data)])
        atlases.append(a)
    return sections, atlases


def _axes(o):
    """Rows are the X, Y, Z axes of an actor."""
    p, y, r = (v * 2.0 * math.pi / 65536.0 for v in (o.get('Rotation') or (0, 0, 0)))
    sp, cp, sy, cy, sr, cr = math.sin(p), math.cos(p), math.sin(y), math.cos(y), math.sin(r), math.cos(r)
    return np.array([[cp * cy, cp * sy, sp], [sr * sp * cy - cr * sy, sr * sp * sy + cr * cy, -sr * cp],
                     [-(cr * sp * cy + sr * sy), cy * sr - cr * sp * sy, cr * cp]])


def _add_pending_lights(o, mesh, lights, colors, brightness):
    """Adds lights to the (N,4) vertex colours of a static mesh actor as UnrealEd would have. The law was fitted to the
    stored colours of a million vertices one listed light reaches; the sums of several are exact.
    lights: (light actor, bits of the vertices it reaches)"""
    axes = _axes(o)
    scale3d = np.array(o.get('DrawScale3D') or (1.0, 1.0, 1.0), float)
    points = (mesh['positions'].astype(float) - np.array(o.get('PrePivot') or (0.0, 0.0, 0.0), float)) * scale3d * float(o.get('DrawScale', 1.0))
    points = points @ axes + np.array(o.get('Location') or (0.0, 0.0, 0.0), float)
    normals = (mesh['normals'].astype(float) * np.where(scale3d != 0, 1.0 / np.where(scale3d != 0, scale3d, 1.0), 0.0)) @ axes
    normals /= np.maximum(np.linalg.norm(normals, axis=1), 1e-9)[:, None]
    for l, bits in lights:
        kind, effect = int(l.get('LightType', 0) or 0), int(l.get('LightEffect', 0) or 0)
        # a light that pulses: its mean. UT2004 keeps what it was in the moment it was added
        strength = float(l.get('LightBrightness', 0.0) or 0.0) * brightness * {2: 0.6, 7: 0.9}.get(kind, 1.0) * (-2.0 if effect == 19 else 2.0)
        if kind == 0 or strength == 0.0:
            continue
        color = np.array(light_hsv(int(l.get('LightHue', 0) or 0), int(l.get('LightSaturation', 0) or 0), 255.0))
        reached = np.unpackbits(np.frombuffer(bits, np.uint8), bitorder='little')[:len(points)]
        reached = np.concatenate([reached, np.zeros(len(points) - len(reached), np.uint8)])
        forward = _axes(l)[0]
        if effect == 20:                        # LE_Sunlight
            share = np.maximum(-(normals @ forward), 0.0)
        else:
            to = np.array(l.get('Location') or (0.0, 0.0, 0.0), float) - points
            dist = np.linalg.norm(to, axis=1)
            to /= np.maximum(dist, 1e-6)[:, None]
            x = dist / (25.0 * (float(l.get('LightRadius', 0.0) or 0.0) + 1.0))
            if effect == 21:                    # LE_QuadraticNonIncidence
                share = 1.0 - x * x
            elif effect == 13:                  # LE_NonIncidence
                share = np.sqrt(np.maximum(1.02 - x, 0.0))
            else:
                share = ((2.0 * x - 3.0) * x * x + 1.0) * np.maximum((to * normals).sum(1), 0.0)
            if effect in (8, 12):               # LE_StaticSpot, LE_Spotlight
                sine = 1.0 - float(l.get('LightCone', 0) or 0) / 256.0
                share = share * np.maximum((-(to @ forward) - sine) / (1.0 - sine), 0.0) ** 2 if sine < 1.0 else share * 0.0
            share = np.where(x < 1.0, share, 0.0)
        added = np.trunc(strength * color * (share * reached)[:, None])     # (each light by itself loses its fraction)
        colors[:, :3] = np.clip(colors[:, :3].astype(int) + added.astype(int), 0, 255)


def mesh_light(o, vertex_order, light_bin, brightness=1.0):
    """Baked vertex colours of a static mesh actor in the vertex order of the exported mesh, or None.
    vertex_order(mesh object) -> (vertex indices, vertex count); brightness: LevelInfo.Brightness"""
    si, sm = o.props.get('StaticMeshInstance'), o.get('StaticMesh')
    if not si or not sm:
        return None
    r = si.load().native_reader()
    n = r.index()
    if n <= 0:
        return None
    colors = np.frombuffer(r.bytes(n * 4), '<u4')
    order, count = vertex_order(sm.load())
    if count != n or not len(order):
        return None                             # the mesh changed after the map was lit
    # The lights found to reach the mesh. Those UnrealEd has not added to the colours when the map was saved (a mesh or
    # lamp that was changed after "build lighting": 608 meshes in 19 of 135 maps) UT2004 adds itself.
    pending = []
    try:
        r.i32()                                 # Revision
        for _ in range(_count(r, 6)):
            ref = r.index()
            bits = r.bytes(_count(r, 1))
            if not r.i32() and ref:
                light = ObjRef(si.pkg, ref).load()
                if light is not None:
                    pending.append((light, bits))
    except ReadError:
        pass
    if pending:
        lit = np.frombuffer(colors.tobytes(), np.uint8).reshape(-1, 4).copy()
        _add_pending_lights(o, read_static_mesh(sm.load()), pending, lit, brightness)
        colors = np.frombuffer(lit.tobytes(), '<u4')
    return {'offset': light_bin.add(colors[order].tobytes()), 'count': int(len(order))}


def terrain_light(o, light_bin):
    """Baked vertex colours of a TerrainInfo, row by row like its height map, or None."""
    r = o.native_reader()
    for _ in range(r.index()):                  # Sectors
        r.index()
    nv = r.index()                              # Vertices
    r.skip(nv * 12 + 8)                         # SectorsX, SectorsY
    r.skip(r.index() * 24 + 96)                 # FaceNormals, ToWorld, ToHeightmap
    width, height = r.i32(), r.i32()            # of the height map
    count = width * height
    if count <= 0 or r.index() < count:         # (these lists do not shrink when a map gets a smaller one)
        return None
    return {'offset': light_bin.add(r.bytes(count * 4)), 'count': count}


def zone_ambient(o):
    """Ambient light of an actor's zone, or None when black. Lightmaps contain it, mesh colours do not."""
    region = o.props.get('Region')
    ref = region.get('Zone') if isinstance(region, dict) else None
    z = ref.load() if ref else None
    b = z.get('AmbientBrightness', 0) if z is not None else 0
    if not b or b <= 0:
        return None
    return [round(x, 5) for x in light_hsv(z.get('AmbientHue', 0) or 0, z.get('AmbientSaturation', 255), b)]
