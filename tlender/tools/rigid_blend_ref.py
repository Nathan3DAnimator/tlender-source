# Rigid body .blend references for the importer test (tests/test_rigid.c) and the check of exported files.
#
#   blender -b --factory-startup --python tools/rigid_blend_ref.py -- gen <out.blend> <out.txt>
#       a scene with the Rigid Body World, bodies with every setting changed and one constraint empty per type; the
#       .txt has the RNA values in Tlender's key names and numbers (rigidbody_data.c) and the world z of the "Drop"
#       cube simulated by Blender at a few frames.
#   blender -b <file.blend> --factory-startup --python tools/rigid_blend_ref.py -- dump <out.txt>
#       the same lines from any file (an exported one), to compare with the .txt of its scene.
import math
import sys

import bpy

SHAPES = ['BOX', 'SPHERE', 'CAPSULE', 'CYLINDER', 'CONE', 'CONVEX_HULL', 'MESH', 'COMPOUND']
SOURCES = ['BASE', 'DEFORM', 'FINAL']
CTYPES = ['FIXED', 'POINT', 'HINGE', 'SLIDER', 'PISTON', 'GENERIC', 'GENERIC_SPRING', 'MOTOR']
AXES = ['lin_x', 'lin_y', 'lin_z', 'ang_x', 'ang_y', 'ang_z']


def fmt(v):
    return '%.6g' % v


def body_line(o):
    rb = o.rigid_body
    mask = 0
    for i, b in enumerate(rb.collision_collections):
        if b:
            mask |= 1 << i
    kv = [
        ('type', 1 if rb.type == 'ACTIVE' else 2),
        ('collision_shape', SHAPES.index(rb.collision_shape)),
        ('mesh_source', SOURCES.index(rb.mesh_source)),
        ('enabled', int(rb.enabled)), ('kinematic', int(rb.kinematic)), ('use_margin', int(rb.use_margin)),
        ('use_deactivation', int(rb.use_deactivation)), ('use_start_deactivated', int(rb.use_start_deactivated)),
        ('use_deform', int(rb.use_deform)), ('mass', fmt(rb.mass)), ('friction', fmt(rb.friction)),
        ('restitution', fmt(rb.restitution)), ('linear_damping', fmt(rb.linear_damping)),
        ('angular_damping', fmt(rb.angular_damping)), ('collision_margin', fmt(rb.collision_margin)),
        ('deactivate_linear_velocity', fmt(rb.deactivate_linear_velocity)),
        ('deactivate_angular_velocity', fmt(rb.deactivate_angular_velocity)), ('collision_collections', mask),
    ]
    return 'body %s %s' % (o.name, ';'.join('%s=%s' % (k, v) for k, v in kv))


def con_line(o):
    c = o.rigid_body_constraint
    kv = [
        ('type', CTYPES.index(c.type)), ('enabled', int(c.enabled)), ('disable_collisions', int(c.disable_collisions)),
        ('use_breaking', int(c.use_breaking)), ('breaking_threshold', fmt(c.breaking_threshold)),
        ('use_override_solver_iterations', int(c.use_override_solver_iterations)),
        ('solver_iterations', c.solver_iterations),
        ('object1', c.object1.name if c.object1 else '-'), ('object2', c.object2.name if c.object2 else '-'),
        ('spring_type', 0 if c.spring_type == 'SPRING1' else 1),
        ('use_motor_lin', int(c.use_motor_lin)), ('use_motor_ang', int(c.use_motor_ang)),
        ('motor_lin_target_velocity', fmt(c.motor_lin_target_velocity)),
        ('motor_ang_target_velocity', fmt(c.motor_ang_target_velocity)),
        ('motor_lin_max_impulse', fmt(c.motor_lin_max_impulse)),
        ('motor_ang_max_impulse', fmt(c.motor_ang_max_impulse)),
    ]
    for a in AXES:
        s = a.replace('lin_', '')  # use_spring_x / use_spring_ang_x
        kv += [('use_limit_' + a, int(getattr(c, 'use_limit_' + a))),
               ('limit_%s_lower' % a, fmt(getattr(c, 'limit_%s_lower' % a))),
               ('limit_%s_upper' % a, fmt(getattr(c, 'limit_%s_upper' % a))),
               ('use_spring_' + a, int(getattr(c, 'use_spring_' + s))),
               ('spring_stiffness_' + a, fmt(getattr(c, 'spring_stiffness_' + s))),
               ('spring_damping_' + a, fmt(getattr(c, 'spring_damping_' + s)))]
    return 'con %s %s' % (o.name, ';'.join('%s=%s' % (k, v) for k, v in kv))


def dump(path, drop_frames=()):
    sc = bpy.context.scene
    w = sc.rigidbody_world
    lines = []
    if w:
        lines.append('world enabled=%d;substeps_per_frame=%d;solver_iterations=%d;time_scale=%s;use_split_impulse=%d;'
                     'frame_start=%d;frame_end=%d' % (int(w.enabled), w.substeps_per_frame, w.solver_iterations,
                                                       fmt(w.time_scale), int(w.use_split_impulse),
                                                       w.point_cache.frame_start, w.point_cache.frame_end))
        names = set(o.name for o in w.collection.objects) if w.collection else set()
        for o in sorted(bpy.data.objects, key=lambda o: o.name):
            if o.rigid_body and o.name in names:
                lines.append(body_line(o))
        cnames = set(o.name for o in w.constraints.objects) if w.constraints else set()
        for o in sorted(bpy.data.objects, key=lambda o: o.name):
            if o.rigid_body_constraint and o.name in cnames:
                lines.append(con_line(o))
    drop = bpy.data.objects.get('Drop')
    if drop and drop_frames:
        f0 = w.point_cache.frame_start
        for f in range(f0, max(drop_frames) + 1):
            sc.frame_set(f)
            if f in drop_frames:
                p = drop.matrix_world.translation
                lines.append('pos Drop %d %s %s %s' % (f, fmt(p.x), fmt(p.y), fmt(p.z)))
    with open(path, 'w', newline='\n') as fh:
        fh.write('\n'.join(lines) + '\n')


def add(op, name, **kw):
    op(**kw)
    o = bpy.context.object
    o.name = name
    o.data.name = name
    return o


def make_body(o, type='ACTIVE'):
    bpy.ops.object.select_all(action='DESELECT')
    o.select_set(True)
    bpy.context.view_layer.objects.active = o
    bpy.ops.rigidbody.object_add(type=type)
    return o.rigid_body


def make_con(name, ctype, a, b, loc):
    bpy.ops.object.empty_add(type='PLAIN_AXES', location=loc)
    e = bpy.context.object
    e.name = name
    bpy.ops.rigidbody.constraint_add(type=ctype)
    c = e.rigid_body_constraint
    c.object1 = a
    c.object2 = b
    return c


def gen(out_blend, out_txt):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 120
    m = bpy.ops.mesh
    ground = add(m.primitive_cube_add, 'Ground', size=2, location=(0, 0, -0.2))
    ground.scale = (10, 10, 0.2)
    rb = make_body(ground, 'PASSIVE')
    rb.collision_shape = 'MESH'
    rb.mesh_source = 'FINAL'
    rb.friction = 0.8
    rb.collision_margin = 0.01
    w = sc.rigidbody_world
    w.substeps_per_frame = 7
    w.solver_iterations = 13
    w.time_scale = 0.8
    w.use_split_impulse = True
    w.point_cache.frame_start = 3
    w.point_cache.frame_end = 120

    box = add(m.primitive_cube_add, 'Box', size=1, location=(0, 0, 3))
    rb = make_body(box)
    rb.collision_shape = 'BOX'
    rb.mass, rb.friction, rb.restitution = 2.5, 0.3, 0.4
    rb.use_margin, rb.collision_margin = True, 0.02
    rb.linear_damping, rb.angular_damping = 0.1, 0.2
    rb.use_deactivation = True
    rb.deactivate_linear_velocity, rb.deactivate_angular_velocity = 0.3, 0.6
    cc = [False] * 20
    cc[0] = cc[2] = True
    rb.collision_collections = cc

    ball = add(m.primitive_uv_sphere_add, 'Ball', radius=0.5, location=(3, 0, 2))
    rb = make_body(ball)
    rb.collision_shape = 'SPHERE'
    rb.use_deactivation = True
    rb.use_start_deactivated = True

    kin = add(m.primitive_cylinder_add, 'Kin', radius=0.4, depth=1.0, location=(-3, 0, 1))
    rb = make_body(kin, 'PASSIVE')
    rb.kinematic = True
    rb.collision_shape = 'MESH'
    rb.use_deform = True
    rb.mesh_source = 'DEFORM'

    cone = add(m.primitive_cone_add, 'Cone', radius1=0.5, depth=1.0, location=(0, 3, 1))
    rb = make_body(cone)
    rb.enabled = False
    rb.collision_shape = 'CONE'
    rb.mesh_source = 'BASE'

    cap = add(m.primitive_cylinder_add, 'Cap', radius=0.3, depth=1.5, location=(-3, 3, 1))
    make_body(cap).collision_shape = 'CAPSULE'
    hull = add(m.primitive_ico_sphere_add, 'Hull', radius=0.6, location=(3, 3, 1))
    make_body(hull).collision_shape = 'CONVEX_HULL'
    comp = add(m.primitive_cube_add, 'Comp', size=0.8, location=(-3, -3, 1))
    make_body(comp).collision_shape = 'COMPOUND'
    drop = add(m.primitive_cube_add, 'Drop', size=1, location=(6, 6, 4))
    make_body(drop).collision_shape = 'BOX'

    c = make_con('CFixed', 'FIXED', box, ball, (1.5, 0, 2.5))
    c.use_breaking, c.breaking_threshold = True, 33.5
    c = make_con('CPoint', 'POINT', box, None, (0, 0, 4))
    c.disable_collisions = False
    c.use_override_solver_iterations, c.solver_iterations = True, 21
    c = make_con('CHinge', 'HINGE', cone, cap, (-1.5, 3, 1))
    c.use_limit_ang_z, c.limit_ang_z_lower, c.limit_ang_z_upper = True, math.radians(-30), math.radians(60)
    c = make_con('CSlider', 'SLIDER', hull, cap, (0, 3, 2))
    c.use_limit_lin_x, c.limit_lin_x_lower, c.limit_lin_x_upper = True, -0.5, 0.75
    c = make_con('CPiston', 'PISTON', hull, comp, (0, 0, 2))
    c.use_limit_lin_x, c.limit_lin_x_lower, c.limit_lin_x_upper = True, -0.25, 0.5
    c.use_limit_ang_x, c.limit_ang_x_lower, c.limit_ang_x_upper = True, math.radians(-10), math.radians(20)
    c = make_con('CGeneric', 'GENERIC', comp, ball, (0, -2, 2))
    c.use_limit_lin_y, c.limit_lin_y_lower, c.limit_lin_y_upper = True, -0.1, 0.2
    c.use_limit_ang_y, c.limit_ang_y_lower, c.limit_ang_y_upper = True, math.radians(-45), math.radians(15)
    c.enabled = False
    c = make_con('CSpring', 'GENERIC_SPRING', comp, box, (-2, -2, 2))
    c.spring_type = 'SPRING1'
    c.use_spring_z, c.spring_stiffness_z, c.spring_damping_z = True, 40.0, 0.3
    c.use_spring_ang_x, c.spring_stiffness_ang_x, c.spring_damping_ang_x = True, 12.0, 0.7
    c.use_limit_lin_z, c.limit_lin_z_lower, c.limit_lin_z_upper = True, -1.0, 1.0
    c = make_con('CMotor', 'MOTOR', cap, cone, (-2, 3, 2))
    c.use_motor_lin, c.motor_lin_target_velocity, c.motor_lin_max_impulse = True, 2.5, 4.0
    c.use_motor_ang, c.motor_ang_target_velocity, c.motor_ang_max_impulse = True, -1.5, 3.0

    bpy.ops.wm.save_as_mainfile(filepath=out_blend, compress=False)
    dump(out_txt, (3, 20, 40))


argv = sys.argv[sys.argv.index('--') + 1:]
if argv[0] == 'gen':
    gen(argv[1], argv[2])
elif argv[0] == 'dump':
    dump(argv[1], tuple(int(x) for x in argv[2:]))
