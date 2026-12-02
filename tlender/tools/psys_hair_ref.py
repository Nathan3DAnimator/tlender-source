# Legacy hair particles, strand by strand: references for `tlender_tests psys-hair` (tests/test_psys_hair.c).
#
#   blender -b --factory-startup --python tools/psys_hair_ref.py -- gen <out.blend> <out.txt>
#       one emitter per setting (a rotated, scaled UV sphere with a vertex group; hair particles with combed keys and
#       children: interpolated, simple, clump with shape/curve/noise, roughness 1/2/end with size, threshold and curve,
#       every kink type, twist with curve, parting, child length, virtual parents, vertex groups, B-spline, long hair),
#       and the evaluated strands: every parent and child point in world space, for the viewport (display amount and
#       steps) and the render (render amount and steps, evaluated with them as the display ones).
#   blender -b <file.blend> --factory-startup --python tools/psys_hair_ref.py -- dump <out.txt>
#       the same strands from any file (an exported one, the user's).
#
# The .txt: per system `psys <object> <system> <mode> parents <n> children <m> points <k>` then one `s` line per strand
# kept (every parent, every CHILD_STEP-th child): its index (parents, then children), its point count (a child cut by
# its length has fewer, a hidden one 1) and the points. `dump` keeps every strand.
import math
import os
import sys

import bpy

CASES = []  # (name, function(settings, psys, object))
CHILD_STEP = 4


def case(name):
    def deco(fn):
        CASES.append((name, fn))
        return fn
    return deco


@case('base')
def c_base(st, ps, ob):
    pass


@case('seed')
def c_seed(st, ps, ob):
    ps.seed = 3
    ps.child_seed = 5


@case('simple')
def c_simple(st, ps, ob):
    st.child_type = 'SIMPLE'
    st.child_radius = 0.08
    st.child_roundness = 0.4


@case('simple_kink')
def c_simple_kink(st, ps, ob):
    st.child_type = 'SIMPLE'
    st.child_radius = 0.05
    st.kink = 'CURL'
    st.kink_amplitude = 0.01
    st.kink_frequency = 3.0
    st.clump_factor = 0.5


@case('clump_pos')
def c_clump_pos(st, ps, ob):
    st.clump_factor = 0.7
    st.clump_shape = 0.35


@case('clump_neg')
def c_clump_neg(st, ps, ob):
    st.clump_factor = -0.63
    st.clump_shape = -0.3


def set_curve(cm, pts):
    c = cm.curves[0]
    while len(c.points) > 2:
        c.points.remove(c.points[1])
    c.points[0].location = pts[0]
    c.points[-1].location = pts[-1]
    for p in pts[1:-1]:
        c.points.new(p[0], p[1])
    cm.update()


@case('clump_curve')
def c_clump_curve(st, ps, ob):
    st.clump_factor = 0.5
    st.use_clump_curve = True
    set_curve(st.clump_curve, [(0.0, 1.0), (0.4, 0.3), (1.0, 0.8)])


@case('clump_noise')
def c_clump_noise(st, ps, ob):
    st.clump_factor = 0.8
    st.use_clump_noise = True
    st.clump_noise_size = 0.3


@case('rough1')
def c_rough1(st, ps, ob):
    st.roughness_1 = 0.02
    st.roughness_1_size = 0.3


@case('rough2')
def c_rough2(st, ps, ob):
    st.roughness_2 = 0.03
    st.roughness_2_size = 0.5


@case('rough2_thres')
def c_rough2_thres(st, ps, ob):
    st.roughness_2 = 0.03
    st.roughness_2_size = 0.01
    st.roughness_2_threshold = 0.4


@case('roughend')
def c_roughend(st, ps, ob):
    st.roughness_endpoint = 0.04
    st.roughness_end_shape = 1.7


@case('rough_curve')
def c_rough_curve(st, ps, ob):
    st.roughness_1 = 0.03
    st.roughness_1_size = 0.5
    st.use_roughness_curve = True
    set_curve(st.roughness_curve, [(0.0, 0.0), (0.5, 0.8), (1.0, 0.4)])


for _k in ('CURL', 'RADIAL', 'WAVE', 'BRAID', 'SPIRAL'):
    def _mk(k):
        def fn(st, ps, ob):
            st.kink = k
            st.kink_amplitude = 0.015
            st.kink_frequency = 3.0
            if k == 'SPIRAL':
                st.kink_extra_steps = 4
                st.kink_frequency = 2.0
                st.kink_shape = 0.3
        return fn
    case('kink_' + _k.lower())(_mk(_k))


@case('kink_more')
def c_kink_more(st, ps, ob):
    st.kink = 'WAVE'
    st.kink_amplitude = 0.02
    st.kink_frequency = 2.5
    st.kink_shape = -0.4
    st.kink_flat = 0.3
    st.kink_amplitude_clump = 0.5
    st.kink_amplitude_random = 0.4
    st.kink_axis = 'X'
    st.kink_axis_random = 0.3
    st.clump_factor = 0.4


@case('twist')
def c_twist(st, ps, ob):
    st.twist = 1.5
    st.clump_factor = 0.3


@case('twist_curve')
def c_twist_curve(st, ps, ob):
    st.twist = 2.0
    st.use_twist_curve = True
    set_curve(st.twist_curve, [(0.0, 0.0), (0.6, 0.9), (1.0, 1.0)])


@case('parting')
def c_parting(st, ps, ob):
    st.child_parting_factor = 0.8
    st.child_parting_min = 5.0
    st.child_parting_max = 40.0


@case('length')
def c_length(st, ps, ob):
    st.child_length = 0.6
    st.child_length_threshold = 0.3


@case('virtual')
def c_virtual(st, ps, ob):
    st.virtual_parents = 0.5
    st.clump_factor = 0.5


@case('vgroups')
def c_vgroups(st, ps, ob):
    st.clump_factor = 0.6
    st.roughness_1 = 0.02
    st.roughness_2 = 0.02
    st.roughness_endpoint = 0.02
    st.kink = 'CURL'
    st.kink_amplitude = 0.01
    st.twist = 1.0
    for k in ('density', 'length', 'clump', 'kink', 'roughness_1', 'roughness_2', 'roughness_end', 'twist'):
        setattr(ps, 'vertex_group_' + k, 'Peso')
    ps.invert_vertex_group_roughness_2 = True


@case('bspline')
def c_bspline(st, ps, ob):
    st.use_hair_bspline = True
    st.clump_factor = 0.3


@case('longhair')
def c_longhair(st, ps, ob):
    st.create_long_hair_children = True
    st.clump_factor = 0.2


@case('parents')
def c_parents(st, ps, ob):
    st.use_parent_particles = True
    st.length_random = 0.4


@case('twist_spiral')
def c_twist_spiral(st, ps, ob):
    st.kink = 'SPIRAL'
    st.kink_amplitude = 0.02
    st.kink_frequency = 2.0
    st.kink_extra_steps = 6
    st.kink_amplitude_random = 0.3
    st.kink_axis_random = 0.4
    st.twist = 1.2
    st.roughness_2 = 0.01


@case('notrand')
def c_notrand(st, ps, ob):
    st.use_emit_random = False
    st.clump_factor = 0.4


@case('simple_rough')
def c_simple_rough(st, ps, ob):
    st.child_type = 'SIMPLE'
    st.child_radius = 0.06
    st.child_roundness = 0.8
    st.roughness_1 = 0.01
    st.roughness_2 = 0.01
    st.roughness_endpoint = 0.01
    st.child_length = 0.7
    st.child_length_threshold = 0.2


@case('bonnie')
def c_bonnie(st, ps, ob):
    # WitheredBonnie's settings: interpolated, clump -0.63 with shape 0, random roughness 0.003 (size 0.01)
    st.clump_factor = -0.6307759
    st.clump_shape = 0.0
    st.roughness_2 = 0.003
    st.roughness_2_size = 0.01
    st.kink_amplitude = -0.006
    st.kink_frequency = 7.227
    st.kink_shape = -0.999
    st.child_percent = 2
    st.rendered_child_count = 3
    st.root_radius = 0.448
    st.tip_radius = 0.036
    st.radius_scale = 0.008
    st.shape = 0.7923
    st.use_advanced_hair = True


def fmt(v):
    return '%.7g' % v


def make_emitter(name, loc):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=16, ring_count=8, radius=0.5, location=loc)
    o = bpy.context.active_object
    o.name = name
    o.data.name = name
    o.rotation_euler = (0.3, -0.2, 0.5)
    o.scale = (1.0, 1.3, 0.8)
    vg = o.vertex_groups.new(name='Peso')
    for v in o.data.vertices:
        vg.add([v.index], 0.5 + 0.5 * math.sin(3.0 * v.co.x + 2.0 * v.co.z), 'REPLACE')
    return o


def gen(blend, txt):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    sc = bpy.context.scene
    for i, (name, fn) in enumerate(CASES):
        ob = make_emitter('E_' + name, ((i % 6) * 2.0, (i // 6) * 2.0, 0.0))
        ob.modifiers.new('Hair', 'PARTICLE_SYSTEM')
        ps = ob.particle_systems[0]
        ps.name = 'Hair'
        st = ps.settings
        st.name = 'H_' + name
        st.type = 'HAIR'
        st.count = 24
        st.hair_length = 0.3
        st.hair_step = 5
        st.display_step = 2
        st.render_step = 3
        st.child_type = 'INTERPOLATED'
        st.child_percent = 3
        st.rendered_child_count = 6
        st.use_advanced_hair = True
        fn(st, ps, ob)
        bpy.context.view_layer.objects.active = ob
        for o in sc.objects:
            o.select_set(o == ob)
        bpy.ops.object.mode_set(mode='PARTICLE_EDIT')
        bpy.ops.object.mode_set(mode='OBJECT')
        dg = bpy.context.evaluated_depsgraph_get()
        eo = ob.evaluated_get(dg)
        md = eo.modifiers['Hair']
        eps = eo.particle_systems[0]
        for p, pa in enumerate(ps.particles):  # combed: a bend growing along the strand, different per strand
            epa = eps.particles[p]
            nk = len(pa.hair_keys)
            for k in range(1, nk):
                co = epa.hair_keys[k].co_object(eo, md, epa)
                a = 0.05 * k * k / nk
                co.x += a * math.cos(p * 0.7)
                co.y += a * math.sin(p * 0.7)
                co.z -= 0.015 * k
                pa.hair_keys[k].co_object_set(eo, md, epa, co)
    if os.path.exists(blend):
        os.remove(blend)  # no .blend1 next to it
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True)
    dump(txt, CHILD_STEP)


def strands(ob, ps_index, step):
    dg = bpy.context.evaluated_depsgraph_get()
    eo = ob.evaluated_get(dg)
    eps = eo.particle_systems[ps_index]
    st = eps.settings
    np_ = len(eps.particles)
    nc = len(eps.child_particles)
    seg = 1 << st.display_step
    extra = st.kink_extra_steps if st.kink == 'SPIRAL' else 0
    out = []
    for i in range(np_ + nc):
        if i >= np_ and (i - np_) % step:
            continue
        pts = []
        for k in range(seg + 1 + extra):
            v = eps.co_hair(eo, particle_no=i, step=k)
            if k > 0 and v.length == 0.0:
                break
            pts.append(v)
        out.append((i, pts))
    return np_, nc, seg + extra, out


def dump(txt, step=1):
    lines = []
    for ob in bpy.data.objects:
        for pi, ps in enumerate(getattr(ob, 'particle_systems', [])):
            st = ps.settings
            if st.type != 'HAIR':
                continue
            for mode in ('view', 'render'):
                saved = (st.child_percent, st.display_step)
                if mode == 'render':
                    st.child_percent = st.rendered_child_count
                    st.display_step = st.render_step
                np_, nc, seg, out = strands(ob, pi, step)
                st.child_percent, st.display_step = saved
                lines.append('psys %s %s %s parents %d children %d points %d' % (
                    ob.name.replace(' ', '_'), ps.name.replace(' ', '_'), mode, np_, nc, seg + 1))
                for i, pts in out:
                    lines.append('s %d %d %s' % (i, len(pts), ' '.join('%s %s %s' % (fmt(v.x), fmt(v.y), fmt(v.z)) for v in pts)))
            bpy.context.evaluated_depsgraph_get()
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
