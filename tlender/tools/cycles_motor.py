# Reference for `tlender_tests shading-motor` (tests/test_shading_motor.c): Cycles 5.3 renders of the shading engine
# wave (2026-11-14): Toon BSDF, Metallic BSDF (F82 and physical conductor), Refraction BSDF, Glass with a thin film,
# the Principled's transmission dispersion and what the Layer Shader stands for (the Principled's coat and sheen, a
# Mix Shader). Scene: Blender's UV sphere (32 x 16, Shade Smooth, radius 1) over a checker floor (z = -1), a sun and a
# dim gray world, seen from above by an orthographic camera. Writes, per case, the mean RGB of each block of pixels
# (rows from the bottom). Usage:
#   blender -b --factory-startup --python tools/cycles_motor.py -- tests/data/shading_motor/cycles_motor.txt [samples] [res]
import math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
SAMPLES = int(args[1]) if len(args) > 1 else 1024
W = H = int(args[2]) if len(args) > 2 else 64
BLOCK = 8
ONLY = os.environ.get("MOTOR_ONLY")  # one case (debugging): printed, the file is not written

GOLD_N = (0.143, 0.374, 1.442)
GOLD_K = (3.983, 2.386, 1.603)

# name: the material (a list of nodes built by build() below)
CASES = [
    "toon_diffuse", "toon_smooth", "toon_glossy", "metal_f82", "metal_phys", "refraction", "glass_film", "dispersion",
    "layer_coat", "layer_sheen", "layer_cover",
]

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene
world = bpy.data.worlds.new("World")
world.use_nodes = True
scene.world = world
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.05, 0.05, 0.05, 1)

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
cd.ortho_scale = 2.4
co = bpy.data.objects.new("Cam", cd)
co.location = (0, 0, 6)
scene.collection.objects.link(co)
scene.camera = co

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.samples = SAMPLES
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.cycles.max_bounces = 12
scene.cycles.diffuse_bounces = scene.cycles.glossy_bounces = scene.cycles.transmission_bounces = 12
scene.cycles.transparent_max_bounces = 12
scene.cycles.caustics_reflective = scene.cycles.caustics_refractive = True
scene.cycles.blur_glossy = 0.0
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"

bpy.ops.mesh.primitive_uv_sphere_add(segments=32, ring_count=16, radius=1.0, location=(0, 0, 0))
sphere = bpy.context.object
bpy.ops.object.shade_smooth()
bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0, 0, -1))
floor = bpy.context.object
floor.scale = (5, 5, 1)
fm = bpy.data.materials.new("Floor")
fm.use_nodes = True
fnt = fm.node_tree
fb = fnt.nodes["Principled BSDF"]
fnt.nodes.remove(fb)
fd = fnt.nodes.new("ShaderNodeBsdfDiffuse")
ck = fnt.nodes.new("ShaderNodeTexChecker")
ck.inputs["Scale"].default_value = 4.0
ck.inputs["Color1"].default_value = (0.8, 0.8, 0.8, 1)
ck.inputs["Color2"].default_value = (0.1, 0.1, 0.1, 1)
tc = fnt.nodes.new("ShaderNodeTexCoord")
fnt.links.new(tc.outputs["Object"], ck.inputs["Vector"])
fnt.links.new(ck.outputs["Color"], fd.inputs["Color"])
fnt.links.new(fd.outputs[0], fnt.nodes["Material Output"].inputs["Surface"])
floor.data.materials.append(fm)

ld = bpy.data.lights.new("Sun", "SUN")
ld.energy = 3.0
ld.angle = math.radians(1.0)
lo = bpy.data.objects.new("Sun", ld)
lo.rotation_euler = (0.0, math.radians(35.0), math.radians(20.0))
scene.collection.objects.link(lo)


def build(name):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    out = nt.nodes["Material Output"]
    for n in list(nt.nodes):
        if n.type != "OUTPUT_MATERIAL":
            nt.nodes.remove(n)
    def link(a, b, i=0):
        nt.links.new(a.outputs[0], b.inputs[i] if isinstance(i, int) else b.inputs[i])
    def toon(comp, color, size, smooth):
        t = nt.nodes.new("ShaderNodeBsdfToon")
        t.component = comp
        t.inputs["Color"].default_value = color + (1,)
        t.inputs["Size"].default_value = size
        t.inputs["Smooth"].default_value = smooth
        return t
    def principled(**kw):
        p = nt.nodes.new("ShaderNodeBsdfPrincipled")
        for k, v in kw.items():
            p.inputs[k].default_value = v + (1,) if isinstance(v, tuple) and len(v) == 3 and k.endswith(("Color", "Tint")) else v
        return p
    if name == "toon_diffuse":
        s = toon("DIFFUSE", (0.8, 0.3, 0.2), 0.5, 0.0)
    elif name == "toon_smooth":
        s = toon("DIFFUSE", (0.3, 0.6, 0.8), 0.3, 0.3)
    elif name == "toon_glossy":
        s = nt.nodes.new("ShaderNodeAddShader")
        link(toon("GLOSSY", (0.9, 0.9, 0.9), 0.2, 0.1), s, 0)
        link(toon("DIFFUSE", (0.2, 0.4, 0.8), 0.5, 0.05), s, 1)
    elif name in ("metal_f82", "metal_phys"):
        s = nt.nodes.new("ShaderNodeBsdfMetallic")
        s.distribution = "MULTI_GGX"
        if name == "metal_f82":
            s.fresnel_type = "F82"
            s.inputs["Base Color"].default_value = (0.9, 0.6, 0.2, 1)
            s.inputs["Edge Tint"].default_value = (1.0, 0.9, 0.6, 1)
            s.inputs["Roughness"].default_value = 0.3
        else:
            s.fresnel_type = "PHYSICAL_CONDUCTOR"
            s.inputs["IOR"].default_value = GOLD_N
            s.inputs["Extinction"].default_value = GOLD_K
            s.inputs["Roughness"].default_value = 0.2
    elif name == "refraction":
        s = nt.nodes.new("ShaderNodeBsdfRefraction")
        s.distribution = "GGX"
        s.inputs["Color"].default_value = (0.9, 0.95, 1.0, 1)
        s.inputs["Roughness"].default_value = 0.05
        s.inputs["IOR"].default_value = 1.45
    elif name == "glass_film":
        s = nt.nodes.new("ShaderNodeBsdfGlass")
        s.distribution = "MULTI_GGX"
        s.inputs["Roughness"].default_value = 0.0
        s.inputs["IOR"].default_value = 1.5
        s.inputs["Thin Film Thickness"].default_value = 400.0
        s.inputs["Thin Film IOR"].default_value = 1.33
    elif name == "dispersion":
        s = principled(**{"Base Color": (1.0, 1.0, 1.0), "Roughness": 0.0, "IOR": 1.5, "Transmission Weight": 1.0,
                          "Transmission Dispersion Scale": 1.0, "Transmission Dispersion Abbe Number": 20.0})
    elif name == "layer_coat":  # Tlender: Layer(Principled black IOR 1.5 rough 0.1, Diffuse)
        s = principled(**{"Base Color": (0.7, 0.2, 0.1), "Roughness": 0.0, "Specular IOR Level": 0.0,
                          "Coat Weight": 1.0, "Coat Roughness": 0.1, "Coat IOR": 1.5})
    elif name == "layer_sheen":  # Tlender: Layer(Sheen white 0.5, Diffuse)
        s = principled(**{"Base Color": (0.2, 0.5, 0.3), "Roughness": 0.0, "Specular IOR Level": 0.0,
                          "Sheen Weight": 1.0, "Sheen Roughness": 0.5, "Sheen Tint": (1.0, 1.0, 1.0)})
    elif name == "layer_cover":  # Tlender: Layer(coverage 0.5, Toon, Diffuse)
        s = nt.nodes.new("ShaderNodeMixShader")
        s.inputs["Fac"].default_value = 0.5
        d = nt.nodes.new("ShaderNodeBsdfDiffuse")
        d.inputs["Color"].default_value = (0.6, 0.6, 0.2, 1)
        link(d, s, 1)
        link(toon("DIFFUSE", (0.2, 0.3, 0.9), 0.4, 0.0), s, 2)
    nt.links.new(s.outputs[0], out.inputs["Surface"])
    return mat


lines = ["%d %d %d %d" % (len(CASES), W, H, BLOCK)]
for name in CASES:
    if ONLY and name != ONLY:
        continue
    sphere.data.materials.clear()
    sphere.data.materials.append(build(name))
    tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_motor_%s.exr" % name)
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
    bpy.data.images.remove(img)
    print(name, "done")

if ONLY:
    print("\n".join(lines))
else:
    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "w") as f:
        f.write("\n".join(lines) + "\n")
