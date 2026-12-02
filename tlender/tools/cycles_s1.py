# Reference for `tlender_tests shading-s1` (tests/test_shading_s1.c): Cycles 5.1 renders of
#   - subsurface scattering: Blender's UV sphere (32 x 16, Shade Smooth) with a Principled BSDF or the Subsurface
#     Scattering node, a sun (front or behind the sphere) and a dim gray world, seen from above by an orthographic camera;
#   - the Noise Texture in 1D to 4D and its five types: the default 2 m plane seen from above, the texture's Color through
#     an Emission (Texture Coordinate > Object; 1D reads W from the X coordinate).
# Writes, per case, the mean RGB of each block of pixels (rows from the bottom). Usage:
#   blender -b --factory-startup --python tools/cycles_s1.py -- tests/data/shading_s1/cycles_s1.txt [sss samples] [res]
import math, os, sys, tempfile, bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_path = args[0]
SSS_SAMPLES = int(args[1]) if len(args) > 1 else 1024
W = H = int(args[2]) if len(args) > 2 else 64
BLOCK = 8
# S1_NOISE_ONLY=1: keeps the subsurface cases already in the file and renders only the noise ones
NOISE_ONLY = os.environ.get("S1_NOISE_ONLY") == "1"

# name, kind, settings
SSS = [
    # Principled: base color, sss weight, radius, scale, method, roughness, ior, anisotropy, sun from below
    ("sss_rw", dict(color=(0.8, 0.35, 0.25), weight=1.0, radius=(1.0, 0.2, 0.1), scale=0.25, method="RANDOM_WALK")),
    ("sss_skin", dict(color=(0.8, 0.35, 0.25), weight=1.0, radius=(1.0, 0.2, 0.1), scale=0.25, method="RANDOM_WALK_SKIN",
                      sss_ior=1.4)),
    ("sss_half", dict(color=(0.3, 0.6, 0.8), weight=0.5, radius=(0.5, 0.5, 1.0), scale=0.4, method="RANDOM_WALK",
                      roughness=0.2)),
    ("sss_aniso", dict(color=(0.7, 0.7, 0.5), weight=1.0, radius=(1.0, 1.0, 1.0), scale=0.3, method="RANDOM_WALK",
                       anisotropy=0.8)),
    ("sss_back", dict(color=(0.9, 0.5, 0.3), weight=1.0, radius=(1.0, 0.4, 0.2), scale=1.0, method="RANDOM_WALK",
                      back=True)),
    ("sss_node", dict(node=True, color=(0.4, 0.8, 0.3), radius=(1.0, 0.6, 0.3), scale=0.3, method="RANDOM_WALK", ior=1.33,
                      roughness=1.0)),
]
NOISE = [
    # dims, type, normalize, inputs
    ("noise_3d_fbm", "3D", "FBM", True, {"Scale": 3.0, "Detail": 2.5, "Roughness": 0.6}),
    ("noise_1d", "1D", "FBM", True, {"Scale": 4.0, "Detail": 3.0}),
    ("noise_2d", "2D", "FBM", True, {"Scale": 3.0, "Detail": 1.5, "Distortion": 0.7}),
    ("noise_4d", "4D", "FBM", True, {"W": 1.3, "Scale": 2.5, "Detail": 2.0, "Distortion": 0.3}),
    ("noise_4d_raw", "4D", "FBM", False, {"W": -0.7, "Scale": 2.0, "Detail": 4.0, "Lacunarity": 2.5}),
    ("noise_multi", "3D", "MULTIFRACTAL", True, {"Scale": 2.0, "Detail": 3.5, "Roughness": 0.4}),
    ("noise_ridged", "4D", "RIDGED_MULTIFRACTAL", True, {"W": 0.4, "Scale": 2.0, "Detail": 3.0, "Offset": 1.0, "Gain": 2.0}),
    ("noise_hybrid", "2D", "HYBRID_MULTIFRACTAL", True, {"Scale": 2.0, "Detail": 2.7, "Offset": 0.6, "Gain": 1.2,
                                                        "Roughness": 0.45}),
    ("noise_hetero", "3D", "HETERO_TERRAIN", True, {"Scale": 2.0, "Detail": 2.2, "Offset": 0.3, "Roughness": 0.5}),
]

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
scene = bpy.context.scene
world = bpy.data.worlds.new("World")
world.use_nodes = True
scene.world = world
bg = world.node_tree.nodes["Background"]

cd = bpy.data.cameras.new("Cam")
cd.type = "ORTHO"
co = bpy.data.objects.new("Cam", cd)
co.location = (0, 0, 6)
scene.collection.objects.link(co)
scene.camera = co

scene.render.engine = "CYCLES"
scene.cycles.device = "CPU"
scene.cycles.use_adaptive_sampling = False
scene.cycles.use_denoising = False
scene.cycles.pixel_filter_type = "BOX"
scene.cycles.filter_width = 1.0
scene.cycles.max_bounces = 12
scene.render.resolution_x = W
scene.render.resolution_y = H
scene.render.resolution_percentage = 100
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.render.image_settings.file_format = "OPEN_EXR"
scene.render.image_settings.color_depth = "32"

lines = ["%d %d %d %d" % (len(SSS) + len(NOISE), W, H, BLOCK)]
if NOISE_ONLY:  # the header and the SSS cases (1 name + H / BLOCK rows each) of the existing file
    with open(out_path) as f:
        lines = f.read().splitlines()[: 1 + len(SSS) * (1 + H // BLOCK)]


def render_blocks(name):
    tmp = os.path.join(tempfile.gettempdir(), "tlender_cycles_s1_%s.exr" % name)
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


# --- Subsurface scattering on a sphere ---
bpy.ops.mesh.primitive_uv_sphere_add(segments=32, ring_count=16, radius=1.0, location=(0, 0, 0))
sphere = bpy.context.object
bpy.ops.object.shade_smooth()
ld = bpy.data.lights.new("Sun", "SUN")
ld.energy = 3.0
ld.angle = math.radians(1.0)
lo = bpy.data.objects.new("Sun", ld)
scene.collection.objects.link(lo)
bg.inputs["Color"].default_value = (0.05, 0.05, 0.05, 1)
cd.ortho_scale = 2.4
scene.cycles.samples = SSS_SAMPLES
for name, st in ([] if NOISE_ONLY else SSS):
    lo.rotation_euler = (0.0, math.radians(160.0 if st.get("back") else 35.0), math.radians(20.0))
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    out = nt.nodes["Material Output"]
    if st.get("node"):
        for n in list(nt.nodes):
            if n.type != "OUTPUT_MATERIAL":
                nt.nodes.remove(n)
        n = nt.nodes.new("ShaderNodeSubsurfaceScattering")
        n.falloff = st["method"]
        n.inputs["Color"].default_value = st["color"] + (1.0,)
        n.inputs["Radius"].default_value = st["radius"]
        n.inputs["Scale"].default_value = st["scale"]
        n.inputs["IOR"].default_value = st.get("ior", 1.4)
        n.inputs["Roughness"].default_value = st.get("roughness", 1.0)
        n.inputs["Anisotropy"].default_value = st.get("anisotropy", 0.0)
        nt.links.new(n.outputs[0], out.inputs["Surface"])
    else:
        b = nt.nodes["Principled BSDF"]
        b.subsurface_method = st["method"]
        b.inputs["Base Color"].default_value = st["color"] + (1.0,)
        b.inputs["Roughness"].default_value = st.get("roughness", 0.5)
        b.inputs["IOR"].default_value = st.get("ior", 1.5)
        b.inputs["Subsurface Weight"].default_value = st["weight"]
        b.inputs["Subsurface Radius"].default_value = st["radius"]
        b.inputs["Subsurface Scale"].default_value = st["scale"]
        for s in b.inputs:  # by identifier (its name may be "IOR" inside the panel)
            if s.identifier == "Subsurface IOR":
                s.default_value = st.get("sss_ior", 1.4)
        b.inputs["Subsurface Anisotropy"].default_value = st.get("anisotropy", 0.0)
    sphere.data.materials.clear()
    sphere.data.materials.append(mat)
    render_blocks(name)
bpy.data.objects.remove(sphere)
bpy.data.objects.remove(lo)

# --- Noise Texture on a plane ---
bpy.ops.mesh.primitive_plane_add(size=2.0, location=(0, 0, 0))
plane = bpy.context.active_object
bg.inputs["Color"].default_value = (0, 0, 0, 1)
cd.ortho_scale = 2.0
scene.cycles.samples = 16
for name, dims, ntype, normalize, inputs in NOISE:
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    coord = nt.nodes.new("ShaderNodeTexCoord")
    tex = nt.nodes.new("ShaderNodeTexNoise")
    emit = nt.nodes.new("ShaderNodeEmission")
    out = nt.nodes.new("ShaderNodeOutputMaterial")
    tex.noise_dimensions = dims
    tex.noise_type = ntype
    tex.normalize = normalize
    if dims != "1D":
        nt.links.new(coord.outputs["Object"], tex.inputs["Vector"])
    if dims == "1D":
        sep = nt.nodes.new("ShaderNodeSeparateXYZ")
        nt.links.new(coord.outputs["Object"], sep.inputs[0])
        nt.links.new(sep.outputs["X"], tex.inputs["W"])
    if ntype == "FBM" and normalize:
        nt.links.new(tex.outputs["Color"], emit.inputs["Color"])
    else:  # raw values go below 0 and Cycles does not clamp a negative emission (the Tlender does): x 0.25 + 0.5
        ma = nt.nodes.new("ShaderNodeVectorMath")
        ma.operation = "MULTIPLY_ADD"
        ma.inputs[1].default_value = (0.25, 0.25, 0.25)
        ma.inputs[2].default_value = (0.5, 0.5, 0.5)
        nt.links.new(tex.outputs["Color"], ma.inputs[0])
        nt.links.new(ma.outputs[0], emit.inputs["Color"])
    nt.links.new(emit.outputs[0], out.inputs["Surface"])
    for k, v in inputs.items():
        tex.inputs[k].default_value = v
    plane.data.materials.clear()
    plane.data.materials.append(mat)
    render_blocks(name)

os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "w") as f:
    f.write("\n".join(lines) + "\n")
print("wrote", out_path)
