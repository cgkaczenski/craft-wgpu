"""Measure the blades of the Poly Haven grass clumps (roadmap M0).

Each loose part of a clump mesh is taken as one blade (or a few blades
joined at the root). For each part: where its root is (lowest vertex),
where its tip is (the vertex farthest from the root), its length, its
height, how far it leans from upright, and how far it bends (the tip's
distance from the root against the length along it). The low-poly clump
(build_lowpoly_clump.py) takes its spread and lean from these numbers.

Run headless, from the repository root:
  Blender -b resources/tmp/grass_medium_01_1k.blend/grass_medium_01_1k.blend \
      --python tools/blender/measure_clumps.py -- [object names]

With no names it measures the LOD0 clumps of the "large", "mid" and
"tall" kinds. Prints one summary per clump, in metres (the asset's units).
"""

import math
import sys

import bpy
import bmesh
from mathutils import Vector

DEFAULT = [
    "grass_medium_01_large_a_LOD0",
    "grass_medium_01_mid_a_LOD0",
    "grass_medium_01_mid_b_LOD0",
    "grass_medium_01_tall_a_LOD0",
    "grass_medium_01_tall_b_LOD0",
]


def loose_parts(bm):
    """Vertex index lists, one per connected piece of the mesh."""
    seen = set()
    parts = []
    for v in bm.verts:
        if v.index in seen:
            continue
        stack = [v]
        part = []
        seen.add(v.index)
        while stack:
            cur = stack.pop()
            part.append(cur)
            for e in cur.link_edges:
                o = e.other_vert(cur)
                if o.index not in seen:
                    seen.add(o.index)
                    stack.append(o)
        parts.append(part)
    return parts


def percentile(values, p):
    if not values:
        return 0.0
    s = sorted(values)
    k = min(len(s) - 1, max(0, int(round(p * (len(s) - 1)))))
    return s[k]


def measure(obj):
    bm = bmesh.new()
    bm.from_mesh(obj.data)
    bm.verts.ensure_lookup_table()
    parts = loose_parts(bm)
    # The clump's own origin is the middle of its foot.
    origin = Vector((0.0, 0.0, 0.0))
    rows = []
    for part in parts:
        if len(part) < 4:
            continue
        root = min(part, key=lambda v: v.co.z).co.copy()
        tip = max(part, key=lambda v: (v.co - root).length).co.copy()
        chord = tip - root
        # Length along the blade: the longest root-to-vertex path is costly,
        # so take the sum of the steps between the part's vertices sorted by
        # their distance from the root, thinned to about ten samples.
        ordered = sorted(part, key=lambda v: (v.co - root).length)
        step = max(1, len(ordered) // 10)
        samples = [ordered[i].co for i in range(0, len(ordered), step)] + [tip]
        length = sum((samples[i + 1] - samples[i]).length for i in range(len(samples) - 1))
        lean = math.degrees(math.atan2(Vector((chord.x, chord.y)).length, max(chord.z, 1e-6)))
        rows.append(dict(
            root_r=Vector((root.x - origin.x, root.y - origin.y)).length,
            height=tip.z - root.z,
            chord=chord.length,
            length=max(length, chord.length),
            lean=lean,
            # Does the blade lean away from the clump's middle?
            outward=Vector((chord.x, chord.y)).normalized().dot(Vector((root.x, root.y)).normalized())
            if Vector((root.x, root.y)).length > 1e-4 and Vector((chord.x, chord.y)).length > 1e-4 else 0.0,
        ))
    bm.free()
    return rows


def summary(name, rows):
    if not rows:
        return f"{name}: no parts"
    def stat(key):
        vals = [r[key] for r in rows]
        return f"{percentile(vals, 0.1):.3f}/{percentile(vals, 0.5):.3f}/{percentile(vals, 0.9):.3f}"
    bend = [r["chord"] / r["length"] for r in rows if r["length"] > 0]
    return (f"{name}: {len(rows)} parts (10th/50th/90th percentile)\n"
            f"  root radius {stat('root_r')}  height {stat('height')}  length {stat('length')}\n"
            f"  lean deg {stat('lean')}  outward {stat('outward')}  "
            f"chord/length {percentile(bend, 0.1):.2f}/{percentile(bend, 0.5):.2f}/{percentile(bend, 0.9):.2f}")


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    names = argv or DEFAULT
    for name in names:
        obj = bpy.data.objects.get(name)
        if obj is None or obj.type != "MESH":
            print(f"{name}: not a mesh in this file")
            continue
        print(summary(name, measure(obj)))


if __name__ == "__main__":
    main()
