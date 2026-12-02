# Reference for `tlender_tests simnodes` (tests/test_simnodes.c): a .blend with Blender's Brick and Magic textures with
# non-default properties, an Attribute node reading "wetness" and a Color Attribute node reading "Col". Usage:
#   blender -b --factory-startup --python tools/simnodes_blend.py -- tests/data/simnodes/simnodes_v501.blend
# With --check <file>: prints the nodes' properties of a .blend (the exporter's output) and fails on a mismatch.
import sys, bpy

args = sys.argv[sys.argv.index("--") + 1:]
import os
if args and args[0] != "--check": args[0] = os.path.abspath(args[0])

EXPECT = {"brick": {"offset": 0.3, "offset_frequency": 3, "squash": 0.6, "squash_frequency": 4},
          "magic": {"turbulence_depth": 5},
          "attr": {"attribute_name": "wetness"},
          "vcol": {"layer_name": "Col"}}

if args[0] == "--check":
    bpy.ops.wm.open_mainfile(filepath=args[1])
    bad = 0
    for mat in bpy.data.materials:
        if not mat.node_tree:
            continue
        for n in mat.node_tree.nodes:
            key = {"ShaderNodeTexBrick": "brick", "ShaderNodeTexMagic": "magic", "ShaderNodeAttribute": "attr",
                   "ShaderNodeVertexColor": "vcol"}.get(n.bl_idname)
            if not key:
                continue
            for k, v in EXPECT[key].items():
                got = getattr(n, k)
                ok = abs(got - v) < 1e-5 if isinstance(v, float) else got == v
                print("%s.%s = %r %s" % (n.bl_idname, k, got, "ok" if ok else "ERRADO (esperado %r)" % v))
                bad += 0 if ok else 1
    print("simnodes check:", "OK" if bad == 0 else "%d erro(s)" % bad)
    sys.exit(1 if bad else 0)

for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
bpy.ops.mesh.primitive_plane_add(size=2.0)
plane = bpy.context.active_object
mat = bpy.data.materials.new("SimNodes")
mat.use_nodes = True
nt = mat.node_tree
for n in list(nt.nodes):
    nt.nodes.remove(n)
out = nt.nodes.new("ShaderNodeOutputMaterial")
bsdf = nt.nodes.new("ShaderNodeBsdfPrincipled")
brick = nt.nodes.new("ShaderNodeTexBrick")
magic = nt.nodes.new("ShaderNodeTexMagic")
attr = nt.nodes.new("ShaderNodeAttribute")
vcol = nt.nodes.new("ShaderNodeVertexColor")
mix = nt.nodes.new("ShaderNodeMix")
mix.data_type = "RGBA"
brick.offset = 0.3
brick.offset_frequency = 3
brick.squash = 0.6
brick.squash_frequency = 4
brick.inputs["Scale"].default_value = 7.0
brick.inputs["Mortar Size"].default_value = 0.03
magic.turbulence_depth = 5
magic.inputs["Distortion"].default_value = 2.5
attr.attribute_name = "wetness"
vcol.layer_name = "Col"
nt.links.new(brick.outputs["Color"], mix.inputs[6])
nt.links.new(magic.outputs["Color"], mix.inputs[7])
nt.links.new(attr.outputs["Fac"], mix.inputs[0])
nt.links.new(mix.outputs[2], bsdf.inputs["Base Color"])
nt.links.new(vcol.outputs["Alpha"], bsdf.inputs["Roughness"])
nt.links.new(bsdf.outputs[0], out.inputs["Surface"])
plane.data.materials.append(mat)
mat.use_fake_user = True
# only the material (and the plane using it): a small file
bpy.data.libraries.write(args[0], {bpy.context.scene, mat, plane, plane.data}, fake_user=True, compress=False)
print("wrote", args[0])
