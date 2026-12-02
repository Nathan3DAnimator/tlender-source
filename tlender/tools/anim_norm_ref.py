# Reference values of the Graph Editor's Normalize (factor and offset of each curve) for tests/anim_norm_ref.inc.
# Run: blender -b --factory-startup --python tools/anim_norm_ref.py -- tests/anim_norm_ref.inc
# The curves are built in Blender (it computes the handles); the factor is computed from Blender's keys by the
# algorithm of normalization_factor_get / fcurve_scene_coord_range_get (editors/animation/anim_draw.cc), with
# fcurve.evaluate for Back and Elastic segments, since bpy does not expose the drawing code.
import struct
import sys

import bpy

INTERP = {'BEZIER': 0, 'LINEAR': 1, 'CONSTANT': 2, 'SINE': 3, 'QUAD': 4, 'CUBIC': 5, 'QUART': 6, 'QUINT': 7,
          'EXPO': 8, 'CIRC': 9, 'BACK': 10, 'BOUNCE': 11, 'ELASTIC': 12}
EASING = {'AUTO': 0, 'EASE_IN': 1, 'EASE_OUT': 2, 'EASE_IN_OUT': 3}


def f32(x):
    return struct.unpack('f', struct.pack('f', x))[0]


def ulp_diff(a, b):
    # BLI ulp_diff_ff: different signs give the maximum (unless equal).
    ia = struct.unpack('i', struct.pack('f', a))[0]
    ib = struct.unpack('i', struct.pack('f', b))[0]
    if (ia < 0) != (ib < 0):
        return 0 if a == b else 0xFFFFFFFF
    return abs(ia - ib)


def correct_bezpart(v1, v2, v3, v4):
    h1 = [v1[0] - v2[0], v1[1] - v2[1]]
    h2 = [v4[0] - v3[0], v4[1] - v3[1]]
    length = v4[0] - v1[0]
    len1 = abs(h1[0])
    len2 = abs(h2[0])
    if len1 + len2 == 0.0:
        return
    if len1 + len2 > length:
        fac = length / (len1 + len2)
        v2[0] = v1[0] - fac * h1[0]
        v2[1] = v1[1] - fac * h1[1]
        v3[0] = v4[0] - fac * h2[0]
        v3[1] = v4[1] - fac * h2[1]


def forward_diff(q0, q1, q2, q3, it):
    f = float(it)
    rt0 = q0
    rt1 = 3.0 * (q1 - q0) / f
    f *= f
    rt2 = 3.0 * (q0 - 2.0 * q1 + q2) / f
    f *= it
    rt3 = (q3 - q0 + 3.0 * (q1 - q2)) / f
    q0 = rt0
    q1 = rt1 + rt2 + rt3
    q2 = 2 * rt2 + 6 * rt3
    q3 = 6 * rt3
    out = []
    for _ in range(it + 1):
        out.append(q0)
        q0 += q1
        q1 += q2
        q2 += q3
    return out


def bsearch(points, frame):
    # BKE_fcurve_bezt_binarysearch_index: the index of the key on frame (threshold 0.01) or where it would go.
    lo, hi = 0, len(points)
    for i, p in enumerate(points):
        if abs(p.co[0] - frame) < 0.01:
            return i
    while lo < hi:
        mid = (lo + hi) // 2
        if points[mid].co[0] < frame:
            lo = mid + 1
        else:
            hi = mid
    return lo


def norm(fc, preview=None):
    pts = fc.keyframe_points
    lo, hi = float('inf'), float('-inf')
    start, end = 0, len(pts)
    if preview:
        start = bsearch(pts, preview[0])
        end = bsearch(pts, preview[1] + 1)
    for i in range(start, end):
        b = pts[i]
        if i == 0:
            lo = min(lo, b.co[1])
            hi = max(hi, b.co[1])
            continue
        p = pts[i - 1]
        if p.interpolation not in ('BEZIER', 'BACK', 'ELASTIC'):
            for v in (b.co[1], p.co[1]):
                lo = min(lo, v)
                hi = max(hi, v)
            continue
        dist = ((b.co[0] - p.co[0]) ** 2 + (b.co[1] - p.co[1]) ** 2) ** 0.5
        resol = min(int(f32(5.0 * dist)), 32)
        if resol < 2:
            lo = min(lo, p.co[1])
            hi = max(hi, p.co[1])
        elif p.interpolation == 'BEZIER':
            v1 = [p.co[0], p.co[1]]
            v2 = [p.handle_right[0], p.handle_right[1]]
            v3 = [b.handle_left[0], b.handle_left[1]]
            v4 = [b.co[0], b.co[1]]
            correct_bezpart(v1, v2, v3, v4)
            for y in forward_diff(v1[1], v2[1], v3[1], v4[1], resol):
                lo = min(lo, y)
                hi = max(hi, y)
        else:
            step = (b.co[0] - p.co[0]) / resol
            for j in range(resol + 1):
                y = fc.evaluate(p.co[0] + step * j)
                lo = min(lo, y)
                hi = max(hi, y)
    if lo < hi and ulp_diff(lo, hi) > 256:
        rng = hi - lo
        return 2.0 / rng, -lo - rng / 2.0
    return 1.0, (0.0 if lo == float('inf') else -lo)


def make(ob, path, index, keys, interp='BEZIER', easing='AUTO', handles=None, back=None):
    act = ob.animation_data.action
    fc = act.fcurve_ensure_for_datablock(ob, path, index=index)
    fc.keyframe_points.add(len(keys))
    for k, (f, v) in zip(fc.keyframe_points, keys):
        k.co = (f, v)
        k.interpolation = interp if isinstance(interp, str) else interp[0]
        k.easing = easing
        if back is not None:
            k.back = back
    if not isinstance(interp, str):
        for k, it in zip(fc.keyframe_points, interp):
            k.interpolation = it
    fc.update()
    if handles:
        for i, (lh, rh) in handles.items():
            k = fc.keyframe_points[i]
            k.handle_left_type = k.handle_right_type = 'FREE'
            if lh:
                k.handle_left = lh
            if rh:
                k.handle_right = rh
        fc.update()
    return fc


def cf(x):
    s = "%.9g" % x
    if "." not in s and "e" not in s and "inf" not in s:
        s += ".0"
    return s + "f"


def main():
    out = sys.argv[sys.argv.index('--') + 1]
    ob = bpy.data.objects.new("NormRef", None)
    bpy.context.scene.collection.objects.link(ob)
    ob.animation_data_create()
    ob.animation_data.action = bpy.data.actions.new("NormRef")
    cases = []
    cases.append(("auto clamped", make(ob, "location", 0, [(1, 0), (10, 5), (20, -3), (30, 2)]), None))
    cases.append(("alças livres que passam do valor", make(ob, "location", 1, [(1, 0), (20, 1)],
                                                         handles={0: (None, (8, 4)), 1: ((14, -2), None)}), None))
    cases.append(("linear e constante", make(ob, "location", 2, [(1, 2), (5, 7), (9, -1), (15, 4)],
                                             interp=['LINEAR', 'CONSTANT', 'LINEAR', 'LINEAR']), None))
    cases.append(("back com overshoot", make(ob, "rotation_euler", 0, [(1, 0), (21, 3)], interp='BACK',
                                             easing='EASE_OUT', back=2.5), None))
    cases.append(("bounce (só as keys)", make(ob, "rotation_euler", 1, [(1, 1), (25, 4)], interp='BOUNCE'), None))
    cases.append(("plana", make(ob, "rotation_euler", 2, [(1, 2.5), (10, 2.5), (30, 2.5)]), None))
    cases.append(("uma key", make(ob, "scale", 0, [(4, -1.25)]), None))
    cases.append(("segmento curto (resolução < 2)", make(ob, "scale", 1, [(0, 0), (10, 1), (10.3, 1.2)]), None))
    cases.append(("intervalo de prévia", make(ob, "scale", 2, [(1, 0), (10, 5), (20, -3), (30, 2), (40, 9)]),
                  (12, 32)))
    cases.append(("valores grandes", make(ob, "delta_location", 0, [(1, 1000), (50, 1000.5), (90, 999.25)]), None))
    lines = ["// Generated by tools/anim_norm_ref.py in Blender %s: keys as Blender computed them (handles, "
             "interpolation)" % bpy.app.version_string,
             "// and the Normalize factor / offset of each curve. Do not edit.",
             "typedef struct NormRefKey { float frame, value, lx, ly, rx, ry; int interp, easing; float back; } NormRefKey;",
             "typedef struct NormRefCase { const char* name; int count; NormRefKey keys[8]; int preview, ps, pe;"
             " float factor, offset; } NormRefCase;",
             "static const NormRefCase NORM_REF[] = {"]
    for name, fc, prev in cases:
        fac, off = norm(fc, prev)
        ks = []
        for k in fc.keyframe_points:
            ks.append("{ %s, %s, %s, %s, %s, %s, %d, %d, %s }" % (
                cf(k.co[0]), cf(k.co[1]), cf(k.handle_left[0]), cf(k.handle_left[1]), cf(k.handle_right[0]),
                cf(k.handle_right[1]), INTERP[k.interpolation], EASING[k.easing], cf(k.back)))
        lines.append('    { "%s", %d, { %s }, %d, %d, %d, %s, %s },' % (
            name, len(ks), ", ".join(ks), 1 if prev else 0, prev[0] if prev else 0, prev[1] if prev else 0, cf(fac), cf(off)))
    lines.append("};")
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    print("wrote", out, len(cases), "cases")


main()
