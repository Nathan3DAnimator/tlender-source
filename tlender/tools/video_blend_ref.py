# Movies and image sequences in .blend files (tests/test_video.c): writes a .blend with a movie and an image
# sequence used by an Image Texture node (its ImageUser), an image empty and a camera's background images, plus a
# text file with what Blender says about them (RNA), for the importer's test; or checks an exported file against it.
#
#   blender -b --factory-startup --python tools/video_blend_ref.py -- gen <out.blend> <out.txt> <movie> <first file>
#   blender -b <file.blend> --factory-startup --python tools/video_blend_ref.py -- check <ref.txt>
#   blender -b <file.blend> --factory-startup --python tools/video_blend_ref.py -- dump <out.txt>
import sys

import bpy

argv = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []


def user_line(tag, u):
    return "%s %d %d %d %d %d" % (tag, u.frame_duration, u.frame_start, u.frame_offset, int(u.use_cyclic),
                                  int(u.use_auto_refresh))


def iname(im):
    return bpy.path.basename(im.filepath) if im else "-"


def describe():
    out = []
    for im in sorted(bpy.data.images, key=lambda i: i.name):
        out.append("image %s %s" % (iname(im), im.source))
    for mat in sorted(bpy.data.materials, key=lambda m: m.name):
        if not mat.use_nodes:
            continue
        for n in mat.node_tree.nodes:
            if n.bl_idname == "ShaderNodeTexImage" and n.image:
                out.append("node %s %s" % (mat.name, iname(n.image)))
                out.append(user_line("nodeuser", n.image_user))
    for ob in sorted(bpy.data.objects, key=lambda o: o.name):
        if ob.type == 'EMPTY' and ob.empty_display_type == 'IMAGE':
            out.append("empty %s %s %.4f" % (ob.name, iname(ob.data), ob.empty_display_size))
            out.append("emptyimg %.4f %.4f %s %s %d %d %d %d %.4f" % (
                ob.empty_image_offset[0], ob.empty_image_offset[1], ob.empty_image_depth, ob.empty_image_side,
                int(ob.show_empty_image_orthographic), int(ob.show_empty_image_perspective),
                int(ob.show_empty_image_only_axis_aligned), int(ob.use_empty_image_alpha), ob.color[3]))
            out.append(user_line("emptyuser", ob.image_user))
        if ob.type == 'CAMERA':
            cam = ob.data
            out.append("camera %s %d %d" % (ob.name, int(cam.show_background_images), len(cam.background_images)))
            for bg in cam.background_images:
                out.append("bg %s %s %.4f %s %s %.4f %.4f %.4f %.4f %d %d %d" % (
                    bg.source, iname(bg.image), bg.alpha, bg.display_depth, bg.frame_method,
                    bg.offset[0], bg.offset[1], bg.rotation, bg.scale, int(bg.use_flip_x), int(bg.use_flip_y),
                    int(bg.show_background_image)))
                out.append(user_line("bguser", bg.image_user))
    return out


def gen(blend, txt, movie, first):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    mov = bpy.data.images.new("clip", 8, 8)
    mov.source = 'MOVIE'
    mov.filepath = movie
    seq = bpy.data.images.new("shots", 8, 8)
    seq.source = 'SEQUENCE'
    seq.filepath = first
    # a material with the movie
    bpy.ops.mesh.primitive_plane_add()
    plane = bpy.context.object
    mat = bpy.data.materials.new("Video")
    mat.use_nodes = True
    nt = mat.node_tree
    tex = nt.nodes.new("ShaderNodeTexImage")
    tex.image = mov
    u = tex.image_user
    u.frame_duration = 20
    u.frame_start = 3
    u.frame_offset = 4
    u.use_cyclic = True
    u.use_auto_refresh = True
    nt.links.new(tex.outputs["Color"], nt.nodes["Principled BSDF"].inputs["Base Color"])
    plane.data.materials.append(mat)
    # an image empty with the sequence
    bpy.ops.object.empty_add(type='IMAGE', location=(1, 2, 3))
    e = bpy.context.object
    e.name = "Ref"
    e.data = seq
    e.empty_display_size = 3.0
    e.empty_image_offset = (-0.3, -0.6)
    e.empty_image_depth = 'FRONT'
    e.empty_image_side = 'FRONT'
    e.show_empty_image_orthographic = False
    e.show_empty_image_only_axis_aligned = True
    e.use_empty_image_alpha = True
    e.color[3] = 0.4
    eu = e.image_user
    eu.frame_duration = 8
    eu.frame_start = 2
    eu.frame_offset = 1
    eu.use_cyclic = False
    eu.use_auto_refresh = True
    # a camera with two backgrounds
    bpy.ops.object.camera_add(location=(0, -8, 1))
    c = bpy.context.object
    c.name = "Cam"
    cam = c.data
    cam.show_background_images = True
    b0 = cam.background_images.new()
    b0.image = seq
    b0.alpha = 0.7
    b0.display_depth = 'FRONT'
    b0.frame_method = 'CROP'
    b0.offset = (0.1, -0.2)
    b0.rotation = 0.3
    b0.scale = 1.5
    b0.use_flip_x = True
    b0.image_user.frame_duration = 10
    b0.image_user.frame_offset = 2
    b0.image_user.use_auto_refresh = True
    b1 = cam.background_images.new()
    b1.image = mov
    b1.frame_method = 'FIT'
    b1.use_flip_y = True
    b1.show_background_image = False
    b1.image_user.frame_duration = 48
    b1.image_user.frame_start = 5
    b1.image_user.use_cyclic = True
    bpy.ops.wm.save_as_mainfile(filepath=blend)
    with open(txt, "w", encoding="utf-8") as f:
        f.write("\n".join(describe()) + "\n")
    print("gravado", blend, txt)


def check(txt):
    want = [l.rstrip("\n") for l in open(txt, encoding="utf-8") if l.strip()]
    got = describe()
    bad = 0
    for line in want:
        tag = line.split(" ")[0]
        if False:
            parts = line.split(" ")
            if not any(g.startswith("image %s %s" % (parts[1], parts[2])) for g in got):
                print("FALTA", line)
                bad += 1
            continue
        if line not in got:
            print("FALTA", line)
            bad += 1
    print("OK" if bad == 0 else "%d DIFERENÇAS" % bad)
    for g in got:
        print("  ", g)
    sys.exit(1 if bad else 0)


if argv and argv[0] == "gen":
    gen(*argv[1:5])
elif argv and argv[0] == "check":
    check(argv[1])
elif argv and argv[0] == "dump":  # the description of the open file (refreshes a reference)
    with open(argv[1], "w", encoding="utf-8") as f:
        f.write("\n".join(describe()) + "\n")
