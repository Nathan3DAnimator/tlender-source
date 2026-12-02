# Unedited legacy hair (fur): references for `tlender_tests fur-unedited` (tests/test_psys_hair.c).
#
#   blender -b --factory-startup --python tools/fur_unedited_ref.py -- gen <out.blend>
#       one emitter per case, each with a hair particle system nobody combed: the file keeps no particles (Blender
#       makes them every time it evaluates the system), like the fur of NovaBandit's Withered Foxy. Cases: jittered
#       (even, not even, the jitter amount and particles per face set), random, not in random order, a density group,
#       a seed, a zero Hair Length with the children's roughness making the fur, and a Subdivision before the
#       particle system (the roots on the subdivided surface).
#   blender -b <file.blend> --factory-startup --python tools/fur_unedited_ref.py -- dump <out.txt> [step]
#       the evaluated strands in tools/psys_hair_ref.py's format (every parent, every 8th child; the particle
#       system modifiers turned on in the viewport first, as the render has them), and per system a
#       `stat <object> <mode> <strands> <mean length> <bbox min xyz> <bbox max xyz> <step>` line: all the strands,
#       the mean and the box over the parents and every step-th child (1: all of them; a user's big file: more).
import math
import os
import sys

import bpy

CASES = []
CHILD_STEP = 8


def case(name):
    def deco(fn):
        CASES.append((name, fn))
        return fn
    return deco


@case('jit_even')
def c_jit_even(st, ps, ob):
    pass


@case('jit_uneven')
def c_jit_uneven(st, ps, ob):
    st.use_even_distribution = False


@case('jit_user')
def c_jit_user(st, ps, ob):
    st.userjit = 5
    st.jitter_factor = 0.4


@case('rand')
def c_rand(st, ps, ob):
    st.distribution = 'RAND'


@case('notrand')
def c_notrand(st, ps, ob):
    st.use_emit_random = False


@case('density')
def c_density(st, ps, ob):
    ps.vertex_group_density = 'Peso'


@case('seed')
def c_seed(st, ps, ob):
    ps.seed = 7
    ps.child_seed = 3


@case('fuzz')
def c_fuzz(st, ps, ob):
    # the Foxy's fur: no length, the children's random roughness (and the end roughness) make it
    st.hair_length = 0.0
    st.roughness_2 = 0.02
    st.roughness_2_size = 1.0
    st.roughness_2_threshold = 0.43
    st.roughness_endpoint = 0.006
    st.roughness_end_shape = 0.2
    st.root_radius = 0.09
    st.tip_radius = 0.0
    st.radius_scale = 0.01


@case('subsurf')
def c_subsurf(st, ps, ob):
    st.hair_length = 0.0
    st.roughness_2 = 0.012
    st.roughness_endpoint = 0.014
    st.roughness_end_shape = 9.6


def make_emitter(name, loc, subsurf):
    bpy.ops.mesh.primitive_uv_sphere_add(segments=12, ring_count=6, radius=0.5, location=loc)
    o = bpy.context.active_object
    o.name = name
    o.data.name = name
    o.rotation_euler = (0.3, -0.2, 0.5)
    o.scale = (1.0, 1.3, 0.8)
    vg = o.vertex_groups.new(name='Peso')
    for v in o.data.vertices:
        vg.add([v.index], max(0.0, math.sin(3.0 * v.co.x + 2.0 * v.co.z)), 'REPLACE')
    if subsurf:
        sd = o.modifiers.new('Subdivision', 'SUBSURF')
        sd.levels = 1
        sd.render_levels = 2
    return o


def gen(blend):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    for i, (name, fn) in enumerate(CASES):
        ob = make_emitter('E_' + name, ((i % 5) * 2.0, (i // 5) * 2.0, 0.0), name == 'subsurf')
        md = ob.modifiers.new('Fur', 'PARTICLE_SYSTEM')
        md.show_viewport = False  # as the Foxy's: on in the render only
        ps = ob.particle_systems[0]
        ps.name = 'Fur'
        st = ps.settings
        st.name = 'F_' + name
        st.type = 'HAIR'
        st.count = 200
        st.hair_length = 0.06
        st.hair_step = 5
        st.display_step = 2
        st.render_step = 3
        st.child_type = 'INTERPOLATED'
        st.child_percent = 4
        st.rendered_child_count = 8
        fn(st, ps, ob)
    if os.path.exists(blend):
        os.remove(blend)
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True)


def fmt(v):
    return '%.7g' % v


def strands(ob, ps_index, step, sample=1):
    dg = bpy.context.evaluated_depsgraph_get()
    eo = ob.evaluated_get(dg)
    eps = eo.particle_systems[ps_index]
    st = eps.settings
    np_ = len(eps.particles)
    nc = len(eps.child_particles)
    seg = 1 << st.display_step
    out = []
    for i in range(np_ + nc):
        if i >= np_ and (i - np_) % sample:
            continue
        pts = []
        for k in range(seg + 1):
            v = eps.co_hair(eo, particle_no=i, step=k)
            if k > 0 and v.length == 0.0:
                break
            pts.append(v)
        out.append((i, pts))
    return np_, nc, seg, out


def dump(txt, sample=1):
    for ob in bpy.data.objects:
        if ob.animation_data:  # drivers that turn them off again (the user's rigs)
            for d in ob.animation_data.drivers:
                if 'show_viewport' in d.data_path:
                    d.mute = True
        for md in getattr(ob, 'modifiers', []):
            if md.type == 'PARTICLE_SYSTEM':
                md.show_viewport = True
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
                np_, nc, seg, out = strands(ob, pi, CHILD_STEP, sample)
                st.child_percent, st.display_step = saved
                lo = [1e30] * 3
                hi = [-1e30] * 3
                tot = 0.0
                for i, pts in out:
                    tot += sum((pts[k] - pts[k - 1]).length for k in range(1, len(pts)))
                    for v in pts:
                        for a in range(3):
                            lo[a] = min(lo[a], v[a])
                            hi[a] = max(hi[a], v[a])
                name = ob.name.replace(' ', '_')
                lines.append('psys %s %s %s parents %d children %d points %d' % (
                    name, ps.name.replace(' ', '_'), mode, np_, nc, seg + 1))
                for i, pts in out:
                    if i >= np_ and (i - np_) % max(CHILD_STEP, sample):
                        continue
                    lines.append('s %d %d %s' % (i, len(pts), ' '.join('%s %s %s' % (fmt(v.x), fmt(v.y), fmt(v.z)) for v in pts)))
                lines.append('stat %s %s %d %s %s %d' % (name, mode, np_ + nc, fmt(tot / max(1, len(out))),
                                                         ' '.join(fmt(x) for x in lo + hi), sample))
            bpy.context.evaluated_depsgraph_get()
    with open(txt, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def main():
    argv = sys.argv[sys.argv.index('--') + 1:] if '--' in sys.argv else []
    if argv and argv[0] == 'gen':
        gen(argv[1])
    elif argv and argv[0] == 'dump':
        dump(argv[1], int(argv[2]) if len(argv) > 2 else 1)
    else:
        print(__doc__)


main()
