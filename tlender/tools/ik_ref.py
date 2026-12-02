# Reference poses of Blender's Standard IK for tests/test_ik.c (tests/ik_ref.inc).
#   blender -b --factory-startup --python tools/ik_ref.py -- tests/ik_ref.inc tests/data/ik/ik_ref.blend
# Each case builds a small armature (chain + target + pole bones, all in armature space at identity), sets the bones'
# IK settings and FK pose, adds one IK constraint and writes the evaluated pose matrix of every bone.
import bpy, sys, math
from mathutils import Quaternion, Euler

out = sys.argv[sys.argv.index("--") + 1]


def bone(name, head, tail, parent=None, connect=False, roll=0.0, **kw):
    d = {"name": name, "head": head, "tail": tail, "parent": parent, "connect": connect, "roll": roll}
    d.update(kw)
    return d


def leg(bent=True, roll=0.0, root_parent=None):
    y = -0.1 if bent else 0.0
    return [bone("Thigh", (0, 0, 2), (0, y, 1), root_parent, roll=roll), bone("Shin", (0, y, 1), (0, 0, 0), "Thigh", True, roll)]


def q(axis, deg):
    return tuple(Quaternion(axis, math.radians(deg)))


CASES = []


def case(name, bones, owner, target, **con):
    CASES.append({"name": name, "bones": bones, "owner": owner, "target": target, "con": con})


T = lambda p: bone("Target", p, (p[0], p[1] + 0.2, p[2]))
P = lambda p: bone("Pole", p, (p[0], p[1] - 0.2, p[2]))

case("perna dobrada", leg() + [T((0, 0.3, 0.5))], "Shin", "Target")
case("perna reta, polo", leg(False) + [T((0.2, 0, 0.6)), P((0, -1, 1))], "Shin", "Target", pole="Pole")
case("perna reta, polo a 90", leg(False) + [T((0.2, 0, 0.6)), P((0, -1, 1))], "Shin", "Target", pole="Pole", pole_angle=90)
case("perna, polo a -45 e rolagem", leg(True, 0.5) + [T((0.3, 0.2, 0.7)), P((1, -1, 1))], "Shin", "Target", pole="Pole",
     pole_angle=-45)
case("perna reta sem polo", leg(False) + [T((0.1, 0.2, 0.8))], "Shin", "Target")
arm3 = [bone("A", (0, 0, 0), (1, 0, 0.1)), bone("B", (1, 0, 0.1), (2, 0.1, 0), "A", True, 0.3),
        bone("C", (2, 0.1, 0), (2.8, 0, -0.1), "B", True, -0.2)]
case("três ossos com polo", arm3 + [T((1.5, 0.8, 0.3)), P((1, 0, 2))], "C", "Target", pole="Pole", chain=3)
case("três ossos, polo a 30", arm3 + [T((1.8, -0.6, -0.5)), P((1, 1, 1))], "C", "Target", pole="Pole", chain=3,
     pole_angle=30)
hand = leg() + [bone("Foot", (0, 0, 0), (0, -0.3, -0.1), "Shin", True), T((0.2, 0.2, 0.6))]
case("sem usar a ponta", hand, "Foot", "Target", use_tail=False, chain=2)
spine = [bone("Torso", (0, 0, 3), (0, 0, 3.5), pose_q=q((0, 1, 0), 20), pose_s=(1.3, 1.3, 1.3)),
         bone("S1", (0, 0, 3.5), (0, 0.1, 4), "Torso", True), bone("S2", (0, 0.1, 4), (0, 0, 4.5), "S1", True),
         bone("S3", (0, 0, 4.5), (0, -0.1, 5), "S2", True), T((0.6, 0.4, 5.6))]
case("cadeia até a raiz (pai girado e escalado)", spine, "S3", "Target", chain=0)
case("estique 0,5 fora do alcance", [dict(b, ik_stretch=0.5) for b in leg()] + [T((0, 0.5, -0.8))], "Shin", "Target")
case("estique 1", [dict(b, ik_stretch=1.0) for b in leg()] + [T((0.3, 0.2, -0.6))], "Shin", "Target")
case("estique só no joelho, polo", [leg()[0], dict(leg()[1], ik_stretch=0.7)] + [T((0, 0.1, -0.5)), P((0, -1, 1))],
     "Shin", "Target", pole="Pole")
case("sem esticar (desligado)", [dict(b, ik_stretch=1.0) for b in leg()] + [T((0, 0.5, -0.8))], "Shin", "Target",
     use_stretch=False)
case("trava Y", [dict(b, lock=(0, 1, 0)) for b in leg()] + [T((0.4, 0.3, 0.6))], "Shin", "Target")
case("trava X e Y", [dict(b, lock=(1, 1, 0)) for b in leg()] + [T((0.4, 0.3, 0.6))], "Shin", "Target")
case("trava Y e Z", [dict(b, lock=(0, 1, 1)) for b in leg()] + [T((0.4, 0.3, 0.6))], "Shin", "Target")
case("trava X e Z", [dict(b, lock=(1, 0, 1)) for b in leg(True, 0.4)] + [T((0.4, 0.3, 0.6))], "Shin", "Target")
case("trava X no joelho, polo", [leg()[0], dict(leg()[1], lock=(0, 1, 1))] + [T((0.2, 0.4, 0.5)), P((0, -1, 1))],
     "Shin", "Target", pole="Pole")
case("limites X e Z", [dict(leg()[0], limit=(1, 0, 1), lmin=(-30, 0, -20), lmax=(60, 0, 20)),
                      dict(leg()[1], limit=(1, 0, 0), lmin=(0, 0, 0), lmax=(120, 0, 0))] + [T((0.5, 0.5, 0.7))],
     "Shin", "Target")
case("limite Y", [dict(b, limit=(0, 1, 0), lmin=(0, -10, 0), lmax=(0, 15, 0)) for b in leg()] + [T((0.6, 0.2, 0.9))],
     "Shin", "Target")
case("limite com trava Y", [dict(b, lock=(0, 1, 0), limit=(1, 0, 0), lmin=(-20, 0, 0), lmax=(40, 0, 0)) for b in leg()] +
     [T((0.2, 0.6, 0.6))], "Shin", "Target")
case("limite de cotovelo", [dict(b, lock=(0, 0, 1), limit=(1, 1, 0), lmin=(0, -15, 0), lmax=(90, 15, 0)) for b in leg()] +
     [T((0.3, 0.6, 0.6))], "Shin", "Target")
case("rigidez", [dict(leg()[0], stiff=(0.5, 0.0, 0.9)), dict(leg()[1], stiff=(0.2, 0.7, 0.0))] + [T((0.5, 0.3, 0.6))],
     "Shin", "Target")
case("rigidez 1", [dict(leg()[0], stiff=(1.0, 1.0, 1.0)), leg()[1]] + [T((0.5, 0.3, 0.6))], "Shin", "Target")
case("rotação", leg() + [dict(T((0.2, 0.3, 0.6)), pose_q=q((1, 0, 0), 40))], "Shin", "Target", use_rotation=True,
     orient_weight=0.5)
case("só rotação", leg() + [dict(T((0.2, 0.3, 0.6)), pose_q=q((0, 0, 1), 60))], "Shin", "Target", use_rotation=True,
     use_location=False)
case("peso 0,3 com rotação", leg() + [dict(T((0.2, 0.3, 0.6)), pose_q=q((1, 0, 0), 40))], "Shin", "Target",
     use_rotation=True, weight=0.3)
case("influência 0,5", leg() + [T((0.3, 0.4, 0.6))], "Shin", "Target", influence=0.5)
case("influência 0,5 com polo", leg(False) + [T((0.3, 0.1, 0.6)), P((1, -1, 1))], "Shin", "Target", pole="Pole",
     influence=0.5)
case("5 iterações", leg() + [T((0.5, 0.5, 0.5))], "Shin", "Target", iterations=5)
case("alvo longe sem estique", leg() + [T((0.5, 0.5, -1.5))], "Shin", "Target")
case("FK dobrado com polo", [dict(leg()[0], pose_q=q((1, 0, 0), 25)), dict(leg()[1], pose_q=q((0.3, 0, 1), -30))] +
     [T((0.4, -0.3, 0.7)), P((0, -1, 1.5))], "Shin", "Target", pole="Pole")
case("FK dobrado e torcido", [dict(leg()[0], pose_q=q((0, 1, 0), 35)), dict(leg()[1], pose_q=q((1, 0.2, 0), 50))] +
     [T((-0.3, 0.2, 0.9))], "Shin", "Target")
case("pai com escala não uniforme", [bone("Hip", (0, 0, 2.5), (0, 0, 2), pose_s=(1.0, 0.8, 1.4))] +
     leg(True, 0.0, "Hip") + [T((0.2, 0.4, 0.4))], "Shin", "Target")
case("pai com escala não uniforme e polo", [bone("Hip", (0, 0, 2.5), (0, 0, 2), pose_s=(1.0, 0.8, 1.4))] +
     leg(False, 0.0, "Hip") + [T((0.2, 0.4, 0.4)), P((0, -1, 1))], "Shin", "Target", pole="Pole")


for it in (1, 2, 5, 20):
    case("rotação, %d iterações" % it, leg() + [dict(T((0.2, 0.3, 0.6)), pose_q=q((1, 0, 0), 40))], "Shin", "Target",
         use_rotation=True, orient_weight=0.5, iterations=it)
case("só rotação, 1 iteração", leg() + [dict(T((0.2, 0.3, 0.6)), pose_q=q((0, 0, 1), 60))], "Shin", "Target",
     use_rotation=True, use_location=False, iterations=1)
case("posição, 1 iteração", leg() + [T((0.5, 0.5, 0.5))], "Shin", "Target", iterations=1)

def build(c, name="Rig", keep=False, loc=(0, 0, 0)):
    if not keep:
        for ob in list(bpy.data.objects):
            bpy.data.objects.remove(ob)
    arm = bpy.data.armatures.new(name)
    ob = bpy.data.objects.new(name, arm)
    ob.location = loc
    bpy.context.scene.collection.objects.link(ob)
    bpy.context.view_layer.objects.active = ob
    bpy.ops.object.mode_set(mode="EDIT")
    for b in c["bones"]:
        eb = arm.edit_bones.new(b["name"])
        eb.head, eb.tail, eb.roll = b["head"], b["tail"], b["roll"]
    for b in c["bones"]:
        if b["parent"]:
            eb = arm.edit_bones[b["name"]]
            eb.parent = arm.edit_bones[b["parent"]]
            eb.use_connect = b["connect"]
    bpy.ops.object.mode_set(mode="POSE")
    for b in c["bones"]:
        pb = ob.pose.bones[b["name"]]
        pb.rotation_mode = "QUATERNION"
        pb.rotation_quaternion = b.get("pose_q", (1, 0, 0, 0))
        pb.scale = b.get("pose_s", (1, 1, 1))
        lk = b.get("lock", (0, 0, 0))
        pb.lock_ik_x, pb.lock_ik_y, pb.lock_ik_z = (bool(v) for v in lk)
        lm = b.get("limit", (0, 0, 0))
        pb.use_ik_limit_x, pb.use_ik_limit_y, pb.use_ik_limit_z = (bool(v) for v in lm)
        mn, mx = b.get("lmin", (-180, -180, -180)), b.get("lmax", (180, 180, 180))
        pb.ik_min_x, pb.ik_min_y, pb.ik_min_z = (math.radians(v) for v in mn)
        pb.ik_max_x, pb.ik_max_y, pb.ik_max_z = (math.radians(v) for v in mx)
        st = tuple(min(v, 0.99) for v in b.get("stiff", (0, 0, 0)))  # Blender keeps the stiffness up to 0.99
        pb.ik_stiffness_x, pb.ik_stiffness_y, pb.ik_stiffness_z = st
        pb.ik_stretch = b.get("ik_stretch", 0.0)
    con = c["con"]
    k = ob.pose.bones[c["owner"]].constraints.new("IK")
    k.target, k.subtarget = ob, c["target"]
    if con.get("pole"):
        k.pole_target, k.pole_subtarget = ob, con["pole"]
        k.pole_angle = math.radians(con.get("pole_angle", 0.0))
    k.chain_count = con.get("chain", 2)
    k.use_tail = con.get("use_tail", True)
    k.use_stretch = con.get("use_stretch", True)
    k.iterations = con.get("iterations", 500)
    k.use_location = con.get("use_location", True)
    k.use_rotation = con.get("use_rotation", False)
    k.weight = con.get("weight", 1.0)
    k.orient_weight = con.get("orient_weight", 1.0)
    k.influence = con.get("influence", 1.0)
    bpy.ops.object.mode_set(mode="OBJECT")
    ob.select_set(False)
    dg = bpy.context.evaluated_depsgraph_get()
    dg.update()
    ev = ob.evaluated_get(dg)
    return {b["name"]: ev.pose.bones[b["name"]].matrix.copy() for b in c["bones"]}


def f(v):
    s = "%.9g" % v
    if "." not in s and "e" not in s:
        s += ".0"
    return s + "f"


def cstr(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


lines = ["// Generated by tools/ik_ref.py in Blender %s: do not edit." % bpy.app.version_string]
for c in CASES:
    mats = build(c)
    names = [b["name"] for b in c["bones"]]
    con = c["con"]
    lines.append("{ %s, %d, {" % (cstr(c["name"]), len(names)))
    for b in c["bones"]:
        m = mats[b["name"]]
        qv = b.get("pose_q", (1, 0, 0, 0))
        sv = b.get("pose_s", (1, 1, 1))
        lk = b.get("lock", (0, 0, 0))
        lm = b.get("limit", (0, 0, 0))
        mn, mx = b.get("lmin", (-180, -180, -180)), b.get("lmax", (180, 180, 180))
        st = tuple(min(v, 0.99) for v in b.get("stiff", (0, 0, 0)))  # Blender keeps the stiffness up to 0.99
        pose = ", ".join(f(m[r][cc]) for cc in range(4) for r in range(4))  # column-major, as Tlender's mat4
        lines.append("    { %s, %d, %d, { %s }, { %s }, %s, { %s }, { %s }, %d, %d, { %s }, { %s }, { %s }, %s, { %s } }," % (
            cstr(b["name"]), names.index(b["parent"]) if b["parent"] else -1, 1 if b["connect"] else 0,
            ", ".join(f(v) for v in b["head"]), ", ".join(f(v) for v in b["tail"]), f(b["roll"]),
            ", ".join(f(v) for v in qv), ", ".join(f(v) for v in sv),
            lk[0] | lk[1] << 1 | lk[2] << 2, lm[0] | lm[1] << 1 | lm[2] << 2,
            ", ".join(f(math.radians(v)) for v in mn), ", ".join(f(math.radians(v)) for v in mx),
            ", ".join(f(v) for v in st), f(b.get("ik_stretch", 0.0)), pose))
    lines.append("  }, %d, %d, %d, %d, %d, %d, %d, %d, %d, %s, %s, %s, %s, %s }," % (
        names.index(c["owner"]), names.index(c["target"]), names.index(con["pole"]) if con.get("pole") else -1,
        con.get("chain", 2), 1 if con.get("use_tail", True) else 0, 1 if con.get("use_stretch", True) else 0,
        1 if con.get("use_location", True) else 0, 1 if con.get("use_rotation", False) else 0, con.get("iterations", 500),
        f(con.get("weight", 1.0)), f(con.get("orient_weight", 1.0)), f(con.get("influence", 1.0)),
        f(math.radians(con.get("pole_angle", 0.0))), f(con.get("head_tail", 0.0))))
with open(out, "w", encoding="utf-8", newline="\n") as fp:
    fp.write("\n".join(lines) + "\n")
print("ik_ref: %d casos -> %s" % (len(CASES), out))

# The same cases as one .blend (an armature "IK00", "IK01"... per case) for the importer's test.
if len(sys.argv) > sys.argv.index("--") + 2:
    blend = sys.argv[sys.argv.index("--") + 2]
    for ob in list(bpy.data.objects):
        bpy.data.objects.remove(ob)
    for i, c in enumerate(CASES):
        build(c, "IK%02d" % i, True, (i * 6.0, 0, 0))
    bpy.data.orphans_purge(do_recursive=True)
    bpy.context.preferences.filepaths.save_version = 0  # no .blend1
    bpy.ops.wm.save_as_mainfile(filepath=blend, compress=True)
    print("ik_ref: %s" % blend)
