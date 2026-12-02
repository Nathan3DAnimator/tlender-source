# Reference trajectories of Blender's rigid bodies (Bullet) for tests/test_rigid.c.
#   blender -b --factory-startup --python tools/rigid_ref.py -- tests/data/rigid/rigid_ref_v501.txt
# Each case builds a small scene (the objects with Blender's defaults unless said), steps the frames in order and
# writes the world location and rotation (quaternion w x y z) of the tracked objects at every frame:
#   case <name> <frames>
#   obj <name>
#   f <frame> x y z qw qx qy qz
#   end
import bpy
import math
import sys

out_path = sys.argv[sys.argv.index("--") + 1]


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start = 1
    sc.frame_end = 250
    sc.render.fps = 24
    bpy.ops.rigidbody.world_add()
    w = sc.rigidbody_world
    w.substeps_per_frame = 10
    w.solver_iterations = 10
    w.point_cache.frame_start = 1
    w.point_cache.frame_end = 250
    return sc


def select_only(ob):
    for o in bpy.context.view_layer.objects:
        o.select_set(False)
    ob.select_set(True)
    bpy.context.view_layer.objects.active = ob


def body(ob, kind, shape, **kw):
    select_only(ob)
    bpy.ops.rigidbody.object_add(type=kind)
    rb = ob.rigid_body
    rb.collision_shape = shape
    for k, v in kw.items():
        setattr(rb, k, v)
    return rb


def cube(name, loc, size=1.0, scale=(1, 1, 1), rot=(0, 0, 0)):
    bpy.ops.mesh.primitive_cube_add(size=size, location=loc, rotation=rot)
    ob = bpy.context.active_object
    ob.name = name
    ob.scale = scale
    return ob


def sphere(name, loc, r):
    bpy.ops.mesh.primitive_uv_sphere_add(radius=r, location=loc, segments=32, ring_count=16)
    ob = bpy.context.active_object
    ob.name = name
    return ob


def cylinder(name, loc, r, depth):
    bpy.ops.mesh.primitive_cylinder_add(radius=r, depth=depth, location=loc, vertices=32)
    ob = bpy.context.active_object
    ob.name = name
    return ob


def cone(name, loc, r, depth):
    bpy.ops.mesh.primitive_cone_add(radius1=r, radius2=0, depth=depth, location=loc, vertices=32)
    ob = bpy.context.active_object
    ob.name = name
    return ob


def plane(name, loc, size):
    bpy.ops.mesh.primitive_plane_add(size=size, location=loc)
    ob = bpy.context.active_object
    ob.name = name
    return ob


def ground(sc, restitution=0.0, friction=0.5):
    g = cube("Ground", (0, 0, -0.5), 1.0, (40, 40, 1))
    body(g, 'PASSIVE', 'BOX', restitution=restitution, friction=friction)
    return g


def empty(name, loc, rot=(0, 0, 0)):
    ob = bpy.data.objects.new(name, None)
    ob.location = loc
    ob.rotation_euler = rot
    bpy.context.scene.collection.objects.link(ob)
    return ob


def constraint(name, ctype, o1, o2, loc, rot=(0, 0, 0), **kw):
    e = empty(name, loc, rot)
    select_only(e)
    bpy.ops.rigidbody.constraint_add()
    c = e.rigid_body_constraint
    c.type = ctype
    c.object1 = o1
    c.object2 = o2
    for k, v in kw.items():
        setattr(c, k, v)
    return c


out = []


def run(name, frames, objs):
    sc = bpy.context.scene
    sc.rigidbody_world.point_cache.frame_end = max(frames, 2)
    out.append("case %s %d" % (name, frames))
    rows = {o.name: [] for o in objs}
    for f in range(1, frames + 1):
        sc.frame_set(f)
        for o in objs:
            m = o.matrix_world
            q = m.to_quaternion()
            t = m.translation
            rows[o.name].append("f %d %.7g %.7g %.7g %.7g %.7g %.7g %.7g" % (f, t.x, t.y, t.z, q.w, q.x, q.y, q.z))
    for o in objs:
        out.append("obj %s" % o.name)
        out.extend(rows[o.name])
    out.append("end")


# Free fall without damping
sc = reset()
c = cube("Cube", (0, 0, 10), 1.0)
body(c, 'ACTIVE', 'BOX', linear_damping=0.0, angular_damping=0.0)
run("fall", 48, [c])

# Bounce of a sphere, restitution 1 (both)
sc = reset()
ground(sc, restitution=1.0)
s = sphere("Ball", (0, 0, 3), 0.5)
body(s, 'ACTIVE', 'SPHERE', restitution=1.0, linear_damping=0.0, angular_damping=0.0)
run("bounce1", 72, [s])

# Bounce, restitution 0.5 both (0.25 combined)
sc = reset()
ground(sc, restitution=0.5)
s = sphere("Ball", (0, 0, 3), 0.5)
body(s, 'ACTIVE', 'SPHERE', restitution=0.5, linear_damping=0.0, angular_damping=0.0)
run("bounce05", 72, [s])

# A box on a ramp: slides at 25 degrees (friction 0.25 combined < tan 25), stays at 10
for deg in (25, 10):
    sc = reset()
    a = math.radians(deg)
    r = cube("Ramp", (0, 0, 0), 1.0, (20, 4, 0.5), (0, -a, 0))
    body(r, 'PASSIVE', 'BOX')
    # resting on the ramp: 0.5 m above its surface (0.25 m half thickness + 0.5 m half box) along the normal
    nrm = (-math.sin(a), 0.0, math.cos(a))  # the ramp rotated by -a about Y
    d = 0.25 + 0.5
    b = cube("Box", (nrm[0] * d, 0.0, nrm[2] * d), 1.0, (1, 1, 1), (0, -a, 0))
    body(b, 'ACTIVE', 'BOX', linear_damping=0.0, angular_damping=0.0)
    run("ramp%d" % deg, 36, [b])

# Pendulum: a small sphere on a point constraint at the origin, 10 degrees out
sc = reset()
a = math.radians(10)
anchor = cube("Anchor", (0, 0, 0), 0.1)
body(anchor, 'PASSIVE', 'BOX')
p = sphere("Bob", (math.sin(a), 0, -math.cos(a)), 0.1)
body(p, 'ACTIVE', 'SPHERE', linear_damping=0.0, angular_damping=0.0)
constraint("Pivot", 'POINT', anchor, p, (0, 0, 0), disable_collisions=True)
run("pendulum", 96, [p])

# Hinge with limits: a bar hinged at the origin on world Y (the empty's Z), falls to its limit
sc = reset()
anchor = cube("Anchor", (0, 0, 0), 0.1)
body(anchor, 'PASSIVE', 'BOX')
bar = cube("Bar", (0.5, 0, 0), 1.0, (1.0, 0.1, 0.1))
body(bar, 'ACTIVE', 'BOX', linear_damping=0.0, angular_damping=0.0)
constraint("Hinge", 'HINGE', anchor, bar, (0, 0, 0), (math.radians(90), 0, 0), disable_collisions=True,
           use_limit_ang_z=True, limit_ang_z_lower=math.radians(-20), limit_ang_z_upper=math.radians(45))
run("hinge_limit", 48, [bar])

# The same hinge without limits (a physical pendulum)
sc = reset()
anchor = cube("Anchor", (0, 0, 0), 0.1)
body(anchor, 'PASSIVE', 'BOX')
bar = cube("Bar", (0.5, 0, 0), 1.0, (1.0, 0.1, 0.1))
body(bar, 'ACTIVE', 'BOX', linear_damping=0.0, angular_damping=0.0)
constraint("Hinge", 'HINGE', anchor, bar, (0, 0, 0), (math.radians(90), 0, 0), disable_collisions=True)
run("hinge_free", 48, [bar])

# Generic spring on Z (Blender 2.8 spring), no damping: a box hanging from an anchor
sc = reset()
sc.rigidbody_world.collection = None if False else sc.rigidbody_world.collection
anchor = cube("Anchor", (0, 0, 0), 0.2)
body(anchor, 'PASSIVE', 'BOX')
b = cube("Weight", (0, 0, -1), 0.5)
body(b, 'ACTIVE', 'BOX', linear_damping=0.0, angular_damping=0.0, mass=1.0)
constraint("Spring", 'GENERIC_SPRING', anchor, b, (0, 0, -1), disable_collisions=True, spring_type='SPRING2',
           use_limit_lin_x=True, use_limit_lin_y=True, limit_lin_x_lower=0, limit_lin_x_upper=0, limit_lin_y_lower=0,
           limit_lin_y_upper=0, use_limit_ang_x=True, use_limit_ang_y=True, use_limit_ang_z=True,
           limit_ang_x_lower=0, limit_ang_x_upper=0, limit_ang_y_lower=0, limit_ang_y_upper=0, limit_ang_z_lower=0,
           limit_ang_z_upper=0, use_spring_z=True, spring_stiffness_z=50.0, spring_damping_z=0.0)
run("spring", 72, [b])

# Breaking: a box held by a breakable fixed constraint, hit by a heavy box from above
sc = reset()
ground(sc)
anchor = cube("Anchor", (0, 0, 3), 0.2)
body(anchor, 'PASSIVE', 'BOX')
held = cube("Held", (0.6, 0, 3), 1.0)
body(held, 'ACTIVE', 'BOX')
constraint("Glue", 'FIXED', anchor, held, (0.2, 0, 3), disable_collisions=True, use_breaking=True,
           breaking_threshold=2.0)
hammer = cube("Hammer", (0.6, 0, 6), 1.0)
body(hammer, 'ACTIVE', 'BOX', mass=10.0)
run("break", 48, [held, hammer])

# Stack of five boxes
sc = reset()
ground(sc)
boxes = []
for i in range(5):
    b = cube("Box%d" % i, (0, 0, 0.5 + i * 1.0), 1.0)
    body(b, 'ACTIVE', 'BOX')
    boxes.append(b)
run("stack5", 96, boxes)

# Resting heights: box on a Mesh-shaped plane (margin), capsule, cylinder, cone, convex hull on a box ground
sc = reset()
pl = plane("Floor", (0, 0, 0), 40)
body(pl, 'PASSIVE', 'MESH')
b = cube("Box", (0, 0, 1.0), 1.0)
body(b, 'ACTIVE', 'BOX')
h = cube("Hull", (3, 0, 1.0), 1.0)
body(h, 'ACTIVE', 'CONVEX_HULL')
run("mesh_rest", 48, [b, h])

sc = reset()
ground(sc)
cap = cylinder("Capsule", (0, 0, 1.5), 0.25, 2.0)
body(cap, 'ACTIVE', 'CAPSULE')
cyl = cylinder("Cylinder", (2, 0, 1.5), 0.5, 1.0)
body(cyl, 'ACTIVE', 'CYLINDER')
con = cone("Cone", (4, 0, 1.5), 0.5, 1.0)
body(con, 'ACTIVE', 'CONE')
hull = sphere("HullBall", (6, 0, 1.5), 0.5)
body(hull, 'ACTIVE', 'CONVEX_HULL')
run("shapes_rest", 48, [cap, cyl, con, hull])

with open(out_path, "w") as f:
    f.write("\n".join(out) + "\n")
print("rigid_ref: %d lines -> %s" % (len(out), out_path))
