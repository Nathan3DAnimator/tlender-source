# Reference evaluations of Blender's curve objects for tlender_tests curve (tests/test_curve.c).
#
#   blender -b --factory-startup --python tools/curve_ref.py -- tests/data/curve/curve_ref_v501.txt
#
# Builds curve objects (Bezier with every handle type, Poly, NURBS of several orders / knots / weights, cyclic,
# bevel round and by object, extrude, fill modes, caps, taper, tilt and radius with their interpolations, the twist
# methods, 2D fills with holes, the Add menu primitives) and writes, for each case, the curve's settings, its splines
# (points with the handles Blender computed) and the evaluated mesh (obj.evaluated_get(...).to_mesh(): vertices in
# order, faces with their smooth flag, edge count).
import math
import sys

import bpy

HT = {"FREE": 0, "AUTO": 1, "VECTOR": 2, "ALIGNED": 3, "AUTO_CLAMPED": 4}
STYPE = {"POLY": 0, "BEZIER": 1, "NURBS": 4}
TWIST = {"Z_UP": 0, "MINIMUM": 1, "TANGENT": 2}
INTERP = {"LINEAR": 0, "CARDINAL": 1, "BSPLINE": 2, "EASE": 3}
TAPER = {"OVERRIDE": 0, "MULTIPLY": 1, "ADD": 2}
FILL = {"FULL": 0, "BACK": 1, "FRONT": 2, "HALF": 3, "NONE": 0, "BOTH": 3}

out = []


def clear():
    for o in list(bpy.data.objects):
        bpy.data.objects.remove(o)
    for c in list(bpy.data.curves):
        bpy.data.curves.remove(c)


def new_curve(name, dim="3D"):
    cu = bpy.data.curves.new(name, 'CURVE')
    cu.dimensions = dim
    o = bpy.data.objects.new(name, cu)
    bpy.context.scene.collection.objects.link(o)
    return o


def add_bezier(cu, pts, cyclic=False, types=("AUTO", "AUTO"), res=12, tilts=None, radii=None, handles=None,
               smooth=True, mat=0, tilt_i="LINEAR", rad_i="LINEAR"):
    s = cu.splines.new('BEZIER')
    s.bezier_points.add(len(pts) - 1)
    s.resolution_u = res
    s.use_smooth = smooth
    s.material_index = mat
    s.tilt_interpolation = tilt_i
    s.radius_interpolation = rad_i
    for i, (p, c) in enumerate(zip(s.bezier_points, pts)):
        t = types[i] if isinstance(types, list) else types
        p.handle_left_type = 'FREE'
        p.handle_right_type = 'FREE'
        p.co = c
        if handles:
            p.handle_left = handles[i][0]
            p.handle_right = handles[i][1]
        else:
            p.handle_left = (c[0] - 0.3, c[1] - 0.1, c[2])
            p.handle_right = (c[0] + 0.3, c[1] + 0.1, c[2])
        p.handle_left_type = t[0]
        p.handle_right_type = t[1]
        if tilts:
            p.tilt = tilts[i]
        if radii:
            p.radius = radii[i]
    s.use_cyclic_u = cyclic
    return s


def add_points(cu, kind, pts, cyclic=False, order=4, endpoint=False, bezier=False, weights=None, res=12, tilts=None,
               radii=None, smooth=True, mat=0, tilt_i="LINEAR", rad_i="LINEAR"):
    s = cu.splines.new(kind)
    s.points.add(len(pts) - 1)
    s.resolution_u = res
    s.use_smooth = smooth
    s.material_index = mat
    s.tilt_interpolation = tilt_i
    s.radius_interpolation = rad_i
    for i, (p, c) in enumerate(zip(s.points, pts)):
        p.co = (c[0], c[1], c[2], weights[i] if weights else 1.0)
        if tilts:
            p.tilt = tilts[i]
        if radii:
            p.radius = radii[i]
    s.use_cyclic_u = cyclic
    if kind == 'NURBS':
        s.order_u = order
        s.use_endpoint_u = endpoint
        s.use_bezier_u = bezier
    return s


def write_curve(o, objs):
    cu = o.data
    fill = FILL[cu.fill_mode]
    bev = objs.index(cu.bevel_object) if cu.bevel_object else -1
    tap = objs.index(cu.taper_object) if cu.taper_object else -1
    bs = (cu.bevel_object.scale[0], cu.bevel_object.scale[1]) if cu.bevel_object else (1.0, 1.0)
    out.append("cu %d %d %d %d %.9g %d %d %.9g %.9g %.9g %d %d %d %d %d %d %.9g %.9g %d" % (
        1 if cu.dimensions == '3D' else 0, cu.resolution_u, cu.render_resolution_u, TWIST[cu.twist_mode],
        cu.twist_smooth, fill, 1 if cu.use_fill_caps else 0, cu.offset, cu.extrude, cu.bevel_depth,
        cu.bevel_resolution, {"ROUND": 0, "OBJECT": 1, "PROFILE": 2}[cu.bevel_mode], TAPER[cu.taper_radius_mode],
        1 if cu.use_map_taper else 0, bev, tap, bs[0], bs[1], len(cu.splines)))
    for s in cu.splines:
        pts = s.bezier_points if s.type == 'BEZIER' else s.points
        out.append("sp %d %d %d %d %d %d %d %d %d %d %d" % (
            STYPE[s.type], 1 if s.use_cyclic_u else 0, 1 if s.use_endpoint_u else 0, 1 if s.use_bezier_u else 0,
            s.order_u, s.resolution_u, 1 if s.use_smooth else 0, s.material_index, INTERP[s.tilt_interpolation],
            INTERP[s.radius_interpolation], len(pts)))
        for p in pts:
            if s.type == 'BEZIER':
                out.append("p %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %.9g %d %d 1 %.9g %.9g" % (
                    *p.co, *p.handle_left, *p.handle_right, HT[p.handle_left_type], HT[p.handle_right_type],
                    p.tilt, p.radius))
            else:
                out.append("p %.9g %.9g %.9g 0 0 0 0 0 0 0 0 %.9g %.9g %.9g" % (*p.co[:3], p.co[3], p.tilt, p.radius))


def write_mesh(me):
    out.append("mesh %d %d %d %d" % (len(me.vertices), len(me.edges), len(me.polygons), len(me.uv_layers)))
    for v in me.vertices:
        out.append("v %.9g %.9g %.9g" % tuple(v.co))
    uv = me.uv_layers[0].data if me.uv_layers else None
    for p in me.polygons:
        line = "f %d %d %d %s" % (1 if p.use_smooth else 0, p.material_index, p.loop_total,
                                  " ".join(str(i) for i in p.vertices))
        if uv:
            line += " " + " ".join("%.6g %.6g" % tuple(uv[l].uv) for l in p.loop_indices)
        out.append(line)
    edges = sorted(tuple(sorted(e.vertices)) for e in me.edges)
    out.append("e " + " ".join("%d %d" % e for e in edges))
    out.append("end")


def case(name, objs):
    bpy.context.view_layer.update()
    dg = bpy.context.evaluated_depsgraph_get()
    o = objs[0]
    oe = o.evaluated_get(dg)
    me = oe.to_mesh()
    out.append("case %s %d" % (name, len(objs)))
    for ob in objs:
        write_curve(ob, objs)
    write_mesh(me)
    oe.to_mesh_clear()
    clear()


def wavy(n=5, z=True):
    return [(i * 0.8 - 1.6, math.sin(i * 1.3) * 0.7, (math.cos(i * 0.9) * 0.5 if z else 0.0)) for i in range(n)]


pts6 = [(math.cos(i * 0.9) * (1 + 0.2 * i), math.sin(i * 0.9) * (1 + 0.2 * i), i * 0.2) for i in range(6)]
TILTS = [0.0, 0.6, -0.4, 1.2, 0.3]
RADII = [1.0, 0.5, 1.4, 0.8, 1.1]


def circle(cu, r, cx=0.0, cy=0.0, res=6, rev=False):
    pts = [(cx - r, cy, 0), (cx, cy + r, 0), (cx + r, cy, 0), (cx, cy - r, 0)]
    if rev:
        pts.reverse()
    add_bezier(cu, pts, cyclic=True, types=("AUTO", "AUTO"), res=res)


def main():
    # --- the Add menu primitives -------------------------------------------------------------------------------------
    for op, nm in (("primitive_bezier_curve_add", "prim_bezier"), ("primitive_bezier_circle_add", "prim_circle"),
                   ("primitive_nurbs_curve_add", "prim_nurbs"), ("primitive_nurbs_circle_add", "prim_nurbs_circle"),
                   ("primitive_nurbs_path_add", "prim_path")):
        getattr(bpy.ops.curve, op)()
        case(nm, [bpy.context.active_object])

    # --- Bezier: each handle type ------------------------------------------------------------------------------------
    for t in ("AUTO", "VECTOR", "ALIGNED", "FREE"):
        o = new_curve("b_" + t)
        add_bezier(o.data, wavy(), types=(t, t), res=6)
        case("bez_" + t.lower(), [o])
    o = new_curve("mix")
    add_bezier(o.data, wavy(6), types=[("AUTO", "VECTOR"), ("VECTOR", "VECTOR"), ("ALIGNED", "FREE"), ("FREE", "ALIGNED"),
                                       ("AUTO", "AUTO"), ("VECTOR", "AUTO")], res=5)
    case("bez_mixed", [o])
    o = new_curve("cyc")
    add_bezier(o.data, wavy(4), cyclic=True, types=("AUTO", "AUTO"), res=8)
    case("bez_cyclic", [o])
    o = new_curve("cycv")
    add_bezier(o.data, [(0, 0, 0), (1, 0, 0), (1, 1, 0.3), (0, 1, 0)], cyclic=True, types=("VECTOR", "VECTOR"), res=4)
    case("bez_cyclic_vector", [o])
    o = new_curve("two")
    add_bezier(o.data, [(0, 0, 0), (1, 0.5, 0.2)], types=("AUTO", "AUTO"), res=3)
    add_bezier(o.data, [(0, 1, 0), (1, 1.5, 0), (2, 1, 0.5)], types=("ALIGNED", "ALIGNED"), res=4, mat=1, smooth=False)
    case("bez_two_splines", [o])

    # --- Poly ----------------------------------------------------------------------------------------------------------
    o = new_curve("poly")
    add_points(o.data, 'POLY', wavy(5))
    case("poly_open", [o])
    o = new_curve("polyc")
    add_points(o.data, 'POLY', wavy(5), cyclic=True)
    case("poly_cyclic", [o])

    # --- NURBS ---------------------------------------------------------------------------------------------------------
    for order in (2, 3, 4, 5, 6):
        for flags in ((False, False, False), (True, False, False), (False, True, False), (False, False, True),
                      (True, True, False)):
            endpoint, cyclic, bezier = flags
            if bezier and (6 - 1) % (order - 1):
                continue
            o = new_curve("n")
            add_points(o.data, 'NURBS', pts6, order=order, endpoint=endpoint, cyclic=cyclic, bezier=bezier, res=5)
            case("nurbs_o%d_e%d_c%d_b%d" % (order, endpoint, cyclic, bezier), [o])
    o = new_curve("nw")
    add_points(o.data, 'NURBS', pts6, order=3, endpoint=True, weights=[1, 3, 0.5, 2, 1, 0.25], res=7)
    case("nurbs_weights", [o])
    o = new_curve("nwc")
    add_points(o.data, 'NURBS', pts6, order=4, cyclic=True, weights=[1, 2, 0.5, 2, 1, 0.5], res=4)
    case("nurbs_weights_cyclic", [o])

    # --- bevel, extrude, fill, caps on a 3D Bezier with tilt and radius -------------------------------------------------
    for depth, ext, res, fill, caps in ((0.2, 0, 0, "FULL", False), (0.2, 0, 3, "FULL", False), (0.2, 0.15, 2, "FULL", False),
                                        (0, 0.2, 2, "FULL", False), (0.2, 0, 2, "HALF", False), (0.2, 0.1, 2, "HALF", False),
                                        (0.2, 0, 2, "FRONT", False), (0.2, 0.1, 2, "FRONT", False), (0.2, 0, 2, "BACK", False),
                                        (0.2, 0.1, 1, "BACK", False), (0.25, 0, 2, "FULL", True), (0.2, 0.1, 1, "FULL", True)):
        o = new_curve("bev")
        add_bezier(o.data, wavy(), types=("AUTO", "AUTO"), res=4, tilts=TILTS, radii=RADII)
        cu = o.data
        cu.bevel_depth = depth
        cu.extrude = ext
        cu.bevel_resolution = res
        cu.fill_mode = fill
        cu.use_fill_caps = caps
        case("bevel_d%g_e%g_r%d_%s_c%d" % (depth, ext, res, fill.lower(), caps), [o])
    for tw in ("Z_UP", "MINIMUM", "TANGENT"):
        for smooth in (0.0, 2.0):
            o = new_curve("tw")
            helix = [(math.cos(i * 1.1), math.sin(i * 1.1), i * 0.35) for i in range(6)]
            add_bezier(o.data, helix, types=("AUTO", "AUTO"), res=5, tilts=[0, 0.3, 0.6, 0, -0.5, 0.2])
            o.data.twist_mode = tw
            o.data.twist_smooth = smooth
            o.data.bevel_depth = 0.1
            o.data.extrude = 0.05
            o.data.bevel_resolution = 1
            case("twist_%s_s%g" % (tw.lower(), smooth), [o])
    for ti in ("LINEAR", "CARDINAL", "BSPLINE", "EASE"):
        o = new_curve("ti")
        add_bezier(o.data, wavy(), types=("AUTO", "AUTO"), res=5, tilts=TILTS, radii=RADII, tilt_i=ti, rad_i=ti)
        o.data.bevel_depth = 0.15
        o.data.bevel_resolution = 1
        case("interp_%s" % ti.lower(), [o])
    o = new_curve("tic")
    add_bezier(o.data, wavy(4), cyclic=True, types=("AUTO", "AUTO"), res=5, tilts=[0, 1, -1, 0.5], radii=[1, 0.5, 2, 1],
               tilt_i="CARDINAL", rad_i="BSPLINE")
    o.data.bevel_depth = 0.1
    o.data.bevel_resolution = 2
    case("bevel_cyclic_interp", [o])
    o = new_curve("nb")
    add_points(o.data, 'NURBS', pts6, order=4, endpoint=True, res=4, tilts=[0, 0.5, 1, 0.2, 0, -0.3],
               radii=[1, 2, 0.5, 1, 1.5, 1])
    o.data.bevel_depth = 0.1
    o.data.bevel_resolution = 2
    o.data.use_fill_caps = True
    case("bevel_nurbs_caps", [o])
    o = new_curve("pb")
    add_points(o.data, 'POLY', wavy(5), cyclic=True, tilts=[0, 0.5, 1, 0.2, 0], radii=[1, 2, 0.5, 1, 1.5])
    o.data.bevel_depth = 0.1
    o.data.extrude = 0.05
    o.data.bevel_resolution = 1
    case("bevel_poly_cyclic", [o])

    # --- offset ------------------------------------------------------------------------------------------------------
    for dim in ("2D", "3D"):
        o = new_curve("off", dim)
        add_bezier(o.data, [(0, 0, 0), (1, 0.3, 0), (2, -0.2, 0), (3, 0.4, 0)], types=("AUTO", "AUTO"), res=4)
        o.data.offset = 0.1
        case("offset_%s" % dim.lower(), [o])
        o = new_curve("offb", dim)
        add_bezier(o.data, [(0, 0, 0), (1, 0.3, 0), (2, -0.2, 0), (3, 0.4, 0)], types=("AUTO", "AUTO"), res=4)
        o.data.offset = -0.05
        o.data.bevel_depth = 0.1
        o.data.bevel_resolution = 1
        if dim == "2D":
            o.data.fill_mode = "NONE"
        case("offset_bevel_%s" % dim.lower(), [o])

    # --- 2D: fill modes, holes, bevel -----------------------------------------------------------------------------------

    for fill in ("BOTH", "FRONT", "BACK", "NONE"):
        for depth, ext in ((0, 0), (0.1, 0), (0.05, 0.1)):
            o = new_curve("f2", "2D")
            circle(o.data, 1.0)
            circle(o.data, 0.4, res=4)
            circle(o.data, 0.3, cx=2.5, res=3)
            o.data.fill_mode = fill
            o.data.bevel_depth = depth
            o.data.extrude = ext
            o.data.bevel_resolution = 1
            case("fill2d_%s_d%g_e%g" % (fill.lower(), depth, ext), [o])
    o = new_curve("sq", "2D")
    add_points(o.data, 'POLY', [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0)], cyclic=True)
    o.data.extrude = 0.2
    case("fill2d_poly_extrude", [o])
    o = new_curve("open2d", "2D")
    add_bezier(o.data, wavy(4, z=False), types=("AUTO", "AUTO"), res=4)
    o.data.bevel_depth = 0.1
    o.data.bevel_resolution = 1
    case("open2d_bevel", [o])

    # --- bevel and taper objects ---------------------------------------------------------------------------------------
    prof = new_curve("profile", "2D")
    add_points(prof.data, 'POLY', [(-0.2, 0, 0), (0, 0.15, 0), (0.25, 0, 0), (0, -0.1, 0)], cyclic=True)
    prof.scale = (1.5, 0.8, 1.0)
    o = new_curve("withbev")
    add_bezier(o.data, wavy(), types=("AUTO", "AUTO"), res=4, tilts=TILTS, radii=RADII)
    o.data.bevel_mode = 'OBJECT'
    o.data.bevel_object = prof
    case("bevel_object", [o, prof])

    prof = new_curve("profile_open", "2D")
    add_bezier(prof.data, [(-0.2, 0, 0), (0, 0.2, 0), (0.2, 0, 0)], types=("AUTO", "AUTO"), res=3)
    o = new_curve("withbev2")
    add_bezier(o.data, wavy(), types=("AUTO", "AUTO"), res=4)
    o.data.bevel_mode = 'OBJECT'
    o.data.bevel_object = prof
    o.data.use_fill_caps = True
    case("bevel_object_open_caps", [o, prof])

    tap = new_curve("taper")
    add_bezier(tap.data, [(0, 0.2, 0), (1, 1.0, 0), (2, 0.4, 0), (3, 1.2, 0)], types=("AUTO", "AUTO"), res=6)
    for mode in ("OVERRIDE", "MULTIPLY", "ADD"):
        for maptaper in (False, True):
            o = new_curve("withtaper")
            add_bezier(o.data, wavy(), types=("AUTO", "AUTO"), res=4, radii=RADII)
            o.data.bevel_depth = 0.2
            o.data.bevel_resolution = 1
            o.data.taper_object = tap
            o.data.taper_radius_mode = mode
            o.data.use_map_taper = maptaper
            objs = [o, tap]
            bpy.context.view_layer.update()
            dg = bpy.context.evaluated_depsgraph_get()
            oe = o.evaluated_get(dg)
            me = oe.to_mesh()
            out.append("case taper_%s_m%d %d" % (mode.lower(), maptaper, 2))
            write_curve(o, objs)
            write_curve(tap, objs)
            write_mesh(me)
            oe.to_mesh_clear()
            bpy.data.objects.remove(o)
    clear()

    path = sys.argv[sys.argv.index("--") + 1]
    with open(path, "w") as f:
        f.write("# Blender %s curve evaluations (tools/curve_ref.py)\n" % bpy.app.version_string)
        f.write("\n".join(out) + "\n")
    print("wrote", path, sum(1 for l in out if l.startswith("case")), "cases")


if __name__ == "__main__":
    main()
