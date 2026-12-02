# Generates the .blend files of Tlender's importer tests, one folder per Blender version, each file with a JSON
# reference dumped by the Blender that wrote it.
#
#   blender -b --factory-startup --python tools/gen_blend_import_tests.py -- [<out_root>] [--big | --big-only]
#   blender -b --factory-startup --python tools/gen_blend_import_tests.py -- --dump <file.blend> <file.json>
#
# Writes <out_root>/v<MAJOR><MINOR 2 digits>/ (v400, v402, v405, v500, v501, v503...):
#   scene.blend   primitives, transforms in every rotation mode, deltas, hierarchy, hidden objects, collections,
#                 cameras, every light type and area shape, empties, unsupported objects, world, render settings,
#                 materials with node trees (Principled, textures, ramps, mixes, math, image with a relative path),
#                 several material slots, UV maps, seams, smooth/flat faces, modifiers, markers
#   rig.blend     an armature with B-Bones, bone collections, custom properties, constraints of every kind on bones
#                 and objects, drivers, a skinned mesh, a mesh parented to a bone, and actions with every key option
#   big.blend     (--big) a 1M-triangle grid, to time the import
# The shared texture is <out_root>/textures/checker.png (referenced as "//../textures/checker.png").
#
# The JSON holds the data as Blender's RNA sees it, plus world matrices of every object, pose matrices of every bone
# and the deformed vertices of the skinned mesh at a few frames (SAMPLE_FRAMES), which the test compares with
# Tlender's evaluation.
import json
import math
import os
import sys
import time

import bpy
import bmesh
from mathutils import Euler, Matrix, Quaternion, Vector

SAMPLE_FRAMES = [1, 6, 12, 19, 30]
V = bpy.app.version


def args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    pos = [a for a in argv if not a.startswith("--")]
    root = pos[0] if pos else os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tests", "data", "blend")
    return os.path.abspath(root), "--big" in argv or "--big-only" in argv, "--big-only" in argv


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def mat_rows(m):
    return [r6(m[r][c]) for r in range(len(m)) for c in range(len(m[0]))]


# ---------------------------------------------------------------------------
# Version helpers
# ---------------------------------------------------------------------------

def action_fcurves(act, slot=None):
    """F-curves of an action (of a slot for layered actions)."""
    if act is None:
        return []
    if hasattr(act, "layers") and len(act.layers):
        out = []
        for layer in act.layers:
            for strip in layer.strips:
                slots = [slot] if slot is not None else list(act.slots)
                for s in slots:
                    cb = strip.channelbag(s) if s is not None else None
                    if cb:
                        out.extend(cb.fcurves)
        return out
    return list(getattr(act, "fcurves", []))


def owner_fcurves(idb):
    ad = idb.animation_data
    if not ad or not ad.action:
        return []
    return action_fcurves(ad.action, getattr(ad, "action_slot", None))


def find_fcurve(idb, path, index):
    for fc in owner_fcurves(idb):
        if fc.data_path == path and fc.array_index == index:
            return fc
    return None


def key(idb, path, frame, value, index=-1, interp=None):
    """Keys a property (value for one index or the whole vector) and returns the new keyframe points."""
    if path.endswith('"]'):  # custom property
        cut = path.rfind('["')
        owner = idb.path_resolve(path[:cut]) if cut > 0 else idb
        owner[path[cut + 2:-2]] = value
    else:
        cut = path.rfind(".")
        owner = idb.path_resolve(path[:cut]) if cut > 0 else idb
        attr = path[cut + 1:]
        if index >= 0:
            getattr(owner, attr)[index] = value
        else:
            setattr(owner, attr, value)
    idb.keyframe_insert(path, index=index, frame=frame)
    pts = []
    for fc in owner_fcurves(idb):
        if fc.data_path == path and (index < 0 or fc.array_index == index):
            for k in fc.keyframe_points:
                if abs(k.co[0] - frame) < 1e-4:
                    if interp:
                        k.interpolation = interp
                    pts.append(k)
    return pts


# ---------------------------------------------------------------------------
# Reference dump
# ---------------------------------------------------------------------------

def socket_value(s):
    if not hasattr(s, "default_value"):
        return None
    v = s.default_value
    if isinstance(v, str):
        return None
    try:
        return [r6(x) for x in v]
    except TypeError:
        if isinstance(v, bool):
            return 1.0 if v else 0.0
        if isinstance(v, (int, float)):
            return r6(v)
        return None


NODE_PROPS = ("operation", "blend_type", "data_type", "clamp_factor", "clamp_result", "use_clamp", "clamp_type",
              "interpolation_type", "clamp", "interpolation", "extension", "projection", "vector_type", "invert",
              "distribution", "subsurface_method", "noise_dimensions", "noise_type", "normalize", "feature",
              "distance", "voronoi_dimensions", "gradient_type", "wave_type", "bands_direction", "rings_direction",
              "wave_profile", "mode", "factor_mode", "is_active_output", "target")


def dump_tree(nt):
    nodes = []
    for n in nt.nodes:
        d = {"name": n.name, "idname": n.bl_idname, "label": n.label, "location": vec(n.location),
             "parent": n.parent.name if n.parent else None, "props": {}, "inputs": {}, "outputs": {}}
        for p in NODE_PROPS:
            if hasattr(n, p):
                v = getattr(n, p)
                d["props"][p] = v if isinstance(v, (str, bool, int)) else r6(v)
        for s in n.inputs:
            if s.enabled:
                d["inputs"][s.identifier] = socket_value(s)
        for s in n.outputs:
            if s.enabled:
                d["outputs"][s.identifier] = socket_value(s)
        if n.bl_idname == "ShaderNodeValToRGB":
            cr = n.color_ramp
            d["ramp"] = {"interpolation": cr.interpolation,
                         "stops": [[r6(e.position)] + vec(e.color) for e in cr.elements]}
        if n.bl_idname == "ShaderNodeTexImage" and n.image:
            d["image"] = {"name": n.image.name, "filepath": n.image.filepath,
                          "abs": os.path.normpath(bpy.path.abspath(n.image.filepath)),
                          "colorspace": n.image.colorspace_settings.name}
        nodes.append(d)
    links = [{"from": l.from_node.name, "from_socket": l.from_socket.identifier, "to": l.to_node.name,
              "to_socket": l.to_socket.identifier} for l in nt.links if l.is_valid]
    return {"nodes": nodes, "links": links}


def idprops(owner):
    out = {}
    keys = owner.keys()
    for k in keys:
        if k.startswith("_") or k in ("cycles", "cycles_visibility"):
            continue
        v = owner[k]
        if isinstance(v, bool):
            t = "BOOL"
        elif isinstance(v, int):
            t = "INT"
        elif isinstance(v, float):
            t = "FLOAT"
        else:
            out[k] = {"type": "OTHER"}
            continue
        d = {"type": t, "value": r6(v)}
        try:
            ui = owner.id_properties_ui(k).as_dict()
            for f in ("min", "max", "soft_min", "soft_max", "default", "description"):
                if f in ui:
                    d[f] = ui[f] if isinstance(ui[f], str) else r6(ui[f])
        except Exception:
            pass
        out[k] = d
    return out


def dump_fcurve(fc):
    keys = []
    for k in fc.keyframe_points:
        keys.append({"co": [round(k.co[0], 4), r6(k.co[1])], "left": [r6(k.handle_left[0]), r6(k.handle_left[1])],
                     "right": [r6(k.handle_right[0]), r6(k.handle_right[1])], "interp": k.interpolation,
                     "easing": k.easing, "hl": k.handle_left_type, "hr": k.handle_right_type, "type": k.type,
                     "back": r6(k.back), "amplitude": r6(k.amplitude), "period": r6(k.period)})
    mods = []
    for m in fc.modifiers:
        d = {"type": m.type, "mute": m.mute}
        if m.type == "CYCLES":
            d.update(mode_before=m.mode_before, mode_after=m.mode_after, cycles_before=m.cycles_before,
                     cycles_after=m.cycles_after)
        elif m.type == "NOISE":
            d.update(blend_type=m.blend_type, scale=r6(m.scale), strength=r6(m.strength), phase=r6(m.phase),
                     offset=r6(m.offset), depth=m.depth)
        mods.append(d)
    return {"path": fc.data_path, "index": fc.array_index, "extrapolation": fc.extrapolation, "mute": fc.mute,
            "lock": fc.lock, "keys": keys, "modifiers": mods}


def dump_driver(fc):
    d = fc.driver
    out = {"path": fc.data_path, "index": fc.array_index, "type": d.type, "expression": d.expression,
           "keys": [[r6(k.co[0]), r6(k.co[1])] for k in fc.keyframe_points], "variables": []}
    for v in d.variables:
        vd = {"name": v.name, "type": v.type, "targets": []}
        n = 2 if v.type in ("ROTATION_DIFF", "LOC_DIFF") else 1
        for t in list(v.targets)[:n]:
            vd["targets"].append({"id": t.id.name if t.id else None, "data_path": t.data_path,
                                  "bone_target": t.bone_target, "transform_type": t.transform_type,
                                  "transform_space": t.transform_space, "rotation_mode": t.rotation_mode})
        out["variables"].append(vd)
    return out


def con_target(c):
    d = {}
    if hasattr(c, "target"):
        d["target"] = c.target.name if c.target else None
    if hasattr(c, "subtarget"):
        d["subtarget"] = c.subtarget
    return d


CON_FIELDS = ("pole_target", "pole_subtarget", "pole_angle", "chain_count", "iterations", "use_tail", "use_stretch",
              "use_x", "use_y", "use_z", "invert_x", "invert_y", "invert_z", "use_offset", "mix_mode", "track_axis",
              "up_axis", "use_target_z", "lock_axis", "use_min_x", "use_max_x", "use_min_y", "use_max_y", "use_min_z",
              "use_max_z", "min_x", "max_x", "min_y", "max_y", "min_z", "max_z", "use_limit_x", "use_limit_y",
              "use_limit_z", "head_tail", "volume", "bulge", "distance", "limit_mode", "free_axis", "mode",
              "map_from", "map_to", "map_to_x_from", "map_to_y_from", "map_to_z_from", "use_motion_extrapolate",
              "mix_mode_rot", "mix_mode_scale", "from_min_x", "from_max_x", "to_min_x", "to_max_x",
              "from_min_x_rot", "from_max_x_rot", "to_min_z_rot", "to_max_z_rot", "from_min_y_scale",
              "to_min_x_scale", "to_max_x_scale", "transform_channel", "frame_start", "frame_end", "use_scale_x",
              "use_scale_y", "use_scale_z", "use_location_x", "use_location_y", "use_location_z",
              "use_transform_limit", "inverse_matrix", "use_deform_preserve_volume")


def dump_constraint(c):
    d = {"name": c.name, "type": c.type, "influence": r6(c.influence), "mute": c.mute,
         "owner_space": getattr(c, "owner_space", None), "target_space": getattr(c, "target_space", None)}
    d.update(con_target(c))
    for f in CON_FIELDS:
        if hasattr(c, f):
            v = getattr(c, f)
            if hasattr(v, "name") and not isinstance(v, str):
                v = v.name
            elif isinstance(v, Matrix):
                v = mat_rows(v)
            elif isinstance(v, float):
                v = r6(v)
            d[f] = v
    if c.type == "ACTION":
        d["action"] = c.action.name if c.action else None
        d["min"] = r6(c.min)
        d["max"] = r6(c.max)
    if c.type == "ARMATURE":
        d["targets"] = [{"target": t.target.name if t.target else None, "subtarget": t.subtarget,
                         "weight": r6(t.weight)} for t in c.targets]
    return d


def world_matrix(ob):
    # Blender 4.1+ keeps the world matrix only at runtime: an object it does not evaluate (in a collection hidden in
    # viewports, as the hidden layers of a 2.7x file become) reads as identity. Its transform, through its parents.
    m = ob.matrix_world
    if ob.visible_get() or m != Matrix.Identity(4) or ob.constraints or ob.parent_type not in ("OBJECT", "ARMATURE"):
        return m
    w = ob.matrix_basis
    if ob.parent:
        w = world_matrix(ob.parent) @ ob.matrix_parent_inverse @ w
    return w


def dump(path):
    sc = bpy.context.scene
    vl = bpy.context.view_layer
    r = sc.render
    world = {"color": None, "strength": None}
    if sc.world:
        world["color"] = vec(sc.world.color)
        if sc.world.node_tree:
            for n in sc.world.node_tree.nodes:
                if n.type == "BACKGROUND":
                    world["color"] = vec(n.inputs["Color"].default_value[:3])
                    world["strength"] = r6(n.inputs["Strength"].default_value)
                    break
    cy = getattr(sc, "cycles", None)
    data = {
        "blender": bpy.app.version_string, "version": V[0] * 100 + V[1], "scene": sc.name,
        "camera": sc.camera.name if sc.camera else None,
        "active": vl.objects.active.name if vl.objects.active else None,
        "render": {"engine": r.engine, "res_x": r.resolution_x, "res_y": r.resolution_y,
                   "percent": r.resolution_percentage, "fps": r6(r.fps / r.fps_base), "frame_start": sc.frame_start,
                   "frame_end": sc.frame_end, "frame_current": sc.frame_current,
                   "samples": cy.samples if (cy and r.engine == "CYCLES") else sc.eevee.taa_render_samples,
                   "max_bounces": cy.max_bounces if cy else None, "diffuse_bounces": cy.diffuse_bounces if cy else None,
                   "view_transform": sc.view_settings.view_transform, "exposure": r6(sc.view_settings.exposure)},
        "world": world,
        "markers": [{"name": m.name, "frame": m.frame} for m in sorted(sc.timeline_markers, key=lambda m: m.frame)],
        "sample_frames": SAMPLE_FRAMES,
        "objects": [], "materials": [], "actions": [],
    }
    frame0 = sc.frame_current
    mats = []
    for ob in sc.objects:
        o = {"name": ob.name, "type": ob.type, "parent": ob.parent.name if ob.parent else None,
             "parent_type": ob.parent_type, "parent_bone": ob.parent_bone, "matrix": mat_rows(world_matrix(ob)),
             "matrix_parent_inverse": mat_rows(ob.matrix_parent_inverse), "location": vec(ob.location),
             "rotation_mode": ob.rotation_mode, "rotation_euler": vec(ob.rotation_euler),
             "rotation_quaternion": vec(ob.rotation_quaternion), "scale": vec(ob.scale),
             "visible": ob.visible_get(), "selected": ob.select_get(), "color": vec(ob.color),
             "modifiers": [m.type for m in ob.modifiers], "constraints": [dump_constraint(c) for c in ob.constraints],
             "props": idprops(ob), "show_in_front": ob.show_in_front,
             "empty_display_size": r6(ob.empty_display_size),
             "instance_collection": ob.instance_collection.name if ob.instance_collection else None}
        ad = ob.animation_data
        if ad:
            o["action"] = ad.action.name if ad.action else None
            o["fcurves"] = [dump_fcurve(fc) for fc in owner_fcurves(ob)]
            o["drivers"] = [dump_driver(fc) for fc in ad.drivers]
            o["nla_strips"] = sum(len(t.strips) for t in ad.nla_tracks)
        for m in ob.modifiers:
            if m.type == "ARMATURE":
                o["armature_modifier"] = {"name": m.name, "object": m.object.name if m.object else None,
                                          "use_vertex_groups": m.use_vertex_groups,
                                          "use_bone_envelopes": m.use_bone_envelopes,
                                          "use_deform_preserve_volume": m.use_deform_preserve_volume}
        if ob.type == "MESH":
            me = ob.data
            n = len(me.vertices)
            co = [0.0] * (3 * n)
            me.vertices.foreach_get("co", co)
            sizes = [0] * len(me.polygons)
            me.polygons.foreach_get("loop_total", sizes)
            smooth = [False] * len(me.polygons)
            me.polygons.foreach_get("use_smooth", smooth)
            mi = [0] * len(me.polygons)
            me.polygons.foreach_get("material_index", mi)
            seams = sum(1 for e in me.edges if e.use_seam)
            sharp = sum(1 for e in me.edges if e.use_edge_sharp)
            uv_render = next((u.name for u in me.uv_layers if u.active_render), None)
            uvl = me.uv_layers.get(uv_render) if uv_render else None
            first_uvs = []
            if uvl:
                for i in range(min(len(me.loops), 64)):
                    first_uvs.append(vec(uvl.data[i].uv))
            groups = []
            for g in ob.vertex_groups:
                tot = 0.0
                cnt = 0
                for v in me.vertices:
                    for ge in v.groups:
                        if ge.group == g.index:
                            tot += ge.weight
                            cnt += 1
                groups.append({"name": g.name, "count": cnt, "sum": r6(tot)})
            o["mesh"] = {"name": me.name, "verts": n, "edges": len(me.edges), "faces": len(me.polygons),
                         "corners": len(me.loops), "tris": sum(s - 2 for s in sizes), "loose_edges": sum(1 for e in me.edges if e.is_loose),
                         "bmin": [r6(min(co[i::3])) for i in range(3)] if n else [0, 0, 0],
                         "bmax": [r6(max(co[i::3])) for i in range(3)] if n else [0, 0, 0],
                         "first_verts": [vec(co[i * 3:i * 3 + 3]) for i in range(min(n, 16))],
                         "face_sizes": sizes[:32], "smooth_faces": sum(1 for s in smooth if s),
                         "material_indices": mi, "seams": seams, "sharp_edges": sharp,
                         "uv_maps": [u.name for u in me.uv_layers], "uv_render": uv_render,
                         "uv_active": me.uv_layers.active.name if me.uv_layers.active else None,
                         "first_uvs": first_uvs, "vertex_groups": groups}
            o["materials"] = [s.material.name if s.material else None for s in ob.material_slots]
            for s in ob.material_slots:
                if s.material and s.material not in mats:
                    mats.append(s.material)
        elif ob.type == "CAMERA":
            c = ob.data
            aspect = (r.resolution_x * r.pixel_aspect_x) / (r.resolution_y * r.pixel_aspect_y)
            fit = c.sensor_fit
            if fit == "AUTO":
                fit = "HORIZONTAL" if aspect >= 1 else "VERTICAL"
                sx = sy = c.sensor_width
            else:
                sx, sy = c.sensor_width, c.sensor_height
            if fit == "HORIZONTAL":
                hfov = 2 * math.atan(sx / 2 / c.lens)
                vfov = 2 * math.atan(math.tan(hfov / 2) / aspect)
            else:
                vfov = 2 * math.atan(sy / 2 / c.lens)
                hfov = 2 * math.atan(math.tan(vfov / 2) * aspect)
            o["camera"] = {"type": c.type, "lens": r6(c.lens), "sensor_width": r6(c.sensor_width),
                           "sensor_height": r6(c.sensor_height), "sensor_fit": c.sensor_fit, "hfov": r6(hfov),
                           "ortho_scale": r6(c.ortho_scale),
                           "vfov": r6(vfov)}
        elif ob.type == "LIGHT":
            l = ob.data
            o["light"] = {"type": l.type, "energy": r6(l.energy), "color": vec(l.color),
                          "radius": r6(getattr(l, "shadow_soft_size", 0.0)),
                          "spot_size": r6(getattr(l, "spot_size", 0.0)), "spot_blend": r6(getattr(l, "spot_blend", 0.0)),
                          "size": r6(getattr(l, "size", 0.0)), "size_y": r6(getattr(l, "size_y", 0.0)),
                          "shape": getattr(l, "shape", ""), "angle": r6(getattr(l, "angle", 0.0)),
                          "exposure": r6(getattr(l, "exposure", 0.0))}
        elif ob.type == "ARMATURE":
            arm = ob.data
            bones = []
            for b in arm.bones:
                bd = {"name": b.name, "parent": b.parent.name if b.parent else None, "head": vec(b.head_local),
                      "tail": vec(b.tail_local), "matrix_local": mat_rows(b.matrix_local),
                      "use_connect": b.use_connect, "use_deform": b.use_deform, "hide": b.hide,
                      "envelope_distance": r6(b.envelope_distance), "head_radius": r6(b.head_radius),
                      "tail_radius": r6(b.tail_radius), "envelope_weight": r6(b.envelope_weight),
                      "bbone_segments": b.bbone_segments, "bbone_x": r6(b.bbone_x), "bbone_z": r6(b.bbone_z),
                      "bbone_curveinx": r6(b.bbone_curveinx), "bbone_curveinz": r6(b.bbone_curveinz),
                      "bbone_curveoutx": r6(b.bbone_curveoutx), "bbone_curveoutz": r6(b.bbone_curveoutz),
                      "bbone_rollin": r6(b.bbone_rollin), "bbone_rollout": r6(b.bbone_rollout),
                      "bbone_easein": r6(b.bbone_easein), "bbone_easeout": r6(b.bbone_easeout),
                      "bbone_scalein": vec(b.bbone_scalein), "bbone_scaleout": vec(b.bbone_scaleout),
                      "bbone_handle_type_start": b.bbone_handle_type_start,
                      "bbone_handle_type_end": b.bbone_handle_type_end,
                      "bbone_custom_handle_start": b.bbone_custom_handle_start.name if b.bbone_custom_handle_start else "",
                      "bbone_custom_handle_end": b.bbone_custom_handle_end.name if b.bbone_custom_handle_end else "",
                      "use_endroll_as_inroll": b.use_endroll_as_inroll, "use_scale_easing": b.use_scale_easing,
                      "bbone_mapping_mode": getattr(b, "bbone_mapping_mode", "STRAIGHT"),
                      "collections": [c.name for c in b.collections] if hasattr(b, "collections") else [],
                      "color": b.color.palette if hasattr(b, "color") else "DEFAULT",
                      "color_custom": color_custom(b.color) if hasattr(b, "color") else None,
                      "show_wire": b.show_wire}
                bones.append(bd)
            pose = []
            for pb in ob.pose.bones:
                pd = {"name": pb.name, "rotation_mode": pb.rotation_mode, "location": vec(pb.location),
                      "rotation_quaternion": vec(pb.rotation_quaternion), "rotation_euler": vec(pb.rotation_euler),
                      "rotation_axis_angle": vec(pb.rotation_axis_angle), "scale": vec(pb.scale),
                      "lock_location": list(pb.lock_location), "lock_rotation": list(pb.lock_rotation),
                      "lock_scale": list(pb.lock_scale), "bbone_curveinx": r6(pb.bbone_curveinx),
                      "bbone_easein": r6(pb.bbone_easein), "bbone_scaleout": vec(pb.bbone_scaleout),
                      "constraints": [dump_constraint(c) for c in pb.constraints], "props": idprops(pb),
                      "custom_shape": pb.custom_shape.name if pb.custom_shape else None,
                      "custom_shape_transform": pb.custom_shape_transform.name if pb.custom_shape_transform else "",
                      "custom_shape_translation": vec(pb.custom_shape_translation),
                      "custom_shape_rotation_euler": vec(pb.custom_shape_rotation_euler),
                      "custom_shape_scale_xyz": vec(pb.custom_shape_scale_xyz),
                      "use_custom_shape_bone_size": pb.use_custom_shape_bone_size,
                      "custom_shape_wire_width": r6(getattr(pb, "custom_shape_wire_width", 1.0)),
                      "color": pb.color.palette if hasattr(pb, "color") else "DEFAULT",
                      "color_custom": color_custom(pb.color) if hasattr(pb, "color") else None}
                pose.append(pd)
            o["armature"] = {"name": arm.name, "display_type": arm.display_type, "show_names": arm.show_names,
                             "show_axes": arm.show_axes, "pose_position": arm.pose_position,
                             "use_mirror_x": arm.use_mirror_x, "bones": bones, "pose": pose,
                             "show_bone_custom_shapes": arm.show_bone_custom_shapes,
                             "collections": [{"name": c.name, "visible": c.is_visible} for c in arm.collections]
                             if hasattr(arm, "collections") else []}
        data["objects"].append(o)
    # Evaluated state at the sample frames
    dg = bpy.context.evaluated_depsgraph_get()
    samples = {o["name"]: [] for o in data["objects"]}
    bone_samples = {}
    shape_samples = {}
    vert_samples = {}
    for f in SAMPLE_FRAMES:
        sc.frame_set(f)
        dg = bpy.context.evaluated_depsgraph_get()
        for ob in sc.objects:
            samples[ob.name].append(mat_rows(ob.matrix_world))
            if ob.type == "ARMATURE":
                bs = bone_samples.setdefault(ob.name, {})
                for pb in ob.pose.bones:
                    bs.setdefault(pb.name, []).append(mat_rows(pb.matrix))
                    if pb.custom_shape:
                        shape_samples.setdefault(ob.name, {}).setdefault(pb.name, []).append(mat_rows(shape_matrix(ob, pb)))
            if ob.type == "MESH" and any(m.type == "ARMATURE" for m in ob.modifiers):
                ev = ob.evaluated_get(dg)
                me = ev.to_mesh()
                vert_samples.setdefault(ob.name, []).append([vec(v.co) for v in me.vertices])
                ev.to_mesh_clear()
    sc.frame_set(frame0)
    for o in data["objects"]:
        o["samples"] = samples[o["name"]]
        if o["name"] in bone_samples:
            o["bone_samples"] = bone_samples[o["name"]]
        if o["name"] in vert_samples:
            o["vert_samples"] = vert_samples[o["name"]]
        if o["name"] in shape_samples:
            o["shape_samples"] = shape_samples[o["name"]]
    for m in bpy.data.materials:  # materials kept with a fake user (a library) are imported too
        if m not in mats and m.use_fake_user and not m.is_grease_pencil:
            mats.append(m)
    for m in mats:
        md = {"name": m.name, "diffuse_color": vec(m.diffuse_color), "use_nodes": m.use_nodes,
              "tree": dump_tree(m.node_tree) if m.node_tree else None}
        data["materials"].append(md)
    for act in bpy.data.actions:
        data["actions"].append({"name": act.name, "use_frame_range": act.use_frame_range,
                                "frame_range": vec(act.frame_range), "use_cyclic": act.use_cyclic,
                                "fcurves": len(action_fcurves(act))})
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(data, fp, separators=(",", ":"))


def save(out, name, compress=True):
    path = os.path.join(out, name + ".blend")
    bpy.context.preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=path, compress=compress, copy=True)
    dump(os.path.join(out, name + ".json"))
    print("gerado:", path, os.path.getsize(path), "bytes")


def reset():
    bpy.ops.wm.read_factory_settings(use_empty=False)


def link(ob, coll=None):
    (coll or bpy.context.scene.collection).objects.link(ob)
    return ob


def add_mesh_object(op, name, **kw):
    op(**kw)
    ob = bpy.context.active_object
    ob.name = name
    ob.data.name = name + "Mesh"
    return ob


def new_node(nt, idnames, loc=(0, 0)):
    for idn in idnames if isinstance(idnames, (list, tuple)) else [idnames]:
        try:
            n = nt.nodes.new(idn)
            n.location = loc
            return n
        except RuntimeError:
            continue
    return None


# ---------------------------------------------------------------------------
# scene.blend
# ---------------------------------------------------------------------------

def make_texture(root):
    tex_dir = os.path.join(root, "textures")
    os.makedirs(tex_dir, exist_ok=True)
    path = os.path.join(tex_dir, "checker.png")
    if os.path.exists(path):
        return path
    img = bpy.data.images.new("checker_gen", 8, 8, alpha=False)
    px = []
    for y in range(8):
        for x in range(8):
            c = 0.9 if (x // 2 + y // 2) % 2 == 0 else 0.1
            px.extend([c, c * 0.5, 0.2, 1.0])
    img.pixels = px
    img.filepath_raw = path
    img.file_format = "PNG"
    img.save()
    bpy.data.images.remove(img)
    return path


def material_principled(name):
    mat = bpy.data.materials.new(name)
    mat.use_nodes = True
    return mat, mat.node_tree.nodes.get("Principled BSDF")


def build_materials(tex_path):
    # 1. Principled with many values, a Distribution, emission
    m1, b = material_principled("Vermelho")
    vals = {"Base Color": (0.8, 0.1, 0.05, 1.0), "Metallic": 0.25, "Roughness": 0.35, "IOR": 1.45,
            "Alpha": 0.95, "Emission Color": (0.0, 0.2, 1.0, 1.0), "Emission Strength": 2.0, "Coat Weight": 0.5,
            "Coat Roughness": 0.1, "Sheen Weight": 0.2, "Subsurface Weight": 0.1,
            "Subsurface Radius": (0.5, 0.25, 0.1), "Specular IOR Level": 0.4, "Anisotropic": 0.3,
            "Transmission Weight": 0.15}
    for k, v in vals.items():
        if k in b.inputs:
            b.inputs[k].default_value = v
    b.distribution = "GGX"
    m1.diffuse_color = (0.7, 0.2, 0.1, 1.0)
    # 2. Textures, ramp, math, mix, mapping, image with a relative path
    m2, b2 = material_principled("Texturas")
    nt = m2.node_tree
    tc = new_node(nt, "ShaderNodeTexCoord", (-1200, 0))
    mp = new_node(nt, "ShaderNodeMapping", (-1000, 0))
    mp.vector_type = "TEXTURE"
    mp.inputs["Location"].default_value = (0.1, 0.2, 0.3)
    mp.inputs["Rotation"].default_value = (0.0, 0.0, 0.5)
    mp.inputs["Scale"].default_value = (2.0, 2.0, 1.0)
    nt.links.new(tc.outputs["UV"], mp.inputs["Vector"])
    noise = new_node(nt, "ShaderNodeTexNoise", (-800, 200))
    noise.inputs["Scale"].default_value = 7.5
    noise.inputs["Detail"].default_value = 3.0
    nt.links.new(mp.outputs["Vector"], noise.inputs["Vector"])
    ramp = new_node(nt, "ShaderNodeValToRGB", (-600, 200))
    ramp.color_ramp.interpolation = "CONSTANT"
    ramp.color_ramp.elements[0].color = (0.1, 0.0, 0.0, 1.0)
    ramp.color_ramp.elements[1].position = 0.8
    e = ramp.color_ramp.elements.new(0.4)
    e.color = (0.2, 0.9, 0.3, 1.0)
    nt.links.new(noise.outputs["Fac"], ramp.inputs["Fac"])
    img = new_node(nt, "ShaderNodeTexImage", (-800, -200))
    im = bpy.data.images.load(tex_path)
    im.filepath = "//../textures/checker.png"
    img.image = im
    img.interpolation = "Closest"
    img.extension = "EXTEND"
    nt.links.new(mp.outputs["Vector"], img.inputs["Vector"])
    mix = new_node(nt, "ShaderNodeMix", (-400, 0))
    mix.data_type = "RGBA"
    mix.blend_type = "MULTIPLY"
    mix.clamp_result = True
    mix.inputs["Factor"].default_value = 0.7
    nt.links.new(ramp.outputs["Color"], mix.inputs[6])
    nt.links.new(img.outputs["Color"], mix.inputs[7])
    nt.links.new(mix.outputs[2], b2.inputs["Base Color"])
    math_n = new_node(nt, "ShaderNodeMath", (-400, -300))
    math_n.operation = "MULTIPLY_ADD"
    math_n.use_clamp = True
    math_n.inputs[1].default_value = 0.5
    math_n.inputs[2].default_value = 0.1
    nt.links.new(img.outputs["Alpha"], math_n.inputs[0])
    reroute = new_node(nt, "NodeReroute", (-200, -300))
    nt.links.new(math_n.outputs[0], reroute.inputs[0])
    nt.links.new(reroute.outputs[0], b2.inputs["Roughness"])
    frame = new_node(nt, "NodeFrame", (-900, 300))
    noise.parent = frame
    bump = new_node(nt, "ShaderNodeBump", (-200, -500))
    bump.invert = True
    bump.inputs["Strength"].default_value = 0.3
    nt.links.new(noise.outputs["Fac"], bump.inputs["Height"])
    nt.links.new(bump.outputs["Normal"], b2.inputs["Normal"])
    vm = new_node(nt, "ShaderNodeVectorMath", (-600, -500))
    vm.operation = "CROSS_PRODUCT"
    mr = new_node(nt, "ShaderNodeMapRange", (-600, -700))
    mr.interpolation_type = "SMOOTHSTEP"
    mr.clamp = False
    mr.inputs["From Max"].default_value = 2.0
    cl = new_node(nt, "ShaderNodeClamp", (-400, -700))
    cl.clamp_type = "RANGE"
    nt.links.new(mr.outputs[0], cl.inputs[0])
    nt.links.new(cl.outputs[0], b2.inputs["Metallic"])
    sep = new_node(nt, "ShaderNodeSeparateColor", (-200, -700))
    sep.mode = "HSV"
    comb = new_node(nt, "ShaderNodeCombineXYZ", (-200, -900))
    vor = new_node(nt, "ShaderNodeTexVoronoi", (-800, -900))
    vor.feature = "F2"
    vor.distance = "MANHATTAN"
    wav = new_node(nt, "ShaderNodeTexWave", (-800, -1100))
    wav.wave_type = "RINGS"
    wav.rings_direction = "Y"
    wav.wave_profile = "TRI"
    grad = new_node(nt, "ShaderNodeTexGradient", (-800, -1300))
    grad.gradient_type = "RADIAL"
    chk = new_node(nt, "ShaderNodeTexChecker", (-800, -1500))
    chk.inputs["Scale"].default_value = 3.0
    hue = new_node(nt, "ShaderNodeHueSaturation", (-600, -1500))
    nt.links.new(chk.outputs["Color"], hue.inputs["Color"])
    unknown = new_node(nt, "ShaderNodeAttribute", (-800, -1700))  # no such attribute in Tlender: approximated
    nt.links.new(unknown.outputs["Fac"], hue.inputs["Fac"])
    # 3. Glass + emission through a Mix Shader, a second Material Output (inactive)
    m3 = bpy.data.materials.new("Vidro")
    m3.use_nodes = True
    nt = m3.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    out = new_node(nt, "ShaderNodeOutputMaterial", (300, 0))
    out.is_active_output = True
    out2 = new_node(nt, "ShaderNodeOutputMaterial", (300, -300))
    glass = new_node(nt, "ShaderNodeBsdfGlass", (-200, 100))
    glass.distribution = "GGX"
    glass.inputs["IOR"].default_value = 1.33
    glass.inputs["Roughness"].default_value = 0.05
    em = new_node(nt, "ShaderNodeEmission", (-200, -100))
    em.inputs["Strength"].default_value = 4.0
    em.inputs["Color"].default_value = (1.0, 0.5, 0.1, 1.0)
    ms = new_node(nt, "ShaderNodeMixShader", (100, 0))
    ms.inputs["Fac"].default_value = 0.25
    nt.links.new(glass.outputs[0], ms.inputs[1])
    nt.links.new(em.outputs[0], ms.inputs[2])
    nt.links.new(ms.outputs[0], out.inputs["Surface"])
    diff = new_node(nt, "ShaderNodeBsdfDiffuse", (-200, -400))
    nt.links.new(diff.outputs[0], out2.inputs["Surface"])
    gl = new_node(nt, ["ShaderNodeBsdfAnisotropic", "ShaderNodeBsdfGlossy"], (-200, -600))
    gl.inputs["Roughness"].default_value = 0.2
    vol = new_node(nt, "ShaderNodeVolumePrincipled", (-200, -800))
    vol.inputs["Density"].default_value = 0.3
    nt.links.new(vol.outputs[0], out.inputs["Volume"])
    lp = new_node(nt, "ShaderNodeLightPath", (-500, 0))
    nt.links.new(lp.outputs["Is Camera Ray"], ms.inputs["Fac"])
    rgb = new_node(nt, "ShaderNodeRGB", (-500, -300))
    rgb.outputs[0].default_value = (0.3, 0.6, 0.9, 1.0)
    nt.links.new(rgb.outputs[0], glass.inputs["Color"])
    val = new_node(nt, "ShaderNodeValue", (-500, -500))
    val.outputs[0].default_value = 0.42
    nt.links.new(val.outputs[0], gl.inputs["Roughness"])
    legacy_mix = new_node(nt, "ShaderNodeMixRGB", (-500, -700))
    if legacy_mix:
        legacy_mix.blend_type = "SCREEN"
        legacy_mix.inputs["Fac"].default_value = 0.6
        nt.links.new(rgb.outputs[0], legacy_mix.inputs["Color1"])
        nt.links.new(legacy_mix.outputs[0], diff.inputs["Color"])
    # 4. A material without changes (Blender's default)
    m4 = bpy.data.materials.new("Padrao")
    m4.use_nodes = True
    return m1, m2, m3, m4


def scene_file(out, tex_path):
    reset()
    sc = bpy.context.scene
    m = bpy.ops.mesh
    plane = add_mesh_object(m.primitive_plane_add, "Plano", size=3, location=(0, 0, -1))
    sph = add_mesh_object(m.primitive_uv_sphere_add, "Esfera", segments=16, ring_count=8, radius=0.7,
                          location=(3, 0, 0.5))
    bpy.ops.object.shade_smooth()
    ico = add_mesh_object(m.primitive_ico_sphere_add, "Ico", subdivisions=1, radius=0.6, location=(-3, 1, 0.4))
    ico.rotation_mode = "QUATERNION"
    ico.rotation_quaternion = Quaternion((0.3, 1.0, -0.2), 0.9)
    cyl = add_mesh_object(m.primitive_cylinder_add, "Cilindro", vertices=12, radius=0.5, depth=1.5,
                          location=(0, 3, 0.75))
    cyl.rotation_mode = "ZYX"
    cyl.rotation_euler = (0.4, -0.3, 1.1)
    cone = add_mesh_object(m.primitive_cone_add, "Cone", vertices=8, location=(0, -3, 0.5))
    cone.rotation_mode = "AXIS_ANGLE"
    cone.rotation_axis_angle = (0.8, 0.0, 0.6, 0.8)
    torus = add_mesh_object(m.primitive_torus_add, "Toro", major_segments=16, minor_segments=6, location=(3, 3, 0.3))
    torus.scale = (1.0, -0.5, 0.75)
    torus.rotation_euler = (0.2, 0.1, -0.7)
    monkey = add_mesh_object(m.primitive_monkey_add, "Macaco", location=(-3, -3, 1))
    monkey.delta_location = (0.0, 0.0, 0.5)
    monkey.delta_rotation_euler = (0.0, 0.0, 0.5)
    monkey.delta_scale = (1.2, 1.2, 1.2)
    # Linked duplicates (one mesh, two objects)
    base = add_mesh_object(m.primitive_cube_add, "Instancia", size=0.5, location=(-6, 0, 0))
    dup = base.copy()
    dup.name = "Instancia.001"
    dup.location = (-6, 1.5, 0.25)
    link(dup, base.users_collection[0])
    # Hierarchy with parent inverses, a child without inverse
    empty = bpy.data.objects.new("Vazio", None)
    link(empty)
    empty.location = (1, -6, 1)
    empty.rotation_euler = (0, 0, 0.785398)
    empty.scale = (2, 2, 2)
    empty.empty_display_size = 0.5
    pa = add_mesh_object(m.primitive_cube_add, "Pai", size=0.6, location=(2, -6, 1))
    fi = add_mesh_object(m.primitive_uv_sphere_add, "Filho", segments=8, ring_count=4, radius=0.3, location=(2.5, -6, 2))
    bpy.context.view_layer.update()
    for child, parent in ((pa, empty), (fi, pa)):
        mw = child.matrix_world.copy()
        child.parent = parent
        child.matrix_parent_inverse = parent.matrix_world.inverted()
        child.matrix_world = mw
    pa.rotation_euler = (0.3, 0.0, 0.2)
    raw = add_mesh_object(m.primitive_cube_add, "FilhoSemInversa", size=0.2)
    raw.parent = pa
    raw.location = (0.5, 0.5, 0.5)
    # Hidden objects and collections
    h1 = add_mesh_object(m.primitive_cube_add, "OcultoOlho", size=0.4, location=(6, 3, 0))
    h1.hide_set(True)
    h2 = add_mesh_object(m.primitive_cube_add, "OcultoViewport", size=0.4, location=(6, -3, 0))
    h2.hide_viewport = True
    coll = bpy.data.collections.new("Grupo")
    sc.collection.children.link(coll)
    sub = bpy.data.collections.new("Subgrupo")
    coll.children.link(sub)
    g1 = add_mesh_object(m.primitive_cube_add, "NoGrupo", size=0.3, location=(0, 6, 0))
    for c in list(g1.users_collection):
        c.objects.unlink(g1)
    sub.objects.link(g1)
    # Unsupported object types (become empties) with a child; an instance empty
    bpy.ops.curve.primitive_bezier_curve_add(location=(-6, -6, 0))
    curve = bpy.context.active_object
    curve.name = "Curva"
    curve.data.use_path = False  # a path would move the child along the curve (Tlender: reported, not followed)
    kid = add_mesh_object(m.primitive_cube_add, "FilhoDaCurva", size=0.2, location=(-6, -6, 1))
    kid.parent = curve
    kid.matrix_parent_inverse = curve.matrix_world.inverted()
    bpy.ops.object.text_add(location=(-6, 6, 0))
    bpy.context.active_object.name = "Texto"
    inst = bpy.data.objects.new("InstanciaColecao", None)
    inst.instance_type = "COLLECTION"
    inst.instance_collection = sub
    link(inst)
    # Mesh data: two UV maps (the second renders), seams, mixed smooth faces, several materials
    uvx = sph.data.uv_layers.new(name="UVExtra")
    for i, d in enumerate(uvx.data):
        d.uv = (0.25 + 0.001 * i, 0.5 - 0.002 * i)
    uvx.active_render = True
    bm = bmesh.new()
    bm.from_mesh(cyl.data)
    for e in bm.edges[:6]:
        e.seam = True
    for f in bm.faces[:5]:
        f.smooth = True
    for e in bm.edges[6:9]:
        e.smooth = False
    bm.to_mesh(cyl.data)
    bm.free()
    m1, m2, m3, m4 = build_materials(tex_path)
    sph.data.materials.append(m1)
    sph.data.materials.append(m2)
    for i, p in enumerate(sph.data.polygons):
        p.material_index = 1 if i % 3 == 0 else 0
    torus.data.materials.append(m3)
    cyl.data.materials.append(m1)
    cyl.material_slots[0].link = "OBJECT"
    cyl.material_slots[0].material = m3
    plane.data.materials.append(m2)
    monkey.data.materials.append(m4)
    plane.color = (0.2, 0.6, 0.3, 1.0)
    # Modifiers (ignored)
    sph.modifiers.new("Subdiv", "SUBSURF")
    monkey.modifiers.new("Bevel", "BEVEL")
    # Cameras
    cam = bpy.data.objects["Camera"]
    cam.data.lens = 35
    cam.data.sensor_width = 24
    cam.data.sensor_height = 18
    cam.data.sensor_fit = "VERTICAL"
    cam2 = link(bpy.data.objects.new("CameraLateral", bpy.data.cameras.new("CameraLateral")))
    cam2.data.lens = 85
    cam2.location = (0, -15, 2)
    cam2.rotation_euler = (math.radians(85), 0, 0)
    sc.camera = cam2
    # Lights of every type and area shape
    bpy.data.objects["Light"].data.energy = 800
    bpy.data.objects["Light"].data.shadow_soft_size = 0.25
    bpy.data.objects["Light"].data.color = (1.0, 0.9, 0.8)
    lights = (("Sol", "SUN", (0, 0, 10)), ("Spot", "SPOT", (-4, 4, 5)), ("AreaRet", "AREA", (4, -4, 5)),
              ("AreaDisco", "AREA", (4, 4, 5)), ("AreaElipse", "AREA", (-4, -4, 5)))
    for name, kind, loc in lights:
        ld = bpy.data.lights.new(name, kind)
        lo = link(bpy.data.objects.new(name, ld))
        lo.location = loc
        lo.rotation_euler = (0.5, 0.2, 0.3)
    L = bpy.data.lights
    L["Sol"].energy = 3.0
    L["Sol"].angle = math.radians(2)
    L["Spot"].energy = 1500
    L["Spot"].spot_size = math.radians(40)
    L["Spot"].spot_blend = 0.3
    L["Spot"].shadow_soft_size = 0.05
    L["Spot"].color = (0.5, 0.7, 1.0)
    L["AreaRet"].energy = 300
    L["AreaRet"].shape = "RECTANGLE"
    L["AreaRet"].size = 2.0
    L["AreaRet"].size_y = 0.5
    L["AreaDisco"].shape = "DISK"
    L["AreaDisco"].size = 1.5
    L["AreaElipse"].shape = "ELLIPSE"
    L["AreaElipse"].size = 1.0
    L["AreaElipse"].size_y = 0.3
    if hasattr(L["AreaElipse"], "exposure"):
        L["AreaElipse"].exposure = 1.0
    # World, render, timeline
    bg = sc.world.node_tree.nodes.get("Background")
    bg.inputs["Color"].default_value = (0.1, 0.2, 0.4, 1.0)
    bg.inputs["Strength"].default_value = 0.7
    sc.render.engine = "CYCLES"
    sc.cycles.samples = 128
    sc.cycles.max_bounces = 8
    sc.cycles.diffuse_bounces = 3
    sc.render.resolution_x = 1280
    sc.render.resolution_y = 720
    sc.render.resolution_percentage = 75
    sc.render.fps = 30
    sc.view_settings.view_transform = "Standard"
    sc.view_settings.exposure = 0.5
    sc.frame_start = 10
    sc.frame_end = 120
    sc.frame_current = 12
    sc.timeline_markers.new("Inicio", frame=10)
    sc.timeline_markers.new("Meio", frame=60)
    bpy.context.view_layer.objects.active = torus
    bpy.ops.object.select_all(action="DESELECT")
    torus.select_set(True)
    sph.select_set(True)
    save(out, "scene")


# ---------------------------------------------------------------------------
# rig.blend
# ---------------------------------------------------------------------------

BONES = [
    # name, head, tail, parent, connected, deform, roll
    ("Root", (0, 0, 0), (0, -0.6, 0), None, False, False, 0.0),
    ("Spine", (0, 0, 0.5), (0, 0, 1.5), "Root", False, True, 0.3),
    ("Chest", (0, 0, 1.5), (0, 0.05, 2.2), "Spine", True, True, 0.0),
    ("Head", (0, 0.05, 2.2), (0, 0.05, 2.7), "Chest", True, True, 0.0),
    ("Arm.L", (0.2, 0, 2.0), (1.0, 0.1, 2.0), "Chest", False, True, -0.5),
    ("Forearm.L", (1.0, 0.1, 2.0), (1.8, 0, 2.0), "Arm.L", True, True, 0.2),
    ("Hand.L", (1.8, 0, 2.0), (2.1, 0, 2.0), "Forearm.L", True, True, 0.0),
    ("IK_Hand.L", (1.8, 0, 2.0), (1.8, 0.3, 2.0), "Root", False, False, 0.0),
    ("Pole.L", (1.0, 1.0, 2.0), (1.0, 1.2, 2.0), "Root", False, False, 0.0),
    ("Target", (0, -1, 2.5), (0, -1, 2.7), "Root", False, False, 0.0),
    ("Tail", (0, 0.1, 0.5), (0, 0.8, 0.3), "Root", False, True, 0.4),
]
CON_BONES = ["C_ChildOf", "C_Stretch", "C_TrackTo", "C_Locked", "C_Dist", "C_Volume", "C_Xform", "C_Armature",
             "C_CopyXf", "C_CopyScale", "C_Limits", "C_Action", "C_CopyLoc", "C_Driven"]


def build_body(arm_ob):
    """A tube around the spine and one along the arm, weighted to the deform bones by hand (deterministic)."""
    verts, faces = [], []

    def tube(p0, p1, rings, seg, radius, axis_up):
        start = len(verts)
        d = Vector(p1) - Vector(p0)
        n = d.normalized()
        u = Vector(axis_up).cross(n).normalized()
        w = n.cross(u)
        for i in range(rings + 1):
            c = Vector(p0) + d * (i / rings)
            for j in range(seg):
                a = 2 * math.pi * j / seg
                verts.append(tuple(c + (u * math.cos(a) + w * math.sin(a)) * radius))
        for i in range(rings):
            for j in range(seg):
                a = start + i * seg + j
                b = start + i * seg + (j + 1) % seg
                faces.append((a, b, b + seg, a + seg))

    tube((0, 0, 0.5), (0, 0, 2.6), 8, 8, 0.25, (1, 0, 0))
    tube((0.25, 0, 2.0), (2.05, 0, 2.0), 9, 6, 0.1, (0, 0, 1))
    me = bpy.data.meshes.new("CorpoMesh")
    me.from_pydata(verts, [], faces)
    me.update()
    body = link(bpy.data.objects.new("Corpo", me))
    deform = [b for b in arm_ob.data.bones if b.use_deform]
    groups = {b.name: body.vertex_groups.new(name=b.name) for b in deform}
    body.vertex_groups.new(name="SemOsso")
    mw = arm_ob.matrix_world
    for vi, co in enumerate(verts):
        p = mw.inverted() @ Vector(co)
        ds = []
        for b in deform:
            h, t = b.head_local, b.tail_local
            seg = t - h
            tt = max(0.0, min(1.0, (p - h).dot(seg) / seg.length_squared))
            ds.append(((p - (h + seg * tt)).length, b.name))
        ds.sort()
        w0 = 1.0 / (ds[0][0] + 0.05)
        w1 = 1.0 / (ds[1][0] + 0.05)
        groups[ds[0][1]].add([vi], w0 / (w0 + w1), "REPLACE")
        groups[ds[1][1]].add([vi], w1 / (w0 + w1), "REPLACE")
    mod = body.modifiers.new("Armature", "ARMATURE")
    mod.object = arm_ob
    body.parent = arm_ob
    return body


def build_widgets(rig):
    """Custom bone shapes as Rigify makes them: widget objects in a collection excluded from the view layer."""
    coll = bpy.data.collections.new("WGTS_Rig")
    bpy.context.scene.collection.children.link(coll)
    circle = bpy.data.meshes.new("WGT-circle")  # edges only, the usual control
    n = 16
    circle.from_pydata([(math.cos(2 * math.pi * i / n), 0.0, math.sin(2 * math.pi * i / n)) for i in range(n)],
                       [(i, (i + 1) % n) for i in range(n)], [])
    box = bpy.data.meshes.new("WGT-box")  # faces: drawn solid unless Wireframe
    box.from_pydata([(x, y, z) for x in (-0.5, 0.5) for y in (0.0, 1.0) for z in (-0.5, 0.5)], [],
                    [(0, 1, 3, 2), (4, 6, 7, 5), (0, 4, 5, 1), (2, 3, 7, 6), (0, 2, 6, 4), (1, 5, 7, 3)])
    obs = {}
    for name, data in (("WGT-circle", circle), ("WGT-box", box), ("WGT-axes", None)):
        ob = bpy.data.objects.new(name, data)
        if data is None:
            ob.empty_display_type = "PLAIN_AXES"
            ob.empty_display_size = 0.3
        coll.objects.link(ob)
        obs[name] = ob
    bpy.context.view_layer.layer_collection.children[coll.name].exclude = True
    pb = rig.pose.bones
    pb["IK_Hand.L"].custom_shape = obs["WGT-circle"]
    pb["IK_Hand.L"].custom_shape_scale_xyz = (1.5, 1.0, 0.8)
    pb["IK_Hand.L"].custom_shape_translation = (0.0, 0.1, 0.05)
    pb["IK_Hand.L"].custom_shape_rotation_euler = (math.radians(90), 0.0, math.radians(20))
    rig.data.bones["IK_Hand.L"].show_wire = True
    if hasattr(pb["IK_Hand.L"], "custom_shape_wire_width"):
        pb["IK_Hand.L"].custom_shape_wire_width = 2.5
    pb["Head"].custom_shape = obs["WGT-box"]
    pb["Head"].use_custom_shape_bone_size = False
    pb["Head"].custom_shape_transform = pb["Chest"]
    pb["Head"].custom_shape_scale_xyz = (0.4, 0.4, 0.4)
    pb["Pole.L"].custom_shape = obs["WGT-axes"]
    pb["Arm.L"].custom_shape = obs["WGT-circle"]


def shape_matrix(ob, pb):
    """The matrix Blender draws a custom shape with (draw_bone_update_disp_matrix_custom_shape), in world space."""
    base = (pb.custom_shape_transform or pb).matrix
    length = pb.bone.length if pb.use_custom_shape_bone_size else 1.0
    s = Vector(pb.custom_shape_scale_xyz) * length
    m = base @ Matrix.Translation(pb.custom_shape_translation) @ Euler(pb.custom_shape_rotation_euler, "XYZ").to_matrix().to_4x4()
    return ob.matrix_world @ m @ Matrix.Diagonal((s.x, s.y, s.z, 1.0))


def color_custom(c):
    return [vec(c.custom.normal), vec(c.custom.select), vec(c.custom.active)] if c.palette == "CUSTOM" else None


def rig_file(out):
    reset()
    sc = bpy.context.scene
    sc.frame_start = 1
    sc.frame_end = 40
    for ob in list(bpy.data.objects):
        if ob.name == "Cube":
            bpy.data.objects.remove(ob)
    arm = bpy.data.armatures.new("RigData")
    rig = link(bpy.data.objects.new("Rig", arm))
    rig.location = (0.5, 0.2, 0.1)
    rig.rotation_euler = (0, 0, 0.2)
    bpy.context.view_layer.objects.active = rig
    rig.select_set(True)
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm.edit_bones
    for name, h, t, par, conn, deform, roll in BONES:
        b = eb.new(name)
        b.head, b.tail, b.roll = h, t, roll
        b.use_deform = deform
        if par:
            b.parent = eb[par]
            b.use_connect = conn
    for i, name in enumerate(CON_BONES):
        b = eb.new(name)
        b.head = (-1.5, -0.5 + 0.3 * i, 0.5 + 0.1 * i)
        b.tail = (-1.5, -0.5 + 0.3 * i, 0.9 + 0.1 * i)
        b.use_deform = False
        b.parent = eb["Root"]
    # B-Bones (rest shape and handles)
    sp = eb["Spine"]
    sp.bbone_segments = 4
    sp.bbone_curveinx = 0.1
    sp.bbone_curveoutz = -0.05
    sp.bbone_easein = 1.3
    sp.bbone_easeout = 0.8
    sp.bbone_rollin = 0.1
    sp.bbone_scalein = (1.1, 1.0, 0.9)
    sp.bbone_x = 0.15
    ch = eb["Chest"]
    ch.bbone_segments = 3
    ch.bbone_handle_type_start = "ABSOLUTE"
    ch.bbone_custom_handle_start = eb["Spine"]
    ch.bbone_handle_type_end = "TANGENT"
    ch.bbone_custom_handle_end = eb["Head"]
    ch.bbone_handle_use_scale_start = (True, False, True)
    ch.bbone_handle_use_ease_end = True
    ch.use_endroll_as_inroll = True
    if hasattr(ch, "bbone_mapping_mode"):
        ch.bbone_mapping_mode = "CURVED"
    eb["Tail"].bbone_segments = 2
    eb["Tail"].use_scale_easing = True
    bpy.ops.object.mode_set(mode="OBJECT")
    arm.display_type = "BBONE"
    arm.show_names = True
    rig.show_in_front = True
    # Bone collections (4.0+) and colors
    if hasattr(arm, "collections"):
        for c in list(arm.collections):
            arm.collections.remove(c)
        cdef = arm.collections.new("Deformar")
        cctl = arm.collections.new("Controles")
        cmec = arm.collections.new("Restricoes")
        for b in arm.bones:
            (cdef if b.use_deform else (cmec if b.name.startswith("C_") else cctl)).assign(b)
        cmec.is_visible = False
        arm.bones["IK_Hand.L"].color.palette = "THEME03"
        arm.bones["Tail"].color.palette = "THEME18"
        arm.bones["Root"].color.palette = "CUSTOM"
        arm.bones["Root"].color.custom.normal = (0.9, 0.2, 0.1)
        arm.bones["Root"].color.custom.select = (0.2, 0.8, 0.3)
        arm.bones["Root"].color.custom.active = (0.1, 0.3, 1.0)
        rig.pose.bones["Spine"].color.palette = "THEME05"
        rig.pose.bones["Pole.L"].color.palette = "CUSTOM"
        rig.pose.bones["Pole.L"].color.custom.normal = (0.5, 0.5, 0.0)
        rig.pose.bones["Pole.L"].color.custom.select = (0.7, 0.7, 0.2)
        rig.pose.bones["Pole.L"].color.custom.active = (1.0, 1.0, 0.4)
    build_widgets(rig)
    pb = rig.pose.bones
    # Rotation modes, locks
    pb["Head"].rotation_mode = "XYZ"
    pb["Tail"].rotation_mode = "AXIS_ANGLE"
    pb["Tail"].rotation_axis_angle = (0.3, 1.0, 0.0, 0.0)
    pb["Spine"].rotation_quaternion = Quaternion((1, 0, 0), 0.15)
    pb["Arm.L"].lock_location = (True, True, True)
    pb["Arm.L"].scale = (1.0, 1.1, 1.0)
    pb["Spine"].bbone_curveinx = 0.2
    pb["Spine"].bbone_easein = 0.5
    pb["Spine"].bbone_scaleout = (1.2, 1.0, 1.2)
    # Constraints
    ik = pb["Forearm.L"].constraints.new("IK")
    ik.target, ik.subtarget = rig, "IK_Hand.L"
    ik.pole_target, ik.pole_subtarget = rig, "Pole.L"
    ik.pole_angle = math.radians(-90)
    ik.chain_count = 2
    cr = pb["Hand.L"].constraints.new("COPY_ROTATION")
    cr.target, cr.subtarget = rig, "IK_Hand.L"
    dt = pb["Head"].constraints.new("DAMPED_TRACK")
    dt.target, dt.subtarget = rig, "Target"
    dt.track_axis = "TRACK_Z"
    dt.influence = 0.7
    lr = pb["Tail"].constraints.new("LIMIT_ROTATION")
    lr.use_limit_x = True
    lr.min_x, lr.max_x = math.radians(-30), math.radians(30)
    lr.owner_space = "LOCAL"
    c = pb["C_ChildOf"].constraints.new("CHILD_OF")
    c.target, c.subtarget = rig, "Target"
    c.use_scale_x = c.use_scale_y = c.use_scale_z = False
    c.inverse_matrix = (rig.matrix_world @ pb["Target"].matrix).inverted()
    c = pb["C_Stretch"].constraints.new("STRETCH_TO")
    c.target, c.subtarget = rig, "Target"
    c.rest_length = 0.4  # the bone length: Tlender stretches from it
    c.bulge = 1.0
    c = pb["C_TrackTo"].constraints.new("TRACK_TO")
    c.target, c.subtarget = rig, "Target"
    c.track_axis, c.up_axis = "TRACK_Y", "UP_Z"
    c = pb["C_Locked"].constraints.new("LOCKED_TRACK")
    c.target, c.subtarget = rig, "Target"
    c.track_axis, c.lock_axis = "TRACK_Y", "LOCK_Z"
    c = pb["C_Dist"].constraints.new("LIMIT_DISTANCE")
    c.target, c.subtarget = rig, "Target"
    c.distance = 1.0
    c.limit_mode = "LIMITDIST_OUTSIDE"
    c = pb["C_Volume"].constraints.new("MAINTAIN_VOLUME")
    c.free_axis = "SAMEVOL_Y"
    c.volume = 1.2
    pb["C_Volume"].scale = (1, 1.5, 1)
    c = pb["C_Xform"].constraints.new("TRANSFORM")
    c.target, c.subtarget = rig, "Target"
    c.map_from, c.map_to = "LOCATION", "ROTATION"
    c.from_min_x, c.from_max_x = -1.0, 1.0
    c.to_min_z_rot, c.to_max_z_rot = math.radians(-45), math.radians(45)
    c.map_to_z_from = "X"
    c.owner_space = c.target_space = "LOCAL"
    c = pb["C_Armature"].constraints.new("ARMATURE")
    for sub, w in (("Target", 0.3), ("IK_Hand.L", 0.7)):
        t = c.targets.new()
        t.target, t.subtarget, t.weight = rig, sub, w
    c = pb["C_CopyXf"].constraints.new("COPY_TRANSFORMS")
    c.target, c.subtarget = rig, "Pole.L"
    c.influence = 0.5
    c = pb["C_CopyScale"].constraints.new("COPY_SCALE")
    c.target, c.subtarget = rig, "Arm.L"
    c = pb["C_Limits"].constraints.new("LIMIT_LOCATION")
    c.use_min_z, c.min_z = True, -0.1
    c.use_max_x, c.max_x = True, 0.2
    c.owner_space = "LOCAL"
    c = pb["C_Limits"].constraints.new("LIMIT_SCALE")
    c.use_max_y, c.max_y = True, 1.2
    c.owner_space = "LOCAL"
    c = pb["C_CopyLoc"].constraints.new("COPY_LOCATION")
    c.target, c.subtarget = rig, "Target"
    c.use_y = False
    c.invert_x = True
    c.use_offset = True
    c.head_tail = 0.5
    # Action constraint: a pose action driven by Target's location X
    pose_act = bpy.data.actions.new("PoseDobrar")
    pb["C_Action"].rotation_quaternion = Quaternion((1, 0, 0, 0))
    rig.animation_data_create()
    rig.animation_data.action = pose_act
    pb["C_Action"].rotation_quaternion = Quaternion((1, 0, 0), 0.0)
    pb["C_Action"].keyframe_insert("rotation_quaternion", frame=1)
    pb["C_Action"].rotation_quaternion = Quaternion((1, 0, 0), 1.2)
    pb["C_Action"].keyframe_insert("rotation_quaternion", frame=10)
    pb["C_Action"].rotation_quaternion = Quaternion((1, 0, 0, 0))
    rig.animation_data.action = None
    c = pb["C_Action"].constraints.new("ACTION")
    c.target, c.subtarget = rig, "Target"
    c.action = pose_act
    if hasattr(c, "action_slot") and len(pose_act.slots):
        c.action_slot = pose_act.slots[0]
    c.transform_channel = "LOCATION_X"
    c.target_space = "LOCAL"
    c.min, c.max = -1.0, 1.0
    c.frame_start, c.frame_end = 1, 10
    # Custom properties
    rig["switch"] = 0.5
    ui = rig.id_properties_ui("switch")
    ui.update(min=0.0, max=1.0, soft_min=0.0, soft_max=1.0, description="Liga o FK")
    pb["Root"]["ik_fk"] = 1.0
    pb["Root"].id_properties_ui("ik_fk").update(min=0.0, max=1.0)
    rig["modo"] = 2
    rig["ligado"] = True
    rig["texto"] = "nao importa"
    # Drivers
    drv_bone = pb["C_Driven"]
    fc = drv_bone.driver_add("location", 0)
    d = fc.driver
    d.type = "SUM"
    v = d.variables.new()
    v.name = "sw"
    v.type = "SINGLE_PROP"
    v.targets[0].id = rig
    v.targets[0].data_path = '["switch"]'
    fc = drv_bone.driver_add("location", 2)
    d = fc.driver
    d.type = "SCRIPTED"
    d.expression = "tx * 2 + sin(frame / 10) * 0.1"
    v = d.variables.new()
    v.name = "tx"
    v.type = "TRANSFORMS"
    v.targets[0].id = rig
    v.targets[0].bone_target = "Target"
    v.targets[0].transform_type = "LOC_X"
    v.targets[0].transform_space = "LOCAL_SPACE"
    fc = drv_bone.driver_add("location", 1)
    d = fc.driver
    d.type = "AVERAGE"
    v = d.variables.new()
    v.name = "dist"
    v.type = "LOC_DIFF"
    v.targets[0].id = rig
    v.targets[0].bone_target = "Target"
    v.targets[1].id = rig
    v.targets[1].bone_target = "IK_Hand.L"
    fc = drv_bone.driver_add("scale", 0)
    d = fc.driver
    d.type = "SCRIPTED"
    d.expression = "1 + rd * 0.1 + fk"
    v = d.variables.new()
    v.name = "rd"
    v.type = "ROTATION_DIFF"
    v.targets[0].id = rig
    v.targets[0].bone_target = "Head"
    v.targets[1].id = rig
    v.targets[1].bone_target = "Spine"
    v = d.variables.new()
    v.name = "fk"
    v.type = "SINGLE_PROP"
    v.targets[0].id = rig
    v.targets[0].data_path = 'pose.bones["Root"]["ik_fk"]'
    for mod in list(fc.modifiers):  # the Generator a new driver gets would replace the keys
        fc.modifiers.remove(mod)
    kp = fc.keyframe_points
    kp.insert(0.0, 0.0)
    kp.insert(2.0, 3.0)
    fc = pb["Head"].constraints["Damped Track"].driver_add("influence")
    fc.driver.type = "SCRIPTED"
    fc.driver.expression = "max(0.2, fk * 0.7)"
    v = fc.driver.variables.new()
    v.name = "fk"
    v.targets[0].id = rig
    v.targets[0].data_path = 'pose.bones["Root"]["ik_fk"]'
    fc = drv_bone.driver_add("rotation_quaternion", 3)  # rotation driver: the quaternion's z
    fc.driver.type = "SCRIPTED"
    fc.driver.expression = "rz"
    v = fc.driver.variables.new()
    v.name = "rz"
    v.type = "TRANSFORMS"
    v.targets[0].id = rig
    v.targets[0].bone_target = "Target"
    v.targets[0].transform_type = "ROT_Z"
    v.targets[0].rotation_mode = "SWING_TWIST_Y"
    v.targets[0].transform_space = "TRANSFORM_SPACE"
    # Meshes: the skinned body and a hat parented to the head bone
    body = build_body(rig)
    bpy.ops.mesh.primitive_cone_add(vertices=6, radius1=0.2, depth=0.3, location=(0.5, 0.25, 2.95))
    hat = bpy.context.active_object
    hat.name = "Chapeu"
    bpy.context.view_layer.update()
    mw = hat.matrix_world.copy()
    hat.parent = rig
    hat.parent_type = "BONE"
    hat.parent_bone = "Head"
    bpy.context.view_layer.update()
    hat.matrix_world = mw
    # Object constraints and an object driver
    fol = link(bpy.data.objects.new("Seguidor", None))
    c = fol.constraints.new("COPY_LOCATION")
    c.target, c.subtarget = rig, "Hand.L"
    c = fol.constraints.new("DAMPED_TRACK")
    c.target = hat
    cam = bpy.data.objects["Camera"]
    c = cam.constraints.new("TRACK_TO")
    c.target = fol
    c.track_axis, c.up_axis = "TRACK_NEGATIVE_Z", "UP_Y"
    drv = link(bpy.data.objects.new("Dirigido", None))
    drv.location = (2, 2, 0)
    fc = drv.driver_add("location", 2)
    fc.driver.type = "SUM"
    v = fc.driver.variables.new()
    v.targets[0].id = rig
    v.targets[0].data_path = '["switch"]'
    # Rig animation: object, bone channels (quaternion, Euler, axis-angle, location, scale), properties,
    # B-Bone and constraint influence
    rig.animation_data.action = None
    key(rig, "rotation_euler", 1, 0.2, index=2)
    key(rig, "rotation_euler", 30, 0.6, index=2)
    key(rig, 'pose.bones["Root"].location', 1, (0, 0, 0))
    key(rig, 'pose.bones["Root"].location', 20, (0.3, 0, 0.2))
    key(rig, 'pose.bones["Spine"].rotation_quaternion', 1, Quaternion((1, 0, 0), 0.15))
    key(rig, 'pose.bones["Spine"].rotation_quaternion', 25, Quaternion((0.3, 1, 0), 0.6))
    key(rig, 'pose.bones["Head"].rotation_euler', 1, Euler((0, 0, 0)))
    key(rig, 'pose.bones["Head"].rotation_euler', 18, Euler((0.4, 0.2, -0.3)), interp="LINEAR")
    key(rig, 'pose.bones["Tail"].rotation_axis_angle', 1, (0.3, 1.0, 0.0, 0.0))
    key(rig, 'pose.bones["Tail"].rotation_axis_angle', 30, (1.2, 0.0, 1.0, 0.5))
    key(rig, 'pose.bones["Target"].location', 1, (0, 0, 0))
    key(rig, 'pose.bones["Target"].location', 15, (0.8, 0.4, -0.3))
    key(rig, 'pose.bones["Target"].location', 30, (-0.6, 0.2, 0.1))
    key(rig, 'pose.bones["IK_Hand.L"].location', 1, (0, 0, 0))
    key(rig, 'pose.bones["IK_Hand.L"].location', 20, (-0.5, 0.3, -0.4))
    key(rig, 'pose.bones["Arm.L"].scale', 1, (1.0, 1.1, 1.0))
    key(rig, 'pose.bones["Arm.L"].scale', 30, (1.0, 0.9, 1.0))
    key(rig, 'pose.bones["Spine"].bbone_curveinx', 1, 0.2)
    key(rig, 'pose.bones["Spine"].bbone_curveinx', 25, -0.3)
    key(rig, 'pose.bones["Root"]["ik_fk"]', 1, 1.0)
    key(rig, 'pose.bones["Root"]["ik_fk"]', 20, 0.0)
    key(rig, '["switch"]', 1, 0.5)
    key(rig, '["switch"]', 30, 1.5)
    key(rig, 'pose.bones["Hand.L"].constraints["Copy Rotation"].influence', 1, 1.0)
    key(rig, 'pose.bones["Hand.L"].constraints["Copy Rotation"].influence', 25, 0.3)
    rig.animation_data.action.name = "RigAcao"
    # A cube with every key option
    bpy.ops.mesh.primitive_cube_add(size=0.4, location=(-3, 0, 0))
    cube = bpy.context.active_object
    cube.name = "Chaves"
    pts = []
    for f, v, ip in ((1, 0.0, "BEZIER"), (5, 1.0, "LINEAR"), (9, 0.5, "CONSTANT"), (13, 1.5, "SINE"),
                     (17, 0.0, "BACK"), (21, 1.0, "ELASTIC"), (25, -0.5, "BOUNCE"), (29, 0.3, "BEZIER")):
        pts += key(cube, "location", f, v - 3.0, index=0, interp=ip)
    pts[3].easing = "EASE_IN_OUT"
    pts[4].back = 2.5
    pts[5].amplitude, pts[5].period = 1.2, 3.0
    pts[5].easing = "EASE_IN"
    pts[1].type = "BREAKDOWN"
    pts[2].type = "EXTREME"
    pts[3].type = "JITTER"
    pts[4].type = "MOVING_HOLD"
    if V >= (4, 2):
        pts[6].type = "GENERATED"
    for f, v in ((1, 0.0), (10, 1.0), (20, 0.0)):
        key(cube, "location", f, v, index=1)
    for f, v in ((1, 0.0), (10, 0.5)):
        key(cube, "location", f, v, index=2)
    for f, v in ((1, 0.0), (15, 0.8), (30, 0.2)):
        key(cube, "rotation_euler", f, v, index=2)
    for f, v in ((1, 1.0), (12, 1.5), (24, 1.0)):
        key(cube, "scale", f, v, index=0)
    fy = find_fcurve(cube, "location", 1)
    fy.extrapolation = "LINEAR"
    ks = fy.keyframe_points
    ks[0].handle_right_type = "VECTOR"
    ks[1].handle_left_type = "FREE"
    ks[1].handle_right_type = "FREE"
    ks[1].handle_left = (8.0, 1.4)
    ks[1].handle_right = (13.0, 0.2)
    ks[2].handle_left_type = "ALIGNED"
    ks[2].handle_right_type = "ALIGNED"
    ks[2].handle_left = (17.0, -0.3)
    fz = find_fcurve(cube, "location", 2)
    m = fz.modifiers.new("CYCLES")
    m.mode_before = "REPEAT"
    m.mode_after = "REPEAT_OFFSET"
    frz = find_fcurve(cube, "rotation_euler", 2)
    m = frz.modifiers.new("NOISE")
    m.scale, m.strength, m.phase = 4.0, 0.3, 2.0
    fsx = find_fcurve(cube, "scale", 0)
    m = fsx.modifiers.new("CYCLES")
    m.mode_after = "MIRROR"
    fsx.mute = False
    cube.animation_data.action.name = "ChavesAcao"
    cube.animation_data.action.use_frame_range = True
    cube.animation_data.action.frame_range = (1, 24)
    cube.animation_data.action.use_cyclic = True
    # Animated rotation in other modes on objects (resampled to Euler XYZ)
    bpy.ops.mesh.primitive_cube_add(size=0.3, location=(-3, 2, 0))
    q = bpy.context.active_object
    q.name = "Quat"
    q.rotation_mode = "QUATERNION"
    key(q, "rotation_quaternion", 1, Quaternion((1, 0, 0, 0)))
    key(q, "rotation_quaternion", 20, Quaternion((0, 0, 1), math.radians(150)))
    bpy.ops.mesh.primitive_cube_add(size=0.3, location=(-3, -2, 0))
    z = bpy.context.active_object
    z.name = "EulerZYX"
    z.rotation_mode = "ZYX"
    key(z, "rotation_euler", 1, Euler((0, 0, 0), "ZYX"))
    key(z, "rotation_euler", 20, Euler((0.5, 0.8, 1.2), "ZYX"))
    z.delta_location = (0, 0, 0.3)
    sc.timeline_markers.new("Passo", frame=12)
    sc.frame_set(12)
    bpy.context.view_layer.objects.active = rig
    save(out, "rig")


def big_file(out):
    reset()
    for ob in list(bpy.data.objects):
        if ob.type == "MESH":
            bpy.data.objects.remove(ob)
    n = 707  # 2 * 707^2 = 999,698 triangles as quads 499,849
    verts = []
    for j in range(n + 1):
        for i in range(n + 1):
            x = -5 + 10 * i / n
            y = -5 + 10 * j / n
            verts.append((x, y, 0.3 * math.sin(x * 2.0) * math.cos(y * 1.5)))
    faces = []
    for j in range(n):
        for i in range(n):
            a = j * (n + 1) + i
            faces.append((a, a + 1, a + n + 2, a + n + 1))
    me = bpy.data.meshes.new("Grade1M")
    me.from_pydata(verts, [], faces)
    me.update()
    link(bpy.data.objects.new("Grade1M", me))
    path = os.path.join(out, "big.blend")
    bpy.ops.wm.save_as_mainfile(filepath=path, compress=True, copy=True)
    print("gerado:", path, os.path.getsize(path), "bytes")


def main():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if "--dump" in argv:  # the reference of any file, as this Blender reads it (tlender_tests blend-compare)
        i = argv.index("--dump")
        bpy.ops.wm.open_mainfile(filepath=argv[i + 1], load_ui=False)
        dump(argv[i + 2])
        return
    root, big, big_only = args()
    out = os.path.join(root, "v%d%02d" % (V[0], V[1]))
    os.makedirs(out, exist_ok=True)
    tex = make_texture(root)
    if not big_only:
        scene_file(out, tex)
        rig_file(out)
    if big:
        big_file(out)


main()
