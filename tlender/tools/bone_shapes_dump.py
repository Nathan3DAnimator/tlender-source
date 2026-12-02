# The custom bone shapes and bone colors of any .blend as Blender draws them (opened read-only, never saved): every
# armature's shaped pose bones with the object, transform bone, offsets, flags, colors and the world matrix of
# draw_bone_update_disp_matrix_custom_shape. `tlender_tests blend-shapes <blend> <json>` compares Tlender's import.
#
#   blender -b --factory-startup <file.blend> --python tools/bone_shapes_dump.py -- <out.json>
import json
import sys

import bpy
from mathutils import Euler, Matrix, Vector


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def mat_rows(m):
    return [r6(m[r][c]) for r in range(4) for c in range(4)]


def color(c):
    d = {"palette": c.palette}
    if c.palette == "CUSTOM":
        d["custom"] = [vec(c.custom.normal), vec(c.custom.select), vec(c.custom.active)]
    return d


def shape_matrix(ob, pb):
    base = (pb.custom_shape_transform or pb).matrix
    length = pb.bone.length if pb.use_custom_shape_bone_size else 1.0
    s = Vector(pb.custom_shape_scale_xyz) * length
    m = base @ Matrix.Translation(pb.custom_shape_translation) @ Euler(pb.custom_shape_rotation_euler, "XYZ").to_matrix().to_4x4()
    return ob.matrix_world @ m @ Matrix.Diagonal((s.x, s.y, s.z, 1.0))


def rig_dump(rig):
    shapes = []
    for pb in rig.pose.bones:
        if not pb.custom_shape:
            continue
        shapes.append({"bone": pb.name, "shape": pb.custom_shape.name, "shape_type": pb.custom_shape.type,
                       "transform": pb.custom_shape_transform.name if pb.custom_shape_transform else "",
                       "translation": vec(pb.custom_shape_translation),
                       "rotation": vec(pb.custom_shape_rotation_euler), "scale": vec(pb.custom_shape_scale_xyz),
                       "bone_size": pb.use_custom_shape_bone_size, "wire": pb.bone.show_wire,
                       "wire_width": r6(getattr(pb, "custom_shape_wire_width", 1.0)),
                       "bone_color": color(pb.bone.color), "pose_color": color(pb.color),
                       "matrix": mat_rows(shape_matrix(rig, pb)),
                       "base": mat_rows(rig.matrix_world @ (pb.custom_shape_transform or pb).matrix)})
    widgets = {}
    for name in sorted({s["shape"] for s in shapes}):
        ob = bpy.data.objects[name]
        if ob.type == "MESH":
            me = ob.data
            widgets[name] = [len(me.vertices), len(me.edges), len(me.polygons), sum(1 for e in me.edges if e.is_loose)]
    colored = sum(1 for pb in rig.pose.bones if pb.bone.color.palette != "DEFAULT" or pb.color.palette != "DEFAULT")
    return {"rig": rig.name, "bones": len(rig.pose.bones), "shapes": shapes, "widgets": widgets, "colored": colored,
            "show_bone_custom_shapes": rig.data.show_bone_custom_shapes}


def main():
    out = sys.argv[sys.argv.index("--") + 1]
    bpy.context.view_layer.update()
    rigs = [rig_dump(o) for o in bpy.context.scene.objects if o.type == "ARMATURE"]
    with open(out, "w", encoding="utf-8") as fp:
        json.dump({"version": list(bpy.app.version), "file": bpy.data.filepath, "rigs": rigs}, fp, indent=1)
    print("BONE_SHAPES_DUMP", len(rigs), "rigs", sum(len(r["shapes"]) for r in rigs), "formas")


main()
