# QuadriFlow (Blender's Remesh > QuadriFlow) on the automatic retopology's test shapes, with the same quality measures
# as retopo_quality (src/retopo.c), to compare the two.
#
#   tlender_tests retopo-export <folder>         (writes the shapes as OBJ + targets.txt)
#   blender -b --factory-startup --python tools/retopo_ref.py -- <folder>
#   tlender_tests retopo-compare <folder>        (runs Tlender's on the same files, prints both)
#
# Also writes suzanne.obj (Suzanne subdivided 3 times, smooth) for the comparison when it is missing.
import bpy, bmesh, math, os, sys, time
from mathutils.bvhtree import BVHTree


def clear():
    bpy.ops.object.select_all(action='SELECT')
    bpy.ops.object.delete()
    for m in list(bpy.data.meshes):
        bpy.data.meshes.remove(m)


def import_obj(path):
    bpy.ops.wm.obj_import(filepath=path, forward_axis='Y', up_axis='Z')
    ob = bpy.context.selected_objects[0]
    bpy.context.view_layer.objects.active = ob
    return ob


def quality(ob, src):
    me = ob.data
    bm = bmesh.new()
    bm.from_mesh(me)
    faces = len(bm.faces)
    quads = sum(1 for f in bm.faces if len(f.verts) == 4)
    irregular = 0
    used = 0
    for v in bm.verts:
        if not v.link_faces:
            continue
        used += 1
        val = len(v.link_edges)
        bnd = any(e.is_boundary for e in v.link_edges)
        if bnd:
            irregular += 1 if val not in (2, 3) else 0
        else:
            irregular += 1 if val != 4 else 0
    dev = 0.0
    nc = 0
    amin = 180.0
    for f in bm.faces:
        n = len(f.verts)
        for i, l in enumerate(f.loops):
            a = l.calc_angle() * 180.0 / math.pi
            amin = min(amin, a)
            if n == 4:
                dev += abs(a - 90.0)
                nc += 1
    lens = [e.calc_length() for e in bm.edges]
    mean = sum(lens) / max(1, len(lens))
    var = sum(l * l for l in lens) / max(1, len(lens)) - mean * mean
    # distance to the source
    sbm = bmesh.new()
    sbm.from_mesh(src.data)
    tree = BVHTree.FromBMesh(sbm)
    xs = [v.co for v in sbm.verts]
    lo = [min(c[i] for c in xs) for i in range(3)]
    hi = [max(c[i] for c in xs) for i in range(3)]
    diag = math.sqrt(sum((hi[i] - lo[i]) ** 2 for i in range(3))) or 1.0
    ds = []
    for v in bm.verts:
        hit = tree.find_nearest(v.co)
        ds.append((hit[0] - v.co).length if hit[0] is not None else 0.0)
    res = dict(verts=len(bm.verts), faces=faces, quad_pct=100.0 * quads / max(1, faces), irregular=irregular,
               irregular_pct=100.0 * irregular / max(1, used), dist_mean=sum(ds) / max(1, len(ds)) / diag,
               dist_max=max(ds) / diag if ds else 0.0, angle_dev=dev / max(1, nc), angle_min=amin,
               edge_cv=math.sqrt(max(var, 0.0)) / mean if mean > 0 else 0.0)
    bm.free()
    sbm.free()
    return res


def main():
    argv = sys.argv[sys.argv.index('--') + 1:]
    folder = argv[0]
    targets_path = os.path.join(folder, 'targets.txt')
    jobs = []
    with open(targets_path) as f:
        for line in f:
            p = line.split()
            if len(p) >= 2:
                jobs.append((p[0], int(p[1])))
    sz = os.path.join(folder, 'suzanne.obj')
    if not os.path.exists(sz):
        clear()
        bpy.ops.mesh.primitive_monkey_add()
        ob = bpy.context.active_object
        mod = ob.modifiers.new('s', 'SUBSURF')
        mod.levels = 3
        bpy.ops.object.modifier_apply(modifier=mod.name)
        bpy.ops.object.select_all(action='DESELECT')
        ob.select_set(True)
        bpy.ops.wm.obj_export(filepath=sz, export_selected_objects=True, export_materials=False, export_uv=False,
                              export_normals=False, forward_axis='Y', up_axis='Z')
    out = []
    for name, target in jobs:
        path = os.path.join(folder, name + '.obj')
        if not os.path.exists(path):
            continue
        clear()
        src = import_obj(path)
        src.name = 'src'
        dup = src.copy()
        dup.data = src.data.copy()
        bpy.context.collection.objects.link(dup)
        bpy.ops.object.select_all(action='DESELECT')
        dup.select_set(True)
        bpy.context.view_layer.objects.active = dup
        t0 = time.perf_counter()
        try:
            r = bpy.ops.object.quadriflow_remesh(mode='FACES', target_faces=target, use_mesh_symmetry=False,
                                                 use_preserve_sharp=False, use_preserve_boundary=False,
                                                 smooth_normals=False, seed=0)
        except Exception as e:
            print('QuadriFlow failed on', name, e)
            continue
        dt = time.perf_counter() - t0
        q = quality(dup, src)
        q['time'] = dt
        line = '%s %d %d %.3f %d %.3f %.6f %.5f %.3f %.3f %.3f %.3f' % (
            name, target, q['faces'], q['quad_pct'], q['irregular'], q['irregular_pct'], q['dist_mean'], q['dist_max'],
            q['angle_dev'], q['angle_min'], q['edge_cv'], q['time'])
        print('QF', line)
        out.append(line)
    with open(os.path.join(folder, 'quadriflow.txt'), 'w') as f:
        f.write('\n'.join(out) + '\n')


main()
