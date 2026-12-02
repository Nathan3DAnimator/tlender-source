# Reference OpenVDB files for the Tlender reader/writer (vdb.c), made and checked with the OpenVDB that ships with
# Blender 5.1 (its `openvdb` Python module) and with Blender's own smoke cache.
#   blender -b --factory-startup --python tools/vdb_ref.py -- gen tests/data/vdb
#       5.1: the pyopenvdb files and the zip / none smoke caches; 4.2 (no openvdb module, but blosc caches): the blosc
#       caches, then dumped with 5.1: blender -b --python tools/vdb_ref.py -- dump <x>.vdb <x>.txt
#   blender -b --factory-startup --python tools/vdb_ref.py -- dump <file.vdb> <out.txt>
#   blender -b --factory-startup --python tools/vdb_ref.py -- check <folder>          (Tlender's files: <x>.vdb + <x>.txt)
# The .txt dump: every grid with its type, class, half flag, index->world matrix, background and the active voxels
# (tiles expanded), sorted.
import sys, os, shutil
try:
    import openvdb as vdb
except ImportError:  # Blender 4.x has no openvdb module: its caches are dumped by 5.1 (dump)
    vdb = None
import numpy as np


def grid_kind(g):
    t = g.valueTypeName
    return {"float": "float", "double": "float", "int32": "float", "vec3s": "vec3", "vec3d": "vec3"}.get(t, t)


def gclass(g):
    c = str(g.gridClass).lower().replace(" ", "").replace("_", "")
    return {"fogvolume": "fog", "levelset": "levelset", "staggered": "staggered"}.get(c, "unknown")


def fmt(v):
    if isinstance(v, (tuple, list)):
        return " ".join("%.9g" % float(x) for x in v)
    return "%.9g" % float(v)


def dump_grid(g, out):
    xf = g.transform
    o = xf.indexToWorld((0, 0, 0))
    ax = [xf.indexToWorld(e) for e in ((1, 0, 0), (0, 1, 0), (0, 0, 1))]
    out.append("grid %s %s %s %d" % (g.name, grid_kind(g), gclass(g), 1 if g.saveFloatAsHalf else 0))
    cols = [[ax[c][r] - o[r] for r in range(3)] + [0.0] for c in range(3)] + [list(o) + [1.0]]  # column-major
    out.append("xform " + " ".join("%.9g" % x for c in cols for x in c))
    out.append("bg " + fmt(g.background))
    vox = []
    for it in g.citerOnValues():
        lo, hi = it.min, it.max
        for i in range(lo[0], hi[0] + 1):
            for j in range(lo[1], hi[1] + 1):
                for k in range(lo[2], hi[2] + 1):
                    vox.append((i, j, k, it.value))
    vox.sort(key=lambda t: (t[0], t[1], t[2]))
    out.append("active %d" % len(vox))
    for i, j, k, v in vox:
        out.append("v %d %d %d %s" % (i, j, k, fmt(v)))


def dump(path, txt):
    grids, meta = vdb.readAll(path)
    out = ["grids %d" % len(grids)]
    for g in sorted(grids, key=lambda g: g.name):
        dump_grid(g, out)
    with open(txt, "w", newline="\n") as f:
        f.write("\n".join(out) + "\n")
    return len(grids)


def gen_py(folder):
    # A fog volume: a dense block and scattered voxels (partial leaves, far apart roots), voxel 0.1.
    fog = vdb.FloatGrid()
    fog.name = "density"
    fog.gridClass = vdb.GridClass.FOG_VOLUME
    fog.transform = vdb.createLinearTransform(voxelSize=0.1)
    acc = fog.getAccessor()
    for i in range(-3, 9):
        for j in range(0, 5):
            for k in range(2, 13):
                acc.setValueOn((i, j, k), 0.05 * (i + 4) + 0.01 * j + 0.003 * k)
    acc.setValueOn((100, -40, 7), 1.5)
    acc.setValueOn((-300, 5000, -1), 0.25)
    # A temperature grid on a translated non-uniform scale (ScaleTranslateMap).
    temp = vdb.FloatGrid()
    temp.name = "temperature"
    temp.transform = vdb.createLinearTransform([[0.2, 0, 0, 0], [0, 0.1, 0, 0], [0, 0, 0.05, 0], [1.0, -2.0, 0.5, 1]])
    a2 = temp.getAccessor()
    for i in range(0, 20):
        for j in range(0, 3):
            a2.setValueOn((i, j, i % 7), 300.0 + i * 12.5 - j)
    # A rotated transform (AffineMap).
    rot = vdb.FloatGrid()
    rot.name = "fuel"
    c, s = 0.8, 0.6
    rot.transform = vdb.createLinearTransform([[0.1 * c, 0.1 * s, 0, 0], [-0.1 * s, 0.1 * c, 0, 0], [0, 0, 0.1, 0], [0.3, 0.4, 0.5, 1]])
    a4 = rot.getAccessor()
    for i in range(0, 9):
        a4.setValueOn((i, 2 * i - 5, 3), 0.1 * i)
    # A velocity grid (vec3s).
    vel = vdb.Vec3SGrid()
    vel.name = "velocity"
    vel.transform = vdb.createLinearTransform(voxelSize=0.1)
    a3 = vel.getAccessor()
    for i in range(0, 10):
        for j in range(0, 10):
            a3.setValueOn((i, j, 0), (0.1 * i, -0.2 * j, 1.0 + i * j * 0.01))
    # A dense constant region (pruned into tiles).
    blk = vdb.FloatGrid()
    blk.name = "flame"
    blk.transform = vdb.createLinearTransform(voxelSize=0.25)
    blk.copyFromArray(np.full((24, 16, 16), 0.75, dtype=np.float32), ijk=(0, 0, 0))
    blk.prune()
    # A double grid and an int grid (read as float).
    dbl = vdb.DoubleGrid()
    dbl.name = "heat"
    dbl.transform = vdb.createLinearTransform(voxelSize=0.1)
    a5 = dbl.getAccessor()
    for i in range(0, 12):
        a5.setValueOn((i, i, -i), 1.0 / (i + 1))
    # A level set sphere (inactive -background inside).
    ls = vdb.createLevelSetSphere(radius=0.6, center=(0.1, 0.2, -0.3), voxelSize=0.1, halfWidth=3.0)
    ls.name = "surface"
    files = {"py_fog_full": [fog, temp, rot, vel, blk, dbl], "py_levelset": [ls]}
    for name, gl in files.items():
        p = os.path.join(folder, name + ".vdb")
        vdb.write(p, grids=gl)
        dump(p, os.path.join(folder, name + ".txt"))
    for g in (fog, temp, rot, vel, blk, ls):
        g.saveFloatAsHalf = True
    p = os.path.join(folder, "py_half.vdb")
    vdb.write(p, grids=[fog, temp, rot, vel, blk, ls])
    dump(p, os.path.join(folder, "py_half.txt"))


def gen_smoke(folder):
    import bpy
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.mesh.primitive_cube_add(size=0.6, location=(0, 0, 0))
    flow = bpy.context.active_object
    bpy.ops.object.quick_smoke()
    dom = [o for o in bpy.data.objects if o != flow][0]
    ds = [m for m in dom.modifiers if m.type == 'FLUID'][0].domain_settings
    ds.resolution_max = 24
    ds.cache_data_format = 'OPENVDB'
    [m for m in flow.modifiers if m.type == 'FLUID'][0].flow_settings.flow_type = 'BOTH'
    ds.use_noise = False
    ds.cache_frame_start, ds.cache_frame_end = 1, 6
    sc = bpy.context.scene
    sc.frame_start, sc.frame_end = 1, 6
    have = ds.bl_rna.properties["openvdb_cache_compress_type"].enum_items.keys()
    variants = [("BLOSC", "16"), ("BLOSC", "32")] if "BLOSC" in have else [("ZIP", "16"), ("ZIP", "32"), ("NONE", "16")]
    ver = "%d%d" % bpy.app.version[:2]
    for comp, depth in variants:
        tag = "blender%s_smoke_%s_%s" % (ver, comp.lower(), depth)
        cache = os.path.abspath(os.path.join(folder, "_cache_" + tag))
        ds.cache_directory = cache
        ds.openvdb_cache_compress_type = comp
        ds.openvdb_data_depth = depth
        ds.cache_type = 'ALL'
        with bpy.context.temp_override(scene=sc, active_object=dom, object=dom):
            bpy.ops.fluid.bake_all()
        src = os.path.join(cache, "data")
        files = sorted(f for f in os.listdir(src) if f.endswith(".vdb"))
        dst = os.path.join(folder, tag + ".vdb")
        shutil.copyfile(os.path.join(src, files[-1]), dst)
        if vdb:
            dump(dst, os.path.join(folder, tag + ".txt"))
        shutil.rmtree(cache, ignore_errors=True)
        print("smoke", tag, files[-1])


def compare(exp, got):
    if len(exp) != len(got):
        return "lines %d != %d" % (len(exp), len(got))
    for a, b in zip(exp, got):
        if a == b:
            continue
        fa, fb = a.split(), b.split()
        if len(fa) != len(fb) or fa[0] != fb[0]:
            return "%s | %s" % (a, b)
        for x, y in zip(fa[1:], fb[1:]):
            try:
                if abs(float(x) - float(y)) > 1e-5 * max(1.0, abs(float(x))):
                    return "%s | %s" % (a, b)
            except ValueError:
                if x != y:
                    return "%s | %s" % (a, b)
    return ""


def check(folder):
    import bpy
    ok = True
    for f in sorted(os.listdir(folder)):
        if not f.endswith(".vdb") or not os.path.exists(os.path.join(folder, f[:-4] + ".txt")):
            continue
        p = os.path.join(folder, f)
        exp = open(os.path.join(folder, f[:-4] + ".txt")).read().split("\n")
        tmp = p + ".blender.txt"
        dump(p, tmp)
        got = open(tmp).read().split("\n")
        os.remove(tmp)
        bad = compare(exp, got)
        vol = bpy.data.volumes.new("check")  # Blender's own Volume datablock reads it too
        vol.filepath = p
        vol.grids.load()
        names = sorted(g.name for g in vol.grids)
        print("CHECK", f, "OK" if not bad else "FAIL " + bad, "blender grids:", ",".join(names))
        ok &= not bad
    print("ALL", "OK" if ok else "FAIL")


def bpy_version():
    import bpy
    return tuple(bpy.app.version[:2])


argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
if argv and argv[0] == "gen":
    os.makedirs(argv[1], exist_ok=True)
    if bpy_version() >= (5, 0):
        gen_py(argv[1])
    gen_smoke(argv[1])
elif argv and argv[0] == "dump":
    dump(argv[1], argv[2])
elif argv and argv[0] == "check":
    check(argv[1])
