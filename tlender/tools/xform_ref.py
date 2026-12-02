# Reference results of Blender's transforms with every pivot point and transform orientation, for tests/test_xform.c.
#   blender -b --factory-startup --python tools/xform_ref.py -- tests/xform_ref.inc
# Each case builds a small scene (3 objects; a parented pair; a mesh with two face islands, a loose edge and a lone
# vertex; an armature in Edit or Pose Mode), runs one bpy.ops.transform operator in a 3D View context (the pivot point
# only applies there) and records the result: world matrices (objects, pose bones), world vertices, or world
# head / tail / Z axis of the edit bones.
import bpy, bmesh, math, sys
from mathutils import Euler

C = bpy.context
ts = C.scene.tool_settings
PIVOTS = ['BOUNDING_BOX_CENTER', 'CURSOR', 'INDIVIDUAL_ORIGINS', 'MEDIAN_POINT', 'ACTIVE_ELEMENT']
ORIENTS = ['GLOBAL', 'LOCAL', 'NORMAL', 'GIMBAL', 'VIEW', 'CURSOR', 'PARENT']
OPS = {'move': 0, 'rot': 1, 'scale': 2}
CURSOR_LOC, CURSOR_ROT = (2, 1, 3), (0.2, 0.4, 0.6)


def ctx():
    scr = bpy.data.screens["Layout"]
    a = [x for x in scr.areas if x.type == "VIEW_3D"][0]
    r = [x for x in a.regions if x.type == "WINDOW"][0]
    return bpy.context.temp_override(area=a, region=r, screen=scr, space_data=a.spaces.active)


def clear():
    if C.object and C.object.mode != 'OBJECT':
        bpy.ops.object.mode_set(mode='OBJECT')
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    C.scene.cursor.location = CURSOR_LOC
    C.scene.cursor.rotation_euler = CURSOR_ROT


def run(op, axis, value, orient):
    with ctx():
        if op == 'move':
            v = [0, 0, 0]
            v[axis] = value
            c = [i == axis for i in range(3)]
            bpy.ops.transform.translate(value=v, orient_type=orient, constraint_axis=c)
        elif op == 'rot':
            bpy.ops.transform.rotate(value=value, orient_axis='XYZ'[axis], orient_type=orient,
                                     constraint_axis=[i == axis for i in range(3)])
        elif axis < 0:
            bpy.ops.transform.resize(value=(value,) * 3, orient_type=orient)
        else:
            v = [1, 1, 1]
            v[axis] = value
            bpy.ops.transform.resize(value=v, orient_type=orient, constraint_axis=[i == axis for i in range(3)])


def mat_flat(m):  # column-major, like Tlender's mat4
    return [m[r][c] for c in range(4) for r in range(4)]


# --- scenes ---
def objects_scene():
    clear()
    for name, loc, rot, sc in [("A", (1, 0, 0), (0, 0, 0), (1, 1, 1)), ("B", (3, 2, 0), (0.3, 0.2, 0.1), (1, 2, 1)),
                               ("C", (0, 4, 1), (0, 0.5, 0), (1, 1, 1))]:
        o = bpy.data.objects.new(name, None)
        C.scene.collection.objects.link(o)
        o.location, o.rotation_euler, o.scale = loc, rot, sc
        o.select_set(True)
    C.view_layer.objects.active = bpy.data.objects["B"]
    C.view_layer.update()


def objects_dump():
    C.view_layer.update()
    r = []
    for n in "ABC":
        r += mat_flat(bpy.data.objects[n].matrix_world)
    return r


def parent_scene():
    clear()
    p = bpy.data.objects.new("P", None)
    c = bpy.data.objects.new("Ch", None)
    for o in (p, c):
        C.scene.collection.objects.link(o)
    p.location, p.rotation_euler, p.scale = (1, 0, 0), (0.3, 0, 0.8), (2, 1, 1)
    c.parent = p
    c.location, c.rotation_euler = (0, 3, 0), (0, 0.4, 0)
    c.select_set(True)
    C.view_layer.objects.active = c
    C.view_layer.update()


def parent_dump():
    C.view_layer.update()
    return mat_flat(bpy.data.objects["Ch"].matrix_world)


VERTS = [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (3, 0, 0), (4, 0, 0.5), (4, 2, 1), (3, 2, 0.5),
         (2, -2, 0), (2.5, -2, 0), (6, 1, 1)]
FACES = [(0, 1, 2, 3), (4, 5, 6, 7)]
# Selections: (select mode, kind, elements, active element (kind, index) or None)
SELECTIONS = [
    ('F', 'F', [0, 1], ('F', 1)),
    ('V', 'V', [0, 1, 2, 3, 8, 9, 10], ('V', 10)),
    ('E', 'E', [(0, 1), (1, 2), (8, 9)], None),
    ('F', 'F', [1], None),
    ('F', 'F', [0, 1], None),
    ('E', 'E', [(5, 6)], None),
    ('V', 'V', [6], None),
    ('V', 'V', [4, 5, 6], None),
]


def mesh_scene(sel):
    clear()
    me = bpy.data.meshes.new("M")
    me.from_pydata(VERTS, [(8, 9)], FACES)
    o = bpy.data.objects.new("M", me)
    C.scene.collection.objects.link(o)
    o.location, o.rotation_euler, o.scale = (1, 1, 0), (0, 0, 0.5), (1, 1, 2)
    C.view_layer.objects.active = o
    o.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    mode, kind, elems, active = SELECTIONS[sel]
    ts.mesh_select_mode = (mode == 'V', mode == 'E', mode == 'F')
    bm = bmesh.from_edit_mesh(me)
    for e in list(bm.verts) + list(bm.edges) + list(bm.faces):
        e.select = False
    bm.verts.ensure_lookup_table()
    bm.faces.ensure_lookup_table()
    bm.select_history.clear()

    def edge(a, b):
        for e in bm.edges:
            if {e.verts[0].index, e.verts[1].index} == {a, b}:
                return e
    for el in elems:
        if kind == 'V':
            bm.verts[el].select_set(True)
        elif kind == 'F':
            bm.faces[el].select_set(True)
        else:
            edge(*el).select_set(True)
    if active:
        el = bm.verts[active[1]] if active[0] == 'V' else bm.faces[active[1]]
        bm.select_history.add(el)
        if active[0] == 'F':
            bm.faces.active = el
    bm.select_flush_mode()
    bmesh.update_edit_mesh(me)


def mesh_dump():
    o = C.object
    bpy.ops.object.mode_set(mode='OBJECT')
    r = []
    for v in o.data.vertices:
        r += list(o.matrix_world @ v.co)
    return r


BONES = [("b0", (0, 0, 0), (0, 0, 1), 0.0, None, False), ("b1", (0, 0, 1), (0, 1, 2), 0.3, "b0", True),
         ("b2", (2, 0, 0), (2, 0.5, 1), -0.2, "b0", False), ("b3", (3, 1, 0), (4, 1, 0), 0.0, None, False)]
POSE = {"b2": ((0, 0, 0), (0.2, 0.1, 0.4)), "b3": ((0.1, 0.2, 0.3), (0.0, 0.6, 0.0))}


def armature_scene(pose):
    clear()
    arm = bpy.data.armatures.new("Arm")
    o = bpy.data.objects.new("Arm", arm)
    C.scene.collection.objects.link(o)
    o.location, o.rotation_euler = (1, 1, 0), (0, 0, 0.5)
    C.view_layer.objects.active = o
    o.select_set(True)
    bpy.ops.object.mode_set(mode='EDIT')
    for n, h, t, r, p, con in BONES:
        b = arm.edit_bones.new(n)
        b.head, b.tail, b.roll = h, t, r
        if p:
            b.parent = arm.edit_bones[p]
            b.use_connect = con
    for b in arm.edit_bones:
        b.select = b.select_head = b.select_tail = True
    arm.edit_bones.active = arm.edit_bones["b2"]
    if pose:
        bpy.ops.object.mode_set(mode='POSE')
        for pb in o.pose.bones:
            pb.rotation_mode = 'QUATERNION'
            pb.select = True
        for n, (loc, rot) in POSE.items():
            o.pose.bones[n].location = loc
            o.pose.bones[n].rotation_quaternion = Euler(rot).to_quaternion()
        arm.bones.active = arm.bones["b2"]


def armature_dump(pose):
    o = C.object
    if pose:
        C.view_layer.update()
        r = []
        for pb in o.pose.bones:
            r += mat_flat(o.matrix_world @ pb.matrix)
        return r
    bpy.ops.object.mode_set(mode='OBJECT')
    M = o.matrix_world
    r = []
    for b in o.data.bones:
        r += list(M @ b.head_local) + list(M @ b.tail_local) + list((M @ b.matrix_local).col[2][:3])
    return r


# --- cases ---
cases = []  # (name, scene, sel, op, pivot, only, orient, axis, value, result)


def case(name, scene, sel, op, pivot, only, orient, axis, value):
    ts.transform_pivot_point = PIVOTS[pivot]
    ts.use_transform_pivot_point_align = bool(only)
    if scene == 0:
        objects_scene()
    elif scene == 1:
        parent_scene()
    elif scene == 2:
        mesh_scene(sel)
    else:
        armature_scene(scene == 4)
    ts.transform_pivot_point = PIVOTS[pivot]
    ts.use_transform_pivot_point_align = bool(only)
    run(op, axis, value, ORIENTS[orient])
    if scene == 0:
        r = objects_dump()
    elif scene == 1:
        r = parent_dump()
    elif scene == 2:
        r = mesh_dump()
    else:
        r = armature_dump(scene == 4)
    cases.append((name, scene, sel, OPS[op], pivot, only, orient, axis, value, r))


R90, R30 = math.radians(90), math.radians(30)
for p in range(5):
    for only in (0, 1):
        case("obj rot Z %s only %d" % (PIVOTS[p], only), 0, 0, 'rot', p, only, 0, 2, R90)
        case("obj scale %s only %d" % (PIVOTS[p], only), 0, 0, 'scale', p, only, 0, -1, 1.5)
for o in (0, 1, 2, 3, 5, 6):
    case("obj rot X %s" % ORIENTS[o], 0, 0, 'rot', 3, 0, o, 0, R30)
    case("obj move X %s" % ORIENTS[o], 0, 0, 'move', 3, 0, o, 0, 0.5)
    case("obj scale X %s" % ORIENTS[o], 0, 0, 'scale', 3, 0, o, 0, 2.0)
for o in (6, 3, 1):
    case("parented rot X %s" % ORIENTS[o], 1, 0, 'rot', 3, 0, o, 0, R30)
    case("parented move Y %s" % ORIENTS[o], 1, 0, 'move', 3, 0, o, 1, 0.5)
    case("parented scale X %s" % ORIENTS[o], 1, 0, 'scale', 3, 0, o, 0, 2.0)
for p in range(5):
    for sel in (0, 1):
        case("mesh rot Z sel %d %s" % (sel, PIVOTS[p]), 2, sel, 'rot', p, 0, 0, 2, R90)
        case("mesh scale sel %d %s" % (sel, PIVOTS[p]), 2, sel, 'scale', p, 0, 0, -1, 1.5)
case("mesh rot Z edges individual", 2, 2, 'rot', 2, 0, 0, 2, R90)
for sel in (3, 4, 5, 7):
    for o in (2, 1, 5, 6):
        case("mesh rot X sel %d %s" % (sel, ORIENTS[o]), 2, sel, 'rot', 3, 0, o, 0, R30)
        case("mesh move Z sel %d %s" % (sel, ORIENTS[o]), 2, sel, 'move', 3, 0, o, 2, 0.5)
case("mesh move Z sel 6 NORMAL", 2, 6, 'move', 3, 0, 2, 2, 0.5)
case("mesh rot Z faces NORMAL individual", 2, 4, 'rot', 2, 0, 2, 2, R30)
case("mesh rot X faces NORMAL individual", 2, 4, 'rot', 2, 0, 2, 0, R30)
for p in range(5):
    case("armedit rot Z %s" % PIVOTS[p], 3, 0, 'rot', p, 0, 0, 2, R90)
    case("armedit scale %s" % PIVOTS[p], 3, 0, 'scale', p, 0, 0, -1, 1.5)
    for only in (0, 1):
        case("pose rot Z %s only %d" % (PIVOTS[p], only), 4, 0, 'rot', p, only, 0, 2, R90)
        case("pose scale %s only %d" % (PIVOTS[p], only), 4, 0, 'scale', p, only, 0, -1, 1.5)
for o in (1, 2, 3, 5, 6):
    for scene in (3, 4):
        nm = "armedit" if scene == 3 else "pose"
        case("%s rot X %s" % (nm, ORIENTS[o]), scene, 0, 'rot', 3, 0, o, 0, R30)
        case("%s move X %s" % (nm, ORIENTS[o]), scene, 0, 'move', 3, 0, o, 0, 0.5)
        case("%s scale X %s" % (nm, ORIENTS[o]), scene, 0, 'scale', 3, 0, o, 0, 2.0)
case("armedit rot X NORMAL individual", 3, 0, 'rot', 2, 0, 2, 0, R30)


def cfloat(x):
    s = "%.9g" % x
    if "." not in s and "e" not in s:
        s += ".0"
    return s + "f"


out = sys.argv[sys.argv.index("--") + 1]
with open(out, "w", newline="\n") as f:
    f.write("// Generated by tools/xform_ref.py with %s: Blender's transforms with each pivot point and orientation.\n"
            % bpy.app.version_string)
    f.write("// name, scene (0 objects, 1 parented, 2 mesh, 3 armature Edit, 4 Pose), mesh selection, op (0 move, 1 rotate,\n"
            "// 2 scale), pivot, Only Locations, orientation, axis (-1 uniform), value, result count, results\n")
    f.write("static const XfRefCase XF_REF[] = {\n")
    for name, scene, sel, op, pivot, only, orient, axis, value, r in cases:
        vals = ", ".join(cfloat(x) for x in r)
        f.write('    { "%s", %d, %d, %d, %d, %d, %d, %d, %s, %d, { %s } },\n'
                % (name, scene, sel, op, pivot, only, orient, axis, cfloat(value), len(r), vals))
    f.write("};\n")
print("wrote", len(cases), "cases to", out)
