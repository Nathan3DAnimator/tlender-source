# Reference shape key evaluations and operators of Blender for tlender_tests shapekeys (tests/test_shapekeys.c).
#
#   blender -b --factory-startup --python tools/shapekey_ref.py -- tests/shapekey_ref.inc
#
# A small wavy grid, symmetric in X, with vertex groups. Each case sets up the keys (absolute positions per key,
# values, ranges, vertex groups, relative keys, mute, interpolation, the Key's relative / evaluation time, the
# object's Shape Key Lock) and writes what Blender gives: the evaluated vertices (object.evaluated_get) for the
# evaluation cases, every key's positions after an operator for the operator cases.
import math
import sys

import bmesh
import bpy

NX, NY = 6, 5  # vertices along X (symmetric about x = 0) and Y


def grid_mesh(name):
    me = bpy.data.meshes.new(name)
    verts = []
    for j in range(NY):
        for i in range(NX):
            x = (i - (NX - 1) / 2) * 0.4
            y = j * 0.35 - 0.6
            z = 0.1 * math.cos(1.3 * x) * math.sin(2.0 * y + 0.4)  # even in x
            verts.append((x, y, z))
    faces = []
    for j in range(NY - 1):
        for i in range(NX - 1):
            a = j * NX + i
            faces.append((a, a + 1, a + NX + 1, a + NX))
    me.from_pydata(verts, [], faces)
    me.update()
    return me


def mirror_of(v):
    j, i = divmod(v, NX)
    return j * NX + (NX - 1 - i)


def offset(seed, v):
    # a deterministic, asymmetric offset
    s = seed * 7.13 + v * 1.91
    return (0.3 * math.sin(s), 0.2 * math.cos(1.7 * s), 0.25 * math.sin(0.6 * s + 1.0))


def new_object(name):
    me = grid_mesh(name)
    ob = bpy.data.objects.new(name, me)
    bpy.context.collection.objects.link(ob)
    g1 = ob.vertex_groups.new(name="G1")
    g2 = ob.vertex_groups.new(name="G2")
    for v in range(len(me.vertices)):
        w = (v % NX) / (NX - 1)
        if w > 0:
            g1.add([v], w, 'REPLACE')
        if v % 3 == 0:
            g2.add([v], 0.3 + 0.1 * (v % 5), 'REPLACE')
    return ob


def add_key(ob, name, seed, verts=None, rel=None):
    """A key whose vertices `verts` (all when None) move by offset(seed); positions relative to `rel` (a key)."""
    if ob.data.shape_keys is None:
        ob.shape_key_add(name="Basis", from_mix=False)
    kb = ob.shape_key_add(name=name, from_mix=False)
    base = rel.data if rel is not None else ob.data.shape_keys.key_blocks[0].data
    for v in range(len(kb.data)):
        co = list(base[v].co)
        if verts is None or v in verts:
            d = offset(seed, v)
            co = [co[0] + d[0], co[1] + d[1], co[2] + d[2]]
        kb.data[v].co = co
    return kb


def mesh_state(ob):
    me = ob.data
    return {
        "verts": [tuple(v.co) for v in me.vertices],
        "faces": [tuple(p.vertices) for p in me.polygons],
        "groups": [[(g.group, g.weight) for g in v.groups] for v in me.vertices],
        "group_names": [g.name for g in ob.vertex_groups],
    }


def key_state(ob):
    key = ob.data.shape_keys
    if key is None:
        return {"relative": True, "eval_time": 0.0, "lock": False, "active": 0, "keys": []}
    blocks = list(key.key_blocks)
    return {
        "relative": key.use_relative,
        "eval_time": key.eval_time,
        "lock": ob.show_only_shape_key,
        "active": ob.active_shape_key_index,
        "keys": [{
            "name": kb.name, "value": kb.value, "min": kb.slider_min, "max": kb.slider_max,
            "vgroup": kb.vertex_group, "rel": blocks.index(kb.relative_key) if kb.relative_key in blocks else 0,
            "mute": kb.mute, "interp": kb.interpolation, "frame": kb.frame, "lock": kb.lock_shape,
            "co": [tuple(p.co) for p in kb.data],
        } for kb in blocks],
    }


def evaluated(ob):
    dg = bpy.context.evaluated_depsgraph_get()
    dg.update()
    e = ob.evaluated_get(dg)
    return [tuple(v.co) for v in e.data.vertices]


CASES = []
NO_RUN = globals().get("SKR_NO_RUN", False)


def record(name, ob, before, result, kind):
    CASES.append({"name": name, "mesh": before[0], "keys": before[1], "result": result, "kind": kind})


def snapshot(ob):
    return (mesh_state(ob), key_state(ob))


def eval_case(name, setup):
    if NO_RUN:
        return
    ob = new_object(name)
    setup(ob)
    record(name, ob, snapshot(ob), evaluated(ob), "eval")
    bpy.data.objects.remove(ob)


def op_case(name, setup, op):
    if NO_RUN:
        return
    ob = new_object(name)
    setup(ob)
    before = snapshot(ob)
    bpy.context.view_layer.objects.active = ob
    for o in bpy.context.view_layer.objects:
        o.select_set(o == ob)
    op(ob)
    after_keys = key_state(ob)
    after_mesh = mesh_state(ob)
    res = {"mesh": after_mesh["verts"], "keys": after_keys}
    record(name, ob, before, res, "op")
    bpy.data.objects.remove(ob)


# --- evaluation cases ---


def s_basic(ob):
    a = add_key(ob, "A", 1)
    a.value = 0.5
    b = add_key(ob, "B", 2, verts={0, 1, 2, 7, 8, 13})
    b.value = 1.0
    c = add_key(ob, "C", 3, verts={8, 9, 10, 20}, rel=a)
    c.relative_key = a
    c.value = 0.25


def s_minmax(ob):
    a = add_key(ob, "A", 4)
    a.slider_min = -1.0
    a.slider_max = 2.0
    a.value = 1.7
    b = add_key(ob, "B", 5, verts=set(range(10)))
    b.slider_min = -0.5
    b.value = -0.5


def s_mute(ob):
    a = add_key(ob, "A", 6)
    a.value = 1.0
    a.mute = True
    b = add_key(ob, "B", 7, verts={3, 4, 5, 6})
    b.value = 0.8


def s_vgroup(ob):
    a = add_key(ob, "A", 8)
    a.vertex_group = "G1"
    a.value = 0.9
    b = add_key(ob, "B", 9, verts={11, 12, 17, 18})
    b.vertex_group = "G2"
    b.value = 1.0
    c = add_key(ob, "C", 10, verts={20, 21})
    c.vertex_group = "Nope"  # a missing group: no weighting
    c.value = 0.6


def s_chain(ob):
    a = add_key(ob, "A", 11)
    b = add_key(ob, "B", 12, verts={1, 2, 3, 14, 15}, rel=a)
    c = add_key(ob, "C", 13, verts={2, 3, 4}, rel=b)
    d = add_key(ob, "D", 14, verts={5, 6})
    e = add_key(ob, "E", 15, verts={6, 7, 8})
    b.relative_key = a
    c.relative_key = b
    d.relative_key = e  # a later key
    e.relative_key = e  # itself: no effect
    for kb, v in ((a, 0.3), (b, 0.7), (c, 1.0), (d, 0.45), (e, 1.0)):
        kb.value = v


def s_lock(active, mute=False, vgroup=True):
    def f(ob):
        s_chain(ob)
        kb = ob.data.shape_keys.key_blocks
        kb["C"].vertex_group = "G1" if vgroup else ""
        kb["C"].mute = mute
        ob.show_only_shape_key = True
        ob.active_shape_key_index = active
    return f


def s_absolute(interp, t):
    def f(ob):
        add_key(ob, "A", 16)
        add_key(ob, "B", 17, verts={0, 1, 2, 3, 4, 5, 6, 7, 8, 9})
        add_key(ob, "C", 18)
        add_key(ob, "D", 19, verts={10, 11, 12, 13, 14, 25, 26})
        key = ob.data.shape_keys
        key.use_relative = False
        for kb in key.key_blocks:
            kb.interpolation = interp
        key.eval_time = t
    return f


eval_case("rel_basic", s_basic)
eval_case("rel_minmax", s_minmax)
eval_case("rel_mute", s_mute)
eval_case("rel_vgroup", s_vgroup)
eval_case("rel_chain", s_chain)
eval_case("lock_c", s_lock(3))
eval_case("lock_basis", s_lock(0))
eval_case("lock_muted", s_lock(3, mute=True))
eval_case("lock_novg", s_lock(2, vgroup=False))
for interp in ("KEY_LINEAR", "KEY_CARDINAL", "KEY_BSPLINE", "KEY_CATMULL_ROM"):
    for t in (0.0, 4.0, 10.0, 17.5, 26.0, 30.0, 33.0, 45.0):
        eval_case("abs_%s_%g" % (interp[4:].lower(), t), s_absolute(interp, t))


# --- operator cases ---


def edit_move(ob, active, moves, extra=None):
    ob.active_shape_key_index = active
    bpy.ops.object.mode_set(mode='EDIT')
    bm = bmesh.from_edit_mesh(ob.data)
    bm.verts.ensure_lookup_table()
    for v, d in moves:
        co = bm.verts[v].co
        bm.verts[v].co = (co[0] + d[0], co[1] + d[1], co[2] + d[2])
    bmesh.update_edit_mesh(ob.data)
    if extra:
        extra(ob)
    bpy.ops.object.mode_set(mode='OBJECT')


def edit_select(ob, active, verts, op):
    ob.active_shape_key_index = active
    bpy.ops.object.mode_set(mode='EDIT')
    bm = bmesh.from_edit_mesh(ob.data)
    for v in bm.verts:
        v.select_set(v.index in verts)
    bm.select_flush_mode()
    bmesh.update_edit_mesh(ob.data)
    op()
    bpy.ops.object.mode_set(mode='OBJECT')


op_case("from_mix", s_vgroup, lambda ob: bpy.ops.object.shape_key_add(from_mix=True))
op_case("from_mix_chain", s_chain, lambda ob: bpy.ops.object.shape_key_add(from_mix=True))


def s_flip(ob):
    add_key(ob, "A", 20)
    add_key(ob, "B", 21, verts={0, 1, 6, 7, 13})
    ob.active_shape_key_index = 2


op_case("flip", s_flip, lambda ob: bpy.ops.object.shape_key_mirror(use_topology=False))
op_case("flip_topology", s_flip, lambda ob: bpy.ops.object.shape_key_mirror(use_topology=True))


def s_apply(active):
    def f(ob):
        s_chain(ob)
        kb = ob.data.shape_keys.key_blocks
        kb["B"].vertex_group = "G1"
        ob.active_shape_key_index = active
    return f


op_case("apply_to_basis_b", s_apply(2), lambda ob: bpy.ops.object.shape_key_apply_to_basis())
op_case("apply_to_basis_a", s_apply(1), lambda ob: bpy.ops.object.shape_key_apply_to_basis())
op_case("make_basis_c", s_apply(3), lambda ob: bpy.ops.object.shape_key_make_basis())
op_case("apply_all", s_apply(2), lambda ob: bpy.ops.object.shape_key_remove(all=True, apply_mix=True))
op_case("clear", s_apply(2), lambda ob: bpy.ops.object.shape_key_clear())
op_case("edit_basis", s_chain, lambda ob: edit_move(ob, 0, [(2, (0.1, 0.2, 0.3)), (15, (-0.2, 0.0, 0.1))]))
op_case("edit_a", s_chain, lambda ob: edit_move(ob, 1, [(2, (0.1, 0.2, 0.3)), (14, (0.0, -0.3, 0.05))]))
op_case("edit_e", s_chain, lambda ob: edit_move(ob, 5, [(6, (0.05, 0.05, 0.05)), (7, (0.1, 0.0, 0.0))]))
op_case("propagate", s_chain,
        lambda ob: edit_select(ob, 2, {1, 2, 3, 9}, lambda: bpy.ops.mesh.shape_propagate_to_all()))
op_case("blend_add", s_chain,
        lambda ob: edit_select(ob, 2, {1, 2, 3, 4, 9, 14}, lambda: bpy.ops.mesh.blend_from_shape(shape="C", blend=0.6, add=True)))
op_case("blend_replace", s_chain,
        lambda ob: edit_select(ob, 4, {0, 5, 6, 7, 8, 9}, lambda: bpy.ops.mesh.blend_from_shape(shape="B", blend=0.4, add=False)))


def s_remove(active):
    def f(ob):
        s_chain(ob)
        ob.active_shape_key_index = active
    return f


op_case("remove_a", s_remove(1), lambda ob: bpy.ops.object.shape_key_remove(all=False))
op_case("remove_basis", s_remove(0), lambda ob: bpy.ops.object.shape_key_remove(all=False))
op_case("move_up_c", s_remove(3), lambda ob: bpy.ops.object.shape_key_move(type='UP'))
op_case("move_top_d", s_remove(4), lambda ob: bpy.ops.object.shape_key_move(type='TOP'))
op_case("move_bottom_a", s_remove(1), lambda ob: bpy.ops.object.shape_key_move(type='BOTTOM'))
op_case("move_up_a", s_remove(1), lambda ob: bpy.ops.object.shape_key_move(type='UP'))


# --- output ---

def f9(x):
    s = "%.9g" % x
    if "." not in s and "e" not in s and "inf" not in s:
        s += ".0"
    return s + "f"


def vec_list(vs):
    return ", ".join("{%s, %s, %s}" % (f9(v[0]), f9(v[1]), f9(v[2])) for v in vs)


INTERP = {"KEY_LINEAR": 0, "KEY_CARDINAL": 1, "KEY_BSPLINE": 2, "KEY_CATMULL_ROM": 3}


def write(path):
    out = []
    w = out.append
    w("// Generated by tools/shapekey_ref.py (Blender %s). Do not edit." % bpy.app.version_string)
    w("#define SKR_NX %d" % NX)
    w("#define SKR_NY %d" % NY)
    for ci, c in enumerate(CASES):
        m = c["mesh"]
        w("static const float skr_%d_verts[][3] = { %s };" % (ci, vec_list(m["verts"])))
        gw = []
        for v, gs in enumerate(m["groups"]):
            for g, wt in gs:
                gw.append("{%d, %d, %s}" % (v, g, f9(wt)))
        w("static const SkrWeight skr_%d_weights[] = { %s };" % (ci, ", ".join(gw) if gw else "{-1, -1, 0}"))
        ks = c["keys"]
        for ki, k in enumerate(ks["keys"]):
            w("static const float skr_%d_k%d[][3] = { %s };" % (ci, ki, vec_list(k["co"])))
        keys = []
        for ki, k in enumerate(ks["keys"]):
            keys.append('{"%s", %s, %s, %s, "%s", %d, %d, %d, %s, %d, skr_%d_k%d}' % (
                k["name"], f9(k["value"]), f9(k["min"]), f9(k["max"]), k["vgroup"], k["rel"], 1 if k["mute"] else 0,
                INTERP[k["interp"]], f9(k["frame"]), 1 if k["lock"] else 0, ci, ki))
        w("static const SkrKey skr_%d_keys[] = { %s };" % (ci, ", ".join(keys) if keys else '{0}'))
        if c["kind"] == "eval":
            w("static const float skr_%d_result[][3] = { %s };" % (ci, vec_list(c["result"])))
        else:
            r = c["result"]
            w("static const float skr_%d_rmesh[][3] = { %s };" % (ci, vec_list(r["mesh"])))
            rk = r["keys"]
            for ki, k in enumerate(rk["keys"]):
                w("static const float skr_%d_r%d[][3] = { %s };" % (ci, ki, vec_list(k["co"])))
            keys = []
            for ki, k in enumerate(rk["keys"]):
                keys.append('{"%s", %s, %s, %s, "%s", %d, %d, %d, %s, %d, skr_%d_r%d}' % (
                    k["name"], f9(k["value"]), f9(k["min"]), f9(k["max"]), k["vgroup"], k["rel"], 1 if k["mute"] else 0,
                    INTERP[k["interp"]], f9(k["frame"]), 1 if k["lock"] else 0, ci, ki))
            w("static const SkrKey skr_%d_rkeys[] = { %s };" % (ci, ", ".join(keys) if keys else '{0}'))
    w("static const SkrCase SKR_CASES[] = {")
    for ci, c in enumerate(CASES):
        ks = c["keys"]
        nv = len(c["mesh"]["verts"])
        nw = sum(len(gs) for gs in c["mesh"]["groups"])
        if c["kind"] == "eval":
            tail = "skr_%d_result, 0, NULL, NULL, 0, 0" % ci
        else:
            rk = c["result"]["keys"]
            tail = "NULL, 1, skr_%d_rmesh, skr_%d_rkeys, %d, %d" % (ci, ci, len(rk["keys"]), rk["active"])
        w('    {"%s", %d, skr_%d_verts, skr_%d_weights, %d, skr_%d_keys, %d, %d, %s, %d, %d, %s},' % (
            c["name"], nv, ci, ci, nw, ci, len(ks["keys"]), 1 if ks["relative"] else 0, f9(ks["eval_time"]),
            1 if ks["lock"] else 0, ks["active"], tail))
    w("};")
    with open(path, "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")


if not NO_RUN:
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    write(argv[0] if argv else "shapekey_ref.inc")
    print("shapekey_ref: %d cases" % len(CASES))
