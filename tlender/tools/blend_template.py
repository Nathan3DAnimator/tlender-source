# Writes the .blend template the Tlender exporter (src/blend_export.c) uses for one Blender version: a small file
# with one instance of every datablock and struct the exporter writes, in that version's own layout and with its
# defaults. The exporter copies the SDNA catalog (DNA1) and these instances, so the files it writes open in that
# Blender without versioning.
#
#   blender -b --factory-startup --python tools/blend_template.py -- <out.blend> [--enums <out.json>]
#
# Names are fixed (the exporter finds the prototypes by them): objects Tpl*, data Tpl*Data, material TplMat with one
# node of every type Tlender has, etc. --enums dumps the DNA values of the RNA enums the exporter maps (reference only).
import json
import os
import sys

import bpy
import bmesh

V = bpy.app.version


def args():
    argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    out = os.path.abspath(argv[0])
    enums = None
    if "--enums" in argv:
        enums = os.path.abspath(argv[argv.index("--enums") + 1])
    return out, enums


def fcurves_of(idb):
    ad = idb.animation_data
    act = ad.action
    slot = getattr(ad, "action_slot", None)
    if slot is not None and hasattr(act, "layers") and len(act.layers):
        for layer in act.layers:
            for strip in layer.strips:
                cb = strip.channelbag(slot)
                if cb:
                    return cb.fcurves
    return act.fcurves


def link(ob, coll):
    coll.objects.link(ob)
    return ob


NODE_TYPES = [
    "ShaderNodeTexCoord", "ShaderNodeNewGeometry", "ShaderNodeObjectInfo", "ShaderNodeLightPath", "ShaderNodeFresnel",
    "ShaderNodeLayerWeight", "ShaderNodeRGB", "ShaderNodeValue", "ShaderNodeBsdfPrincipled", "ShaderNodeBsdfDiffuse",
    "ShaderNodeBsdfAnisotropic", "ShaderNodeBsdfGlass", "ShaderNodeBsdfTranslucent", "ShaderNodeBsdfTransparent", "ShaderNodeSubsurfaceScattering",
    "ShaderNodeBsdfSheen", "ShaderNodeEmission", "ShaderNodeMixShader", "ShaderNodeAddShader",
    "ShaderNodeVolumePrincipled", "ShaderNodeVolumeAbsorption", "ShaderNodeVolumeScatter", "ShaderNodeTexImage",
    "ShaderNodeTexNoise", "ShaderNodeTexVoronoi", "ShaderNodeTexChecker", "ShaderNodeTexGradient", "ShaderNodeTexWave",
    "ShaderNodeTexWhiteNoise", "ShaderNodeMix", "ShaderNodeInvert", "ShaderNodeHueSaturation",
    "ShaderNodeBrightContrast", "ShaderNodeGamma", "ShaderNodeMapping", "ShaderNodeBump", "ShaderNodeValToRGB",
    "ShaderNodeMath", "ShaderNodeVectorMath", "ShaderNodeMapRange", "ShaderNodeClamp", "ShaderNodeSeparateXYZ",
    "ShaderNodeCombineXYZ", "ShaderNodeSeparateColor", "ShaderNodeCombineColor", "ShaderNodeRGBToBW",
    "ShaderNodeBlackbody", "ShaderNodeOutputMaterial", "ShaderNodeBackground", "ShaderNodeOutputWorld",
    "ShaderNodeNormalMap", "ShaderNodeDisplacement", "ShaderNodeVectorDisplacement", "ShaderNodeNormal",
    "ShaderNodeVectorRotate", "ShaderNodeRGBCurve", "ShaderNodeVectorCurve", "ShaderNodeFloatCurve", "ShaderNodeUVMap",
    "ShaderNodeAttribute", "ShaderNodeVertexColor", "ShaderNodeAmbientOcclusion", "ShaderNodeBevel", "ShaderNodeWireframe",
    "ShaderNodeBsdfHairPrincipled", "ShaderNodeBsdfHair", "ShaderNodeHairInfo", "ShaderNodeParticleInfo",
    "ShaderNodeTexBrick", "ShaderNodeTexMagic", "ShaderNodeTexEnvironment",
    "ShaderNodeBsdfToon", "ShaderNodeBsdfMetallic", "ShaderNodeBsdfRefraction",  # 2026-11-14 (Metallic: 4.2+)
]

CONSTRAINTS = ["IK", "COPY_LOCATION", "COPY_ROTATION", "COPY_SCALE", "COPY_TRANSFORMS", "DAMPED_TRACK",
               "LIMIT_LOCATION", "LIMIT_ROTATION", "LIMIT_SCALE", "STRETCH_TO", "CHILD_OF", "ARMATURE", "TRANSFORM",
               "TRACK_TO", "LOCKED_TRACK", "LIMIT_DISTANCE", "MAINTAIN_VOLUME", "ACTION", "SPLINE_IK"]


GEO_NODE_TYPES = [
    "GeometryNodeViewer", "GeometryNodeTransform", "GeometryNodeJoinGeometry", "GeometryNodeInputPosition",
    "GeometryNodeInputIndex", "GeometryNodeInputNormal", "GeometryNodeInputNamedAttribute", "GeometryNodeSetPosition",
    "GeometryNodeStoreNamedAttribute", "GeometryNodeInstanceOnPoints", "GeometryNodeDistributePointsOnFaces",
    "GeometryNodeMeshGrid", "GeometryNodeMeshCube", "GeometryNodeMeshUVSphere", "GeometryNodeMeshIcoSphere",
    "GeometryNodeMeshCylinder", "GeometryNodeMeshCone", "GeometryNodeMeshLine", "GeometryNodeMeshCircle",
    "GeometryNodeCurvePrimitiveLine", "GeometryNodeCurvePrimitiveCircle", "GeometryNodeCurveToMesh",
    "GeometryNodeExtrudeMesh", "GeometryNodeSubdivideMesh", "GeometryNodeSubdivisionSurface", "GeometryNodeMeshBoolean",
    "GeometryNodeRealizeInstances", "ShaderNodeValue", "ShaderNodeMath", "ShaderNodeVectorMath", "ShaderNodeTexNoise",
    "ShaderNodeCombineXYZ", "ShaderNodeSeparateXYZ",
]


def build_geonodes(coll):
    def group(name):
        ng = bpy.data.node_groups.new(name, "GeometryNodeTree")
        ng.interface.new_socket("Geometry", in_out='INPUT', socket_type='NodeSocketGeometry')
        ng.interface.new_socket("Geometry", in_out='OUTPUT', socket_type='NodeSocketGeometry')
        gi = ng.nodes.new("NodeGroupInput")
        go = ng.nodes.new("NodeGroupOutput")
        ng.links.new(gi.outputs[0], go.inputs[0])
        return ng
    try:
        ng = group("TplGeo")
    except Exception:  # a version without node group interfaces: no geometry nodes in the template
        return
    for k, idname in enumerate(GEO_NODE_TYPES):
        try:
            n = ng.nodes.new(idname)
        except RuntimeError:
            continue
        n.location = ((k % 8) * 220.0, -(k // 8) * 300.0 - 400.0)
    for name, ty in (("TplSwitchFloat", 'FLOAT'), ("TplSwitchVector", 'VECTOR'), ("TplSwitchGeometry", 'GEOMETRY')):
        n = ng.nodes.new("GeometryNodeSwitch")
        n.name = name
        n.input_type = ty
    for name, ty in (("TplCaptureFloat", 'FLOAT'), ("TplCaptureVector", 'FLOAT_VECTOR')):
        n = ng.nodes.new("GeometryNodeCaptureAttribute")
        n.name = name
        if hasattr(n, "capture_items"):
            n.capture_items.new('FLOAT' if ty == 'FLOAT' else 'VECTOR', "Value")
        else:
            n.data_type = ty
    for a, b in (("GeometryNodeRepeatInput", "GeometryNodeRepeatOutput"), ("GeometryNodeSimulationInput", "GeometryNodeSimulationOutput")):
        try:
            zi = ng.nodes.new(a)
            zo = ng.nodes.new(b)
            zi.pair_with_output(zo)
        except Exception:
            pass
    ng.use_fake_user = True
    mod_group = group("TplGeoMod")
    me = bpy.data.meshes.new("TplGeoObData")
    ob = link(bpy.data.objects.new("TplGeoOb", me), coll)
    ob.modifiers.new("GeometryNodes", "NODES").node_group = mod_group


def build():
    bpy.ops.wm.read_homefile(use_empty=True)
    scene = bpy.context.scene
    master = scene.collection
    coll = bpy.data.collections.new("TplColl")
    master.children.link(coll)
    wgts = bpy.data.collections.new("TplWidgets")
    master.children.link(wgts)

    # Image, materials, world
    img = bpy.data.images.new("TplImage", 4, 4)
    img.source = "FILE"
    img.filepath = "//textures/tpl.png"
    img.colorspace_settings.name = "Non-Color"

    mat = bpy.data.materials.new("TplMat")
    mat.use_nodes = True
    nt = mat.node_tree
    for n in list(nt.nodes):
        nt.nodes.remove(n)
    nodes = {}
    for k, idname in enumerate(NODE_TYPES):
        if idname in ("ShaderNodeBackground", "ShaderNodeOutputWorld"):
            continue
        try:
            n = nt.nodes.new(idname)
        except RuntimeError:  # a node this version does not have
            continue
        n.name = "Tpl" + idname[len("ShaderNode"):]
        n.location = ((k % 8) * 220.0, -(k // 8) * 300.0)
        nodes[idname] = n
    nodes["ShaderNodeTexImage"].image = img
    nodes["ShaderNodeTexImage"].label = "TplLabel"
    nodes["ShaderNodeTexEnvironment"].image = img
    ramp = nodes["ShaderNodeValToRGB"].color_ramp
    ramp.elements.new(0.5)
    nt.links.new(nodes["ShaderNodeBsdfPrincipled"].outputs["BSDF"], nodes["ShaderNodeOutputMaterial"].inputs["Surface"])
    nt.links.new(nodes["ShaderNodeTexImage"].outputs["Color"], nodes["ShaderNodeBsdfPrincipled"].inputs["Base Color"])
    mat2 = bpy.data.materials.new("TplMat2")
    mat2.use_nodes = True

    world = bpy.data.worlds.new("TplWorld")
    world.use_nodes = True
    scene.world = world

    # Mesh: a cube with UVs, seams, a sharp edge, smooth and flat faces, two material slots, vertex groups
    me = bpy.data.meshes.new("TplMeshData")
    bm = bmesh.new()
    bm.loops.layers.uv.new("UVMap")
    bmesh.ops.create_cube(bm, size=2.0, calc_uvs=True)
    bm.to_mesh(me)
    bm.free()
    me.edges[0].use_seam = True
    me.edges[1].use_edge_sharp = True
    for k, p in enumerate(me.polygons):
        p.use_smooth = k % 2 == 0
        p.material_index = k % 2
    me.materials.append(mat)
    me.materials.append(mat2)
    try:
        me.uv_layers[0].pin[0].value = True
    except Exception:
        pass
    ob = link(bpy.data.objects.new("TplMesh", me), coll)
    vg = ob.vertex_groups.new(name="Root")
    vg.add([0, 1, 2, 3], 1.0, "REPLACE")
    vg2 = ob.vertex_groups.new(name="Bone")
    vg2.add([4, 5, 6, 7], 0.5, "REPLACE")

    # Widget mesh (edges only) for custom bone shapes
    wme = bpy.data.meshes.new("TplWidgetData")
    wme.from_pydata([(1, 0, 0), (0, 1, 0), (-1, 0, 0), (0, -1, 0)], [(0, 1), (1, 2), (2, 3), (3, 0)], [])
    wob = link(bpy.data.objects.new("TplWidget", wme), wgts)

    # Camera, lights, empty, curve
    link(bpy.data.objects.new("TplCam", bpy.data.cameras.new("TplCamData")), coll)
    scene.camera = bpy.data.objects["TplCam"]
    for name, kind in (("TplPoint", "POINT"), ("TplSun", "SUN"), ("TplSpot", "SPOT"), ("TplArea", "AREA")):
        link(bpy.data.objects.new(name, bpy.data.lights.new(name + "Data", kind)), coll)
    emp = link(bpy.data.objects.new("TplEmpty", None), coll)
    cu = bpy.data.curves.new("TplCurveData", "CURVE")
    cu.dimensions = "3D"
    sp = cu.splines.new("BEZIER")
    sp.bezier_points.add(1)
    link(bpy.data.objects.new("TplCurve", cu), coll)

    # Armature
    arm = bpy.data.armatures.new("TplArmData")
    aob = link(bpy.data.objects.new("TplArm", arm), coll)
    bpy.context.view_layer.objects.active = aob
    bpy.ops.object.mode_set(mode="EDIT")
    eb = arm.edit_bones
    root = eb.new("Root")
    root.head, root.tail = (0, 0, 0), (0, 0, 1)
    bone = eb.new("Bone")
    bone.head, bone.tail, bone.roll = (0, 0, 1), (0, 0.2, 2), 0.3
    bone.parent = root
    bone.use_connect = True
    bb = eb.new("BBone")
    bb.head, bb.tail = (0, 0.2, 2), (0, 0.5, 3)
    bb.parent = bone
    bb.use_connect = True
    bb.bbone_segments = 4
    bb.bbone_curveinx = 0.1
    bb.bbone_handle_type_start = "ABSOLUTE"
    bb.bbone_custom_handle_start = root
    bb.bbone_handle_type_end = "TANGENT"
    bb.bbone_custom_handle_end = bone
    bb.bbone_handle_use_scale_start = (True, False, True)
    bb.bbone_handle_use_ease_end = True
    bb.use_endroll_as_inroll = True
    try:
        bb.bbone_mapping_mode = "CURVED"
    except Exception:
        pass
    ctrl = eb.new("Ctrl")
    ctrl.head, ctrl.tail = (1, 0, 0), (1, 0, 0.5)
    ctrl.use_deform = False
    con = eb.new("Con")
    con.head, con.tail = (2, 0, 0), (2, 0, 1)
    hidden = eb.new("Hidden")
    hidden.head, hidden.tail = (3, 0, 0), (3, 0, 1)
    bpy.ops.object.mode_set(mode="OBJECT")
    arm.display_type = "BBONE"
    arm.show_names = True
    bc1 = arm.collections.new("TplBC1")
    bc2 = arm.collections.new("TplBC2")
    bc1.assign(arm.bones["Root"])
    bc1.assign(arm.bones["Bone"])
    bc2.assign(arm.bones["Ctrl"])
    bc2.is_visible = False
    arm.bones["Bone"].color.palette = "THEME03"
    arm.bones["Hidden"].hide = True
    pose = aob.pose
    pose.bones["Bone"].color.palette = "THEME03"
    pose.bones["Ctrl"].custom_shape = wob
    pose.bones["Ctrl"].custom_shape_scale_xyz = (2, 2, 2)
    pose.bones["Ctrl"].lock_location = (True, False, True)
    pose.bones["BBone"].bbone_curveinx = 0.2
    pose.bones["Bone"].location = (0.1, 0.2, 0.3)
    pose.bones["Bone"].rotation_quaternion = (0.9, 0.1, 0.2, 0.3)
    pose.bones["Bone"].scale = (1, 2, 1)
    cpb = pose.bones["Con"]
    for t in CONSTRAINTS:
        c = cpb.constraints.new(t)
        c.name = "Tpl" + t
        if t == "ARMATURE":
            tg = c.targets.new()
            tg.target = aob
            tg.subtarget = "Root"
        elif t == "SPLINE_IK":
            c.target = bpy.data.objects["TplCurve"]
        elif t == "ACTION":
            pass
        elif hasattr(c, "target"):
            c.target = aob
            if hasattr(c, "subtarget"):
                c.subtarget = "Root"
    emp.constraints.new("COPY_LOCATION").target = aob
    # The Spline IK curve follows control bones through Hook modifiers (the exporter writes one per curve point)
    cob = bpy.data.objects["TplCurve"]
    cob.parent = aob
    hook = cob.modifiers.new("Hook-Root", "HOOK")
    hook.object = aob
    hook.subtarget = "Root"
    hook.vertex_indices_set([0, 1, 2])

    # Parents: mesh to the armature object, empty to a bone
    ob.parent = aob
    emp.parent = aob
    emp.parent_type = "BONE"
    emp.parent_bone = "Bone"
    mod = ob.modifiers.new("Armature", "ARMATURE")
    mod.object = aob

    # Custom properties
    aob["tpl_float"] = 0.5
    ui = aob.id_properties_ui("tpl_float")
    ui.update(min=-2.0, max=2.0, soft_min=0.0, soft_max=1.0, description="TplDesc")
    pb = pose.bones["Bone"]
    pb["tpl_int"] = 2
    pb.id_properties_ui("tpl_int").update(min=0, max=10, soft_min=0, soft_max=5, description="TplInt")
    pb["tpl_bool"] = True
    try:
        pb.id_properties_ui("tpl_bool").update(description="TplBool")
    except Exception:
        pass

    # Animation: object action with every interpolation, key types, modifiers
    ob.location = (0, 0, 0)
    for f in (1, 10, 20, 30, 40, 50, 60):
        ob.location = (f * 0.1, 0, 0)
        ob.keyframe_insert("location", frame=f)
    ob.keyframe_insert("rotation_euler", frame=1)
    ob.keyframe_insert("scale", frame=1)
    fcs = fcurves_of(ob)
    fx = [fc for fc in fcs if fc.data_path == "location" and fc.array_index == 0][0]
    interps = ["BEZIER", "LINEAR", "CONSTANT", "SINE", "BACK", "ELASTIC", "BOUNCE"]
    for kp, ip in zip(fx.keyframe_points, interps):
        kp.interpolation = ip
    fx.keyframe_points[3].easing = "EASE_IN_OUT"
    fx.keyframe_points[1].type = "BREAKDOWN"
    fx.keyframe_points[2].handle_left_type = "FREE"
    fx.keyframe_points[2].handle_right_type = "VECTOR"
    fx.extrapolation = "LINEAR"
    nm = fx.modifiers.new("NOISE")
    nm.strength = 0.5
    fy = [fc for fc in fcs if fc.data_path == "location" and fc.array_index == 1][0]
    fy.modifiers.new("CYCLES")
    ob.animation_data.action.name = "TplAction"

    pb.keyframe_insert("rotation_quaternion", frame=1)
    pb.keyframe_insert("location", frame=1)
    pb.keyframe_insert('["tpl_int"]', frame=1)
    pose.bones["BBone"].keyframe_insert("bbone_curveinx", frame=1)
    aob.keyframe_insert('["tpl_float"]', frame=1)
    aob.keyframe_insert('pose.bones["Con"].constraints["TplIK"].influence', frame=1)
    aob.animation_data.action.name = "TplArmAction"
    act2 = bpy.data.actions.new("TplClip")  # an action without users (fake user), for the Action constraint
    act2.use_fake_user = True
    cpb.constraints["TplACTION"].action = act2

    # Drivers
    d = pose.bones["Ctrl"].driver_add("location", 0)
    drv = d.driver
    drv.type = "SCRIPTED"
    drv.expression = "var * 2 + var_001"
    v = drv.variables.new()
    v.name = "var"
    v.type = "SINGLE_PROP"
    v.targets[0].id = aob
    v.targets[0].data_path = '["tpl_float"]'
    v = drv.variables.new()
    v.name = "var_001"
    v.type = "TRANSFORMS"
    v.targets[0].id = aob
    v.targets[0].bone_target = "Root"
    v.targets[0].transform_type = "ROT_Y"
    v.targets[0].transform_space = "LOCAL_SPACE"
    v.targets[0].rotation_mode = "SWING_TWIST_Y"
    v = drv.variables.new()
    v.name = "var_002"
    v.type = "ROTATION_DIFF"
    v.targets[0].id = aob
    v.targets[0].bone_target = "Root"
    v.targets[1].id = aob
    v.targets[1].bone_target = "Bone"
    v = drv.variables.new()
    v.name = "var_003"
    v.type = "LOC_DIFF"
    v.targets[0].id = aob
    v.targets[1].id = emp
    v.targets[1].transform_space = "TRANSFORM_SPACE"
    d2 = pose.bones["Ctrl"].driver_add("location", 1)
    d2.driver.type = "AVERAGE"
    for m in list(d2.modifiers):
        d2.modifiers.remove(m)
    d2.keyframe_points.insert(0.0, 0.0)
    d2.keyframe_points.insert(1.0, 2.0)
    v = d2.driver.variables.new()
    v.targets[0].id = aob
    v.targets[0].data_path = 'pose.bones["Bone"]["tpl_int"]'
    d3 = aob.driver_add('pose.bones["Con"].constraints["TplCOPY_LOCATION"].influence')
    d3.driver.type = "MAX"

    # Scene settings, timeline, markers
    scene.frame_start, scene.frame_end, scene.frame_current = 2, 120, 5
    scene.render.fps = 30
    scene.render.resolution_x, scene.render.resolution_y = 1280, 720
    scene.render.resolution_percentage = 50
    scene.use_preview_range = True
    scene.frame_preview_start, scene.frame_preview_end = 3, 90
    scene.cursor.location = (1, 2, 3)
    scene.render.engine = "CYCLES"
    cy = scene.cycles
    cy.samples = 77
    cy.preview_samples = 33
    cy.device = "GPU"
    cy.use_denoising = True
    cy.max_bounces = 9
    cy.diffuse_bounces = 3
    cy.glossy_bounces = 3
    cy.transmission_bounces = 9
    cy.volume_bounces = 1
    cy.transparent_max_bounces = 7
    cy.volume_step_rate = 1.5
    cy.volume_max_steps = 512
    try:
        scene.view_settings.view_transform = "Filmic"
    except Exception:
        pass
    scene.view_settings.exposure = 0.5
    scene.timeline_markers.new("TplMarker", frame=10)

    # Geometry Nodes (plan item M2e): TplGeo has one node of every geometry node type Tlender has (the Switch and the
    # Capture Attribute once per data type, named; a pair of each zone), TplGeoMod (Group Input -> Output) is the group
    # of TplGeoOb's Geometry Nodes modifier (the NodesModifierData prototype, without bakes)
    build_geonodes(coll)

    # Keep everything with users: datablocks without users are not saved
    mat2.use_fake_user = True


def enum_values():
    out = {}

    def add(key, rna, prop):
        try:
            out[key] = {it.identifier: it.value for it in rna.properties[prop].enum_items}
        except Exception as e:
            out[key] = str(e)

    add("Object.rotation_mode", bpy.types.Object.bl_rna, "rotation_mode")
    add("Object.empty_display_type", bpy.types.Object.bl_rna, "empty_display_type")
    add("Light.type", bpy.types.Light.bl_rna, "type")
    add("AreaLight.shape", bpy.types.AreaLight.bl_rna, "shape")
    add("Keyframe.interpolation", bpy.types.Keyframe.bl_rna, "interpolation")
    add("Keyframe.easing", bpy.types.Keyframe.bl_rna, "easing")
    add("Keyframe.handle_left_type", bpy.types.Keyframe.bl_rna, "handle_left_type")
    add("Keyframe.type", bpy.types.Keyframe.bl_rna, "type")
    add("FCurve.extrapolation", bpy.types.FCurve.bl_rna, "extrapolation")
    add("FModifierCycles.mode_before", bpy.types.FModifierCycles.bl_rna, "mode_before")
    add("Driver.type", bpy.types.Driver.bl_rna, "type")
    add("DriverVariable.type", bpy.types.DriverVariable.bl_rna, "type")
    add("DriverTarget.transform_type", bpy.types.DriverTarget.bl_rna, "transform_type")
    add("DriverTarget.transform_space", bpy.types.DriverTarget.bl_rna, "transform_space")
    add("DriverTarget.rotation_mode", bpy.types.DriverTarget.bl_rna, "rotation_mode")
    add("Constraint.owner_space", bpy.types.Constraint.bl_rna, "owner_space")
    add("DampedTrack.track_axis", bpy.types.DampedTrackConstraint.bl_rna, "track_axis")
    add("TrackTo.track_axis", bpy.types.TrackToConstraint.bl_rna, "track_axis")
    add("TrackTo.up_axis", bpy.types.TrackToConstraint.bl_rna, "up_axis")
    add("LockedTrack.lock_axis", bpy.types.LockedTrackConstraint.bl_rna, "lock_axis")
    add("LimitDistance.limit_mode", bpy.types.LimitDistanceConstraint.bl_rna, "limit_mode")
    add("MaintainVolume.mode", bpy.types.MaintainVolumeConstraint.bl_rna, "mode")
    add("MaintainVolume.free_axis", bpy.types.MaintainVolumeConstraint.bl_rna, "free_axis")
    add("Transform.map_from", bpy.types.TransformConstraint.bl_rna, "map_from")
    add("Transform.mix_mode", bpy.types.TransformConstraint.bl_rna, "mix_mode")
    add("Transform.mix_mode_rot", bpy.types.TransformConstraint.bl_rna, "mix_mode_rot")
    add("Transform.mix_mode_scale", bpy.types.TransformConstraint.bl_rna, "mix_mode_scale")
    add("Transform.map_to_x_from", bpy.types.TransformConstraint.bl_rna, "map_to_x_from")
    add("Action.transform_channel", bpy.types.ActionConstraint.bl_rna, "transform_channel")
    add("Action.mix_mode", bpy.types.ActionConstraint.bl_rna, "mix_mode")
    add("SplineIK.y_scale_mode", bpy.types.SplineIKConstraint.bl_rna, "y_scale_mode")
    add("SplineIK.xz_scale_mode", bpy.types.SplineIKConstraint.bl_rna, "xz_scale_mode")
    add("Bone.bbone_handle_type_start", bpy.types.Bone.bl_rna, "bbone_handle_type_start")
    add("Bone.bbone_mapping_mode", bpy.types.Bone.bl_rna, "bbone_mapping_mode")
    add("Armature.display_type", bpy.types.Armature.bl_rna, "display_type")
    add("Math.operation", bpy.types.ShaderNodeMath.bl_rna, "operation")
    add("VectorMath.operation", bpy.types.ShaderNodeVectorMath.bl_rna, "operation")
    add("Mix.blend_type", bpy.types.ShaderNodeMix.bl_rna, "blend_type")
    add("Mix.data_type", bpy.types.ShaderNodeMix.bl_rna, "data_type")
    add("MapRange.interpolation_type", bpy.types.ShaderNodeMapRange.bl_rna, "interpolation_type")
    add("Clamp.clamp_type", bpy.types.ShaderNodeClamp.bl_rna, "clamp_type")
    add("Mapping.vector_type", bpy.types.ShaderNodeMapping.bl_rna, "vector_type")
    add("SeparateColor.mode", bpy.types.ShaderNodeSeparateColor.bl_rna, "mode")
    add("TexGradient.gradient_type", bpy.types.ShaderNodeTexGradient.bl_rna, "gradient_type")
    add("TexWave.wave_type", bpy.types.ShaderNodeTexWave.bl_rna, "wave_type")
    add("TexWave.bands_direction", bpy.types.ShaderNodeTexWave.bl_rna, "bands_direction")
    add("TexWave.rings_direction", bpy.types.ShaderNodeTexWave.bl_rna, "rings_direction")
    add("TexWave.wave_profile", bpy.types.ShaderNodeTexWave.bl_rna, "wave_profile")
    add("TexVoronoi.feature", bpy.types.ShaderNodeTexVoronoi.bl_rna, "feature")
    add("TexVoronoi.distance", bpy.types.ShaderNodeTexVoronoi.bl_rna, "distance")
    add("TexImage.interpolation", bpy.types.ShaderNodeTexImage.bl_rna, "interpolation")
    add("TexImage.extension", bpy.types.ShaderNodeTexImage.bl_rna, "extension")
    add("Principled.distribution", bpy.types.ShaderNodeBsdfPrincipled.bl_rna, "distribution")
    add("Principled.subsurface_method", bpy.types.ShaderNodeBsdfPrincipled.bl_rna, "subsurface_method")
    add("Glossy.distribution", bpy.types.ShaderNodeBsdfAnisotropic.bl_rna, "distribution")
    add("Glass.distribution", bpy.types.ShaderNodeBsdfGlass.bl_rna, "distribution")
    add("ColorRamp.interpolation", bpy.types.ColorRamp.bl_rna, "interpolation")
    add("ColorRamp.color_mode", bpy.types.ColorRamp.bl_rna, "color_mode")
    return out


def main():
    out, enums = args()
    build()
    os.makedirs(os.path.dirname(out), exist_ok=True)
    fp = bpy.context.preferences.filepaths
    fp.save_version = 0  # no .blend1 backup next to the template
    for attr, value in (("file_preview_type", "NONE"), ("use_save_preview_images", False)):  # no thumbnail block
        try:
            setattr(fp, attr, value)
        except Exception:
            pass
    bpy.ops.wm.save_as_mainfile(filepath=out, compress=True, relative_remap=False)
    print("template:", out, bpy.app.version_string)
    if enums:
        with open(enums, "w", encoding="utf-8") as fp:
            json.dump({"version": bpy.app.version_string, "enums": enum_values()}, fp, indent=1, sort_keys=True)


main()
