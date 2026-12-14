#!/usr/bin/env python3
"""Convert a banner glTF scene (.glb) to a HOME Menu banner CGFX with pycgfx,
then apply the fixes and checks that hardware-tested pycgfx banners needed.

Usage: build_cgfx.py PYCGFX_DIR scene.glb config.json out.cgfx

pycgfx (https://github.com/skyfloogle/pycgfx, MIT) does the conversion. What
this wrapper changes afterwards, and why (sources: the hardware-tested
banners of ClouDS Music FA (MIT), 3dsDL and 3ds-d2, and their bisects on
real consoles):

- every SOBJ mesh names the bone it hangs from (mesh_node_name). pycgfx
  leaves it blank; banners built that way crashed the HOME Menu as soon as
  the title was selected;
- the bone DICT's Patricia tree is rebuilt after pycgfx re-sorts the bones
  (it sorts by translucency without regenerating the tree, so name lookups
  hit the wrong bone: a null pointer read in the HOME Menu);
- every DICT in the file is then walked the way the console looks names up,
  and the build fails if any name would not be found;
- materials are matte (pycgfx's strong PBR specular stage is bypassed), get
  an ambient fill, and the single light is turned to come from the upper
  left, so nothing turned away from the camera goes black;
- texture data starts on a 0x80-byte boundary. pycgfx only aligns to 0x10,
  so where a texture lands depends on the length of every name and array
  before it. The HOME Menu uses the texture in place and hands its address to
  the GPU, and a texture that is not aligned freezes / crashes a real HOME
  Menu the moment the title is selected (both of our first banners, at 0x20
  and 0x70; emulators do not care). See ../README.md;
- every Transform animation track marks its unused rotation-W slot as
  inexistent (bit 22) and the IMAG block's size counts its 8-byte header,
  as the HOME Menu's own CGFX files do (pycgfx does neither; harmless);
- optional Y-axis billboarding for flat sprites (BillboardMode.YAxial),
  as the hardware-tested banners use for their logos.

Checks (build fails if any is broken): no skinning and no bone index /
weight streams; animation is ordinary rigid Transform members only, and
every animated bone carries its own mesh; no animated scale below
MIN_SCALE; triangle, material and animated-node budgets; textures at most
256 px and power-of-two; the file at most 0x80000 bytes (the HOME Menu's
limit for a decompressed banner CGFX).
"""
import json
import math
import sys

LIMIT = 0x80000
MIN_SCALE = 0.05
ROT_W_INEXISTENT = 1 << 22
DATA_ALIGN = 0x80    # texture data (GPU requirement; see the module docstring)


def lookup_failures(info):
    """Names a console-style Patricia lookup in this DICT would not find."""
    nodes = info.dict.nodes
    if len(nodes) <= 1:
        return []

    def bit(name, index):
        data = name.encode()
        return 1 if index // 8 < len(data) and (data[index // 8] >> (index & 7)) & 1 else 0

    failures = []
    for entry in nodes[1:]:
        cur, nxt = nodes[0], nodes[nodes[0].left_index]
        # the root's refbit is -1 (stored as 0xFFFFFFFF); descend while refbit falls
        prev_bit = math.inf
        while True:
            rb = nxt.refbit if nxt is not nodes[0] else math.inf
            if not rb < prev_bit:
                break
            prev_bit = rb
            cur = nxt
            nxt = nodes[cur.right_index] if bit(entry.name, cur.refbit) else nodes[cur.left_index]
        if nxt is not entry:
            failures.append(entry.name)
    return failures


def write_aligned(cgfx):
    """pycgfx's write(), with all IMAG data on DATA_ALIGN boundaries of the file.

    (The HOME Menu loads the CGFX at a 0x80-aligned address, so file offsets
    and addresses agree modulo 0x80.)
    """
    from cgfx.shared import StringTable

    class ImagTable(StringTable):
        @staticmethod
        def correct(s):
            return bytes(s) + b"\0" * (-len(s) % DATA_ALIGN)

    strings, imag = StringTable(), ImagTable()
    offset = strings.prepare(cgfx.prepare(0, strings, imag))
    extra = -(offset + 8) % DATA_ALIGN      # the IMAG header is 8 bytes
    strings.padding += extra
    strings.total += extra
    offset += extra
    cgfx.data.section_size = offset - cgfx.data.offset
    cgfx.header.nr_blocks = 2
    imag.offset, imag.padding = offset + 8, 0
    cgfx.header.file_size = offset + 8 + imag.total
    data = cgfx.write(strings, imag) + strings.write()
    assert len(data) == offset and not (offset + 8) % DATA_ALIGN
    return data + b"IMAG" + (imag.total + 8).to_bytes(4, "little") + imag.write()


def main(pycgfx_dir, glb_path, config_path, out_path):
    cfg = json.load(open(config_path))
    sys.path.insert(0, pycgfx_dir)
    import gltflib
    import main as pycgfx
    from cgfx.shared import ColorFloat, Vector3
    from cgfx.sobj import BillboardMode
    from cgfx.mtob import FragmentLightingFlags
    from cgfx.canm import CANMBoneTransform, PrimitiveType
    from cgfx.primitives import VertexAttributeUsage

    # Each Transform track has ten slots (scale xyz, rotation xyzw, translation xyz).
    # pycgfx never sets the flag saying the unused rotation-W slot does not exist
    # (bit 22); the HOME Menu's own animations always do.
    from cgfx.canm import TransformFlag
    _refresh = CANMBoneTransform.refresh_struct

    def _refresh_with_w(self):
        _refresh(self)
        self.flags = TransformFlag(int(self.flags) | ROT_W_INEXISTENT)
    CANMBoneTransform.refresh_struct = _refresh_with_w

    gltf = gltflib.GLTF.load(glb_path, load_file_resources=True)
    cgfx = pycgfx.convert_gltf(gltf)
    model = cgfx.data.models["COMMON"]
    bones = model.skeleton.bones
    errors = []

    stale = lookup_failures(bones)
    bones.dict.regenerate()
    print("bone lookups broken by pycgfx's sort (now rebuilt): %s" % (", ".join(stale) or "none"))

    for name, mode in cfg.get("billboard", {}).items():
        if bones[name] is None:
            errors.append("billboard bone %s not found" % name)
            continue
        bones[name].billboard_mode = BillboardMode[mode]

    bone_names = list(bones)
    material_names = list(model.materials)
    meshes_on_bone = {}
    for mesh in model.meshes.data.contents:
        shape = model.shapes.data.contents[mesh.shape_index]
        psets = shape.primitive_sets.data.contents
        related = psets[0].related_bones.data.contents
        if len(psets) != 1 or len(related) != 1:
            errors.append("shape %s: expected one primitive set bound to one bone" % shape.name)
            continue
        bone = bone_names[related[0]]
        mesh.mesh_node_name = bone
        mesh.name = shape.name = "%s_%s" % (bone, material_names[mesh.material_index])
        meshes_on_bone[bone] = meshes_on_bone.get(bone, 0) + 1
        for ps in psets:
            if ps.skinning_mode != 0:
                errors.append("%s uses skinning mode %d" % (shape.name, ps.skinning_mode))
        for attr in shape.vertex_attributes.data.contents:
            streams = attr.vertex_streams.data.contents if hasattr(attr, "vertex_streams") else (attr,)
            for s in streams:
                if s.usage in (VertexAttributeUsage.BoneIndex, VertexAttributeUsage.BoneWeight):
                    errors.append("%s has skinning vertex streams" % shape.name)

    ambient = cfg.get("ambient", {})
    for name in material_names:
        m = model.materials[name]
        level = ambient.get(name, ambient.get("default", 0.4))
        m.material_color.ambient = ColorFloat(level, level, level, 1)
        if cfg.get("matte", True):
            m.material_color.constant[0] = ColorFloat(0, 0, 0, 1)
            stage = m.fragment_shader.texture_combiners[2]
            stage.src_rgb = 0xFFF
            stage.combine_rgb = 0
            m.fragment_shader.fragment_lighting.flags = FragmentLightingFlags(0)
            m.fragment_shader.fragment_lighting_table.distribution_0_sampler = None

    lx, ly, lz = cfg.get("light_dir", (0.35, -0.5, -0.8))
    n = math.sqrt(lx * lx + ly * ly + lz * lz)
    for name in cgfx.data.lights:
        cgfx.data.lights[name].position_or_direction = Vector3(lx / n, ly / n, lz / n)

    # Euler rotation keys given directly (pycgfx derives Euler angles from glTF
    # quaternions per key, which jump at +-90 degrees and would make a full turn
    # interpolate through garbage): [[seconds, rx, ry, rz], ...], linear.
    from cgfx.canm import FloatAnimationCurve, FloatSegment, InterpolationType, QuantizationType, StepLinear64Key
    for bone, keys in cfg.get("euler_rotation", {}).items():
        anim = cgfx.data.skeletal_animations["COMMON"]
        member = anim.member_animations_data[bone] if anim else None
        if member is None:
            errors.append("euler_rotation: %s is not animated" % bone)
            continue
        for axis, col in (("rot_x", 1), ("rot_y", 2), ("rot_z", 3)):
            curve = FloatAnimationCurve()
            seg = FloatSegment()
            seg.interpolation = InterpolationType.Linear
            seg.quantization = QuantizationType.StepLinear64
            seg.keys = [StepLinear64Key(k[0] * 60, k[col]) for k in keys]
            curve.start_frame = seg.start_frame = keys[0][0] * 60
            curve.end_frame = seg.end_frame = keys[-1][0] * 60
            curve.segments.append(seg)
            setattr(member, axis, curve)
        if abs(keys[-1][0] * 60 - anim.frame_size) > 1e-3:
            errors.append("euler_rotation for %s ends at %g s, the animation at %g frames" % (bone, keys[-1][0], anim.frame_size))

    # animation: rigid Transform members only, each on a bone with its own mesh
    animated = []
    for anim_name in cgfx.data.skeletal_animations:
        anim = cgfx.data.skeletal_animations[anim_name]
        if not anim.looping:
            errors.append("animation %s does not loop" % anim_name)
        for member in anim.member_animations_data:
            m = anim.member_animations_data[member]
            if not isinstance(m, CANMBoneTransform) or m.primitive_type != PrimitiveType.Transform:
                errors.append("%s is not a rigid Transform member" % member)
            if not meshes_on_bone.get(member):
                errors.append("animated bone %s carries no mesh" % member)
            for axis in ("scale_x", "scale_y", "scale_z"):
                curve = getattr(m, axis, None)
                if curve is None or isinstance(curve, float):
                    continue
                for seg in curve.segments:
                    for k in seg.keys:
                        if abs(k.value) < MIN_SCALE:
                            errors.append("%s %s scales to %.4f" % (member, axis, k.value))
            animated.append(member)
    for kind in ("material_animations", "visibility_animations", "camera_animations", "light_animations"):
        if getattr(cgfx.data, kind).len():
            errors.append("unexpected %s" % kind)

    tris = 0
    for shape in model.shapes.data.contents:
        for ps in shape.primitive_sets.data.contents:
            for prim in ps.primitives.data.contents:
                for ist in prim.index_streams.data.contents:
                    tris += len(ist.face_data) // (2 if ist.data_type in (5122, 5123) else 1) // 3
    for name in cgfx.data.textures:
        t = cgfx.data.textures[name]
        w, h = t.width, t.height
        if w > 256 or h > 256 or w & (w - 1) or h & (h - 1) or min(w, h) < 8:
            errors.append("texture %s is %dx%d" % (name, w, h))

    budget = cfg.get("budget", {})
    if tris > budget.get("triangles", 2000):
        errors.append("%d triangles (budget %d)" % (tris, budget.get("triangles", 2000)))
    if len(material_names) > budget.get("materials", 4):
        errors.append("%d materials (budget %d)" % (len(material_names), budget.get("materials", 4)))
    if len(animated) > budget.get("animated_nodes", 3):
        errors.append("%d animated nodes (budget %d)" % (len(animated), budget.get("animated_nodes", 3)))

    tables = {
        "models": cgfx.data.models, "textures": cgfx.data.textures, "luts": cgfx.data.lookup_tables,
        "lights": cgfx.data.lights, "scenes": cgfx.data.scenes, "skeletal animations": cgfx.data.skeletal_animations,
        "bones": bones, "materials": model.materials, "animation groups": model.animation_group_descriptions,
    }
    for group in model.animation_group_descriptions:
        tables["group " + group] = model.animation_group_descriptions[group].members
    for anim_name in cgfx.data.skeletal_animations:
        tables["anim members " + anim_name] = cgfx.data.skeletal_animations[anim_name].member_animations_data
    for label, info in tables.items():
        f = lookup_failures(info)
        if f:
            errors.append("lookup in %s would not find: %s" % (label, ", ".join(f)))

    data = write_aligned(cgfx)
    assert len(data) == cgfx.header.file_size
    if len(data) > LIMIT:
        errors.append("CGFX is %d bytes, limit %d" % (len(data), LIMIT))
    if errors:
        sys.exit("refusing to write %s:\n  " % out_path + "\n  ".join(errors))
    with open(out_path, "wb") as f:
        f.write(data)
    print("%s: %d bytes (limit %d), %d triangles, materials %s, textures %s, animated nodes %s"
          % (out_path, len(data), LIMIT, tris, material_names, list(cgfx.data.textures), animated))
    for mesh in model.meshes.data.contents:
        print("  mesh %-28s on bone %s" % (mesh.name, mesh.mesh_node_name))


if __name__ == "__main__":
    if len(sys.argv) != 5:
        sys.exit(__doc__)
    main(*sys.argv[1:])
