"""Blade shapes for the curved blades, drawn as curves (roadmap M2).

Not meshes but profiles. Each kind of blade is two Bezier curves:
- its outline: half the blade's width along its length, in the XZ plane
  (x the half width, 1 = the game's blade width; z 0 at the root, 1 at the
  tip). Drawn mirrored, and wider than life (OUTLINE_SCALE) so it can be
  seen.
- its spine: how it curls, seen from the side, in the XZ plane (x forward,
  the way the blade leans; z up). Any length: it is measured and scaled to
  1. Each point's tilt is the blade's twist there, in radians.

The game's blade keeps its own Bezier (grass.wgsl's bladeVertex: the lean of
its clump, the wind); a kind adds its spine's curl on top of that (how far
the spine is ahead of and below a straight upright line at each point of
its length), its outline's width, and its twist. A straight upright spine
with no tilt adds nothing.

The script samples each kind at the curved blades' segment counts (2-5)
and writes resources/shaders/webgpu/grassBladeShapes.wgsl, a WGSL constant
table that grass.wgsl includes. For each count it chooses where along the
blade the strip's levels go: wherever the strip, straight between levels,
best follows the outline and the curl (a small search, see place_levels),
so a round tip gets a short last segment and a seed head gets a level at
its widest. The tip is always a point (the strip's last vertex).

Run headless, from the repository root (no .blend needed):
  Blender -b --factory-startup --python tools/blender/blade_profiles.py -- [--out PATH] [--no-write]

or live, through the Blender connector or the Text Editor: the curves are
built in the collection "M2 blade profiles", with a preview strip of each
kind as the game draws it at 5 and 2 segments. After editing a curve by
hand, `--from-scene` samples the curves as they are in the scene instead
of rebuilding them, and prints their points to paste back into PROFILES.
"""

import math
import os
import sys

import bpy
from mathutils import Vector
from mathutils.geometry import interpolate_bezier

COLLECTION = "M2 blade profiles"
OUTLINE_SCALE = 0.08  # the outline drawn this wide per unit of half width
SPACING = 0.9         # between kinds, along x
ROW_Y = -3.0          # the row stands here, off the asset's clumps and M0's
SEGMENT_COUNTS = (2, 3, 4, 5)
FINE = 200            # samples along a blade when placing levels

# ---- The kinds -------------------------------------------------------------
# Each: a name; its weight in the mix; its height beside a plain blade's;
# outline points (half width, along); spine points (forward, up, twist);
# its tip, "point" or "round". A point is a Bezier point with automatic
# handles, but the outline's tip: a corner for a pointed tip, flat across
# for a round one. The seed-head stalk is
# last (the shader picks a clump's main kind among the others).
PROFILES = [
    {
        "name": "broad",
        "weight": 0.22, "height": 1.0,
        "outline": [(1.25, 0.0), (1.4, 0.3), (1.15, 0.65), (0.45, 0.9), (0.0, 1.0)],
        "spine": [(0.0, 0.0, 0.0), (0.0, 0.5, 0.15), (0.06, 1.0, 0.3)],
    },
    {
        "name": "fine",
        "weight": 0.28, "height": 1.08,
        "outline": [(0.6, 0.0), (0.55, 0.5), (0.32, 0.85), (0.0, 1.0)],
        "spine": [(0.0, 0.0, 0.0), (0.04, 0.5, 0.0), (0.26, 0.95, 0.0)],
    },
    {
        "name": "ribbon",
        "weight": 0.16, "height": 1.15,
        "outline": [(1.0, 0.0), (1.05, 0.6), (0.8, 0.88), (0.0, 1.0)],
        "spine": [(0.0, 0.0, 0.0), (0.03, 0.42, 0.3), (0.26, 0.72, 0.9), (0.46, 0.62, 1.4)],
    },
    {
        "name": "blunt",
        "weight": 0.12, "height": 0.8,
        "outline": [(0.9, 0.0), (0.95, 0.45), (0.88, 0.78), (0.0, 1.0)], "tip": "round",
        "spine": [(0.0, 0.0, 0.0), (0.0, 0.5, 0.0), (0.02, 1.0, 0.0)],
    },
    {
        "name": "spear",
        "weight": 0.16, "height": 0.95,
        "outline": [(1.55, 0.0), (1.1, 0.35), (0.55, 0.7), (0.0, 1.0)],
        "spine": [(0.0, 0.0, 0.0), (-0.01, 0.5, 0.25), (-0.07, 1.0, 0.6)],
    },
    {
        "name": "seed stalk",
        "weight": 0.06, "height": 1.3,
        "outline": [(0.34, 0.0), (0.28, 0.45), (0.3, 0.66), (0.95, 0.8), (0.6, 0.93), (0.0, 1.0)],
        "spine": [(0.0, 0.0, 0.0), (0.0, 0.6, 0.0), (0.09, 1.0, 0.0)],
        "head_from": 0.66,  # along the blade, where the seed head starts (its straw colour)
    },
]


def parse_args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    here = os.path.dirname(os.path.abspath(__file__))
    out = os.path.normpath(os.path.join(here, "..", "..", "resources", "shaders", "webgpu", "grassBladeShapes.wgsl"))
    args = {"out": out, "write": True, "from_scene": False}
    i = 0
    while i < len(argv):
        if argv[i] == "--out":
            args["out"] = argv[i + 1]
            i += 1
        elif argv[i] == "--no-write":
            args["write"] = False
        elif argv[i] == "--from-scene":
            args["from_scene"] = True
        i += 1
    return args


# ---- Building the curves -------------------------------------------------------

def fresh_collection():
    old = bpy.data.collections.get(COLLECTION)
    if old:
        for obj in list(old.objects):
            data = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            if data is not None and data.users == 0:
                if isinstance(data, bpy.types.Curve):
                    bpy.data.curves.remove(data)
                elif isinstance(data, bpy.types.Mesh):
                    bpy.data.meshes.remove(data)
        bpy.data.collections.remove(old)
    col = bpy.data.collections.new(COLLECTION)
    bpy.context.scene.collection.children.link(col)
    return col


def curve_object(col, name, points, x, tip=None):
    """A Bezier curve in the XZ plane through `points` (x, z[, tilt]);
    `tip` shapes its last point: "point" a corner, "round" flat across."""
    data = bpy.data.curves.new(name, "CURVE")
    data.dimensions = "3D"
    data.resolution_u = 24
    data.bevel_depth = 0.004
    spline = data.splines.new("BEZIER")
    spline.bezier_points.add(len(points) - 1)
    for bp, p in zip(spline.bezier_points, points):
        bp.co = Vector((p[0], 0.0, p[1]))
        bp.tilt = p[2] if len(p) > 2 else 0.0
        bp.handle_left_type = "AUTO"
        bp.handle_right_type = "AUTO"
    end = spline.bezier_points[-1]
    if tip == "point":
        end.handle_left_type = "VECTOR"
        end.handle_right_type = "VECTOR"
    elif tip == "round":
        end.handle_left_type = "FREE"
        end.handle_right_type = "FREE"
        before = spline.bezier_points[-2].co
        end.handle_left = end.co + Vector((before.x * 0.6, 0.0, 0.0))
        end.handle_right = end.co - Vector((before.x * 0.6, 0.0, 0.0))
    obj = bpy.data.objects.new(name, data)
    obj.location = (x, ROW_Y, 0.0)
    col.objects.link(obj)
    return obj


def build_curves(col):
    for k, prof in enumerate(PROFILES):
        x = k * SPACING
        outline = curve_object(col, f"{prof['name']} outline", prof["outline"], x, prof.get("tip", "point"))
        outline.scale = (OUTLINE_SCALE, 1.0, 1.0)
        mirror = outline.modifiers.new("both sides", "MIRROR")
        mirror.use_axis[0] = True
        curve_object(col, f"{prof['name']} spine", [(p[0], p[1], p[2]) for p in prof["spine"]], x + 0.25)


def scene_points(col, name):
    obj = col.objects[name]
    return [(round(bp.co.x, 3), round(bp.co.z, 3), round(bp.tilt, 3)) for bp in obj.data.splines[0].bezier_points]


# ---- Sampling ---------------------------------------------------------------

def polyline(obj, steps=48):
    """The curve's first spline as points (x, z, tilt), in its own space."""
    bps = obj.data.splines[0].bezier_points
    out = []
    last = len(bps) - 2
    for k, (a, b) in enumerate(zip(bps[:-1], bps[1:])):
        pts = interpolate_bezier(a.co, a.handle_right, b.handle_left, b.co, steps + 1)
        for i, p in enumerate(pts if k == last else pts[:-1]):
            s = i / steps
            out.append((p.x, p.z, a.tilt * (1 - s) + b.tilt * s))
    return out


def outline_at(poly, t):
    """Half width at `t` along the blade (the outline's z), by its x."""
    if t <= poly[0][1]:
        return max(poly[0][0], 0.0)
    for (x0, z0, _), (x1, z1, _) in zip(poly[:-1], poly[1:]):
        if z1 >= t >= z0 and z1 > z0:
            return max(x0 + (x1 - x0) * (t - z0) / (z1 - z0), 0.0)
    return max(poly[-1][0], 0.0)


def spine_samples(poly, n):
    """(forward, drop, twist) at n+1 even points of the spine's length,
    scaled to length 1. Drop: how far below a straight upright line."""
    lengths = [0.0]
    for (x0, z0, _), (x1, z1, _) in zip(poly[:-1], poly[1:]):
        lengths.append(lengths[-1] + math.hypot(x1 - x0, z1 - z0))
    total = lengths[-1]
    out = []
    j = 0
    for i in range(n + 1):
        s = total * i / n
        while j < len(poly) - 2 and lengths[j + 1] < s:
            j += 1
        span = max(lengths[j + 1] - lengths[j], 1e-9)
        f = min(max((s - lengths[j]) / span, 0.0), 1.0)
        x = (poly[j][0] + (poly[j + 1][0] - poly[j][0]) * f - poly[0][0]) / total
        z = (poly[j][1] + (poly[j + 1][1] - poly[j][1]) * f - poly[0][1]) / total
        tw = poly[j][2] + (poly[j + 1][2] - poly[j][2]) * f
        out.append((x, i / n - z, tw))
    return out


def profile_fine(outline_poly, spine_poly):
    """The kind at FINE+1 even points along it: (along, half width, forward, drop, twist)."""
    spine = spine_samples(spine_poly, FINE)
    rows = []
    for i in range(FINE + 1):
        t = i / FINE
        w = 0.0 if i == FINE else outline_at(outline_poly, t)
        rows.append((t, w, spine[i][0], spine[i][1], spine[i][2]))
    return rows


def place_levels(rows, segments):
    """Where the strip's levels go, as indices into rows: the root, the tip
    and segments-1 between, chosen (dynamic programming) to keep the
    strip's width and curl, straight between levels, closest to the
    profile's. A little weight on even spacing keeps the levels from
    bunching where the shape is plain, as the blade's own bend needs them
    there."""
    n = len(rows) - 1
    weights = (1.0, 2.5, 2.5)  # width, forward, drop
    spacing = 0.04

    def cost(a, b):
        ra, rb = rows[a], rows[b]
        e = 0.0
        for i in range(a + 1, b):
            f = (i - a) / (b - a)
            for k, wgt in zip((1, 2, 3), weights):
                lin = ra[k] + (rb[k] - ra[k]) * f
                e += wgt * (rows[i][k] - lin) ** 2
        return e / n + spacing * ((b - a) / n) ** 2

    step = 4  # candidates every 4th fine sample (51 of them)
    cands = list(range(0, n + 1, step))
    if cands[-1] != n:
        cands.append(n)
    m = len(cands)
    cache = {}

    def c(i, j):
        key = (i, j)
        if key not in cache:
            cache[key] = cost(cands[i], cands[j])
        return cache[key]

    inf = float("inf")
    best = [[inf] * m for _ in range(segments + 1)]
    back = [[-1] * m for _ in range(segments + 1)]
    best[0][0] = 0.0
    for s in range(1, segments + 1):
        for j in range(1, m):
            for i in range(0, j):
                if best[s - 1][i] == inf:
                    continue
                v = best[s - 1][i] + c(i, j)
                if v < best[s][j]:
                    best[s][j] = v
                    back[s][j] = i
    levels = [m - 1]
    for s in range(segments, 0, -1):
        levels.append(back[s][levels[-1]])
    return [cands[i] for i in reversed(levels)]


def slope(rows, i, k):
    a, b = max(i - 2, 0), min(i + 2, len(rows) - 1)
    return (rows[b][k] - rows[a][k]) / (rows[b][0] - rows[a][0])


def outline_faults(poly):
    """Where an outline turns back down or crosses the middle: it is read
    as a width at each height, so it must rise all the way and stay >= 0."""
    faults = []
    top = poly[0][1]
    for (x0, z0, _), (x1, z1, _) in zip(poly[:-1], poly[1:]):
        top = max(top, z0)
        if z1 < top - 0.01:
            faults.append(f"turns down at {top:.2f}")
        if x1 < -1e-3:
            faults.append(f"crosses the middle at {z1:.3f}")
    return sorted(set(faults))[:4]


def sample_kind(col, prof):
    outline = polyline(col.objects[f"{prof['name']} outline"])
    prof["faults"] = outline_faults(outline)
    # Small overshoots (an automatic handle rising past the next point)
    # read as flat: the outline's height is its highest so far.
    top = outline[0][1]
    for i, (x, z, tw) in enumerate(outline):
        top = max(top, z)
        outline[i] = (x, top, tw)
    spine = polyline(col.objects[f"{prof['name']} spine"])
    rows = profile_fine(outline, spine)
    table = {}
    for n in SEGMENT_COUNTS:
        entries = []
        for i in place_levels(rows, n):
            t, w, fwd, drop, tw = rows[i]
            entries.append((t, w, fwd, drop, slope(rows, i, 2), slope(rows, i, 3), tw))
        table[n] = entries
    return table


# ---- Previews: each kind as the game draws it --------------------------------

def preview_strip(col, prof, entries, x, name, height=0.8, width=0.08):
    """A strip from the table (upright, the spine's curl in +x, twisted),
    twice the game's width so it shows."""
    verts, faces = [], []
    for t, w, fwd, drop, _, _, tw in entries:
        centre = Vector((fwd * height, 0.0, (t - drop) * height))
        across = Vector((0.0, math.cos(tw), 0.0)) + Vector((math.sin(tw), 0.0, 0.0))
        half = width * 0.5 * w
        verts.append(centre - across * half)
        verts.append(centre + across * half)
    for i in range(len(entries) - 1):
        faces.append((2 * i, 2 * i + 1, 2 * i + 3, 2 * i + 2))
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([tuple(v) for v in verts], [], faces)
    obj = bpy.data.objects.new(name, mesh)
    obj.location = (x, ROW_Y, 0.0)
    col.objects.link(obj)
    return obj


# ---- The WGSL table ---------------------------------------------------------

def wgsl(tables):
    kinds = len(PROFILES)
    starts, total = {}, 0
    for n in SEGMENT_COUNTS:
        starts[n] = total
        total += n + 1
    stalk = next(i for i, p in enumerate(PROFILES) if "head_from" in p)
    weight_total = sum(p["weight"] for p in PROFILES)
    run, sums = 0.0, []
    for p in PROFILES:
        run += p["weight"] / weight_total
        sums.append(run)
    sums[-1] = 1.0

    def f(v):
        s = f"{v:.4f}"
        return "0.0" if s in ("0.0000", "-0.0000") else s

    lines = [
        "// Roadmap M2: the curved blades' shapes, one table for grass.wgsl's",
        "// bladeVertex. GENERATED by tools/blender/blade_profiles.py from the",
        "// curves in its PROFILES: do not edit, change the script and run it.",
        "// Kinds: " + ", ".join(f"{i} {p['name']}" for i, p in enumerate(PROFILES)) + ".",
        "",
        f"const bladeShapeKinds = {kinds}u;",
        f"const bladeShapeStalk = {stalk}u; // the seed-head stalk",
        f"const bladeShapeHeadFrom = {f(PROFILES[stalk]['head_from'])}; // along it, where its seed head starts",
        "// Each kind's share of the blades, summed: a kind is the first whose sum",
        "// passes a number 0..1. A clump's main kind is picked among those before",
        "// the stalk (the number scaled by the sum before it).",
        f"const bladeShapeShareSum = array<f32, {kinds}>({', '.join(f(s) for s in sums)});",
        "// Each kind's height beside a plain blade's.",
        f"const bladeShapeHeight = array<f32, {kinds}>({', '.join(f(p['height']) for p in PROFILES)});",
        "// Where a strip of n segments (index n, 2..5) starts among a kind's levels.",
        f"const bladeShapeLevelStart = array<u32, 6>(0u, 0u, {', '.join(f'{starts[n]}u' for n in SEGMENT_COUNTS)});",
        f"const bladeShapeLevels = {total}u; // a kind's levels, all counts",
        "// Per kind, per segment count, per level (root to tip), two vec4f:",
        "//   (along: where the level is, 0..1 of the length; half width, 1 the",
        "//    blade's own; forward and drop: the curl, ahead of and below a",
        "//    straight upright line, in lengths)",
        "//   (forward and drop's slopes along the blade, for the normal; twist,",
        "//    radians; 0)",
        f"const bladeShapeTable = array<vec4f, {kinds * total * 2}>(",
    ]
    for k, p in enumerate(PROFILES):
        lines.append(f"    // {k} {p['name']}")
        for n in SEGMENT_COUNTS:
            for t, w, fwd, drop, dfwd, ddrop, tw in tables[k][n]:
                lines.append(f"    vec4f({f(t)}, {f(w)}, {f(fwd)}, {f(drop)}), vec4f({f(dfwd)}, {f(ddrop)}, {f(tw)}, 0.0),"
                             f" // {n} segments")
    lines.append(");")
    return "\n".join(lines) + "\n"


def main(args=None):
    args = args or parse_args()
    col = bpy.data.collections.get(COLLECTION)
    if args["from_scene"] and col:
        print("PROFILES points as they are in the scene:")
        for p in PROFILES:
            print(p["name"], "outline", [pt[:2] for pt in scene_points(col, f"{p['name']} outline")])
            print(p["name"], "spine", scene_points(col, f"{p['name']} spine"))
    else:
        col = fresh_collection()
        build_curves(col)
    bpy.context.view_layer.update()

    tables = [sample_kind(col, p) for p in PROFILES]
    for k, p in enumerate(PROFILES):
        x = k * SPACING + 0.5
        preview_strip(col, p, tables[k][5], x, f"{p['name']} strip 5")
        preview_strip(col, p, tables[k][2], x + 0.18, f"{p['name']} strip 2")

    text = wgsl(tables)
    if args["write"]:
        with open(args["out"], "w") as fh:
            fh.write(text)
        print("wrote", args["out"])
    return {
        "out": args["out"] if args["write"] else None,
        "kinds": [p["name"] for p in PROFILES],
        "faults": {p["name"]: p["faults"] for p in PROFILES if p["faults"]},
        "levels": {p["name"]: {n: [round(e[0], 3) for e in tables[k][n]] for n in SEGMENT_COUNTS}
                   for k, p in enumerate(PROFILES)},
    }


if __name__ == "__main__":
    main()
