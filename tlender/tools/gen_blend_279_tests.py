# Generates the Blender 2.79 .blend files of Tlender's importer tests (sugestão #83). Runs in Blender 2.79b (Python 3.5:
# no f-strings, the 2.7x API: scene layers, groups, lamps, Blender Internal materials).
#
#   blender279 -b --factory-startup --python tools/gen_blend_279_tests.py -- [<out_root>]
#
# Writes <out_root>/v279/ (default tests/data/blend/v279):
#   cycles.blend  Cycles scene: meshes with two UV maps, seams, smooth faces and modifiers on layers 1-20 (some hidden by
#                 scene.lay, an object on several layers), groups (one instanced by an empty, one not), Cycles materials
#                 (Principled v1 with an image, Diffuse + Glossy Sharp, Emission, without nodes), lamps of every kind with
#                 and without nodes, perspective and orthographic cameras, world, render, markers
#   bi.blend      the same objects with Blender Internal: materials (color, specular, hardness, alpha, emit, mirror,
#                 image texture slots, a node material) and lamps (energy, Hemi)
#   rig.blend     an armature with a chain, a B-Bone, constraints (IK, Copy Rotation, Track To), an action with
#                 Bezier/linear/constant keys and a Cycles modifier, a skinned mesh, a mesh parented to a bone, an
#                 animated object with a driver
# Each file gets <name>.279.json: what Blender 2.79 sees (layers, groups, BI materials, lamps, world matrices and bone
# poses at a few frames). The reference of the conversion is the same file opened in a modern Blender
# (tools/gen_blend_import_tests.py -- --dump <file> <name>.json), which applies Blender's own versioning.
import json
import math
import os
import sys

import bpy
import bmesh
from mathutils import Matrix, Vector

SAMPLE_FRAMES = [1, 6, 12, 19, 30]


def out_root():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if argv:
        return os.path.abspath(argv[0])
    here = os.path.dirname(os.path.abspath(__file__))
    return os.path.join(here, "..", "tests", "data", "blend")


def r6(x):
    return round(float(x), 6)


def vec(v):
    return [r6(x) for x in v]


def mat_rows(m):
    return [r6(m[i][j]) for i in range(4) for j in range(4)]  # flat, by rows (as gen_blend_import_tests.py)


def reset():
    bpy.ops.wm.read_factory_settings()
    sc = bpy.context.scene
    for ob in list(sc.objects):
        sc.objects.unlink(ob)
        bpy.data.objects.remove(ob)
    return sc


def layers(*idx):
    return [i in idx for i in range(20)]


def link(sc, ob, lay=(0,)):
    sc.objects.link(ob)
    ob.layers = layers(*lay)
    return ob


def mesh_object(sc, name, build, lay=(0,), loc=(0, 0, 0)):
    me = bpy.data.meshes.new(name + "Mesh")
    bm = bmesh.new()
    build(bm)
    bm.to_mesh(me)
    bm.free()
    ob = bpy.data.objects.new(name, me)
    ob.location = loc
    return link(sc, ob, lay)


def add_uvs(me, seam_first=True):
    # two UV maps: "UVMap" (planar XY) and "Render" (planar XZ, active for render)
    bm = bmesh.new()
    bm.from_mesh(me)
    a = bm.loops.layers.uv.new("UVMap")
    b = bm.loops.layers.uv.new("Render")
    for f in bm.faces:
        for l in f.loops:
            co = l.vert.co
            l[a].uv = (co.x * 0.5 + 0.5, co.y * 0.5 + 0.5)
            l[b].uv = (co.x * 0.25 + 0.5, co.z * 0.25 + 0.5)
    if seam_first:
        for e in list(bm.edges)[:4]:
            e.seam = True
    bm.to_mesh(me)
    bm.free()
    me.uv_textures["Render"].active_render = True
    me.uv_textures.active = me.uv_textures["UVMap"]


def build_cube(bm):
    bmesh.ops.create_cube(bm, size=2.0)


def build_sphere(bm):
    bmesh.ops.create_uvsphere(bm, u_segments=16, v_segments=8, diameter=1.0)
    for f in bm.faces:
        f.smooth = True


def build_plane(bm):
    bmesh.ops.create_grid(bm, x_segments=4, y_segments=2, size=1.0)
    bmesh.ops.translate(bm, verts=bm.verts, vec=(1.2, 0, 0))  # the Mirror makes the other half


def build_ngon(bm):  # a quad, a triangle and a pentagon
    v = [bm.verts.new(p) for p in [(0, 0, 0), (1, 0, 0), (1, 1, 0), (0, 1, 0), (2, 0.5, 0), (-0.7, 0.2, 0),
                                   (-1, 1.2, 0), (-0.4, 1.8, 0)]]
    bm.faces.new([v[0], v[1], v[2], v[3]])
    bm.faces.new([v[1], v[4], v[2]])
    bm.faces.new([v[0], v[3], v[7], v[6], v[5]])


def image(root):
    path = os.path.join(root, "textures", "checker.png")
    img = bpy.data.images.load(path)
    img.filepath = "//../textures/checker.png"
    return img


# ---------------------------------------------------------------------------
# Shared objects (both scene files)
# ---------------------------------------------------------------------------

def scene_objects(sc):
    cubo = mesh_object(sc, "Cubo", build_cube, (0,))
    add_uvs(cubo.data)
    m = cubo.modifiers.new("Subdivision", "SUBSURF")
    m.levels = 1
    m.render_levels = 2
    cubo.rotation_euler = (0.3, 0.1, 0.5)
    cubo.scale = (1.0, 1.5, 0.75)
    esfera = mesh_object(sc, "Esfera", build_sphere, (0, 2), (3, 0, 0))  # on two layers
    add_uvs(esfera.data, False)
    plano = mesh_object(sc, "Plano", build_plane, (1,), (0, 3, 0))
    add_uvs(plano.data, False)
    mm = plano.modifiers.new("Mirror", "MIRROR")
    mm.use_x = True
    mm.use_clip = True
    ngon = mesh_object(sc, "Ngon", build_ngon, (1,), (-3, 0, 0))
    ngon.rotation_mode = "ZXY"
    ngon.rotation_euler = (0.2, 0.4, 0.6)
    bv = ngon.modifiers.new("Bevel", "BEVEL")
    bv.width = 0.05
    oculto = mesh_object(sc, "Oculto", build_cube, (10,), (0, -4, 0))  # a layer the scene does not show
    filho = mesh_object(sc, "Filho", build_cube, (0,), (0, 0, 2))
    filho.parent = cubo
    filho.matrix_parent_inverse = cubo.matrix_world.inverted()
    filho.scale = (0.3, 0.3, 0.3)
    # Groups: "Moveis" (Plano + Ngon) instanced by an empty; "Solto" (Esfera + Cubo) not instanced
    g = bpy.data.groups.new("Moveis")
    g.objects.link(plano)
    g.objects.link(ngon)
    g.dupli_offset = (0, 3, 0)
    s = bpy.data.groups.new("Solto")
    s.objects.link(esfera)
    s.objects.link(cubo)
    inst = bpy.data.objects.new("InstMoveis", None)
    inst.dupli_type = "GROUP"
    inst.dupli_group = g
    inst.location = (6, 6, 0)
    link(sc, inst, (0,))
    vazio = bpy.data.objects.new("Vazio", None)
    vazio.empty_draw_type = "CUBE"
    vazio.empty_draw_size = 0.7
    vazio.location = (-2, -2, 1)
    link(sc, vazio, (19,))  # layer 20, visible
    # Cameras
    cd = bpy.data.cameras.new("CameraPersp")
    cd.lens = 35
    cam = bpy.data.objects.new("Camera", cd)
    cam.location = (7, -7, 5)
    cam.rotation_euler = (1.1, 0, 0.8)
    link(sc, cam, (0,))
    od = bpy.data.cameras.new("CameraOrto")
    od.type = "ORTHO"
    od.ortho_scale = 9.0
    orto = bpy.data.objects.new("Orto", od)
    orto.location = (0, 0, 10)
    link(sc, orto, (2,))
    sc.camera = cam
    # Lamps of every kind
    lamps = []
    for name, kind, loc in [("Ponto", "POINT", (2, 2, 3)), ("Sol", "SUN", (0, 0, 8)), ("Foco", "SPOT", (-3, 3, 4)),
                            ("Hemi", "HEMI", (0, 5, 6)), ("Area", "AREA", (4, -3, 3)), ("AreaRet", "AREA", (-4, -3, 3))]:
        ld = bpy.data.lamps.new(name + "Lamp", kind)
        ob = bpy.data.objects.new(name, ld)
        ob.location = loc
        ob.rotation_euler = (0.4, 0.2, 0.0)
        link(sc, ob, (0,) if name != "AreaRet" else (3,))
        lamps.append(ob)
    l = bpy.data.lamps
    l["PontoLamp"].color = (1.0, 0.8, 0.6)
    l["PontoLamp"].energy = 2.0
    l["PontoLamp"].shadow_soft_size = 0.25
    l["SolLamp"].energy = 1.5
    l["FocoLamp"].spot_size = 0.9
    l["FocoLamp"].spot_blend = 0.3
    l["FocoLamp"].energy = 3.0
    l["HemiLamp"].energy = 0.5
    l["AreaLamp"].shape = "SQUARE"
    l["AreaLamp"].size = 1.5
    l["AreaRetLamp"].shape = "RECTANGLE"
    l["AreaRetLamp"].size = 2.0
    l["AreaRetLamp"].size_y = 0.5
    l["AreaRetLamp"].color = (0.5, 0.7, 1.0)
    # Scene: layers 1, 2, 3 and 20 shown (4 and 11 hidden), selection, active
    sc.layers = layers(0, 1, 2, 19)
    for ob in sc.objects:
        ob.select = ob.name in ("Cubo", "Esfera", "Ponto")
    sc.objects.active = cubo
    r = sc.render
    r.resolution_x = 1280
    r.resolution_y = 720
    r.resolution_percentage = 50
    r.fps = 30
    sc.frame_start = 1
    sc.frame_end = 90
    sc.frame_current = 7
    sc.timeline_markers.new("Inicio", 1)
    sc.timeline_markers.new("Meio", 45)
    sc.view_settings.view_transform = "Filmic"
    sc.view_settings.exposure = 0.5
    return lamps


def cycles_materials(sc, root):
    img = image(root)

    def mat(name, ob_name):
        m = bpy.data.materials.new(name)
        m.use_nodes = True
        bpy.data.objects[ob_name].data.materials.append(m)
        return m, m.node_tree

    m, nt = mat("Principled", "Cubo")
    nt.nodes.remove(nt.nodes["Diffuse BSDF"])
    p = nt.nodes.new("ShaderNodeBsdfPrincipled")
    p.location = (0, 300)
    p.inputs["Base Color"].default_value = (0.8, 0.3, 0.2, 1)
    p.inputs["Subsurface"].default_value = 0.2
    p.inputs["Subsurface Color"].default_value = (0.9, 0.2, 0.1, 1)
    p.inputs["Metallic"].default_value = 0.1
    p.inputs["Specular"].default_value = 0.6
    p.inputs["Roughness"].default_value = 0.35
    p.inputs["Clearcoat"].default_value = 0.4
    p.inputs["Sheen"].default_value = 0.3
    tex = nt.nodes.new("ShaderNodeTexImage")
    tex.image = img
    tex.location = (-400, 300)
    uv = nt.nodes.new("ShaderNodeUVMap")
    uv.uv_map = "UVMap"
    uv.location = (-700, 300)
    mix = nt.nodes.new("ShaderNodeMixRGB")
    mix.blend_type = "MULTIPLY"
    mix.inputs["Fac"].default_value = 0.7
    mix.inputs["Color2"].default_value = (0.9, 0.9, 0.5, 1)
    mix.location = (-200, 300)
    nt.links.new(uv.outputs["UV"], tex.inputs["Vector"])
    nt.links.new(tex.outputs["Color"], mix.inputs["Color1"])
    nt.links.new(mix.outputs["Color"], p.inputs["Base Color"])
    nt.links.new(p.outputs["BSDF"], nt.nodes["Material Output"].inputs["Surface"])

    m, nt = mat("Vidro", "Cubo")  # a second slot on the cube
    nt.nodes.remove(nt.nodes["Diffuse BSDF"])
    gl = nt.nodes.new("ShaderNodeBsdfGlass")
    gl.distribution = "SHARP"
    gl.inputs["IOR"].default_value = 1.33
    nt.links.new(gl.outputs["BSDF"], nt.nodes["Material Output"].inputs["Surface"])
    me = bpy.data.objects["Cubo"].data
    for i, poly in enumerate(me.polygons):
        poly.material_index = 1 if i % 3 == 0 else 0

    m, nt = mat("Brilho", "Esfera")
    d = nt.nodes["Diffuse BSDF"]
    d.inputs["Color"].default_value = (0.2, 0.5, 0.8, 1)
    d.inputs["Roughness"].default_value = 0.2
    g = nt.nodes.new("ShaderNodeBsdfGlossy")
    g.distribution = "SHARP"
    g.inputs["Color"].default_value = (1, 1, 1, 1)
    fr = nt.nodes.new("ShaderNodeFresnel")
    fr.inputs["IOR"].default_value = 1.6
    mx = nt.nodes.new("ShaderNodeMixShader")
    nt.links.new(fr.outputs["Fac"], mx.inputs["Fac"])
    nt.links.new(d.outputs["BSDF"], mx.inputs[1])
    nt.links.new(g.outputs["BSDF"], mx.inputs[2])
    nt.links.new(mx.outputs["Shader"], nt.nodes["Material Output"].inputs["Surface"])

    m, nt = mat("Emissao", "Plano")
    nt.nodes.remove(nt.nodes["Diffuse BSDF"])
    e = nt.nodes.new("ShaderNodeEmission")
    e.inputs["Color"].default_value = (1.0, 0.6, 0.2, 1)
    e.inputs["Strength"].default_value = 4.0
    nt.links.new(e.outputs["Emission"], nt.nodes["Material Output"].inputs["Surface"])

    m = bpy.data.materials.new("SemNodes")  # Cycles without nodes: the diffuse color
    m.diffuse_color = (0.3, 0.7, 0.3)
    bpy.data.objects["Ngon"].data.materials.append(m)

    m, nt = mat("Ruido", "Oculto")
    d = nt.nodes["Diffuse BSDF"]
    n = nt.nodes.new("ShaderNodeTexNoise")
    n.inputs["Scale"].default_value = 7.0
    n.inputs["Detail"].default_value = 3.0
    ramp = nt.nodes.new("ShaderNodeValToRGB")
    ramp.color_ramp.elements[0].color = (0.1, 0.0, 0.2, 1)
    ramp.color_ramp.elements[1].color = (1.0, 0.9, 0.3, 1)
    ramp.color_ramp.elements[1].position = 0.7
    nt.links.new(n.outputs["Fac"], ramp.inputs["Fac"])
    nt.links.new(ramp.outputs["Color"], d.inputs["Color"])

    # Lamps: with nodes (the Emission node holds strength and color) except "Sol" and "AreaRet"
    for ob in [o for o in sc.objects if o.type == "LAMP"]:
        la = ob.data
        if ob.name in ("Sol", "AreaRet"):
            la.use_nodes = False
            continue
        la.use_nodes = True
        em = la.node_tree.nodes["Emission"]
        strength = {"Ponto": 250.0, "Foco": 800.0, "Hemi": 2.0, "Area": 60.0}[ob.name]
        em.inputs["Strength"].default_value = strength
        if ob.name == "Ponto":
            em.inputs["Color"].default_value = (1.0, 0.9, 0.7, 1.0)
    # World
    w = bpy.data.worlds.new("Mundo")
    sc.world = w
    w.use_nodes = True
    bg = w.node_tree.nodes["Background"]
    bg.inputs["Color"].default_value = (0.05, 0.1, 0.2, 1.0)
    bg.inputs["Strength"].default_value = 1.5
    w.horizon_color = (0.05, 0.1, 0.2)
    sc.cycles.samples = 64
    sc.cycles.max_bounces = 8
    sc.cycles.diffuse_bounces = 3


def bi_materials(sc, root):
    img = image(root)

    def mat(name, ob_name):
        m = bpy.data.materials.new(name)
        bpy.data.objects[ob_name].data.materials.append(m)
        return m

    m = mat("BI_Vermelho", "Cubo")
    m.diffuse_color = (0.8, 0.1, 0.1)
    m.diffuse_intensity = 0.9
    m.specular_color = (1.0, 0.9, 0.8)
    m.specular_intensity = 0.3
    m.specular_hardness = 20
    m = mat("BI_Vidro", "Cubo")
    m.diffuse_color = (0.7, 0.9, 1.0)
    m.use_transparency = True
    m.transparency_method = "RAYTRACE"
    m.alpha = 0.25
    m.raytrace_transparency.ior = 1.45
    m.specular_hardness = 200
    m.specular_intensity = 1.0
    me = bpy.data.objects["Cubo"].data
    for i, poly in enumerate(me.polygons):
        poly.material_index = 1 if i % 3 == 0 else 0
    m = mat("BI_Textura", "Esfera")
    m.diffuse_color = (1.0, 1.0, 1.0)
    m.diffuse_intensity = 0.8
    m.specular_intensity = 0.5
    m.specular_hardness = 50
    t = bpy.data.textures.new("Xadrez", "IMAGE")
    t.image = img
    ts = m.texture_slots.add()
    ts.texture = t
    ts.texture_coords = "UV"
    ts.uv_layer = "UVMap"
    ts.use_map_color_diffuse = True
    ts.diffuse_color_factor = 1.0
    t2 = bpy.data.textures.new("Nuvens", "CLOUDS")  # a procedural BI texture: no equivalent
    ts2 = m.texture_slots.add()
    ts2.texture = t2
    ts2.use_map_color_diffuse = False
    ts2.use_map_normal = True
    m = mat("BI_Emite", "Plano")
    m.diffuse_color = (1.0, 0.5, 0.1)
    m.emit = 2.0
    m = mat("BI_Metal", "Ngon")
    m.diffuse_color = (0.9, 0.8, 0.5)
    m.raytrace_mirror.use = True
    m.raytrace_mirror.reflect_factor = 0.8
    m.raytrace_mirror.gloss_factor = 0.7
    m.mirror_color = (0.9, 0.8, 0.5)
    m.specular_hardness = 100
    m = mat("BI_Nodes", "Oculto")  # a node material of Blender Internal
    m.diffuse_color = (0.2, 0.6, 0.9)
    m.use_nodes = True
    nt = m.node_tree
    if not any(n.type == "MATERIAL" for n in nt.nodes):
        mn = nt.nodes.new("ShaderNodeMaterial")
        mn.material = m
        out = nt.nodes.new("ShaderNodeOutput")
        nt.links.new(mn.outputs["Color"], out.inputs["Color"])
    # Lamps (Blender Internal)
    for ob in [o for o in sc.objects if o.type == "LAMP"]:
        ob.data.distance = 15.0
    w = bpy.data.worlds.new("MundoBI")
    sc.world = w
    w.horizon_color = (0.2, 0.25, 0.3)
    w.zenith_color = (0.05, 0.1, 0.4)


# ---------------------------------------------------------------------------
# rig.blend
# ---------------------------------------------------------------------------



def rig_file(sc):
    arm = bpy.data.armatures.new("RigData")
    rig = bpy.data.objects.new("Rig", arm)
    link(sc, rig, (0,))
    sc.objects.active = rig
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm.edit_bones
    raiz = eb.new("Raiz")
    raiz.head = (0, 0, 0)
    raiz.tail = (0, 0, 1)
    col = eb.new("Coluna")
    col.head = (0, 0, 1)
    col.tail = (0, 0.1, 2)
    col.parent = raiz
    col.use_connect = True
    col.roll = 0.3
    cab = eb.new("Cabeca")
    cab.head = (0, 0.1, 2)
    cab.tail = (0, 0.1, 2.6)
    cab.parent = col
    cab.use_connect = True
    cab.bbone_segments = 4
    cab.bbone_in = 1.5
    cab.bbone_out = 0.5
    br = eb.new("Braco")
    br.head = (0.2, 0, 1.8)
    br.tail = (1.0, 0, 1.6)
    br.parent = col
    an = eb.new("Antebraco")
    an.head = (1.0, 0, 1.6)
    an.tail = (1.8, 0.1, 1.7)
    an.parent = br
    an.use_connect = True
    alvo = eb.new("AlvoIK")
    alvo.head = (1.8, -0.4, 1.0)
    alvo.tail = (1.8, -0.4, 1.4)
    alvo.parent = raiz
    alvo.use_deform = False
    olho = eb.new("Olho")
    olho.head = (0, -0.3, 2.3)
    olho.tail = (0.2, -0.45, 2.4)  # not opposite to Raiz: half a Copy Rotation of 180 degrees is ambiguous
    olho.parent = cab
    bpy.ops.object.mode_set(mode="POSE")
    pb = rig.pose.bones
    ik = pb["Antebraco"].constraints.new("IK")
    ik.target = rig
    ik.subtarget = "AlvoIK"
    ik.chain_count = 2
    cr = pb["Olho"].constraints.new("COPY_ROTATION")
    cr.target = rig
    cr.subtarget = "Raiz"
    cr.influence = 0.5
    pb["Cabeca"].rotation_mode = "XYZ"
    # The action
    rig.animation_data_create()
    act = bpy.data.actions.new("Andar")
    rig.animation_data.action = act
    for f, ang in [(1, 0.0), (12, 0.4), (24, -0.3), (36, 0.0)]:
        pb["Coluna"].rotation_quaternion = (math.cos(ang / 2), math.sin(ang / 2), 0, 0)
        pb["Coluna"].keyframe_insert("rotation_quaternion", frame=f, group="Coluna")
    for f, ang in [(1, 0.0), (18, 0.6), (36, 0.0)]:
        pb["Cabeca"].rotation_euler = (0, 0, ang)
        pb["Cabeca"].keyframe_insert("rotation_euler", frame=f, group="Cabeca")
    for f, x in [(1, 0.0), (10, 0.5), (20, -0.4), (30, 0.0)]:
        pb["AlvoIK"].location = (x, 0, x * 0.5)
        pb["AlvoIK"].keyframe_insert("location", frame=f, group="AlvoIK")
    for fc in act.fcurves:
        if fc.data_path.endswith("rotation_euler"):
            for kp in fc.keyframe_points:
                kp.interpolation = "LINEAR"
        if fc.data_path.endswith("location") and fc.array_index == 2:
            for kp in fc.keyframe_points:
                kp.interpolation = "CONSTANT"
        if 'Coluna' in fc.data_path:
            fc.modifiers.new("CYCLES")
    bpy.ops.object.mode_set(mode="OBJECT")
    for b in pb:
        b.rotation_quaternion = (1, 0, 0, 0)
        b.rotation_euler = (0, 0, 0)
        b.location = (0, 0, 0)
    # A skinned mesh: a column of boxes along the bones, weights by height
    me = bpy.data.meshes.new("CorpoMesh")
    bm = bmesh.new()
    rings = []
    for k in range(9):
        z = k * 0.3
        ring = [bm.verts.new((x * 0.25, y * 0.25, z)) for x, y in [(-1, -1), (1, -1), (1, 1), (-1, 1)]]
        rings.append(ring)
    for k in range(8):
        a, b = rings[k], rings[k + 1]
        for i in range(4):
            bm.faces.new([a[i], a[(i + 1) % 4], b[(i + 1) % 4], b[i]])
    bm.to_mesh(me)
    bm.free()
    corpo = bpy.data.objects.new("Corpo", me)
    link(sc, corpo, (0,))
    gr = corpo.vertex_groups.new("Raiz")
    gc = corpo.vertex_groups.new("Coluna")
    gk = corpo.vertex_groups.new("Cabeca")
    for v in me.vertices:
        z = v.co.z
        wr = max(0.0, 1.0 - z)
        wk = max(0.0, min(1.0, (z - 1.8) / 0.6))
        wc = max(0.0, 1.0 - wr - wk)
        if wr > 0:
            gr.add([v.index], wr, "REPLACE")
        if wc > 0:
            gc.add([v.index], wc, "REPLACE")
        if wk > 0:
            gk.add([v.index], wk, "REPLACE")
    corpo.parent = rig
    corpo.parent_type = "OBJECT"
    am = corpo.modifiers.new("Armature", "ARMATURE")
    am.object = rig
    chapeu = bpy.data.objects.new("Chapeu", bpy.data.meshes.new("ChapeuMesh"))
    bm = bmesh.new()
    bmesh.ops.create_cone(bm, cap_ends=True, segments=8, diameter1=0.3, diameter2=0.0, depth=0.4)
    bm.to_mesh(chapeu.data)
    bm.free()
    link(sc, chapeu, (0,))
    chapeu.parent = rig
    chapeu.parent_type = "BONE"
    chapeu.parent_bone = "Cabeca"
    chapeu.location = (0, 0.1, 0)
    # An animated object and a driver from a bone
    caixa = mesh_object(sc, "Caixa", build_cube, (1,), (4, 0, 0))
    caixa.animation_data_create()
    ca = bpy.data.actions.new("CaixaAcao")
    caixa.animation_data.action = ca
    for f, z in [(1, 0.0), (15, 2.0), (30, 0.5)]:
        caixa.location = (4, 0, z)
        caixa.keyframe_insert("location", frame=f)
    for f, rz in [(1, 0.0), (30, 3.0)]:
        caixa.rotation_euler = (0, 0, rz)
        caixa.keyframe_insert("rotation_euler", frame=f)
    caixa.location = (4, 0, 0)
    fc = caixa.driver_add("scale", 2)
    drv = fc.driver
    drv.type = "SCRIPTED"
    drv.expression = "1 + var"
    var = drv.variables.new()
    var.name = "var"
    var.type = "TRANSFORMS"
    var.targets[0].id = rig
    var.targets[0].bone_target = "AlvoIK"
    var.targets[0].transform_type = "LOC_X"
    var.targets[0].transform_space = "LOCAL_SPACE"
    track = caixa.constraints.new("TRACK_TO")
    track.target = rig
    track.subtarget = "Cabeca"
    track.track_axis = "TRACK_NEGATIVE_Z"
    track.up_axis = "UP_Y"
    track.influence = 0.3
    sc.layers = layers(0, 1)
    sc.frame_start = 1
    sc.frame_end = 36
    sc.frame_current = 1
    sc.render.fps = 24
    for ob in sc.objects:
        ob.select = False
    rig.select = True
    sc.objects.active = rig
    sc.render.engine = "CYCLES"


# ---------------------------------------------------------------------------
# The 2.79 view of each file
# ---------------------------------------------------------------------------

def dump279(path):
    sc = bpy.context.scene
    data = {"blender": bpy.app.version_string, "engine": sc.render.engine, "scene": sc.name,
            "layers": [i for i in range(20) if sc.layers[i]], "objects": [], "groups": [], "materials": [],
            "lamps": [], "sample_frames": SAMPLE_FRAMES}
    for ob in sc.objects:
        o = {"name": ob.name, "type": ob.type, "layers": [i for i in range(20) if ob.layers[i]],
             "select": ob.select, "matrix": mat_rows(ob.matrix_world)}
        if ob.dupli_type == "GROUP" and ob.dupli_group:
            o["dupli_group"] = ob.dupli_group.name
        data["objects"].append(o)
    for g in bpy.data.groups:
        data["groups"].append({"name": g.name, "objects": sorted(o.name for o in g.objects),
                               "dupli_offset": vec(g.dupli_offset)})
    for m in bpy.data.materials:
        md = {"name": m.name, "use_nodes": m.use_nodes, "diffuse_color": vec(m.diffuse_color),
              "diffuse_intensity": r6(m.diffuse_intensity), "specular_color": vec(m.specular_color),
              "specular_intensity": r6(m.specular_intensity), "specular_hardness": m.specular_hardness,
              "use_transparency": m.use_transparency, "alpha": r6(m.alpha), "emit": r6(m.emit),
              "ior": r6(m.raytrace_transparency.ior), "mirror": m.raytrace_mirror.use,
              "reflect_factor": r6(m.raytrace_mirror.reflect_factor),
              "gloss_factor": r6(m.raytrace_mirror.gloss_factor), "textures": []}
        for ts in m.texture_slots:
            if ts and ts.texture:
                md["textures"].append({"name": ts.texture.name, "type": ts.texture.type,
                                       "image": ts.texture.image.filepath if ts.texture.type == "IMAGE" and ts.texture.image else "",
                                       "coords": ts.texture_coords, "uv_layer": ts.uv_layer,
                                       "color_diffuse": ts.use_map_color_diffuse,
                                       "diffuse_color_factor": r6(ts.diffuse_color_factor),
                                       "normal": ts.use_map_normal})
        data["materials"].append(md)
    for ob in sc.objects:
        if ob.type != "LAMP":
            continue
        la = ob.data
        ld = {"name": ob.name, "type": la.type, "energy": r6(la.energy), "color": vec(la.color),
              "distance": r6(la.distance), "use_nodes": la.use_nodes}
        if la.use_nodes and la.node_tree:
            for n in la.node_tree.nodes:
                if n.type == "EMISSION":
                    ld["strength"] = r6(n.inputs["Strength"].default_value)
                    ld["emission_color"] = vec(n.inputs["Color"].default_value[:3])
        data["lamps"].append(ld)
    frame0 = sc.frame_current
    samples = {}
    bones = {}
    verts = {}
    for f in SAMPLE_FRAMES:
        sc.frame_set(f)
        for ob in sc.objects:
            samples.setdefault(ob.name, []).append(mat_rows(ob.matrix_world))
            if ob.type == "ARMATURE":
                for pb in ob.pose.bones:
                    bones.setdefault(ob.name, {}).setdefault(pb.name, []).append(mat_rows(pb.matrix))
            if ob.type == "MESH" and any(m.type == "ARMATURE" for m in ob.modifiers):
                me = ob.to_mesh(sc, True, "RENDER")
                verts.setdefault(ob.name, []).append([vec(v.co) for v in me.vertices])
                bpy.data.meshes.remove(me)
    sc.frame_set(frame0)
    for o in data["objects"]:
        o["samples"] = samples[o["name"]]
        if o["name"] in bones:
            o["bone_samples"] = bones[o["name"]]
        if o["name"] in verts:
            o["vert_samples"] = verts[o["name"]]
    with open(path, "w", encoding="utf-8") as fp:
        json.dump(data, fp, separators=(",", ":"))


def save(out, name):
    # Objects on hidden layers are not evaluated by 2.79: show every layer once so their matrices are up to date
    sc = bpy.context.scene
    shown = list(sc.layers)
    sc.layers = [True] * 20
    sc.update()
    sc.layers = shown
    sc.update()
    path = os.path.join(out, name + ".blend")
    bpy.context.user_preferences.filepaths.save_version = 0
    bpy.ops.wm.save_as_mainfile(filepath=path, compress=False, copy=True, relative_remap=False)
    dump279(os.path.join(out, name + ".279.json"))
    print("gerado:", path, os.path.getsize(path), "bytes")


def main():
    root = out_root()
    out = os.path.join(root, "v279")
    os.makedirs(out, exist_ok=True)
    # The image path is relative to the saved file: save once in the folder first
    sc = reset()
    sc.render.engine = "CYCLES"
    scene_objects(sc)
    cycles_materials(sc, root)
    save(out, "cycles")
    sc = reset()
    sc.render.engine = "BLENDER_RENDER"
    scene_objects(sc)
    bi_materials(sc, root)
    save(out, "bi")
    sc = reset()
    rig_file(sc)
    save(out, "rig")


main()
