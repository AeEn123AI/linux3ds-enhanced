# Blender (4.2 LTS) script: dump durmieu's xd_tux_0.blend as JSON + PNG for tux_source_glb.py.
#   blender -b xd_tux_0.blend --python blender_dump.py -- OUTDIR
# Dump the single Tux mesh (triangulated, per-corner normals and UVs) to JSON and unpack its texture.
import bpy, bmesh, json, sys
out = sys.argv[sys.argv.index("--")+1]
o = bpy.data.objects["tux"]
me = o.data
bm = bmesh.new(); bm.from_mesh(me); bmesh.ops.triangulate(bm, faces=bm.faces[:]); bm.to_mesh(me); bm.free()
me.update()
uv = me.uv_layers.active.data
cn = me.corner_normals
tris = []
for p in me.polygons:
    tri = []
    for li in p.loop_indices:
        l = me.loops[li]
        v = (o.matrix_world @ me.vertices[l.vertex_index].co)
        tri.append({"v": l.vertex_index, "p": list(v), "n": list(cn[li].vector), "uv": list(uv[li].uv)})
    tris.append({"smooth": p.use_smooth, "c": tri})
img = bpy.data.images["tux_texture.png"]
img.filepath_raw = out + "/tux_texture.png"; img.file_format = 'PNG'; img.save()
json.dump({"tris": tris, "smooth_faces": sum(p.use_smooth for p in me.polygons), "faces": len(me.polygons)}, open(out + "/tux_mesh.json", "w"))
print("dumped", len(tris), "tris")
