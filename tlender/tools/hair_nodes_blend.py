# A .blend with the hair shading nodes for the importer's test (tests/test_hairshade.c): a material "HairHuang" with a
# Principled Hair BSDF (Huang, melanin 0.3, roughness 0.45) fed by a Hair Info's Intercept, and "HairT" with a Hair BSDF
# (Transmission) and a Particle Info's Age into an Emission strength.
#   blender -b --factory-startup --python tools/hair_nodes_blend.py -- tests/data/hair/hair_nodes_v501.blend
import sys

import bpy

out = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.mesh.primitive_plane_add()
ob = bpy.context.active_object

m = bpy.data.materials.new("HairHuang")
m.use_nodes = True
nt = m.node_tree
for n in list(nt.nodes):
    nt.nodes.remove(n)
o = nt.nodes.new("ShaderNodeOutputMaterial")
h = nt.nodes.new("ShaderNodeBsdfHairPrincipled")
h.model = "HUANG"
h.parametrization = "MELANIN"
h.inputs["Melanin"].default_value = 0.3
h.inputs["Roughness"].default_value = 0.45
info = nt.nodes.new("ShaderNodeHairInfo")
nt.links.new(info.outputs["Intercept"], h.inputs["Random Color"])
nt.links.new(h.outputs[0], o.inputs["Surface"])
ob.data.materials.append(m)

m2 = bpy.data.materials.new("HairT")
m2.use_nodes = True
nt = m2.node_tree
for n in list(nt.nodes):
    nt.nodes.remove(n)
o = nt.nodes.new("ShaderNodeOutputMaterial")
hb = nt.nodes.new("ShaderNodeBsdfHair")
hb.component = "Transmission"
hb.inputs["Offset"].default_value = 0.1
pi = nt.nodes.new("ShaderNodeParticleInfo")
em = nt.nodes.new("ShaderNodeEmission")
add = nt.nodes.new("ShaderNodeAddShader")
nt.links.new(pi.outputs["Age"], em.inputs["Strength"])
nt.links.new(hb.outputs[0], add.inputs[0])
nt.links.new(em.outputs[0], add.inputs[1])
nt.links.new(add.outputs[0], o.inputs["Surface"])
ob.data.materials.append(m2)

bpy.ops.wm.save_as_mainfile(filepath=out, compress=False)
print("saved", out)
