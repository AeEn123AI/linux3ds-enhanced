#!/usr/bin/env python3
"""The linux3ds-enhanced HOME Menu banner scene: Tux, swaying.

Reads the 3D Tux made from the official Tux SVG (tux-svg.glb, see
source/tux_svg_model.py; already in banner units, 16.5 tall and centred),
lifts it to the middle of the top screen, and writes banner.glb with one
rigid node animation: a smooth sway about the vertical axis plus a gentle
bob, looping seamlessly. Also writes banner-config.json for build_cgfx.py:
the Euler rotation keys (pycgfx would turn the glTF quaternions into Euler
angles that jump at +-90 degrees), lighting, and the budget checks.

The HOME Menu turns every banner model about the vertical axis by itself:
clockwise seen from above, one turn in exactly 600 frames (10 s), starting
from facing the viewer at the moment the title is selected, which is also
when the banner's own animation starts (measured in Azahar running the real
HOME Menu: a model turning the other way at exactly that rate stayed facing
the viewer for over a minute). So the animation turns Tux the other way at
that rate, and the sway on top of it is what is seen.

Usage: tux_scene.py tux-svg.glb out-dir
"""
import json
import math
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "banner3d"))
from gltfw import Gltf, Mesh, quat_from_euler  # noqa: E402
from gltfr import Glb  # noqa: E402

HOME_TURN = 10.0    # seconds per turn of the HOME Menu's own rotation (600 frames)
LOOP = 20.0         # seconds per loop: two HOME Menu turns, three sways
SWAYS = 3           # sways (there and back) per loop: one every 6.7 s
SWAY = 35.0         # degrees either side of facing the viewer
BOB = 0.25          # units: lowest while passing the middle, highest at either end, like a pendulum
CENTRE_Y = 1.0      # the screen's middle at z = 0 is y = 1
STEP = 0.125        # key spacing in seconds (keys are interpolated linearly)


def sway(t):
    """Yaw in radians at time t: undo the HOME Menu's turn, then sway (a sine, easing in and out at both ends)."""
    return 2 * math.pi * t / HOME_TURN + math.radians(SWAY) * math.sin(2 * math.pi * SWAYS * t / LOOP)


def bob(t):
    return CENTRE_Y - BOB * math.cos(4 * math.pi * SWAYS * t / LOOP)


def main(src, outdir):
    g_in = Glb(src)
    pos, nrm, uv, idx = g_in.primitive("Tux")
    mesh = Mesh()
    for p, n, t in zip(pos, nrm, uv):
        mesh.vertex(p, n, t)
    mesh.idx = list(idx)

    g = Gltf()
    g.doc["asset"]["copyright"] = g_in.doc["asset"].get("copyright", "")
    mat = g.material("Tux", texture=g.texture(g_in.image(0), "tux_texture"))
    tux = g.node("Tux", g.mesh("Tux", mesh, mat), translation=(0, CENTRE_Y, 0))
    n = int(round(LOOP / STEP))
    times = [LOOP * k / n for k in range(n + 1)]
    if abs(LOOP / HOME_TURN - round(LOOP / HOME_TURN)) > 1e-9:
        sys.exit("LOOP must be a whole number of HOME Menu turns")
    lift = [(t, (0.0, bob(t), 0.0)) for t in times]
    turn = [(t, quat_from_euler(0, sway(t), 0)) for t in times]
    g.animate(tux, translation=lift, rotation=turn)
    os.makedirs(outdir, exist_ok=True)
    open(os.path.join(outdir, "banner.glb"), "wb").write(g.glb())
    cfg = {
        "euler_rotation": {"Tux": [[t, 0.0, sway(t), 0.0] for t in times]},
        "ambient": {"default": 0.5},
        "light_dir": [0.4, -0.45, -0.8],
        "budget": {"triangles": 1000, "materials": 1, "animated_nodes": 1},
    }
    json.dump(cfg, open(os.path.join(outdir, "banner-config.json"), "w"), indent=1)
    r = max(math.hypot(p[0], p[2]) for p in mesh.pos)
    print("Tux: %d triangles, sway +-%g degrees every %.2f s, turning radius %.1f (screen half-width at z=0 is 20)"
          % (mesh.triangles, SWAY, LOOP / SWAYS, r))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
