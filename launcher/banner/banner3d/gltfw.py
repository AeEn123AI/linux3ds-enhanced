"""A small glTF 2.0 (.glb) writer for HOME Menu banner scenes.

Only what pycgfx needs for a hardware-safe banner: static meshes (POSITION,
NORMAL, TEXCOORD_0, u16 triangle indices), materials with an optional
embedded PNG texture, a flat or nested node tree with TRS, and rigid
node animations (translation / rotation / scale keys, LINEAR).
Standard library only.
"""
import json
import math
import struct


def quat_from_euler(x, y, z):
    """XYZ Euler angles (radians, applied X then Y then Z) to a glTF quaternion (x, y, z, w)."""
    cx, sx = math.cos(x / 2), math.sin(x / 2)
    cy, sy = math.cos(y / 2), math.sin(y / 2)
    cz, sz = math.cos(z / 2), math.sin(z / 2)
    return (
        sx * cy * cz - cx * sy * sz,
        cx * sy * cz + sx * cy * sz,
        cx * cy * sz - sx * sy * cz,
        cx * cy * cz + sx * sy * sz,
    )


class Mesh:
    """Triangle soup with per-vertex position, normal and uv."""

    def __init__(self):
        self.pos, self.nrm, self.uv, self.idx = [], [], [], []

    def vertex(self, p, n, uv=(0.0, 0.0)):
        self.pos.append(tuple(float(c) for c in p))
        self.nrm.append(tuple(float(c) for c in n))
        self.uv.append((float(uv[0]), float(uv[1])))
        return len(self.pos) - 1

    def tri(self, a, b, c):
        self.idx += [a, b, c]

    def extend(self, other, offset=(0, 0, 0), scale=1.0):
        base = len(self.pos)
        for p, n, uv in zip(other.pos, other.nrm, other.uv):
            self.vertex([p[i] * scale + offset[i] for i in range(3)], n, uv)
        self.idx += [i + base for i in other.idx]
        return self

    @property
    def triangles(self):
        return len(self.idx) // 3


class Gltf:
    def __init__(self):
        self.doc = {
            "asset": {"version": "2.0", "generator": "banner3d gltfw.py"},
            "scene": 0,
            "scenes": [{"nodes": []}],
            "nodes": [], "meshes": [], "materials": [], "textures": [], "images": [],
            "samplers": [], "accessors": [], "bufferViews": [], "buffers": [],
        }
        self.bin = bytearray()
        self.channels, self.anim_samplers = [], []

    # -- buffers
    def _view(self, data, target=None):
        while len(self.bin) % 4:
            self.bin += b"\0"
        view = {"buffer": 0, "byteOffset": len(self.bin), "byteLength": len(data)}
        if target:
            view["target"] = target
        self.bin += data
        self.doc["bufferViews"].append(view)
        return len(self.doc["bufferViews"]) - 1

    def _accessor(self, values, kind, component=5126, target=None, bounds=False):
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[kind]
        flat = [v for row in values for v in (row if width > 1 else (row,))]
        fmt = {5126: "f", 5123: "H"}[component]
        acc = {"bufferView": self._view(struct.pack("<%d%s" % (len(flat), fmt), *flat), target),
               "componentType": component, "count": len(values), "type": kind}
        if bounds:
            cols = list(zip(*values)) if width > 1 else [values]
            acc["min"] = [min(c) for c in cols]
            acc["max"] = [max(c) for c in cols]
        self.doc["accessors"].append(acc)
        return len(self.doc["accessors"]) - 1

    # -- content
    def texture(self, png_bytes, name, nearest=False):
        self.doc["images"].append({"name": name, "mimeType": "image/png",
                                   "bufferView": self._view(png_bytes)})
        f = 9728 if nearest else 9729
        self.doc["samplers"].append({"magFilter": f, "minFilter": f, "wrapS": 33071, "wrapT": 33071})
        self.doc["textures"].append({"source": len(self.doc["images"]) - 1,
                                     "sampler": len(self.doc["samplers"]) - 1})
        return len(self.doc["textures"]) - 1

    def material(self, name, colour=(1, 1, 1, 1), texture=None, roughness=1.0, alpha="OPAQUE", cutoff=0.5):
        pbr = {"baseColorFactor": list(colour), "metallicFactor": 0.0, "roughnessFactor": roughness}
        if texture is not None:
            pbr["baseColorTexture"] = {"index": texture}
        m = {"name": name, "pbrMetallicRoughness": pbr, "alphaMode": alpha}
        if alpha == "MASK":
            m["alphaCutoff"] = cutoff
        self.doc["materials"].append(m)
        return len(self.doc["materials"]) - 1

    def mesh(self, name, mesh, material):
        self.doc["meshes"].append({"name": name, "primitives": [self._primitive(mesh, material)]})
        return len(self.doc["meshes"]) - 1

    def add_primitive(self, mesh_index, mesh, material):
        """A second primitive (another material) on the same mesh, so on the same node."""
        self.doc["meshes"][mesh_index]["primitives"].append(self._primitive(mesh, material))

    def _primitive(self, mesh, material):
        assert mesh.idx and max(mesh.idx) < 65536
        prim = {
            "attributes": {
                "POSITION": self._accessor(mesh.pos, "VEC3", target=34962, bounds=True),
                "NORMAL": self._accessor(mesh.nrm, "VEC3", target=34962),
                "TEXCOORD_0": self._accessor(mesh.uv, "VEC2", target=34962),
            },
            "indices": self._accessor(mesh.idx, "SCALAR", 5123, target=34963),
            "material": material,
            "mode": 4,
        }
        return prim

    def node(self, name, mesh=None, parent=None, translation=None, rotation=None, scale=None):
        n = {"name": name}
        if mesh is not None:
            n["mesh"] = mesh
        if translation is not None:
            n["translation"] = [float(v) for v in translation]
        if rotation is not None:
            n["rotation"] = [float(v) for v in rotation]
        if scale is not None:
            n["scale"] = [float(v) for v in scale]
        self.doc["nodes"].append(n)
        i = len(self.doc["nodes"]) - 1
        if parent is None:
            self.doc["scenes"][0]["nodes"].append(i)
        else:
            self.doc["nodes"][parent].setdefault("children", []).append(i)
        return i

    def animate(self, node, translation=None, rotation=None, scale=None):
        """Each track: list of (seconds, value tuple), LINEAR."""
        for path, keys, kind in (("translation", translation, "VEC3"),
                                 ("rotation", rotation, "VEC4"),
                                 ("scale", scale, "VEC3")):
            if not keys:
                continue
            times = [float(t) for t, _ in keys]
            assert times == sorted(times), "keys must be in time order"
            self.anim_samplers.append({
                "input": self._accessor(times, "SCALAR", bounds=True),
                "output": self._accessor([tuple(v) for _, v in keys], kind),
                "interpolation": "LINEAR",
            })
            self.channels.append({"sampler": len(self.anim_samplers) - 1,
                                  "target": {"node": node, "path": path}})

    def glb(self):
        doc = dict(self.doc)
        if self.channels:
            doc["animations"] = [{"name": "Banner", "channels": self.channels, "samplers": self.anim_samplers}]
        for k in ("textures", "images", "samplers"):
            if not doc[k]:
                del doc[k]
        while len(self.bin) % 4:
            self.bin += b"\0"
        doc["buffers"] = [{"byteLength": len(self.bin)}]
        js = json.dumps(doc, separators=(",", ":")).encode()
        js += b" " * (-len(js) % 4)
        total = 12 + 8 + len(js) + 8 + len(self.bin)
        return (struct.pack("<4sII", b"glTF", 2, total)
                + struct.pack("<I4s", len(js), b"JSON") + js
                + struct.pack("<I4s", len(self.bin), b"BIN\0") + bytes(self.bin))
