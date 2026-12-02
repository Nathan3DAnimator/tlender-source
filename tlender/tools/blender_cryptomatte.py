# Checks that Blender reads the Cryptomatte passes of an EXR written by Tlender (M5b): loads the multilayer EXR in a
# compositor Cryptomatte node (source: Image), picks one name and compares the matte with Tlender's own matte of that
# name (raw 32-bit floats, W x H, top row first).
#   tlender_tests cryptomatte-exr out.exr matte.raw
#   blender -b --factory-startup --python tools/blender_cryptomatte.py -- out.exr matte.raw Esfera 160 90
import os
import struct
import sys
import tempfile

import bpy


def main():
    args = sys.argv[sys.argv.index("--") + 1:]
    exr, raw, name = os.path.abspath(args[0]), os.path.abspath(args[1]), args[2]
    img = bpy.data.images.load(exr)
    w, h = img.size
    if w == 0 and len(args) > 4:  # a multilayer image has no size until it is used
        w, h = int(args[3]), int(args[4])
    print("imagem:", w, "x", h, "canais", img.channels)
    sc = bpy.context.scene
    sc.render.resolution_x, sc.render.resolution_y = w, h
    sc.render.resolution_percentage = 100
    sc.view_settings.view_transform = 'Standard'
    tree = bpy.data.node_groups.new("Comp", "CompositorNodeTree")
    try:
        sc.compositing_node_group = tree  # Blender 5.x
    except AttributeError:
        sc.use_nodes = True
        tree = sc.node_tree
        tree.nodes.clear()
    node = tree.nodes.new("CompositorNodeCryptomatteV2")
    node.source = 'IMAGE'
    node.image = img
    layers = []
    try:
        layers = [e.identifier for e in node.bl_rna.properties['layer_name'].enum_items]
    except Exception as e:  # dynamic enum
        print("enum:", e)
    for cand in ("ViewLayer.CryptoObject", "CryptoObject"):
        try:
            node.layer_name = cand
            print("camada escolhida:", node.layer_name)
            break
        except Exception as e:
            print("layer_name", cand, "->", e)
    print("camadas vistas pelo Blender:", layers, "| atual:", node.layer_name)
    node.matte_id = name
    out_path = os.path.join(tempfile.gettempdir(), "tlender_crypto_matte")
    fo = tree.nodes.new("CompositorNodeOutputFile")
    try:  # 5.x: directory + file_name + items
        fo.directory = tempfile.gettempdir()
        fo.file_name = "tlender_crypto_matte"
        try:
            fo.format.media_type = 'IMAGE'
        except Exception as e:
            print("media_type:", e)
        fo.format.file_format = 'OPEN_EXR'
        fo.format.color_depth = '32'
        fo.format.color_mode = 'RGB'
        if len(fo.file_output_items) == 0:
            fo.file_output_items.new('RGBA', "Image")
        tree.links.new(node.outputs["Matte"], fo.inputs[0])
    except Exception as e:
        print("file output 5.x:", e)
        fo.base_path = tempfile.gettempdir()
        fo.format.file_format = 'OPEN_EXR'
        fo.format.color_depth = '32'
        fo.file_slots[0].path = "tlender_crypto_matte"
        tree.links.new(node.outputs["Matte"], fo.inputs[0])
    try:
        tree.interface.new_socket(name="Image", in_out='OUTPUT', socket_type='NodeSocketColor')
        go = tree.nodes.new("NodeGroupOutput")
        tree.links.new(node.outputs["Image"], go.inputs[0])
    except Exception as e:
        print("group output:", e)
    before = set(os.listdir(tempfile.gettempdir()))
    sc.render.filepath = os.path.join(tempfile.gettempdir(), "tlender_crypto_render.png")
    bpy.ops.render.render(write_still=True)
    made = [f for f in os.listdir(tempfile.gettempdir()) if f.startswith("tlender_crypto_matte") and f.endswith(".exr")]
    made.sort(key=lambda f: os.path.getmtime(os.path.join(tempfile.gettempdir(), f)))
    print("arquivos:", made[-3:], "novos:", [f for f in made if f not in before])
    if not made:
        print("RESULTADO: FALHOU (o Blender não gravou o matte)")
        return
    res = bpy.data.images.load(os.path.join(tempfile.gettempdir(), made[-1]))
    px = list(res.pixels)
    ch = res.channels
    with open(raw, "rb") as f:
        ours = struct.unpack("%df" % (w * h), f.read(4 * w * h))
    worst = 0.0
    total = 0.0
    cover = 0.0
    for y in range(h):
        for x in range(w):
            b = px[((h - 1 - y) * w + x) * ch]  # Blender: bottom row first
            o = ours[y * w + x]
            d = abs(b - o)
            total += d
            cover += b
            worst = max(worst, d)
    print("cobertura no Blender: %.1f px; diferença média %.6f, pior pixel %.4f" % (cover, total / (w * h), worst))
    print("RESULTADO: %s" % ("OK" if cover > 50 and worst < 1e-3 else "FALHOU"))


main()
