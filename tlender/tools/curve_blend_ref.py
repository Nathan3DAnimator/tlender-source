# A .blend with curve objects for tlender_tests curve (the .blend importer), and what Blender evaluates for each.
#
#   blender -b --factory-startup --python tools/curve_blend_ref.py -- tests/data/curve/curves_v501.blend
#
# Writes the .blend and, next to it, a .txt in tools/curve_ref.py's format: one case per object (named like it) with
# its curve data as Blender reads it and its evaluated mesh (object space).
import math
import os
import sys

import bpy

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import curve_ref as ref  # noqa: E402  (its builders and writers; running it as a module writes nothing)

path = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)
ref.out.clear()

mat_a = bpy.data.materials.new("Vermelho")
mat_b = bpy.data.materials.new("Azul")

o = ref.new_curve("Tubo")
ref.add_bezier(o.data, ref.wavy(), types=("AUTO", "AUTO"), res=6, tilts=ref.TILTS, radii=ref.RADII)
o.data.bevel_depth = 0.15
o.data.bevel_resolution = 3
o.data.use_fill_caps = True
o.data.materials.append(mat_a)
o.location = (1, 2, 0)

o = ref.new_curve("Caminho")
ref.add_points(o.data, 'NURBS', ref.pts6, order=4, endpoint=True, res=8, weights=[1, 2, 1, 0.5, 1, 1])
o.data.extrude = 0.1
o.data.twist_mode = 'Z_UP'

o = ref.new_curve("Letra", "2D")
ref.circle(o.data, 1.0)
ref.circle(o.data, 0.4, res=4)
o.data.fill_mode = 'BOTH'
o.data.extrude = 0.05
o.data.bevel_depth = 0.02
o.data.bevel_resolution = 1
o.data.materials.append(mat_b)

o = ref.new_curve("Poligono")
ref.add_points(o.data, 'POLY', ref.wavy(4), cyclic=True)
o.data.offset = 0.0
o.data.dimensions = '3D'

prof = ref.new_curve("Perfil", "2D")
ref.add_points(prof.data, 'POLY', [(-0.2, 0, 0), (0, 0.15, 0), (0.25, 0, 0), (0, -0.1, 0)], cyclic=True)
tap = ref.new_curve("Afunilar")
ref.add_bezier(tap.data, [(0, 0.2, 0), (1, 1.0, 0), (2, 0.4, 0), (3, 1.2, 0)], types=("AUTO", "AUTO"), res=6)
o = ref.new_curve("ComPerfil")
ref.add_bezier(o.data, ref.wavy(), types=[("AUTO", "VECTOR"), ("VECTOR", "VECTOR"), ("ALIGNED", "FREE"), ("FREE", "ALIGNED"),
                                         ("AUTO", "AUTO")], res=4)
o.data.bevel_mode = 'OBJECT'
o.data.bevel_object = prof
o.data.taper_object = tap
o.data.taper_radius_mode = 'MULTIPLY'

bpy.context.view_layer.update()
dg = bpy.context.evaluated_depsgraph_get()
objs = [ob for ob in bpy.data.objects if ob.type == 'CURVE']
for ob in objs:
    oe = ob.evaluated_get(dg)
    me = oe.to_mesh()
    links = [ob] + [x for x in (ob.data.bevel_object, ob.data.taper_object) if x]
    ref.out.append("case %s %d" % (ob.name, len(links)))
    for x in links:
        ref.write_curve(x, links)
    ref.write_mesh(me)
    oe.to_mesh_clear()

bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(path), compress=False)
with open(os.path.splitext(path)[0] + ".txt", "w") as f:
    f.write("# Blender %s curves of %s (tools/curve_blend_ref.py)\n" % (bpy.app.version_string, os.path.basename(path)))
    f.write("\n".join(ref.out) + "\n")
print("wrote", path)
