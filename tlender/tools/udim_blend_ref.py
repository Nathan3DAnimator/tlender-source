# .blend files with a UDIM image for `tlender_tests udim` (tests/test_udim.c): a plane whose material reads the tiles of
# tests/data/udim/tex (made by tools/cycles_udim.py) through an Image Texture, the tiles labeled, saved twice: with the
# image as files (a relative "//tex/udim.<UDIM>.png") and with the tiles packed. Run in each Blender to test:
#   blender -b --factory-startup --python tools/udim_blend_ref.py -- tests/data/udim
# Writes udim_v<NNN>.blend and udim_packed_v<NNN>.blend next to the textures.
import os, sys, bpy

out_dir = os.path.abspath(sys.argv[sys.argv.index("--") + 1])
ver = "%d%02d" % bpy.app.version[:2]
for o in list(bpy.data.objects):
    bpy.data.objects.remove(o)
bpy.ops.image.open(filepath=os.path.join(out_dir, "tex", "udim.1001.png"))
img = [i for i in bpy.data.images if i.source == "TILED"][0]
img.name = "Pele UDIM"
labels = {1001: "Corpo", 1012: "Rosto"}
for t in img.tiles:
    if t.number in labels:
        t.label = labels[t.number]
img.tiles.active_index = 2
bpy.ops.mesh.primitive_plane_add()
ob = bpy.context.object
mat = bpy.data.materials.new("Udim")
mat.use_nodes = True
tex = mat.node_tree.nodes.new("ShaderNodeTexImage")
tex.image = img
mat.node_tree.links.new(tex.outputs["Color"], mat.node_tree.nodes["Principled BSDF"].inputs["Base Color"])
ob.data.materials.append(mat)
# Only the scene and what it uses (a library file, as small as the data), image paths relative to the file
path = os.path.join(out_dir, "udim_v%s.blend" % ver)
bpy.data.libraries.write(path, {bpy.context.scene}, path_remap="RELATIVE_ALL", compress=False)
img.pack()
bpy.data.libraries.write(os.path.join(out_dir, "udim_packed_v%s.blend" % ver), {bpy.context.scene}, compress=False)
print("wrote", path, img.filepath, [(t.number, t.label) for t in img.tiles])
