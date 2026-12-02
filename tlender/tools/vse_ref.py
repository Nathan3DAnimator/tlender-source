# Reference for `tlender_tests vse` (tests/test_vse.c): Blender's Video Sequencer render. A 160 x 90 scene at 24 fps
# with the sequencer's strips of each case (colors, a test image, effects), view transform Standard (the sequencer's
# picture as it is), saved as an RGBA PNG per case: tests/data/vse/<case>.png, and the test image grad.png.
#   blender -b --factory-startup --python tools/vse_ref.py -- tests/data/vse
# The same cases are built in tests/test_vse.c (keep both in step).
import math, os, sys, bpy

out = os.path.abspath(sys.argv[sys.argv.index("--") + 1:][0])
os.makedirs(out, exist_ok=True)
W, H = 160, 90
scene = bpy.context.scene
scene.render.resolution_x, scene.render.resolution_y, scene.render.resolution_percentage = W, H, 100
scene.render.fps = 24
scene.render.use_sequencer = True
scene.render.use_compositing = False
scene.render.image_settings.file_format = "PNG"
scene.render.image_settings.color_mode = "RGBA"
scene.render.image_settings.color_depth = "8"
scene.render.film_transparent = True
scene.view_settings.view_transform = "Standard"
scene.view_settings.look = "None"
scene.view_settings.exposure = 0.0
scene.view_settings.gamma = 1.0
scene.sequencer_colorspace_settings.name = "sRGB"
scene.frame_start = scene.frame_end = 1

# The test image: 64 x 48, red rising to the right, green rising upwards, blue 0.5, alpha 1 except a transparent
# corner (x < 16 and y < 12 from the top-left). Pixels in Blender go bottom row first.
gw, gh = 64, 48
img = bpy.data.images.new("grad", gw, gh, alpha=True)
px = []
for y in range(gh):  # bottom row first
    top = gh - 1 - y
    for x in range(gw):
        a = 0.0 if (x < 16 and top < 12) else 1.0
        px += [x / (gw - 1), y / (gh - 1), 0.5, a]
img.pixels = px
grad = os.path.join(out, "grad.png")
img.filepath_raw = grad
img.file_format = "PNG"
img.save()

ed = scene.sequence_editor_create()
strips = ed.strips if hasattr(ed, "strips") else ed.sequences


def clear():  # effects first: removing an input removes its effects too
    for s in sorted(list(strips), key=lambda s: -getattr(s, "input_count", 0)):
        if s.name in strips:
            strips.remove(s)


def color(name, ch, rgb, start=1, length=10):
    try:
        s = strips.new_effect(name=name, type="COLOR", channel=ch, frame_start=start, length=length)
    except TypeError:
        s = strips.new_effect(name=name, type="COLOR", channel=ch, frame_start=start, frame_end=start + length)
    s.color = rgb
    return s


def image(name, ch, start=1, fit="ORIGINAL"):  # Blender applies the fit once, into the transform's scale
    s = strips.new_image(name=name, filepath=grad, channel=ch, frame_start=start, fit_method=fit)
    s.frame_final_duration = 10
    return s


def effect(name, kind, ch, a, b=None):
    kw = dict(name=name, type=kind, channel=ch, input1=a)
    if b is not None:
        kw["input2"] = b
    try:
        return strips.new_effect(frame_start=1, length=10, **kw)
    except TypeError:
        return strips.new_effect(frame_start=1, frame_end=11, **kw)


def render(case, frame=1):
    scene.frame_set(frame)
    scene.render.filepath = os.path.join(out, case + ".png")
    bpy.ops.render.render(write_still=True)
    print("vse_ref:", case)


def xf(s):  # Blender 4/5: transform and crop
    return s.transform


# --- cases (tests/test_vse.c: the same, by name) ---
clear(); color("c", 1, (0.9, 0.2, 0.1)); render("color")
clear(); color("a", 1, (0.1, 0.3, 0.9)); b = color("b", 2, (0.2, 0.9, 0.3)); b.blend_alpha = 0.5; render("alpha_over_half")
clear(); color("a", 1, (0.1, 0.3, 0.9)); b = color("b", 2, (0.2, 0.9, 0.3)); b.blend_type = "REPLACE"; b.blend_alpha = 0.5; render("replace_half")
clear(); image("g", 1); render("image_original")
clear(); image("g", 1, fit="FIT"); render("image_fit")
clear(); s = image("g", 1); s.transform.offset_x = 20; s.transform.offset_y = -10; s.transform.scale_x = 0.5; s.transform.scale_y = 0.75; render("image_move_scale")
clear(); s = image("g", 1); s.transform.rotation = math.radians(30); render("image_rotate")
clear(); s = image("g", 1); s.transform.origin = (0.0, 0.0); s.transform.rotation = math.radians(-20); s.transform.scale_x = 0.6; s.transform.scale_y = 0.6; render("image_origin")
clear(); s = image("g", 1); s.crop.min_x = 8; s.crop.max_x = 4; s.crop.min_y = 6; s.crop.max_y = 10; render("image_crop")  # min_y: bottom
clear(); s = image("g", 1); s.use_flip_x = True; s.use_flip_y = True; render("image_flip")
clear(); s = image("g", 1); s.use_flip_x = True; render("image_flip_x")
clear(); s = image("g", 1); s.use_flip_x = True; s.transform.rotation = math.radians(15); render("image_flip_x_rot")
clear(); s = image("g", 1); t = s.transform; t.offset_x, t.offset_y, t.scale_x, t.scale_y, t.rotation = -12, 6, 1.2, 0.9, math.radians(15); s.crop.min_x, s.crop.max_y = 4, 5; s.use_flip_x = True; render("image_all")
clear(); image("g", 1, fit="FILL"); render("image_fill")
clear(); image("g", 1, fit="STRETCH"); render("image_stretch")
clear(); s = image("g", 1); s.color_saturation = 0.3; s.color_multiply = 0.7; render("image_color")
for mode in ["DARKEN", "MULTIPLY", "BURN", "LINEAR_BURN", "LIGHTEN", "SCREEN", "DODGE", "ADD", "OVERLAY", "SOFT_LIGHT",
             "HARD_LIGHT", "VIVID_LIGHT", "LINEAR_LIGHT", "PIN_LIGHT", "DIFFERENCE", "EXCLUSION", "SUBTRACT", "HUE",
             "SATURATION", "COLOR", "VALUE", "ALPHA_UNDER", "GAMMA_CROSS", "CROSS"]:
    clear(); image("g", 1); c = color("c", 2, (0.8, 0.3, 0.6)); c.blend_type = mode; c.blend_alpha = 0.7
    render("blend_" + mode.lower())
for kind in ["CROSS", "GAMMA_CROSS", "ADD", "SUBTRACT", "MULTIPLY", "ALPHA_OVER", "ALPHA_UNDER"]:
    clear(); a = image("g", 1); b = color("c", 2, (0.8, 0.3, 0.6)); b.blend_alpha = 1.0
    e = effect("e", kind, 3, a, b); e.use_default_fade = False; e.effect_fader = 0.4
    render("effect_" + kind.lower())
for wt in ["SINGLE", "DOUBLE", "IRIS", "CLOCK"]:
    clear(); a = color("a", 1, (0.1, 0.3, 0.9)); b = color("b", 2, (0.9, 0.8, 0.1))
    e = effect("e", "WIPE", 3, a, b); e.transition_type = wt; e.use_default_fade = False; e.effect_fader = 0.5; e.blur_width = 0.0
    e.angle = 0.0
    render("wipe_" + wt.lower())
clear(); a = color("a", 1, (0.1, 0.3, 0.9)); b = color("b", 2, (0.9, 0.8, 0.1)); e = effect("e", "CROSS", 3, a, b)
render("cross_fade_frame4", 4)  # default fade: (4 - 1) / 10

# A project saved as a .blend (tests/test_vse.c imports it and renders the same frames): a color background, the image
# moved / scaled / rotated / cropped / mirrored with Screen at 0.8, a text, and from frame 11 a cross into a second color.
clear()
bg = color("Fundo", 1, (0.15, 0.2, 0.35), 1, 20)
im = image("Grad", 2)
im.frame_final_duration = 20
t = im.transform
t.offset_x, t.offset_y, t.scale_x, t.scale_y, t.rotation = -12, 6, 1.2, 0.9, math.radians(15)
im.crop.min_x, im.crop.max_y = 4, 5
im.use_flip_x = True
im.blend_type = "SCREEN"
im.blend_alpha = 0.8
try:
    tx = strips.new_effect(name="Titulo", type="TEXT", channel=3, frame_start=1, length=20)
except TypeError:
    tx = strips.new_effect(name="Titulo", type="TEXT", channel=3, frame_start=1, frame_end=21)
tx.text = "Tlender"
tx.font_size = 20
tx.location = (0.5, 0.2)
tx.color = (1.0, 0.9, 0.2, 1.0)
c2 = color("Fim", 4, (0.8, 0.2, 0.3), 11, 10)
x = effect("Passagem", "GAMMA_CROSS", 5, bg, c2)
render("project_f5", 5)
render("project_f15", 15)
bpy.ops.wm.save_as_mainfile(filepath=os.path.join(out, "vse_project.blend"), copy=True)
