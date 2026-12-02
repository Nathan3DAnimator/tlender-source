# An exported drivers scene (tlender_tests blend-drivers <pasta>) opened in Blender: every driver valid (but the one
# the test file makes invalid on purpose), and Blender's evaluation of the exported drivers against the reference of
# tools/gen_blend_drivers.py (drivers_<NNN>.txt).
#
#   blender -b -y --factory-startup <exported.blend> --python tools/blend_drivers_verify.py -- <drivers_NNN.txt>
#
# Prints "DRIVERS_VERIFY OK|FAIL ..." and the first differences. Values of objects the export has no place for
# (the hair particle system: the exporter writes no hair yet) are counted apart.
import bpy, sys

ref = sys.argv[sys.argv.index("--") + 1]
sc = bpy.context.scene
TOL = 2e-4
EXPECTED_INVALID = {'pose.bones["fm"].rotation_euler[1]'}


def owner(kind, name):
    ob = bpy.data.objects.get(name)
    if ob is None:
        return None
    if kind == "OB":
        return ob
    if kind in ("AR", "CA", "LA"):
        return ob.data
    if kind == "KE":
        return ob.data.shape_keys
    if kind == "NT":
        return ob.material_slots[0].material.node_tree if ob.material_slots and ob.material_slots[0].material else None
    return None


drivers, invalid = 0, []
for coll in ("objects", "armatures", "shape_keys", "materials", "node_groups", "cameras", "lights", "scenes", "worlds"):
    for idb in getattr(bpy.data, coll):
        ids = [idb]
        if coll == "materials" and idb.node_tree:
            ids.append(idb.node_tree)
        for i in ids:
            ad = getattr(i, "animation_data", None)
            for fc in (ad.drivers if ad else []):
                drivers += 1
                if not fc.driver.is_valid:
                    invalid.append("%s[%d]" % (fc.data_path, fc.array_index))

# Blender 4.0 runs Python 3.10: no cbrt (the 4.2+ sources use it in DrvEmpty's location[2]; the 4.0 one has pow)
no_cbrt = bpy.app.version < (4, 2, 0) and "location[2]" in invalid
if no_cbrt:
    EXPECTED_INVALID.add("location[2]")
bad, missing, vals, mats, worst, skipped = [], 0, 0, 0, 0.0, 0
rig = bpy.data.objects.get("DrvRig")
for line in open(ref, encoding="utf-8"):
    t = line.split()
    if not t:
        continue
    if t[0] == "frame":
        frame = int(t[1])
        sc.frame_set(frame)
        sc.frame_set(frame)
    elif t[0] == "val":
        kind, name, path, index, want = t[1], t[2], " ".join(t[3:-2]), int(t[-2]), float(t[-1])  # names may have spaces
        hob = bpy.data.objects.get(name)
        if ("ParticleSystem" in path and (hob is None or not hob.particle_systems)) or (no_cbrt and name == "DrvEmpty" and path == "location" and index == 2):
            skipped += 1
            continue
        # a bone's visibility: the Armature's bones["x"].hide before 5.0, PoseBone.hide after (the export moves it)
        if path.endswith('"].hide'):
            bname = path.split('"')[1]
            if kind == "AR" and bpy.app.version >= (5, 0, 0):
                kind, path = "OB", 'pose.bones["%s"].hide' % bname
            elif kind == "OB" and bpy.app.version < (5, 0, 0):
                kind, path = "AR", 'bones["%s"].hide' % bname
        idb = owner(kind, name)
        try:
            v = idb.path_resolve(path)
            try:
                v = v[index]
            except TypeError:
                pass
            v = float(v)
        except Exception:
            missing += 1
            if len(bad) < 20:
                bad.append("sem valor %s %s %s[%d]" % (kind, name, path, index))
            continue
        vals += 1
        d = abs(v - want) / max(1.0, abs(want))
        worst = max(worst, d)
        if d > TOL and len(bad) < 20:
            bad.append("quadro %d: %s %s %s[%d] = %.6g (esperado %.6g)" % (frame, kind, name, path, index, v, want))
    elif t[0] in ("bone", "obj"):
        name, m = t[1], [float(x) for x in t[2:18]]
        if t[0] == "bone":
            pb = rig.pose.bones.get(name) if rig else None
            if pb is None:
                missing += 1
                continue
            mm = pb.matrix
        else:
            ob = bpy.data.objects.get(name)
            if no_cbrt and name == "DrvEmpty":
                skipped += 1
                continue
            if ob is None:
                missing += 1
                continue
            mm = ob.matrix_world
        mats += 1
        d = max(abs(mm[r][c] - m[r * 4 + c]) for r in range(4) for c in range(4))
        worst = max(worst, d)
        if d > TOL and len(bad) < 20:
            bad.append("quadro %d: matriz de %s difere %.4g" % (frame, name, d))

unexpected = [p for p in invalid if p not in EXPECTED_INVALID]
ok = not unexpected and not missing and worst <= TOL
print("DRIVERS_VERIFY %s Blender %s: %d drivers (%d inválidos: %s), %d valores e %d matrizes, pior %.3g, %d sem valor, %d fora (hair, cbrt no 4.0)"
      % ("OK" if ok else "FAIL", bpy.app.version_string, drivers, len(invalid), ", ".join(invalid) or "-", vals, mats, worst, missing, skipped))
for b in bad:
    print("  - " + b)
