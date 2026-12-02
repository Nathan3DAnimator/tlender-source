# Writes a .blend with a Cloth and a Soft Body of non-default settings, and a text file with the RNA values Blender sees
# (the Tlender importer is tested against them: tests/test_cloth.c, test_cloth_blend).
#   blender -b --factory-startup --python tools/cloth_blend_ref.py -- tests/data/cloth/cloth_v501.blend
import bpy, sys

out = sys.argv[sys.argv.index("--") + 1]
bpy.ops.wm.read_factory_settings(use_empty=True)

bpy.ops.mesh.primitive_grid_add(x_subdivisions=8, y_subdivisions=8, size=2.0)
cl = bpy.context.object
cl.name = "ClothGrid"
pin = cl.vertex_groups.new(name="Pin")
pin.add([0, 7], 1.0, "REPLACE")
shr = cl.vertex_groups.new(name="Shrink")
shr.add([10, 11, 12], 0.5, "REPLACE")
md = cl.modifiers.new("Cloth", "CLOTH")
s = md.settings
s.quality = 7
s.mass = 0.45
s.air_damping = 2.5
s.time_scale = 1.25
s.tension_stiffness = 21.0
s.compression_stiffness = 17.0
s.shear_stiffness = 6.0
s.bending_stiffness = 0.9
s.tension_damping = 4.0
s.compression_damping = 3.0
s.shear_damping = 2.0
s.bending_damping = 0.7
s.pin_stiffness = 1.7
s.vertex_group_mass = "Pin"
s.use_sewing_springs = True
s.sewing_force_max = 3.0
s.vertex_group_shrink = "Shrink"
s.shrink_min = 0.05
s.shrink_max = 0.2
s.use_pressure = True
s.uniform_pressure_force = 3.5
s.pressure_factor = 1.5
s.tension_stiffness_max = 40.0
s.compression_stiffness_max = 30.0
s.shear_stiffness_max = 9.0
s.bending_stiffness_max = 1.8
s.effector_weights.gravity = 0.8
c = md.collision_settings
c.use_collision = True
c.distance_min = 0.011
c.friction = 4.0
c.damping = 0.2
c.use_self_collision = True
c.self_distance_min = 0.007
c.self_friction = 3.0
md.point_cache.frame_start = 3
md.point_cache.frame_end = 90

bpy.ops.mesh.primitive_uv_sphere_add(radius=0.5, location=(3, 0, 1))
sb_ob = bpy.context.object
sb_ob.name = "SoftBall"
goal = sb_ob.vertex_groups.new(name="Goal")
goal.add([0, 1, 2], 1.0, "REPLACE")
sm = sb_ob.modifiers.new("Softbody", "SOFT_BODY")
b = sm.settings
b.mass = 2.0
b.friction = 0.7
b.speed = 1.5
b.use_goal = True
b.vertex_group_goal = "Goal"
b.goal_default = 0.4
b.goal_spring = 0.6
b.goal_friction = 0.3
b.use_edges = True
b.pull = 0.8
b.push = 0.6
b.damping = 0.9
b.bend = 0.2
b.shear = 0.5
b.use_self_collision = True
sm.point_cache.frame_start = 5
sm.point_cache.frame_end = 120

bpy.ops.wm.save_as_mainfile(filepath=out, compress=False)
with open(out[:-6] + ".txt", "w") as f:
    for k in ("quality", "mass", "air_damping", "time_scale", "tension_stiffness", "compression_stiffness", "shear_stiffness",
              "bending_stiffness", "tension_damping", "compression_damping", "shear_damping", "bending_damping", "pin_stiffness",
              "sewing_force_max", "shrink_min", "shrink_max", "uniform_pressure_force", "pressure_factor",
              "tension_stiffness_max", "compression_stiffness_max", "shear_stiffness_max", "bending_stiffness_max"):
        f.write("cloth %s %r\n" % (k, float(getattr(s, k))))
    f.write("cloth use_sewing_springs %d\ncloth use_pressure %d\n" % (s.use_sewing_springs, s.use_pressure))
    f.write("cloth vertex_group_mass %s\ncloth vertex_group_shrink %s\n" % (s.vertex_group_mass, s.vertex_group_shrink))
    f.write("cloth gravity_weight %r\n" % s.effector_weights.gravity)
    for k in ("distance_min", "friction", "damping", "self_distance_min", "self_friction"):
        f.write("coll %s %r\n" % (k, float(getattr(c, k))))
    f.write("coll use_collision %d\ncoll use_self_collision %d\n" % (c.use_collision, c.use_self_collision))
    f.write("cloth frame_start %d\ncloth frame_end %d\n" % (md.point_cache.frame_start, md.point_cache.frame_end))
    for k in ("mass", "friction", "speed", "goal_default", "goal_spring", "goal_friction", "pull", "push", "damping", "bend", "shear"):
        f.write("soft %s %r\n" % (k, float(getattr(b, k))))
    f.write("soft use_goal %d\nsoft use_edges %d\nsoft use_self_collision %d\n" % (b.use_goal, b.use_edges, b.use_self_collision))
    f.write("soft vertex_group_goal %s\n" % b.vertex_group_goal)
    f.write("soft frame_start %d\nsoft frame_end %d\n" % (sm.point_cache.frame_start, sm.point_cache.frame_end))
print("wrote", out)
