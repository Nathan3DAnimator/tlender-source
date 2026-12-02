# Reference trajectories of Blender's legacy particles for tests/test_particles.c.
#   blender -b --factory-startup --python tools/particles_ref.py -- tests/particles_ref.inc
# Each case: a single-vertex emitter (every particle starts at the vertex, velocity from object_align_factor, no
# randomness), Newtonian physics, and one force field / collider / integrator / setting. The script steps the frames in
# order (the point cache) and writes, for every frame and particle, its alive state and location.
import bpy
import sys

out_path = sys.argv[sys.argv.index("--") + 1]
FRAMES = 30


def reset_scene():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start = 1
    sc.frame_end = 250
    return sc


def emitter(sc, loc=(0.0, 0.0, 0.0)):
    me = bpy.data.meshes.new("E")
    me.from_pydata([(0.0, 0.0, 0.0)], [], [])
    ob = bpy.data.objects.new("Emitter", me)
    ob.location = loc
    sc.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    ob.select_set(True)
    bpy.ops.object.particle_system_add()
    ps = ob.particle_systems[0].settings
    ps.count = 6
    ps.frame_start = 1
    ps.frame_end = 13
    ps.lifetime = 40
    ps.emit_from = 'VERT'
    ps.use_emit_random = False
    ps.normal_factor = 0.0
    ps.object_align_factor = (1.0, 0.5, 3.0)
    ps.factor_random = 0.0
    ps.physics_type = 'NEWTON'
    return ob, ps


def field(sc, ftype, loc=(0, 0, 0), rot=(0, 0, 0), **kw):
    ob = bpy.data.objects.new(ftype, None)
    ob.location = loc
    ob.rotation_euler = rot
    sc.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.forcefield_toggle()
    ob.field.type = ftype
    for k, v in kw.items():
        setattr(ob.field, k, v)
    return ob


def plane(sc, z, size=40.0, **kw):
    s = size / 2
    me = bpy.data.meshes.new("P")
    me.from_pydata([(-s, -s, 0), (s, -s, 0), (s, s, 0), (-s, s, 0)], [], [(0, 1, 2, 3)])
    ob = bpy.data.objects.new("Ground", me)
    ob.location = (0, 0, z)
    sc.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.modifier_add(type='COLLISION')
    for k, v in kw.items():
        setattr(ob.collision, k, v)
    return ob


def record(sc, ob):
    rows = []
    for f in range(1, FRAMES + 1):
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        psys = ob.evaluated_get(dg).particle_systems[0]
        for i, p in enumerate(psys.particles):
            alive = 1 if p.alive_state == 'ALIVE' else 0
            rows.append((f, i, alive, p.location[0], p.location[1], p.location[2]))
    return rows


cases = []


def case(name, setup):
    sc = reset_scene()
    ob, ps = emitter(sc)
    extra = setup(sc, ob, ps) or {}
    cases.append((name, ps.count, extra, record(sc, ob)))


case("gravity", lambda sc, ob, ps: None)
case("euler", lambda sc, ob, ps: setattr(ps, "integrator", 'EULER'))
case("rk4", lambda sc, ob, ps: setattr(ps, "integrator", 'RK4'))
case("verlet", lambda sc, ob, ps: setattr(ps, "integrator", 'VERLET'))


def s_drag(sc, ob, ps):
    ps.particle_size = 1.0
    ps.drag_factor = 0.3
    ps.damping = 0.05


case("drag_damp", s_drag)


def s_sub(sc, ob, ps):
    ps.subframes = 3
    ps.mass = 2.0


case("subframes_mass", s_sub)
case("timestep", lambda sc, ob, ps: setattr(ps, "timestep", 0.1))
case("force", lambda sc, ob, ps: field(sc, 'FORCE', loc=(2, 0, 1), strength=-6.0, falloff_power=1.0))
case("force_maxdist", lambda sc, ob, ps: field(sc, 'FORCE', loc=(1, 1, 2), strength=4.0, use_max_distance=True,
                                               distance_max=3.0))
case("wind", lambda sc, ob, ps: field(sc, 'WIND', loc=(0, 0, 0), rot=(0.4, 1.2, 0.3), shape='PLANE', flow=0.0, strength=5.0))
case("wind_flow", lambda sc, ob, ps: field(sc, 'WIND', loc=(0, 0, 0), rot=(1.5708, 0, 0), shape='PLANE', strength=2.0, flow=0.5))
case("vortex", lambda sc, ob, ps: field(sc, 'VORTEX', loc=(0.5, 0, 0), shape='PLANE', strength=3.0))
case("vortex_point", lambda sc, ob, ps: field(sc, 'VORTEX', loc=(0.5, 0.2, 0), shape='POINT', strength=2.0))
case("harmonic", lambda sc, ob, ps: field(sc, 'HARMONIC', loc=(0, 0, 3), strength=4.0, harmonic_damping=0.3))
case("magnet", lambda sc, ob, ps: field(sc, 'MAGNET', loc=(1, 0, 2), strength=3.0))
case("drag_field", lambda sc, ob, ps: field(sc, 'DRAG', loc=(0, 0, 0), linear_drag=0.8, quadratic_drag=0.3))
case("tube", lambda sc, ob, ps: field(sc, 'FORCE', loc=(0, 0, 0), strength=3.0, falloff_type='TUBE', falloff_power=1.0,
                                      use_radial_max=True, radial_max=4.0, radial_falloff=0.5))
case("cone_zpos", lambda sc, ob, ps: field(sc, 'FORCE', loc=(0, 0, 2), strength=5.0, falloff_type='CONE', z_direction='POSITIVE'))


def s_weights(sc, ob, ps):
    field(sc, 'FORCE', loc=(2, 0, 1), strength=-6.0)
    ps.effector_weights.gravity = 0.5
    ps.effector_weights.force = 0.25


case("weights", s_weights)
case("bounce", lambda sc, ob, ps: plane(sc, -0.6, damping_factor=0.3, friction_factor=0.2))
case("bounce_kill", lambda sc, ob, ps: plane(sc, -0.6, use_particle_kill=True))
case("die_on_collision", lambda sc, ob, ps: (plane(sc, -0.6), setattr(ps, "use_die_on_collision", True))[0] and None)


def s_moving(sc, ob, ps):
    ob.location = (0, 0, 0)
    ob.keyframe_insert("location", frame=1)
    ob.location = (3, 1, 0.5)
    ob.keyframe_insert("location", frame=13)
    for fc in ob.animation_data.action.fcurves if hasattr(ob.animation_data.action, "fcurves") else []:
        for k in fc.keyframe_points:
            k.interpolation = 'LINEAR'
    # Blender 4.4+: channelbags
    act = ob.animation_data.action
    try:
        for layer in act.layers:
            for strip in layer.strips:
                for bag in strip.channelbags:
                    for fc in bag.fcurves:
                        for k in fc.keyframe_points:
                            k.interpolation = 'LINEAR'
    except AttributeError:
        pass
    ps.count = 5  # births at 1, 3.4, 5.8, 8.2, 10.6: the emitter between frames
    ps.object_factor = 0.0
    return {"moving": 1}


case("moving_emitter", s_moving)


def s_life(sc, ob, ps):
    ps.lifetime = 7
    ps.frame_end = 20


case("lifetime", s_life)

def fl(x):
    s = "%.9g" % x
    if "e" not in s and "." not in s:
        s += ".0"
    return s + "f"


with open(out_path, "w", newline="\n") as f:
    f.write("// Generated by tools/particles_ref.py (Blender %s): legacy particle trajectories.\n" % bpy.app.version_string)
    f.write("// Per case: name, count, rows (frame, particle, alive, x, y, z).\n")
    for name, count, extra, rows in cases:
        f.write("static const float PREF_%s[][6] = {\n" % name)
        for r in rows:
            f.write("    { %d, %d, %d, %s, %s, %s },\n" % (r[0], r[1], r[2], fl(r[3]), fl(r[4]), fl(r[5])))
        f.write("};\n")
    f.write("typedef struct PRefCase { const char* name; int count; const float (*rows)[6]; int nrows; } PRefCase;\n")
    f.write("static const PRefCase PREF_CASES[] = {\n")
    for name, count, extra, rows in cases:
        f.write("    { \"%s\", %d, PREF_%s, %d },\n" % (name, count, name, len(rows)))
    f.write("};\n")
print("wrote", out_path, len(cases), "cases")
