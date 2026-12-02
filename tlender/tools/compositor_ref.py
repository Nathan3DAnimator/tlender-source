# Runs Blender's compositor (5.x: scene.compositing_node_group) over a procedural image for every test case of
# tests/test_compositor.c and writes the results: one binary file of records (name, width, height, RGBA floats with
# row 0 at the bottom).
#
#   blender -b --factory-startup --python tools/compositor_ref.py -- tests/data/compositor/ref_v501.bin
#
# The input images are computed here and in the test with the same formulas (comp_test_input, comp_test_depth,
# comp_test_vector), fed through Image nodes (linear float images) to the node under test, and its result comes out of
# the Group Output into a 32-bit OpenEXR (linear: no view transform).
import bpy, math, os, struct, sys, tempfile

argv = sys.argv[sys.argv.index("--") + 1:]
out_path = argv[0]

def input_color(x, y, w, h):
    r = (x + 0.5) / w
    g = (y + 0.5) / h
    b = 0.5 + 0.5 * math.sin(0.37 * x + 0.21 * y)
    a = 1.0
    # two HDR spots for the glare
    if (x - w * 0.3) ** 2 + (y - h * 0.6) ** 2 < 6.0:
        r, g, b = r * 6.0 + 2.0, g * 6.0 + 2.0, b * 6.0 + 2.0
    if (x - w * 0.72) ** 2 + (y - h * 0.3) ** 2 < 3.0:
        r, g, b = 8.0, 3.0, 1.0
    # a green screen region for the keying (left bottom quarter)
    if x < w * 0.25 and y < h * 0.4:
        r, g, b = 0.05 + 0.1 * (x / w), 0.8, 0.1
    return (r, g, b, a)

def input_depth(x, y, w, h):
    return 1.0 + 9.0 * (x + 0.5) / w + (2.0 if y > h / 2 else 0.0)

def input_vector(x, y, w, h):
    return (3.0 * math.sin(y * 0.2), 2.0, -3.0 * math.sin(y * 0.2), -2.0)

def make_image(name, w, h, fn):
    img = bpy.data.images.new(name, w, h, alpha=True, float_buffer=True)
    img.colorspace_settings.name = "Non-Color"
    img.alpha_mode = 'PREMUL'
    px = [0.0] * (w * h * 4)
    for y in range(h):
        for x in range(w):
            v = fn(x, y, w, h)
            if not isinstance(v, tuple):
                v = (v, v, v, 1.0)
            i = (y * w + x) * 4
            px[i:i + 4] = v
    img.pixels.foreach_set(px)
    img.pack()
    return img

sc = bpy.context.scene
sc.render.engine = 'BLENDER_WORKBENCH'
sc.render.resolution_percentage = 100
sc.render.use_compositing = True
sc.render.image_settings.file_format = 'OPEN_EXR'
sc.render.image_settings.color_depth = '32'
sc.render.image_settings.color_mode = 'RGBA'
sc.render.film_transparent = True
sc.view_settings.view_transform = 'Standard'
cam = bpy.data.objects.new("Cam", bpy.data.cameras.new("Cam"))
sc.collection.objects.link(cam)
sc.camera = cam

tree = bpy.data.node_groups.new("Compositing", "CompositorNodeTree")
tree.interface.new_socket("Image", in_out='OUTPUT', socket_type='NodeSocketColor')
sc.compositing_node_group = tree

images = {}
def get_image(kind, w, h):
    key = (kind, w, h)
    if key not in images:
        fn = {"color": input_color, "depth": input_depth, "vector": input_vector}[kind]
        images[key] = make_image("%s_%dx%d" % key, w, h, fn)
    return images[key]

def set_input(node, ident, value):
    for s in node.inputs:
        if s.identifier == ident:
            s.default_value = value
            return
    raise KeyError("%s has no input %s" % (node.bl_idname, ident))

def socket(node, ident, outputs=False):
    for s in (node.outputs if outputs else node.inputs):
        if s.identifier == ident:
            return s
    raise KeyError(ident)

# A case: (name, width, height, build(tree, image_node, depth_node) -> the output socket)
CASES = []
def case(name, w=48, h=32):
    def deco(fn):
        CASES.append((name, w, h, fn))
        return fn
    return deco

def single(idname, inputs=None, props=None, out="Image", image_input="Image", extra=None):
    def build(t, img, dep, vec):
        n = t.nodes.new(idname)
        for k, v in (props or {}).items():
            setattr(n, k, v)
        for k, v in (inputs or {}).items():
            set_input(n, k, v)
        if image_input:
            t.links.new(socket(img, "Image", True), socket(n, image_input))
        if extra:
            extra(t, n, img, dep, vec)
        return socket(n, out, True)
    return build

def add(name, build, w=48, h=32):
    CASES.append((name, w, h, build))

add("identity", lambda t, img, dep, vec: socket(img, "Image", True))
add("exposure", single("CompositorNodeExposure", {"Exposure": 1.3}))
add("bright_contrast", single("CompositorNodeBrightContrast", {"Bright": 10.0, "Contrast": 25.0}))
add("bright_contrast_neg", single("CompositorNodeBrightContrast", {"Bright": -5.0, "Contrast": -30.0}))
add("color_balance_lgg", single("CompositorNodeColorBalance", {"Base Lift": 0.1, "Color Lift": (1.0, 0.8, 0.9, 1.0),
    "Base Gamma": 1.2, "Color Gamma": (0.9, 1.0, 1.1, 1.0), "Base Gain": 0.9, "Color Gain": (1.1, 1.0, 0.8, 1.0)}))
add("color_balance_cdl", single("CompositorNodeColorBalance", {"Type": "Offset/Power/Slope (ASC-CDL)",
    "Base Offset": 0.05, "Color Offset": (0.02, 0.0, -0.02, 1.0), "Base Power": 1.1, "Color Power": (1.0, 0.9, 1.2, 1.0),
    "Base Slope": 1.2, "Color Slope": (1.0, 1.1, 0.9, 1.0)}))
add("color_balance_white", single("CompositorNodeColorBalance", {"Type": "White Point",
    "Input Temperature": 4500.0, "Input Tint": 5.0, "Output Temperature": 7500.0, "Output Tint": -10.0}))
add("hue_sat", single("CompositorNodeHueSat", {"Hue": 0.62, "Saturation": 1.4, "Value": 0.8, "Fac": 0.9}))
add("invert", single("CompositorNodeInvert", {"Fac": 0.75}, image_input="Color", out="Color"))
add("rgb_to_bw", single("CompositorNodeRGBToBW", out="Val"))
add("posterize", single("CompositorNodePosterize", {"Steps": 5.0}))
add("set_alpha_apply", single("CompositorNodeSetAlpha", {"Alpha": 0.4}))
add("gamma", single("ShaderNodeGamma", {"Gamma": 1.8}, image_input="Color", out="Color"))
def _mix(blend):
    def build(t, img, dep, vec):
        n = t.nodes.new("ShaderNodeMix")
        n.data_type = 'RGBA'
        n.blend_type = blend
        socket(n, "Factor_Float").default_value = 0.7
        socket(n, "B_Color").default_value = (0.3, 0.6, 0.9, 1.0)
        t.links.new(socket(img, "Image", True), socket(n, "A_Color"))
        return socket(n, "Result_Color", True)
    return build
for b in ("MIX", "ADD", "MULTIPLY", "SCREEN", "OVERLAY", "DIFFERENCE", "DARKEN", "LIGHTEN", "SOFT_LIGHT",
          "LINEAR_LIGHT", "HUE", "SATURATION", "COLOR", "VALUE", "DODGE", "BURN", "DIVIDE", "SUBTRACT", "EXCLUSION"):
    add("mix_" + b.lower(), _mix(b))
def _math(op):
    def build(t, img, dep, vec):
        sep = t.nodes.new("CompositorNodeSeparateColor")
        t.links.new(socket(img, "Image", True), socket(sep, "Image"))
        n = t.nodes.new("ShaderNodeMath")
        n.operation = op
        socket(n, "Value_001").default_value = 0.37
        t.links.new(socket(sep, "Red", True), socket(n, "Value"))
        return socket(n, "Value", True)
    return build
for op in ("ADD", "MULTIPLY", "POWER", "SINE", "MODULO", "SMOOTH_MIN", "PINGPONG", "SNAP"):
    add("math_" + op.lower(), _math(op))
def _ramp(t, img, dep, vec):
    bw = t.nodes.new("CompositorNodeRGBToBW")
    t.links.new(socket(img, "Image", True), socket(bw, "Image"))
    n = t.nodes.new("ShaderNodeValToRGB")
    el = n.color_ramp.elements
    el[0].color = (0.1, 0.0, 0.4, 1.0)
    el[1].position = 0.8
    el[1].color = (1.0, 0.9, 0.2, 1.0)
    e = el.new(0.45)
    e.color = (0.9, 0.2, 0.1, 1.0)
    t.links.new(socket(bw, "Val", True), socket(n, "Fac"))
    return socket(n, "Color", True)
add("color_ramp", _ramp)
def _curves(t, img, dep, vec):
    n = t.nodes.new("CompositorNodeCurveRGB")
    c = n.mapping.curves
    c[3].points.new(0.3, 0.45)
    c[0].points.new(0.5, 0.35)
    c[2].points.new(0.6, 0.8)
    n.mapping.update()
    set_input(n, "Fac", 0.85)
    t.links.new(socket(img, "Image", True), socket(n, "Image"))
    return socket(n, "Image", True)
add("rgb_curves", _curves)
def _alpha_over(t, img, dep, vec):
    sa = t.nodes.new("CompositorNodeSetAlpha")
    set_input(sa, "Alpha", 0.6)
    t.links.new(socket(img, "Image", True), socket(sa, "Image"))
    n = t.nodes.new("CompositorNodeAlphaOver")
    set_input(n, "Background", (0.2, 0.3, 0.5, 1.0))
    set_input(n, "Fac", 0.9)
    t.links.new(socket(sa, "Image", True), socket(n, "Foreground"))
    return socket(n, "Image", True)
add("alpha_over", _alpha_over)
def _sepcomb(mode):
    def build(t, img, dep, vec):
        s = t.nodes.new("CompositorNodeSeparateColor")
        s.mode = mode
        c = t.nodes.new("CompositorNodeCombineColor")
        c.mode = mode
        t.links.new(socket(img, "Image", True), socket(s, "Image"))
        m = t.nodes.new("ShaderNodeMath")
        m.operation = 'MULTIPLY'
        socket(m, "Value_001").default_value = 0.7
        t.links.new(socket(s, "Green", True), socket(m, "Value"))
        t.links.new(socket(s, "Red", True), socket(c, "Red"))
        t.links.new(socket(m, "Value", True), socket(c, "Green"))
        t.links.new(socket(s, "Blue", True), socket(c, "Blue"))
        return socket(c, "Image", True)
    return build
for mode in ("RGB", "HSV", "HSL", "YCC", "YUV"):
    add("sepcomb_" + mode.lower(), _sepcomb(mode))
# Filters
for typ in ("FLAT", "TENT", "QUAD", "CUBIC", "GAUSS", "CATROM", "MITCH"):
    add("blur_" + typ.lower(), single("CompositorNodeBlur", {"Size": (5.0, 3.0), "Type": {"FLAT": "Flat", "TENT": "Tent",
        "QUAD": "Quadratic", "CUBIC": "Cubic", "GAUSS": "Gaussian", "CATROM": "Catrom", "MITCH": "Mitch"}[typ]}))
add("blur_gauss_2d", single("CompositorNodeBlur", {"Size": (4.0, 4.0), "Type": "Cubic", "Separable": False}))
add("blur_fast_gauss", single("CompositorNodeBlur", {"Size": (14.0, 11.0), "Type": "Fast Gaussian"}))
add("blur_extend", single("CompositorNodeBlur", {"Size": (4.0, 4.0), "Extend Bounds": True}))
for typ in ("Soften", "Box Sharpen", "Diamond Sharpen", "Laplace", "Sobel", "Prewitt", "Kirsch", "Shadow"):
    add("filter_" + typ.lower().replace(" ", "_"), single("CompositorNodeFilter", {"Type": typ, "Fac": 0.8}))
def _dilate(typ, size, falloff_size=0.0):
    def build(t, img, dep, vec):
        bw = t.nodes.new("CompositorNodeRGBToBW")
        t.links.new(socket(img, "Image", True), socket(bw, "Image"))
        n = t.nodes.new("CompositorNodeDilateErode")
        set_input(n, "Type", typ)
        set_input(n, "Size", size)
        set_input(n, "Falloff Size", falloff_size)
        t.links.new(socket(bw, "Val", True), socket(n, "Mask"))
        return socket(n, "Mask", True)
    return build
add("dilate_step", _dilate("Steps", 2))
add("erode_step", _dilate("Steps", -3))
add("dilate_distance", _dilate("Distance", 3))
add("erode_distance", _dilate("Distance", -2))
add("dilate_feather", _dilate("Feather", 4))
add("erode_feather", _dilate("Feather", -3))
add("pixelate", single("CompositorNodePixelate", {"Size": 5}, image_input="Color", out="Color"))
add("kuwahara_classic", single("CompositorNodeKuwahara", {"Type": "Classic", "Size": 4.0}))
add("kuwahara_classic_sat", single("CompositorNodeKuwahara", {"Type": "Classic", "Size": 7.0}))
add("kuwahara_aniso", single("CompositorNodeKuwahara", {"Type": "Anisotropic", "Size": 4.0, "Uniformity": 2}))
add("bokeh_image", lambda t, img, dep, vec: socket(_bokeh(t), "Image", True), 64, 64)
def _bokeh(t):
    b = t.nodes.new("CompositorNodeBokehImage")
    set_input(b, "Flaps", 6)
    set_input(b, "Angle", 0.3)
    set_input(b, "Roundness", 0.2)
    set_input(b, "Catadioptric Size", 0.25)
    set_input(b, "Color Shift", 0.3)
    return b
def _bokeh_blur(t, img, dep, vec):
    b = _bokeh(t)
    n = t.nodes.new("CompositorNodeBokehBlur")
    set_input(n, "Size", 4.0)
    t.links.new(socket(img, "Image", True), socket(n, "Image"))
    t.links.new(socket(b, "Image", True), socket(n, "Bokeh"))
    return socket(n, "Image", True)
add("bokeh_blur", _bokeh_blur)
def _glare(typ, quality="High", **kw):
    vals = {"Type": typ, "Quality": quality}
    vals.update(kw)
    return single("CompositorNodeGlare", vals)
add("glare_bloom", _glare("Bloom", **{"Highlights Threshold": 1.5, "Size": 0.6, "Strength": 0.8}), 96, 64)
add("glare_fog_glow", _glare("Fog Glow", **{"Highlights Threshold": 1.5, "Size": 0.5}), 96, 64)
add("glare_streaks", _glare("Streaks", **{"Highlights Threshold": 1.5, "Streaks": 3, "Streaks Angle": 0.2}), 96, 64)
add("glare_ghosts", _glare("Ghosts", **{"Highlights Threshold": 1.5}), 96, 64)
add("glare_simple_star", _glare("Simple Star", **{"Highlights Threshold": 1.5}), 96, 64)
add("glare_simple_star_axis", _glare("Simple Star", **{"Highlights Threshold": 1.5, "Diagonal Star": False}), 96, 64)
add("glare_medium", _glare("Streaks", "Medium", **{"Highlights Threshold": 1.0, "Highlights Smoothness": 0.3,
    "Clamp Highlights": True, "Maximum Highlights": 3.0, "Saturation": 0.6, "Tint": (1.0, 0.7, 0.5, 1.0)}), 96, 64)
def _defocus(use_z):
    def build(t, img, dep, vec):
        sep = t.nodes.new("CompositorNodeSeparateColor")
        t.links.new(socket(dep, "Image", True), socket(sep, "Image"))
        n = t.nodes.new("CompositorNodeDefocus")
        n.bokeh = 'HEXAGON'
        n.angle = 0.2
        n.f_stop = 2.0
        n.blur_max = 6.0
        n.use_zbuffer = use_z
        n.z_scale = 0.4
        t.links.new(socket(img, "Image", True), socket(n, "Image"))
        t.links.new(socket(sep, "Red", True), socket(n, "Z"))
        return socket(n, "Image", True)
    return build
add("defocus_scale", _defocus(False))
add("defocus_depth", _defocus(True))
add("lens_radial", single("CompositorNodeLensdist", {"Distortion": 0.3, "Dispersion": 0.2}))
add("lens_radial_fit", single("CompositorNodeLensdist", {"Distortion": -0.4, "Dispersion": 0.1, "Fit": True}))
add("lens_horizontal", single("CompositorNodeLensdist", {"Type": "Horizontal", "Dispersion": 0.5}))
def _mask(idname, op):
    def build(t, img, dep, vec):
        bw = t.nodes.new("CompositorNodeRGBToBW")
        t.links.new(socket(img, "Image", True), socket(bw, "Image"))
        n = t.nodes.new(idname)
        set_input(n, "Operation", op)
        set_input(n, "Position", (0.4, 0.55))
        set_input(n, "Size", (0.5, 0.3))
        set_input(n, "Rotation", 0.4)
        set_input(n, "Value", 0.8)
        t.links.new(socket(bw, "Val", True), socket(n, "Mask"))
        return socket(n, "Mask", True)
    return build
for op in ("Add", "Subtract", "Multiply", "Not"):
    add("ellipse_" + op.lower(), _mask("CompositorNodeEllipseMask", op))
    add("box_" + op.lower(), _mask("CompositorNodeBoxMask", op))
add("transform", single("CompositorNodeTransform", {"X": 5.0, "Y": -3.0, "Angle": 0.3, "Scale": 0.8}))
add("transform_nearest", single("CompositorNodeTransform", {"X": 2.5, "Angle": -0.5, "Scale": 1.3, "Interpolation": "Nearest"}))
add("transform_bicubic_repeat", single("CompositorNodeTransform", {"X": 7.0, "Y": 4.0, "Angle": 0.1,
    "Interpolation": "Bicubic", "Extension X": "Repeat", "Extension Y": "Extend"}))
add("scale_relative", single("CompositorNodeScale", {"X": 0.6, "Y": 0.75}))
add("translate", single("CompositorNodeTranslate", {"X": 6.0, "Y": -4.5}))
add("rotate", single("CompositorNodeRotate", {"Angle": 0.7}))
add("crop", single("CompositorNodeCrop", {"X": 5, "Y": 4, "Width": 30, "Height": 20}))
add("crop_alpha", single("CompositorNodeCrop", {"X": 5, "Y": 4, "Width": 30, "Height": 20, "Alpha Crop": True}))
add("flip", single("CompositorNodeFlip", {"Flip X": True, "Flip Y": True}))
def _chroma(t, img, dep, vec):
    n = t.nodes.new("CompositorNodeChromaMatte")
    set_input(n, "Key Color", (0.1, 0.8, 0.1, 1.0))
    t.links.new(socket(img, "Image", True), socket(n, "Image"))
    return socket(n, "Image", True)
add("chroma_key", _chroma)
def _keying(**kw):
    def build(t, img, dep, vec):
        n = t.nodes.new("CompositorNodeKeying")
        set_input(n, "Key Color", (0.1, 0.8, 0.1, 1.0))
        for k, v in kw.items():
            set_input(n, k, v)
        t.links.new(socket(img, "Image", True), socket(n, "Image"))
        return socket(n, "Image", True)
    return build
add("keying", _keying())
add("keying_post", _keying(**{"Preprocess Blur Size": 2, "Black Level": 0.1, "White Level": 0.9,
    "Postprocess Blur Size": 2, "Postprocess Dilate Size": 1, "Postprocess Feather Size": 2}))
def _zcombine(t, img, dep, vec):
    sep = t.nodes.new("CompositorNodeSeparateColor")
    t.links.new(socket(dep, "Image", True), socket(sep, "Image"))
    n = t.nodes.new("CompositorNodeZcombine")
    set_input(n, "B", (0.9, 0.2, 0.1, 1.0))
    set_input(n, "Depth B", 5.0)
    set_input(n, "Anti-Alias", False)
    t.links.new(socket(img, "Image", True), socket(n, "A"))
    t.links.new(socket(sep, "Red", True), socket(n, "Depth A"))
    return socket(n, "Result", True)
add("zcombine", _zcombine)
def _tonemap(typ):
    return single("CompositorNodeTonemap", {"Type": typ, "Contrast": 0.0 if typ.startswith("R/D") else 0.0})
add("tonemap_simple", single("CompositorNodeTonemap", {"Type": "Rh Simple", "Key": 0.25, "Gamma": 1.2}))
add("tonemap_photoreceptor", single("CompositorNodeTonemap", {"Type": "R/D Photoreceptor", "Intensity": 0.5,
    "Light Adaptation": 0.4, "Chromatic Adaptation": 0.3}))
def _normalize(t, img, dep, vec):
    sep = t.nodes.new("CompositorNodeSeparateColor")
    t.links.new(socket(dep, "Image", True), socket(sep, "Image"))
    n = t.nodes.new("CompositorNodeNormalize")
    t.links.new(socket(sep, "Red", True), socket(n, "Value"))
    return socket(n, "Value", True)
add("normalize", _normalize)
def _split(t, img, dep, vec):
    n = t.nodes.new("CompositorNodeSplit")
    set_input(n, "Position", (0.4, 0.6))
    set_input(n, "Rotation", 0.5)
    set_input(n, "Image_001", (0.2, 0.4, 0.8, 1.0))
    t.links.new(socket(img, "Image", True), socket(n, "Image"))
    return socket(n, "Image", True)
add("split", _split)
def _vecblur(t, img, dep, vec):
    sep = t.nodes.new("CompositorNodeSeparateColor")
    t.links.new(socket(dep, "Image", True), socket(sep, "Image"))
    n = t.nodes.new("CompositorNodeVecBlur")
    set_input(n, "Samples", 16)
    set_input(n, "Shutter", 0.8)
    t.links.new(socket(img, "Image", True), socket(n, "Image"))
    t.links.new(socket(vec, "Image", True), socket(n, "Speed"))
    t.links.new(socket(sep, "Red", True), socket(n, "Z"))
    return socket(n, "Image", True)
add("vector_blur", _vecblur)

only = os.environ.get("COMP_ONLY", "")
tmp = tempfile.mkdtemp()
records = []
for name, w, h, build in CASES:
    if only and only not in name:
        continue
    for n in list(tree.nodes):
        tree.nodes.remove(n)
    sc.render.resolution_x, sc.render.resolution_y = w, h
    img = tree.nodes.new("CompositorNodeImage")
    img.image = get_image("color", w, h)
    dep = tree.nodes.new("CompositorNodeImage")
    dep.image = get_image("depth", w, h)
    vec = tree.nodes.new("CompositorNodeImage")
    vec.image = get_image("vector", w, h)
    go = tree.nodes.new("NodeGroupOutput")
    out_socket = build(tree, img, dep, vec)
    tree.links.new(out_socket, go.inputs[0])
    path = os.path.join(tmp, name + ".exr")
    sc.render.filepath = path
    bpy.ops.render.render(write_still=True)
    res = bpy.data.images.load(path)
    res.colorspace_settings.name = "Non-Color"
    px = list(res.pixels[:])
    bpy.data.images.remove(res)
    records.append((name, w, h, px))
    print("case", name, w, h, len(px))

os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
with open(out_path, "wb") as f:
    f.write(struct.pack("<4sI", b"TLCR", len(records)))
    for name, w, h, px in records:
        nb = name.encode()[:63]
        f.write(struct.pack("<64sII", nb + b"\0" * (64 - len(nb)), w, h))
        f.write(struct.pack("<%df" % len(px), *px))
print("wrote", out_path, len(records), "cases")
