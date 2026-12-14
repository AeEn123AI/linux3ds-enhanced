#!/usr/bin/env python3
"""One-off: turn the official Tux SVG into a puffy 3D Tux (tux-svg.glb).

The SVG (github.com/garrett/Tux, CC0) is rendered with rsvg-convert and cut
into its colour regions: the black body, the white belly, the eye patches,
the pupils, the beak, the two feet, and the two bits of black flipper that lie
on top of the belly and the right foot. Each region is "inflated": its outline
is the rim, rings are traced along lines of equal distance from the outline,
and a ring at distance d stands out by S * sqrt(d * (2R - d)) (R = the region's
largest distance), which gives a round cushion whose sides meet the outline
square on, so the silhouette stays round when Tux turns. The body is closed
(a front and a back cushion sharing the rim) and so are the feet; the other
regions sit on whatever is below them, a hair in front of it, so the layers
read in the same order as in the logo.

From the front every surface takes its colour from the logo itself: the
texture is the SVG rendered at 256 px (blacks lifted a little so the light
shows the shape) and the front faces use a straight-on projection of it, rims
inset by a texel so they never pick up a neighbour's colour. Faces never seen
from the front (the backs, and the body behind the feet) use small flat
swatches at the right edge of the texture.

Needs: numpy, Pillow, rsvg-convert (librsvg). Writes a glTF in banner units
(16.5 tall, centred) that tux_scene.py animates.

Usage: tux_svg_model.py tux.svg out.glb [preview-dir]
"""
import io
import math
import os
import subprocess
import sys
import tempfile
from collections import deque

import numpy as np
from PIL import Image, ImageDraw

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "banner3d"))
from gltfw import Gltf, Mesh  # noqa: E402

H = 640                 # raster height used for the geometry
TEX = 256               # texture size
HEIGHT = 16.5           # model height in banner units
LIFT = (36, 36, 40)     # what pure black becomes in the texture
CAM_DIST = 44.786       # the HOME Menu's banner camera: z of the eye (the model sits at its eye height)
EPS = 1.0               # raster px between stacked layers
INSET = 3.0             # raster px the rim's texture lookup is pulled inwards

# name: rings (points per loop, rim first), ring levels (fractions of R),
#       front / back inflation (0 back = open, sits on what is below it)
REGIONS = {
    "body":    dict(n=(42, 34, 26, 18, 10), lv=(0.06, 0.25, 0.55, 0.85), front=1.0, back=1.3),
    "belly":   dict(n=(30, 20, 10),     lv=(0.12, 0.5),       front=0.33),
    "flipper": dict(n=(12, 6),          lv=(0.35,),           front=0.6),
    "eye_l":   dict(n=(16, 9),          lv=(0.3,),            front=0.45),
    "eye_r":   dict(n=(16, 9),          lv=(0.3,),            front=0.45),
    "pupil_l": dict(n=(10, 5),          lv=(0.4,),            front=0.5),
    "pupil_r": dict(n=(10, 5),          lv=(0.4,),            front=0.5),
    "beak":    dict(n=(24, 14),         lv=(0.25,),           front=0.75),
    "foot_l":  dict(n=(26, 16, 6),      lv=(0.15, 0.55),      front=0.7, back=0.7),
    "foot_r":  dict(n=(26, 16, 6),      lv=(0.15, 0.55),      front=0.7, back=0.7),
    "hand":    dict(n=(14, 7),          lv=(0.35,),           front=0.55),
}
FOOT_FLOOR = 0.4        # feet stand at least this far forward (fraction of the body's depth)


# ---------------------------------------------------------------- raster helpers
def components(mask):
    """4-connected components of a bool array, largest first."""
    h, w = mask.shape
    lab = np.zeros(mask.shape, np.int32)
    comps = []
    flat = mask.ravel()
    labf = lab.ravel()
    for start in np.flatnonzero(flat):
        if labf[start]:
            continue
        n = len(comps) + 1
        labf[start] = n
        q = deque([start])
        pix = []
        while q:
            p = q.popleft()
            pix.append(p)
            y, x = divmod(p, w)
            for dy, dx in ((-1, 0), (1, 0), (0, -1), (0, 1)):
                yy, xx = y + dy, x + dx
                if 0 <= yy < h and 0 <= xx < w:
                    pp = yy * w + xx
                    if flat[pp] and not labf[pp]:
                        labf[pp] = n
                        q.append(pp)
        c = np.zeros(h * w, bool)
        c[pix] = True
        comps.append(c.reshape(h, w))
    comps.sort(key=lambda c: -c.sum())
    return comps


def fill_holes(mask):
    out = mask.copy()
    for c in components(~mask):
        ys, xs = np.nonzero(c)
        if ys.min() > 0 and xs.min() > 0 and ys.max() < mask.shape[0] - 1 and xs.max() < mask.shape[1] - 1:
            out |= c
    return out


def hull_mask(mask):
    ys, xs = np.nonzero(mask)
    pts = sorted(set(zip(xs.tolist(), ys.tolist())))
    pts = sorted({(x + dx, y + dy) for x, y in pts for dx in (0, 1) for dy in (0, 1)})

    def cross(o, a, b):
        return (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])
    lower, upper = [], []
    for p in pts:
        while len(lower) >= 2 and cross(lower[-2], lower[-1], p) <= 0:
            lower.pop()
        lower.append(p)
    for p in reversed(pts):
        while len(upper) >= 2 and cross(upper[-2], upper[-1], p) <= 0:
            upper.pop()
        upper.append(p)
    poly = lower[:-1] + upper[:-1]
    im = Image.new("L", (mask.shape[1], mask.shape[0]), 0)
    ImageDraw.Draw(im).polygon([(x - 0.5, y - 0.5) for x, y in poly], fill=255)
    return np.asarray(im) > 127


def dilate(mask, r):
    out = mask.copy()
    for _ in range(r):
        m = out.copy()
        m[1:] |= out[:-1]
        m[:-1] |= out[1:]
        m[:, 1:] |= out[:, :-1]
        m[:, :-1] |= out[:, 1:]
        out = m
    return out


def distance(mask):
    """Euclidean distance (px) from each inside pixel centre to the outline."""
    pad = np.pad(mask, 1)
    edge = ~pad & (np.roll(pad, 1, 0) | np.roll(pad, -1, 0) | np.roll(pad, 1, 1) | np.roll(pad, -1, 1))
    ey, ex = np.nonzero(edge)
    ey, ex = ey - 1.0, ex - 1.0
    iy, ix = np.nonzero(mask)
    d = np.full(len(iy), np.inf)
    for s in range(0, len(ey), 48):
        dy = iy[:, None] - ey[None, s:s + 48]
        dx = ix[:, None] - ex[None, s:s + 48]
        d = np.minimum(d, np.sqrt(dy * dy + dx * dx).min(1))
    out = np.zeros(mask.shape)
    out[iy, ix] = d - 0.5
    return out


def bilinear(field, x, y):
    """Sample a raster at pixel-corner coordinates (x, y) (pixel i spans i..i+1)."""
    h, w = field.shape
    fx, fy = np.clip(x - 0.5, 0, w - 1.001), np.clip(y - 0.5, 0, h - 1.001)
    x0, y0 = int(fx), int(fy)
    tx, ty = fx - x0, fy - y0
    return ((field[y0, x0] * (1 - tx) + field[y0, x0 + 1] * tx) * (1 - ty)
            + (field[y0 + 1, x0] * (1 - tx) + field[y0 + 1, x0 + 1] * tx) * ty)


# ---------------------------------------------------------------- outlines
def outer_loop(mask):
    """The outline of the largest 4-connected blob, as pixel-corner points, counter-clockwise on screen."""
    m = components(mask)[0]
    h, w = m.shape
    pad = np.pad(m, 1)
    nxt = {}
    # inside on the right when walking (image coords, y down)
    ys, xs = np.nonzero(m)
    for y, x in zip(ys.tolist(), xs.tolist()):
        if not pad[y, x + 1]:
            nxt.setdefault((x, y), []).append((x + 1, y))
        if not pad[y + 1, x + 2]:
            nxt.setdefault((x + 1, y), []).append((x + 1, y + 1))
        if not pad[y + 2, x + 1]:
            nxt.setdefault((x + 1, y + 1), []).append((x, y + 1))
        if not pad[y + 1, x]:
            nxt.setdefault((x, y + 1), []).append((x, y))
    start = min(nxt)            # top-left corner: on the outer outline
    loop = [start]
    prev, cur = None, start
    while True:
        outs = nxt[cur]
        if len(outs) == 1 or prev is None:
            n = outs[0]
        else:                   # pinch: turn right (towards the inside)
            d = (cur[0] - prev[0], cur[1] - prev[1])
            right = (-d[1], d[0])
            n = next((o for o in outs if (o[0] - cur[0], o[1] - cur[1]) == right), outs[0])
        outs.remove(n)
        prev, cur = cur, n
        if cur == start:
            break
        loop.append(cur)
    p = np.array(loop, float)
    for _ in range(4):          # smooth the staircase
        p = (np.roll(p, 1, 0) + 2 * p + np.roll(p, -1, 0)) / 4
    return p


def resample(p, n):
    seg = np.linalg.norm(np.roll(p, -1, 0) - p, axis=1)
    s = np.concatenate([[0], np.cumsum(seg)])
    t = np.linspace(0, s[-1], n, endpoint=False)
    q = np.vstack([p, p[:1]])
    return np.stack([np.interp(t, s, q[:, 0]), np.interp(t, s, q[:, 1])], 1)


def stitch(a, b, ia, ib):
    """Triangles joining loop a (outer) to loop b (inner), both indexed lists."""
    na, nb = len(a), len(b)
    j0 = int(np.argmin(np.linalg.norm(b - a[0], axis=1)))
    b_ord = [(j0 + k) % nb for k in range(nb)]
    tris = []
    i = j = 0
    while i < na or j < nb:
        ai, ai1 = i % na, (i + 1) % na
        bj, bj1 = b_ord[j % nb], b_ord[(j + 1) % nb]
        if j >= nb or (i < na and np.linalg.norm(a[ai1] - b[bj]) <= np.linalg.norm(a[ai] - b[bj1])):
            tris.append((ia[ai], ia[ai1], ib[bj]))
            i += 1
        else:
            tris.append((ia[ai], ib[bj1], ib[bj]))
            j += 1
    return tris


def ear_clip(p, idx):
    """Triangulate a simple polygon (its points p, vertex ids idx), best-shaped ear first."""
    order = list(range(len(p)))
    area = sum(p[i][0] * p[(i + 1) % len(p)][1] - p[(i + 1) % len(p)][0] * p[i][1] for i in range(len(p)))
    sgn = 1 if area > 0 else -1
    tris = []

    def inside(t, a, b, c):
        def s(u, v, w):
            return (v[0] - u[0]) * (w[1] - u[1]) - (v[1] - u[1]) * (w[0] - u[0])
        d1, d2, d3 = s(a, b, t), s(b, c, t), s(c, a, t)
        return (d1 * sgn > 0) and (d2 * sgn > 0) and (d3 * sgn > 0)
    while len(order) > 3:
        best, score = None, -1
        for k in range(len(order)):
            i0, i1, i2 = order[k - 1], order[k], order[(k + 1) % len(order)]
            a, b, c = p[i0], p[i1], p[i2]
            cr = (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0])
            if cr * sgn <= 0:
                continue
            if any(inside(p[o], a, b, c) for o in order if o not in (i0, i1, i2)):
                continue
            ang = []
            for u, v, w in ((a, b, c), (b, c, a), (c, a, b)):
                e1, e2 = v - u, w - u
                ang.append(math.acos(max(-1, min(1, e1 @ e2 / (np.linalg.norm(e1) * np.linalg.norm(e2) + 1e-9)))))
            if min(ang) > score:
                best, score = k, min(ang)
        if best is None:
            raise SystemExit("ear clipping failed")
        k = best
        tris.append((idx[order[k - 1]], idx[order[k]], idx[order[(k + 1) % len(order)]]))
        order.pop(k)
    tris.append(tuple(idx[o] for o in order))
    return tris


# ---------------------------------------------------------------- regions
def segment(rgba):
    rgb = rgba[..., :3] / 255.0
    op = rgba[..., 3] > 127
    mx, mn = rgb.max(-1), rgb.min(-1)
    sat = np.where(mx > 0, (mx - mn) / np.maximum(mx, 1e-6), 0)
    yellow = op & (sat > 0.45) & (mx > 0.25) & (rgb[..., 0] > rgb[..., 2] + 0.15)
    white = op & ~yellow & (mx > 0.55) & (sat < 0.25)
    black = op & ~yellow & ~white
    h = rgba.shape[0]

    def cy(c):
        return np.nonzero(c)[0].mean()

    def cx(c):
        return np.nonzero(c)[1].mean()
    ys = [c for c in components(yellow)[:6] if c.sum() > 200]
    feet = sorted([c for c in ys if cy(c) > 0.6 * h][:2], key=cx)
    beak = [c for c in ys if cy(c) < 0.4 * h][0]
    ws = [c for c in components(white)[:8] if c.sum() > 100]
    belly = ws[0]
    eyes = sorted([c for c in ws[1:] if cy(c) < 0.3 * h][:2], key=cx)

    def biggest(m):
        return components(m)[0]
    flipper = biggest(black & hull_mask(belly))
    hand = biggest(black & hull_mask(feet[1]))
    eye_geo = [hull_mask(e) & ~yellow for e in eyes]
    pupils = [fill_holes(biggest(black & g)) for g in eye_geo]
    regions = {
        "flipper": flipper,
        "belly": fill_holes(belly | flipper),
        "eye_l": fill_holes(eye_geo[0]), "eye_r": fill_holes(eye_geo[1]),
        "pupil_l": pupils[0], "pupil_r": pupils[1],
        "beak": fill_holes(beak),
        "foot_l": fill_holes(feet[0]),
        "foot_r": fill_holes(feet[1] | hand),
        "hand": hand,
    }
    # the body: everything that is not a foot, filled in row by row behind the feet
    rest = op & ~(regions["foot_l"] | regions["foot_r"]) | hand
    body = np.zeros_like(op)
    for y in range(h):
        xs = np.nonzero(rest[y])[0]
        if len(xs):
            body[y, xs.min():xs.max() + 1] = True
    regions["body"] = fill_holes(biggest(body))
    return regions


ORDER = ["body", "belly", "flipper", "eye_l", "eye_r", "pupil_l", "pupil_r", "beak", "foot_l", "foot_r", "hand"]
SWATCH = {"black": (236, 16), "foot": (236, 48)}   # texel centres of the flat swatches


def build(svg, out, preview_dir=None):
    with tempfile.TemporaryDirectory() as tmp:
        big = os.path.join(tmp, "big.png")
        tex = os.path.join(tmp, "tex.png")
        subprocess.run(["rsvg-convert", "-h", str(H), svg, "-o", big], check=True)
        subprocess.run(["rsvg-convert", "-h", str(TEX), svg, "-o", tex], check=True)
        rgba = np.asarray(Image.open(big).convert("RGBA")).astype(float)
        logo = Image.open(tex).convert("RGBA")
    regions = segment(rgba)
    h, w = regions["body"].shape

    # ---- texture: the logo on black, blacks lifted, flat swatches on the right
    texim = Image.new("RGBA", (TEX, TEX), (0, 0, 0, 255))
    texim.alpha_composite(logo, (0, 0))
    r, g, b, _ = texim.split()

    def lift(base):
        return lambda v: int(round(base + v * (255 - base) / 255))
    texim = Image.merge("RGB", (r.point(lift(LIFT[0])), g.point(lift(LIFT[1])), b.point(lift(LIFT[2]))))
    feet_px = rgba[regions["foot_l"] | regions["foot_r"]][:, :3]
    foot_back = tuple(int(c * 0.8) for c in np.median(feet_px, 0))
    d = ImageDraw.Draw(texim)
    d.rectangle((224, 4, 251, 27), fill=LIFT)
    d.rectangle((224, 36, 251, 59), fill=foot_back)
    texim = texim.convert("RGBA")
    k = TEX / H                              # texels per raster px
    if logo.width > 216 or abs(k * w - logo.width) > 1.5:
        raise SystemExit("unexpected logo size %dx%d" % logo.size)

    # ---- geometry
    ztop = np.zeros((h, w))                  # front surface built so far (raster px)
    body_depth = None
    verts, tris, tri_class = [], [], []      # verts: [x, y, z] raster px (y down, z towards the viewer)
    uv_of = {}                               # vertex id -> raster point used for its front texture lookup
    counts = {}
    for name in ORDER:
        spec = REGIONS[name]
        mask = regions[name]
        dist = distance(mask)
        R = dist.max()

        def f(dd):
            dd = min(dd, R)
            return math.sqrt(max(dd * (2 * R - dd), 0))
        if name == "body":
            base_field = np.zeros((h, w))
        else:
            base_field = ztop + EPS
            if name.startswith("foot"):
                base_field = np.maximum(base_field, FOOT_FLOOR * body_depth)
        loops = [outer_loop(mask)]
        for lv in spec["lv"]:
            m = dist >= lv * R
            comps = components(m)
            if len(comps) > 1 and comps[1].sum() > 0.02 * comps[0].sum():
                print("  note: %s ring %.2f splits; keeping the largest piece" % (name, lv))
            loops.append(outer_loop(comps[0]))
        levels = [0.0] + [lv * R for lv in spec["lv"]]
        rings = [resample(lp, n) for lp, n in zip(loops, spec["n"])]
        # rim normals (inwards) for the texture inset
        rim = rings[0]
        tang = np.roll(rim, -1, 0) - np.roll(rim, 1, 0)
        inward = np.stack([-tang[:, 1], tang[:, 0]], 1)
        inward /= np.linalg.norm(inward, axis=1)[:, None] + 1e-9
        c = rim.mean(0)
        if np.sum(np.einsum("ij,ij->i", inward, c - rim)) < 0:
            inward = -inward
        front_ids, back_ids = [], []
        closed = "back" in spec
        for ri, (ring, lv) in enumerate(zip(rings, levels)):
            fid, bid = [], []
            for pi, (x, y) in enumerate(ring):
                base = bilinear(base_field, x, y)
                vid = len(verts)
                verts.append([x, y, base + spec["front"] * f(lv)])
                look = (x, y) if ri else tuple(np.array([x, y]) + INSET * inward[pi])
                uv_of[vid] = look
                fid.append(vid)
                if closed:
                    if ri == 0:
                        bid.append(vid)          # the rim is shared
                    else:
                        bid.append(len(verts))
                        verts.append([x, y, base - spec["back"] * f(lv)])
            front_ids.append(fid)
            back_ids.append(bid)
        start = len(tris)
        for side, ids in (("front", front_ids), ("back", back_ids if closed else None)):
            if ids is None:
                continue
            st = []
            for a in range(len(rings) - 1):
                st += stitch(rings[a], rings[a + 1], ids[a], ids[a + 1])
            st += ear_clip(rings[-1], ids[-1])
            for t in st:
                p = [np.array(verts[i][:2]) for i in t]
                cr = (p[1][0] - p[0][0]) * (p[2][1] - p[0][1]) - (p[1][1] - p[0][1]) * (p[2][0] - p[0][0])
                # y is down: counter-clockwise on screen (seen from +z) is cr < 0
                want_ccw = side == "front"
                if (cr < 0) != want_ccw:
                    t = (t[0], t[2], t[1])
                tris.append(t)
                tri_class.append((name, side))
        counts[name] = len(tris) - start
        # this region's front surface, for whatever sits on it
        zr = base_field + spec["front"] * np.sqrt(np.clip(np.minimum(dist, R) * (2 * R - np.minimum(dist, R)), 0, None))
        ztop = np.where(mask, np.maximum(ztop, zr), ztop)
        if name == "body":
            body_depth = spec["front"] * R
    print("triangles: %d  (%s)" % (len(tris), ", ".join("%s %d" % kv for kv in counts.items())))

    # ---- normals over the shared vertices
    V = np.array(verts, float)
    P = np.stack([V[:, 0], -V[:, 1], V[:, 2]], 1)      # y up
    N = np.zeros_like(P)
    for t in tris:
        a, b, c = P[list(t)]
        n = np.cross(b - a, c - a)
        for i in t:
            N[i] += n
    N /= np.linalg.norm(N, axis=1)[:, None] + 1e-12

    # ---- final vertices with uvs
    hidden = dilate(regions["foot_l"] | regions["foot_r"], 2)
    lo, hi = P.min(0), P.max(0)
    centre = np.array([(lo[0] + hi[0]) / 2, (lo[1] + hi[1]) / 2, 0.0])
    s = HEIGHT / (hi[1] - lo[1])
    mesh = Mesh()
    made = {}

    def vert(i, cls):
        key = (i, cls)
        if key not in made:
            if cls == "front":
                x, y = uv_of[i]
                uv = (x * k / TEX, y * k / TEX)
            else:
                sx, sy = SWATCH[cls]
                uv = (sx / TEX, sy / TEX)
            q = (P[i] - centre) * s
            # The banner camera looks at the model from CAM_DIST in front of it: shrink
            # everything that stands out towards it by just as much as the perspective
            # enlarges it, so that seen from the front Tux covers exactly the logo.
            q[:2] *= (CAM_DIST - q[2]) / CAM_DIST
            made[key] = mesh.vertex(q, N[i], uv)
        return made[key]
    for t, (name, side) in zip(tris, tri_class):
        cls = "front"
        if side == "back":
            cls = "foot" if name.startswith("foot") else "black"
        elif name == "body" and any(hidden[min(int(V[i][1]), h - 1), min(int(V[i][0]), w - 1)] for i in t):
            cls = "black"
        mesh.tri(*(vert(i, cls) for i in t))

    g = Gltf()
    g.doc["asset"]["copyright"] = ("Tux by Larry Ewing (made with The GIMP), redrawn as SVG by Garrett LeSage, "
                                   "cleaned up by IFo Hancroft (CC0); inflated to 3D for linux3ds-enhanced")
    buf = io.BytesIO()
    texim.save(buf, "PNG")
    mat = g.material("Tux", texture=g.texture(buf.getvalue(), "tux_texture"))
    g.node("Tux", g.mesh("Tux", mesh, mat))
    open(out, "wb").write(g.glb())
    pos = np.array(mesh.pos)
    print("%s: %d vertices, %d triangles, %.1f x %.1f x %.1f units, turning radius %.1f"
          % (out, len(mesh.pos), mesh.triangles, *(pos.max(0) - pos.min(0)),
             np.sqrt(pos[:, 0] ** 2 + pos[:, 2] ** 2).max()))
    if preview_dir:
        os.makedirs(preview_dir, exist_ok=True)
        seg = np.zeros((h, w, 3), np.uint8) + 40
        pal = [(60, 60, 60), (240, 240, 240), (20, 20, 20), (200, 220, 255), (200, 220, 255), (0, 0, 120), (0, 0, 120),
               (255, 160, 0), (255, 210, 0), (255, 230, 60), (90, 0, 0)]
        for name, col in zip(ORDER, pal):
            seg[regions[name]] = col
        im = Image.fromarray(seg)
        dr = ImageDraw.Draw(im)
        for t in tris:
            pts = [tuple(verts[i][:2]) for i in t]
            dr.polygon(pts, outline=(255, 0, 0))
        im.save(os.path.join(preview_dir, "regions.png"))
        texim.save(os.path.join(preview_dir, "texture.png"))


if __name__ == "__main__":
    if len(sys.argv) not in (3, 4):
        sys.exit(__doc__)
    build(*sys.argv[1:])
