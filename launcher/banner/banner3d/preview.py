#!/usr/bin/env python3
"""Render a HOME Menu banner CGFX / .bnr the way the banner camera sees it.

Everything comes from the parsed file (cgfx_check.py's reader): vertex and
index streams, the RGBA4 texture decoded from its tiled data, bone rest
transforms, the COMMON skeletal animation's curves, billboard modes, the
materials' ambient level and the light's direction. A small numpy
rasteriser draws it with the HOME Menu's fixed banner camera (pycgfx's
banner-camera.gltf: at (0, 1, 44.786) looking down -z, 30 degree vertical
field of view, 400x240, near 26.5), back-face culling, a depth buffer,
perspective-correct texturing, matte lighting
(texture x (ambient + diffuse x max(0, n.l))), and alpha cut-out.

It is an approximation of the 3DS GPU, meant to show the geometry,
textures, framing and motion the file really contains. The animation is
shown the way the HOME Menu plays it: the HOME Menu also turns the whole
model about the vertical axis, clockwise seen from above, once every 600
frames, starting together with the animation when the title is selected
(measured in Azahar running the real HOME Menu), and so does the preview.

Usage: preview.py FILE.cgfx|FILE.bnr OUTDIR [--frames N] [--tag NAME]
Writes OUTDIR/NAME.gif (one loop), NAME-frames.png (contact sheet),
NAME-turn.png (the model alone turned 0, 50 and 100 degrees about y: its
sides) and NAME-texture.png (decoded texture).
"""
import math
import os
import sys

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cgfx_check  # noqa: E402

W, H, SS = 400, 240, 2
CAM = np.array([0.0, 1.0, 44.786])
FOVY = math.radians(30)
NEAR = 26.5
HOME_TURN_FRAMES = 600     # the HOME Menu's own turn of every banner model


def home_turn(frame):
    return -2 * math.pi * frame / HOME_TURN_FRAMES


def morton(x, y):
    m = 0
    for b in range(3):
        m |= ((x >> b) & 1) << (2 * b) | ((y >> b) & 1) << (2 * b + 1)
    return m


def decode_texture(t):
    """Tiled PICA texture -> RGBA float array, rows in memory order (row 0 = first in memory)."""
    w, h, fmt, data = t["width"], t["height"], t["format"], t["data"]
    if fmt != 4:
        raise SystemExit("preview only decodes RGBA4 (format 4), not %d" % fmt)
    px = np.frombuffer(data[: w * h * 2], dtype="<u2")
    out = np.zeros((h, w, 4), dtype=np.float32)
    order = np.array([morton(i % 8, i // 8) for i in range(64)])
    tiles = px.reshape(-1, 64)
    k = 0
    for ty in range(h // 8):
        for tx in range(w // 8):
            tile = tiles[k][order].reshape(8, 8)
            k += 1
            blk = np.stack([(tile >> 12) & 15, (tile >> 8) & 15, (tile >> 4) & 15, tile & 15], -1)
            out[ty * 8:ty * 8 + 8, tx * 8:tx * 8 + 8] = blk / 15.0
    return out


def curve_value(cv, f):
    if not isinstance(cv, dict):
        return cv
    segs = cv["segments"]
    seg = segs[0]
    for s in segs:
        if s["start"] <= f:
            seg = s
    keys = seg["keys"]
    if seg["single"] or len(keys) == 1:
        return keys[0][1]
    if f <= keys[0][0]:
        return keys[0][1]
    if f >= keys[-1][0]:
        return keys[-1][1]
    for a, b in zip(keys, keys[1:]):
        if a[0] <= f <= b[0]:
            t = (f - a[0]) / (b[0] - a[0]) if b[0] > a[0] else 0
            if seg["interp"] == 0:
                return a[1]
            if seg["interp"] == 2 and len(a) >= 3:
                d = b[0] - a[0]
                out_s = a[3] if len(a) == 4 else a[2]
                in_s = b[2]
                t2, t3 = t * t, t * t * t
                return ((2 * t3 - 3 * t2 + 1) * a[1] + (t3 - 2 * t2 + t) * out_s * d
                        + (-2 * t3 + 3 * t2) * b[1] + (t3 - t2) * in_s * d)
            return a[1] + (b[1] - a[1]) * t
    return keys[-1][1]


def rot_xyz(r):
    cx, sx = math.cos(r[0]), math.sin(r[0])
    cy, sy = math.cos(r[1]), math.sin(r[1])
    cz, sz = math.cos(r[2]), math.sin(r[2])
    rx = np.array([[1, 0, 0], [0, cx, -sx], [0, sx, cx]])
    ry = np.array([[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]])
    rz = np.array([[cz, -sz, 0], [sz, cz, 0], [0, 0, 1]])
    return rz @ ry @ rx


def bone_worlds(model, anim, frame, turn=0.0):
    bones = model["skeleton"]["bones"]
    worlds = []
    members = anim["members"] if anim else {}
    for i, b in enumerate(bones):
        s, r, t = list(b["scale"]), list(b["rotation"]), list(b["translation"])
        m = members.get(b["name"])
        if m:
            ch = m["channels"]
            for k, (lst, key) in enumerate(((s, "scale"), (r, "rot"), (t, "pos"))):
                for j, ax in enumerate("xyz"):
                    if key + "_" + ax in ch:
                        lst[j] = curve_value(ch[key + "_" + ax], frame)
        local = np.eye(4)
        local[:3, :3] = rot_xyz(r) @ np.diag(s)
        local[:3, 3] = t
        if b["parent_id"] >= 0:
            world = worlds[b["parent_id"]] @ local
        else:
            world = np.eye(4)
            world[:3, :3] = rot_xyz((0, turn, 0))
            world = world @ local
        if b["billboard"] in (5, 6):  # Y-axial: keep scale and position, face the viewer
            sc = np.linalg.norm(world[:3, :3], axis=0)
            pos = world[:3, 3].copy()
            if b["billboard"] == 6:
                d = CAM - pos
                ang = math.atan2(d[0], d[2])
            else:
                ang = 0.0
            world = np.eye(4)
            world[:3, :3] = rot_xyz((0, ang, 0)) @ np.diag(sc)
            world[:3, 3] = pos
        worlds.append(world)
    return worlds


class Scene:
    def __init__(self, path):
        bnr, c = cgfx_check.load(path)
        if c["errors"]:
            raise SystemExit("file has errors: %s" % c["errors"][:5])
        self.c = c
        self.model = c["models"]["COMMON"]
        self.anim = c["skeletal_animations"].get("COMMON")
        self.frames = self.anim["frames"] if self.anim else 1
        self.tex = {n: decode_texture(t) for n, t in c["textures"].items()}
        light = next(iter(c["lights"].values()), None)
        d = np.array(light["direction"] if light else (0, 0, -1), dtype=float)
        self.to_light = -d / np.linalg.norm(d)
        self.light_amb = np.array(light["ambient"][:3]) if light else np.ones(3)
        self.light_dif = np.array(light["diffuse"][:3]) if light else np.ones(3)
        names = [b["name"] for b in self.model["skeleton"]["bones"]]
        self.draws = []
        mats = list(self.model["materials"].values())
        for me in self.model["meshes"]:
            shape = self.model["shapes"][me["shape"]]
            mat = mats[me["material"]]
            bone = shape["psets"][0]["bones"][0] if shape["psets"][0]["bones"] else names.index(me["node_name"])
            at = shape["attributes"]
            pos = np.array(at[0]["values"], dtype=float) + np.array(shape["position_offset"])
            nrm = np.array(at[1]["values"], dtype=float) if 1 in at and "values" in at[1] else np.zeros_like(pos)
            uv = np.array(at[4]["values"], dtype=float) if 4 in at and "values" in at[4] else np.zeros((len(pos), 2))
            idx = np.array([i for ps in shape["psets"] for il in ps["indices"] for i in il], dtype=int).reshape(-1, 3)
            tex = self.tex.get(mat["textures"][0]["ref"]["linked"]) if mat["textures"] else None
            self.draws.append(dict(bone=bone, pos=pos, nrm=nrm, uv=uv, idx=idx, tex=tex,
                                   amb=np.array(mat["ambient"][:3]), dif=np.array(mat["diffuse"][:3]),
                                   translucent=mat["translucency"]))

    def render(self, frame, turn=0.0, background=None):
        w, h = W * SS, H * SS
        color = np.zeros((h, w, 3), dtype=np.float32)
        if background is not None:
            color[:] = background
        depth = np.full((h, w), np.inf, dtype=np.float32)
        worlds = bone_worlds(self.model, self.anim, frame, turn)
        f = 1 / math.tan(FOVY / 2)
        aspect = W / H
        for d in sorted(self.draws, key=lambda d: d["translucent"]):
            m = worlds[d["bone"]]
            p = d["pos"] @ m[:3, :3].T + m[:3, 3]
            n = d["nrm"] @ np.linalg.inv(m[:3, :3])
            n /= np.maximum(np.linalg.norm(n, axis=1, keepdims=True), 1e-9)
            v = p - CAM                      # camera looks down -z, up +y
            zc = -v[:, 2]
            sx = (v[:, 0] * f / aspect / zc * 0.5 + 0.5) * w
            sy = (0.5 - v[:, 1] * f / zc * 0.5) * h
            lit = np.clip(d["amb"] * self.light_amb + d["dif"] * self.light_dif * np.clip(n @ self.to_light, 0, None)[:, None], 0, 1)
            for tri in d["idx"]:
                if (zc[tri] < NEAR).any():
                    continue  # (near-plane clipping not modelled: skip)
                x0, y0 = sx[tri], sy[tri]
                area = (x0[1] - x0[0]) * (y0[2] - y0[0]) - (x0[2] - x0[0]) * (y0[1] - y0[0])
                if area >= 0:   # screen y points down: counter-clockwise front faces have negative area
                    continue
                xmin, xmax = max(int(x0.min()), 0), min(int(x0.max()) + 1, w)
                ymin, ymax = max(int(y0.min()), 0), min(int(y0.max()) + 1, h)
                if xmin >= xmax or ymin >= ymax:
                    continue
                gx, gy = np.meshgrid(np.arange(xmin, xmax) + 0.5, np.arange(ymin, ymax) + 0.5)
                w0 = ((x0[1] - gx) * (y0[2] - gy) - (x0[2] - gx) * (y0[1] - gy)) / area
                w1 = ((x0[2] - gx) * (y0[0] - gy) - (x0[0] - gx) * (y0[2] - gy)) / area
                w2 = 1 - w0 - w1
                inside = (w0 >= 0) & (w1 >= 0) & (w2 >= 0)
                if not inside.any():
                    continue
                iz = 1 / zc[tri]
                q = w0 * iz[0] + w1 * iz[1] + w2 * iz[2]
                z = 1 / np.where(q > 0, q, 1e-9)
                sub = depth[ymin:ymax, xmin:xmax]
                ok = inside & (z < sub)
                if not ok.any():
                    continue
                pw = [w0 * iz[0] / q, w1 * iz[1] / q, w2 * iz[2] / q]
                shade = sum(pw[k][..., None] * lit[tri[k]] for k in range(3))
                if d["tex"] is not None:
                    tu = sum(pw[k] * d["uv"][tri[k], 0] for k in range(3))
                    tv = sum(pw[k] * d["uv"][tri[k], 1] for k in range(3))
                    th, tw = d["tex"].shape[:2]
                    # memory row 0 holds the picture's bottom row (pycgfx flips it), so glTF v
                    # (0 = top) lands on memory row (1 - v) * h
                    ix = np.clip(tu * tw, 0, tw - 1).astype(int)
                    iy = np.clip((1 - tv) * th, 0, th - 1).astype(int)
                    texel = d["tex"][iy, ix]
                    ok &= texel[..., 3] >= 0.5
                    rgb = texel[..., :3] * shade
                else:
                    rgb = shade
                sub[ok] = z[ok]
                color[ymin:ymax, xmin:xmax][ok] = rgb[ok]
        img = Image.fromarray((np.clip(color, 0, 1) * 255).astype(np.uint8))
        return img.resize((W, H), Image.LANCZOS)


def home_background():
    """A plain stand-in for a HOME Menu theme behind the banner (light grey, darker at the bottom)."""
    g = np.linspace(0.93, 0.80, H * SS)[:, None, None]
    return np.broadcast_to(g, (H * SS, W * SS, 3)).astype(np.float32)


def main(argv):
    args = argv[1:]
    nframes, tag = 60, "banner"
    if "--frames" in args:
        i = args.index("--frames")
        nframes = int(args[i + 1])
        del args[i:i + 2]
    if "--tag" in args:
        i = args.index("--tag")
        tag = args[i + 1]
        del args[i:i + 2]
    if len(args) != 2:
        sys.exit(__doc__)
    src, outdir = args
    os.makedirs(outdir, exist_ok=True)
    sc = Scene(src)
    bg = home_background()
    frames = [sc.render(f, turn=home_turn(f), background=bg) for f in (sc.frames * k / nframes for k in range(nframes))]
    ms = int(round(1000 * sc.frames / 60 / nframes))
    frames[0].save(os.path.join(outdir, tag + ".gif"), save_all=True, append_images=frames[1:],
                   duration=ms, loop=0, optimize=False)
    sheet = Image.new("RGB", (W * 3, H * 2))
    for k in range(6):   # sevenths, so the six don't all catch the same phase of a motion repeating 2, 3 or 6 times a loop
        sheet.paste(frames[k * nframes // 7], ((k % 3) * W, (k // 3) * H))
    sheet.save(os.path.join(outdir, tag + "-frames.png"))
    turn = Image.new("RGB", (W * 3, H))
    for k, ang in enumerate((0, 50, 100)):
        im = sc.render(0, turn=math.radians(ang), background=bg)
        ImageDraw.Draw(im).text((6, 4), "model turned %d deg" % ang, fill=(200, 0, 0))
        turn.paste(im, (k * W, 0))
    turn.save(os.path.join(outdir, tag + "-turn.png"))
    for n, t in sc.tex.items():
        Image.fromarray((t[::-1] * 255).astype(np.uint8), "RGBA").save(os.path.join(outdir, "%s-texture-%s.png" % (tag, n)))
    frames[0].save(os.path.join(outdir, tag + ".png"))
    print("%s: %d frames of %d ms (%.2f s loop) -> %s/%s.gif" % (src, nframes, ms, sc.frames / 60, outdir, tag))


if __name__ == "__main__":
    main(sys.argv)
