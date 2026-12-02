# Inventory of what a .blend uses (markers, drivers, hair, object/modifier/constraint/node types).
# blender -b file.blend --python blend_audit.py -- out.json
import bpy, sys, json, collections

out_path = sys.argv[sys.argv.index("--") + 1]
inv = {"version": bpy.app.version_string, "file_version": list(bpy.data.version)}

sc = bpy.context.scene
inv["markers"] = [{"name": m.name, "frame": m.frame, "camera": m.camera.name if m.camera else None}
                  for s in bpy.data.scenes for m in s.timeline_markers]
inv["scenes"] = [s.name for s in bpy.data.scenes]

C = collections.Counter
ob_types, mod_types, con_types, pcon_types, node_types, geo_nodes = C(), C(), C(), C(), C(), C()
for ob in bpy.data.objects:
    ob_types[ob.type] += 1
    for m in ob.modifiers:
        mod_types[m.type] += 1
        if m.type == 'NODES' and m.node_group:
            geo_nodes[m.node_group.name] += 1
    for c in ob.constraints:
        con_types[c.type] += 1
    if ob.pose:
        for pb in ob.pose.bones:
            for c in pb.constraints:
                pcon_types[c.type] += 1
for mat in bpy.data.materials:
    if mat.node_tree:
        for n in mat.node_tree.nodes:
            node_types[n.bl_idname] += 1
inv["object_types"] = ob_types
inv["modifier_types"] = mod_types
inv["object_constraints"] = con_types
inv["bone_constraints"] = pcon_types
inv["material_nodes"] = node_types
inv["geometry_node_groups_on_modifiers"] = geo_nodes
inv["node_groups"] = C(g.bl_idname for g in bpy.data.node_groups)

# Drivers on every ID that can hold them
drivers = []
pathkinds = C()
varkinds = C()
idcolls = ["objects", "meshes", "shape_keys", "materials", "node_groups", "cameras", "lights", "worlds", "scenes",
           "armatures", "curves", "hair_curves", "particles", "textures", "grease_pencils", "lattices"]
import re
def kind_of(path):
    p = re.sub(r'\["[^"]*"\]', '[""]', path)
    p = re.sub(r'\[\d+\]', '[i]', p)
    return p
for coll in idcolls:
    for idb in getattr(bpy.data, coll, []):
        ad = getattr(idb, "animation_data", None)
        if not ad:
            continue
        for fc in ad.drivers:
            d = fc.driver
            vs = []
            for v in d.variables:
                tg = []
                for t in v.targets[: (2 if v.type in ('ROTATION_DIFF', 'LOC_DIFF') else 1)]:
                    tg.append({"id_type": t.id_type, "id": t.id.name if t.id else None, "bone": t.bone_target,
                               "path": t.data_path, "transform": t.transform_type, "space": t.transform_space,
                               "rot_mode": t.rotation_mode, "ctx": getattr(t, "context_property", None)})
                vs.append({"name": v.name, "type": v.type, "targets": tg})
                varkinds[v.type] += 1
                for t in tg:
                    if v.type == 'SINGLE_PROP':
                        varkinds["SP:" + t["id_type"] + ":" + kind_of(t["path"] or "")] += 1
            k = type(idb).__name__ + ":" + kind_of(fc.data_path)
            pathkinds[k] += 1
            drivers.append({"owner": type(idb).__name__ + ":" + idb.name, "path": fc.data_path, "index": fc.array_index,
                            "type": d.type, "expr": d.expression, "vars": vs, "valid": d.is_valid,
                            "mods": [m.type for m in fc.modifiers], "use_self": d.use_self})
inv["driver_count"] = len(drivers)
inv["driver_path_kinds"] = pathkinds.most_common()
inv["driver_var_kinds"] = varkinds.most_common()
inv["drivers_sample"] = drivers[:400]

# Hair
hair = []
for ob in bpy.data.objects:
    for ps in getattr(ob, "particle_systems", []):
        st = ps.settings
        hair.append({"object": ob.name, "kind": "particle", "type": st.type, "count": st.count,
                     "hair_length": st.hair_length, "child_type": st.child_type,
                     "child_nbr": getattr(st, "child_percent", getattr(st, "child_display_percent", None)), "rendered_child_count": st.rendered_child_count,
                     "child_parting": getattr(st, "child_parting_factor", None),
                     "kink": st.kink, "clump": st.clump_factor, "clump_shape": st.clump_shape,
                     "use_clump_curve": st.use_clump_curve, "use_roughness_curve": st.use_roughness_curve,
                     "use_twist_curve": getattr(st, "use_twist_curve", None),
                     "rough1": st.roughness_1, "rough2": st.roughness_2, "rough_end": st.roughness_endpoint,
                     "child_length": st.child_length, "child_radius": st.child_radius,
                     "render_type": st.render_type, "display_step": st.display_step, "render_step": st.render_step,
                     "use_hair_bspline": st.use_hair_bspline, "shape": st.shape, "root_radius": st.root_radius,
                     "tip_radius": st.tip_radius, "radius_scale": st.radius_scale, "material_slot": st.material_slot,
                     "use_dynamics": ps.use_hair_dynamics, "edited": ps.is_edited,
                     "use_advanced_hair": st.use_advanced_hair, "distribution": st.distribution,
                     "vgroup_density": ps.vertex_group_density, "vgroup_length": ps.vertex_group_length,
                     "texture_slots": [ts.texture.name for ts in st.texture_slots if ts and ts.texture]})
    if ob.type == 'CURVES':
        mods = []
        for m in ob.modifiers:
            e = {"type": m.type, "name": m.name}
            if m.type == 'NODES' and m.node_group:
                e["group"] = m.node_group.name
            mods.append(e)
        hair.append({"object": ob.name, "kind": "curves", "curves": len(ob.data.curves), "points": len(ob.data.points),
                     "surface": ob.data.surface.name if ob.data.surface else None, "modifiers": mods,
                     "attributes": [a.name for a in ob.data.attributes],
                     "materials": [m.name for m in ob.data.materials if m]})
inv["hair"] = hair

with open(out_path, "w", encoding="utf-8") as f:
    json.dump(inv, f, indent=1, ensure_ascii=False, default=lambda o: dict(o) if isinstance(o, C) else str(o))
print("AUDIT OK", out_path)
