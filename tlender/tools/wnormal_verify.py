# Opens a .blend written by `tlender_tests modeling-blend <folder>` and checks, in this Blender, the Weighted Normal
# modifier (settings), the face strengths, the mesh without UV map and the evaluated corner normals against Tlender's
# (wn_normals.txt next to it).
#
#   blender -b --factory-startup --python tools/wnormal_verify.py -- <folder>/wn_501.blend
import math
import os
import sys

import bpy

path = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.open_mainfile(filepath=path)
want = [tuple(map(float, l.split())) for l in open(os.path.join(os.path.dirname(path), "wn_normals.txt"))]
problems = []
cube = next((o for o in bpy.data.objects if o.type == 'MESH' and len(o.data.polygons) == 6), None)
cyl = next((o for o in bpy.data.objects if o.type == 'MESH' and len(o.data.polygons) != 6), None)
if not cube:
    problems.append("no cube")
else:
    mods = [m for m in cube.modifiers if m.type == 'WEIGHTED_NORMAL']
    if len(mods) != 1:
        problems.append("modifiers: %s" % [m.type for m in cube.modifiers])
    else:
        m = mods[0]
        got = (m.mode, m.weight, round(m.thresh, 4), m.keep_sharp, m.use_face_influence, m.show_viewport, m.show_render)
        if got != ('FACE_AREA_WITH_ANGLE', 70, 0.5, True, True, True, True):
            problems.append("settings %s" % (got,))
    attr = cube.data.attributes.get("__mod_weightednormals_faceweight")
    vals = [d.value for d in attr.data] if attr else None
    if not vals or vals[1] != 16384 or vals[4] != -16384 or vals[0] != 0:
        problems.append("face strengths %s" % vals)
    if len(cube.data.uv_layers) != 1:
        problems.append("cube uv layers %d" % len(cube.data.uv_layers))
    dg = bpy.context.evaluated_depsgraph_get()
    em = cube.evaluated_get(dg).data
    cn = [tuple(v.vector) for v in em.corner_normals]
    worst = 0.0
    for a, b in zip(cn, want):
        d = max(-1.0, min(1.0, sum(x * y for x, y in zip(a, b)) / (math.sqrt(sum(x * x for x in a)) * math.sqrt(sum(x * x for x in b)))))
        worst = max(worst, math.degrees(math.acos(d)))
    if len(cn) != len(want) or worst > 0.05:
        problems.append("normals: %d / %d corners, worst %.4f deg" % (len(cn), len(want), worst))
if not cyl or len(cyl.data.uv_layers) != 0:
    problems.append("cylinder uv layers %s" % (len(cyl.data.uv_layers) if cyl else None))
print("WNVERIFY %s %s %s" % (bpy.app.version_string, os.path.basename(path), "OK" if not problems else "; ".join(problems)))
