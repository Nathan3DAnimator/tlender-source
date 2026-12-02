# Reference for `tlender_tests shading-s1` (tests/test_shading_s1.c): a .blend with a Principled BSDF using Random Walk
# (Skin) subsurface, a Subsurface Scattering node (Christensen-Burley) and a 4D Ridged Multifractal Noise Texture with
# non-default inputs (Blender 4.0: a Musgrave Texture instead, the Noise has no types). Usage:
#   blender -b --factory-startup --python tools/s1_blend.py -- tests/data/shading_s1/s1_v501.blend
# With --check <file>: prints the nodes' properties of a .blend (the exporter's output) and fails on a mismatch.
import os, sys, bpy

args = sys.argv[sys.argv.index("--") + 1:]
if args and args[0] != "--check":
    args[0] = os.path.abspath(args[0])
V41 = bpy.app.version >= (4, 1, 0)

EXPECT = {
    "ShaderNodeBsdfPrincipled": {"subsurface_method": "RANDOM_WALK_SKIN", "in:Subsurface Weight": 0.75,
                                 "in:Subsurface Scale": 0.2, "in:Subsurface Anisotropy": 0.3},
    "ShaderNodeSubsurfaceScattering": {"falloff": "BURLEY", "in:Scale": 0.4, "in:IOR": 1.33, "in:Roughness": 0.6},
    "ShaderNodeTexNoise": ({"noise_dimensions": "4D", "noise_type": "RIDGED_MULTIFRACTAL", "normalize": False,
                            "in:W": 1.25, "in:Offset": 0.9, "in:Gain": 1.7, "in:Detail": 3.5}
                           if V41 else {"noise_dimensions": "4D", "in:W": 1.25, "in:Detail": 3.5}),
}


def get(n, k):
    if k.startswith("in:"):
        name = k[3:]
        for s in n.inputs:
            if s.identifier == name:
                return s.default_value
        return None
    return getattr(n, k)


if args[0] == "--check":
    bpy.ops.wm.open_mainfile(filepath=args[1])
    bad = 0
    for mat in bpy.data.materials:
        if not mat.node_tree:
            continue
        for n in mat.node_tree.nodes:
            exp = EXPECT.get(n.bl_idname)
            if not exp:
                continue
            for k, v in exp.items():
                got = get(n, k)
                ok = abs(got - v) < 1e-4 if isinstance(v, float) else got == v
                print("%s.%s = %r %s" % (n.bl_idname, k, got, "ok" if ok else "ERRADO (esperado %r)" % (v,)))
                bad += 0 if ok else 1
    print("ALL OK" if bad == 0 else "%d ERRADOS" % bad)
    sys.exit(0 if bad == 0 else 1)

bpy.ops.wm.read_factory_settings(use_empty=True)
mat = bpy.data.materials.new("S1")
mat.use_nodes = True
nt = mat.node_tree
b = nt.nodes["Principled BSDF"]
b.subsurface_method = "RANDOM_WALK_SKIN"
for s in b.inputs:
    if s.identifier == "Subsurface Weight": s.default_value = 0.75
    if s.identifier == "Subsurface Scale": s.default_value = 0.2
    if s.identifier == "Subsurface Anisotropy": s.default_value = 0.3
    if s.identifier == "Subsurface Radius": s.default_value = (0.9, 0.3, 0.2)
sss = nt.nodes.new("ShaderNodeSubsurfaceScattering")
sss.falloff = "BURLEY"
for s in sss.inputs:  # by identifier: Burley hides some of them
    if s.identifier == "Scale": s.default_value = 0.4
    if s.identifier == "IOR": s.default_value = 1.33
    if s.identifier == "Roughness": s.default_value = 0.6
mix = nt.nodes.new("ShaderNodeMixShader")
nt.links.new(b.outputs[0], mix.inputs[1])
nt.links.new(sss.outputs[0], mix.inputs[2])
nt.links.new(mix.outputs[0], nt.nodes["Material Output"].inputs["Surface"])
noise = nt.nodes.new("ShaderNodeTexNoise")
noise.noise_dimensions = "4D"
for s in noise.inputs:
    if s.identifier == "W": s.default_value = 1.25
    if s.identifier == "Detail": s.default_value = 3.5
if V41:
    noise.noise_type = "RIDGED_MULTIFRACTAL"
    noise.normalize = False
    noise.inputs["Offset"].default_value = 0.9
    noise.inputs["Gain"].default_value = 1.7
else:
    mg = nt.nodes.new("ShaderNodeTexMusgrave")  # what 4.1 turned into the Noise's types
    mg.musgrave_type = "RIDGED_MULTIFRACTAL"
    mg.musgrave_dimensions = "3D"
nt.links.new(noise.outputs["Fac"], mix.inputs[0])
me = bpy.data.meshes.new("M")
me.from_pydata([(0, 0, 0), (1, 0, 0), (0, 1, 0)], [], [(0, 1, 2)])
ob = bpy.data.objects.new("O", me)
ob.data.materials.append(mat)
bpy.context.scene.collection.objects.link(ob)
os.makedirs(os.path.dirname(args[0]), exist_ok=True)
bpy.ops.wm.save_as_mainfile(filepath=args[0])
print("wrote", args[0])
