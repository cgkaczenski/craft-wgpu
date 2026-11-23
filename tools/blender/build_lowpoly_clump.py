"""Build the low-poly grass clump for roadmap M0 and export it for the game.

A retopology of the Poly Haven clumps in grass_medium_01_1k.blend: not a
decimation of their meshes, but a clean mesh that copies their look. Each
blade is a strip of SEGMENTS quads, wide at the root and narrow at the
tip, bent forward more toward the tip. The blades fan out from a tight
root, leaning away from the middle, in the spread and lean
measure_clumps.py reads from the asset's mid and tall clumps (roots within
a few centimetres of the middle, lean 15-60 degrees, tip-to-root distance
0.7-0.9 of the length).

What the game's loader (src/gameLayer/rendering/model.cpp) needs:
- Every strip segment one flat quad. glTF keeps triangles and the loader
  pairs two that share an edge and lie in one plane back into a quad. A
  segment's two width edges are both along the blade's width axis, so the
  segment is a flat trapezoid; the blade bends between segments (at least
  a few degrees at each), so neighbouring segments never pass as one plane.
  The tip is a short edge, not a point, so the last segment is a quad too.
- UV set 1 ("UVMap"): the tall-grass sprite's UVs, as the card bush has.
- UV set 2 ("atlas"): the card atlas (grassCardBench_albedo.png). Each
  blade runs up one texel column of a straight blade picture in it, so it
  takes that blade's colour from root to tip. The columns are fully opaque
  over those rows, so the strip's own outline is the blade's shape.
- One Blender unit a block, 1 tall (z 0..1 here; the exporter turns Z up
  into glTF's Y up), the root's middle over the origin, transforms applied.

Run headless, from the repository root:
  Blender -b resources/tmp/grass_medium_01_1k.blend/grass_medium_01_1k.blend \
      --python tools/blender/build_lowpoly_clump.py -- [--out PATH] [--no-export] [--seed N]

or from Blender's Text Editor / the live connector with the asset open.
The default output is resources/assets/models/grassLowPolyClump.glb.
The clump is built in the collection "M0 low-poly clump", with a 1x1x1
wire block beside it for scale. After the export the collection is moved
off the asset's row of clumps (y -1.5) so the two can be seen side by side.
"""

import math
import os
import random
import sys

import bpy
import bmesh
from mathutils import Vector

# ---- The shape ---------------------------------------------------------

SEED = 7
BLADES = 24
SEGMENTS = 4
# Roots: within this radius of the middle, denser near it (sqrt).
ROOT_RADIUS = 0.12
# Lean at the root and the extra bend by the tip, in degrees. The longest
# blades take the low ends (upright, in the middle of the fan), the
# shortest the high ends (arched out and down at the edge of it), as in the
# asset's mid clumps; give or take LEAN_JITTER.
LEAN_ROOT = (4.0, 38.0)
BEND_EXTRA = (16.0, 62.0)
LEAN_JITTER = 0.25
# How much the lean direction strays from straight out of the middle.
LEAN_SPREAD_DEG = 45.0
# Blade length before the clump is scaled to one block tall.
LENGTH = (0.62, 1.12)
# Full width at the root, and the tip's width as a share of it.
ROOT_WIDTH = (0.034, 0.050)
TIP_SHARE = 0.18

# ---- The card atlas ----------------------------------------------------

ATLAS_SIZE = 1024.0
# Texel columns of straight blades in grassCardBench_albedo.png, and the
# rows each is opaque over (root row, tip row; rows counted from the top).
# Green ones mostly, and a straw one for a dry blade now and then.
GREEN_COLUMNS = [(873, 578, 292), (874, 580, 294), (875, 590, 294), (876, 600, 294), (773, 510, 344)]
DRY_COLUMNS = [(806, 556, 224), (832, 556, 224)]
DRY_SHARE = 0.15

COLLECTION = "M0 low-poly clump"
OBJECT = "grass_lowpoly_clump"
BLOCK = "block_1x1x1"
DISPLAY_OFFSET = Vector((0.0, -1.5, 0.0))
# The asset's clumps it copies, shown beside it scaled to one block tall
# (display only, never exported).
REFERENCES = ["grass_medium_01_mid_a_LOD0", "grass_medium_01_tall_a_LOD0", "grass_medium_01_large_a_LOD0"]


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    repo = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
    opts = {"out": os.path.join(repo, "resources", "assets", "models", "grassLowPolyClump.glb"),
            "export": True, "seed": SEED}
    i = 0
    while i < len(argv):
        a = argv[i]
        if a == "--out":
            opts["out"] = os.path.abspath(argv[i + 1]); i += 1
        elif a == "--no-export":
            opts["export"] = False
        elif a == "--seed":
            opts["seed"] = int(argv[i + 1]); i += 1
        i += 1
    return opts


def atlas_uv(column, row):
    """Blender UV (origin bottom left) of a texel centre given by its column
    and its row from the top; glTF's exporter flips v back to rows from the
    top, which is what the game samples."""
    return (column + 0.5) / ATLAS_SIZE, 1.0 - (row + 0.5) / ATLAS_SIZE


def blade_levels(rng):
    """One blade: its centre line and width at each level, root first, and
    the width axis (horizontal, across the blade)."""
    radius = ROOT_RADIUS * math.sqrt(rng.random())
    around = rng.uniform(0.0, 2.0 * math.pi)
    root = Vector((radius * math.cos(around), radius * math.sin(around), 0.0))
    # Lean away from the middle, give or take; near the middle, any way.
    facing = around + math.radians(rng.gauss(0.0, LEAN_SPREAD_DEG))
    if radius < 0.02:
        facing = rng.uniform(0.0, 2.0 * math.pi)
    out = Vector((math.cos(facing), math.sin(facing), 0.0))
    across = Vector((-math.sin(facing), math.cos(facing), 0.0))
    length = rng.uniform(*LENGTH)
    # 0 for the longest blade, 1 for the shortest, give or take.
    short = (LENGTH[1] - length) / (LENGTH[1] - LENGTH[0])
    short = min(1.0, max(0.0, short + rng.uniform(-LEAN_JITTER, LEAN_JITTER)))
    lean = math.radians(LEAN_ROOT[0] + (LEAN_ROOT[1] - LEAN_ROOT[0]) * short)
    bend = math.radians(BEND_EXTRA[0] + (BEND_EXTRA[1] - BEND_EXTRA[0]) * short)
    width = rng.uniform(*ROOT_WIDTH)
    step = length / SEGMENTS

    centres = [root]
    for i in range(SEGMENTS):
        # The angle from upright of segment i: more bend toward the tip.
        t = (i + 0.5) / SEGMENTS
        angle = lean + bend * t ** 1.5
        direction = out * math.sin(angle) + Vector((0.0, 0.0, math.cos(angle)))
        centres.append(centres[-1] + direction * step)
    widths = [width * (1.0 - (1.0 - TIP_SHARE) * (i / SEGMENTS)) for i in range(SEGMENTS + 1)]
    return centres, widths, across


def build_mesh(seed):
    rng = random.Random(seed)
    blades = [blade_levels(rng) for _ in range(BLADES)]
    # Scale the whole clump so its highest point is one block up.
    top = max(c.z for centres, _, _ in blades for c in centres)
    scale = 1.0 / top

    bm = bmesh.new()
    uv_sprite = bm.loops.layers.uv.new("UVMap")
    uv_atlas = bm.loops.layers.uv.new("atlas")
    for centres, widths, across in blades:
        dry = rng.random() < DRY_SHARE
        column, root_row, tip_row = rng.choice(DRY_COLUMNS if dry else GREEN_COLUMNS)
        left, right = [], []
        for c, w in zip(centres, widths):
            c = c * scale
            half = across * (0.5 * w)
            left.append(bm.verts.new(c - half))
            right.append(bm.verts.new(c + half))
        for i in range(SEGMENTS):
            # Wound so the face looks along -across... either way: the bush
            # is drawn with culling off.
            face = bm.faces.new((left[i], right[i], right[i + 1], left[i + 1]))
            for loop in face.loops:
                v = loop.vert
                level = left.index(v) if v in left else right.index(v)
                side = -1.0 if v in left else 1.0
                along = level / SEGMENTS
                # The sprite: across the middle of the picture, root at the
                # bottom (v up in Blender, as the exporter expects).
                loop[uv_sprite].uv = (0.5 + side * 0.5 * widths[level] / max(widths[0], 1e-6) * 0.1,
                                      (centres[level].z * scale))
                row = root_row + (tip_row - root_row) * along
                loop[uv_atlas].uv = atlas_uv(column, row)
    # Centre the footprint's box over the origin (the game scales a copy
    # about its foot and places it by the cell, not by the model's middle).
    xs = [v.co.x for v in bm.verts]
    ys = [v.co.y for v in bm.verts]
    shift = Vector((-(min(xs) + max(xs)) / 2.0, -(min(ys) + max(ys)) / 2.0, 0.0))
    for v in bm.verts:
        v.co += shift
    mesh = bpy.data.meshes.new(OBJECT)
    bm.to_mesh(mesh)
    bm.free()
    for p in mesh.polygons:
        p.use_smooth = False
    mesh.uv_layers.active = mesh.uv_layers["UVMap"]
    return mesh


def fresh_collection():
    old = bpy.data.collections.get(COLLECTION)
    if old is not None:
        for obj in list(old.objects):
            data = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            if data is not None and data.users == 0:
                bpy.data.meshes.remove(data)
        bpy.data.collections.remove(old)
    col = bpy.data.collections.new(COLLECTION)
    bpy.context.scene.collection.children.link(col)
    return col


def block_object(col):
    mesh = bpy.data.meshes.new(BLOCK)
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co.z += 0.5
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new(BLOCK, mesh)
    obj.location = (1.25, 0.0, 0.0)
    obj.display_type = "WIRE"
    col.objects.link(obj)
    return obj


def reference_objects(col):
    """Linked copies of the asset's clumps, each scaled to one block tall,
    in a row to the left of the clump."""
    placed = []
    x = -1.3
    for name in REFERENCES:
        src = bpy.data.objects.get(name)
        if src is None or src.type != "MESH":
            continue
        zs = [v.co.z for v in src.data.vertices]
        height = max(zs) - min(zs)
        if height <= 0:
            continue
        ref = bpy.data.objects.new("ref_" + name.replace("grass_medium_01_", ""), src.data)
        ref.scale = (1.0 / height,) * 3
        ref.location = DISPLAY_OFFSET + Vector((x, 0.0, -min(zs) / height))
        col.objects.link(ref)
        placed.append(ref.name)
        x -= 1.3
    return placed


def material():
    mat = bpy.data.materials.get("grass_lowpoly_clump")
    if mat is None:
        mat = bpy.data.materials.new("grass_lowpoly_clump")
    mat.diffuse_color = (0.20, 0.28, 0.07, 1.0)  # the viewport's solid colour
    return mat


def export(obj, path):
    bpy.ops.object.select_all(action="DESELECT")
    obj.select_set(True)
    bpy.context.view_layer.objects.active = obj
    os.makedirs(os.path.dirname(path), exist_ok=True)
    bpy.ops.export_scene.gltf(
        filepath=path,
        export_format="GLB",
        use_selection=True,
        export_yup=True,
        export_apply=True,
        export_texcoords=True,
        export_normals=True,
        export_materials="NONE",
        export_animations=False,
    )


def report(obj):
    mesh = obj.data
    quads = sum(1 for p in mesh.polygons if len(p.vertices) == 4)
    tris = sum(len(p.vertices) - 2 for p in mesh.polygons)
    xs = [v.co.x for v in mesh.vertices]
    ys = [v.co.y for v in mesh.vertices]
    zs = [v.co.z for v in mesh.vertices]
    return {
        "blades": BLADES, "segments": SEGMENTS, "quads": quads, "triangles": tris,
        "vertices": len(mesh.vertices),
        "x": (round(min(xs), 3), round(max(xs), 3)),
        "y": (round(min(ys), 3), round(max(ys), 3)),
        "z": (round(min(zs), 3), round(max(zs), 3)),
    }


def main():
    opts = parse_args()
    if bpy.context.object is not None and bpy.context.object.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")
    col = fresh_collection()
    mesh = build_mesh(opts["seed"])
    mesh.materials.append(material())
    obj = bpy.data.objects.new(OBJECT, mesh)
    col.objects.link(obj)
    block = block_object(col)
    info = report(obj)
    if opts["export"]:
        export(obj, opts["out"])
        info["exported"] = opts["out"]
    # Off the asset's row of clumps, for looking at.
    obj.location = DISPLAY_OFFSET
    block.location = DISPLAY_OFFSET + Vector((1.25, 0.0, 0.0))
    info["references"] = reference_objects(col)
    bpy.ops.object.select_all(action="DESELECT")
    print("lowpoly clump:", info)
    return info


if __name__ == "__main__":
    main()
