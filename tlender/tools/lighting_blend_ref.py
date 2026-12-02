# Blender files with lights using the Lighting session's settings (tests/test_lighting.c reads them back): temperature,
# exposure, normalize, shadows, area spread, portals, light groups (object and world lightgroup, view layer
# lightgroups) and light / shadow linking (receiver and blocker collections with Include / Exclude). Run in each
# Blender version:
#   blender -b --factory-startup --python tools/lighting_blend_ref.py -- tests/data/lighting/lighting_v501.blend
# With "--check <expected.txt> <file.blend>" it opens an exported file and prints what it finds (the export test).
import os
import sys

import bpy


def make(path):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    bpy.ops.mesh.primitive_plane_add(size=4)
    floor = bpy.context.object
    floor.name = "Floor"
    bpy.ops.mesh.primitive_cube_add(size=1, location=(0, 0, 1))
    cube = bpy.context.object
    cube.name = "Cube"

    def light(name, kind, loc):
        data = bpy.data.lights.new(name, kind)
        ob = bpy.data.objects.new(name, data)
        sc.collection.objects.link(ob)
        ob.location = loc
        return ob

    key = light("Key", 'AREA', (2, -2, 3))
    key.data.energy = 250.0
    key.data.size = 1.5
    key.data.spread = 1.0471975511965976  # 60 degrees
    if hasattr(key.data, "use_temperature"):  # Blender 4.5+
        key.data.use_temperature = True
        key.data.temperature = 3200.0
    if hasattr(key.data, "exposure"):  # Blender 4.5+ (normalize: 4.2+)
        key.data.exposure = 0.5
    if hasattr(key.data, "normalize"):
        key.data.normalize = False
    key.lightgroup = "KeyGroup"
    fill = light("Fill", 'POINT', (-2, -1, 2))
    fill.data.energy = 120.0
    fill.data.use_shadow = False
    fill.lightgroup = "FillGroup"
    portal = light("Portal", 'AREA', (0, 0, 4))
    portal.data.size = 2.0
    portal.data.cycles.is_portal = True
    sun = light("Sun", 'SUN', (0, 0, 6))
    sun.data.energy = 3.0
    if hasattr(sun.data, "use_temperature"):
        sun.data.use_temperature = True
        sun.data.temperature = 5600.0
    vl = sc.view_layers[0]
    for g in ("KeyGroup", "FillGroup", "WorldGroup"):
        vl.lightgroups.add(name=g)
    world = bpy.data.worlds.new("World")
    sc.world = world
    world.lightgroup = "WorldGroup"
    # linking: the key lights only the cube (Include); the fill lights everything but the floor (Exclude); the sun's
    # shadows come from everything but the cube (blocker Exclude)
    rc = bpy.data.collections.new("KeyReceivers")
    sc.collection.children.link(rc)
    rc.objects.link(cube)
    key.light_linking.receiver_collection = rc
    ec = bpy.data.collections.new("FillExcluded")
    sc.collection.children.link(ec)
    ec.objects.link(floor)
    fill.light_linking.receiver_collection = ec
    for co in ec.collection_objects:
        co.light_linking.link_state = 'EXCLUDE'
    bc = bpy.data.collections.new("SunBlockers")
    sc.collection.children.link(bc)
    bc.objects.link(cube)
    sun.light_linking.blocker_collection = bc
    for co in bc.collection_objects:
        co.light_linking.link_state = 'EXCLUDE'
    bpy.ops.wm.save_as_mainfile(filepath=path)
    print("wrote", path)


def check(path):
    bpy.ops.wm.open_mainfile(filepath=path)
    ok = True
    for ob in bpy.data.objects:
        if ob.type != 'LIGHT':
            continue
        d = ob.data
        rc = ob.light_linking.receiver_collection
        bc = ob.light_linking.blocker_collection
        st = lambda c: ",".join(co.light_linking.link_state for co in c.collection_objects) if c else ""
        print("LIGHT", ob.name, d.type, round(d.energy, 4), getattr(d, "use_temperature", False), round(getattr(d, "temperature", 6500.0), 1), round(getattr(d, "exposure", 0.0), 3),
              getattr(d, "normalize", True), d.use_shadow, round(getattr(d, "spread", 3.14159), 4), d.cycles.is_portal, ob.lightgroup,
              rc.name if rc else "-", st(rc), bc.name if bc else "-", st(bc))
    sc = bpy.context.scene
    print("WORLD", sc.world.lightgroup if sc.world else "-", [g.name for g in sc.view_layers[0].lightgroups])
    return ok


argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if argv and argv[0] == "--check":
    check(argv[1])
else:
    make(argv[0] if argv else os.path.join(os.path.dirname(__file__), "..", "tests", "data", "lighting", "lighting_v501.blend"))
