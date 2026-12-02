# Reference for `tlender_tests simnodes` (tests/test_simnodes.c): Blender's Brick and Magic textures rendered by Cycles
# on the default 2 m plane seen from above by an orthographic camera (2 m wide), the texture's Color through an
# Emission (Texture Coordinate > Object). Writes, per case, the mean RGB of each 4 x 4 pixel block. Usage:
#   blender -b --factory-startup --python tools/cycles_simnodes.py -- tests/data/simnodes/cycles_textures.txt [samples] [res]
import os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
samples = int(args[1]) if len(args) > 1 else 64
W = H = int(args[2]) if len(args) > 2 else 64
BLOCK = 4

CASES = [
    # name, node, properties, inputs
    ("brick_default", "ShaderNodeTexBrick", {}, {}),
    ("brick_custom", "ShaderNodeTexBrick", {"offset": 0.3, "offset_frequency": 3, "squash": 0.6, "squash_frequency": 2},
     {"Scale": 3.0, "Mortar Size": 0.05, "Mortar Smooth": 0.5, "Bias": 0.2, "Brick Width": 0.7, "Row Height": 0.3,
      "Color1": (0.9, 0.3, 0.1, 1.0), "Color2": (0.2, 0.5, 0.8, 1.0), "Mortar": (0.6, 0.6, 0.2, 1.0)}),
    ("magic_default", "ShaderNodeTexMagic", {}, {}),
    ("magic_deep", "ShaderNodeTexMagic", {"turbulence_depth": 5}, {"Scale": 3.0, "Distortion": 2.3}),
    ("magic_flat", "ShaderNodeTexMagic", {"turbulence_depth": 0}, {"Scale": 1.5, "Distortion": 1.0}),
]

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene
bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0, 0, 0))
plane = bpy.context.active_object

world = bpy.data.worlds.new("World")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0, 0, 0, 1)
scene.world = world

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cd.ortho_scale = 2.0
co = bpy.data.objects.new("Cam", cd)
co.location = (0, 0, 3)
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
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"

lines = ["%d %d %d %d" % (len(CASES), W, H, BLOCK)]
for name, idname, props, inputs in CASES:
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    coord = nt.nodes.new("ShaderNodeTexCoord")
    tex = nt.nodes.new(idname)
    emit = nt.nodes.new("ShaderNodeEmission")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    nt.links.new(coord.outputs["Object"], tex.inputs["Vector"])
    nt.links.new(tex.outputs["Color"], emit.inputs["Color"])
    nt.links.new(emit.outputs[0], out.inputs["Surface"])
    for k, v in props.items():
        setattr(tex, k, v)
    for k, v in inputs.items():
        tex.inputs[k].default_value = v
    plane.data.materials.clear()
    plane.data.materials.append(mat)
    tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_simnodes_%s.exr" % name)
    scene.render.filepath = tmp
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(tmp)
    px = list(img.pixels)  # RGBA, rows from the bottom
    lines.append(name)
    for by in range(H // BLOCK):
        row = []
        for bx in range(W // BLOCK):
            s = [0.0, 0.0, 0.0]
            for y in range(BLOCK):
                for x in range(BLOCK):
                    i = ((by * BLOCK + y) * W + bx * BLOCK + x) * 4
                    for c in range(3):
                        s[c] += px[i + c]
            row.append(" ".join("%.5f" % (v / (BLOCK * BLOCK)) for v in s))
        lines.append("  ".join(row))
    print(name, "done")

os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "w") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out_path)
