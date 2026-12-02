# A .blend with one object per modifier setup, and what Blender's RNA says of each (for tests/test_modifiers.c).
#   blender -b --factory-startup --python tools/mod_blend_ref.py -- tests/data/blend/mods/v501
# Writes <prefix>.blend and <prefix>.txt: per object "OBJ name" then "MOD TYPE name show_viewport show_render
# show_in_editmode" and "P key=value" lines with the RNA names modifier_set_param reads.
# Check a file Tlender exported (tlender_tests mods-blend-export <folder>) against the expected lines:
#   blender -b <folder>/mods_<version>.blend --python tools/mod_blend_ref.py -- --check <expected.txt>
# (the evaluated mesh of every object is also built: a bad struct would crash Blender)
import sys, math, bpy

args = sys.argv[sys.argv.index("--") + 1:]


def dump(ob, out):
    for m in ob.modifiers:
        t = m.type
        out.append("MOD %s %s %d %d %d" % (t, m.name.replace(" ", "_"), m.show_viewport, m.show_render, m.show_in_editmode))
        for p in m.bl_rna.properties:
            k = p.identifier
            if k in ("name", "type", "show_viewport", "show_render", "show_in_editmode", "show_on_cage", "show_expanded",
                     "is_active", "use_pin_to_last", "is_override_data", "use_apply_on_spline", "execution_time",
                     "persistent_uid", "rna_type", "debug_options", "custom_profile"):
                continue
            v = getattr(m, k)
            if isinstance(v, bpy.types.Object):
                v = "REF" if v.name == "Ref" else "NONE"
            elif v is None:
                v = "NONE"
            elif isinstance(v, bool):
                v = int(v)
            elif hasattr(v, "__len__") and not isinstance(v, str):
                v = ",".join(str(int(x)) if isinstance(x, bool) else repr(float(x)) for x in v)
            elif isinstance(v, float):
                v = repr(v)
            out.append("P %s=%s" % (k, v))


if args and args[0] == "--check":
    want = {}
    cur = None
    for line in open(args[1]):
        line = line.rstrip("\n")
        if line.startswith("OBJ "):
            cur = line[4:]
            want[cur] = []
        elif cur:
            want[cur].append(line)
    fails = 0
    deps = bpy.context.evaluated_depsgraph_get()
    for name in sorted(want):
        ob = bpy.data.objects.get(name)
        got = []
        if ob:
            dump(ob, got)
        # floats: the same to 1e-6 (Tlender keeps float32, as Blender's DNA)
        def same(a, b):
            if a == b:
                return True
            if not (a.startswith("P ") and b.startswith("P ")):
                return False
            ka, va = a[2:].split("=", 1)
            kb, vb = b[2:].split("=", 1)
            if ka != kb:
                return False
            try:
                fa = [float(x) for x in va.split(",")]
                fb = [float(x) for x in vb.split(",")]
            except ValueError:
                return False
            return len(fa) == len(fb) and all(abs(x - y) <= 1e-6 * max(1.0, abs(x)) for x, y in zip(fa, fb))
        # by key: properties only one of the two versions has are skipped (the reference may be another version's);
        # Blender 4.5 renamed the Boolean solver FAST to FLOAT
        def keyed(lines):
            return {(l.split("=", 1)[0] if l.startswith("P ") else "MOD"): l.replace("=FAST", "=FLOAT") for l in lines}
        kw, kg = keyed(want[name]), keyed(got)
        bad = [(kw[k], kg[k]) for k in kw if k in kg and not same(kw[k], kg[k])]
        if "MOD" not in kg:
            bad.append(("modifier", "missing"))
        verts = len(ob.evaluated_get(deps).to_mesh().vertices) if ob else -1
        if bad or verts < 0:  # 0 is right for some (an Intersect with a cube that does not touch)
            fails += 1
            print("FAIL", name, "verts", verts, bad[:4])
        else:
            print("ok  ", name, "verts", verts)
    print("RESULT", "OK" if fails == 0 else "%d FAIL" % fails, bpy.app.version_string)
    sys.exit(0)

prefix = args[0]
for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob, do_unlink=True)
bpy.ops.mesh.primitive_cube_add(location=(5, 0, 0))
ref = bpy.context.object
ref.name = "Ref"

SETUPS = [
    ("MIRROR", {"use_axis": (True, False, True), "use_bisect_axis": (False, True, False), "use_bisect_flip_axis": (False, True, False),
                "use_clip": True, "use_mirror_merge": False, "merge_threshold": 0.02, "bisect_threshold": 0.003,
                "use_mirror_vertex_groups": False, "use_mirror_u": True, "mirror_offset_u": 0.25, "offset_v": 0.5,
                "mirror_object": "REF"}),
    ("MIRROR", {}),
    ("BEVEL", {"width": 0.25, "segments": 3, "limit_method": 'WEIGHT', "offset_type": 'DEPTH', "profile": 0.7,
               "use_clamp_overlap": False, "harden_normals": True, "mark_seam": True, "mark_sharp": True, "material": 2,
               "loop_slide": False}),
    ("BEVEL", {"limit_method": 'NONE', "offset_type": 'WIDTH'}),
    ("BEVEL", {"angle_limit": math.radians(45.0)}),
    ("BOOLEAN", {"operation": 'UNION', "solver": 'FLOAT', "double_threshold": 0.001, "object": "REF"}),
    ("BOOLEAN", {"operation": 'INTERSECT', "use_self": True, "use_hole_tolerant": True, "object": "REF"}),
    ("SOLIDIFY", {"thickness": 0.3, "offset": 0.25, "use_even_offset": True, "use_quality_normals": True, "use_rim": False,
                  "use_flip_normals": True, "material_offset": 1, "material_offset_rim": 2}),
    ("SOLIDIFY", {"use_rim_only": True}),
    ("ARRAY", {"fit_type": 'FIT_LENGTH', "fit_length": 7.5, "use_relative_offset": False, "use_constant_offset": True,
               "constant_offset_displace": (0.0, 2.0, 0.5), "use_merge_vertices": True, "use_merge_vertices_cap": True,
               "merge_threshold": 0.05, "use_object_offset": True, "offset_object": "REF", "offset_u": 0.1}),
    ("ARRAY", {"count": 5, "relative_offset_displace": (0.0, 1.5, 0.0)}),
    ("SUBSURF", {"levels": 2, "render_levels": 3, "quality": 4, "uv_smooth": 'PRESERVE_CORNERS', "boundary_smooth": 'PRESERVE_CORNERS',
                 "use_creases": False, "use_limit_surface": False}),
    ("SUBSURF", {"subdivision_type": 'SIMPLE'}),
    ("WELD", {"mode": 'CONNECTED', "merge_threshold": 0.02, "loose_edges": True}),
    ("TRIANGULATE", {"quad_method": 'BEAUTY', "ngon_method": 'CLIP', "min_vertices": 5}),
    ("TRIANGULATE", {"quad_method": 'LONGEST_DIAGONAL'}),
    ("SCREW", {"axis": 'X', "angle": math.radians(90.0), "steps": 8, "render_steps": 12, "screw_offset": 0.5, "iterations": 3,
               "use_merge_vertices": True, "merge_threshold": 0.02, "use_normal_flip": True, "use_smooth_shade": False,
               "object": "REF"}),
    ("DISPLACE", {"direction": 'Z', "space": 'GLOBAL', "strength": 0.4, "mid_level": 0.2}),
    ("DISPLACE", {}),
    ("SCREW", {}),
]

out = []
for i, (t, props) in enumerate(SETUPS):
    bpy.ops.mesh.primitive_cube_add(location=(0, i * 3, 0))
    ob = bpy.context.object
    ob.name = "M%02d_%s" % (i, t)
    m = ob.modifiers.new(t.capitalize(), t)
    for k, v in props.items():
        if k == "solver" and v == "FLOAT" and "FLOAT" not in [e.identifier for e in m.bl_rna.properties["solver"].enum_items]:
            v = "FAST"  # Blender 4.0
        setattr(m, k, ref if v == "REF" else v)
    if i % 3 == 1:
        m.show_render = False
    if i % 4 == 2:
        m.show_in_editmode = not m.show_in_editmode
    out.append("OBJ " + ob.name)
    dump(ob, out)
bpy.ops.wm.save_as_mainfile(filepath=prefix + ".blend", compress=False)
with open(prefix + ".txt", "w") as f:
    f.write("\n".join(out) + "\n")
print("wrote", prefix)
