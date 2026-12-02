"""Far grass cards pictured from the game's own curved blades (roadmap M7).

The far grass is a few cards per tall-grass block, baked into the chunks
(grassBushFar.glb). Until M7 they showed the tall-grass sprite, recoloured
to the photographic card bush's mean (grass.wgsl's farGrassColour), which
no longer matched the curved blades that take over from them near the
camera. This script makes new cards from the blades themselves:

- A tuft of curved blades is built the way grass.wgsl's bladeVertex builds
  one (its spread, clumps, heights, leans, Bezier and M2's kinds, read from
  the generated table in resources/shaders/webgpu/grassBladeShapes.wgsl),
  with M1's colours (bladeColour) worked out per vertex, finer than the
  game's segments so the colour steps follow its smoothsteps, and the
  blade's own tint (vs_blade's blade.y) baked in. A green blade's body is
  its near colour: with these cards drawn, the blades no longer ease to
  the photographic bush's cardColour toward the hand-over (bladeColour),
  so near and far are one green.
- Each picture is the tuft seen side on, orthographic (Workbench, flat
  light, the vertex colours), rendered 8 times finer than the picture and
  cut down to PICTURE x PICTURE texels: a texel is opaque where the blades
  cover more than COVER of it, its colour the mean of what covers it, in
  linear light. Clear texels take the nearest opaque colour, so the mips'
  plain averages don't pull in a grey edge. That is the blocks' cut-out
  pixel look, at PICTURE / CARD_SIZE texels a block (25.6).
- Three biomes, the same tufts: green (the plain tall grass), yellow and
  snowy, each from its own sprite's texels as bladeColour takes them, so a
  yellow or snowy tuft's far cards are its own colour (M1).
- VARIANTS tufts each; every card of every tuft picks one by a hash.

The pictures are block textures (src/gameLayer/blocksLoader.cpp's
texturesNames "grassFarCards/<biome><n>"), so they go through the block
texture array with its mips, the sprites' nearest sampler and the PSX
look like any other sprite.

The cards: grassFarCards.glb, CARDS crossed cards CARD_SIZE wide and tall
about the block's middle, one quad each (the loader adds their backs).
The game draws them in the far tuft's faces' place (chunkFaces.wgsl's
faceVertex, u.grassFar.zw), so a chunk needs no rebake to switch.

Run headless, from the repository root:
  Blender -b --factory-startup --python tools/blender/build_far_cards.py -- [--no-export]
      [--blades N] [--suffix NAME]
--blades sets BLADES; --suffix writes the pictures as <biome>NAME<n>.png and
the sheet as grassFarCardsNAME_sheet.png, and leaves grassFarCards.glb
alone (the cards are the same). The thick set (2026-12-01, the user: fuller
far clumps): --blades 32 --suffix Thick. --cards N --model-only writes only
grassFarCards.glb with N cards (2026-12-01: 4, the most the far tuft's 8 faces
hold; the Grass bench's Cards a tuft draws the first 1 to 4).
or in the live connector:
  exec(compile(open(path).read(), path, "exec"), {"__name__": "__mcp__", "__file__": path})
then main(). Writes resources/assets/blocks/grassFarCards/*.png,
resources/assets/models/grassFarCards.glb and a contact sheet of the
pictures, resources/assets/textures/grassFarCards_sheet.png (for looking
at; the game doesn't read it). The tufts and cards are built in the scene
"M7 far cards" (live, the window switches to it).
"""

import math
import os
import random
import re
import sys

import bpy
import bmesh
from mathutils import Vector

SCENE = "M7 far cards"
COLLECTION = "M7 far cards"

PICTURE = 32          # texels a side
SUPERSAMPLE = 8       # render pixels a texel, each way
CARD_SIZE = 1.25      # blocks, wide and tall: 25.6 texels a block
COVER = 0.35          # a texel's share covered by blades to be opaque
CARDS = 3             # crossed cards a tuft, 180 / CARDS degrees apart (--cards)
VARIANTS = 4
BIOMES = ("green", "yellow", "snow")

# A picture's tuft: how many blades and how wide, as the curved tuft
# stands where the cards take over (grass.wgsl's curvedCount: 32 to 20 a
# tuft from 0.62 to 0.72 of the reach, 20 beyond; widen = sqrt(64 / kept)).
# Each card shows a share of the tuft (the three cards are seen together).
BLADES = 16
WIDEN = 1.6
SEGMENTS = 5          # the shape table's finest strip
SUBSTEPS = 4          # colour points between two of its levels
SEED = 7007

# grass.wgsl's constants (linear colours).
CARD_COLOUR = (0.0992, 0.0988, 0.0315)
ROOT_COLOUR = (0.040, 0.052, 0.014)
STRAW = (0.30, 0.235, 0.095)
SEED_HEAD = (0.24, 0.16, 0.10)
SPRITE_MEAN = (0.063, 0.150, 0.048)
CLUMP_SPACING = 0.6
LUMA = (0.2126, 0.7152, 0.0722)

SPRITES = {
    "green": "grass.png",
    "yellow": "yellowGrass.png",
    "snow": "snowGrass.png",
}


# ---- Small vector helpers (game coordinates: x, y up, z) ---------------

def add(a, b): return tuple(x + y for x, y in zip(a, b))
def sub(a, b): return tuple(x - y for x, y in zip(a, b))
def mul(a, s): return tuple(x * s for x in a)
def vmul(a, b): return tuple(x * y for x, y in zip(a, b))
def dot(a, b): return sum(x * y for x, y in zip(a, b))
def mix(a, b, t): return a + (b - a) * t
def vmix(a, b, t): return tuple(mix(x, y, t) for x, y in zip(a, b))


def norm(a):
    n = math.sqrt(dot(a, a))
    return mul(a, 1.0 / n) if n > 1e-12 else a


def smoothstep(e0, e1, x):
    t = min(max((x - e0) / (e1 - e0), 0.0), 1.0)
    return t * t * (3.0 - 2.0 * t)


def to_linear(c):
    return c / 12.92 if c < 0.04045 else ((c + 0.055) / 1.055) ** 2.4


def from_linear(c):
    c = max(c, 0.0)
    return c * 12.92 if c < 0.0031308 else 1.055 * c ** (1.0 / 2.4) - 0.055


# ---- Inputs from the repository -----------------------------------------

def repo_root():
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.abspath(os.path.join(here, "..", ".."))


def read_shape_table(root):
    """grassBladeShapes.wgsl's table, as bladeVertex reads it."""
    text = open(os.path.join(root, "resources", "shaders", "webgpu", "grassBladeShapes.wgsl")).read()

    def const(name):
        return re.search(r"const %s = ([^;]+);" % name, text).group(1)

    def floats(s):
        return [float(v) for v in re.findall(r"-?\d+\.\d+(?:e-?\d+)?", s)]

    kinds = int(const("bladeShapeKinds").rstrip("u"))
    table_text = text[text.index("const bladeShapeTable"):]
    rows = [floats(m) for m in re.findall(r"vec4f\(([^)]*)\)", table_text)]
    return {
        "kinds": kinds,
        "stalk": int(const("bladeShapeStalk").split("u")[0]),
        "head_from": float(const("bladeShapeHeadFrom").split()[0]),
        "share_sum": floats(const("bladeShapeShareSum")),
        "height": floats(const("bladeShapeHeight")),
        "level_start": [int(v) for v in re.findall(r"(\d+)u", const("bladeShapeLevelStart"))],
        "levels": int(const("bladeShapeLevels").rstrip("u")),
        "rows": rows,
    }


def sprite_texels(root, biome):
    """The opaque texels of a tall-grass sprite, linear, as the game loads
    it (the texture pack's over the defaults)."""
    name = SPRITES[biome]
    for folder in (os.path.join(root, "resources", "texturePacks", "ourcraft", "blocks"),
                   os.path.join(root, "resources", "assets", "blocks")):
        path = os.path.join(folder, name)
        if os.path.exists(path):
            break
    img = bpy.data.images.load(path, check_existing=False)
    img.colorspace_settings.name = "sRGB"
    w, h = img.size
    px = list(img.pixels)  # an 8-bit image's bytes / 255, as stored
    out = []
    for i in range(w * h):
        r, g, b, a = px[i * 4:i * 4 + 4]
        if a > 0.5:
            out.append((to_linear(r), to_linear(g), to_linear(b)))
    bpy.data.images.remove(img)
    if not out:
        raise ValueError(path + " has no opaque texels")
    return out


# ---- The tuft, as bladeVertex and bladeColour make it -------------------

class Clumps:
    """bladeClumpAt: the ground cut into cells about the points of a
    jittered grid, CLUMP_SPACING apart, each with its own numbers."""

    def __init__(self, rng):
        self.points = []
        for gz in range(-4, 5):
            for gx in range(-4, 5):
                self.points.append({
                    "centre": ((gx + 0.1 + 0.8 * rng.random()) * CLUMP_SPACING,
                               (gz + 0.1 + 0.8 * rng.random()) * CLUMP_SPACING),
                    "r": [rng.random() for _ in range(4)],
                    "hue": rng.random(),
                    "kind": rng.random(),
                })

    def at(self, p):
        return min(self.points, key=lambda c: (c["centre"][0] - p[0]) ** 2 + (c["centre"][1] - p[1]) ** 2)


def shape_rows(shapes, kind):
    """A kind's levels at SEGMENTS segments: (along, half width, curl
    (forward, drop), twist)."""
    out = []
    for level in range(SEGMENTS + 1):
        row = (kind * shapes["levels"] + shapes["level_start"][SEGMENTS] + level) * 2
        s0, s1 = shapes["rows"][row], shapes["rows"][row + 1]
        out.append((s0[0], s0[1], (s0[2], s0[3]), s1[2]))
    return out


def blade_colours(biome, own, along, dry, stalk, shapes):
    """bladeColour at `along`, before the clump's shift (linear)."""
    green = biome == "green"
    body = own
    root = mul(own, 0.4)
    tip = vmul(own, (1.2, 1.2, 1.1))
    if green:
        shade = min(max(dot(own, LUMA) / dot(SPRITE_MEAN, LUMA), 0.8), 1.2)
        # The near body (blade.z 0): bladeColour keeps it to the hand-over
        # while these cards are drawn.
        body = mul(vmix(CARD_COLOUR, SPRITE_MEAN, 0.5), shade)
        root = ROOT_COLOUR
        tip = vmul(body, (1.3, 1.45, 1.1))
    if dry:
        straw = STRAW if green else vmul(own, (1.12, 1.05, 0.85))
        body, root, tip = straw, mul(straw, 0.45), mul(straw, 1.25)
    colour = vmix(root, body, smoothstep(0.0, 0.4, along))
    colour = vmix(colour, tip, smoothstep(0.45, 1.0, along))
    if stalk:
        straw = STRAW if green else vmul(own, (1.12, 1.05, 0.85))
        stem = vmix(vmix(root, body, smoothstep(0.0, 0.3, along)), straw, 0.35)
        seeds = SEED_HEAD if green else vmul(own, (1.15, 1.0, 0.75))
        hf = shapes["head_from"]
        head = vmix(mul(seeds, 0.8), mul(seeds, 1.2), smoothstep(hf, 1.0, along))
        colour = vmix(stem, head, smoothstep(hf - 0.04, hf + 0.04, along))
    return colour


def build_tuft(rng, shapes, sprites, view_way):
    """The blades of one tuft, seen from `view_way` (xz, from the tuft
    toward the camera). Each blade: a list of levels, each (position,
    side vector, {biome: colour}); the last is the tip."""
    clumps = Clumps(rng)
    # Where the tuft's block sits among the clumps, and its patch.
    cell = (rng.uniform(-0.6, 0.6), rng.uniform(-0.6, 0.6))
    lush = rng.uniform(0.35, 1.0)
    cell_shift = (rng.random(), rng.random())
    across = (-view_way[1], 0.0, view_way[0])
    up = (0.0, 1.0, 0.0)
    blades = []
    for number in range(BLADES):
        r = [rng.random() for _ in range(4)]
        r2 = [rng.random() for _ in range(4)]
        pick = [rng.random() for _ in range(4)]
        spot = tuple(((cell_shift[k] + number * (0.7548776662, 0.5698402910)[k]) % 1.0) - 0.5 for k in range(2))
        jitter = mul(spot, 0.7 + 0.25 * r[0])
        world = add(cell, jitter)
        clump = clumps.at(world)
        pull = mul(sub(clump["centre"], world), mix(0.2, 0.45, r[2]))
        base = (jitter[0] + pull[0], 0.0, jitter[1] + pull[1])

        height = mix(0.45, 0.95, r[3]) * mix(0.7, 1.3, clump["r"][0]) * mix(0.85, 1.0, lush)
        width = 0.042 * mix(0.8, 1.2, r2[0]) * WIDEN

        # M2's kind: half the clump's main kind, the rest by share.
        n = pick[1]
        if pick[0] < 0.5:
            n = clump["kind"] * shapes["share_sum"][shapes["stalk"] - 1]
        kind = 0
        for k in range(shapes["kinds"] - 1):
            if n >= shapes["share_sum"][k]:
                kind = k + 1
        height *= shapes["height"][kind]
        twist_way = -1.0 if pick[3] < 0.5 else 1.0
        stalk = kind == shapes["stalk"]

        # The curve: the tip leans the clump's way, give or take.
        clump_lean = clump["r"][2] * 2 * math.pi + (r2[2] - 0.5) * 1.3
        d = (math.cos(clump_lean), 0.0, math.sin(clump_lean))
        to_tip = add(up, mul(d, mix(0.15, 0.75, r2[3]) * mix(0.6, 1.2, clump["r"][3])))
        size = height
        tip = mul(norm(to_tip), size)
        control = (tip[0] * 0.25, max(tip[1], 0.0) * 0.5 + size * 0.25, tip[2] * 0.25)
        flat = (tip[0], 0.0, tip[2])
        lean_way = norm(flat) if dot(flat, flat) > 1e-8 else d

        # Its width across its lean, turned part of the way to the camera.
        across0 = (-d[2], 0.0, d[0])
        if dot(across0, across) < 0.0:
            across0 = mul(across0, -1.0)
        width_way0 = norm(vmix(across0, across, 0.3))

        dry = rng.random() < mix(0.15, 0.02, lush)
        # Its own texel of each sprite, the same pick in each biome.
        texel_pick = rng.random()
        own = {b: sprites[b][int(texel_pick * len(sprites[b]))] for b in BIOMES}
        # The tint fs_main multiplies a blade by (blade.y), and the clump's
        # shift of colour with the blade's own (bladeColour's last step).
        tint = mix(0.93, 1.07, r2[3]) * mix(0.88, 1.12, clump["r"][1])
        blade_w = (math.floor(r[1] * 1024.0) + 0.5) / 1024.0
        shift = (clump["hue"] - 0.5) * 2.0 + (((blade_w * 37.0) % 1.0) - 0.5) * 0.5
        shift_rgb = (1.0 + 0.12 * shift, 1.0, 1.0 - 0.2 * shift)

        rows = shape_rows(shapes, kind)
        # Levels between the table's, linear as the GPU interpolates them.
        levels = []
        for i in range(SEGMENTS):
            for s in range(SUBSTEPS):
                t = s / SUBSTEPS
                a0, a1 = rows[i], rows[i + 1]
                levels.append((mix(a0[0], a1[0], t), mix(a0[1], a1[1], t),
                               (mix(a0[2][0], a1[2][0], t), mix(a0[2][1], a1[2][1], t)),
                               mix(a0[3], a1[3], t), i, t))
        levels.append(rows[SEGMENTS] + (SEGMENTS - 1, 1.0))

        def corner_point(row):
            a, half, curl, twist = row[0], row[1], row[2], row[3] * twist_way
            on_curve = add(add(mul(control, 2.0 * a * (1.0 - a)), mul(tip, a * a)),
                           mul(sub(mul(lean_way, curl[0]), mul(up, curl[1])), size))
            way = width_way0
            if twist != 0.0:
                facing = (way[2], 0.0, -way[0])
                way = add(mul(way, math.cos(twist)), mul(facing, math.sin(twist)))
            return add(base, on_curve), mul(way, width * 0.5 * half)

        # The table's own levels' corners, so a strip between two of them
        # stays straight (the game's strip has those levels only).
        table_points = [corner_point(row) for row in rows]
        strip = []
        for lv in levels:
            along, i, t = lv[0], lv[4], lv[5]
            (p0, w0), (p1, w1) = table_points[i], table_points[min(i + 1, SEGMENTS)]
            pos = vmix(p0, p1, t)
            side = vmix(w0, w1, t)
            colours = {}
            for b in BIOMES:
                c = blade_colours(b, own[b], along, dry, stalk, shapes)
                colours[b] = tuple(max(x, 0.0) for x in mul(vmul(c, shift_rgb), tint))
            strip.append((pos, side, colours))
        blades.append(strip)
    return blades


# ---- Blender: the meshes, the render ------------------------------------

def to_blender(p):
    """Game (x, y up, z) to Blender (x, y, z up): the glTF exporter's
    inverse, so the model exports back to the game's axes."""
    return Vector((p[0], -p[2], p[1]))


def tuft_mesh(name, blades):
    """The blades as strips, a colour attribute per biome."""
    bm = bmesh.new()
    layers = {b: bm.verts.layers.float_color.new(b) for b in BIOMES}
    for strip in blades:
        prev = None
        for k, (pos, side, colours) in enumerate(strip):
            last = k == len(strip) - 1
            if last:
                pts = [pos]
            else:
                pts = [sub(pos, side), add(pos, side)]
            verts = []
            for p in pts:
                v = bm.verts.new(to_blender(p))
                for b in BIOMES:
                    v[layers[b]] = (*colours[b], 1.0)
                verts.append(v)
            if prev is not None:
                if len(verts) == 2:
                    bm.faces.new((prev[0], prev[1], verts[1], verts[0]))
                else:
                    bm.faces.new((prev[0], prev[1], verts[0]))
            prev = verts
    me = bpy.data.meshes.new(name)
    bm.to_mesh(me)
    bm.free()
    return me


def scene_for_render():
    """Live: a scene of its own, shown in the window. Headless: the
    factory startup's scene, emptied."""
    if bpy.app.background:
        scene = bpy.context.scene
        for obj in list(scene.objects):
            bpy.data.objects.remove(obj, do_unlink=True)
    else:
        scene = bpy.data.scenes.get(SCENE) or bpy.data.scenes.new(SCENE)
        if bpy.context.window is not None:
            bpy.context.window.scene = scene
    old = bpy.data.collections.get(COLLECTION)
    if old is not None:
        for obj in list(old.objects):
            data = obj.data
            bpy.data.objects.remove(obj, do_unlink=True)
            if isinstance(data, (bpy.types.Mesh, bpy.types.Camera)) and data.users == 0:
                (bpy.data.meshes if isinstance(data, bpy.types.Mesh) else bpy.data.cameras).remove(data)
        bpy.data.collections.remove(old)
    col = bpy.data.collections.new(COLLECTION)
    scene.collection.children.link(col)

    r = scene.render
    r.engine = "BLENDER_WORKBENCH"
    r.resolution_x = r.resolution_y = PICTURE * SUPERSAMPLE
    r.resolution_percentage = 100
    r.pixel_aspect_x = r.pixel_aspect_y = 1.0
    r.film_transparent = True
    r.image_settings.file_format = "OPEN_EXR"
    r.image_settings.color_mode = "RGBA"
    r.image_settings.color_depth = "32"
    shading = scene.display.shading
    shading.light = "FLAT"
    shading.color_type = "VERTEX"
    shading.show_object_outline = False
    shading.show_cavity = False
    shading.show_shadows = False
    shading.show_xray = False
    shading.use_dof = False
    scene.display.render_aa = "OFF"
    scene.view_settings.view_transform = "Standard"
    scene.view_settings.look = "None"
    scene.view_settings.exposure = 0.0
    scene.view_settings.gamma = 1.0
    return scene, col


def camera(scene, col):
    cam_data = bpy.data.cameras.new("m7_card_camera")
    cam_data.type = "ORTHO"
    cam_data.ortho_scale = CARD_SIZE
    cam_data.clip_start = 0.01
    cam_data.clip_end = 20.0
    cam = bpy.data.objects.new("m7_card_camera", cam_data)
    col.objects.link(cam)
    scene.camera = cam
    return cam


def render_coverage(scene, path):
    """Render the scene; the picture's pixels as linear RGBA rows from the
    bottom."""
    scene.render.filepath = path
    bpy.ops.render.render(write_still=True, scene=scene.name)
    img = bpy.data.images.load(path, check_existing=False)  # an EXR loads as scene linear
    px = list(img.pixels)
    size = img.size[0]
    bpy.data.images.remove(img)
    return px, size


def cut_down(px, size):
    """SUPERSAMPLE x SUPERSAMPLE render pixels to a texel: opaque past
    COVER, its colour the mean of the covered pixels (linear). Returns
    rows from the bottom: (r, g, b, a) linear, a 0 or 1."""
    out = []
    s = SUPERSAMPLE
    for ty in range(PICTURE):
        for tx in range(PICTURE):
            cov = 0.0
            col = [0.0, 0.0, 0.0]
            for y in range(ty * s, ty * s + s):
                for x in range(tx * s, tx * s + s):
                    i = (y * size + x) * 4
                    a = px[i + 3]
                    if a > 0.0:
                        cov += a
                        # Workbench writes premultiplied colour.
                        col[0] += px[i]
                        col[1] += px[i + 1]
                        col[2] += px[i + 2]
            share = cov / (s * s)
            if share > COVER:
                out.append((col[0] / cov, col[1] / cov, col[2] / cov, 1.0))
            else:
                out.append(None)
    # Clear texels take the nearest opaque texel's colour.
    filled = list(out)
    for _ in range(PICTURE):
        changed = False
        nxt = list(filled)
        for i, c in enumerate(filled):
            if c is not None:
                continue
            x, y = i % PICTURE, i // PICTURE
            near = [filled[(y + dy) * PICTURE + x + dx] for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1))
                    if 0 <= x + dx < PICTURE and 0 <= y + dy < PICTURE and filled[(y + dy) * PICTURE + x + dx]]
            if near:
                nxt[i] = tuple(sum(n[k] for n in near) / len(near) for k in range(3)) + (0.0,)
                changed = True
        filled = nxt
        if not changed:
            break
    return [c if c is not None else (0.0, 0.0, 0.0, 0.0) for c in filled]


def save_picture(texels, path, width=PICTURE, height=PICTURE):
    """Linear texels (rows from the bottom) to an sRGB PNG."""
    img = bpy.data.images.new("m7_picture", width, height, alpha=True)
    img.colorspace_settings.name = "sRGB"
    flat = []
    for r, g, b, a in texels:
        # Image pixels are stored as written to the PNG (sRGB bytes / 255).
        flat += [round(from_linear(r) * 255) / 255, round(from_linear(g) * 255) / 255,
                 round(from_linear(b) * 255) / 255, a]
    img.pixels = flat
    img.alpha_mode = "STRAIGHT"
    os.makedirs(os.path.dirname(path), exist_ok=True)
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)


def cards_mesh():
    """CARDS crossed cards about the block's middle, each one quad
    CARD_SIZE wide and tall on the ground, its picture's UVs (0..1,
    Blender's: v up)."""
    me = bpy.data.meshes.new("grassFarCards")
    verts, faces, uvs = [], [], []
    h = CARD_SIZE * 0.5
    # 180 degrees shared out; with five (2026-12-01) every other one first,
    # so the game's Cards a tuft (the first 3 or 4 of them) stay spread.
    turn = 180.0 / CARDS
    order = list(range(0, CARDS, 2)) + list(range(1, CARDS, 2))
    for k in order:
        a = math.radians(turn * k)
        along = Vector((math.cos(a), math.sin(a), 0.0))
        start = len(verts)
        for (s, z, uv) in ((-h, 0.0, (0.0, 0.0)), (h, 0.0, (1.0, 0.0)),
                           (h, CARD_SIZE, (1.0, 1.0)), (-h, CARD_SIZE, (0.0, 1.0))):
            verts.append(along * s + Vector((0.0, 0.0, z)))
            uvs.append(uv)
        faces.append((start, start + 1, start + 2, start + 3))
    me.from_pydata([tuple(v) for v in verts], [], faces)
    me.update()
    for layer_name in ("UVMap", "atlas"):
        layer = me.uv_layers.new(name=layer_name)
        for poly in me.polygons:
            for li in poly.loop_indices:
                layer.data[li].uv = uvs[me.loops[li].vertex_index]
    return me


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


def parse_args(argv=None):
    if argv is None:
        argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    opts = {"export": "--no-export" not in argv, "blades": BLADES, "suffix": "",
            "cards": CARDS, "model_only": "--model-only" in argv}
    if "--cards" in argv:
        opts["cards"] = int(argv[argv.index("--cards") + 1])
    if "--blades" in argv:
        opts["blades"] = int(argv[argv.index("--blades") + 1])
    if "--suffix" in argv:
        opts["suffix"] = argv[argv.index("--suffix") + 1]
    return opts


def main(argv=None):
    global BLADES, CARDS
    opts = parse_args(argv)
    BLADES = opts["blades"]
    CARDS = opts["cards"]
    suffix = opts["suffix"]
    root = repo_root()
    if opts["model_only"]:
        # Only the cards' model (--cards N --model-only), no pictures.
        scene, col = scene_for_render()
        cards = bpy.data.objects.new("grassFarCards", cards_mesh())
        col.objects.link(cards)
        path = os.path.join(root, "resources", "assets", "models", "grassFarCards.glb")
        export(cards, path)
        print("far cards: %d cards, %s" % (CARDS, path))
        return {"model": path}
    if bpy.context.object is not None and bpy.context.object.mode != "OBJECT":
        bpy.ops.object.mode_set(mode="OBJECT")
    shapes = read_shape_table(root)
    sprites = {b: sprite_texels(root, b) for b in BIOMES}
    scene, col = scene_for_render()
    cam = camera(scene, col)
    # The camera looks along +y (Blender) from -y: the game's view_way is
    # toward the camera, game +z.
    cam.location = (0.0, -5.0, CARD_SIZE * 0.5)
    cam.rotation_euler = (math.radians(90.0), 0.0, 0.0)

    rng = random.Random(SEED)
    out_dir = os.path.join(root, "resources", "assets", "blocks", "grassFarCards")
    tmp = bpy.app.tempdir or "/tmp"
    pictures = {}
    info = {"pictures": [], "texels_per_block": round(PICTURE / CARD_SIZE, 2)}
    tufts = []
    for v in range(VARIANTS):
        blades = build_tuft(rng, shapes, sprites, (0.0, 1.0))
        me = tuft_mesh("m7_tuft_%d" % v, blades)
        obj = bpy.data.objects.new("m7_tuft_%d" % v, me)
        col.objects.link(obj)
        tufts.append(obj)
    for v, obj in enumerate(tufts):
        for other in tufts:
            other.hide_render = other is not obj
        for b in BIOMES:
            attrs = obj.data.color_attributes
            attrs.active_color_name = b
            attrs.render_color_index = list(attrs.keys()).index(b)
            px, size = render_coverage(scene, os.path.join(tmp, "m7_%s%d.exr" % (b, v)))
            texels = cut_down(px, size)
            pictures[(b, v)] = texels
            opaque = sum(1 for t in texels if t[3] > 0)
            info["pictures"].append({"name": "%s%s%d" % (b, suffix, v), "opaque": opaque})
            if opts["export"]:
                save_picture(texels, os.path.join(out_dir, "%s%s%d.png" % (b, suffix, v)))

    # A contact sheet: biomes in rows, variants across, a texel's gap.
    gap = 2
    sw, sh = VARIANTS * (PICTURE + gap) + gap, len(BIOMES) * (PICTURE + gap) + gap
    sheet = [(0.02, 0.03, 0.04, 1.0)] * (sw * sh)
    for bi, b in enumerate(BIOMES):
        for v in range(VARIANTS):
            ox = gap + v * (PICTURE + gap)
            oy = gap + (len(BIOMES) - 1 - bi) * (PICTURE + gap)
            for i, t in enumerate(pictures[(b, v)]):
                if t[3] > 0:
                    sheet[(oy + i // PICTURE) * sw + ox + i % PICTURE] = t
    if opts["export"]:
        save_picture(sheet, os.path.join(root, "resources", "assets", "textures",
                                         "grassFarCards%s_sheet.png" % suffix), sw, sh)

    # Show them: the tufts in a row, and the cards beside them with the
    # first green picture on.
    for v, obj in enumerate(tufts):
        obj.hide_render = False
        obj.location = (2.0 * v, 0.0, 0.0)
    cards = bpy.data.objects.new("grassFarCards", cards_mesh())
    col.objects.link(cards)
    cards.location = (-2.5, 0.0, 0.0)
    if opts["export"] and not suffix:
        cards.location = (0.0, 0.0, 0.0)
        export(cards, os.path.join(root, "resources", "assets", "models", "grassFarCards.glb"))
        cards.location = (-2.5, 0.0, 0.0)
        info["model"] = "resources/assets/models/grassFarCards.glb"
    cam.location = (0.0, -5.0, CARD_SIZE * 0.5)
    print("far cards:", info)
    return info


if __name__ == "__main__":
    main()
