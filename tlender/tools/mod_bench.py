# Blender's side of tlender_tests mods-bench: the same meshes and modifiers, best of 3 evaluations.
#   blender -b --factory-startup --python tools/mod_bench.py
import bpy, time

def run(label, segs, rings, mtype, props, op=None):
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob, do_unlink=True)
    bpy.ops.mesh.primitive_uv_sphere_add(segments=segs, ring_count=rings, radius=1.0)
    ob = bpy.context.object
    cutter = None
    if op:
        bpy.ops.mesh.primitive_uv_sphere_add(segments=op[0], ring_count=op[1], radius=1.0, location=op[3])
        cutter = bpy.context.object
        cutter.scale = op[2]
        cutter.hide_set(True)
    m = ob.modifiers.new("m", mtype)
    for k, v in props.items():
        setattr(m, k, v)
    if cutter:
        m.object = cutter
    dg = bpy.context.evaluated_depsgraph_get()
    best = 1e30
    for r in range(3):
        m.show_viewport = False
        dg.update()
        m.show_viewport = True
        t0 = time.perf_counter()
        dg.update()
        me = ob.evaluated_get(dg).data
        n = len(me.polygons)
        best = min(best, (time.perf_counter() - t0) * 1000)
    tris = sum(len(p.vertices) - 2 for p in ob.evaluated_get(dg).data.polygons)
    print("BENCH %-36s %9d tri  %9.1f ms" % (label, tris, best))

run("Subdivision nivel 2 (50 k faces)", 250, 200, 'SUBSURF', {"levels": 2})
run("Subdivision nivel 1 (500 k faces)", 1000, 500, 'SUBSURF', {"levels": 1})
run("Mirror X (1 M tri)", 1000, 500, 'MIRROR', {})
run("Array 3 (1 M tri)", 1000, 500, 'ARRAY', {"count": 3})
run("Solidify (1 M tri)", 1000, 500, 'SOLIDIFY', {"thickness": 0.02})
run("Bevel (1 M tri)", 1000, 500, 'BEVEL', {"limit_method": 'NONE', "width": 0.0005})
run("Triangulate (1 M tri)", 1000, 500, 'TRIANGULATE', {})
run("Weld (1 M tri)", 1000, 500, 'WELD', {})
run("Boolean 100 k x 100 k faces", 400, 250, 'BOOLEAN', {}, (400, 250, (1, 1, 1), (0.7, 0.3, 0.2)))
run("Boolean 1 M tri - cortador pequeno", 1000, 500, 'BOOLEAN', {}, (32, 16, (0.3, 0.3, 0.3), (0.9, 0.1, 0.2)))
run("Boolean Fast 1 M tri - cortador", 1000, 500, 'BOOLEAN', {"solver": 'FLOAT'}, (32, 16, (0.3, 0.3, 0.3), (0.9, 0.1, 0.2)))
