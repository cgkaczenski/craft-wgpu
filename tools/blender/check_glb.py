"""Check a .glb the way the game's block-model loader will read it (roadmap M0).

src/gameLayer/rendering/model.cpp loads a model through Assimp with
JoinIdenticalVertices, then pairs each two triangles that share an edge
and whose normals agree (dot > 0.9999) back into a quad; a triangle left
unpaired is dropped. This reads the glTF itself (no Blender, no Assimp),
joins vertices that match in position and both UV sets, pairs triangles by
the same rule, and reports:
- triangles, quads the loader would keep, triangles it would drop;
- the size in blocks after the loader's own shift (y - 0.5);
- the UV sets present and their ranges.

Usage (plain Python 3, from the repository root):
  python3 tools/blender/check_glb.py resources/assets/models/grassLowPolyClump.glb [more.glb]
Exits 1 if a triangle would be dropped or a UV set is missing.
"""

import json
import math
import struct
import sys

COMPONENT = {5120: "b", 5121: "B", 5122: "h", 5123: "H", 5125: "I", 5126: "f"}
COUNT = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}


def read_glb(path):
    data = open(path, "rb").read()
    magic, _version, _length = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67:
        raise ValueError(f"{path}: not a .glb")
    offset = 12
    doc, binary = None, b""
    while offset < len(data):
        size, kind = struct.unpack_from("<II", data, offset)
        chunk = data[offset + 8: offset + 8 + size]
        if kind == 0x4E4F534A:
            doc = json.loads(chunk)
        elif kind == 0x004E4942:
            binary = chunk
        offset += 8 + size
    return doc, binary


def accessor(doc, binary, index):
    acc = doc["accessors"][index]
    view = doc["bufferViews"][acc["bufferView"]]
    fmt = COMPONENT[acc["componentType"]]
    n = COUNT[acc["type"]]
    size = struct.calcsize(fmt)
    stride = view.get("byteStride", size * n)
    base = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
    out = []
    for i in range(acc["count"]):
        vals = struct.unpack_from("<" + fmt * n, binary, base + i * stride)
        out.append(vals if n > 1 else vals[0])
    return out


def node_matrices(doc):
    """World matrix (row-major 4x4 as nested lists) for each node with a mesh."""
    def local(node):
        if "matrix" in node:
            m = node["matrix"]
            return [[m[c * 4 + r] for c in range(4)] for r in range(4)]
        t = node.get("translation", [0, 0, 0])
        q = node.get("rotation", [0, 0, 0, 1])
        s = node.get("scale", [1, 1, 1])
        x, y, z, w = q
        rot = [[1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)],
               [2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)],
               [2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)]]
        return [[rot[r][0] * s[0], rot[r][1] * s[1], rot[r][2] * s[2], t[r]] for r in range(3)] + [[0, 0, 0, 1]]

    def mul(a, b):
        return [[sum(a[r][k] * b[k][c] for k in range(4)) for c in range(4)] for r in range(4)]

    result = []
    scene = doc["scenes"][doc.get("scene", 0)]
    stack = [(n, [[1 if r == c else 0 for c in range(4)] for r in range(4)]) for n in scene["nodes"]]
    while stack:
        index, parent = stack.pop()
        node = doc["nodes"][index]
        world = mul(parent, local(node))
        if "mesh" in node:
            result.append((node["mesh"], world))
        for child in node.get("children", []):
            stack.append((child, world))
    return result


def sub(a, b):
    return (a[0] - b[0], a[1] - b[1], a[2] - b[2])


def cross(a, b):
    return (a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0])


def normalized(v):
    n = math.sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2])
    return (v[0] / n, v[1] / n, v[2] / n) if n > 0 else (float("nan"),) * 3


def check(path):
    doc, binary = read_glb(path)
    total_tris = total_quads = dropped = 0
    lo = [1e9] * 3
    hi = [-1e9] * 3
    uv_sets = None
    uv_ranges = {}
    for mesh_index, world in node_matrices(doc):
        for prim in doc["meshes"][mesh_index]["primitives"]:
            attrs = prim["attributes"]
            pos = accessor(doc, binary, attrs["POSITION"])
            pos = [tuple(world[r][0] * p[0] + world[r][1] * p[1] + world[r][2] * p[2] + world[r][3]
                         for r in range(3)) for p in pos]
            uvs = {k: accessor(doc, binary, v) for k, v in attrs.items() if k.startswith("TEXCOORD_")}
            sets = sorted(uvs)
            uv_sets = sets if uv_sets is None else [s for s in uv_sets if s in sets]
            for k, vals in uvs.items():
                r = uv_ranges.setdefault(k, [1e9, 1e9, -1e9, -1e9])
                for u, v in vals:
                    r[0], r[1], r[2], r[3] = min(r[0], u), min(r[1], v), max(r[2], u), max(r[3], v)
            idx = accessor(doc, binary, prim["indices"]) if "indices" in prim else list(range(len(pos)))
            # JoinIdenticalVertices: one index per distinct vertex.
            key_of = {}
            joined = []
            for i in range(len(pos)):
                key = (tuple(round(c, 6) for c in pos[i]),) + tuple(
                    tuple(round(c, 6) for c in uvs[k][i]) for k in sets)
                joined.append(key_of.setdefault(key, len(key_of)))
            tris = [(joined[idx[i]], joined[idx[i + 1]], joined[idx[i + 2]]) for i in range(0, len(idx), 3)]
            first = {}
            for i, k in enumerate(joined):
                first.setdefault(k, i)
            normals = [normalized(cross(sub(pos[first[t[1]]], pos[first[t[0]]]),
                                        sub(pos[first[t[2]]], pos[first[t[0]]]))) for t in tris]
            # The loader's pairing: the first triangle seen on an edge is kept
            # in the map; a later one on that edge pairs with it if coplanar
            # (and a later pairing overwrites an earlier one).
            partner = [-1] * len(tris)
            edges = {}
            for i, t in enumerate(tris):
                for e in range(3):
                    a, b = sorted((t[e], t[(e + 1) % 3]))
                    if (a, b) in edges:
                        j = edges[(a, b)]
                        dot = sum(normals[i][c] * normals[j][c] for c in range(3))
                        if dot > 0.9999:
                            partner[i] = j
                            partner[j] = i
                    else:
                        edges[(a, b)] = i
            merged = [False] * len(tris)
            quads = 0
            for i in range(len(tris)):
                j = partner[i]
                if merged[i] or j == -1 or merged[j]:
                    continue
                shared = set(tris[i]) & set(tris[j])
                if len(shared) == 2:
                    merged[i] = merged[j] = True
                    quads += 1
            total_tris += len(tris)
            total_quads += quads
            dropped += merged.count(False)
            for p in pos:
                for c in range(3):
                    lo[c] = min(lo[c], p[c])
                    hi[c] = max(hi[c], p[c])
    print(f"{path}")
    print(f"  triangles {total_tris}, quads the loader keeps {total_quads}, triangles dropped {dropped}")
    print(f"  size x {lo[0]:.3f}..{hi[0]:.3f}  y {lo[1]:.3f}..{hi[1]:.3f} (game {lo[1] - 0.5:.3f}..{hi[1] - 0.5:.3f})"
          f"  z {lo[2]:.3f}..{hi[2]:.3f}")
    for k in sorted(uv_ranges):
        r = uv_ranges[k]
        print(f"  {k}: u {r[0]:.4f}..{r[2]:.4f}  v {r[1]:.4f}..{r[3]:.4f}")
    ok = dropped == 0 and uv_sets is not None and "TEXCOORD_1" in uv_sets
    if not ok:
        print("  NOT OK: " + ("triangles would be dropped; " if dropped else "")
              + ("no second UV set" if not uv_sets or "TEXCOORD_1" not in uv_sets else ""))
    return ok


def main():
    paths = sys.argv[1:]
    if not paths:
        print(__doc__)
        return 2
    return 0 if all([check(p) for p in paths]) else 1


if __name__ == "__main__":
    sys.exit(main())
