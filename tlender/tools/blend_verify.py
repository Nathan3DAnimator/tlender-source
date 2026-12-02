# Opens a .blend written by Tlender's exporter in the Blender of its version and compares it with the values Tlender
# expected (the JSON `tlender_tests blend-export <folder>` writes next to the files). Then saves it again and reopens
# the copy (Blender must be able to write what it read).
#
#   blender -b --factory-startup --python tools/blend_verify.py -- <file.blend> <expected.json> <resave.blend>
#
# Prints "BLEND_VERIFY OK <checks>" or "BLEND_VERIFY FAIL <failures>/<checks>" with one line per failure.
import json
import math
import os
import sys
import traceback

import bpy

failures = []
info = []
checks = [0]


def check(cond, msg):
    checks[0] += 1
    if not cond:
        failures.append(msg)


def close(a, b, tol=1e-4):
    return abs(a - b) <= tol * max(1.0, abs(b))


def close_list(a, b, tol=1e-4):
    return len(a) == len(b) and all(close(x, y, tol) for x, y in zip(a, b))


def args():
    argv = sys.argv[sys.argv.index("--") + 1:]
    return argv[0], argv[1], argv[2]


def fcurves_of(idb):
    ad = idb.animation_data
    if not ad or not ad.action:
        return []
    act = ad.action
    slot = getattr(ad, "action_slot", None)
    if slot is not None and hasattr(act, "layers") and len(act.layers):
        for layer in act.layers:
            for strip in layer.strips:
                cb = strip.channelbag(slot)
                if cb:
                    return list(cb.fcurves)
        return []
    return list(getattr(act, "fcurves", []))


def channel_path(bone, channel):
    if not bone:
        group, axis = divmod(channel, 3)
        return ["location", "rotation_euler", "scale"][group], axis
    pre = 'pose.bones["%s"].' % bone
    if channel == 9:
        return pre + "rotation_quaternion", 0
    group, axis = divmod(channel, 3)
    if group == 1:
        return pre + "rotation_quaternion", axis + 1
    return pre + ["location", "", "scale"][group], axis


def mat_cols(m):
    # Blender's Matrix is row-major in Python; Tlender writes column-major (m[c*4+r])
    return [m[r][c] for c in range(4) for r in range(4)]


def verify(exp):
    scene = bpy.context.scene
    check(scene.frame_start == exp["frame_start"], "frame_start %d != %d" % (scene.frame_start, exp["frame_start"]))
    check(scene.frame_end == exp["frame_end"], "frame_end %d != %d" % (scene.frame_end, exp["frame_end"]))
    fps = scene.render.fps / scene.render.fps_base
    check(close(fps, exp["fps"], 1e-3), "fps %g != %g" % (fps, exp["fps"]))
    check(len(scene.timeline_markers) == exp["markers"], "marcadores %d != %d" % (len(scene.timeline_markers), exp["markers"]))
    scene.frame_set(exp["frame_current"])
    dg = bpy.context.evaluated_depsgraph_get()

    names = {eo["name"] for eo in exp["objects"]}  # the widgets of built-in bone shapes are made by the export
    objs = [o for o in bpy.data.objects if (o.name in names or not o.name.startswith("WGT-")) and not o.name.endswith("_spline")]
    check(len(objs) == len(exp["objects"]), "objetos %d != %d" % (len(objs), len(exp["objects"])))
    for eo in exp["objects"]:
        ob = bpy.data.objects.get(eo["name"])
        check(ob is not None, "objeto %s ausente" % eo["name"])
        if ob is None:
            continue
        n = ob.name
        check(ob.type == eo["type"], "%s: tipo %s != %s" % (n, ob.type, eo["type"]))
        check((ob.parent.name if ob.parent else "") == eo["parent"], "%s: pai %s != %s" % (n, ob.parent, eo["parent"]))
        if eo["parent_bone"]:
            check(ob.parent_type == "BONE" and ob.parent_bone == eo["parent_bone"], "%s: osso pai %s" % (n, ob.parent_bone))
        check(ob.hide_get() == eo["hidden"], "%s: oculto %s != %s" % (n, ob.hide_get(), eo["hidden"]))
        if "world" in eo:
            got = mat_cols(ob.matrix_world)
            check(close_list(got, eo["world"], 1e-3), "%s: matriz do mundo\n   %s\n   %s" % (n, [round(x, 4) for x in got],
                                                                                     [round(x, 4) for x in eo["world"]]))
        if "mesh" in eo:
            me = ob.data
            em = eo["mesh"]
            check(len(me.vertices) == em["verts"], "%s: vértices %d != %d" % (n, len(me.vertices), em["verts"]))
            check(len(me.edges) == em["edges"], "%s: arestas %d != %d" % (n, len(me.edges), em["edges"]))
            check(len(me.polygons) == em["faces"], "%s: faces %d != %d" % (n, len(me.polygons), em["faces"]))
            check(len(me.loops) == em["loops"], "%s: cantos %d != %d" % (n, len(me.loops), em["loops"]))
            co = [sum(v.co[i] for v in me.vertices) for i in range(3)]
            check(close_list(co, em["co_sum"], 1e-3), "%s: soma das posições %s != %s" % (n, co, em["co_sum"]))
            if me.uv_layers.active:
                uv = me.uv_layers.active.data
                s = [sum(l.uv[i] for l in uv) for i in range(2)]
                check(close_list(s, em["uv_sum"], 1e-3), "%s: soma das UVs %s != %s" % (n, s, em["uv_sum"]))
                pins = me.uv_layers.active.pin if hasattr(me.uv_layers.active, "pin") else None
                if pins is not None:
                    np_ = sum(1 for p in pins if p.value)
                    check(np_ == em["pins"], "%s: pins de UV %d != %d" % (n, np_, em["pins"]))
            seams = sum(1 for e in me.edges if e.use_seam)
            check(seams == em["seams"], "%s: seams %d != %d" % (n, seams, em["seams"]))
            ws = sum(g.weight for v in me.vertices for g in v.groups)
            check(close(ws, em["weight_sum"], 1e-3), "%s: soma dos pesos %g != %g" % (n, ws, em["weight_sum"]))
            check(len(ob.vertex_groups) == em["groups"], "%s: grupos %d != %d" % (n, len(ob.vertex_groups), em["groups"]))
            ms = sum(p.material_index for p in me.polygons)
            check(ms == em["mat_sum"], "%s: índices de material %d != %d" % (n, ms, em["mat_sum"]))
            if len(me.polygons):
                sm = all(p.use_smooth == em["smooth"] for p in me.polygons)
                check(sm, "%s: suavização != %s" % (n, em["smooth"]))
            slots = [s.material.name if s.material else "" for s in ob.material_slots]
            check(slots == eo["materials"], "%s: materiais %s != %s" % (n, slots, eo["materials"]))
            if "modifier" in eo:
                mods = [m for m in ob.modifiers if m.type == "ARMATURE"]
                check(len(mods) == 1 and (mods[0].object.name if mods[0].object else "") == eo["modifier"],
                      "%s: modificador Armature" % n)
            if "eval_verts" in eo:
                ev = ob.evaluated_get(dg).data
                worst = 0.0
                for idx, x, y, z in eo["eval_verts"]:
                    c = ev.vertices[int(idx)].co
                    worst = max(worst, abs(c.x - x), abs(c.y - y), abs(c.z - z))
                check(worst < 1e-3, "%s: deformação pela armature difere %.5f m" % (n, worst))
        if "light" in eo:
            la, el = ob.data, eo["light"]
            check(la.type == el["type"], "%s: tipo de luz %s" % (n, la.type))
            check(close(la.energy, el["energy"]), "%s: potência %g != %g" % (n, la.energy, el["energy"]))
            check(close(la.shadow_soft_size, el["radius"]), "%s: raio %g != %g" % (n, la.shadow_soft_size, el["radius"]))
            check(close_list(list(la.color), el["color"]), "%s: cor %s" % (n, list(la.color)))
        if "lens" in eo:
            check(close(ob.data.lens, eo["lens"]), "%s: lente %g != %g" % (n, ob.data.lens, eo["lens"]))
        if "bones" in eo:
            arm = ob.data
            check(len(arm.bones) == len(eo["bones"]), "%s: ossos %d != %d" % (n, len(arm.bones), len(eo["bones"])))
            # The evaluated pose (constraints, drivers, IK): Blender's and Tlender's solvers differ, so this is reported
            obe = ob.evaluated_get(dg)
            worst, worst_bone = 0.0, ""
            for eb in eo["bones"]:
                pb = obe.pose.bones.get(eb["name"])
                if pb is None or "pose_matrix" not in eb:
                    continue
                got = mat_cols(pb.matrix)
                d = max(abs(a - b) for a, b in zip(got, eb["pose_matrix"]))
                if d > worst:
                    worst, worst_bone = d, eb["name"]
            info.append("%s: maior diferença da pose avaliada %.4f (%s)" % (n, worst, worst_bone))
            if exp.get("strict_pose"):
                check(worst < 2e-3, "%s: pose avaliada difere %.4f (%s)" % (n, worst, worst_bone))
            for eb in eo["bones"]:
                b = arm.bones.get(eb["name"])
                check(b is not None, "%s: osso %s ausente" % (n, eb["name"]))
                if b is None:
                    continue
                bn = "%s:%s" % (n, b.name)
                check((b.parent.name if b.parent else "") == eb["parent"], "%s: pai %s" % (bn, b.parent))
                got = mat_cols(b.matrix_local)
                check(close_list(got, eb["matrix_local"], 1e-4), "%s: matrix_local\n   %s\n   %s" % (
                    bn, [round(x, 5) for x in got], [round(x, 5) for x in eb["matrix_local"]]))
                check(b.use_connect == eb["connected"], "%s: conectado %s" % (bn, b.use_connect))
                check(b.use_deform == eb["deform"], "%s: deformar %s" % (bn, b.use_deform))
                check(b.bbone_segments == eb["segments"], "%s: segmentos %d" % (bn, b.bbone_segments))
                hide = b.hide
                check(hide == eb["hide"], "%s: oculto %s" % (bn, hide))
                pb = ob.pose.bones.get(b.name)
                check(pb is not None, "%s: canal de pose ausente" % bn)
                if pb is None:
                    continue
                check(close_list(list(pb.location), eb["loc"], 1e-3), "%s: loc %s != %s" % (bn, list(pb.location), eb["loc"]))
                q = list(pb.rotation_quaternion)
                eq = eb["quat"]
                same = close_list(q, eq, 1e-3) or close_list([-x for x in q], eq, 1e-3)
                check(same, "%s: quatérnio %s != %s" % (bn, q, eq))
                check(close_list(list(pb.scale), eb["scale"], 1e-3), "%s: escala %s != %s" % (bn, list(pb.scale), eb["scale"]))
                bb = [pb.bbone_curveinx, pb.bbone_curveinz, pb.bbone_curveoutx, pb.bbone_curveoutz, pb.bbone_rollin,
                      pb.bbone_rollout, pb.bbone_easein, pb.bbone_easeout]
                check(close_list(bb, eb["bbone"], 1e-3), "%s: forma B-Bone %s != %s" % (bn, bb, eb["bbone"]))
                cons = [c.name for c in pb.constraints]
                check(cons == eb["constraints"], "%s: restrições %s != %s" % (bn, cons, eb["constraints"]))
                pal = b.color.palette
                epal = "DEFAULT" if eb["color"] == 0 else "CUSTOM" if eb["color"] == -1 else "THEME%02d" % eb["color"]
                check(pal == epal, "%s: cor %s != %s" % (bn, pal, epal))

    for em in exp["materials"]:
        ma = bpy.data.materials.get(em["name"])
        if ma is None:
            continue  # materials no object uses are not written
        nt = ma.node_tree
        check(len(nt.nodes) == em["nodes"], "material %s: nodes %d != %d" % (ma.name, len(nt.nodes), em["nodes"]))
        check(len(nt.links) == em["links"], "material %s: ligações %d != %d" % (ma.name, len(nt.links), em["links"]))
        check(sorted(n.bl_idname for n in nt.nodes) == sorted(em["types"]), "material %s: tipos de node" % ma.name)
        if "base_color" in em:
            out = [n for n in nt.nodes if n.bl_idname == "ShaderNodeOutputMaterial"]
            bsdf = None
            if out and out[0].inputs["Surface"].links:
                bsdf = out[0].inputs["Surface"].links[0].from_node
            check(bsdf is not None and bsdf.bl_idname == "ShaderNodeBsdfPrincipled", "material %s: Principled" % ma.name)
            if bsdf is not None:
                bc = list(bsdf.inputs["Base Color"].default_value)
                check(close_list(bc, em["base_color"], 1e-4), "material %s: cor base %s" % (ma.name, bc))
                check(close(bsdf.inputs["Roughness"].default_value, em["roughness"]), "material %s: rugosidade" % ma.name)
                check(bsdf.distribution == em["distribution"], "material %s: distribuição %s" % (ma.name, bsdf.distribution))

    for ea in exp["actions"]:
        ob = bpy.data.objects.get(ea["object"])
        check(ob is not None and ob.animation_data and ob.animation_data.action and ob.animation_data.action.name == ea["name"],
              "action %s em %s" % (ea["name"], ea["object"]))
        if ob is None or not ob.animation_data:
            continue
        fcs = fcurves_of(ob)
        for ec in ea["curves"]:
            path, index = channel_path(ec["bone"], ec["channel"])
            fc = [f for f in fcs if f.data_path == path and f.array_index == index]
            check(len(fc) == 1, "action %s: curva %s[%d] ausente" % (ea["name"], path, index))
            if len(fc) != 1:
                continue
            check(len(fc[0].keyframe_points) == ec["keys"], "action %s: %s[%d] keys %d != %d" % (
                ea["name"], path, index, len(fc[0].keyframe_points), ec["keys"]))
            worst = 0.0
            for fr, val in ec["samples"]:
                worst = max(worst, abs(fc[0].evaluate(fr) - val) / max(1.0, abs(val)))
            check(worst < 1e-3, "action %s: %s[%d] avaliada difere %.5f" % (ea["name"], path, index, worst))

    nd = sum(len(o.animation_data.drivers) for o in bpy.data.objects if o.animation_data)
    check(nd == exp["drivers"], "drivers %d != %d" % (nd, exp["drivers"]))
    for ep in exp["props"]:
        ob = bpy.data.objects.get(ep["object"])
        if ob is None:
            continue
        owner = ob.pose.bones.get(ep["bone"]) if ep["bone"] else ob
        check(owner is not None and ep["name"] in owner, "propriedade %s ausente" % ep["name"])
        if owner is not None and ep["name"] in owner:
            v = owner[ep["name"]]
            check(close(float(v), ep["value"], 1e-3), "propriedade %s: %s != %g" % (ep["name"], v, ep["value"]))


# --- RNA expectations ---------------------------------------------------------------------------------------------

def sock(node, identifier, is_output):
    for s in (node.outputs if is_output else node.inputs):
        if s.identifier == identifier:
            return s.default_value if hasattr(s, "default_value") else None
    return MISSING


def has_link(tree, fi, fid, ti, tid):
    fn, tn = tree.nodes[fi], tree.nodes[ti]
    return any(l.from_node == fn and l.to_node == tn and l.from_socket.identifier == fid and l.to_socket.identifier == tid
               for l in tree.links)


class _Missing:
    pass


MISSING = _Missing()
missing_sockets = [0]
missing_names = set()


def flat(v):
    """A value as a plain Python value (numbers, strings, lists; Matrix column-major like Tlender)."""
    if v is None:
        return ""
    if isinstance(v, (bool, int, float, str)):
        return v
    if hasattr(v, "name") and isinstance(getattr(v, "name"), str) and hasattr(v, "bl_rna") and isinstance(v, bpy.types.ID):
        return v.name
    try:
        import mathutils
        if isinstance(v, mathutils.Matrix):
            return [v[r][c] for c in range(len(v[0])) for r in range(len(v))]
    except ImportError:
        pass
    if isinstance(v, set):
        return sorted(v)
    try:
        return [flat(x) for x in v]
    except TypeError:
        return v


def same(got, exp):
    if isinstance(exp, bool) or isinstance(got, bool):
        return bool(got) == bool(exp)
    if isinstance(exp, (int, float)) and not isinstance(exp, bool):
        if isinstance(got, list) and len(got) == 1:
            got = got[0]
        return isinstance(got, (int, float)) and close(float(got), float(exp), 1e-4)
    if isinstance(exp, str):
        return got == exp
    if isinstance(exp, list):
        if not isinstance(got, list):
            got = [got]
        if len(exp) == 1 and len(got) > 1:
            got = got[:1]
        return len(got) == len(exp) and all(same(g, e) for g, e in zip(got, exp))
    return got == exp


def verify_rna(items):
    for it in items:
        try:
            o = eval(it["at"], {"bpy": bpy})
        except Exception as e:
            check(False, "%s: não encontrado (%s)" % (it["at"], e))
            continue
        if o is None:
            check(False, "%s: não encontrado" % it["at"])
            continue
        env = {"o": o, "bpy": bpy, "os": os, "sock": sock, "has_link": has_link}
        for key, exp in it["props"].items():
            try:
                got = eval(key, env)
            except Exception as e:
                check(False, "%s :: %s: erro %s" % (it["at"], key, e))
                continue
            if got is MISSING:  # a socket this version doesn't have
                missing_names.add(key.split("'")[1] if "'" in key else key)
                missing_sockets[0] += 1
                continue
            got = flat(got)
            check(same(got, exp), "%s :: %s = %r, esperado %r" % (it["at"], key, got, exp))


def main():
    path, exp_path, resave = args()
    try:
        bpy.ops.wm.open_mainfile(filepath=path, load_ui=False)
    except Exception as e:
        print("BLEND_VERIFY FAIL abrir: %s" % e)
        return
    with open(exp_path, encoding="utf-8") as fp:
        exp = json.load(fp)
    try:
        verify(exp)
        verify_rna(exp.get("rna", []))
    except Exception:
        failures.append("exceção: " + traceback.format_exc())
    # Blender writes what it read, and reads it back
    try:
        count = len(bpy.data.objects)
        bpy.ops.wm.save_as_mainfile(filepath=resave, copy=True)
        bpy.ops.wm.open_mainfile(filepath=resave, load_ui=False)
        check(len(bpy.data.objects) == count, "regravado: objetos %d != %d" % (len(bpy.data.objects), count))
    except Exception as e:
        failures.append("regravar: %s" % e)
    for line in info:
        print("  i " + line)
    if failures:
        print("BLEND_VERIFY FAIL %d/%d" % (len(failures), checks[0]))
        for f in failures[:60]:
            print("  - " + f)
    else:
        print("BLEND_VERIFY OK %d (entradas de node que esta versão não tem: %d %s)" % (checks[0], missing_sockets[0],
                                                                                  sorted(missing_names)))


main()
