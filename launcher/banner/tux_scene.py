#!/usr/bin/env python3
"""The linux3ds-enhanced HOME Menu banner scene: Tux, spinning.

Reads the Tux model (tux-durmieu.glb), centres it on its vertical axis,
scales it to fill the top screen's height under the HOME Menu's fixed
banner camera, and writes banner.glb with one rigid node animation: a full
turn about Y every SPIN seconds plus a gentle bob, looping seamlessly.
Also writes banner-config.json for build_cgfx.py: the Euler rotation keys
(pycgfx would turn the glTF quaternions into Euler angles that jump at
+-90 degrees), lighting, and the budget checks.

Usage: tux_scene.py tux-durmieu.glb out-dir
"""
import io
import json
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "banner3d"))
from gltfw import Gltf, Mesh, quat_from_euler  # noqa: E402
from gltfr import Glb  # noqa: E402

# The HOME Menu itself turns every banner about the vertical axis, clockwise seen
# from above, about once in 8 s. Turn the same way (the other way they cancel out):
# together Tux goes round in about 5 s.
SPIN = 12.0         # seconds per turn of our own (one loop)
BOB = 0.35          # units up and down, four times per loop
HEIGHT = 16.5       # units tall (the top screen shows y -11..13 at z = 0; the status bar starts at y 11)
CENTRE_Y = 1.0      # the screen's middle at z = 0 is y = 1
TEX = 256           # texture size (pycgfx / HOME Menu limit)
STEP = 0.25         # key spacing in seconds for the bob
LIFT = (40, 42, 52)  # what black becomes in the texture


def main(src, outdir):
    from PIL import Image
    g_in = Glb(src)
    pos, nrm, uv, idx = g_in.primitive("tux")
    xs, ys, zs = zip(*pos)
    cx, cz = (min(xs) + max(xs)) / 2, (min(zs) + max(zs)) / 2
    scale = HEIGHT / (max(ys) - min(ys))
    cy = (min(ys) + max(ys)) / 2
    mesh = Mesh()
    for p, n, t in zip(pos, nrm, uv):
        mesh.vertex(((p[0] - cx) * scale, (p[1] - cy) * scale, (p[2] - cz) * scale), n, t)
    mesh.idx = list(idx)

    im = Image.open(io.BytesIO(g_in.image(0))).convert("RGBA").resize((TEX, TEX), Image.LANCZOS)
    # Pure black takes no lighting, so the body would read as a flat cut-out:
    # lift the darkest tones a little (black -> dark blue-grey) to let the shape show.
    r, g, b, a = im.split()
    lift = lambda base: (lambda v: int(base + v * (255 - base) / 255))
    im = Image.merge("RGBA", (r.point(lift(LIFT[0])), g.point(lift(LIFT[1])), b.point(lift(LIFT[2])), a))
    buf = io.BytesIO()
    im.save(buf, "PNG")

    g = Gltf()
    g.doc["asset"]["copyright"] = "Tux 3D model by durmieu (OpenGameArt, CC-BY 3.0); Tux design by Larry Ewing"
    mat = g.material("Tux", texture=g.texture(buf.getvalue(), "tux_texture"))
    tux = g.node("Tux", g.mesh("Tux", mesh, mat), translation=(0, CENTRE_Y, 0))
    n = int(round(SPIN / STEP))
    times = [k * STEP for k in range(n + 1)]
    bob = [(t, (0.0, CENTRE_Y + BOB * math.sin(8 * math.pi * t / SPIN), 0.0)) for t in times]
    turn = [(t, quat_from_euler(0, -2 * math.pi * t / SPIN, 0)) for t in times]
    g.animate(tux, translation=bob, rotation=turn)
    os.makedirs(outdir, exist_ok=True)
    open(os.path.join(outdir, "banner.glb"), "wb").write(g.glb())
    cfg = {
        "euler_rotation": {"Tux": [[0.0, 0.0, 0.0, 0.0], [SPIN, 0.0, -2 * math.pi, 0.0]]},
        "ambient": {"default": 0.45},
        "light_dir": [0.4, -0.45, -0.8],
        "budget": {"triangles": 1000, "materials": 1, "animated_nodes": 1},
    }
    json.dump(cfg, open(os.path.join(outdir, "banner-config.json"), "w"), indent=1)
    xs2 = [v[0] for v in mesh.pos]
    zs2 = [v[2] for v in mesh.pos]
    r = max(math.hypot(x, z) for x, z in zip(xs2, zs2))
    print("Tux: %d triangles, %.1f units tall, turning radius %.1f (screen half-width at z=0 is 20)"
          % (mesh.triangles, HEIGHT, r))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
