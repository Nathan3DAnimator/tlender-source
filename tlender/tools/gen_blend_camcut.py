import bpy, sys
out = sys.argv[sys.argv.index("--") + 1]
sc = bpy.context.scene
cams = []
for i, name in enumerate(["CamA", "CamB", "CamC"]):
    cd = bpy.data.cameras.new(name)
    ob = bpy.data.objects.new(name, cd)
    sc.collection.objects.link(ob)
    ob.location = (i * 5.0, -10.0, 2.0)
    cams.append(ob)
for f, cam in [(1, cams[0]), (20, cams[1]), (45, cams[2]), (70, cams[0])]:
    m = sc.timeline_markers.new("F_%02d" % f, frame=f)
    m.camera = cam
sc.timeline_markers.new("sem_camera", frame=30)
sc.camera = cams[0]
# camera in a sub-collection too
coll = bpy.data.collections.new("Shots")
sc.collection.children.link(coll)
cd = bpy.data.cameras.new("CamSub")
ob = bpy.data.objects.new("CamSub", cd)
coll.objects.link(ob)
sc.timeline_markers.new("F_90", frame=90).camera = ob
bpy.ops.wm.save_as_mainfile(filepath=out)
