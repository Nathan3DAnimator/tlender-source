# Reference for `tlender_tests udim` (tests/test_udim.c): a UDIM image of 4 tiles (1001, 1002, 1011 and 1012, of
# different sizes, a gradient + checker in each) on a grid of unit quads whose UVs are their x, y (one quad per tile,
# plus tile 1003 / 1013 that the image does not have and a strip at u in (-1, 0)), Image Texture (Linear, Repeat, sRGB)
# into an Emission shader, seen from above by an orthographic camera and rendered by Cycles. Writes the tiles as PNGs
# and the linear RGB of every pixel (rows from the top) to a JSON file. Usage:
#   blender -b --factory-startup --python tools/cycles_udim.py -- tests/data/udim [samples]
# Cycles leaves out (magenta) the tiles no triangle's UV center falls in, so every tile gets quads of its own.
import json, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_dir = os.path.abspath(args[0])
samples = int(args[1]) if len(args) > 1 else 256
W, H = 64, 32  # pixels over u in [-1, 3], v in [0, 2]
TILES = {1001: 8, 1002: 4, 1011: 16, 1012: 8}  # tile -> size (square)
BASE = {1001: (0.9, 0.2, 0.1), 1002: (0.1, 0.8, 0.2), 1011: (0.2, 0.3, 0.9), 1012: (0.9, 0.9, 0.2)}

os.makedirs(os.path.join(out_dir, "tex"), exist_ok=True)
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene

# The tiles: a gradient along x times the tile's color, darker in a 2 x 2 checker.
for t, n in TILES.items():
    img = bpy.data.images.new("tile%d" % t, n, n, alpha=False)
    px = []
    for y in range(n):
        for x in range(n):
            g = 0.25 + 0.75 * (x + 0.5) / n
            k = 1.0 if ((2 * x // n) + (2 * y // n)) % 2 == 0 else 0.5
            c = BASE[t]
            px += [c[0] * g * k, c[1] * g * k, c[2] * g * k, 1.0]
    img.pixels = px
    img.filepath_raw = os.path.join(out_dir, "tex", "udim.%d.png" % t)
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)

bpy.ops.image.open(filepath=os.path.join(out_dir, "tex", "udim.1001.png"))
img = [i for i in bpy.data.images if i.source == "TILED"][0]
assert sorted(t.number for t in img.tiles) == sorted(TILES), [t.number for t in img.tiles]
# A tiled image opened in the background has no color space until something loads a tile ("": Cycles then reads the
# bytes as linear); in the app the editors load it at once. Set the one it gets there.
img.colorspace_settings.name = "sRGB"

# Unit quads at x in [-1, 3], y in [0, 2] (UV = x, y), without the ones at x < 0 above y = 1.
verts, faces = [], []
for y in range(2):
    for x in range(-1, 3):
        if x < 0 and y > 0:
            continue
        b = len(verts)
        verts += [(x, y, 0), (x + 1, y, 0), (x + 1, y + 1, 0), (x, y + 1, 0)]
        faces.append((b, b + 1, b + 2, b + 3))
me = bpy.data.meshes.new("Grid")
me.from_pydata(verts, [], faces)
uv = me.uv_layers.new(name="UVMap")
for l in me.loops:
    co = me.vertices[l.vertex_index].co
    uv.data[l.index].uv = (co.x, co.y)
ob = bpy.data.objects.new("Grid", me)
scene.collection.objects.link(ob)

mat = bpy.data.materials.new("Udim")
mat.use_nodes = True
nt = mat.node_tree
nt.nodes.clear()
tex = nt.nodes.new("ShaderNodeTexImage")
tex.image = img
tex.interpolation = "Linear"
tex.extension = "REPEAT"
em = nt.nodes.new("ShaderNodeEmission")
out = nt.nodes.new("ShaderNodeOutputMaterial")
nt.links.new(tex.outputs["Color"], em.inputs["Color"])
nt.links.new(em.outputs["Emission"], out.inputs["Surface"])
me.materials.append(mat)

world = bpy.data.worlds.new("World")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.0
scene.world = world

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cd.ortho_scale = 4.0
co = bpy.data.objects.new("Cam", cd)
co.location = (1.0, 1.0, 5.0)
scene.collection.objects.link(co)
scene.camera = co

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = samples
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0.0
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"
tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_udim.exr")
scene.render.filepath = tmp
bpy.ops.render.render(write_still=True)

res = bpy.data.images.load(tmp)
px = list(res.pixels)  # RGBA, rows from the bottom
rgb = []
for y in range(H - 1, -1, -1):
    for x in range(W):
        i = (y * W + x) * 4
        rgb += [round(px[i], 5), round(px[i + 1], 5), round(px[i + 2], 5)]
with open(os.path.join(out_dir, "cycles_udim.json"), "w") as f:
    json.dump({"blender": bpy.app.version_string, "w": W, "h": H, "samples": samples, "rgb": rgb}, f,
              separators=(",", ":"))
print("wrote", out_dir)
