# Cycles reference of a homogeneous volume in an OpenVDB box (tests/test_smoke.c's render test):
#   blender -b --factory-startup --python tools/cycles_volume_box.py -- tests/data/smoke
# writes volume_box.vdb (a 32^3 box of density 1, voxel 1/16 m) and cycles_volume_box.json: for each case (an absorbing
# volume over a white world, a scattering Principled Volume under the world), the mean of the middle of a 32x32
# orthographic render looking down through the box.
import sys, os, json
import bpy
import openvdb
import numpy as np

argv = sys.argv[sys.argv.index("--") + 1:]
folder = os.path.abspath(argv[0])
os.makedirs(folder, exist_ok=True)
vdb_path = os.path.join(folder, "volume_box.vdb")
g = openvdb.FloatGrid()
g.name = "density"
g.gridClass = openvdb.GridClass.FOG_VOLUME
g.transform = openvdb.createLinearTransform(voxelSize=1.0 / 16.0)
g.copyFromArray(np.ones((32, 32, 32), dtype=np.float32), ijk=(-16, -16, -16))
openvdb.write(vdb_path, grids=[g])

CASES = {
    "absorption": ("ShaderNodeVolumeAbsorption", {"Color": (0.0, 0.0, 0.0, 1.0), "Density": 0.5}),
    "principled": ("ShaderNodeVolumePrincipled", {"Color": (0.8, 0.8, 0.8, 1.0), "Density": 0.5}),
}
result = {"res": 32, "voxel": 1.0 / 16.0}
for name, (idname, inputs) in CASES.items():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.render.engine = 'CYCLES'
    sc.cycles.device = 'CPU'
    sc.cycles.samples = 256
    sc.cycles.use_denoising = False
    sc.render.resolution_x = sc.render.resolution_y = 32
    sc.render.resolution_percentage = 100
    sc.render.filter_size = 1.5
    sc.view_settings.view_transform = 'Standard'
    world = bpy.data.worlds.new("W")
    world.use_nodes = True
    bg = world.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (1, 1, 1, 1)
    bg.inputs["Strength"].default_value = 1.0
    sc.world = world
    vol = bpy.data.volumes.new("Box")
    vol.filepath = vdb_path
    ob = bpy.data.objects.new("Box", vol)
    sc.collection.objects.link(ob)
    mat = bpy.data.materials.new("M")
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        if n.type != 'OUTPUT_MATERIAL':
            nt.nodes.remove(n)
    out = [n for n in nt.nodes if n.type == 'OUTPUT_MATERIAL'][0]
    sh = nt.nodes.new(idname)
    for k, v in inputs.items():
        sh.inputs[k].default_value = v
    nt.links.new(sh.outputs[0], out.inputs["Volume"])
    if idname == "ShaderNodeVolumeAbsorption":  # Cycles builds a volume object from the grids its shader reads
        at = nt.nodes.new("ShaderNodeAttribute")
        at.attribute_name = "density"
        mul = nt.nodes.new("ShaderNodeMath")
        mul.operation = 'MULTIPLY'
        mul.inputs[1].default_value = inputs["Density"]
        nt.links.new(at.outputs["Fac"], mul.inputs[0])
        nt.links.new(mul.outputs[0], sh.inputs["Density"])
    vol.materials.append(mat)
    cam = bpy.data.cameras.new("C")
    cam.type = 'ORTHO'
    cam.ortho_scale = 1.0
    co = bpy.data.objects.new("C", cam)
    co.location = (0, 0, 6)
    sc.collection.objects.link(co)
    sc.camera = co
    png = os.path.join(folder, "_cycles_" + name + ".exr")
    sc.render.image_settings.file_format = 'OPEN_EXR'
    sc.render.filepath = png
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(png)
    px = np.array(img.pixels[:], dtype=np.float32).reshape(32, 32, 4)
    mid = px[8:24, 8:24, :3]
    result[name] = [float(mid[..., c].mean()) for c in range(3)]
    os.remove(png)
    print("CASE", name, result[name])
with open(os.path.join(folder, "cycles_volume_box.json"), "w") as f:
    json.dump(result, f, indent=1)
