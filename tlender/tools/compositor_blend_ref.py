# Writes a .blend with a compositing tree and a text dump of what Blender sees in it, for the Tlender's importer test
# (tests/test_compositor.c): nodes (idname, name, location, the inputs' identifiers and values), links and the
# Compositing option.
#
#   blender -b --factory-startup --python tools/compositor_blend_ref.py -- tests/data/compositor/comp_v501
#
# writes comp_v501.blend and comp_v501.txt. Blender 5.x keeps the compositing tree as a node group
# (scene.compositing_node_group) and the menus as sockets; 4.x the embedded scene.node_tree with "Use Nodes".
import bpy
import sys
import math

out = sys.argv[sys.argv.index("--") + 1]
scene = bpy.context.scene
v5 = bpy.app.version >= (5, 0, 0)

if v5:
    tree = bpy.data.node_groups.new("Compositing Nodetree", "CompositorNodeTree")
    scene.compositing_node_group = tree
    tree.interface.new_socket("Image", in_out='OUTPUT', socket_type='NodeSocketColor')
else:
    scene.use_nodes = True
    tree = scene.node_tree
    for n in list(tree.nodes):
        tree.nodes.remove(n)
scene.render.use_compositing = True


def node(idname, name, x, y):
    n = tree.nodes.new(idname)
    n.name = name
    n.location = (x, y)
    return n


def set_in(n, ident, value):
    for s in n.inputs:
        if s.identifier == ident:
            s.default_value = value
            return
    raise RuntimeError("no input %s on %s" % (ident, n.bl_idname))


rl = node("CompositorNodeRLayers", "Render Layers", -600, 300)
glare = node("CompositorNodeGlare", "Glare", -300, 300)
balance = node("CompositorNodeColorBalance", "Color Balance", 0, 300)
blur = node("CompositorNodeBlur", "Blur", 250, 300)
curves = node("CompositorNodeCurveRGB", "RGB Curves", 250, 0)
math_n = node("ShaderNodeMath" if bpy.app.version >= (4, 5, 0) else "CompositorNodeMath", "Math", -300, 0)
defocus = node("CompositorNodeDefocus", "Defocus", 500, 300)
viewer = node("CompositorNodeViewer", "Viewer", 750, 0)
lens = node("CompositorNodeLensdist", "Lens Distortion", 500, -200)
if v5:
    out_n = node("NodeGroupOutput", "Group Output", 750, 300)
else:
    out_n = node("CompositorNodeComposite", "Composite", 750, 300)

if v5:
    set_in(glare, "Type", "Bloom")
    set_in(glare, "Highlights Threshold", 0.7)
    set_in(glare, "Strength", 0.6)
    set_in(glare, "Size", 0.4)
    set_in(balance, "Type", "Offset/Power/Slope (ASC-CDL)")
    set_in(balance, "Base Slope", 1.2)
    set_in(balance, "Color Power", (1.0, 0.9, 1.1, 1.0))
    set_in(blur, "Size", (6.0, 4.0))
    set_in(blur, "Type", "Cubic")
    set_in(lens, "Type", "Horizontal")
    set_in(lens, "Dispersion", 0.2)
else:
    glare.glare_type = 'FOG_GLOW'
    balance.correction_method = 'OFFSET_POWER_SLOPE'
    blur.size_x = 6
    blur.size_y = 4
set_in(math_n, "Value_001", 0.25)
math_n.operation = 'MULTIPLY'
set_in(curves, "Fac", 0.8)
curves.mapping.curves[3].points.new(0.4, 0.55)
curves.mapping.update()
defocus.bokeh = 'HEXAGON'
defocus.f_stop = 4.0
defocus.blur_max = 24.0
defocus.use_zbuffer = True
defocus.z_scale = 2.0

L = tree.links
L.new(rl.outputs["Image"], glare.inputs[0])
L.new(glare.outputs["Image"], balance.inputs["Image"])
L.new(balance.outputs["Image"], blur.inputs["Image"])
L.new(blur.outputs["Image"], defocus.inputs["Image"])
L.new(rl.outputs["Alpha"], math_n.inputs[0])
L.new(math_n.outputs[0], defocus.inputs["Z"])
L.new(defocus.outputs["Image"], out_n.inputs[0])
L.new(balance.outputs["Image"], curves.inputs["Image"])
L.new(curves.outputs["Image"], lens.inputs["Image"])
L.new(lens.outputs["Image"], viewer.inputs[0])

bpy.ops.wm.save_as_mainfile(filepath=out + ".blend", compress=True)


def value_text(s):
    if not hasattr(s, "default_value"):
        return None
    v = s.default_value
    if isinstance(v, str):  # a menu (its value is checked by the test)
        return "menu " + v
    try:
        return " ".join("%.6g" % float(x) for x in v)
    except TypeError:
        return "%.6g" % float(v)


with open(out + ".txt", "w", encoding="utf-8") as f:
    f.write("version %d %d\n" % (bpy.app.version[0], bpy.app.version[1]))
    f.write("use_compositing %d\n" % (1 if scene.render.use_compositing else 0))
    f.write("nodes %d\n" % len(tree.nodes))
    for n in tree.nodes:
        f.write("node %s %s\n" % (n.bl_idname, n.name))
        for s in n.inputs:
            t = value_text(s)
            if t is not None and not t.startswith("menu"):
                f.write("in %s %s\n" % (s.identifier, t))
    f.write("links %d\n" % len(tree.links))
    for k in tree.links:
        f.write("link %s %s %s %s\n" % (k.from_node.name, k.from_socket.identifier, k.to_node.name, k.to_socket.identifier))
print("wrote", out)
