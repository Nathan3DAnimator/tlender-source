# The DNA values behind a few RNA enums of constraints, read from memory with ctypes (the .blend importer's
# tables in src/blend_import_anim.c came from it). blender -b --factory-startup --python tools/probe_blend_enums.py
import ctypes
import bpy


def byte_at(addr, off, size=1, signed=False):
    if size == 1:
        return ctypes.c_int8.from_address(addr + off).value if signed else ctypes.c_uint8.from_address(addr + off).value
    if size == 2:
        return ctypes.c_int16.from_address(addr + off).value
    return ctypes.c_int32.from_address(addr + off).value


def ptr_at(addr, off):
    return ctypes.c_uint64.from_address(addr + off).value


bpy.ops.wm.read_factory_settings(use_empty=True)
arm = bpy.data.armatures.new("A")
ob = bpy.data.objects.new("A", arm)
bpy.context.scene.collection.objects.link(ob)
bpy.context.view_layer.objects.active = ob
bpy.ops.object.mode_set(mode="EDIT")
arm.edit_bones.new("B").tail = (0, 0, 1)
bpy.ops.object.mode_set(mode="OBJECT")
pb = ob.pose.bones["B"]
# bConstraint: data pointer at 16. bActionConstraint.mix_mode at 32 (char)
c = pb.constraints.new("ACTION")
for m in ("BEFORE_FULL", "BEFORE", "BEFORE_SPLIT", "AFTER_FULL", "AFTER", "AFTER_SPLIT"):
    c.mix_mode = m
    data = ptr_at(c.as_pointer(), 16)
    print("ACTION mix", m, byte_at(data, 32))
c = pb.constraints.new("COPY_ROTATION")
for m in ("REPLACE", "ADD", "BEFORE", "AFTER", "OFFSET"):
    c.mix_mode = m
    data = ptr_at(c.as_pointer(), 16)
    # bRotateLikeConstraint: tar(8) flag(int 8) euler_order(char 12) mix_mode(char 13)
    print("COPY_ROTATION mix", m, byte_at(data, 13))
c = pb.constraints.new("COPY_TRANSFORMS")
for m in ("REPLACE", "BEFORE_FULL", "BEFORE", "BEFORE_SPLIT", "AFTER_FULL", "AFTER", "AFTER_SPLIT"):
    c.mix_mode = m
    data = ptr_at(c.as_pointer(), 16)
    print("COPY_TRANSFORMS mix", m, byte_at(data, 12))
c = pb.constraints.new("TRANSFORM")
for m in ("ADD", "REPLACE", "BEFORE", "AFTER"):
    c.map_to = "ROTATION"
    c.mix_mode_rot = m
print("TRANSFORM ok")
c = pb.constraints.new("STRETCH_TO")
for m in ("VOLUME_XZX", "VOLUME_X", "VOLUME_Z", "NO_VOLUME"):
    c.volume = m
    data = ptr_at(c.as_pointer(), 16)
    print("STRETCH volume", m, byte_at(data, 12))
# Constraint flags: mute
c = pb.constraints[0]
c.mute = False
f0 = byte_at(c.as_pointer(), 26, 2)
c.mute = True
f1 = byte_at(c.as_pointer(), 26, 2)
print("CONSTRAINT mute flag", f0, f1, f1 ^ f0)
# Bone collection flags
bc = arm.collections.new("C")
bc.is_visible = True
print("BCOLL", list(type(bc).bl_rna.properties.keys())[:5])
# Driver target flags and rotation modes
d = ob.driver_add("location", 0).driver
v = d.variables.new()
v.type = "TRANSFORMS"
t = v.targets[0]
for sp in ("WORLD_SPACE", "TRANSFORM_SPACE", "LOCAL_SPACE"):
    t.transform_space = sp
    print("DTAR space", sp, t.transform_space)
print("version", bpy.app.version)
