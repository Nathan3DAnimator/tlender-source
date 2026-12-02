# The direction of the camera ray through each pixel's center, as Cycles shoots it, for cameras of every type
# (perspective with shift and sensor fit, and every panorama: equirectangular, fisheye equidistant / equisolid / lens
# polynomial, mirror ball, equiangular cubemap face, central cylindrical). The World paints the ray's direction
# (Texture Coordinate > Generated, x 0.5 + 0.5) into a float EXR rendered with one sample and a tiny box filter, the
# camera at the origin with no rotation (it looks down -Z, +Y up). tests/test_blend_camera.c compares Tlender's
# camera_view_params / camera_pano_direction with it.
#   blender -b --factory-startup --python tools/cam_dir_ref.py -- tests/data/blend_camera/cam_dirs.json
import bpy, json, math, os, sys, tempfile

out = sys.argv[sys.argv.index("--") + 1]
sc = bpy.context.scene
for ob in list(bpy.data.objects):
    bpy.data.objects.remove(ob)
sc.render.engine = "CYCLES"
sc.cycles.device = "CPU"
sc.cycles.samples = 1
sc.cycles.use_denoising = False
sc.cycles.pixel_filter_type = "BOX"
sc.cycles.filter_width = 0.01
sc.cycles.max_bounces = 0
sc.view_settings.view_transform = "Standard"
sc.render.image_settings.file_format = "OPEN_EXR"
sc.render.image_settings.color_depth = "32"
sc.render.resolution_percentage = 100
w = bpy.data.worlds.new("Dir")
w.use_nodes = True
nt = w.node_tree
nt.nodes.clear()
tc = nt.nodes.new("ShaderNodeTexCoord")
mul = nt.nodes.new("ShaderNodeVectorMath")
mul.operation = "MULTIPLY_ADD"
mul.inputs[1].default_value = (0.5, 0.5, 0.5)
mul.inputs[2].default_value = (0.5, 0.5, 0.5)
bg = nt.nodes.new("ShaderNodeBackground")
wo = nt.nodes.new("ShaderNodeOutputWorld")
nt.links.new(tc.outputs["Generated"], mul.inputs[0])
nt.links.new(mul.outputs[0], bg.inputs["Color"])
nt.links.new(bg.outputs[0], wo.inputs[0])
sc.world = w

cd = bpy.data.cameras.new("Ref")
cam = bpy.data.objects.new("Ref", cd)
sc.collection.objects.link(cam)
sc.camera = cam

has_cyl = "CENTRAL_CYLINDRICAL" in [e.identifier for e in cd.bl_rna.properties["panorama_type"].enum_items]
P = "PANO"
configs = [
    ("persp_shift", 16, 9, dict(type="PERSP", lens=35.0, shift_x=0.1, shift_y=-0.05)),
    ("persp_vertical", 9, 16, dict(type="PERSP", lens=24.0, sensor_fit="VERTICAL", sensor_height=20.0)),
    ("persp_horizontal_tall", 9, 16, dict(type="PERSP", lens=50.0, sensor_fit="HORIZONTAL", sensor_width=30.0)),
    ("equirect", 16, 9, dict(type=P, panorama_type="EQUIRECTANGULAR", latitude_min=-1.2, latitude_max=1.0,
                              longitude_min=-2.5, longitude_max=2.0, shift_x=0.05)),
    ("equidistant", 16, 9, dict(type=P, panorama_type="FISHEYE_EQUIDISTANT", fisheye_fov=3.0, shift_y=0.04)),
    ("equisolid", 16, 9, dict(type=P, panorama_type="FISHEYE_EQUISOLID", fisheye_fov=3.1, fisheye_lens=8.0)),
    ("mirrorball", 12, 12, dict(type=P, panorama_type="MIRRORBALL")),
    ("polynomial", 16, 9, dict(type=P, panorama_type="FISHEYE_LENS_POLYNOMIAL")),
    ("polynomial_custom", 9, 16, dict(type=P, panorama_type="FISHEYE_LENS_POLYNOMIAL", sensor_fit="VERTICAL",
                                       sensor_height=24.0, fisheye_polynomial_k0=0.01, fisheye_polynomial_k1=-0.05,
                                       fisheye_polynomial_k2=0.0002, fisheye_polynomial_k3=-1e-5,
                                       fisheye_polynomial_k4=1e-7, shift_x=0.03)),
    ("cubemap", 16, 9, dict(type=P, panorama_type="EQUIANGULAR_CUBEMAP_FACE")),
    ("cubemap_shift", 12, 12, dict(type=P, panorama_type="EQUIANGULAR_CUBEMAP_FACE", shift_x=0.1, shift_y=-0.07)),
]
if has_cyl:
    configs += [
        ("cylindrical", 16, 9, dict(type=P, panorama_type="CENTRAL_CYLINDRICAL")),
        ("cylindrical_custom", 16, 9, dict(type=P, panorama_type="CENTRAL_CYLINDRICAL",
                                            central_cylindrical_range_u_min=-1.5, central_cylindrical_range_u_max=2.0,
                                            central_cylindrical_range_v_min=-0.5, central_cylindrical_range_v_max=1.5,
                                            central_cylindrical_radius=2.0, shift_y=0.05)),
    ]

result = {"blender": bpy.app.version_string, "cameras": []}
tmp = tempfile.mkdtemp()
for name, rw, rh, props in configs:
    fresh = bpy.data.cameras.new("tmp")
    for prop in cd.bl_rna.properties:  # back to the defaults
        if prop.is_readonly or prop.identifier in ("name", "dof", "background_images", "stereo"):
            continue
        try:
            setattr(cd, prop.identifier, getattr(fresh, prop.identifier))
        except Exception:
            pass
    bpy.data.cameras.remove(fresh)
    for k, v in props.items():
        setattr(cd, k, v)
    sc.render.resolution_x = rw
    sc.render.resolution_y = rh
    path = os.path.join(tmp, name + ".exr")
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    img = bpy.data.images.load(path)
    px = list(img.pixels)
    dirs = []
    for y in range(rh):  # top row first
        row = rh - 1 - y
        for x in range(rw):
            i = (row * rw + x) * 4
            d = [px[i] * 2 - 1, px[i + 1] * 2 - 1, px[i + 2] * 2 - 1]
            n = math.sqrt(sum(c * c for c in d))
            if max(px[i], px[i + 1], px[i + 2]) < 0.01:  # black: no ray (outside a fisheye's circle)
                dirs.append(None)
            else:  # world -> Tlender's camera frame (x right, y up, z forward)
                dirs.append([d[0] / n, d[1] / n, -d[2] / n])
    bpy.data.images.remove(img)
    cam_props = {}
    for prop in cd.bl_rna.properties:
        if prop.type in ("FLOAT", "INT", "BOOLEAN", "ENUM") and getattr(prop, "array_length", 0) == 0 and not getattr(prop, "is_enum_flag", False):
            cam_props[prop.identifier] = getattr(cd, prop.identifier)
    result["cameras"].append({"name": name, "width": rw, "height": rh, "set": props, "camera": cam_props, "dirs": dirs})

os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
with open(out, "w", encoding="utf-8") as fp:
    json.dump(result, fp, indent=0)
print("cam_dir_ref: %d câmeras -> %s" % (len(result["cameras"]), out))
