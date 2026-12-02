# Blender's new hair (a Curves object with the procedural hair node groups), curve by curve: references for
# `tlender_tests curves-hair` (tests/test_curves_hair.c).
#
#   blender -b --factory-startup --python tools/curves_hair_ref.py -- gen <out.blend> <out.txt>
#       one surface + Curves object per setting of "Interpolate Hair Curves" (Random and Poisson distribution, seed,
#       density, density mask by attribute, viewport amount, interpolation guides, mesh islands, follow surface
#       normal, distance to guides) and of "Generate Hair Curves"; the surface is a UV sphere with a cube in the same
#       mesh (two islands), the guides have 4-8 points (the interpolation by length), rotated/scaled objects.
#   blender -b <file.blend> --factory-startup --python tools/curves_hair_ref.py -- dump <out.txt>
#       the evaluated curves of every Curves object (`curves <object> <mode> count <n>` then `s <index> <points> ...`,
#       the hair object's space; mode render = Viewport Amount 1, what the render evaluates).
import math
import os
import sys

import bpy

CASES = []
STEP = 3  # every STEP-th curve is kept by gen (dump keeps all)


def case(name, group='Interpolate Hair Curves'):
    def deco(fn):
        CASES.append((name, group, fn))
        return fn
    return deco


def asset_file():
    base = bpy.utils.resource_path('LOCAL')
    for sub in ('datafiles/assets/geometry_nodes', 'datafiles/assets/nodes'):
        p = os.path.join(base, sub, 'procedural_hair_node_assets.blend')
        if os.path.exists(p):
            return p
    return None


def get_group(name):
    g = bpy.data.node_groups.get(name)
    if g:
        return g
    with bpy.data.libraries.load(asset_file(), link=False) as (src, dst):
        dst.node_groups = [name]
    return bpy.data.node_groups.get(name)


def inputs(group):
    out = {}
    for it in group.interface.items_tree:
        if getattr(it, 'item_type', '') == 'SOCKET' and it.in_out == 'INPUT':
            out.setdefault(it.name, []).append((it.identifier, it.socket_type))
    return out


def set_in(md, ins, name, value, kind=None):
    for ident, st in ins.get(name, []):
        if kind and kind not in st:
            continue
        api = getattr(getattr(md, 'properties', None), 'inputs', None)  # 5.3: md.properties.inputs.<id>
        if api is not None:
            item = getattr(api, ident, None)
            if item is None:
                return False
            if isinstance(value, str) and hasattr(item, 'attribute_name'):
                item.type = 'ATTRIBUTE'
                item.attribute_name = value
            else:
                item.value = value
            return True
        if isinstance(value, str) and (st in ('NodeSocketVector', 'NodeSocketFloat', 'NodeSocketFloatFactor') or 'Float' in st or st == ''):
            md[ident + '_use_attribute'] = True
            md[ident + '_attribute_name'] = value
        else:
            md[ident] = value
        return True
    return False


def set_poisson(md, ins, on):
    if not set_in(md, ins, 'Poisson Disk Distribution', on):
        for ident, st in ins.get('Distribution Method', []):  # 5.x: a menu (its enum value)
            api = getattr(getattr(md, 'properties', None), 'inputs', None)
            if api is not None and getattr(api, ident, None) is not None:
                item = getattr(api, ident)
                try:
                    item.value = 'Poisson Disk' if on else 'Random'
                except Exception:
                    item.value = 1 if on else 0
            else:
                md[ident] = 1 if on else 0


@case('base')
def c_base(md, ins, ob):
    set_poisson(md, ins, False)


@case('poisson')
def c_poisson(md, ins, ob):
    set_poisson(md, ins, True)


@case('seed')
def c_seed(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Seed', 7)
    set_in(md, ins, 'Density', 520.0)


@case('viewport')
def c_viewport(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Viewport Amount', 0.4)


@case('poisson_viewport')
def c_poisson_viewport(md, ins, ob):
    set_poisson(md, ins, True)
    set_in(md, ins, 'Viewport Amount', 0.5)
    set_in(md, ins, 'Seed', 3)


@case('guides2')
def c_guides2(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Interpolation Guides', 2)


@case('guides8')
def c_guides8(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Interpolation Guides', 8)


@case('noislands')
def c_noislands(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Part by Mesh Islands', False)


@case('normal')
def c_normal(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Follow Surface Normal', True)


@case('distance')
def c_distance(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Distance to Guides', 0.12)


@case('mask')
def c_mask(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Density Mask', 'mask')


@case('poisson_mask')
def c_poisson_mask(md, ins, ob):
    set_poisson(md, ins, True)
    set_in(md, ins, 'Density Mask', 'mask')


@case('generate', 'Generate Hair Curves')
def c_generate(md, ins, ob):
    set_poisson(md, ins, False)
    set_in(md, ins, 'Hair Length', 0.15)
    set_in(md, ins, 'Control Points', 6)
    set_in(md, ins, 'Density', 150.0)


@case('generate_poisson', 'Generate Hair Curves')
def c_generate_poisson(md, ins, ob):
    set_poisson(md, ins, True)
    set_in(md, ins, 'Hair Length', 0.2)
    set_in(md, ins, 'Control Points', 9)
    set_in(md, ins, 'Density', 120.0)
    set_in(md, ins, 'Seed', 4)
    set_in(md, ins, 'Viewport Amount', 0.6)


def fmt(v):
    return '%.7g' % v


def make_surface(name, loc):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=8, radius=0.5, location=loc)
    sph = bpy.context.active_object
    bpy.ops.mesh.primitive_cube_add(size=0.4, location=(loc[0] + 0.75, loc[1], loc[2] + 0.1))
    cube = bpy.context.active_object
    cube.rotation_euler = (0.2, 0.3, 0.1)
    bpy.ops.object.select_all(action='DESELECT')
    sph.select_set(True)
    cube.select_set(True)
    bpy.context.view_layer.objects.active = sph
    bpy.ops.object.join()
    o = bpy.context.active_object
    o.name = name
    o.data.name = name
    o.rotation_euler = (0.25, -0.15, 0.4)
    o.scale = (1.0, 1.2, 0.9)
    me = o.data
    me.attributes.new('mask', 'FLOAT', 'POINT')
    for v in me.vertices:
        me.attributes['mask'].data[v.index].value = 0.5 + 0.5 * math.sin(4.0 * v.co.x + 3.0 * v.co.z)
    return o


def make_guides(name, surf, n=24):
    me = surf.data
    me.calc_loop_triangles()
    tris = list(me.loop_triangles)
    uvl = me.uv_layers.active.data
    counts = [4 + (c * 3) % 5 for c in range(n)]
    cv = bpy.data.hair_curves.new(name)
    if n:
        cv.add_curves(counts)
    cv.surface_uv_map = me.uv_layers.active.name
    uvattr = cv.attributes.new('surface_uv_coordinate', 'FLOAT2', 'CURVE')
    for c in range(n):
        t = tris[(c * 37 + 5) % len(tris)]
        b = (0.3, 0.3, 0.4)
        p = sum((me.vertices[t.vertices[k]].co * b[k] for k in range(3)), me.vertices[0].co * 0)
        uv = sum((uvl[t.loops[k]].uv * b[k] for k in range(3)), uvl[t.loops[0]].uv * 0)
        uvattr.data[c].vector = uv
        first = cv.curve_offset_data[c].value
        m = counts[c]
        for k in range(m):
            f = k / (m - 1)
            q = p + t.normal * (0.25 * f) + type(p)((0.06 * f * f * math.cos(c), 0.06 * f * f * math.sin(c), -0.03 * f * f))
            cv.position_data[first + k].vector = q
    ho = bpy.data.objects.new(name, cv)
    bpy.context.scene.collection.objects.link(ho)
    ho.parent = surf
    cv.surface = surf
    return ho


def gen(blend, txt):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    for i, (name, group, fn) in enumerate(CASES):
        loc = ((i % 5) * 2.5, (i // 5) * 2.5, 0.0)
        surf = make_surface('S_' + name, loc)
        ho = make_guides('C_' + name, surf, 0 if group == 'Generate Hair Curves' else 24)
        g = get_group(group)
        md = ho.modifiers.new(group, 'NODES')
        md.node_group = g
        ins = inputs(g)
        set_in(md, ins, 'Surface', surf, 'Object')
        set_in(md, ins, 'Surface UV Map', 'UVMap')
        set_in(md, ins, 'Density', 300.0)
        fn(md, ins, ho)
    if os.path.exists(blend):
        os.remove(blend)
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True)
    dump(txt, STEP)


def evaluated(ob):
    dg = bpy.context.evaluated_depsgraph_get()
    eo = ob.evaluated_get(dg)
    cv = eo.data
    pos = cv.position_data if hasattr(cv, 'position_data') else None
    out = []
    for c in cv.curves:
        pts = [tuple(cv.points[c.first_point_index + k].position) for k in range(c.points_length)]
        out.append(pts)
    return out


def dump(txt, step=1):
    lines = []
    for ob in bpy.data.objects:
        if ob.type != 'CURVES' or not ob.modifiers:
            continue
        md = ob.modifiers[0]
        ins = inputs(md.node_group) if md.node_group else {}
        for mode in ('view', 'render'):
            saved = None
            api = getattr(getattr(md, 'properties', None), 'inputs', None)
            if mode == 'render':
                for ident, st in ins.get('Viewport Amount', []):
                    if api is not None:
                        saved = (ident, getattr(api, ident).value)
                        getattr(api, ident).value = 1.0
                    else:
                        saved = (ident, md.get(ident))
                        md[ident] = 1.0
                ob.data.update_tag()
            curves = evaluated(ob)
            if saved:
                if api is not None:
                    getattr(api, saved[0]).value = saved[1]
                else:
                    md[saved[0]] = saved[1] if saved[1] is not None else 1.0
                ob.data.update_tag()
            lines.append('curves %s %s count %d' % (ob.name, mode, len(curves)))
            for i, pts in enumerate(curves):
                if i % step:
                    continue
                lines.append('s %d %d %s' % (i, len(pts), ' '.join('%s %s %s' % (fmt(p[0]), fmt(p[1]), fmt(p[2])) for p in pts)))
    with open(txt, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    if argv and argv[0] == 'gen':
        gen(argv[1], argv[2])
    elif argv and argv[0] == 'dump':
        dump(argv[1])
    else:
        print(__doc__)


main()
