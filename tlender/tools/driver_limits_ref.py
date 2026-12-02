# Values of every driver of a rig with its "switch" bones at their limits, as this Blender evaluates them, for
# `tlender_tests blend-driver-limits <file.blend> <file.txt>`.
#   blender -b --factory-startup <file.blend> --python tools/driver_limits_ref.py -- <file.txt>
# Opens the file without saving it. The animation is taken off (actions unassigned, NLA tracks muted: drivers still
# run). Every bone read by a driver that has a Limit Location / Rotation / Scale is moved along each limited axis: at
# rest, at the limit, past it and in between. Each case lists the channels of every bone of the armature ("set": loc,
# quaternion, scale, Euler) and then the value of every driver's property ("dv <owner object> <bone or -> <prop>
# <value>"), named the way Tlender's importer names the driven channel (owner object, bone, Blender path from it).
import bpy, sys, re
from mathutils import Euler

argv = sys.argv[sys.argv.index("--") + 1:]
out = open(argv[0], "w", encoding="utf-8")


def nm(s):
    return s.replace("%", "%25").replace(" ", "%20")


def f(x):
    return "%.7g" % x


for ob in bpy.data.objects:
    for ad in (ob.animation_data, ob.data.shape_keys.animation_data if ob.type == 'MESH' and ob.data.shape_keys else None):
        if ad:
            ad.action = None
            for t in ad.nla_tracks:
                t.mute = True
    if ob.type == 'ARMATURE':
        ob.data.pose_position = "POSE"


def users_of(idb):
    """The objects through which Tlender sees an ID's drivers, with the path prefix to put before the driver's path."""
    if isinstance(idb, bpy.types.Object):
        return [(idb, "")]
    if isinstance(idb, bpy.types.Key):
        return [(o, "") for o in bpy.data.objects if o.type == 'MESH' and o.data.shape_keys == idb]
    if isinstance(idb, bpy.types.Armature):
        return [(o, "data.") for o in bpy.data.objects if o.data == idb]
    if isinstance(idb, bpy.types.ShaderNodeTree):
        r = []
        for o in bpy.data.objects:
            for k, sl in enumerate(getattr(o, "material_slots", [])):
                if sl.material and sl.material.node_tree == idb:
                    r.append((o, "material_slots[%d].material.node_tree." % k))
        return r
    return []


def tl_key(idb, fc):
    """(object name, bone, prop) of a driver as Tlender names it, or None."""
    p = fc.data_path
    arr = ""
    try:
        v = idb.path_resolve(p)
        if hasattr(v, "__len__") and not isinstance(v, str):
            arr = "[%d]" % fc.array_index
    except Exception:
        return []
    keys = []
    for o, pre in users_of(idb):
        bone = "-"
        prop = p
        m = re.match(r'pose\.bones\["((?:[^"\\]|\\.)*)"\]\.(.*)$', p)
        if m and not pre:
            bone = m.group(1)
            prop = m.group(2)
            mc = re.match(r'constraints\["((?:[^"\\]|\\.)*)"\]\.(\w+)$', prop)
            if mc:
                pb = o.pose.bones.get(bone)
                k = pb.constraints.find(mc.group(1)) if pb else -1
                prop = "con%d" % k if mc.group(2) == "influence" else "con%d.%s" % (k, mc.group(2))
        elif pre.startswith("material_slots"):
            mn = re.match(r'nodes\["((?:[^"\\]|\\.)*)"\]\.inputs\[(\d+)\]\.(.*)$', p)
            if mn:
                node = idb.nodes.get(mn.group(1))
                if node is None:
                    continue
                prop = pre + 'nodes["%s"].inputs["%s"].%s' % (mn.group(1), node.inputs[int(mn.group(2))].identifier, mn.group(3))
            else:
                prop = pre + p
        else:
            prop = pre + p
        keys.append((o.name, bone, prop + arr))
    return keys


def value_of(idb, fc):
    try:
        v = idb.path_resolve(fc.data_path)
        if hasattr(v, "__len__") and not isinstance(v, str):
            v = v[fc.array_index]
        return float(v)
    except Exception:
        return None


ids = []
for coll in (bpy.data.objects, bpy.data.armatures, bpy.data.shape_keys, bpy.data.node_groups):
    ids += list(coll)
ids += [m.node_tree for m in bpy.data.materials if m.node_tree]
drivers = []
for idb in ids:
    ad = getattr(idb, "animation_data", None)
    if ad:
        for fc in ad.drivers:
            ks = tl_key(idb, fc)
            if ks:
                drivers.append((idb, fc, ks))

# bones read by drivers (Transform Channel, Rotational Difference, Distance, Single Property of pose.bones["x"])
read = {}
for idb, fc, ks in drivers:
    for v in fc.driver.variables:
        for t in v.targets:
            if t.id is None or getattr(t.id, "type", None) != 'ARMATURE':
                continue
            bn = t.bone_target if v.type in ('TRANSFORMS', 'ROTATION_DIFF', 'LOC_DIFF') else None
            if v.type == 'SINGLE_PROP':
                m = re.match(r'pose\.bones\["([^"]+)"\]', t.data_path)
                bn = m.group(1) if m else None
            if bn and t.id.pose.bones.get(bn):
                read.setdefault((t.id.name, bn), set()).add(fc)


def upd():
    for _ in range(3):
        bpy.context.view_layer.update()


def dump(arm, kase, what):
    out.write("case %d %s\n" % (kase, what))
    out.write("arm %s\n" % nm(arm.name))
    for pb in arm.pose.bones:
        q = pb.matrix_basis.to_quaternion() if pb.rotation_mode != 'QUATERNION' else pb.rotation_quaternion
        e = pb.rotation_euler if pb.rotation_mode not in ('QUATERNION', 'AXIS_ANGLE') else (0.0, 0.0, 0.0)
        out.write("set %s %s\n" % (nm(pb.name), " ".join(f(x) for x in (*pb.location, *q, *pb.scale, *e))))
    for idb, fc, ks in drivers:
        val = value_of(idb, fc)
        if val is None:
            continue
        expr = fc.driver.expression if fc.driver.type == 'SCRIPTED' else "-"
        vs = fc.driver.variables
        src = (vs[0].targets[0].bone_target or "-") if len(vs) and vs[0].type != 'SINGLE_PROP' else "-"
        for o, b, p in ks:
            out.write("dv %s %s %s %s %s %s\n" % (nm(o), nm(b), nm(p), f(val), nm(expr or "-"), nm(src)))


kase = 0
upd()
for (an, bn), fcs in sorted(read.items()):
    arm = bpy.data.objects[an]
    pb = arm.pose.bones[bn]
    saved = (pb.location.copy(), pb.rotation_quaternion.copy(), pb.rotation_euler.copy(), pb.scale.copy())
    for c in pb.constraints:
        if c.mute or c.type not in ('LIMIT_LOCATION', 'LIMIT_ROTATION', 'LIMIT_SCALE'):
            continue
        for k, ax in enumerate("xyz"):
            if c.type == 'LIMIT_ROTATION':
                if not getattr(c, "use_limit_" + ax):
                    continue
                lo, hi = getattr(c, "min_" + ax), getattr(c, "max_" + ax)
            else:
                lo = getattr(c, "min_" + ax) if getattr(c, "use_min_" + ax) else None
                hi = getattr(c, "max_" + ax) if getattr(c, "use_max_" + ax) else None
                if lo is None and hi is None:
                    continue
            rest = 1.0 if c.type == 'LIMIT_SCALE' else 0.0
            pts = [("repouso", rest)]
            for tag, lim in (("min", lo), ("max", hi)):
                if lim is None:
                    continue
                out_dir = 1.0 if tag == "max" else -1.0  # past the limit: outside the range
                if abs(lim - rest) > 1e-6:
                    pts += [(tag + "-meio", rest + (lim - rest) * 0.5), (tag + "-quase", rest + (lim - rest) * 0.95)]
                pts += [(tag, lim), (tag + "-alem", lim + out_dir * (abs(lim - rest) * 0.5 + 0.1))]
            for tag, val in pts:
                pb.location, pb.rotation_quaternion, pb.rotation_euler, pb.scale = saved
                if c.type == 'LIMIT_LOCATION':
                    pb.location[k] = val
                elif c.type == 'LIMIT_SCALE':
                    pb.scale[k] = val
                elif pb.rotation_mode in ('QUATERNION', 'AXIS_ANGLE'):
                    e = [0.0, 0.0, 0.0]
                    e[k] = val
                    pb.rotation_quaternion = Euler(e).to_quaternion()
                else:
                    pb.rotation_euler[k] = val
                upd()
                dump(arm, kase, "%s:%s:%s:%s:%s=%s" % (nm(bn), c.type, ax, tag, nm(c.name), f(val)))
                kase += 1
    pb.location, pb.rotation_quaternion, pb.rotation_euler, pb.scale = saved
    upd()
out.write("end\n")
out.close()
print("driver_limits_ref: %d casos, %d drivers, %d ossos lidos" % (kase, len(drivers), len(read)))
