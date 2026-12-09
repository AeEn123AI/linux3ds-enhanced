"""Minimal .glb reader: the first primitive of a named mesh and embedded images."""
import json
import struct


class Glb:
    def __init__(self, path):
        data = open(path, "rb").read()
        magic, version, total = struct.unpack_from("<4sII", data, 0)
        assert magic == b"glTF" and version == 2, "not a glTF 2 binary"
        jlen, jtype = struct.unpack_from("<I4s", data, 12)
        self.doc = json.loads(data[20:20 + jlen])
        blen, btype = struct.unpack_from("<I4s", data, 20 + jlen)
        assert btype == b"BIN\0"
        self.bin = data[28 + jlen:28 + jlen + blen]

    def view(self, i):
        v = self.doc["bufferViews"][i]
        return self.bin[v.get("byteOffset", 0):v.get("byteOffset", 0) + v["byteLength"]]

    def accessor(self, i):
        a = self.doc["accessors"][i]
        width = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}[a["type"]]
        code = {5126: "f", 5123: "H", 5125: "I", 5121: "B"}[a["componentType"]]
        size = struct.calcsize(code)
        stride = self.doc["bufferViews"][a["bufferView"]].get("byteStride") or size * width
        raw = self.view(a["bufferView"])
        out = []
        for k in range(a["count"]):
            row = struct.unpack_from("<%d%s" % (width, code), raw, a.get("byteOffset", 0) + k * stride)
            out.append(row if width > 1 else row[0])
        return out

    def primitive(self, mesh_name):
        mesh = next(m for m in self.doc["meshes"] if m["name"] == mesh_name)
        p = mesh["primitives"][0]
        at = p["attributes"]
        return (self.accessor(at["POSITION"]), self.accessor(at["NORMAL"]),
                self.accessor(at["TEXCOORD_0"]), self.accessor(p["indices"]))

    def image(self, index=0):
        return self.view(self.doc["images"][index]["bufferView"])
