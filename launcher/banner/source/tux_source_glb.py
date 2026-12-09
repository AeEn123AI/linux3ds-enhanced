#!/usr/bin/env python3
"""One-off: write durmieu's Tux (OpenGameArt, CC-BY 3.0) as a static glTF.

Input is the dump that tools/blender_dump.py made from xd_tux_0.blend in
Blender 4.2 (triangulated, per-corner normals and UVs, packed texture).
Blender is Z-up with the model facing -Y; glTF is Y-up facing +Z:
(x, y, z) -> (x, z, -y), and glTF's v runs down from the top: v -> 1 - v.
Identical corners are merged so the mesh stays indexed.
Usage: tux_source_glb.py tux_mesh.json tux_texture.png out.glb
"""
import json, sys, os
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "banner3d"))
from gltfw import Gltf, Mesh

src, png, out = sys.argv[1:4]
d = json.load(open(src))
mesh = Mesh()
seen = {}
for t in d["tris"]:
    ids = []
    for c in t["c"]:
        x, y, z = c["p"]
        nx, ny, nz = c["n"]
        key = (round(x, 6), round(z, 6), round(-y, 6), round(nx, 5), round(nz, 5), round(-ny, 5),
               round(c["uv"][0], 6), round(1 - c["uv"][1], 6))
        if key not in seen:
            seen[key] = mesh.vertex(key[0:3], key[3:6], key[6:8])
        ids.append(seen[key])
    mesh.tri(*ids)
g = Gltf()
g.doc["asset"]["copyright"] = "Tux 3D model by durmieu (OpenGameArt, CC-BY 3.0); Tux design by Larry Ewing"
tex = g.texture(open(png, "rb").read(), "tux_texture")
mat = g.material("tux", texture=tex)
g.node("tux", g.mesh("tux", mesh, mat))
open(out, "wb").write(g.glb())
print("%s: %d vertices, %d triangles" % (out, len(mesh.pos), mesh.triangles))
