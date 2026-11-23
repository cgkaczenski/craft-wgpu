"""Build the meadow's flowers and seed heads for roadmap M6 and export them.

Small models made of cards (each card one quad with a cut-out picture),
10 to 40 triangles each, scattered by the game among the curved blades
(grass.wgsl's flowerVertex). Four kinds:
- daisy: a stem, a flat white head seen from above, its edge seen from the
  side (5 quads);
- buttercup: a forked stem with two yellow cups (8 quads);
- bellflower: two purple spikes, three crossed cards each (6 quads);
- seed head: two nodding grass stalks with thin tan plumes, 2 texels wide
  (12 quads; 3 wide read as tan blobs among the blades).

The pictures are drawn below as grids of characters, one per texel, and
painted into one small atlas at the blocks' 16 texels a block, with a few
colours (PALETTE). A card's size in the world is its picture's size in
texels / 16, so every card is at the blocks' texel density.

The atlas's alpha says how the game colours a texel (grass.wgsl's
flowerColour, roadmap M1's handling):
- 255: its own colour (petals, seeds);
- 191: foliage, recoloured to the grass of the tuft it stands in (green,
  yellow or snowy), keeping its light and dark against FOLIAGE_REFERENCE;
- 153: a dry stem, that grass gone halfway to straw;
- 0: clear.

What the game's loader (src/gameLayer/rendering/model.cpp) needs:
- Every card one flat quad with vertices of its own, so the loader's
  pairing (two triangles sharing an edge, in one plane) makes it a quad
  again. No two cards share an edge.
- Two UV sets, both the atlas here (the loader reads the first as the
  sprite's and the second as the atlas's; the flower shader reads the
  second).
- One Blender unit a block, the root at the origin, standing on z 0 (the
  exporter turns Z up into glTF's Y up; the loader moves y down by 0.5 to
  the block's floor), transforms applied.

Run headless, from the repository root:
  Blender -b --factory-startup --python tools/blender/build_flowers.py -- [--no-export]
or in the live connector:
  exec(compile(open(path).read(), path, "exec"), {"__name__": "__mcp__", "__file__": path})
then main(). Writes resources/assets/models/flower*.glb and
resources/assets/textures/grassFlowers_atlas.png. The models are built in
the collection "M6 flowers", in a row at y = DISPLAY_Y beside a 1x1x1 wire
block, with a material that shows the atlas cut out (Material Preview).
"""

import math
import os
import sys

import bpy
import bmesh
from mathutils import Matrix, Vector

COLLECTION = "M6 flowers"
ATLAS_NAME = "grassFlowers_atlas"
ATLAS_SIZE = 64
TEXELS_PER_BLOCK = 16.0
DISPLAY_Y = -5.0

# ---- The pictures ------------------------------------------------------

# sRGB colour and alpha code per character ('.' clear).
OWN, FOLIAGE, DRY = 255, 191, 153
PALETTE = {
    "w": (226, 226, 214, OWN),  # petal white
    "W": (244, 244, 236, OWN),  # petal white, lit edge
    "y": (232, 190, 38, OWN),   # yellow
    "Y": (248, 222, 92, OWN),   # light yellow
    "o": (206, 132, 22, OWN),   # orange centre
    "p": (124, 80, 186, OWN),   # purple
    "P": (166, 126, 218, OWN),  # light purple
    "v": (80, 50, 136, OWN),    # deep violet
    "t": (190, 164, 112, OWN),  # tan seeds
    "T": (220, 202, 152, OWN),  # light tan
    "b": (134, 102, 62, OWN),   # brown
    "g": (84, 128, 48, FOLIAGE),   # stem
    "G": (112, 156, 60, FOLIAGE),  # leaf, light
    "d": (58, 92, 34, FOLIAGE),    # leaf, dark
    "s": (150, 150, 84, DRY),      # dry stem
}
# The foliage's middle colour: the game keeps each foliage texel's light and
# dark against this (grass.wgsl's flowerFoliageLuma).
FOLIAGE_REFERENCE = "g"

# Top row first.
PICTURES = {
    "daisy_top": [
        ".w.ww.",
        "wwwwwW",
        "wwyyw.",
        ".wyoww",
        "Wwwwww",
        ".ww.w.",
    ],
    "daisy_side": [
        "..yo..",
        "wwwwwW",
    ],
    "daisy_stem": [
        ".g.",
        ".g.",
        ".gG",
        ".g.",
        "Gg.",
        ".gd",
        ".g.",
        ".g.",
    ],
    "buttercup_side": [
        "YyyY",
        "yyyy",
        ".yy.",
    ],
    "buttercup_top": [
        ".yy.",
        "yooy",
        "yooy",
        ".yy.",
    ],
    "buttercup_fork": [
        "g....",
        "g...g",
        ".g..g",
        ".g.g.",
        "..gG.",
        ".Gg..",
        "..g..",
        "..g..",
    ],
    "buttercup_trunk": [
        ".g.",
        "Gg.",
        ".gG",
        ".g.",
        ".g.",
    ],
    "bell_spike": [
        ".P.",
        "pPp",
        "vpv",
        "pPp",
        "vpv",
        ".pP",
        ".g.",
        "Gg.",
        ".gG",
        ".g.",
    ],
    "bell_spike_small": [
        ".P.",
        "pPp",
        "vpv",
        "pPp",
        ".g.",
        ".gG",
        ".g.",
        ".g.",
    ],
    "seed_plume": [
        "T.",
        "tT",
        "Tt",
        "tT",
        "Tt",
        ".b",
    ],
    "seed_plume_small": [
        "T.",
        "tT",
        "Tt",
        ".b",
    ],
    "seed_stem": ["s"] * 5,
    "seed_stem_short": ["s"] * 4,
}


def check_pictures():
    for name, rows in PICTURES.items():
        width = len(rows[0])
        for r in rows:
            if len(r) != width:
                raise ValueError(f"{name}: rows of different widths")
            for ch in r:
                if ch != "." and ch not in PALETTE:
                    raise ValueError(f"{name}: unknown colour {ch!r}")


def pack_pictures():
    """Shelf packing, tallest first, a clear texel between pictures (the
    game reads texels exactly, but a gap keeps the atlas readable).
    Returns name -> (column, row from the top, width, height)."""
    order = sorted(PICTURES, key=lambda n: (-len(PICTURES[n]), n))
    places = {}
    x, y, shelf = 1, 1, 0
    for name in order:
        h = len(PICTURES[name])
        w = len(PICTURES[name][0])
        if x + w + 1 > ATLAS_SIZE:
            x, y, shelf = 1, y + shelf + 1, 0
        if y + h + 1 > ATLAS_SIZE:
            raise ValueError("the pictures don't fit the atlas")
        places[name] = (x, y, w, h)
        x += w + 1
        shelf = max(shelf, h)
    return places


def paint_atlas(places):
    """The atlas as a Blender image (rows from the bottom, as Blender and
    the game's loader both keep them)."""
    old = bpy.data.images.get(ATLAS_NAME)
    if old is not None:
        bpy.data.images.remove(old)
    img = bpy.data.images.new(ATLAS_NAME, ATLAS_SIZE, ATLAS_SIZE, alpha=True)
    img.colorspace_settings.name = "sRGB"
    px = [0.0] * (ATLAS_SIZE * ATLAS_SIZE * 4)
    for name, (cx, cy, w, h) in places.items():
        for r, row in enumerate(PICTURES[name]):
            for c, ch in enumerate(row):
                if ch == ".":
                    continue
                cr, cg, cb, ca = PALETTE[ch]
                image_row = ATLAS_SIZE - 1 - (cy + r)
                i = (image_row * ATLAS_SIZE + cx + c) * 4
                # Image pixels are stored as written to the PNG (sRGB bytes / 255).
                px[i:i + 4] = [cr / 255.0, cg / 255.0, cb / 255.0, ca / 255.0]
    img.pixels = px
    img.alpha_mode = "STRAIGHT"
    return img


def picture_uvs(places, name):
    """Blender UVs (origin bottom left) of a picture's corners: bottom left,
    bottom right, top right, top left."""
    cx, cy, w, h = places[name]
    u0, u1 = cx / ATLAS_SIZE, (cx + w) / ATLAS_SIZE
    v1 = 1.0 - cy / ATLAS_SIZE
    v0 = 1.0 - (cy + h) / ATLAS_SIZE
    return [(u0, v0), (u1, v0), (u1, v1), (u0, v1)]


def picture_size(name):
    rows = PICTURES[name]
    return len(rows[0]) / TEXELS_PER_BLOCK, len(rows) / TEXELS_PER_BLOCK


# ---- Cards -------------------------------------------------------------

class Builder:
    """Collects cards: each four vertices of its own and its picture's UVs."""

    def __init__(self, places):
        self.places = places
        self.verts = []
        self.faces = []
        self.uvs = []

    def card(self, name, foot, turn_deg=0.0, tilt_deg=0.0, flat=False, anchor=(0.5, 0.0)):
        """A picture standing at `foot` (the point `anchor` of the picture,
        as a share of its width and height, 0,0 bottom left), facing +y
        turned `turn_deg` about z, then leaned `tilt_deg` forward about its
        own horizontal axis. `flat` lays it face up instead (its top edge
        toward +y before the turn)."""
        w, h = picture_size(name)
        ax, ay = anchor
        corners = [(-ax * w, -ay * h), ((1 - ax) * w, -ay * h), ((1 - ax) * w, (1 - ay) * h), (-ax * w, (1 - ay) * h)]
        rot = Matrix.Rotation(math.radians(turn_deg), 3, "Z")
        tilt = Matrix.Rotation(math.radians(tilt_deg), 3, "X")
        start = len(self.verts)
        for x, y in corners:
            local = Vector((x, y, 0.0)) if flat else Vector((x, 0.0, y))
            self.verts.append(Vector(foot) + rot @ (tilt @ local))
        self.faces.append((start, start + 1, start + 2, start + 3))
        self.uvs.append(picture_uvs(self.places, name))

    def crossed(self, name, foot, count=2, turn_deg=0.0, tilt_deg=0.0, anchor=(0.5, 0.0), tilt_way_deg=None):
        """`count` copies of a card about the same upright line, evenly
        turned. A tilt leans each the same way in the world (toward
        `tilt_way_deg`), so the cross stays one stalk."""
        for k in range(count):
            t = turn_deg + 180.0 * k / count
            self.card_leaning(name, foot, t, tilt_deg, tilt_way_deg if tilt_way_deg is not None else turn_deg, anchor)

    def card_leaning(self, name, foot, turn_deg, tilt_deg, tilt_way_deg, anchor=(0.5, 0.0)):
        """A standing card turned `turn_deg`, the whole card leaned
        `tilt_deg` toward the world direction `tilt_way_deg` (about its foot)."""
        w, h = picture_size(name)
        ax, ay = anchor
        corners = [(-ax * w, -ay * h), ((1 - ax) * w, -ay * h), ((1 - ax) * w, (1 - ay) * h), (-ax * w, (1 - ay) * h)]
        rot = Matrix.Rotation(math.radians(turn_deg), 3, "Z")
        way = Matrix.Rotation(math.radians(tilt_way_deg), 3, "Z")
        lean = way @ Matrix.Rotation(math.radians(tilt_deg), 3, "X") @ way.inverted()
        start = len(self.verts)
        for x, y in corners:
            self.verts.append(Vector(foot) + lean @ (rot @ Vector((x, 0.0, y))))
        self.faces.append((start, start + 1, start + 2, start + 3))
        self.uvs.append(picture_uvs(self.places, name))

    def mesh(self, name):
        me = bpy.data.meshes.new(name)
        me.from_pydata([tuple(v) for v in self.verts], [], self.faces)
        me.update()
        for layer_name in ("UVMap", "atlas"):
            layer = me.uv_layers.new(name=layer_name)
            for poly, uvs in zip(me.polygons, self.uvs):
                for loop_index, uv in zip(poly.loop_indices, uvs):
                    layer.data[loop_index].uv = uv
        return me


def top_of(name, foot, tilt_deg=0.0, way_deg=0.0):
    """Where a picture standing at `foot`, leaned `tilt_deg` toward
    `way_deg`, ends (its top edge's middle)."""
    _, h = picture_size(name)
    way = Matrix.Rotation(math.radians(way_deg), 3, "Z")
    lean = way @ Matrix.Rotation(math.radians(tilt_deg), 3, "X") @ way.inverted()
    return Vector(foot) + lean @ Vector((0.0, 0.0, h))


# ---- The kinds ---------------------------------------------------------

T = 1.0 / TEXELS_PER_BLOCK


def build_daisy(b):
    b.crossed("daisy_stem", (0, 0, 0), count=2, turn_deg=20.0)
    head_z = picture_size("daisy_stem")[1]
    # The head: flat, face up, its middle on the stem; its edge seen from
    # the side, the petals' row level with it.
    b.card("daisy_top", (0, 0, head_z), turn_deg=20.0, tilt_deg=8.0, flat=True, anchor=(0.5, 0.5))
    for k in range(2):
        b.card("daisy_side", (0, 0, head_z - 0.5 * T), turn_deg=20.0 + 90.0 * k + 45.0)


def build_buttercup(b):
    b.card("buttercup_fork", (0, 0, 0), turn_deg=0.0)
    b.card("buttercup_trunk", (0, 0, 0), turn_deg=90.0)
    # The fork's tips: its first column (8 texels up) and its last (7 up),
    # 2 texels either side of the middle.
    for x, z in ((-2 * T, 8 * T), (2 * T, 7 * T)):
        foot = (x, 0.0, z - T)
        for k in range(2):
            b.card("buttercup_side", foot, turn_deg=30.0 + 90.0 * k + (15.0 if x > 0 else 0.0))
        b.card("buttercup_top", (x, 0.0, z + 1.5 * T), turn_deg=10.0, flat=True, anchor=(0.5, 0.5))


def build_bellflower(b):
    b.crossed("bell_spike", (0, 0, 0), count=3, turn_deg=0.0, tilt_deg=4.0, tilt_way_deg=200.0)
    b.crossed("bell_spike_small", (0.11, 0.07, 0), count=3, turn_deg=30.0, tilt_deg=10.0, tilt_way_deg=30.0)


def build_seed_head(b):
    def stalk(foot, way, stems, plume, lean1, lean2, nod):
        # Two stem segments, each crossed, bending more at the joint; then
        # the plume, crossed, nodding further.
        b.crossed(stems[0], foot, count=2, turn_deg=way, tilt_deg=lean1, tilt_way_deg=way)
        joint = top_of(stems[0], foot, lean1, way)
        b.crossed(stems[1], joint, count=2, turn_deg=way, tilt_deg=lean2, tilt_way_deg=way)
        neck = top_of(stems[1], joint, lean2, way)
        b.crossed(plume, neck, count=2, turn_deg=way + 45.0, tilt_deg=nod, tilt_way_deg=way)

    stalk((0, 0, 0), 30.0, ("seed_stem", "seed_stem"), "seed_plume", 6.0, 16.0, 34.0)
    stalk((-0.06, 0.05, 0), 210.0, ("seed_stem_short", "seed_stem_short"), "seed_plume_small", 10.0, 20.0, 40.0)


# Name in Blender, file name, builder. The game's model slots follow this
# order (model.h's flowerDaisyModel and on).
KINDS = [
    ("flower_daisy", "flowerDaisy.glb", build_daisy),
    ("flower_buttercup", "flowerButtercup.glb", build_buttercup),
    ("flower_bellflower", "flowerBellflower.glb", build_bellflower),
    ("flower_seed_head", "flowerSeedHead.glb", build_seed_head),
]


# ---- Scene, export, report ----------------------------------------------

def repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.abspath(os.path.join(here, "..", ".."))


def parse_args(argv=None):
    if argv is None:
        argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    return {"export": "--no-export" not in argv}


def fresh_collection():
    old = bpy.data.collections.get(COLLECTION)
    if old is not None:
        for obj in list(old.objects):
            data = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            if data is not None and data.users == 0 and isinstance(data, bpy.types.Mesh):
                bpy.data.meshes.remove(data)
        bpy.data.collections.remove(old)
    col = bpy.data.collections.new(COLLECTION)
    bpy.context.scene.collection.children.link(col)
    return col


def material(img):
    """For looking at in Blender: the atlas, texel for texel, cut out."""
    mat = bpy.data.materials.get("grass_flowers")
    if mat is None:
        mat = bpy.data.materials.new("grass_flowers")
    mat.use_nodes = True
    nodes = mat.node_tree.nodes
    links = mat.node_tree.links
    nodes.clear()
    out = nodes.new("ShaderNodeOutputMaterial")
    bsdf = nodes.new("ShaderNodeBsdfPrincipled")
    tex = nodes.new("ShaderNodeTexImage")
    tex.image = img
    tex.interpolation = "Closest"
    uv = nodes.new("ShaderNodeUVMap")
    uv.uv_map = "atlas"
    links.new(uv.outputs["UV"], tex.inputs["Vector"])
    links.new(tex.outputs["Color"], bsdf.inputs["Base Color"])
    links.new(tex.outputs["Alpha"], bsdf.inputs["Alpha"])
    links.new(bsdf.outputs["BSDF"], out.inputs["Surface"])
    if hasattr(mat, "surface_render_method"):
        mat.surface_render_method = "DITHERED"
    if hasattr(mat, "use_backface_culling"):
        mat.use_backface_culling = False
    mat.diffuse_color = (0.8, 0.8, 0.6, 1.0)
    return mat


def block_object(col, x):
    mesh = bpy.data.meshes.new("m6_block")
    bm = bmesh.new()
    bmesh.ops.create_cube(bm, size=1.0)
    for v in bm.verts:
        v.co.z += 0.5
    bm.to_mesh(mesh)
    bm.free()
    obj = bpy.data.objects.new("m6_block", mesh)
    obj.location = (x, DISPLAY_Y, 0.0)
    obj.display_type = "WIRE"
    col.objects.link(obj)
    return obj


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
    zs = [v.co.z for v in mesh.vertices]
    xs = [v.co.x for v in mesh.vertices]
    ys = [v.co.y for v in mesh.vertices]
    return {
        "quads": sum(1 for p in mesh.polygons if len(p.vertices) == 4),
        "triangles": sum(len(p.vertices) - 2 for p in mesh.polygons),
        "height": round(max(zs), 3),
        "width": (round(max(xs) - min(xs), 3), round(max(ys) - min(ys), 3)),
    }


def main(argv=None):
    opts = parse_args(argv)
    check_pictures()
    if bpy.context.object is not None and bpy.context.object.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")
    root = repo_root()
    places = pack_pictures()
    img = paint_atlas(places)
    atlas_path = os.path.join(root, "resources", "assets", "textures", ATLAS_NAME + ".png")
    info = {"atlas": atlas_path, "kinds": {}}
    if opts["export"]:
        img.filepath_raw = atlas_path
        img.file_format = "PNG"
        img.save()
    mat = material(img)
    col = fresh_collection()
    objects = []
    for i, (name, filename, build) in enumerate(KINDS):
        b = Builder(places)
        build(b)
        me = b.mesh(name)
        me.materials.append(mat)
        obj = bpy.data.objects.new(name, me)
        col.objects.link(obj)
        info["kinds"][name] = report(obj)
        if opts["export"]:
            path = os.path.join(root, "resources", "assets", "models", filename)
            export(obj, path)
            info["kinds"][name]["exported"] = path
        objects.append(obj)
    # In a row off the asset's clumps, for looking at, with a block for scale.
    for i, obj in enumerate(objects):
        obj.location = (0.7 * i, DISPLAY_Y, 0.0)
    block_object(col, -1.0)
    bpy.ops.object.select_all(action="DESELECT")
    print("flowers:", info)
    return info


if __name__ == "__main__":
    main()
