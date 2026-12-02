# Opens .blend files the Tlender exported (tlender_tests cloth-blend-export <folder>) and checks that Blender reads their
# Cloth and Soft Body settings as the reference (tools/cloth_blend_ref.py's .txt). Prints OK or the differences.
#   blender -b --factory-startup --python tools/cloth_blend_check.py -- <reference.txt> <exported.blend>...
import bpy, sys

args = sys.argv[sys.argv.index("--") + 1:]
ref = {}
for line in open(args[0]):
    p = line.split(None, 2)
    if len(p) == 3:
        ref[(p[0], p[1])] = p[2].strip()

def values():
    cl = bpy.data.objects["ClothGrid"]
    md = next(m for m in cl.modifiers if m.type == "CLOTH")
    s, c = md.settings, md.collision_settings
    sb_ob = bpy.data.objects["SoftBall"]
    sm = next(m for m in sb_ob.modifiers if m.type == "SOFT_BODY")
    b = sm.settings
    v = {}
    for k in ("quality", "mass", "air_damping", "time_scale", "tension_stiffness", "compression_stiffness", "shear_stiffness",
              "bending_stiffness", "tension_damping", "compression_damping", "shear_damping", "bending_damping", "pin_stiffness",
              "sewing_force_max", "shrink_min", "shrink_max", "uniform_pressure_force", "pressure_factor",
              "tension_stiffness_max", "compression_stiffness_max", "shear_stiffness_max", "bending_stiffness_max"):
        v[("cloth", k)] = float(getattr(s, k))
    v[("cloth", "use_sewing_springs")] = float(s.use_sewing_springs)
    v[("cloth", "use_pressure")] = float(s.use_pressure)
    v[("cloth", "vertex_group_mass")] = s.vertex_group_mass
    v[("cloth", "vertex_group_shrink")] = s.vertex_group_shrink
    v[("cloth", "gravity_weight")] = float(s.effector_weights.gravity)
    for k in ("distance_min", "friction", "damping", "self_distance_min", "self_friction"):
        v[("coll", k)] = float(getattr(c, k))
    v[("coll", "use_collision")] = float(c.use_collision)
    v[("coll", "use_self_collision")] = float(c.use_self_collision)
    v[("cloth", "frame_start")] = float(md.point_cache.frame_start)
    v[("cloth", "frame_end")] = float(md.point_cache.frame_end)
    for k in ("mass", "friction", "speed", "goal_default", "goal_spring", "goal_friction", "pull", "push", "damping", "bend", "shear"):
        v[("soft", k)] = float(getattr(b, k))
    v[("soft", "use_goal")] = float(b.use_goal)
    v[("soft", "use_edges")] = float(b.use_edges)
    v[("soft", "use_self_collision")] = float(b.use_self_collision)
    v[("soft", "vertex_group_goal")] = b.vertex_group_goal
    v[("soft", "frame_start")] = float(sm.point_cache.frame_start)
    v[("soft", "frame_end")] = float(sm.point_cache.frame_end)
    return v

failed = 0
for path in args[1:]:
    bpy.ops.wm.open_mainfile(filepath=path)
    bad = []
    try:
        v = values()
        # the simulation runs: a few frames evaluated without errors
        for f in (1, 2, 3):
            bpy.context.scene.frame_set(f)
    except Exception as ex:
        bad.append("erro: %r" % ex)
        v = {}
    for key, want in ref.items():
        if key not in v:
            continue
        got = v[key]
        if isinstance(got, str):
            if got != want:
                bad.append("%s %s: %r (esperado %r)" % (key[0], key[1], got, want))
        elif abs(got - float(want)) > 1e-4 * (1 + abs(float(want))):
            bad.append("%s %s: %g (esperado %s)" % (key[0], key[1], got, want))
    print("%s %s: %s" % (bpy.app.version_string, path, "OK" if not bad else "; ".join(bad)))
    failed += bool(bad)
print("CLOTH_CHECK", "OK" if failed == 0 else "%d falhas" % failed)
