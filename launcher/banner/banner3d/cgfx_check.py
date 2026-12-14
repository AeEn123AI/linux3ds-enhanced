#!/usr/bin/env python3
"""Independent reader and validator for HOME Menu banner CGFX / CBMD (.bnr) files.

Standard library only, so it also runs in CI. It parses the bytes itself (it
does not use pycgfx's object model) and checks, for a banner the HOME Menu
loads:

  * container: CGFX header / DATA / IMAG sizes and magic; for a .bnr, the CBMD
    header, LZ11 decompression of every CGFX, the CWAV header (2 channels,
    at most 3 s) and its 0x10 alignment;
  * every relative pointer lands inside the file, objects are 4-byte aligned,
    IMAG blobs (vertex, index data) are 16-byte aligned, textures 0x80, strings are
    NUL-terminated, no two parsed objects overlap;
  * every DICT resolves every one of its names by the console's Patricia
    walk;
  * the model is called COMMON and has a skeleton; every mesh names an
    existing bone (mesh_node_name); shape / material indices are in range;
    no skinning (mode 0, no bone index / weight streams); vertex streams
    agree in vertex count, indices stay below it; floats are finite;
  * the bone tree's parent / child / sibling links agree with parent ids;
  * skeletal animations target an existing animation group, loop, animate
    only existing bones with Transform members, have sorted keys inside
    their segments, and every animated bone carries a mesh;
  * textures: power of two, at most 256, data length matches the format;
  * size at most 0x80000 decompressed.

Usage:
  cgfx_check.py FILE.cgfx|FILE.bnr [--ref KNOWN_GOOD.cgfx ...] [--json OUT] [--quiet]
Exit status 1 if any error was found.
"""
import json
import math
import struct
import sys

LIMIT = 0x80000
TEX_BPP = {0: 32, 1: 24, 2: 16, 3: 16, 4: 16, 5: 16, 6: 16, 7: 8, 8: 8, 9: 8, 10: 4, 11: 4, 12: 4, 13: 8}
TEX_NAMES = {0: "RGBA8", 1: "RGB8", 2: "RGBA5551", 3: "RGB565", 4: "RGBA4", 5: "LA8", 6: "HILO8", 7: "L8",
             8: "A8", 9: "LA4", 10: "L4", 11: "A4", 12: "ETC1", 13: "ETC1A4"}
GL_SIZES = {0x1400: 1, 0x1401: 1, 0x1402: 2, 0x1403: 2, 0x1406: 4}
DATA_DICTS = ["models", "textures", "luts", "materials", "shaders", "cameras", "lights", "fogs",
              "scenes", "skeletal_animations", "material_animations", "visibility_animations",
              "camera_animations", "light_animations", "emitters"]


class Fail(Exception):
    pass


def lz11_decompress(src, off=0):
    if src[off] != 0x11:
        raise Fail("LZ11: bad type byte %#x at %#x" % (src[off], off))
    size = src[off + 1] | src[off + 2] << 8 | src[off + 3] << 16
    p = off + 4
    out = bytearray()
    while len(out) < size:
        flags = src[p]
        p += 1
        for bit in range(7, -1, -1):
            if len(out) >= size:
                break
            if not flags >> bit & 1:
                out.append(src[p])
                p += 1
                continue
            b0 = src[p]
            ind = b0 >> 4
            if ind == 0:
                count = ((b0 & 0xF) << 4 | src[p + 1] >> 4) + 0x11
                disp = ((src[p + 1] & 0xF) << 8 | src[p + 2]) + 1
                p += 3
            elif ind == 1:
                count = ((b0 & 0xF) << 12 | src[p + 1] << 4 | src[p + 2] >> 4) + 0x111
                disp = ((src[p + 2] & 0xF) << 8 | src[p + 3]) + 1
                p += 4
            else:
                count = ind + 1
                disp = ((b0 & 0xF) << 8 | src[p + 1]) + 1
                p += 2
            if disp > len(out):
                raise Fail("LZ11: back-reference before start at %#x" % p)
            for _ in range(count):
                out.append(out[-disp])
    if len(out) != size:
        raise Fail("LZ11: produced %d bytes, header says %d" % (len(out), size))
    return bytes(out), p - off


class Reader:
    def __init__(self, data):
        self.d = data
        self.errors = []
        self.warnings = []
        self.regions = []  # (start, end, label)
        self.blobs = []    # (start, end, label)
        self.strings = set()

    def err(self, msg):
        self.errors.append(msg)

    def u32(self, a):
        if a < 0 or a + 4 > len(self.d):
            raise Fail("read u32 outside file at %#x" % a)
        return struct.unpack_from("<I", self.d, a)[0]

    def s32(self, a):
        return struct.unpack_from("<i", self.d, a)[0] if 0 <= a <= len(self.d) - 4 else self._oob(a)

    def _oob(self, a):
        raise Fail("read outside file at %#x" % a)

    def u16(self, a):
        return struct.unpack_from("<H", self.d, a)[0]

    def u8(self, a):
        return self.d[a]

    def f32(self, a, label="float"):
        v = struct.unpack_from("<f", self.d, a)[0]
        if not math.isfinite(v):
            self.err("%s at %#x is not finite" % (label, a))
        return v

    def floats(self, a, n, label="float"):
        return [self.f32(a + 4 * i, label) for i in range(n)]

    def ptr(self, a, label="pointer"):
        """Self-relative pointer at a; None if null."""
        v = self.s32(a)
        if v == 0:
            return None
        t = a + v
        if not 0 <= t < len(self.d):
            raise Fail("%s at %#x points outside the file (%#x)" % (label, a, t))
        return t

    def obj(self, start, size, label, align=4):
        if start % align:
            self.err("%s at %#x is not %d-byte aligned" % (label, start, align))
        if start + size > len(self.d):
            raise Fail("%s at %#x runs past the end of the file" % (label, start))
        self.regions.append((start, start + size, label))

    def string(self, a, label="name"):
        t = self.ptr(a, label)
        if t is None:
            return None
        end = self.d.find(b"\0", t)
        if end < 0:
            raise Fail("%s string at %#x is not NUL-terminated" % (label, t))
        self.strings.add((t, end + 1))
        try:
            return self.d[t:end].decode("utf-8")
        except UnicodeDecodeError:
            self.err("%s string at %#x is not UTF-8" % (label, t))
            return self.d[t:end].decode("latin-1")

    def blob(self, a, label, align=16):
        """(length, pointer) pair at a, into IMAG."""
        n = self.u32(a)
        t = self.ptr(a + 4, label)
        if t is None:
            if n:
                self.err("%s: length %d but null pointer" % (label, n))
            return b"", None
        if t % align:
            self.err("%s data at %#x is not %d-byte aligned" % (label, t, align))
        if t + n > len(self.d):
            raise Fail("%s data at %#x (+%d) runs past the end" % (label, t, n))
        self.blobs.append((t, t + n, label))
        return self.d[t:t + n], t

    # ---- generic containers
    def dict(self, count_at, label):
        """DictInfo (count, ptr) at count_at -> ordered list of (name, data address)."""
        count = self.u32(count_at)
        t = self.ptr(count_at + 4, label + " DICT")
        if t is None:
            if count:
                self.err("%s: count %d but no DICT" % (label, count))
            return []
        if self.d[t:t + 4] != b"DICT":
            raise Fail("%s: no DICT magic at %#x" % (label, t))
        size, n = self.u32(t + 4), self.u32(t + 8)
        if n != count:
            self.err("%s: DictInfo count %d but DICT holds %d" % (label, count, n))
        if size != 0x1C + 0x10 * n:
            self.err("%s: DICT size %#x, expected %#x" % (label, size, 0x1C + 0x10 * n))
        self.obj(t, 0x1C + 0x10 * n, label + " DICT")
        nodes = []
        for i in range(n + 1):
            a = t + 0xC + 0x10 * i
            refbit = self.s32(a)
            left, right = self.u16(a + 4), self.u16(a + 6)
            name = self.string(a + 8, label + " key") if i else None
            data = self.ptr(a + 12, label + " value") if i else None
            if i == 0 and (refbit != -1 or self.s32(a + 8) or self.s32(a + 12)):
                self.err("%s: DICT root node is not (-1, -, -, 0, 0)" % label)
            if left > n or right > n:
                self.err("%s: DICT node %d links outside the table" % (label, i))
            nodes.append((refbit, left, right, name, data))
        self._check_patricia(nodes, label)
        names = [nd[3] for nd in nodes[1:]]
        if len(set(names)) != len(names):
            self.err("%s: duplicate names %s" % (label, names))
        return [(nd[3], nd[4]) for nd in nodes[1:]]

    def _check_patricia(self, nodes, label):
        def bit(name, index):
            b = name.encode()
            return index // 8 < len(b) and (b[index // 8] >> (index & 7)) & 1

        for i in range(1, len(nodes)):
            name = nodes[i][3] or ""
            prev = math.inf
            cur, nxt = 0, nodes[0][1]
            steps = 0
            while True:
                rb = math.inf if nxt == 0 else nodes[nxt][0]
                if not rb < prev:
                    break
                prev, cur = rb, nxt
                nxt = nodes[cur][2] if bit(name, nodes[cur][0]) else nodes[cur][1]
                steps += 1
                if steps > len(nodes) + 1:
                    break
            if nxt != i:
                self.err("%s: Patricia lookup of %r finds entry %d, not %d" % (label, name, nxt, i))

    def plist(self, count_at, label):
        """List of pointers (count, ptr to array of self-relative pointers)."""
        n = self.u32(count_at)
        t = self.ptr(count_at + 4, label + " list")
        if t is None:
            if n:
                self.err("%s: count %d but null list" % (label, n))
            return []
        self.obj(t, 4 * n, label + " list")
        out = []
        for i in range(n):
            p = self.ptr(t + 4 * i, label + "[%d]" % i)
            if p is None:
                self.err("%s[%d] is null" % (label, i))
            out.append(p)
        return out

    def ilist(self, count_at, label):
        n = self.u32(count_at)
        t = self.ptr(count_at + 4, label + " list")
        if t is None:
            return []
        self.obj(t, 4 * n, label + " list")
        return [self.u32(t + 4 * i) for i in range(n)]


# ------------------------------------------------------------------ parsers

def parse_bone(r, a):
    r.obj(a, 0xE0, "bone")
    b = {
        "addr": a, "name": r.string(a, "bone name"), "flags": r.u32(a + 4),
        "joint_id": r.s32(a + 8), "parent_id": r.s32(a + 0xC),
        "parent": r.ptr(a + 0x10), "child": r.ptr(a + 0x14), "prev": r.ptr(a + 0x18), "next": r.ptr(a + 0x1C),
        "scale": r.floats(a + 0x20, 3, "bone scale"), "rotation": r.floats(a + 0x2C, 3, "bone rotation"),
        "translation": r.floats(a + 0x38, 3, "bone translation"),
        "billboard": r.u32(a + 0xD4),
    }
    r.floats(a + 0x44, 36, "bone matrices")
    return b


def parse_curve(r, a, label):
    r.obj(a, 0x14, label + " curve")
    c = {"start": r.f32(a), "end": r.f32(a + 4), "pre": r.u8(a + 8), "post": r.u8(a + 9),
         "flags": r.u32(a + 0xC), "segments": []}
    nseg = r.u32(a + 0x10)
    r.obj(a + 0x14, 4 * nseg, label + " curve segments")
    for i in range(nseg):
        s = r.ptr(a + 0x14 + 4 * i, label + " segment")
        start, end, flags = r.f32(s), r.f32(s + 4), r.u32(s + 8)
        seg = {"start": start, "end": end, "single": bool(flags & 1),
               "interp": flags >> 2 & 7, "quant": flags >> 5 & 7, "keys": []}
        if seg["single"]:
            r.obj(s, 16, label + " segment")
            seg["keys"] = [(start, r.f32(s + 12))]
        else:
            n, speed = r.u32(s + 12), r.f32(s + 16)
            if seg["quant"] not in (0, 3, 6):
                r.err("%s: quantised key format %d not supported by this checker" % (label, seg["quant"]))
                continue
            ksz = {0: 16, 3: 12, 6: 8}[seg["quant"]]
            r.obj(s, 20 + n * ksz, label + " segment")
            for k in range(n):
                ka = s + 20 + k * ksz
                key = tuple(r.floats(ka, ksz // 4, label + " key"))
                seg["keys"].append(key)
            frames = [k[0] for k in seg["keys"]]
            if frames != sorted(frames):
                r.err("%s: keys out of order" % label)
            if frames and (frames[0] < start - 1e-3 or frames[-1] > end + 1e-3):
                r.err("%s: keys %.2f..%.2f outside segment %.2f..%.2f" % (label, frames[0], frames[-1], start, end))
            if end > start and abs(speed - 1 / (end - start)) > 1e-6:
                r.warnings.append("%s: segment speed %g, expected %g" % (label, speed, 1 / (end - start)))
            if end <= start:
                r.err("%s: empty segment %.2f..%.2f" % (label, start, end))
        c["segments"].append(seg)
    return c


TRANSFORM_SLOTS = ["scale_x", "scale_y", "scale_z", "rot_x", "rot_y", "rot_z", None, "pos_x", "pos_y", "pos_z"]


def parse_canm(r, a, label):
    if r.d[a:a + 4] != b"CANM":
        raise Fail("%s: no CANM magic at %#x" % (label, a))
    r.obj(a, 0x28, label)
    anim = {"addr": a, "revision": r.u32(a + 4), "name": r.string(a + 8), "target_group": r.string(a + 0xC),
            "looping": r.u32(a + 0x10), "frames": r.f32(a + 0x14), "members": {}}
    for name, m in r.dict(a + 0x18, label + " members"):
        flags, ptype = r.u32(m), r.u32(m + 0x10)
        path = r.string(m + 4)
        member = {"flags": flags, "type": ptype, "path": path, "channels": {}}
        if path != name:
            r.err("%s: member key %r but bone path %r" % (label, name, path))
        if ptype == 5:  # Transform
            r.obj(m, 0x14 + 4 * 10, label + " member")
            if not flags & 0x400000:
                r.warnings.append("%s %s: unused rotation-W slot is not marked inexistent (bit 22; pycgfx's default, "
                                  "retail-style files set it)" % (label, name))
            for i, slot in enumerate(TRANSFORM_SLOTS):
                if slot is None:
                    continue
                at = m + 0x14 + 4 * i
                const_bit = 0x40 << i if i < 6 else 0x2000 << (i - 7)
                ignore_bit = 0x10000 << i if i < 6 else 0x800000 << (i - 7)
                if flags & ignore_bit:
                    continue
                if flags & const_bit:
                    member["channels"][slot] = r.f32(at)
                else:
                    p = r.ptr(at, label + " " + slot)
                    if p is None:
                        r.err("%s %s %s: null curve without Ignore flag" % (label, name, slot))
                    else:
                        member["channels"][slot] = parse_curve(r, p, "%s %s.%s" % (label, name, slot))
        else:
            r.err("%s: member %s has primitive type %d (only rigid Transform 5 is allowed)" % (label, name, ptype))
        anim["members"][name] = member
    r.dict(a + 0x20, label + " user data")
    return anim


def parse_texture(r, a, label):
    typ = r.u32(a)
    if r.d[a + 4:a + 8] != b"TXOB":
        raise Fail("%s: no TXOB magic" % label)
    t = {"addr": a, "type": typ, "revision": r.u32(a + 8), "name": r.string(a + 0xC)}
    r.dict(a + 0x10, label + " user data")
    if typ == 0x20000011:
        r.obj(a, 0x3C, label)
        t.update(height=r.u32(a + 0x18), width=r.u32(a + 0x1C), mipmaps=r.u32(a + 0x28), format=r.u32(a + 0x34))
        img = r.ptr(a + 0x38, label + " image")
        r.obj(img, 0x20, label + " image")
        ih, iw = r.u32(img), r.u32(img + 4)
        data, at = r.blob(img + 8, label + " pixels", align=16)
        if at % 0x80:
            # the GPU reads it in place; on consoles 0x20, 0x30 and 0x70 froze / crashed the
            # HOME Menu, 0x00 works (so did one banner at 0x40). Emulators accept anything.
            r.err("%s: pixels at %#x are not 0x80-aligned (%#x over): crashes the HOME Menu" % (label, at, at % 0x80))
        t["data"], t["data_at"] = data, at
        w, h, f = t["width"], t["height"], t["format"]
        if (ih, iw) != (h, w):
            r.err("%s: image %dx%d but texture %dx%d" % (label, iw, ih, w, h))
        if f not in TEX_BPP:
            r.err("%s: unknown format %d" % (label, f))
        else:
            want = sum(max(8, w >> i) * max(8, h >> i) for i in range(max(1, t["mipmaps"]))) * TEX_BPP[f] // 8
            if len(data) < want or len(data) > want + 15:
                r.err("%s: %d bytes of pixels, %s %dx%d x%d mip needs %d" % (label, len(data), TEX_NAMES[f], w, h, t["mipmaps"], want))
        if w > 256 or h > 256 or w < 8 or h < 8 or w & (w - 1) or h & (h - 1):
            r.err("%s: %dx%d is not a power of two in 8..256" % (label, w, h))
    elif typ == 0x20000004:
        r.obj(a, 0x20, label)
        t["linked"] = r.string(a + 0x18)
        t["target"] = r.ptr(a + 0x1C)
    else:
        r.err("%s: texture type %#x not handled" % (label, typ))
    return t


def parse_material(r, a, label):
    if r.d[a + 4:a + 8] != b"MTOB":
        raise Fail("%s: no MTOB magic" % label)
    r.obj(a, 0x2C0, label)
    m = {"addr": a, "type": r.u32(a), "revision": r.u32(a + 8), "name": r.string(a + 0xC),
         "flags": r.u32(a + 0x18), "translucency": r.u32(a + 0x20),
         "emission": r.floats(a + 0x24, 4, "colour"), "ambient": r.floats(a + 0x34, 4, "colour"),
         "diffuse": r.floats(a + 0x44, 4, "colour"), "specular0": r.floats(a + 0x54, 4, "colour"),
         "constant0": r.floats(a + 0x74, 4, "colour"),
         "cull": r.u32(a + 0x108), "depth_flags": r.u32(a + 0x118), "blend_mode": r.u32(a + 0x12C),
         "used_texcoords": r.u32(a + 0x168), "textures": []}
    r.dict(a + 0x10, label + " user data")
    for i in range(4):
        ti = r.ptr(a + 0x274 + 4 * i, label + " texture mapper")
        if ti is None:
            continue
        r.obj(ti, 0x40, label + " TexInfo")
        txob = r.ptr(ti + 8, label + " TexInfo texture")
        ref = parse_texture(r, txob, label + " texture ref")
        m["textures"].append({"slot": i, "ref": ref, "param_cmd": r.u32(ti + 0x20)})
    m["shader"] = r.ptr(a + 0x284)
    fs = r.ptr(a + 0x288, label + " fragment shader")
    m["fragment_shader"] = fs
    # alpha test: PICA register 0x104 command inside the fragment shader block (search its commands)
    return m


def parse_shape(r, a, label, nverts_out):
    if r.d[a + 4:a + 8] != b"SOBJ" or r.u32(a) != 0x10000001:
        raise Fail("%s: not a SOBJ shape" % label)
    r.obj(a, 0x44, label)
    s = {"addr": a, "name": r.string(a + 0xC), "flags": r.u32(a + 0x18), "attributes": {}, "psets": []}
    r.dict(a + 0x10, label + " user data")
    obb = r.ptr(a + 0x1C, label + " OBB")
    if obb is not None:
        r.obj(obb, 0x40, label + " OBB")
        r.floats(obb + 4, 15, label + " OBB")
    s["position_offset"] = r.floats(a + 0x20, 3, label + " position offset")
    counts = set()
    for va in r.plist(a + 0x38, label + " vertex attributes"):
        typ, usage, flags = r.u32(va), r.u32(va + 4), r.u32(va + 8)
        if typ == 0x40000001:
            r.obj(va, 0x34, label + " vertex stream")
            data, _ = r.blob(va + 0x14, label + " vertex data", align=4)
            fmt, comps, scale = r.u32(va + 0x24), r.u32(va + 0x28), r.f32(va + 0x2C)
            if fmt not in GL_SIZES:
                r.err("%s: vertex format %#x" % (label, fmt))
                continue
            stride = GL_SIZES[fmt] * comps
            if len(data) % stride:
                r.err("%s: usage %d stream of %d bytes is not a multiple of %d" % (label, usage, len(data), stride))
            n = len(data) // stride
            counts.add(n)
            code = {0x1400: "b", 0x1401: "B", 0x1402: "h", 0x1403: "H", 0x1406: "f"}[fmt]
            vals = struct.unpack("<%d%s" % (n * comps, code), data[:n * stride])
            if code == "f" and not all(math.isfinite(v) for v in vals):
                r.err("%s: non-finite vertex data (usage %d)" % (label, usage))
            s["attributes"][usage] = {"format": fmt, "comps": comps, "scale": scale,
                                      "values": [tuple(v * scale for v in vals[i * comps:(i + 1) * comps]) for i in range(n)]}
        elif typ == 0x80000000:
            r.obj(va, 0x20, label + " vertex param")
            vals = [r.f32(p) for p in [r.ptr(va + 0x1C) + 4 * i for i in range(r.u32(va + 0x18))]] if r.u32(va + 0x18) else []
            s["attributes"][usage] = {"param": vals, "comps": r.u32(va + 0x10)}
        elif typ == 0x40000002:
            r.obj(va, 0x30, label + " interleaved stream")
            data, _ = r.blob(va + 0x14, label + " interleaved data", align=4)
            stride = r.u32(va + 0x24)
            if not stride or len(data) % stride:
                r.err("%s: interleaved data of %d bytes, stride %d" % (label, len(data), stride))
                continue
            n = len(data) // stride
            counts.add(n)
            for sub in r.plist(va + 0x28, label + " interleaved members"):
                r.obj(sub, 0x34, label + " interleaved member")
                su, fmt, comps, scale, off = r.u32(sub + 4), r.u32(sub + 0x24), r.u32(sub + 0x28), r.f32(sub + 0x2C), r.u32(sub + 0x30)
                if fmt not in GL_SIZES or off + GL_SIZES[fmt] * comps > stride:
                    r.err("%s: interleaved member usage %d format %#x at %d" % (label, su, fmt, off))
                    continue
                code = {0x1400: "b", 0x1401: "B", 0x1402: "h", 0x1403: "H", 0x1406: "f"}[fmt]
                vals = [struct.unpack_from("<%d%s" % (comps, code), data, i * stride + off) for i in range(n)]
                s["attributes"][su] = {"format": fmt, "comps": comps, "scale": scale,
                                       "values": [tuple(v * scale for v in row) for row in vals]}
                if su in (7, 8):
                    r.err("%s: has a skinning stream (usage %d)" % (label, su))
        else:
            r.err("%s: unknown vertex attribute type %#x" % (label, typ))
        if usage in (7, 8):
            r.err("%s: has a skinning stream (usage %d)" % (label, usage))
    if len(counts) > 1:
        r.err("%s: vertex streams disagree on vertex count %s" % (label, sorted(counts)))
    nverts = counts.pop() if counts else 0
    s["nverts"] = nverts
    for ps in r.plist(a + 0x2C, label + " primitive sets"):
        r.obj(ps, 0x14, label + " primitive set")
        pset = {"bones": r.ilist(ps, label + " related bones"), "skinning": r.u32(ps + 8), "indices": []}
        if pset["skinning"] != 0:
            r.err("%s: skinning mode %d" % (label, pset["skinning"]))
        for pr in r.plist(ps + 0xC, label + " primitives"):
            r.obj(pr, 0x10, label + " primitive")  # retail: 0x10; pycgfx adds two runtime words
            r.ilist(pr + 8, label + " buffer objects")
            for ist in r.plist(pr, label + " index streams"):
                r.obj(ist, 0x2C, label + " index stream")
                dt, mode, vis = r.u32(ist), r.u8(ist + 4), r.u8(ist + 5)
                data, _ = r.blob(ist + 8, label + " index data", align=2)
                if dt not in (0x1401, 0x1403):
                    r.err("%s: index type %#x" % (label, dt))
                    continue
                code = "B" if dt == 0x1401 else "H"
                idx = list(struct.unpack("<%d%s" % (len(data) // struct.calcsize(code), code), data))
                if mode != 0:
                    r.err("%s: primitive mode %d (only triangles are expected)" % (label, mode))
                if len(idx) % 3:
                    r.err("%s: %d indices is not a multiple of 3" % (label, len(idx)))
                if idx and max(idx) >= nverts:
                    r.err("%s: index %d >= vertex count %d" % (label, max(idx), nverts))
                pset["indices"].append(idx)
        s["psets"].append(pset)
    return s


def parse_model(r, a, label):
    typ = r.u32(a)
    if r.d[a + 4:a + 8] != b"CMDL":
        raise Fail("%s: no CMDL magic" % label)
    has_skel = bool(typ & 0x80)
    r.obj(a, 0xE4 if has_skel else 0xE0, label)
    m = {"addr": a, "type": typ, "revision": r.u32(a + 8), "name": r.string(a + 0xC), "flags": r.u32(a + 0x18),
         "visible": r.u8(a + 0xD4), "scale": r.floats(a + 0x30, 3, "model scale"),
         "rotation": r.floats(a + 0x3C, 3, "model rotation"), "translation": r.floats(a + 0x48, 3, "model translation")}
    r.floats(a + 0x54, 24, label + " matrices")
    r.dict(a + 0x10, label + " user data")
    m["anim_groups"] = {}
    for name, g in r.dict(a + 0x28, label + " animation groups"):
        r.obj(g, 0x24, label + " animation group")
        grp = {"type": r.u32(g), "flags": r.u32(g + 4), "name": r.string(g + 8), "member_type": r.u32(g + 0xC),
               "blend_ops": r.ilist(g + 0x18, "blend ops"), "timing": r.u32(g + 0x20), "members": {}}
        for mname, ma in r.dict(g + 0x10, "%s group %s" % (label, name)):
            ft = r.u32(ma + 0x1C)
            r.obj(ma, 0x30 if ft <= 5 else 0x2C, "group member")
            grp["members"][mname] = {"object_type": r.u32(ma), "path": r.string(ma + 4), "member": r.string(ma + 8),
                                     "value_offset": r.u32(ma + 0x10), "value_size": r.u32(ma + 0x14),
                                     "field_type": ft}
        m["anim_groups"][name] = grp
    m["materials"] = {}
    for name, mt in r.dict(a + 0xBC, label + " materials"):
        m["materials"][name] = parse_material(r, mt, "material " + name)
    m["shapes"] = []
    for i, sh in enumerate(r.plist(a + 0xC4, label + " shapes")):
        m["shapes"].append(parse_shape(r, sh, "shape %d" % i, None))
    m["meshes"] = []
    for i, me in enumerate(r.plist(a + 0xB4, label + " meshes")):
        if r.d[me + 4:me + 8] != b"SOBJ" or r.u32(me) != 0x01000000:
            raise Fail("mesh %d: not a SOBJ mesh" % i)
        r.obj(me, 0x74, "mesh %d" % i)
        r.dict(me + 0x10, "mesh user data")
        owner = r.ptr(me + 0x20, "mesh owner")
        m["meshes"].append({"name": r.string(me + 0xC), "shape": r.u32(me + 0x18), "material": r.u32(me + 0x1C),
                            "owner_ok": owner == a, "visible": r.u8(me + 0x24),
                            "node_vis_index": r.u16(me + 0x26), "node_name": r.string(me + 0x70, "mesh node name")})
    m["mesh_nodes"] = r.dict(a + 0xCC, label + " mesh node visibilities")
    m["skeleton"] = None
    if has_skel:
        sk = r.ptr(a + 0xE0, label + " skeleton")
        if sk is not None:
            if r.d[sk + 4:sk + 8] != b"SOBJ" or r.u32(sk) != 0x02000000:
                raise Fail("skeleton: not a SOBJ skeleton")
            r.obj(sk, 0x2C, "skeleton")
            r.dict(sk + 0x10, "skeleton user data")
            bones = r.dict(sk + 0x18, "bones")
            root = r.ptr(sk + 0x20, "root bone")
            m["skeleton"] = {"name": r.string(sk + 0xC), "bones": [parse_bone(r, b) for _, b in bones],
                             "root": root, "scaling_rule": r.u32(sk + 0x24), "flags": r.u32(sk + 0x28)}
            for (key, _), b in zip(bones, m["skeleton"]["bones"]):
                if key != b["name"]:
                    r.err("bone DICT key %r but bone name %r" % (key, b["name"]))
    return m


def parse_light(r, a, label):
    if r.d[a + 4:a + 8] != b"CFLT":
        raise Fail("%s: no CFLT magic" % label)
    r.obj(a, 0x12C, label)
    r.dict(a + 0x10, label + " user data")
    r.dict(a + 0x28, label + " animation groups")
    return {"type": r.u32(a), "revision": r.u32(a + 8), "name": r.string(a + 0xC), "enabled": r.u8(a + 0xB4),
            "light_type": r.u32(a + 0xB8), "ambient": r.floats(a + 0xBC, 4, "light"), "diffuse": r.floats(a + 0xCC, 4, "light"),
            "direction": r.floats(a + 0x10C, 3, "light direction")}


def parse_cgfx(data, label="cgfx"):
    r = Reader(data)
    out = {"size": len(data)}
    try:
        if data[:4] != b"CGFX":
            raise Fail("no CGFX magic")
        bom, hsize = struct.unpack_from("<HH", data, 4)
        version, fsize, nblocks = struct.unpack_from("<III", data, 8)
        out.update(version=version, nblocks=nblocks)
        if bom != 0xFEFF or hsize != 0x14:
            r.err("header: BOM %#x / header size %#x" % (bom, hsize))
        if fsize != len(data):
            r.err("header: file size %d but %d bytes present" % (fsize, len(data)))
        if len(data) > LIMIT:
            r.err("CGFX is %d bytes, the HOME Menu limit is %d" % (len(data), LIMIT))
        r.obj(0, 0x14, "header")
        if data[0x14:0x18] != b"DATA":
            raise Fail("no DATA block at 0x14")
        dsize = r.u32(0x18)
        r.obj(0x14, 8 + 8 * 15, "DATA header")
        imag_at = 0x14 + dsize
        out["imag"] = None
        if nblocks >= 2:
            if data[imag_at:imag_at + 4] != b"IMAG":
                r.err("no IMAG block at DATA end %#x" % imag_at)
            else:
                isize = r.u32(imag_at + 4)
                out["imag"] = (imag_at, isize)
                if imag_at + isize + 8 == len(data):
                    r.warnings.append("IMAG size %#x leaves out its 8-byte header (pycgfx's convention; retail and "
                                      "bannertool banners count it)" % isize)
                elif imag_at + isize != len(data):
                    r.err("IMAG %#x+%#x does not end at the file end %#x" % (imag_at, isize, len(data)))
        elif imag_at != len(data):
            r.err("DATA ends at %#x but file is %#x" % (imag_at, len(data)))
        tables = {}
        for i, key in enumerate(DATA_DICTS):
            tables[key] = r.dict(0x1C + 8 * i, key)
        out["counts"] = {k: len(v) for k, v in tables.items()}
        out["models"] = {n: parse_model(r, a, "model " + n) for n, a in tables["models"]}
        out["textures"] = {n: parse_texture(r, a, "texture " + n) for n, a in tables["textures"]}
        out["lights"] = {n: parse_light(r, a, "light " + n) for n, a in tables["lights"]}
        out["skeletal_animations"] = {n: parse_canm(r, a, "animation " + n) for n, a in tables["skeletal_animations"]}
        for key in ("material_animations", "visibility_animations", "camera_animations", "light_animations"):
            out[key] = {n: parse_canm(r, a, key + " " + n) for n, a in tables[key]}
        for n, a in tables["luts"]:
            r.obj(a, 0x20, "LUTS " + n)
            for tn, ta in r.dict(a + 0x18, "LUT tables"):
                r.obj(ta, 0x14, "LUT " + tn)
        for n, a in tables["scenes"]:
            r.obj(a, 0x30, "CENV " + n)
        for k in ("shaders", "cameras", "fogs", "emitters"):
            if tables[k]:
                r.warnings.append("%d %s present (not checked further)" % (len(tables[k]), k))
        semantic_checks(r, out)
        layout_checks(r, out)
    except Fail as e:
        r.err("FATAL: %s" % e)
    except (struct.error, IndexError, KeyError, TypeError) as e:
        r.err("FATAL: malformed data (%s: %s)" % (type(e).__name__, e))
    out["errors"], out["warnings"] = r.errors, r.warnings
    return out


def layout_checks(r, out):
    regions = sorted(r.regions)
    seen = {}
    for s, e, label in regions:
        if (s, e) in seen:
            continue  # the same object reached twice (shared references)
        seen[(s, e)] = label
    spans = sorted(seen.items())
    for ((s1, e1), l1), ((s2, e2), l2) in zip(spans, spans[1:]):
        if s2 < e1:
            r.err("objects overlap: %s %#x-%#x and %s %#x-%#x" % (l1, s1, e1, l2, s2, e2))
    imag = out.get("imag")
    for s, e, label in r.blobs:
        if imag and not (imag[0] + 8 <= s and e <= imag[0] + imag[1]):
            r.err("%s data %#x-%#x is outside IMAG" % (label, s, e))
    data_end = 0x14 + r.u32(0x18)
    for s, e in r.strings:
        if e > data_end:
            r.err("string at %#x runs past the DATA block" % s)
    for s, e, label in spans and [(k[0], k[1], v) for k, v in spans]:
        if e > data_end:
            r.err("%s at %#x is outside the DATA block" % (label, s))


def semantic_checks(r, out):
    models = out["models"]
    if list(models) != ["COMMON"]:
        r.err("models are %s; the HOME Menu banner model must be the single model COMMON" % list(models))
    for mname, m in models.items():
        sk = m["skeleton"]
        bones = sk["bones"] if sk else []
        names = [b["name"] for b in bones]
        by_addr = {b["addr"]: b for b in bones}
        if sk is None:
            r.warnings.append("model %s has no skeleton" % mname)
        else:
            if sk["root"] not in by_addr:
                r.err("skeleton root does not point at a bone")
            for i, b in enumerate(bones):
                if b["joint_id"] != i:
                    r.err("bone %s joint id %d at index %d" % (b["name"], b["joint_id"], i))
                par = by_addr.get(b["parent"]) if b["parent"] else None
                if (b["parent_id"] == -1) != (b["parent"] is None):
                    r.err("bone %s: parent id %d but parent pointer %s" % (b["name"], b["parent_id"], b["parent"]))
                if par is not None and names.index(par["name"]) != b["parent_id"]:
                    r.err("bone %s: parent pointer and parent id disagree" % b["name"])
                for link in ("child", "prev", "next"):
                    if b[link] is not None and b[link] not in by_addr:
                        r.err("bone %s: %s pointer is not a bone" % (b["name"], link))
                if b["child"] is not None and by_addr[b["child"]]["parent"] != b["addr"]:
                    r.err("bone %s: child's parent is not this bone" % b["name"])
                if b["next"] is not None and by_addr[b["next"]]["prev"] != b["addr"]:
                    r.err("bone %s: next sibling's prev link is wrong" % b["name"])
                if b["billboard"] not in range(7):
                    r.err("bone %s: billboard mode %d" % (b["name"], b["billboard"]))
        mesh_names = [me["name"] for me in m["meshes"]]
        if len(set(mesh_names)) != len(mesh_names):
            r.err("mesh names are not unique: %s" % mesh_names)
        meshes_on = {}
        mat_names = list(m["materials"])
        for i, me in enumerate(m["meshes"]):
            if not me["owner_ok"]:
                r.err("mesh %s: owner pointer is not its model" % me["name"])
            if me["shape"] >= len(m["shapes"]):
                r.err("mesh %s: shape index %d out of range" % (me["name"], me["shape"]))
                continue
            if me["material"] >= len(mat_names):
                r.err("mesh %s: material index %d out of range" % (me["name"], me["material"]))
            if not me["node_name"] and out["skeletal_animations"]:
                r.err("mesh %s: mesh node name is empty (crashed the HOME Menu in hardware tests)" % me["name"])
            elif sk and me["node_name"] and me["node_name"] not in names:
                r.err("mesh %s: mesh node %r is not a bone" % (me["name"], me["node_name"]))
            shape = m["shapes"][me["shape"]]
            for ps in shape["psets"]:
                for bi in ps["bones"]:
                    if bi >= len(bones):
                        r.err("shape %s: related bone %d out of range" % (shape["name"], bi))
                if sk and ps["bones"] and me["node_name"] in names and names[ps["bones"][0]] != me["node_name"]:
                    r.err("mesh %s: node %s but its primitive set is bound to %s" % (me["name"], me["node_name"], names[ps["bones"][0]]))
            meshes_on[me["node_name"]] = meshes_on.get(me["node_name"], 0) + 1
            if 0 not in shape["attributes"]:
                r.err("shape %s has no positions" % shape["name"])
        m["meshes_on_bone"] = meshes_on
        for mat in m["materials"].values():
            for t in mat["textures"]:
                ref = t["ref"]
                if ref.get("linked") not in out["textures"]:
                    r.err("material %s: texture %r is not in the texture DICT" % (mat["name"], ref.get("linked")))
                elif ref.get("target") is not None and ref["target"] != out["textures"][ref["linked"]]["addr"]:
                    r.err("material %s: texture reference pointer does not match its name" % mat["name"])
        groups = m["anim_groups"]
        for an, anim in out["skeletal_animations"].items():
            if anim["target_group"] not in groups:
                r.err("animation %s targets missing group %r" % (an, anim["target_group"]))
                continue
            if not anim["looping"]:
                r.warnings.append("animation %s does not loop" % an)
            if not anim["frames"] > 0:
                r.err("animation %s has %g frames" % (an, anim["frames"]))
            grp = groups[anim["target_group"]]
            for bn, member in anim["members"].items():
                if bn not in names:
                    r.err("animation %s animates missing bone %s" % (an, bn))
                if bn not in grp["members"]:
                    r.err("animation %s member %s is not in group %s" % (an, bn, anim["target_group"]))
                if not meshes_on.get(bn):
                    r.err("animation %s: animated bone %s carries no mesh (hardware tests: null read)" % (an, bn))
                for ch, cv in member["channels"].items():
                    if isinstance(cv, dict):
                        for seg in cv["segments"]:
                            if seg["end"] > anim["frames"] + 1e-3:
                                r.err("%s %s.%s runs to frame %g past the animation's %g" % (an, bn, ch, seg["end"], anim["frames"]))
                            if ch.startswith("scale"):
                                for k in seg["keys"]:
                                    if abs(k[1]) < 0.05:
                                        r.err("%s %s.%s scales to %g (near-zero scale froze the HOME Menu)" % (an, bn, ch, k[1]))


# ------------------------------------------------------------------ CBMD

def parse_bnr(data):
    r = Reader(data)
    out = {"size": len(data), "cgfx": {}, "cwav": None}
    try:
        if data[:4] != b"CBMD":
            raise Fail("no CBMD magic")
        if r.u32(4) != 0:
            r.err("CBMD: field 0x4 is not zero")
        offs = [r.u32(8 + 4 * i) for i in range(14)]
        cwav = r.u32(0x84)
        if any(data[0x40:0x84]):
            r.warnings.append("CBMD: padding 0x40-0x84 is not zero")
        if not offs[0]:
            r.err("CBMD: no common CGFX")
        for i, o in enumerate(offs):
            if not o:
                continue
            if o < 0x88 or o >= len(data):
                r.err("CBMD: CGFX %d offset %#x out of range" % (i, o))
                continue
            dec, used = lz11_decompress(data, o)
            out["cgfx"][i] = {"offset": o, "compressed": used, "data": dec}
            if cwav and o < cwav < o + used:
                r.err("CBMD: CWAV overlaps CGFX %d" % i)
        if cwav:
            if cwav % 0x10:
                r.err("CBMD: CWAV offset %#x is not 0x10-aligned" % cwav)
            out["cwav"] = parse_cwav(r, cwav)
        else:
            r.err("CBMD: no CWAV (banner sound)")
    except Fail as e:
        r.err("FATAL: %s" % e)
    out["errors"], out["warnings"] = r.errors, r.warnings
    return out


def parse_cwav(r, a):
    d = r.d
    if d[a:a + 4] != b"CWAV":
        raise Fail("no CWAV magic at %#x" % a)
    bom, hsize, version, size, nblocks = struct.unpack_from("<HHIIH", d, a + 4)
    if a + size != len(d):
        r.err("CWAV: size %d does not reach the end of the file (%d left)" % (size, len(d) - a))
    info = None
    for i in range(nblocks):
        typ, off, bsize = struct.unpack_from("<HxxII", d, a + 0x14 + 0xC * i)
        if typ == 0x7000:
            info = a + off
    if info is None or d[info:info + 4] != b"INFO":
        raise Fail("CWAV: no INFO block")
    enc, loop = d[info + 8], d[info + 9]
    rate, loop_start, loop_end = struct.unpack_from("<III", d, info + 0xC)
    channels = r.u32(info + 0x1C)
    secs = loop_end / rate if rate else 0
    out = {"encoding": enc, "loop": loop, "rate": rate, "samples": loop_end, "channels": channels, "seconds": secs}
    if channels != 2:
        r.err("CWAV: %d channels; banner sound must be stereo" % channels)
    if secs > 3.0:
        r.err("CWAV: %.2f s; banner sound must be 3 s or less" % secs)
    return out


# ------------------------------------------------------------------ summary / compare

def signature(c):
    """Structural fingerprint used to compare against known-good banners."""
    sig = {"version": hex(c.get("version", 0)), "nblocks": c.get("nblocks")}
    for mname, m in c.get("models", {}).items():
        sig["model"] = {"type": hex(m["type"]), "revision": hex(m["revision"]), "flags": m["flags"],
                        "skeleton": bool(m["skeleton"]),
                        "groups": {g: {"type": hex(v["type"]), "flags": v["flags"], "member_type": v["member_type"],
                                       "blend_ops": v["blend_ops"], "timing": v["timing"]}
                                   for g, v in m["anim_groups"].items()},
                        "material_revisions": sorted({hex(x["revision"]) for x in m["materials"].values()}),
                        "skinning": sorted({ps["skinning"] for s in m["shapes"] for ps in s["psets"]}),
                        "vertex_usages": sorted({u for s in m["shapes"] for u in s["attributes"]}),
                        "billboards": sorted({b["billboard"] for b in (m["skeleton"] or {}).get("bones", [])})}
    sig["texture_formats"] = sorted({TEX_NAMES.get(t.get("format"), "?") for t in c.get("textures", {}).values()})
    sig["anim"] = {n: {"revision": hex(a["revision"]), "target": a["target_group"], "looping": a["looping"],
                       "member_types": sorted({mm["type"] for mm in a["members"].values()}),
                       "quant": sorted({s["quant"] for mm in a["members"].values() for ch in mm["channels"].values()
                                        if isinstance(ch, dict) for s in ch["segments"]})}
                   for n, a in c.get("skeletal_animations", {}).items()}
    sig["lights"] = {n: {"type": hex(l["type"]), "revision": hex(l["revision"]), "light_type": l["light_type"]}
                     for n, l in c.get("lights", {}).items()}
    sig["counts"] = c.get("counts")
    return sig


def summary(c):
    lines = []
    for mname, m in c.get("models", {}).items():
        tris = sum(len(i) // 3 for s in m["shapes"] for ps in s["psets"] for i in ps["indices"])
        verts = sum(s["nverts"] for s in m["shapes"])
        lines.append("model %s: %d meshes, %d shapes, %d vertices, %d triangles, materials %s"
                     % (mname, len(m["meshes"]), len(m["shapes"]), verts, tris, list(m["materials"])))
        if m["skeleton"]:
            lines.append("  bones: " + ", ".join("%s%s" % (b["name"], "(billboard %d)" % b["billboard"] if b["billboard"] else "")
                                                 for b in m["skeleton"]["bones"]))
        for me in m["meshes"]:
            s = m["shapes"][me["shape"]] if me["shape"] < len(m["shapes"]) else None
            lines.append("  mesh %-26s node %-14s material %d, %d verts, %d tris"
                         % (me["name"], me["node_name"], me["material"], s["nverts"] if s else -1,
                            sum(len(i) // 3 for ps in s["psets"] for i in ps["indices"]) if s else -1))
        for name, mt in m["materials"].items():
            lines.append("  material %s: ambient %.2f diffuse %s, blend mode %d, textures %s"
                         % (name, mt["ambient"][0], [round(v, 2) for v in mt["diffuse"]], mt["blend_mode"],
                            [t["ref"].get("linked") for t in mt["textures"]]))
    for n, t in c.get("textures", {}).items():
        lines.append("texture %s: %dx%d %s, %d bytes at %#x" % (n, t.get("width", 0), t.get("height", 0),
                                                                TEX_NAMES.get(t.get("format"), "?"), len(t.get("data", b"")), t.get("data_at") or 0))
    for n, a in c.get("skeletal_animations", {}).items():
        lines.append("animation %s: %g frames (%.2f s at 60 fps), looping %d, target %s, members %s"
                     % (n, a["frames"], a["frames"] / 60, a["looping"], a["target_group"],
                        {k: sorted(v["channels"]) for k, v in a["members"].items()}))
    for n, l in c.get("lights", {}).items():
        lines.append("light %s: type %d, direction %s" % (n, l["light_type"], [round(v, 3) for v in l["direction"]]))
    return lines


def diff_sig(a, b, path=""):
    out = []
    if isinstance(a, dict) and isinstance(b, dict):
        for k in sorted(set(a) | set(b), key=str):
            if k not in a or k not in b:
                out.append("%s/%s only in %s" % (path, k, "ours" if k in a else "reference"))
            else:
                out += diff_sig(a[k], b[k], "%s/%s" % (path, k))
    elif a != b:
        out.append("%s: ours %s, reference %s" % (path, a, b))
    return out


def load(path):
    data = open(path, "rb").read()
    if data[:4] == b"CBMD":
        b = parse_bnr(data)
        cg = parse_cgfx(b["cgfx"][0]["data"]) if 0 in b["cgfx"] else {"errors": [], "warnings": []}
        return b, cg
    return None, parse_cgfx(data)


def main(argv):
    args = argv[1:]
    refs, jout, quiet = [], None, False
    while "--ref" in args:
        i = args.index("--ref")
        refs.append(args[i + 1])
        del args[i:i + 2]
    if "--json" in args:
        i = args.index("--json")
        jout = args[i + 1]
        del args[i:i + 2]
    if "--quiet" in args:
        args.remove("--quiet")
        quiet = True
    if len(args) != 1:
        sys.exit(__doc__)
    bnr, cg = load(args[0])
    errors, warnings = list(cg["errors"]), list(cg["warnings"])
    print("== %s" % args[0])
    if bnr is not None:
        errors = bnr["errors"] + errors
        warnings = bnr["warnings"] + warnings
        for i, c in bnr["cgfx"].items():
            print("CBMD CGFX slot %d at %#x: %d bytes LZ11 -> %d bytes" % (i, c["offset"], c["compressed"], len(c["data"])))
        if bnr["cwav"]:
            w = bnr["cwav"]
            print("CWAV: %d ch, %d Hz, %.2f s, encoding %d" % (w["channels"], w["rate"], w["seconds"], w["encoding"]))
    print("CGFX: %d bytes (limit %d), %s" % (cg["size"], LIMIT, cg.get("counts")))
    if not quiet:
        for line in summary(cg):
            print("  " + line)
    sig = signature(cg)
    for ref in refs:
        _, rc = load(ref)
        d = diff_sig(sig, signature(rc))
        print("-- structure vs %s: %s" % (ref, "identical" if not d else "%d differences" % len(d)))
        for line in d:
            print("   " + line)
        if rc["errors"]:
            print("   (reference itself has %d errors: %s)" % (len(rc["errors"]), rc["errors"][:3]))
    for w in warnings:
        print("WARNING: " + w)
    for e in errors:
        print("ERROR: " + e)
    print("RESULT: %s (%d errors, %d warnings)" % ("FAIL" if errors else "PASS", len(errors), len(warnings)))
    if jout:
        json.dump({"signature": sig, "errors": errors, "warnings": warnings, "summary": summary(cg)}, open(jout, "w"), indent=1)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
