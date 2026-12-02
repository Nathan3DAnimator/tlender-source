# Blender's side of `tlender_tests bench-edit`: the same wavy grid of n x n quads (about mtris million triangles), and
# the time of each Edit Mode operator run in the background (no drawing: the operator alone).
#   blender -b --factory-startup --python tools/bench_edit_blender.py -- [mtris ...]
import bpy, bmesh, math, os, sys, tempfile, time
import numpy as np

C = bpy.context


def ctx():
    scr = bpy.data.screens["Layout"]
    a = [x for x in scr.areas if x.type == "VIEW_3D"][0]
    r = [x for x in a.regions if x.type == "WINDOW"][0]
    return bpy.context.temp_override(area=a, region=r, screen=scr, space_data=a.spaces.active)


def grid(n):
    size = 20.0
    xs = np.arange(n + 1, dtype=np.float64) / n
    u, v = np.meshgrid(xs, xs)
    co = np.stack([(u - 0.5) * size, (v - 0.5) * size, 0.3 * np.sin(u * 17.0) * np.cos(v * 13.0)], -1).reshape(-1, 3)
    a = (np.arange(n)[None, :] + np.arange(n)[:, None] * (n + 1)).reshape(-1)
    loops = np.stack([a, a + 1, a + 1 + n + 1, a + n + 1], -1).reshape(-1)
    me = bpy.data.meshes.new("grade")
    me.vertices.add(len(co))
    me.vertices.foreach_set("co", co.astype(np.float32).reshape(-1))
    me.loops.add(len(loops))
    me.loops.foreach_set("vertex_index", loops.astype(np.int32))
    me.polygons.add(n * n)
    me.polygons.foreach_set("loop_start", (np.arange(n * n) * 4).astype(np.int32))
    me.update(calc_edges=True)
    ob = bpy.data.objects.new("grade", me)
    C.scene.collection.objects.link(ob)
    C.view_layer.objects.active = ob
    ob.select_set(True)
    return ob


def timed(label, fn):
    t0 = time.perf_counter()
    try:
        fn()
        print("  %-46s %10.2f ms" % (label, (time.perf_counter() - t0) * 1000.0))
    except Exception as e:
        print("  %-46s falhou: %s" % (label, str(e).splitlines()[0]))


def select_band(ob, fraction):
    bpy.ops.object.mode_set(mode='OBJECT')
    me = ob.data
    co = np.empty(len(me.vertices) * 3, dtype=np.float32)
    me.vertices.foreach_get("co", co)
    x = co[0::3]
    x1 = x.min() + (x.max() - x.min()) * fraction
    me.vertices.foreach_set("select", (x <= x1))
    bpy.ops.object.mode_set(mode='EDIT')


def bench(mtris):
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    n = int(math.sqrt(mtris * 1e6 / 2.0) + 0.5)
    t0 = time.perf_counter()
    ob = grid(n)
    print("\ngrade de %.1f M triângulos (%d vértices; montada em %.0f ms)" %
          (2 * n * n / 1e6, len(ob.data.vertices), (time.perf_counter() - t0) * 1000.0))
    C.preferences.edit.undo_steps = 32
    with ctx():
        timed("entrar no Modo Edição", lambda: bpy.ops.object.mode_set(mode='EDIT'))
        timed("sair do Modo Edição", lambda: bpy.ops.object.mode_set(mode='OBJECT'))
        bpy.ops.object.mode_set(mode='EDIT')
        timed("A (selecionar tudo)", lambda: bpy.ops.mesh.select_all(action='SELECT'))
        timed("G de 100% (um passo)", lambda: bpy.ops.transform.translate(value=(0.01, 0, 0)))
        timed("R de 100% (um passo)", lambda: bpy.ops.transform.rotate(value=0.01, orient_axis='Z'))
        timed("desmarcar tudo", lambda: bpy.ops.mesh.select_all(action='DESELECT'))
        select_band(ob, 0.1)
        timed("G de 10% (um passo)", lambda: bpy.ops.transform.translate(value=(0.01, 0, 0)))
        timed("R de 10% (um passo)", lambda: bpy.ops.transform.rotate(value=0.01, orient_axis='Z'))
        timed("Ctrl+L (selecionar ligados)", lambda: bpy.ops.mesh.select_linked())
        select_band(ob, 0.1)
        timed("extrudar 10% das faces", lambda: bpy.ops.mesh.extrude_region())
        select_band(ob, 0.1)
        timed("apagar 10% dos vértices", lambda: bpy.ops.mesh.delete(type='VERT'))
        timed("desfazer (ed.undo)", lambda: bpy.ops.ed.undo())
        bpy.ops.object.mode_set(mode='OBJECT')
    path = os.path.join(tempfile.gettempdir(), "tlender_bench_edit.blend")
    timed("salvar .blend", lambda: bpy.ops.wm.save_as_mainfile(filepath=path, compress=False))
    timed("abrir .blend", lambda: bpy.ops.wm.open_mainfile(filepath=path))
    os.remove(path)


argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
sizes = [float(a) for a in argv] or [1.0, 2.0, 5.0]
print("Blender %s" % bpy.app.version_string)
for s in sizes:
    bench(s)
