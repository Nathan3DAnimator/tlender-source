# A Blender 5.3 file for `tlender_tests shading-motor` (tests/test_shading_motor.c): one material "Motor" with the nodes
# of the shading engine wave (2026-11-14) and non-default values, to check the .blend import and export.
#   blender -b --factory-startup --python tools/motor_blend.py -- tests/data/shading_motor/motor_v503.blend
import sys, bpy

out = sys.argv[sys.argv.index("--") + 1]
mat = bpy.data.materials.new("Motor")
mat.use_nodes = True
nt = mat.node_tree
p = nt.nodes["Principled BSDF"]
p.inputs["Transmission Weight"].default_value = 1.0
p.inputs["Transmission Dispersion Scale"].default_value = 0.75
p.inputs["Transmission Dispersion Abbe Number"].default_value = 35.0
t = nt.nodes.new("ShaderNodeBsdfToon")
t.component = "GLOSSY"
t.inputs["Size"].default_value = 0.25
t.inputs["Smooth"].default_value = 0.125
m = nt.nodes.new("ShaderNodeBsdfMetallic")
m.fresnel_type = "PHYSICAL_CONDUCTOR"
m.distribution = "GGX"
m.inputs["IOR"].default_value = (0.143, 0.374, 1.442)
m.inputs["Extinction"].default_value = (3.983, 2.386, 1.603)
m.inputs["Roughness"].default_value = 0.2
r = nt.nodes.new("ShaderNodeBsdfRefraction")
r.distribution = "GGX"
r.inputs["IOR"].default_value = 1.33
g = nt.nodes.new("ShaderNodeBsdfGlass")
g.inputs["Anisotropy"].default_value = 0.5
g.inputs["Thin Film Thickness"].default_value = 300.0
a1 = nt.nodes.new("ShaderNodeAddShader")
a2 = nt.nodes.new("ShaderNodeAddShader")
a3 = nt.nodes.new("ShaderNodeAddShader")
a4 = nt.nodes.new("ShaderNodeAddShader")
nt.links.new(p.outputs[0], a1.inputs[0])
nt.links.new(t.outputs[0], a1.inputs[1])
nt.links.new(m.outputs[0], a2.inputs[0])
nt.links.new(r.outputs[0], a2.inputs[1])
nt.links.new(a1.outputs[0], a3.inputs[0])
nt.links.new(a2.outputs[0], a3.inputs[1])
nt.links.new(a3.outputs[0], a4.inputs[0])
nt.links.new(g.outputs[0], a4.inputs[1])
nt.links.new(a4.outputs[0], nt.nodes["Material Output"].inputs["Surface"])
bpy.ops.mesh.primitive_uv_sphere_add()
bpy.context.object.data.materials.append(mat)
bpy.ops.wm.save_as_mainfile(filepath=out)
