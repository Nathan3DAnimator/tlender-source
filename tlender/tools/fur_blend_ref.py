# Fur and particle .blend references for the importer test (tests/test_fur.c).
#
#   blender -b --factory-startup --python tools/fur_blend_ref.py -- gen <out.blend> <out.txt>
#       a scene with: a Curves hair object (Blender's new hair, guides attached to a mesh with surface UVs, radius, an
#       "Interpolate Hair Curves" geometry nodes modifier from the procedural hair assets), a legacy hair particle system
#       (keys combed with co_object_set, interpolated children, clump, kink) and an emitter particle system (settings
#       changed from their defaults); the .txt has what the importer must read: the curves' points in world space, the
#       modifier's inputs by name, the particle settings in Tlender's key names and every hair key in world space.
#   blender -b <file.blend> --factory-startup --python tools/fur_blend_ref.py -- dump <out.txt>
#       the same lines from any file (an exported one).
import math
import os
import sys

import bpy

NCURVES = 48


def fmt(v):
    return '%.6g' % v


def v3(v):
    return '%s %s %s' % (fmt(v[0]), fmt(v[1]), fmt(v[2]))


def asset_file():
    base = bpy.utils.resource_path('LOCAL')
    for sub in ('datafiles/assets/geometry_nodes', 'datafiles/assets/nodes'):
        p = os.path.join(base, sub, 'procedural_hair_node_assets.blend')
        if os.path.exists(p):
            return p
    return None


def append_group(name):
    p = asset_file()
    if not p:
        return None
    with bpy.data.libraries.load(p, link=False) as (src, dst):
        if name in src.node_groups:
            dst.node_groups = [name]
    return bpy.data.node_groups.get(name)


def group_inputs(group):
    out = []
    if hasattr(group, 'interface'):
        for it in group.interface.items_tree:
            if getattr(it, 'item_type', '') == 'SOCKET' and it.in_out == 'INPUT':
                out.append((it.name, it.identifier))
    else:
        for s in group.inputs:
            out.append((s.name, s.identifier))
    return out


def make_surface(name, loc):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=24, ring_count=12, radius=0.5, location=loc)
    o = bpy.context.active_object
    o.name = name
    o.data.name = name
    return o


def gen(blend, txt):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 24
    # 1. Curves hair on a sphere
    surf = make_surface('Cabeca', (0.0, 0.0, 0.0))
    cv = bpy.data.hair_curves.new('Pelos')
    n = NCURVES
    cv.add_curves([5] * n)
    me = surf.data
    me.calc_loop_triangles()
    tris = list(me.loop_triangles)
    uvl = me.uv_layers.active.data
    cv.surface_uv_map = me.uv_layers.active.name
    uvattr = cv.attributes.new('surface_uv_coordinate', 'FLOAT2', 'CURVE')
    rad = cv.attributes.new('radius', 'FLOAT', 'POINT') if 'radius' not in cv.attributes else cv.attributes['radius']
    for c in range(n):
        t = tris[(c * 37) % len(tris)]
        b = (0.3, 0.3, 0.4)
        p = sum((me.vertices[t.vertices[k]].co * b[k] for k in range(3)), surf.location * 0)
        nrm = t.normal
        uv = sum((uvl[t.loops[k]].uv * b[k] for k in range(3)), uvl[t.loops[0]].uv * 0)
        uvattr.data[c].vector = uv
        first = cv.curve_offset_data[c].value
        for k in range(5):
            q = p + nrm * (0.04 * k) + type(nrm)((0.01 * k * k, 0.0, -0.004 * k * k))
            cv.position_data[first + k].vector = q
            rad.data[first + k].value = 0.004 * (1.0 - 0.18 * k)
    ho = bpy.data.objects.new('Pelos', cv)
    sc.collection.objects.link(ho)
    ho.parent = surf
    cv.surface = surf
    grp = append_group('Interpolate Hair Curves')
    if grp:
        md = ho.modifiers.new('Interpolate Hair Curves', 'NODES')
        md.node_group = grp
        it_types = {}
        if hasattr(grp, 'interface'):
            it_types = {it.identifier: it for it in grp.interface.items_tree if getattr(it, 'item_type', '') == 'SOCKET'}
        for name, ident in group_inputs(grp):
            print('input', name, ident, getattr(it_types.get(ident), 'socket_type', '?'))
            if name == 'Surface' and 'Object' in getattr(it_types.get(ident), 'socket_type', 'Object'):
                md[ident] = surf
            elif name == 'Density' or name == 'Amount' or name == 'Count':
                md[ident] = 2000.0 if isinstance(md.get(ident), float) else 2000
            elif name == 'Interpolation Guides':
                md[ident] = 3
    # 2. Legacy hair particles on a second sphere, the keys combed
    em = make_surface('Pele', (2.0, 0.0, 0.0))
    em.modifiers.new('Pelagem', 'PARTICLE_SYSTEM')
    ps = em.particle_systems[0]
    st = ps.settings
    st.name = 'Pelagem'
    st.type = 'HAIR'
    st.count = 120
    st.hair_length = 0.12
    st.hair_step = 4
    st.display_step = 3
    st.render_step = 4
    st.child_type = 'INTERPOLATED'
    st.child_percent = 6
    st.rendered_child_count = 20
    st.clump_factor = 0.4
    st.clump_shape = 0.2
    st.kink = 'CURL'
    st.kink_amplitude = 0.01
    st.kink_frequency = 4.0
    st.roughness_1 = 0.005
    st.root_radius = 0.8
    st.tip_radius = 0.1
    st.radius_scale = 0.01
    st.use_advanced_hair = False
    # entering particle edit mode marks the system edited (the keys are kept, not grown again on the next evaluation)
    bpy.context.view_layer.objects.active = em
    em.select_set(True)
    try:
        bpy.ops.object.mode_set(mode='PARTICLE_EDIT')
        bpy.ops.object.mode_set(mode='OBJECT')
    except Exception as e:
        print('particle edit:', e)
    print('edited:', ps.is_edited)
    dg = bpy.context.evaluated_depsgraph_get()
    md = em.modifiers['Pelagem']
    eo = em.evaluated_get(dg)
    eps = eo.particle_systems[0]
    for i, pa in enumerate(ps.particles):
        epa = eps.particles[i]
        nk = len(pa.hair_keys)
        for k in range(1, nk):
            co = epa.hair_keys[k].co_object(eo, eo.modifiers['Pelagem'], epa)
            co.x += 0.02 * k * k / nk
            co.z -= 0.01 * k
            pa.hair_keys[k].co_object_set(eo, eo.modifiers['Pelagem'], epa, co)
    # 3. Emitter particles on a cube
    bpy.ops.mesh.primitive_cube_add(size=1.0, location=(-2.0, 0.0, 0.0))
    cube = bpy.context.active_object
    cube.name = 'Emissor'
    bpy.ops.mesh.primitive_ico_sphere_add(radius=0.1, location=(0.0, 4.0, 0.0))
    inst = bpy.context.active_object
    inst.name = 'Gota'
    cube.modifiers.new('Faiscas', 'PARTICLE_SYSTEM')
    es = cube.particle_systems[0].settings
    es.name = 'Faiscas'
    es.count = 400
    es.frame_start, es.frame_end = 2, 18
    es.lifetime, es.lifetime_random = 30, 0.25
    es.normal_factor, es.factor_random, es.object_factor, es.tangent_factor = 2.5, 0.4, 0.3, 0.2
    es.mass, es.particle_size, es.size_random = 0.5, 0.08, 0.3
    es.drag_factor, es.brownian_factor, es.damping = 0.1, 0.05, 0.02
    es.emit_from = 'VOLUME'
    es.render_type = 'OBJECT'
    es.instance_object = inst
    es.use_rotations = True
    es.timestep = 0.05
    es.subframes = 2
    cube.particle_systems[0].seed = 7
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True)
    dump(txt)


def dump(txt):
    lines = []
    dg = bpy.context.evaluated_depsgraph_get()
    for o in bpy.data.objects:
        if o.type == 'CURVES':
            cv = o.data
            mw = o.matrix_world
            lines.append('curves %s surface=%s curves=%d points=%d uvmap=%s' % (
                o.name, cv.surface.name if cv.surface else '-', len(cv.curves), len(cv.points), cv.surface_uv_map or '-'))
            rad = cv.attributes.get('radius')
            for c, cu in enumerate(cv.curves):
                if c >= NCURVES:
                    break
                pts = [mw @ cv.position_data[cu.first_point_index + k].vector for k in range(cu.points_length)]
                lines.append('cp %d %s' % (c, ' '.join(v3(p) for p in pts)))
                if rad:
                    lines.append('cr %d %s' % (c, ' '.join(fmt(rad.data[cu.first_point_index + k].value)
                                                     for k in range(cu.points_length))))
            for md in o.modifiers:
                if md.type == 'NODES' and md.node_group:
                    kv = []
                    for name, ident in group_inputs(md.node_group):
                        val = md.get(ident)
                        if isinstance(val, (int, float, bool)):
                            kv.append('%s=%s' % (name.replace(' ', '_'), fmt(float(val))))
                    lines.append('gn %s %s group=%s %s' % (o.name, md.name.replace(' ', '_'),
                                                         md.node_group.name.replace(' ', '_'), ';'.join(kv)))
        if o.type == 'MESH' and len(o.particle_systems):
            eo = o.evaluated_get(dg)
            for pi, ps in enumerate(o.particle_systems):
                st = ps.settings
                kv = [('type', 0 if st.type == 'EMITTER' else 2), ('count', st.count),
                      ('frame_start', fmt(st.frame_start)), ('frame_end', fmt(st.frame_end)),
                      ('lifetime', fmt(st.lifetime)), ('lifetime_random', fmt(st.lifetime_random)),
                      ('normal_factor', fmt(st.normal_factor)), ('factor_random', fmt(st.factor_random)),
                      ('object_factor', fmt(st.object_factor)), ('tangent_factor', fmt(st.tangent_factor)),
                      ('mass', fmt(st.mass)), ('particle_size', fmt(st.particle_size)),
                      ('size_random', fmt(st.size_random)), ('drag_factor', fmt(st.drag_factor)),
                      ('brownian_factor', fmt(st.brownian_factor)), ('damping', fmt(st.damping)),
                      ('timestep', fmt(st.timestep)), ('subframes', st.subframes),
                      ('use_rotations', int(st.use_rotations)),
                      ('emit_from', ['VERT', 'FACE', 'VOLUME'].index(st.emit_from)),
                      ('render_type', st.render_type), ('instance_object', st.instance_object.name if st.instance_object else '-'),
                      ('hair_length', fmt(st.hair_length)), ('hair_step', st.hair_step),
                      ('display_step', st.display_step), ('render_step', st.render_step),
                      ('child_type', st.child_type), ('child_percent', st.child_percent),
                      ('rendered_child_count', st.rendered_child_count), ('clump_factor', fmt(st.clump_factor)),
                      ('clump_shape', fmt(st.clump_shape)), ('kink', st.kink), ('kink_amplitude', fmt(st.kink_amplitude)),
                      ('kink_frequency', fmt(st.kink_frequency)), ('roughness_1', fmt(st.roughness_1)),
                      ('root_radius', fmt(st.root_radius)), ('tip_radius', fmt(st.tip_radius)),
                      ('radius_scale', fmt(st.radius_scale)), ('seed', ps.seed)]
                lines.append('psys %s %s %s' % (o.name, st.name, ';'.join('%s=%s' % (k, v) for k, v in kv)))
                if st.type == 'HAIR':
                    eps = eo.particle_systems[pi]
                    mods = [m for m in eo.modifiers if m.type == 'PARTICLE_SYSTEM']
                    md = mods[pi]
                    mw = o.matrix_world
                    for i, pa in enumerate(eps.particles):
                        pts = [mw @ hk.co_object(eo, md, pa) for hk in pa.hair_keys]
                        lines.append('hk %d %s' % (i, ' '.join(v3(p) for p in pts)))
    with open(txt, 'w') as f:
        f.write('\n'.join(lines) + '\n')
    print('wrote', txt, len(lines))


argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
if argv and argv[0] == 'gen':
    gen(argv[1], argv[2])
elif argv and argv[0] == 'dump':
    dump(argv[1])
